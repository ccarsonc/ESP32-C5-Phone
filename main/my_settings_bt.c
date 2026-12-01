#include "my_settings_bt.h"
#include "my_settings_internal.h"
#include "bt_manager.h"
#include "esp_mac.h"
#include <stdio.h>

static lv_obj_t *sw, *status;
static lv_timer_t *timer;
static void refresh(lv_timer_t *t) {
    (void)t;
    if (bt_manager_enabled()) lv_obj_add_state(sw, LV_STATE_CHECKED);
    else lv_obj_remove_state(sw, LV_STATE_CHECKED);
    lv_label_set_text(status, bt_manager_status());
}
static void changed(lv_event_t *e) {
    bool on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    (void)bt_manager_set_enabled(on);
    refresh(NULL);
}
static void deleted(lv_event_t *e) {
    (void)e;
    if (timer) lv_timer_delete(timer);
    timer = NULL; sw = NULL; status = NULL;
}
void settings_bt_create(void) {
    settings_base("Bluetooth", c5_ui_to_settings);
    lv_obj_t *row = c5_ui_panel(c5_settings_scroll, 0, 0, 226, 58, 0xFFFFFF);
    c5_ui_text(row, "Bluetooth", 8, 20, DARK, 140);
    sw = lv_switch_create(row);
    lv_obj_set_size(sw, 55, 30);
    lv_obj_set_pos(sw, 160, 14);
    status = c5_ui_text(c5_settings_scroll, "", 0, 0, DARK, 224);
    lv_label_set_long_mode(status, LV_LABEL_LONG_WRAP);
    settings_line("Device: " BT_DEVICE_NAME);
    settings_line("Type: Bluetooth Low Energy");
    settings_line("Host: NimBLE");
    uint8_t mac[6];
    char address[48];
    if (esp_read_mac(mac, ESP_MAC_BT) == ESP_OK) {
        snprintf(address, sizeof(address), "BT MAC: %02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        settings_line(address);
    } else settings_line("BT MAC unavailable");
    settings_line("Advertising and pairing not configured.");
    refresh(NULL);
    lv_obj_add_event_cb(sw, changed, LV_EVENT_VALUE_CHANGED, NULL);
    timer = lv_timer_create(refresh, 500, NULL);
    lv_obj_add_event_cb(c5_settings_scroll, deleted, LV_EVENT_DELETE, NULL);
}
