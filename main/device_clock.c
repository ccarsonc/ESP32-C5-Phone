#include "device_clock.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "net_manager.h"
#include "nvs.h"
#include "screens.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

/* POSIX TZ rules: offsets have the opposite sign of UTC offsets. */
typedef struct {
  const char *name, *rule;
} clock_zone_t;
static const clock_zone_t zones[] = {
    {"US Eastern", "EST5EDT,M3.2.0/2,M11.1.0/2"},
    {"US Central", "CST6CDT,M3.2.0/2,M11.1.0/2"},
    {"US Mountain", "MST7MDT,M3.2.0/2,M11.1.0/2"},
    {"US Pacific", "PST8PDT,M3.2.0/2,M11.1.0/2"},
    {"Arizona", "MST7"},
    {"Alaska", "AKST9AKDT,M3.2.0/2,M11.1.0/2"},
    {"Hawaii", "HST10"},
    {"UTC", "UTC0"},
    {"UK / Ireland", "GMT0BST,M3.5.0/1,M10.5.0/2"},
    {"Central Europe", "CET-1CEST,M3.5.0/2,M10.5.0/3"},
    {"Eastern Europe", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"India", "IST-5:30"},
    {"China / Singapore", "CST-8"},
    {"Japan / Korea", "JST-9"},
    {"Perth", "AWST-8"},
    {"Adelaide", "ACST-9:30ACDT,M10.1.0/2,M4.1.0/3"},
    {"Sydney / Melbourne", "AEST-10AEDT,M10.1.0/2,M4.1.0/3"},
    {"New Zealand", "NZST-12NZDT,M9.5.0/2,M4.1.0/3"},
    {"Newfoundland", "NST3:30NDT,M3.2.0/2,M11.1.0/2"},
    {"Atlantic Canada", "AST4ADT,M3.2.0/2,M11.1.0/2"},
    {"Dubai", "GST-4"},
    {"Nepal", "NPT-5:45"},
    {"South Africa", "SAST-2"},
    {"Brazil (Sao Paulo)", "BRT3"},
};
#define ZONE_COUNT (sizeof(zones) / sizeof(zones[0]))
static uint8_t zone_index; /* Stable NVS index; append new entries only. */
#define CLOCK_SERVER "pool.ntp.org"
#define SYNC_TIMEOUT_US 30000000LL
#define RETRY_US 60000000LL
static const char *TAG = "C5_CLOCK";
static atomic_bool valid, requested, pending;
static atomic_uint last_sync;
static atomic_int sync_state, sync_error;
static bool initialized;
static TaskHandle_t clock_task_handle;
extern bool screens_radio_enabled(void);
enum {
  CLOCK_IDLE,
  CLOCK_WAIT,
  CLOCK_OK,
  CLOCK_TIMEOUT,
  CLOCK_ERROR,
  CLOCK_OFFLINE
};

int device_clock_days(int y, int m) {
  static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (m < 1 || m > 12)
    return 0;
  return d[m - 1] + (m == 2 && y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
}

/* New key stores a real UTC epoch, unlike the old wall-time epoch. */
static esp_err_t persist(time_t epoch) {
  nvs_handle_t n;
  esp_err_t e = nvs_open("c5_clock", NVS_READWRITE, &n);
  if (e != ESP_OK)
    return e;
  e = nvs_set_i64(n, "utc_epoch", (int64_t)epoch);
  if (e == ESP_OK)
    e = nvs_commit(n);
  nvs_close(n);
  return e;
}

static void synced(struct timeval *tv) {
  if (!tv)
    return;
  atomic_store(&last_sync, (unsigned)tv->tv_sec);
  atomic_store(&valid, true);
  atomic_store(&pending, true);
}

/* Owns the SNTP lifecycle. No LVGL or flash writes in the SNTP callback. */
static void clock_task(void *arg) {
  (void)arg;
  bool running = false, was_online = false;
  int64_t deadline = 0, retry_at = 0;
  for (;;) {
    bool online = net_manager_online();
    int64_t now = esp_timer_get_time();
    if (atomic_exchange(&pending, false)) {
      atomic_store(&sync_state, CLOCK_OK);
      atomic_store(&sync_error, ESP_OK);
      deadline = retry_at = 0;
      esp_err_t e = persist((time_t)atomic_load(&last_sync));
      if (e != ESP_OK)
        ESP_LOGW(TAG, "Clock checkpoint: %s", esp_err_to_name(e));
      ESP_LOGI(TAG, "SNTP synchronized");
    }
    bool force = atomic_exchange(&requested, false);
    if (!online) {
      if (running) {
        esp_netif_sntp_deinit();
        running = false;
      }
      deadline = retry_at = 0;
      atomic_store(&sync_state, CLOCK_OFFLINE);
    } else if (!was_online || force || (retry_at && now >= retry_at)) {
      if (running) {
        esp_netif_sntp_deinit();
        running = false;
      }
      esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(CLOCK_SERVER);
      cfg.sync_cb = synced;
      cfg.wait_for_sync = false;
      cfg.start = false;
      atomic_store(&sync_state, CLOCK_WAIT);
      esp_err_t e = esp_netif_sntp_init(&cfg);
      if (e == ESP_OK) {
        running = true;
        e = esp_netif_sntp_start();
      }
      if (e == ESP_OK) {
        deadline = now + SYNC_TIMEOUT_US;
        retry_at = 0;
      } else {
        if (running) {
          esp_netif_sntp_deinit();
          running = false;
        }
        atomic_store(&sync_error, e);
        atomic_store(&sync_state, CLOCK_ERROR);
        deadline = 0;
        retry_at = now + RETRY_US;
      }
    } else if (deadline && now >= deadline) {
      atomic_store(&sync_state, CLOCK_TIMEOUT);
      deadline = 0;
      retry_at = now + RETRY_US;
    }
    was_online = online;
    vTaskDelay(pdMS_TO_TICKS(250));
  }
}

void device_clock_init(void) {
  if (initialized)
    return;
  setenv("TZ", zones[0].rule, 1);
  tzset();
  nvs_handle_t n;
  int64_t saved = 0;
  bool migrate = false, found = false;
  if (nvs_open("c5_clock", NVS_READONLY, &n) == ESP_OK) {
    found = nvs_get_i64(n, "utc_epoch", &saved) == ESP_OK;
    if (!found && nvs_get_i64(n, "epoch", &saved) == ESP_OK) {
      time_t old = (time_t)saved;
      struct tm wall;
      if (gmtime_r(&old, &wall)) {
        wall.tm_isdst = -1;
        saved = mktime(&wall);
        migrate = found = true;
      }
    }
    nvs_close(n);
  }
  if (found && saved >= 946684800LL) {
    if (time(NULL) < (time_t)saved) {
      struct timeval tv = {.tv_sec = (time_t)saved};
      settimeofday(&tv, NULL);
    }
    atomic_store(&valid, true);
    if (migrate)
      (void)persist((time_t)saved);
  }
  uint8_t saved_zone = 0;
  if (nvs_open("c5_clock", NVS_READONLY, &n) == ESP_OK) {
    if (nvs_get_u8(n, "timezone", &saved_zone) == ESP_OK &&
        saved_zone < ZONE_COUNT)
      zone_index = saved_zone;
    nvs_close(n);
  }
  if (setenv("TZ", zones[zone_index].rule, 1) == 0)
    tzset();
  else
    zone_index = 0;
  if (xTaskCreate(clock_task, "clock_sntp", 4096, NULL, 3,
                  &clock_task_handle) != pdPASS) {
    atomic_store(&sync_error, ESP_ERR_NO_MEM);
    atomic_store(&sync_state, CLOCK_ERROR);
    ESP_LOGE(TAG, "Cannot start SNTP task");
    return;
  }
  initialized = true;
}

bool device_clock_now(struct tm *out) {
  if (!out)
    return false;
  time_t t = time(NULL);
  return localtime_r(&t, out) != NULL && atomic_load(&valid);
}

esp_err_t device_clock_set(int y, int m, int d, int h, int min) {
  if (y < 2000 || y > 2099 || d < 1 || d > device_clock_days(y, m) || h < 0 ||
      h > 23 || min < 0 || min > 59)
    return ESP_ERR_INVALID_ARG;
  struct tm t = {.tm_year = y - 1900,
                 .tm_mon = m - 1,
                 .tm_mday = d,
                 .tm_hour = h,
                 .tm_min = min,
                 .tm_isdst = -1};
  time_t epoch = mktime(&t);
  if (epoch == (time_t)-1 || t.tm_hour != h || t.tm_min != min)
    return ESP_ERR_INVALID_ARG;
  struct timeval tv = {.tv_sec = epoch};
  if (settimeofday(&tv, NULL) != 0)
    return ESP_FAIL;
  atomic_store(&valid, true);
  return persist(epoch);
}

esp_err_t device_clock_sync(void) {
  if (!initialized || !net_manager_online())
    return ESP_ERR_INVALID_STATE;
  atomic_store(&requested, true);
  return ESP_OK;
}

static void format_time(char *b, size_t len, const struct tm *t, bool date) {
  int h = t->tm_hour % 12;
  if (!h)
    h = 12;
  if (date)
    snprintf(b, len, "%02d/%02d %d:%02d %s", t->tm_mon + 1, t->tm_mday, h,
             t->tm_min, t->tm_hour >= 12 ? "PM" : "AM");
  else
    snprintf(b, len, "%d:%02d %s", h, t->tm_min,
             t->tm_hour >= 12 ? "PM" : "AM");
}

/* Shared status bar: one timer per bar, automatically destroyed with it. */
typedef struct {
  lv_obj_t *radio, *wifi, *clock;
  lv_timer_t *timer;
} header_t;
static void header_refresh(header_t *s) {
  bool rf = screens_messenger_ready() && screens_radio_enabled();
  bool wifi = net_manager_online();
  lv_label_set_text(s->radio,
                    rf ? "433 " LV_SYMBOL_WIFI : "433 " LV_SYMBOL_CLOSE);
  lv_label_set_text(s->wifi,
                    wifi ? "WiFi " LV_SYMBOL_WIFI : "WiFi " LV_SYMBOL_CLOSE);
  lv_obj_set_style_text_color(s->radio, lv_color_hex(rf ? 0xFFFFFF : 0x94A3B8),
                              0);
  lv_obj_set_style_text_color(s->wifi, lv_color_hex(wifi ? 0xFFFFFF : 0x94A3B8),
                              0);
  struct tm t;
  char b[24];
  if (device_clock_now(&t))
    format_time(b, sizeof b, &t, true);
  else
    snprintf(b, sizeof b, "Set clock");
  lv_label_set_text(s->clock, b);
}
static void header_tick(lv_timer_t *t) {
  header_refresh(lv_timer_get_user_data(t));
}
static void header_delete(lv_event_t *e) {
  header_t *s = lv_event_get_user_data(e);
  if (s->timer)
    lv_timer_delete(s->timer);
  free(s);
}
static lv_obj_t *header_label(lv_obj_t *p, int x, int y, int w) {
  lv_obj_t *l = lv_label_create(p);
  lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(0xFFFFFF), 0);
  lv_obj_set_width(l, w);
  lv_obj_set_pos(l, x, y);
  lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
  return l;
}
void device_clock_header(lv_obj_t *p, int y) {
  header_t *s = calloc(1, sizeof *s);
  if (!s)
    return;
  s->radio = header_label(p, 5, y, 51);
  s->wifi = header_label(p, 58, y, 55);
  s->clock = header_label(p, 114, y, 121);
  lv_obj_set_style_text_align(s->clock, LV_TEXT_ALIGN_RIGHT, 0);
  s->timer = lv_timer_create(header_tick, 500, s);
  lv_obj_add_event_cb(p, header_delete, LV_EVENT_DELETE, s);
  header_refresh(s);
}

static lv_obj_t *fields[5], *period, *result;
/* Called only from LVGL context. Never change the UTC system epoch. */
static esp_err_t set_timezone(uint16_t index) {
  if (index >= ZONE_COUNT)
    return ESP_ERR_INVALID_ARG;
  if (index == zone_index)
    return ESP_OK;
  nvs_handle_t n;
  esp_err_t err = nvs_open("c5_clock", NVS_READWRITE, &n);
  if (err != ESP_OK)
    return err;
  if (setenv("TZ", zones[index].rule, 1) != 0) {
    nvs_close(n);
    return ESP_ERR_NO_MEM;
  }
  tzset();
  err = nvs_set_u8(n, "timezone", (uint8_t)index);
  if (err == ESP_OK)
    err = nvs_commit(n);
  nvs_close(n);
  if (err != ESP_OK) {
    (void)setenv("TZ", zones[zone_index].rule, 1);
    tzset();
    return err;
  }
  zone_index = (uint8_t)index;
  return ESP_OK;
}

static void timezone_changed(lv_event_t *e) {
  lv_obj_t *dd = lv_event_get_current_target(e);
  esp_err_t err = set_timezone(lv_dropdown_get_selected(dd));
  if (err != ESP_OK) {
    lv_dropdown_set_selected(dd, zone_index);
    lv_label_set_text(result, esp_err_to_name(err));
    return;
  }
  /* Refresh manual inputs to reflect the new local time. */
  struct tm t;
  if (device_clock_now(&t)) {
    int h = t.tm_hour % 12;
    int v[] = {t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, h ? h : 12, t.tm_min};
    for (int i = 0; i < 5; ++i)
      lv_spinbox_set_value(fields[i], v[i]);
    lv_dropdown_set_selected(period, t.tm_hour >= 12);
  }
  lv_label_set_text(result, "Time zone saved");
}

static void save(lv_event_t *e) {
  (void)e;
  int v[5];
  for (int i = 0; i < 5; i++)
    v[i] = lv_spinbox_get_value(fields[i]);
  int h = v[3] % 12 + (lv_dropdown_get_selected(period) == 1 ? 12 : 0);
  esp_err_t err = device_clock_set(v[0], v[1], v[2], h, v[4]);
  lv_label_set_text(result,
                    err == ESP_OK ? "Date/time saved" : esp_err_to_name(err));
}
static void step(lv_event_t *e) {
  lv_obj_t *s = lv_event_get_user_data(e);
  lv_obj_t *b = lv_event_get_current_target(e);
  if (lv_obj_get_x(b) < lv_obj_get_x(s))
    lv_spinbox_decrement(s);
  else
    lv_spinbox_increment(s);
}
static lv_obj_t *btn(lv_obj_t *p, const char *s, int x, int y, int w, int h,
                     lv_event_cb_t cb, void *ud) {
  lv_obj_t *b = lv_button_create(p);
  lv_obj_set_size(b, w, h);
  lv_obj_set_pos(b, x, y);
  lv_obj_t *l = lv_label_create(b);
  lv_label_set_text(l, s);
  lv_obj_center(l);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
  return b;
}
static lv_obj_t *line(lv_obj_t *p, const char *s) {
  lv_obj_t *l = lv_label_create(p);
  lv_obj_set_width(l, 224);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_label_set_text(l, s);
  return l;
}
static void sync_click(lv_event_t *e) {
  (void)e;
  esp_err_t err = device_clock_sync();
  lv_label_set_text(result, err == ESP_OK
                                ? "SNTP request queued"
                                : "Connect Wi-Fi first / clock unavailable");
}
static void settings_refresh(lv_timer_t *timer) {
  lv_obj_t *l = lv_timer_get_user_data(timer);
  const char *state;
  switch (atomic_load(&sync_state)) {
  case CLOCK_WAIT:
    state = "Fetching network time...";
    break;
  case CLOCK_OK:
    state = "Synchronized";
    break;
  case CLOCK_TIMEOUT:
    state = "Timed out; retry scheduled";
    break;
  case CLOCK_ERROR:
    state = esp_err_to_name(atomic_load(&sync_error));
    break;
  case CLOCK_OFFLINE:
    state = "Offline - waiting for Wi-Fi";
    break;
  default:
    state = "Waiting";
    break;
  }
  char b[200], last[48] = "Not synced this boot", current[32] = "Not set";
  time_t ts = (time_t)atomic_load(&last_sync);
  struct tm t;
  if (ts && localtime_r(&ts, &t))
    format_time(last, sizeof last, &t, true);
  if (device_clock_now(&t))
    format_time(current, sizeof current, &t, true);
  snprintf(b, sizeof b, "Current: %s\nWiFi: %s\nSNTP: %s\nLast sync: %s",
           current, net_manager_online() ? "Connected" : "Offline", state,
           last);
  lv_label_set_text(l, b);
}
static void clock_timer_delete(lv_event_t *e) {
  lv_timer_delete(lv_event_get_user_data(e));
}
void device_clock_settings(lv_obj_t *p) {
  lv_obj_t *info = line(p, "Network time");
  line(p, "Server: " CLOCK_SERVER);
  line(p, "Time zone (automatic DST where applicable)");
  lv_obj_t *zone = lv_dropdown_create(p);
  lv_obj_set_width(zone, 226);
  lv_dropdown_clear_options(zone);
  for (unsigned i = 0; i < ZONE_COUNT; ++i)
    lv_dropdown_add_option(zone, zones[i].name, LV_DROPDOWN_POS_LAST);
  lv_dropdown_set_selected(zone, zone_index);
  lv_obj_t *b = btn(p, "Sync time", 0, 0, 226, 40, sync_click, NULL);
  (void)b;
  lv_timer_t *timer = lv_timer_create(settings_refresh, 1000, info);
  if (timer) {
    lv_obj_add_event_cb(info, clock_timer_delete, LV_EVENT_DELETE, timer);
    settings_refresh(timer);
  }
  line(p, "Manual date / time");
  struct tm t;
  if (!device_clock_now(&t))
    t = (struct tm){.tm_year = 126, .tm_mon = 0, .tm_mday = 1};
  int hour = t.tm_hour % 12;
  if (!hour)
    hour = 12;
  int v[] = {t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, hour, t.tm_min};
  int lo[] = {2000, 1, 1, 1, 0}, hi[] = {2099, 12, 31, 12, 59};
  const char *names[] = {"Year", "Month", "Day", "Hour (12h)", "Minute"};
  for (int i = 0; i < 5; i++) {
    lv_obj_t *r = lv_obj_create(p);
    lv_obj_set_size(r, 226, 47);
    lv_obj_set_style_pad_all(r, 0, 0);
    lv_obj_set_scrollable(r, false);
    lv_obj_t *l = lv_label_create(r);
    lv_label_set_text(l, names[i]);
    lv_obj_set_pos(l, 4, 15);
    fields[i] = lv_spinbox_create(r);
    lv_obj_set_size(fields[i], 68, 35);
    lv_obj_set_pos(fields[i], 116, 5);
    lv_spinbox_set_range(fields[i], lo[i], hi[i]);
    lv_spinbox_set_digit_format(fields[i], i == 0 ? 4 : 2, 0);
    lv_spinbox_set_step(fields[i], 1);
    lv_spinbox_set_value(fields[i], v[i]);
    btn(r, "-", 82, 5, 32, 35, step, fields[i]);
    btn(r, "+", 187, 5, 32, 35, step, fields[i]);
  }
  period = lv_dropdown_create(p);
  lv_dropdown_set_options(period, "AM\nPM");
  lv_dropdown_set_selected(period, t.tm_hour >= 12);
  lv_obj_set_width(period, 226);
  btn(p, "Save date / time", 0, 0, 226, 40, save, NULL);
  result = line(p, "Network time overrides manual time when synchronized.");
  lv_obj_add_event_cb(zone, timezone_changed, LV_EVENT_VALUE_CHANGED, NULL);
}
