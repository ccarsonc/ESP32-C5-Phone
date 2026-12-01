#include "device_clock.h"
#include "esp_log.h"
#include "esp_system.h"
#include "messenger.hpp"
#include "messenger_store.h"
#include "my_settings_internal.h"
#include "my_settings_wifi.h"
#include "night_mode.h"
#include "nvs.h"
#include "screens.h"
#include <stdio.h>

#include "bt_manager.h"
#include "my_settings_bt.h"

static const char *TAG = "C5_SETTINGS";
bool c5_ui_radio_enabled = true;
lv_obj_t *c5_settings_scroll;
static lv_obj_t *radio_status_label;
static lv_obj_t *radio_switch;
static esp_err_t save_radio_setting(bool enabled) {
  nvs_handle_t nvs;
  esp_err_t err = nvs_open("c5_settings", NVS_READWRITE, &nvs);
  if (err != ESP_OK)
    return err;
  err = nvs_set_u8(nvs, "radio", enabled ? 1 : 0);
  if (err == ESP_OK)
    err = nvs_commit(nvs);
  nvs_close(nvs);
  return err;
}

esp_err_t settings_radio_set_enabled(bool enabled) {
  bool old = c5_ui_radio_enabled;

  if (enabled && !screens_messenger_ready()) {
    esp_err_t err = screens_ensure_messenger();

    if (err != ESP_OK)
      return err;
  }

  if (!screens_messenger_ready()) {
    esp_err_t err = save_radio_setting(enabled);

    if (err == ESP_OK) {
      c5_ui_radio_enabled = enabled;

      if (!enabled)
        screens_radio_disabled();
    }

    return err;
  }

  esp_err_t err = messenger_set_radio_enabled(enabled);

  if (err == ESP_OK) {
    err = save_radio_setting(enabled);

    if (err != ESP_OK)
      messenger_set_radio_enabled(old);
  }

  c5_ui_radio_enabled = messenger_is_radio_enabled();

  if (!c5_ui_radio_enabled)
    screens_radio_disabled();

  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Radio change: %s", esp_err_to_name(err));

    return err;
  }

  ESP_LOGI(TAG, "433 MHz radio %s", enabled ? "enabled" : "disabled");

  return ESP_OK;
}

static void load_radio_setting(void) {
  nvs_handle_t nvs;
  uint8_t value = 1;
  if (nvs_open("c5_settings", NVS_READONLY, &nvs) == ESP_OK) {
    if (nvs_get_u8(nvs, "radio", &value) != ESP_OK)
      value = 1;
    nvs_close(nvs);
  }
  c5_ui_radio_enabled = value != 0;
  esp_err_t err = messenger_set_radio_enabled(c5_ui_radio_enabled);
  if (err != ESP_OK)
    ESP_LOGE(TAG, "Radio restore: %s", esp_err_to_name(err));
  c5_ui_radio_enabled = messenger_is_radio_enabled();
}
static void settings_open_page(lv_event_t *e) {
  c5_ui_render((page_t)(intptr_t)lv_event_get_user_data(e));
}
void settings_row(const char *caption, page_t destination) {
  c5_ui_button(c5_settings_scroll, caption, 0, 0, 226, 42, 0x334155,
               settings_open_page, (void *)(intptr_t)destination);
}
void settings_base(const char *title, lv_event_cb_t back) {
  c5_ui_make_header(title, true, back, false);
  c5_settings_scroll = c5_ui_make_scroller(BODY_TOP, H);
}
void settings_line(const char *value) {
  lv_obj_t *l = c5_ui_text(c5_settings_scroll, value, 0, 0, DARK, 224);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
}

static void radio_toggle(lv_event_t *e) {
  lv_obj_t *sw = lv_event_get_target(e);

  bool enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);

  esp_err_t err = settings_radio_set_enabled(enabled);

  if (err != ESP_OK) {
    if (c5_ui_radio_enabled) {
      lv_obj_add_state(sw, LV_STATE_CHECKED);
    } else {
      lv_obj_remove_state(sw, LV_STATE_CHECKED);
    }

    lv_label_set_text(radio_status_label, "Change failed; check log");

    return;
  }

  c5_ui_render(P_RADIO);
}

static void view_settings(void) {
  settings_base("Settings", c5_ui_to_home);
  settings_row(settings_wifi_enabled() ? "Wi-Fi: ON" : "Wi-Fi: OFF", P_WIFI);
  settings_row(c5_ui_radio_enabled ? "433 MHz Radio: ON" : "433 MHz Radio: OFF",
               P_RADIO);
  settings_row(bt_manager_enabled() ? "Bluetooth: ON" : "Bluetooth: OFF", P_BT);
  settings_row("Device & Profile", P_PROFILE);
  settings_row("Display", P_DISPLAY);
  settings_row("Touch", P_TOUCH);
  settings_row("Date & Time", P_DATE_TIME);
  settings_row("Storage", P_STORAGE);
  settings_row("All Sensors", P_SENSORS);
  settings_row("System", P_SYSTEM);
  settings_row("About", P_ABOUT);
}
static void view_radio(void) {
  settings_base("433 MHz Radio", c5_ui_to_settings);
  lv_obj_t *r = c5_ui_panel(c5_settings_scroll, 0, 0, 226, 55, 0xFFFFFF);
  c5_ui_text(r, "433 MHz", 8, 17, DARK, 120);
  radio_switch = lv_switch_create(r);
  lv_obj_set_size(radio_switch, 55, 30);
  lv_obj_set_pos(radio_switch, 160, 12);
  if (c5_ui_radio_enabled)
    lv_obj_add_state(radio_switch, LV_STATE_CHECKED);
  lv_obj_add_event_cb(radio_switch, radio_toggle, LV_EVENT_VALUE_CHANGED, NULL);
  radio_status_label = c5_ui_text(c5_settings_scroll,
                                  c5_ui_radio_enabled ? "Messaging enabled"
                                                      : "Messaging disabled",
                                  0, 0, DARK, 224);
  settings_line("Controls the TX and RX drivers.");
  settings_line("Frequency: 433 MHz");
  settings_line("RX: GPIO8   TX: GPIO26");
  settings_line("Modulation: ASK/OOK");
  settings_line("Switch preference saved in NVS.");
}
static void view_profile(void) {
  settings_base("Device & Profile", c5_ui_to_settings);
  char b[80];
  snprintf(b, sizeof(b), "Device ID: %ld", (long)MESSENGER_LOCAL_ID);
  settings_line(b);
  snprintf(b, sizeof(b), "Name: %s", store_get()->me_name);
  settings_line(b);
  c5_ui_button(c5_settings_scroll, "Edit name", 0, 0, 226, 42, BLUE,
               c5_ui_settings_edit_profile, NULL);
  settings_line("Device ID is managed by the messenger backend.");
}
static void view_storage(void) {
  settings_base("Storage", c5_ui_to_settings);
  char b[80];
  const store_data_t *d = store_get();
  snprintf(b, sizeof(b), "Saved messages: %u / %u", (unsigned)d->history_count,
           (unsigned)STORE_HISTORY_MAX);
  settings_line(b);
  snprintf(b, sizeof(b), "Saved contacts: %u", (unsigned)d->contact_count);
  settings_line(b);
  nvs_stats_t stats;
  if (nvs_get_stats(NULL, &stats) == ESP_OK) {
    snprintf(b, sizeof(b), "NVS entries: %u used / %u total",
             (unsigned)stats.used_entries, (unsigned)stats.total_entries);
    settings_line(b);
  }
  settings_line("Delete individual chats in MyMessage.");
  settings_row("Manage conversations", P_CHATS);
  settings_row("Manage contacts", P_CONTACTS);
}
static void reboot_confirm(lv_event_t *e) {
  (void)e;
  esp_restart();
}
static void reboot_dialog(lv_event_t *e) {
  (void)e;
  lv_obj_t *overlay = c5_ui_panel(c5_ui_root, 0, 0, W, H, 0x000000);
  lv_obj_set_style_bg_opa(overlay, LV_OPA_60, 0);
  lv_obj_add_flag(overlay, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t *dialog = c5_ui_panel(overlay, 10, 85, 220, 140, 0xFFFFFF);
  c5_ui_text(dialog, "Restart C5?", 10, 12, DARK, 200);
  c5_ui_button(dialog, "Cancel", 10, 85, 95, 40, 0x475569, ui_cancel_dialog,
               overlay);
  c5_ui_button(dialog, "Restart", 115, 85, 95, 40, 0xB91C1C, reboot_confirm,
               NULL);
}
static void view_system(void) {
  settings_base("System", c5_ui_to_settings);
  char b[80];
  snprintf(b, sizeof(b), "ESP-IDF: %s", esp_get_idf_version());
  settings_line(b);
  snprintf(b, sizeof(b), "Free heap: %lu bytes",
           (unsigned long)esp_get_free_heap_size());
  settings_line(b);
  c5_ui_button(c5_settings_scroll, "Restart device", 0, 0, 226, 42, 0xB91C1C,
               reboot_dialog, NULL);
}

static void view_sensors(void) {
  c5_ui_make_header("All Sensors", true, c5_ui_to_settings, false);
  c5_settings_scroll = c5_ui_make_scroller(BODY_TOP, H);
  c5_ui_text(c5_settings_scroll, "No sensor data available", 0, 0, DARK, 220);
  c5_ui_text(c5_settings_scroll, "Radio RX: GPIO8", 0, 0, MUTED, 220);
  c5_ui_text(c5_settings_scroll, "Radio TX: GPIO26", 0, 0, MUTED, 220);
}

static void view_about(void) {
  c5_ui_make_header("About", true, c5_ui_to_settings, false);
  c5_settings_scroll = c5_ui_make_scroller(BODY_TOP, H);
  c5_ui_text(c5_settings_scroll, "YellowBox C5", 0, 0, DARK, 220);
  c5_ui_text(c5_settings_scroll, "ESP32-C5", 0, 0, MUTED, 220);
  c5_ui_text(c5_settings_scroll, "433 MHz Messenger", 0, 0, MUTED, 220);
  c5_ui_text(c5_settings_scroll, "240 x 320 touch display", 0, 0, MUTED, 220);
}

void my_settings_init(void) {
  load_radio_setting();
  settings_wifi_init();
  esp_err_t err = night_mode_init();
  if (err != ESP_OK)
    ESP_LOGE(TAG, "Night mode init: %s", esp_err_to_name(err));
}
void my_settings_leave(page_t old, page_t next) {
  settings_display_leave(old, next);
  c5_settings_scroll = NULL;
  radio_switch = radio_status_label = NULL;
}
bool my_settings_render(page_t page) {
  switch (page) {
  case P_SETTINGS:
    view_settings();
    break;
  case P_WIFI:
    settings_wifi_create();
    break;
  case P_BT:
    settings_bt_create();
    break;
  case P_RADIO:
    view_radio();
    break;
  case P_PROFILE:
    view_profile();
    break;
  case P_DISPLAY:
    settings_display_create();
    break;
  case P_TOUCH:
    settings_touch_create();
    break;
  case P_TOUCH_CALIBRATION:
    settings_calibration_create();
    break;
  case P_DATE_TIME:
    settings_base("Date & Time", c5_ui_to_settings);
    device_clock_settings(c5_settings_scroll);
    break;
  case P_STORAGE:
    view_storage();
    break;
  case P_SYSTEM:
    view_system();
    break;
  case P_SENSORS:
    view_sensors();
    break;
  case P_ABOUT:
    view_about();
    break;
  default:
    return false;
  }
  return true;
}
