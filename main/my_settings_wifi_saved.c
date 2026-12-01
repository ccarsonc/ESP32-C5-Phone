
#include "my_settings_internal.h"
#include "my_settings_wifi_pages.h"
#include <string.h>
static lv_obj_t *page, *rows, *notice, *dialog, *info, *action;
static lv_timer_t *timer;
static net_saved_t entries[NET_SAVED_MAX];
static unsigned count;
static char selected[33];
static void refresh(lv_timer_t *t);
bool wifi_saved_visible(void) { return page != NULL; }
static void dialog_deleted(lv_event_t *e) {
  (void)e;
  dialog = info = action = NULL;
}
static void close_dialog(lv_event_t *e) {
  (void)e;
  if (dialog)
    lv_obj_delete(dialog);
}
static void page_deleted(lv_event_t *e) {
  (void)e;
  if (timer)
    lv_timer_delete(timer);
  timer = NULL;
  page = rows = notice = NULL;
}
static void close_page(lv_event_t *e) {
  (void)e;
  if (page)
    lv_obj_delete(page);
}
static void report(esp_err_t err, const char *message) {
  if (notice)
    lv_label_set_text(notice, err == ESP_OK ? message : esp_err_to_name(err));
}
static bool active(net_status_t *n, const char *ssid) {
  return n->enabled && (n->online || n->connecting || n->associated) &&
         !strcmp((char *)n->ssid, ssid);
}
static void connect_action(lv_event_t *e) {
  (void)e;
  net_status_t n = net_manager_status();
  bool a = active(&n, selected);
  esp_err_t err =
      a ? net_manager_disconnect() : net_manager_connect_saved(selected);
  close_dialog(NULL);
  report(err, a ? "Disconnected" : "Connection requested");
  refresh(NULL);
}
static void edit_action(lv_event_t *e) {
  (void)e;
  net_status_t n = net_manager_status();
  if (n.scanning || n.connecting) {
    lv_label_set_text(info, "Wi-Fi busy; try again");
    return;
  }
  close_dialog(NULL);
  wifi_credentials_open(page, selected, true, true);
}
static void delete_confirm(lv_event_t *e) {
  (void)e;
  esp_err_t err = net_manager_forget(selected);
  close_dialog(NULL);
  report(err, "Network deleted");
  refresh(NULL);
}
static lv_obj_t *make_dialog(int y, int h) {
  dialog = c5_ui_panel(page, 0, 0, W, H, 0x101827);
  lv_obj_set_scrollable(dialog, false);
  lv_obj_add_flag(dialog, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(dialog, dialog_deleted, LV_EVENT_DELETE, NULL);
  lv_obj_t *card = c5_ui_panel(dialog, 5, y, 230, h, 0xFFFFFF);
  lv_obj_set_scrollable(card, false);
  return card;
}
static void delete_action(lv_event_t *e) {
  (void)e;
  close_dialog(NULL);
  lv_obj_t *card = make_dialog(78, 164);
  c5_ui_text(card, "Forget this network?", 8, 10, DARK, 214);
  c5_ui_text(card, selected, 8, 38, MUTED, 214);
  c5_ui_button(card, "Cancel", 8, 116, 102, 36, 0x475569, close_dialog, NULL);
  c5_ui_button(card, "Delete", 120, 116, 102, 36, 0xB91C1C, delete_confirm,
               NULL);
}
static void details(lv_event_t *e) {
  unsigned i = (unsigned)(uintptr_t)lv_event_get_user_data(e);
  if (i >= count || dialog || wifi_credentials_visible())
    return;
  memcpy(selected, entries[i].ssid, 33);
  lv_obj_t *card = make_dialog(12, 296);
  c5_ui_text(card, selected, 8, 8, DARK, 214);
  info = c5_ui_text(card, "", 8, 36, MUTED, 214);
  lv_label_set_long_mode(info, LV_LABEL_LONG_WRAP);
  c5_ui_button(card, "Edit", 8, 130, 214, 34, 0x475569, edit_action, NULL);
  action = c5_ui_button(card, "Connect", 8, 170, 214, 34, BLUE, connect_action,
                        NULL);
  c5_ui_button(card, "Delete", 8, 210, 214, 34, 0xB91C1C, delete_action, NULL);
  c5_ui_button(card, "Close", 8, 250, 214, 34, 0x475569, close_dialog, NULL);
  refresh(NULL);
}
static void refresh(lv_timer_t *t) {
  (void)t;
  if (!page)
    return;
  net_saved_t next[NET_SAVED_MAX] = {0};
  unsigned n = net_manager_saved(next);
  net_status_t st = net_manager_status();
  static int old_active;
  static bool old_online;
  int a = -1;
  for (unsigned i = 0; i < n; i++)
    if (active(&st, (char *)next[i].ssid))
      a = i;
  if (count != n || memcmp(entries, next, sizeof(entries)) || old_active != a ||
      old_online != st.online) {
    count = n;
    memcpy(entries, next, sizeof(entries));
    old_active = a;
    old_online = st.online;
    lv_obj_clean(rows);
    if (!n)
      c5_ui_text(rows, "No saved networks", 0, 0, MUTED, 218);
    for (unsigned i = 0; i < n; i++) {
      lv_obj_t *r = c5_ui_panel(rows, 0, 0, 218, 40, 0xFFFFFF);
      lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_event_cb(r, details, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
      c5_ui_text(r, (char *)entries[i].ssid, 6, 2, DARK, 206);
      c5_ui_text(
          r, (int)i == a ? (st.online ? "Connected" : "Connecting") : "Saved",
          6, 20, (int)i == a && st.online ? 0x15803D : MUTED, 206);
    }
  }
  if (info) {
    int i = -1;
    for (unsigned j = 0; j < n; j++)
      if (!strcmp(selected, (char *)entries[j].ssid))
        i = j;
    if (i < 0) {
      lv_label_set_text(info, "Network no longer saved");
      lv_obj_add_state(action, LV_STATE_DISABLED);
      return;
    }
    bool target = active(&st, selected);
    const char *security =
        entries[i].authmode == WIFI_AUTH_OPEN ? "Open" : "Secured";
    if (target && st.online)
      lv_label_set_text_fmt(info,
                            "Status: Connected\nSecurity: %s\nIP: " IPSTR
                            "\nSignal: %d dBm\nChannel: %u",
                            security, IP2STR(&st.ip.ip), (int)st.ap.rssi,
                            (unsigned)st.ap.primary);
    else
      lv_label_set_text_fmt(info,
                            "Status: %s\nSecurity: %s\nIP: --\nSignal: --",
                            !st.enabled ? "Wi-Fi off"
                            : target    ? "Connecting"
                                        : "Disconnected",
                            security);
    lv_label_set_text(lv_obj_get_child(action, 0),
                      target ? "Disconnect" : "Connect");
    if (!st.enabled || st.scanning)
      lv_obj_add_state(action, LV_STATE_DISABLED);
    else
      lv_obj_remove_state(action, LV_STATE_DISABLED);
  }
}
void wifi_saved_open(lv_event_t *e) {
  (void)e;
  if (page || wifi_credentials_visible())
    return;
  page = c5_ui_panel(c5_ui_root, 0, 0, W, H, BG);
  lv_obj_set_scrollable(page, false);
  lv_obj_add_flag(page, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_align(page, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_obj_move_foreground(page);
  lv_obj_add_event_cb(page, page_deleted, LV_EVENT_DELETE, NULL);
  c5_ui_button(page, "<  Saved networks", 5, 5, W - 10, 36, BLUE, close_page,
               NULL);
  notice = c5_ui_text(page, "Up to 5 networks", 8, 46, MUTED, W - 16);
  rows = c5_ui_panel(page, 7, 70, 226, H - 76, BG);
  lv_obj_set_flex_flow(rows, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(rows, 4, 0);
  lv_obj_set_scrollable(rows, true);
  count = UINT32_MAX;
  timer = lv_timer_create(refresh, 300, NULL);
  refresh(NULL);
}

void wifi_saved_close(void) { close_page(NULL); }
