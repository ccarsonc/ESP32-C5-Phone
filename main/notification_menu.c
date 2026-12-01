
#include "notification_menu.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#include "net_manager.h"
#include "screens.h"

#include "freertos/semphr.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MENU_W 240
#define MENU_H 320

#define MAX_NOTIFICATIONS 24
#define MAX_LOGS 8
#define LOG_LENGTH 64
#define NOTIFICATION_FILE "/spiffs/notifications.bin"
#define NOTIFICATION_MAGIC 0x4E544631u
#define NOTIFICATION_VERSION 1u

#define CLOSE_START_Y 282
#define CLOSE_SWIPE_MIN 65

#define BG 0x101827
#define PANEL 0x202C3E
#define ACTIVE 0x2563EB
#define INACTIVE 0x293548
#define WHITE 0xFFFFFF
#define MUTED 0x94A3B8

extern bool screens_radio_enabled(void);

typedef struct {
  char title[32];
  char message[96];
} notification_entry_t;

typedef struct {
  uint32_t magic, version, head, count;
} notification_header_t;

static SemaphoreHandle_t notification_mutex;
static unsigned notification_page, notification_total;
static bool notification_dirty = true;
static char logs[MAX_LOGS][LOG_LENGTH];

static unsigned log_head;
static unsigned log_count;

static uint32_t notification_revision;
static uint32_t log_revision;

static uint32_t displayed_notifications;
static uint32_t displayed_logs;

static portMUX_TYPE data_lock = portMUX_INITIALIZER_UNLOCKED;

static notification_controls_t controls;

static lv_obj_t *menu;
static lv_obj_t *content;
static lv_obj_t *quick_panel;
static lv_obj_t *tiles[4];
static lv_obj_t *tile_labels[4];

static lv_obj_t *system_info;
static lv_obj_t *log_text;
static lv_obj_t *log_box;

static lv_obj_t *notification_list;
static lv_obj_t *notification_text;
static lv_obj_t *page_text;
static lv_obj_t *brightness_slider;
static lv_obj_t *brightness_value;

static lv_timer_t *refresh_timer;

static bool close_tracking;
static lv_point_t close_start;
static lv_point_t close_last;

static vprintf_like_t previous_vprintf;
static bool logs_installed;

static const char *control_names[] = {"433 MHz", "Wi-Fi", "BT", "Sound"};

static const char *control_icons[] = {
    "433", LV_SYMBOL_WIFI, LV_SYMBOL_BLUETOOTH, LV_SYMBOL_VOLUME_MAX};

/* -------------------------------------------------
 * Basic UI helpers
 * ------------------------------------------------- */

static lv_obj_t *make_panel(lv_obj_t *parent, int x, int y, int w, int h,
                            uint32_t color, int radius) {
  lv_obj_t *obj = lv_obj_create(parent);

  lv_obj_remove_style_all(obj);

  lv_obj_set_pos(obj, x, y);
  lv_obj_set_size(obj, w, h);

  lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);

  lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);

  lv_obj_set_style_radius(obj, radius, 0);

  lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

  return obj;
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, int x, int y,
                            const lv_font_t *font, uint32_t color) {
  lv_obj_t *label = lv_label_create(parent);

  lv_label_set_text(label, text);
  lv_obj_set_pos(label, x, y);

  lv_obj_set_style_text_font(label, font, 0);
  lv_obj_set_style_text_color(label, lv_color_hex(color), 0);

  lv_obj_clear_flag(label, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

  return label;
}

/* -------------------------------------------------
 * Notification storage
 * Safe to call from normal FreeRTOS tasks.
 * Do not call from an ISR.
 * ------------------------------------------------- */

/* All file access is serialized. Initialize after mounting /spiffs.
 * Synchronous storage calls are for normal tasks, never ISRs. */
static long record_offset(unsigned index) {
  return (long)(sizeof(notification_header_t) +
                index * sizeof(notification_entry_t));
}

static bool read_header(FILE *f, notification_header_t *h) {
  return fseek(f, 0, SEEK_SET) == 0 && fread(h, sizeof(*h), 1, f) == 1 &&
         h->magic == NOTIFICATION_MAGIC && h->version == NOTIFICATION_VERSION &&
         h->head < MAX_NOTIFICATIONS && h->count <= MAX_NOTIFICATIONS &&
         (h->count == MAX_NOTIFICATIONS || h->head == h->count);
}

static bool write_header(FILE *f, const notification_header_t *h) {
  return fseek(f, 0, SEEK_SET) == 0 && fwrite(h, sizeof(*h), 1, f) == 1;
}

static void storage_changed(void) {
  portENTER_CRITICAL(&data_lock);
  notification_revision++;
  portEXIT_CRITICAL(&data_lock);
}

void notification_menu_post(const char *title, const char *message) {
  if (!notification_mutex) {
    ESP_LOGW("NOTIFICATIONS", "Storage not initialized");
    return;
  }
  notification_entry_t entry = {0};
  snprintf(entry.title, sizeof(entry.title), "%s", title ? title : "System");
  snprintf(entry.message, sizeof(entry.message), "%s", message ? message : "");
  if (xSemaphoreTake(notification_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) {
    ESP_LOGW("NOTIFICATIONS", "Storage busy; notification not saved");
    return;
  }
  bool ok = false;
  FILE *f = fopen(NOTIFICATION_FILE, "r+b");
  bool fresh = false;
  if (!f && errno == ENOENT) {
    f = fopen(NOTIFICATION_FILE, "w+b");
    fresh = f != NULL;
  }
  if (f) {
    setvbuf(f, NULL, _IONBF, 0);
    notification_header_t h = {NOTIFICATION_MAGIC, NOTIFICATION_VERSION, 0, 0};
    bool valid = fresh ? write_header(f, &h) : read_header(f, &h);
    if (valid && fseek(f, record_offset(h.head), SEEK_SET) == 0 &&
        fwrite(&entry, sizeof(entry), 1, f) == 1 && fflush(f) == 0) {
      h.head = (h.head + 1) % MAX_NOTIFICATIONS;
      if (h.count < MAX_NOTIFICATIONS)
        h.count++;
      ok = write_header(f, &h) && fflush(f) == 0;
    }
    if (fclose(f) != 0)
      ok = false;
  }
  if (ok)
    storage_changed();
  xSemaphoreGive(notification_mutex);
  if (!ok)
    ESP_LOGE("NOTIFICATIONS", "Failed to save notification to SPIFFS");
}

void notification_menu_clear(void) {
  if (!notification_mutex)
    return;
  if (xSemaphoreTake(notification_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) {
    ESP_LOGW("NOTIFICATIONS", "Storage busy; clear failed");
    return;
  }
  bool ok = unlink(NOTIFICATION_FILE) == 0 || errno == ENOENT;
  if (ok)
    storage_changed();
  xSemaphoreGive(notification_mutex);
  if (!ok)
    ESP_LOGE("NOTIFICATIONS", "Failed to clear SPIFFS history");
}

/* -------------------------------------------------
 * System logging
 * ------------------------------------------------- */

void notification_menu_log(const char *message) {
  if (!message)
    return;
  portENTER_CRITICAL(&data_lock);
  size_t i = 0;
  while (i < LOG_LENGTH - 1 && message[i] && message[i] != '\n' &&
         message[i] != '\r') {
    logs[log_head][i] = message[i];
    i++;
  }
  logs[log_head][i] = '\0';
  log_head = (log_head + 1) % MAX_LOGS;
  if (log_count < MAX_LOGS)
    log_count++;
  log_revision++;
  portEXIT_CRITICAL(&data_lock);
}

static int notification_vprintf(const char *format, va_list args) {
  char buffer[LOG_LENGTH];

  va_list copy;

  va_copy(copy, args);

  vsnprintf(buffer, sizeof(buffer), format, copy);

  va_end(copy);

  notification_menu_log(buffer);

  if (previous_vprintf)
    return previous_vprintf(format, args);

  return vprintf(format, args);
}

void notification_menu_capture_logs(void) {
  if (logs_installed)
    return;

  logs_installed = true;

  previous_vprintf = esp_log_set_vprintf(notification_vprintf);
}

/* -------------------------------------------------
 * Quick settings controls
 * ------------------------------------------------- */

void notification_menu_bind_controls(const notification_controls_t *binding) {
  if (binding)
    controls = *binding;
  else
    memset(&controls, 0, sizeof(controls));
}

static bool get_enabled(notification_control_t control) {
  if (controls.get_enabled)
    return controls.get_enabled(control);

  switch (control) {
  case NOTIFY_RADIO:
    return screens_radio_enabled();

  case NOTIFY_WIFI:
    return net_manager_online();

  default:
    return false;
  }
}

static void refresh_tiles(void) {
  for (int i = 0; i < 4; i++) {
    bool enabled = get_enabled((notification_control_t)i);

    lv_obj_set_style_bg_color(tiles[i],
                              lv_color_hex(enabled ? ACTIVE : INACTIVE), 0);

    lv_label_set_text(tile_labels[i], control_icons[i]);
  }

  bool sound = get_enabled(NOTIFY_SOUND);

  lv_label_set_text(tile_labels[NOTIFY_SOUND],
                    sound ? LV_SYMBOL_VOLUME_MAX : LV_SYMBOL_MUTE);
}

static void tile_clicked(lv_event_t *e) {
  notification_control_t control =
      (notification_control_t)(uintptr_t)lv_event_get_user_data(e);

  if (!controls.set_enabled) {
    notification_menu_log("Quick settings: control not connected");
    return;
  }

  bool enabled = !get_enabled(control);

  controls.set_enabled(control, enabled);

  refresh_tiles();
}

static void make_tile(int index) {
  lv_obj_t *tile = make_panel(quick_panel, (index % 2) * 116,
                              35 + (index / 2) * 80, 112, 72, INACTIVE, 8);

  tiles[index] = tile;

  lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);

  lv_obj_add_event_cb(tile, tile_clicked, LV_EVENT_CLICKED,
                      (void *)(uintptr_t)index);

  tile_labels[index] = make_label(tile, control_icons[index], 0, 0,
                                  &lv_font_montserrat_14, WHITE);

  lv_obj_align(tile_labels[index], LV_ALIGN_TOP_MID, 0, 15);

  lv_obj_t *name = make_label(tile, control_names[index], 0, 0,
                              &lv_font_montserrat_12, WHITE);

  lv_obj_align(name, LV_ALIGN_BOTTOM_MID, 0, -12);
}

/* -------------------------------------------------
 * Brightness
 * ------------------------------------------------- */

static void brightness_changed(lv_event_t *e) {
  lv_obj_t *slider = lv_event_get_target(e);

  int value = lv_slider_get_value(slider);

  lv_label_set_text_fmt(brightness_value, "%d%%", value);

  if (controls.set_brightness)
    controls.set_brightness((uint8_t)value);
}

static void create_brightness(void) {
  lv_obj_t *row = make_panel(content, 0, 0, 228, 76, PANEL, 8);

  make_label(row, "Brightness", 10, 9, &lv_font_montserrat_14, WHITE);

  brightness_slider = lv_slider_create(row);

  lv_obj_set_pos(brightness_slider, 16, 42);
  lv_obj_set_size(brightness_slider, 196, 16);

  /*
   * Keep minimum brightness at 5% so the
   * notification menu cannot black out the LCD.
   */
  lv_slider_set_range(brightness_slider, 5, 100);

  lv_obj_set_style_bg_color(brightness_slider, lv_color_hex(0x475569),
                            LV_PART_MAIN);

  lv_obj_set_style_bg_color(brightness_slider, lv_color_hex(0xCBD5E1),
                            LV_PART_INDICATOR);

  lv_obj_set_style_bg_color(brightness_slider, lv_color_white(), LV_PART_KNOB);

  lv_obj_set_style_pad_all(brightness_slider, 3, LV_PART_KNOB);

  int brightness = controls.get_brightness ? controls.get_brightness() : 100;

  if (brightness < 5)
    brightness = 5;

  lv_slider_set_value(brightness_slider, brightness, LV_ANIM_OFF);

  brightness_value =
      make_label(row, "", 178, 10, &lv_font_montserrat_12, WHITE);

  lv_label_set_text_fmt(brightness_value, "%d%%", brightness);

  if (!controls.set_brightness)
    lv_obj_add_state(brightness_slider, LV_STATE_DISABLED);

  lv_obj_add_event_cb(brightness_slider, brightness_changed,
                      LV_EVENT_VALUE_CHANGED, NULL);
}

/* -------------------------------------------------
 * System information
 * ------------------------------------------------- */

static void refresh_system_info(void) {
  uint32_t heap = heap_caps_get_free_size(MALLOC_CAP_8BIT);

  uint64_t seconds = esp_timer_get_time() / 1000000ULL;

  unsigned hours = seconds / 3600;
  unsigned minutes = (seconds / 60) % 60;

  lv_label_set_text_fmt(system_info,
                        "Heap: %lu KB   Up: %uh %um\n"
                        "433: %s   Wi-Fi: %s",
                        (unsigned long)(heap / 1024), hours, minutes,
                        screens_radio_enabled() ? "ON" : "OFF",
                        net_manager_online() ? "Online" : "Offline");
}

static void refresh_logs(void) {
  /* One small local line; never hold the spinlock while calling LVGL. */
  char line[LOG_LENGTH];
  unsigned count, first;
  uint32_t revision;
  portENTER_CRITICAL(&data_lock);
  revision = log_revision;
  count = log_count;
  first = (log_head + MAX_LOGS - count) % MAX_LOGS;
  portEXIT_CRITICAL(&data_lock);
  if (revision == displayed_logs)
    return;
  lv_label_set_text(log_text, count ? "" : "No system logs");
  for (unsigned i = 0; i < count; i++) {
    portENTER_CRITICAL(&data_lock);
    memcpy(line, logs[(first + i) % MAX_LOGS], sizeof(line));
    portEXIT_CRITICAL(&data_lock);
    line[LOG_LENGTH - 1] = 0;
    lv_label_ins_text(log_text, LV_LABEL_POS_LAST, line);
    lv_label_ins_text(log_text, LV_LABEL_POS_LAST, "\n");
  }
  displayed_logs = revision;
  /* The outer content owns scrolling; never auto-scroll on new logs. */
}

static void create_system_info(void) {
  lv_obj_t *section = make_panel(content, 0, 0, 228, 100, BG, 0);
  make_label(section, "System information", 2, 4, &lv_font_montserrat_14,
             WHITE);
  lv_obj_t *info_panel = make_panel(section, 0, 27, 228, 69, PANEL, 8);
  system_info =
      make_label(info_panel, "", 10, 13, &lv_font_montserrat_12, MUTED);
  lv_obj_set_width(system_info, 208);
  lv_label_set_long_mode(system_info, LV_LABEL_LONG_WRAP);

  make_label(content, "System logs", 0, 0, &lv_font_montserrat_14, WHITE);
  log_box = make_panel(content, 0, 0, 228, LV_SIZE_CONTENT, 0x080F1B, 8);
  lv_obj_set_style_min_height(log_box, 240, 0);
  lv_obj_set_style_pad_all(log_box, 8, 0);
  log_text = make_label(log_box, "", 0, 0, &lv_font_montserrat_12, 0x86EFAC);
  lv_obj_set_width(log_text, 212);
  lv_label_set_long_mode(log_text, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_line_space(log_text, 4, 0);
}

/* -------------------------------------------------
 * Notification list
 * ------------------------------------------------- */

/* Reuse one label and read a single record per page. */
static void refresh_notifications(void) {
  uint32_t revision;
  portENTER_CRITICAL(&data_lock);
  revision = notification_revision;
  portEXIT_CRITICAL(&data_lock);
  if (!notification_dirty && revision == displayed_notifications)
    return;
  if (!notification_mutex) {
    lv_label_set_text(notification_text, "Storage not initialized");
    return;
  }
  if (xSemaphoreTake(notification_mutex, pdMS_TO_TICKS(10)) != pdTRUE)
    return;
  notification_entry_t entry = {0};
  const char *error = NULL;
  notification_total = 0;
  FILE *f = fopen(NOTIFICATION_FILE, "rb");
  if (f) {
    setvbuf(f, NULL, _IONBF, 0);
    notification_header_t h;
    if (!read_header(f, &h))
      error = "Storage error - clear history";
    else {
      notification_total = h.count;
      if (!h.count)
        notification_page = 0;
      else {
        if (notification_page >= h.count)
          notification_page = h.count - 1;
        unsigned index = (h.head + MAX_NOTIFICATIONS - 1 - notification_page) %
                         MAX_NOTIFICATIONS;
        if (fseek(f, record_offset(index), SEEK_SET) != 0 ||
            fread(&entry, sizeof(entry), 1, f) != 1)
          error = "Notification read failed";
      }
    }
    fclose(f);
  } else if (errno != ENOENT)
    error = "SPIFFS unavailable";
  xSemaphoreGive(notification_mutex);
  entry.title[sizeof(entry.title) - 1] = 0;
  entry.message[sizeof(entry.message) - 1] = 0;
  if (error)
    lv_label_set_text(notification_text, error);
  else if (!notification_total) {
    notification_page = 0;
    lv_label_set_text(notification_text, "No new notifications");
  } else
    lv_label_set_text_fmt(notification_text, "%s\n%s", entry.title,
                          entry.message);
  lv_label_set_text_fmt(page_text, "%u/%u",
                        notification_total ? notification_page + 1 : 0,
                        notification_total);
  displayed_notifications = revision;
  notification_dirty = false;
}

static void clear_clicked(lv_event_t *e) {
  (void)e;
  notification_menu_clear();
  notification_page = 0;
  notification_dirty = true;
  refresh_notifications();
}

static void newer_clicked(lv_event_t *e) {
  (void)e;
  if (notification_page)
    notification_page--;
  notification_dirty = true;
  refresh_notifications();
}

static void older_clicked(lv_event_t *e) {
  (void)e;
  if (notification_page + 1 < notification_total)
    notification_page++;
  notification_dirty = true;
  refresh_notifications();
}

static void notification_button(lv_obj_t *parent, const char *text, int x,
                                int w, lv_event_cb_t cb) {
  lv_obj_t *button = make_panel(parent, x, 28, w, 42, PANEL, 7);
  lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, NULL);
  lv_obj_t *l = make_label(button, text, 0, 0, &lv_font_montserrat_12, WHITE);
  lv_obj_center(l);
}

static void create_notifications(void) {
  lv_obj_t *section = make_panel(content, 0, 0, 228, 76, BG, 0);
  make_label(section, "Notifications", 2, 3, &lv_font_montserrat_14, WHITE);
  page_text = make_label(section, "0/0", 0, 0, &lv_font_montserrat_12, MUTED);
  lv_obj_align(page_text, LV_ALIGN_TOP_RIGHT, -4, 4);
  notification_button(section, LV_SYMBOL_LEFT, 0, 68, newer_clicked);
  notification_button(section, LV_SYMBOL_RIGHT, 75, 68, older_clicked);
  notification_button(section, "Clear", 150, 78, clear_clicked);

  notification_list = make_panel(content, 0, 0, 228, LV_SIZE_CONTENT, PANEL, 8);
  lv_obj_set_style_min_height(notification_list, 116, 0);
  lv_obj_set_style_pad_all(notification_list, 10, 0);
  notification_text =
      make_label(notification_list, "", 0, 0, &lv_font_montserrat_14, WHITE);
  lv_obj_set_width(notification_text, 208);
  lv_label_set_long_mode(notification_text, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_line_space(notification_text, 4, 0);
}

/* -------------------------------------------------
 * Swipe up to dismiss
 * ------------------------------------------------- */

static void close_async(void *arg) {
  (void)arg;
  notification_menu_close();
}

static void close_swipe_event(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);

  if (code == LV_EVENT_PRESS_LOST) {
    close_tracking = false;
    return;
  }

  if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING &&
      code != LV_EVENT_RELEASED)
    return;

  lv_indev_t *indev = lv_indev_active();

  if (!indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER)
    return;

  lv_point_t point;

  lv_indev_get_point(indev, &point);

  if (code == LV_EVENT_PRESSED) {
    close_start = close_last = point;

    close_tracking = point.y >= CLOSE_START_Y;

  } else if (code == LV_EVENT_PRESSING) {
    if (close_tracking)
      close_last = point;

  } else if (code == LV_EVENT_RELEASED) {
    int dy = close_start.y - close_last.y;
    int dx = abs(close_last.x - close_start.x);

    bool close = close_tracking && dy >= CLOSE_SWIPE_MIN && dy > dx;

    close_tracking = false;

    if (close)
      lv_async_call(close_async, NULL);
  }
}

static void create_close_handle(void) {
  lv_obj_t *handle = make_panel(menu, 0, 292, MENU_W, 28, BG, 0);

  lv_obj_add_flag(handle, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);

  lv_obj_add_event_cb(handle, close_swipe_event, LV_EVENT_ALL, NULL);

  lv_obj_t *arrow =
      make_label(handle, LV_SYMBOL_UP, 0, 0, &lv_font_montserrat_12, MUTED);

  lv_obj_align(arrow, LV_ALIGN_TOP_MID, 0, 0);

  lv_obj_t *bar = make_panel(handle, 79, 20, 82, 4, WHITE, 2);

  (void)bar;
}

/* -------------------------------------------------
 * Refresh timer
 * ------------------------------------------------- */

static void refresh_menu(lv_timer_t *timer) {
  (void)timer;

  if (!menu)
    return;

  refresh_tiles();
  refresh_system_info();
  refresh_logs();
  refresh_notifications();
}

/* -------------------------------------------------
 * Public menu functions
 * ------------------------------------------------- */

bool notification_menu_is_open(void) { return menu != NULL; }

void notification_menu_open(void) {
  if (menu)
    return;

  close_tracking = false;

  notification_page = 0;
  notification_dirty = true;
  displayed_notifications = UINT32_MAX;
  displayed_logs = UINT32_MAX;

  menu = make_panel(lv_layer_top(), 0, 0, MENU_W, MENU_H, BG, 0);

  /*
   * Consume touches so they cannot reach
   * the locked screen underneath.
   */
  lv_obj_add_flag(menu, LV_OBJ_FLAG_CLICKABLE);

  lv_obj_move_foreground(menu);

  /* One scroll container for every section. The bottom handle stays fixed. */
  content = make_panel(menu, 0, 0, MENU_W, 292, BG, 0);
  lv_obj_add_flag(content, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_scroll_dir(content, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(content, LV_SCROLLBAR_MODE_AUTO);
  lv_obj_set_style_pad_all(content, 6, 0);
  lv_obj_set_style_pad_row(content, 10, 0);
  lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(content, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_START);

  quick_panel = make_panel(content, 0, 0, 228, 190, BG, 0);
  make_panel(quick_panel, 88, 1, 52, 3, MUTED, 2);
  make_label(quick_panel, "Quick settings", 2, 13, &lv_font_montserrat_14,
             WHITE);
  make_label(quick_panel, "C5", 208, 14, &lv_font_montserrat_12, MUTED);

  for (int i = 0; i < 4; i++)
    make_tile(i);

  create_brightness();
  create_system_info();
  create_notifications();
  create_close_handle();

  refresh_menu(NULL);

  refresh_timer = lv_timer_create(refresh_menu, 1000, NULL);
}

void notification_menu_close(void) {
  close_tracking = false;

  if (refresh_timer) {
    lv_timer_delete(refresh_timer);
    refresh_timer = NULL;
  }

  if (menu) {
    lv_obj_t *old = menu;
    menu = NULL;

    lv_obj_delete(old);
  }

  memset(tiles, 0, sizeof(tiles));
  memset(tile_labels, 0, sizeof(tile_labels));

  content = NULL;
  quick_panel = NULL;
  system_info = NULL;
  log_text = NULL;
  log_box = NULL;
  notification_list = NULL;
  notification_text = NULL;
  page_text = NULL;
  brightness_slider = NULL;
  brightness_value = NULL;
}

void notification_menu_init(void) {
  if (notification_mutex)
    return;
  notification_mutex = xSemaphoreCreateMutex();
  if (!notification_mutex) {
    ESP_LOGE("NOTIFICATIONS", "Storage mutex allocation failed");
    return;
  }
  ESP_LOGI("NOTIFICATIONS", "SPIFFS notification service initialized");
}
