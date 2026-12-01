#include "my_settings_wifi.h"
#include "my_settings_internal.h"
#include "my_settings_wifi_pages.h"
#include <stdio.h>
#include <string.h>
#define AP_MAX 24
static wifi_ap_record_t aps[AP_MAX];
static unsigned ap_count;
static uint32_t revision;
static bool requested;
static lv_obj_t *status, *controls, *network_list, *scan_button, *manual_button,
    *sw;
static lv_timer_t *timer;
static char error[96];
void settings_wifi_init(void) { net_manager_init(); }
bool settings_wifi_enabled(void) { return net_manager_enabled(); }
static void open_network(lv_event_t *e) {
  unsigned i = (unsigned)(uintptr_t)lv_event_get_user_data(e);
  net_status_t n = net_manager_status();
  if (i < ap_count && n.enabled && !n.scanning && !n.connecting)
    wifi_credentials_open(c5_ui_root, (char *)aps[i].ssid,
                          aps[i].authmode != WIFI_AUTH_OPEN, false);
}
static void open_manual(lv_event_t *e) {
  (void)e;
  net_status_t n = net_manager_status();
  if (n.enabled && !n.scanning && !n.connecting)
    wifi_credentials_open(c5_ui_root, NULL, true, false);
}
static void populate_list(void) {
  lv_obj_clean(network_list);
  if (!ap_count) {
    c5_ui_text(network_list, "No networks found", 0, 0, MUTED, 214);
    return;
  }
  for (unsigned i = 0; i < ap_count; ++i) {
    if (!aps[i].ssid[0])
      continue;
    lv_obj_t *row = c5_ui_panel(network_list, 0, 0, 218, 48, 0xFFFFFF);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(row, open_network, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)i);
    c5_ui_text(row, (char *)aps[i].ssid, 6, 4, DARK, 204);
    char details[64];
    snprintf(details, sizeof(details), "%s  %d dBm",
             aps[i].authmode == WIFI_AUTH_OPEN ? "Open" : "Secured",
             (int)aps[i].rssi);
    c5_ui_text(row, details, 6, 25, MUTED, 204);
  }
}

static void start_scan(lv_event_t *e) {
  (void)e;
  requested = true;
  esp_err_t err = net_manager_scan();
  if (err != ESP_OK)
    snprintf(error, sizeof(error), "%s", esp_err_to_name(err));
  else {
    error[0] = 0;
    lv_obj_clean(network_list);
    c5_ui_text(network_list, "Searching networks...", 0, 0, MUTED, 214);
  }
}
static void poll(lv_timer_t *t) {
  (void)t;
  net_status_t n = net_manager_status();
  uint32_t rev = revision;
  esp_err_t err = ESP_OK;
  if (!n.scanning) {
    ap_count = net_manager_scan_results(aps, AP_MAX, &rev, &err);
    if (rev != revision) {
      revision = rev;
      populate_list();
      if (err != ESP_OK)
        snprintf(error, sizeof(error), "%s", esp_err_to_name(err));
    }
  }
  lv_obj_set_hidden(controls, !n.enabled);
  if (n.enabled)
    lv_obj_add_state(sw, LV_STATE_CHECKED);
  else
    lv_obj_remove_state(sw, LV_STATE_CHECKED);
  if (n.enabled && !n.scanning && !n.connecting) {
    lv_obj_remove_state(scan_button, LV_STATE_DISABLED);
    lv_obj_remove_state(manual_button, LV_STATE_DISABLED);
    if (!requested && !wifi_saved_visible() && !wifi_credentials_visible())
      start_scan(NULL);
  } else {
    lv_obj_add_state(scan_button, LV_STATE_DISABLED);
    lv_obj_add_state(manual_button, LV_STATE_DISABLED);
  }
  if (!n.enabled)
    lv_label_set_text(status, "Wi-Fi disabled");
  else if (n.connecting)
    lv_label_set_text_fmt(status, "%s (%d/%d)",
                          n.associated ? "Waiting for IP" : "Connecting",
                          n.attempt ? n.attempt : 1, NET_CONNECT_ATTEMPTS);
  else if (n.failed)
    lv_label_set_text_fmt(status, "Connection failed (%d): %s", n.reason,
                          esp_err_to_name(n.error));
  else if (n.online)
    lv_label_set_text_fmt(status, "Connected: %.32s\nIP: " IPSTR "%s",
                          (char *)n.ssid, IP2STR(&n.ip.ip),
                          n.save_error != ESP_OK ? "\nCredentials not saved"
                                                 : "");
  else if (error[0])
    lv_label_set_text(status, error);
  else
    lv_label_set_text(status, "Enabled - not connected");
}
static void toggle(lv_event_t *e) {
  bool on = lv_obj_has_state(lv_event_get_current_target(e), LV_STATE_CHECKED);
  esp_err_t err = net_manager_set_enabled(on);
  error[0] = 0;
  if (err != ESP_OK)
    snprintf(error, sizeof(error), "%s", esp_err_to_name(err));
  requested = false;
  poll(NULL);
}
static void page_deleted(lv_event_t *e) {
  (void)e;
  wifi_credentials_close();
  wifi_saved_close();
  if (timer)
    lv_timer_delete(timer);
  timer = NULL;
  status = controls = network_list = scan_button = manual_button = sw = NULL;
}
void settings_wifi_create(void) {
  settings_base("Wi-Fi", c5_ui_to_settings);
  requested = false;
  revision = UINT32_MAX;
  error[0] = 0;
  lv_obj_t *row = c5_ui_panel(c5_settings_scroll, 0, 0, 226, 55, 0xFFFFFF);
  c5_ui_text(row, "Wi-Fi", 8, 17, DARK, 120);
  sw = lv_switch_create(row);
  lv_obj_set_size(sw, 55, 30);
  lv_obj_set_pos(sw, 160, 12);
  status = c5_ui_text(c5_settings_scroll, "", 0, 0, DARK, 224);
  lv_label_set_long_mode(status, LV_LABEL_LONG_WRAP);
  c5_ui_button(c5_settings_scroll, "Saved networks", 0, 0, 226, 36, 0x475569,
               wifi_saved_open, NULL);
  controls = c5_ui_panel(c5_settings_scroll, 0, 0, 226, LV_SIZE_CONTENT, BG);
  lv_obj_set_flex_flow(controls, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(controls, 5, 0);
  manual_button = c5_ui_button(controls, "Enter manually", 0, 0, 226, 36,
                               0x475569, open_manual, NULL);
  scan_button = c5_ui_button(controls, "Scan networks", 0, 0, 226, 36, BLUE,
                             start_scan, NULL);
  network_list = c5_ui_panel(controls, 0, 0, 226, LV_SIZE_CONTENT, BG);
  lv_obj_set_flex_flow(network_list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(network_list, 4, 0);
  lv_obj_add_event_cb(sw, toggle, LV_EVENT_VALUE_CHANGED, NULL);
  lv_obj_add_event_cb(c5_settings_scroll, page_deleted, LV_EVENT_DELETE, NULL);
  timer = lv_timer_create(poll, 300, NULL);
  poll(NULL);
}
