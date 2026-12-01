
#include "my_settings_internal.h"
#include "my_settings_wifi_pages.h"
#include <string.h>
static lv_obj_t *dialog, *password, *keyboard, *dialog_status, *ssid_input,
    *symbols_button;
static bool extra_symbols, editing_saved;
static wifi_ap_record_t selected;
static lv_obj_t *parent_page;
#define enabled net_manager_enabled()
/* Custom keyboard page: all printable ASCII punctuation is available. */
static const char *symbol_map[] = {"!",          "@",
                                   "#",          "$",
                                   "%",          "^",
                                   "&",          "*",
                                   "\n",         "(",
                                   ")",          "-",
                                   "_",          "=",
                                   "+",          "[",
                                   "]",          "\n",
                                   "{",          "}",
                                   "<",          ">",
                                   "\\",         "|",
                                   "/",          "?",
                                   "\n",         ":",
                                   ";",          "\"",
                                   "'",          "`",
                                   "~",          ".",
                                   ",",          "\n",
                                   " ",          LV_SYMBOL_BACKSPACE,
                                   LV_SYMBOL_OK, ""};
static const lv_buttonmatrix_ctrl_t symbol_ctrl[] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 4, 2, 2};

static void dialog_deleted(lv_event_t *e) {
  (void)e;
  dialog = password = keyboard = dialog_status = ssid_input = symbols_button =
      NULL;
  extra_symbols = false;
  editing_saved = false;
}
static void close_dialog(lv_event_t *e) {
  (void)e;
  if (dialog)
    lv_obj_delete(dialog);
}
bool wifi_credentials_visible(void) { return dialog != NULL; }
static void connect_selected(lv_event_t *e) {
  (void)e;
  const char *pass = password ? lv_textarea_get_text(password) : "";
  const char *ssid =
      ssid_input ? lv_textarea_get_text(ssid_input) : (char *)selected.ssid;
  bool secured = ssid_input || editing_saved
                     ? *pass != 0
                     : selected.authmode != WIFI_AUTH_OPEN;
  esp_err_t err = editing_saved ? net_manager_edit(ssid, pass)
                                : net_manager_connect(ssid, pass, secured);
  if (err != ESP_OK) {
    lv_label_set_text(dialog_status, err == ESP_ERR_INVALID_ARG
                                         ? "Check SSID/password length"
                                         : esp_err_to_name(err));
    return;
  }
  close_dialog(NULL);
}
static void show_keyboard(lv_event_t *e) {
  lv_obj_t *target = lv_event_get_current_target(e);
  if (!keyboard || (target != password && target != ssid_input))
    return;
  lv_keyboard_set_textarea(keyboard, target);
  lv_obj_set_hidden(keyboard, false);
  lv_obj_set_hidden(symbols_button, false);
}

static void keyboard_event(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
    lv_obj_set_hidden(keyboard, true);
    lv_obj_set_hidden(symbols_button, true);
  }
}

static void toggle_symbols(lv_event_t *e) {
  (void)e;
  if (!keyboard)
    return;
  extra_symbols = lv_keyboard_get_mode(keyboard) != LV_KEYBOARD_MODE_USER_1;
  lv_keyboard_set_mode(keyboard, extra_symbols ? LV_KEYBOARD_MODE_USER_1
                                               : LV_KEYBOARD_MODE_TEXT_LOWER);
  lv_obj_t *label = lv_obj_get_child(symbols_button, 0);
  if (label)
    lv_label_set_text(label,
                      extra_symbols ? "ABC - Letters" : "Extra symbols (^)");
}

static lv_obj_t *credential_field(lv_obj_t *card, int y, const char *hint,
                                  unsigned max_len, bool secret) {
  lv_obj_t *ta = lv_textarea_create(card);
  lv_obj_set_pos(ta, 8, y);
  lv_obj_set_size(ta, 214, 34);
  lv_textarea_set_one_line(ta, true);
  lv_textarea_set_password_mode(ta, secret);
  lv_textarea_set_max_length(ta, max_len);
  lv_textarea_set_placeholder_text(ta, hint);
  lv_obj_add_event_cb(ta, show_keyboard, LV_EVENT_CLICKED, NULL);
  lv_obj_add_event_cb(ta, show_keyboard, LV_EVENT_FOCUSED, NULL);
  return ta;
}

static void toggle_password(lv_event_t *e) {
  if (!password)
    return;
  bool hidden = lv_textarea_get_password_mode(password);
  lv_textarea_set_password_mode(password, !hidden);
  lv_obj_t *label = lv_obj_get_child(lv_event_get_current_target(e), 0);
  if (label)
    lv_label_set_text(label, hidden ? "Hide" : "Show");
}

static void create_credential_dialog(bool manual) {
  if (dialog)
    return;
  dialog = c5_ui_panel(parent_page, 0, 0, W, H, 0x101827);
  lv_obj_add_event_cb(dialog, dialog_deleted, LV_EVENT_DELETE, NULL);
  lv_obj_add_flag(dialog, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_scrollable(dialog, false);
  lv_obj_align(dialog, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_obj_move_foreground(dialog);
  lv_obj_t *card = c5_ui_panel(dialog, 5, 4, 230, 151, 0xFFFFFF);
  lv_obj_set_scrollable(card, false);
  bool secured = manual || editing_saved || selected.authmode != WIFI_AUTH_OPEN;
  c5_ui_text(card, manual ? "Enter network manually" : (char *)selected.ssid, 8,
             3, DARK, 214);
  dialog_status =
      c5_ui_text(card,
                 (manual || editing_saved) ? "Empty password = open Wi-Fi"
                 : secured                 ? "Enter Wi-Fi password"
                                           : "Open network",
                 8, 21, MUTED, 214);
  if (manual)
    ssid_input = credential_field(card, 43, "Network name (SSID)", 32, false);
  if (secured) {
    int y = manual ? 79 : 53;
    password = credential_field(card, y, "Password", 63, true);
    lv_obj_set_width(password, 151);
    c5_ui_button(card, "Show", 163, y, 59, 34, 0x475569, toggle_password, NULL);
  }
  c5_ui_button(card, "Cancel", 8, 116, 100, 32, 0x475569, close_dialog, NULL);
  c5_ui_button(card, editing_saved ? (enabled ? "Join" : "Save") : "Connect",
               120, 116, 102, 32, BLUE, connect_selected, NULL);
  if (secured) {
    symbols_button = c5_ui_button(dialog, "Extra symbols (^)", 5, 158, W - 10,
                                  27, 0x475569, toggle_symbols, NULL);
    keyboard = lv_keyboard_create(dialog);
    lv_obj_set_size(keyboard, W, H - 188);
    lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_scrollable(keyboard, false);
    lv_obj_set_style_pad_all(keyboard, 3, 0);
    lv_obj_set_style_pad_row(keyboard, 3, 0);
    lv_obj_set_style_pad_column(keyboard, 2, 0);
    lv_obj_set_style_text_font(keyboard, &lv_font_montserrat_12, LV_PART_ITEMS);
    lv_keyboard_set_map(keyboard, LV_KEYBOARD_MODE_USER_1, symbol_map,
                        symbol_ctrl);
    lv_keyboard_set_mode(keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_keyboard_set_textarea(keyboard, manual ? ssid_input : password);
    lv_obj_add_event_cb(keyboard, keyboard_event, LV_EVENT_ALL, NULL);
  }
}

void wifi_credentials_open(lv_obj_t *parent, const char *ssid, bool secured,
                           bool edit) {
  if (dialog)
    return;
  parent_page = parent;
  memset(&selected, 0, sizeof(selected));
  if (ssid)
    memcpy(selected.ssid, ssid, strnlen(ssid, 32));
  selected.authmode = secured ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
  editing_saved = edit;
  create_credential_dialog(!ssid);
  if (edit && password) {
    char pass[65];
    if (net_manager_password(ssid, pass) == ESP_OK)
      lv_textarea_set_text(password, pass);
    memset(pass, 0, sizeof(pass));
  }
}

void wifi_credentials_close(void) { close_dialog(NULL); }
