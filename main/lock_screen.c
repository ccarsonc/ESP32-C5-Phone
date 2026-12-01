#include "lock_screen.h"
#include "device_clock.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "net_manager.h"
#include "notification_menu.h"
#include "screens.h"
#include "ui_internal.h"
#include <stdio.h>
#include <stdlib.h>

#ifndef LOCK_BOOT_GPIO
#define LOCK_BOOT_GPIO GPIO_NUM_28
#endif
#define DEBOUNCE_US 35000
#define SWIPE_MIN 85
#define SWIPE_START_Y 210
#define UNLOCK_Y (-39)

#define NOTIFY_START_Y 35
#define NOTIFY_SWIPE_MIN 65

static bool notification_tracking;

static const char *TAG = "LOCK_SCREEN";
static int raw_level, stable_level;
static int64_t changed_at;
static bool armed, tracking;
static lv_point_t start, last;
static lv_obj_t *hint;
extern bool screens_radio_enabled(void);

typedef struct {
  lv_obj_t *radio, *wifi, *clock, *period, *date;
  lv_timer_t *timer;
} lock_ui_t;

// static void boot_poll(lv_timer_t *timer) {
//   (void)timer;
//   int level = gpio_get_level(LOCK_BOOT_GPIO);
//   int64_t now = esp_timer_get_time();
//   if (level != raw_level) {
//     raw_level = level;
//     changed_at = now;
//   }
//   if (raw_level == stable_level || now - changed_at < DEBOUNCE_US)
//     return;
//   stable_level = raw_level;
//   if (stable_level) {
//     armed = true;
//     return;
//   }
//   if (armed) {
//     armed = false;
//     screens_lock_toggle();
//   }
// }

static void boot_poll(lv_timer_t *timer) {
  (void)timer;

  int level = gpio_get_level(LOCK_BOOT_GPIO);
  int64_t now = esp_timer_get_time();

  if (level != raw_level) {
    raw_level = level;
    changed_at = now;
  }

  if (raw_level == stable_level || now - changed_at < DEBOUNCE_US)
    return;

  stable_level = raw_level;

  if (stable_level) {
    armed = true;
    return;
  }

  if (armed) {
    armed = false;

    notification_menu_close();

    tracking = false;
    notification_tracking = false;

    screens_lock_toggle();
  }
}

void lock_screen_init(void) {
  gpio_config_t cfg = {
      .pin_bit_mask = 1ULL << LOCK_BOOT_GPIO,
      .mode = GPIO_MODE_INPUT,
      .pull_up_en = GPIO_PULLUP_ENABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  esp_err_t err = gpio_config(&cfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "BOOT GPIO: %s", esp_err_to_name(err));
    return;
  }
  raw_level = stable_level = gpio_get_level(LOCK_BOOT_GPIO);
  armed = stable_level != 0;
  changed_at = esp_timer_get_time();
  lv_timer_create(boot_poll, 15, NULL);
}

static void unlock_async(void *arg) {
  (void)arg;

  if (!notification_menu_is_open())
    screens_lock_unlock();
}

static void notification_open_async(void *arg) {
  (void)arg;

  notification_menu_open();
}

static void reset_swipe(void) {
  tracking = false;
  notification_tracking = false;

  if (hint && lv_obj_is_valid(hint)) {
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, UNLOCK_Y);
  }
}

static void swipe_event(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);

  if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING &&
      code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST)
    return;

  if (code == LV_EVENT_PRESS_LOST) {
    reset_swipe();
    return;
  }

  if (notification_menu_is_open()) {
    reset_swipe();
    return;
  }

  lv_indev_t *indev = lv_indev_active();

  if (!indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER)
    return;

  lv_point_t p;

  lv_indev_get_point(indev, &p);

  if (code == LV_EVENT_PRESSED) {
    start = last = p;

    /* Bottom gesture: unlock. */
    tracking = p.y >= SWIPE_START_Y;

    /* Top gesture: notifications. */
    notification_tracking = p.y <= NOTIFY_START_Y;

    return;
  }

  if (code == LV_EVENT_PRESSING) {
    if (tracking || notification_tracking)
      last = p;

    if (tracking) {
      int dy = start.y - p.y;

      if (dy < 0)
        dy = 0;

      if (dy > SWIPE_MIN)
        dy = SWIPE_MIN;

      if (hint) {
        lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, UNLOCK_Y - dy / 2);
      }
    }

    return;
  }

  if (code == LV_EVENT_RELEASED) {
    int dy = last.y - start.y;
    int dx = abs(last.x - start.x);

    bool open_notifications =
        notification_tracking && dy >= NOTIFY_SWIPE_MIN && dy > dx;

    bool unlock = tracking && -dy >= SWIPE_MIN && -dy > dx;

    reset_swipe();

    if (open_notifications) {
      lv_async_call(notification_open_async, NULL);
      return;
    }

    if (unlock) {
      lv_async_call(unlock_async, NULL);
    }
  }
}

static lv_obj_t *label(lv_obj_t *parent, const char *text,
                       const lv_font_t *font, uint32_t color) {
  lv_obj_t *l = lv_label_create(parent);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
  return l;
}

static void refresh(lock_ui_t *ui) {
  bool rf = screens_messenger_ready() && screens_radio_enabled();
  bool wifi = net_manager_online();
  lv_label_set_text(ui->radio,
                    rf ? "433 " LV_SYMBOL_WIFI : "433 " LV_SYMBOL_CLOSE);
  lv_label_set_text(ui->wifi,
                    wifi ? "WiFi " LV_SYMBOL_WIFI : "WiFi " LV_SYMBOL_CLOSE);
  lv_obj_set_style_text_color(ui->radio, lv_color_hex(rf ? 0xFFFFFF : 0x94A3B8),
                              0);
  lv_obj_set_style_text_color(ui->wifi,
                              lv_color_hex(wifi ? 0xFFFFFF : 0x94A3B8), 0);
  struct tm t;
  char b[48];
  if (device_clock_now(&t)) {
    int h = t.tm_hour % 12;
    snprintf(b, sizeof b, "%d:%02d", h ? h : 12, t.tm_min);
    lv_label_set_text(ui->clock, b);
    lv_label_set_text(ui->period, t.tm_hour >= 12 ? "PM" : "AM");
    strftime(b, sizeof b, "%A, %B %d", &t);
    lv_label_set_text(ui->date, b);
  } else {
    lv_label_set_text(ui->clock, "--:--");
    lv_label_set_text(ui->period, "");
    lv_label_set_text(ui->date, "Clock not set");
  }
}
static void clock_tick(lv_timer_t *timer) {
  refresh(lv_timer_get_user_data(timer));
}
static void surface_delete(lv_event_t *e) {
  lock_ui_t *ui = lv_event_get_user_data(e);
  if (ui->timer)
    lv_timer_delete(ui->timer);
  tracking = false;
  hint = NULL;
  free(ui);
}

void lock_screen_create(void) {

  notification_menu_close();

  tracking = false;
  notification_tracking = false;
  tracking = false;

  lv_obj_set_style_bg_color(c5_ui_root, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(c5_ui_root, LV_OPA_COVER, 0);
  lv_obj_t *surface = lv_obj_create(c5_ui_root);
  lv_obj_remove_style_all(surface);
  lv_obj_set_size(surface, W, H);
  lv_obj_set_pos(surface, 0, 0);
  lv_obj_set_style_bg_color(surface, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(surface, LV_OPA_COVER, 0);
  lv_obj_remove_flag(surface, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(surface, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
  lv_obj_add_event_cb(surface, swipe_event, LV_EVENT_ALL, NULL);

  hint = lv_obj_create(surface);
  lv_obj_remove_style_all(hint);
  lv_obj_set_size(hint, W, 55);
  lv_obj_remove_flag(hint, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, UNLOCK_Y);
  lv_obj_t *lock =
      label(hint, LV_SYMBOL_LOOP "  Locked", &lv_font_montserrat_14, 0xDDDDDD);
  lv_obj_align(lock, LV_ALIGN_TOP_MID, 0, 3);
  lv_obj_t *arrow = label(hint, LV_SYMBOL_UP, &lv_font_montserrat_14, 0xDDDDDD);
  lv_obj_align(arrow, LV_ALIGN_BOTTOM_MID, 0, -3);

  lv_obj_t *bar = lv_obj_create(surface);
  lv_obj_remove_style_all(bar);
  lv_obj_set_size(bar, 82, 4);
  lv_obj_set_style_bg_color(bar, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(bar, 2, 0);
  lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, -10);
  lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

  lock_ui_t *ui = calloc(1, sizeof *ui);
  if (!ui)
    return;
  ui->radio =
      label(surface, "433 " LV_SYMBOL_CLOSE, &lv_font_montserrat_12, 0xFFFFFF);
  lv_obj_set_pos(ui->radio, 6, 5);
  ui->wifi =
      label(surface, "WiFi " LV_SYMBOL_CLOSE, &lv_font_montserrat_12, 0xFFFFFF);
  lv_obj_set_pos(ui->wifi, 58, 5);
  lv_obj_t *c5 = label(surface, "C5", &lv_font_montserrat_12, 0xFFFFFF);
  lv_obj_align(c5, LV_ALIGN_TOP_RIGHT, -6, 5);

#if LV_FONT_MONTSERRAT_48
  const lv_font_t *clock_font = &lv_font_montserrat_48;
#elif LV_FONT_MONTSERRAT_40
  const lv_font_t *clock_font = &lv_font_montserrat_40;
#elif LV_FONT_MONTSERRAT_32
  const lv_font_t *clock_font = &lv_font_montserrat_32;
#elif LV_FONT_MONTSERRAT_28
  const lv_font_t *clock_font = &lv_font_montserrat_28;
#else
  const lv_font_t *clock_font = &lv_font_montserrat_14;
#endif
  ui->clock = label(surface, "--:--", clock_font, 0xFFFFFF);
  lv_obj_align(ui->clock, LV_ALIGN_TOP_MID, 0, 48);
  ui->period = label(surface, "", &lv_font_montserrat_14, 0xCCCCCC);
  lv_obj_align(ui->period, LV_ALIGN_TOP_MID, 0, 108);
  ui->date = label(surface, "", &lv_font_montserrat_14, 0xAAAAAA);
  lv_obj_align(ui->date, LV_ALIGN_TOP_MID, 0, 135);
  refresh(ui);
  ui->timer = lv_timer_create(clock_tick, 500, ui);
  lv_obj_add_event_cb(surface, surface_delete, LV_EVENT_DELETE, ui);
}
