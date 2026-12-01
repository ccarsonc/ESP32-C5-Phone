#include "screens.h"
#include "device_clock.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lock_screen.h"
#include "lvgl.h"
#include "messenger.hpp"
#include "messenger_store.h"
#include "my_bluetooth.h"
#include "my_home.h"
#include "my_settings.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mjpeg_player.hpp"

static const char *TAG = "C5_UI";
static page_t page;
static bool lock_transition;
static bool store_ready, messenger_ready, settings_ready;

static void ensure_store(void) {
  if (!store_ready) {
    store_init();
    store_ready = true;
  }
}

esp_err_t screens_ensure_messenger(void) {
  if (messenger_ready)
    return ESP_OK;
  ensure_store();
  esp_err_t err = messenger_init();
  if (err == ESP_OK) {
    messenger_ready = true;
    ESP_LOGI(TAG, "Messenger initialized on demand");
  } else {
    ESP_LOGE(TAG, "Messenger init: %s", esp_err_to_name(err));
  }
  return err;
}

bool screens_messenger_ready(void) { return messenger_ready; }

static bool messenger_page(page_t p) {
  switch (p) {
  case P_CHATS:
  case P_CONTACTS:
  case P_THREAD:
  case P_EDIT:
  case P_NEW:
  case P_SEARCH:
  case P_DEVICE:
  case P_REQUEST:
    return true;
  default:
    return false;
  }
}
static bool screen_locked(void) {
  return page == P_LOCK_SCREEN || page == P_LOCK_SCREEN_OFF;
}
static int32_t peer = 1, editing_id = 0;
static bool edit_me = false, keyboard_open = false, shift = false,
            number_mode = false;
lv_obj_t *c5_ui_root;
static lv_obj_t *scroll_area, *composer, *message_input, *keyboard, *edit_name,
    *edit_id, *active_input, *notice;
static char draft[MESSENGER_MAX_TEXT + 1];
static char fallback_name[32];
static char banner[56];
#define FOUND_MAX 16
static int32_t found_ids[FOUND_MAX];
static size_t found_count;
static int32_t selected_id;
static int32_t incoming_request_id;
static bool outgoing_pair_pending;
static bool edit_from_settings;
/* Can also be checked by the backend before sending/receiving. */
bool screens_radio_enabled(void) { return c5_ui_radio_enabled; }

static void card(int32_t id, const char *preview, lv_obj_t *parent,
                 bool editable);

static const char *name_of(int32_t id) {
  return store_contact_name(id, fallback_name, sizeof(fallback_name));
}

static void draw_keyboard(bool show);
static void send_message(lv_event_t *e);
void c5_ui_to_new(lv_event_t *e) {
  (void)e;
  keyboard_open = false;
  c5_ui_render(P_NEW);
}
static void to_search(lv_event_t *e);
static void open_devices(lv_event_t *e);
static void open_device(lv_event_t *e);
static void pair_selected(lv_event_t *e);
static void start_selected(lv_event_t *e);
static void save_selected(lv_event_t *e);
static void request_accept(lv_event_t *e);
static void request_deny(lv_event_t *e);
static void incoming_open(lv_event_t *e) {
  (void)e;
  keyboard_open = false;
  c5_ui_render(P_REQUEST);
}

void c5_ui_to_home(lv_event_t *e) {
  (void)e;
  keyboard_open = false;
  c5_ui_render(P_HOME);
}

static void mjpeg_back_home(void) { c5_ui_render(P_HOME); }

void c5_ui_to_mjpeg(lv_event_t *e) {
  (void)e;
  keyboard_open = false;
  c5_ui_render(P_MJPEG);
}

void c5_ui_to_settings(lv_event_t *e) {
  (void)e;
  c5_ui_render(P_SETTINGS);
}

void c5_ui_to_chats(lv_event_t *e) {
  (void)e;
  keyboard_open = false;
  c5_ui_render(P_CHATS);
}
static void to_contacts(lv_event_t *e) {
  (void)e;
  keyboard_open = false;
  c5_ui_render(P_CONTACTS);
}
static void open_thread(lv_event_t *e) {
  peer = (int32_t)(intptr_t)lv_event_get_user_data(e);
  draft[0] = 0;
  keyboard_open = false;
  c5_ui_render(P_THREAD);
}
static void edit_new(lv_event_t *e) {
  (void)e;
  edit_me = false;
  editing_id = 0;
  keyboard_open = true;
  c5_ui_render(P_EDIT);
}
static void edit_self(lv_event_t *e) {
  (void)e;
  edit_me = true;
  editing_id = MESSENGER_LOCAL_ID;
  keyboard_open = true;
  c5_ui_render(P_EDIT);
}
static void edit_contact(lv_event_t *e) {
  edit_me = false;
  editing_id = (int32_t)(intptr_t)lv_event_get_user_data(e);
  keyboard_open = true;
  c5_ui_render(P_EDIT);
}
static void nav_bar(bool contacts_active) {
  c5_ui_panel(c5_ui_root, 0, NAV_Y, W, H - NAV_Y, 0xFFFFFF);
  c5_ui_button(c5_ui_root, "Chats", 5, 284, 111, 32,
               contacts_active ? 0x475569 : BLUE, c5_ui_to_chats, NULL);
  c5_ui_button(c5_ui_root, "Contacts", 124, 284, 111, 32,
               contacts_active ? BLUE : 0x475569, to_contacts, NULL);
}
static void delete_chat_confirm(lv_event_t *e) {
  int32_t id = (int32_t)(intptr_t)lv_event_get_user_data(e);

  esp_err_t err = store_delete_chat(id);

  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Delete chat failed: %s", esp_err_to_name(err));
    return;
  }

  draft[0] = '\0';
  keyboard_open = false;

  ESP_LOGI(TAG, "Deleted conversation: %ld", (long)id);

  c5_ui_render(P_CHATS);
}

static void delete_chat(lv_event_t *e) {
  int32_t id = (int32_t)(intptr_t)lv_event_get_user_data(e);

  lv_obj_t *overlay = c5_ui_panel(c5_ui_root, 0, 0, W, H, 0x000000);

  lv_obj_set_style_bg_opa(overlay, LV_OPA_60, 0);

  lv_obj_t *dialog = c5_ui_panel(overlay, 10, 85, 220, 150, 0xFFFFFF);

  lv_obj_set_style_radius(dialog, 12, 0);

  c5_ui_text(dialog, "Delete Chat?", 10, 10, DARK, 200);

  c5_ui_text(dialog, "All messages in this chat will be deleted.", 10, 40,
             MUTED, 200);

  c5_ui_button(dialog, "Cancel", 10, 104, 95, 35, 0x475569, ui_cancel_dialog,
               overlay);

  c5_ui_button(dialog, "Delete", 115, 104, 95, 35, 0xB91C1C,
               delete_chat_confirm, (void *)(intptr_t)id);
}
static void view_chats(void) {
  c5_ui_make_header("MyMessage", true, c5_ui_to_home, true);
  c5_ui_text(c5_ui_root, "Conversations", 9, 70, DARK, 130);
  c5_ui_button(c5_ui_root, "Devices", 155, 66, 79, 30, 0x475569, open_devices,
               NULL);
  scroll_area = c5_ui_make_scroller(101, NAV_Y);
  const store_data_t *d = store_get();
  int32_t ids[STORE_HISTORY_MAX];
  size_t count = 0;
  /* Most recent conversation first; each peer appears just once. */
  for (int i = (int)d->history_count - 1; i >= 0; i--) {
    int32_t id = d->history[i].peer;
    bool seen = false;
    for (size_t j = 0; j < count; j++)
      if (ids[j] == id) {
        seen = true;
        break;
      }
    if (seen)
      continue;
    ids[count++] = id;
    const store_message_t *last = &d->history[i];
    char preview[MESSENGER_MAX_TEXT + 8];
    snprintf(preview, sizeof(preview), "%s%s", last->outgoing ? "You: " : "",
             last->text);
    card(id, preview, scroll_area, false);
  }
  if (!count)
    c5_ui_text(scroll_area, "No conversations yet. Tap + New.", 5, 8, MUTED,
               215);
  if (incoming_request_id > 0) {
    c5_ui_button(c5_ui_root, "Pair request! Tap to review", 5, 253, 230, 27,
                 0xB45309, incoming_open, NULL);
  }
  nav_bar(false);
}

static void card(int32_t id, const char *preview, lv_obj_t *parent,
                 bool editable) {
  bool is_chat = page == P_CHATS;
  bool has_action = editable || is_chat;

  lv_obj_t *row = lv_obj_create(parent);

  lv_obj_set_width(row, 228);
  lv_obj_set_height(row, 57);

  lv_obj_set_style_bg_color(row, lv_color_hex(0xFFFFFF), 0);

  lv_obj_set_style_border_width(row, 0, 0);
  lv_obj_set_style_radius(row, 8, 0);
  lv_obj_set_style_pad_all(row, 0, 0);
  lv_obj_set_style_shadow_width(row, 0, 0);

  lv_obj_set_scrollable(row, false);

  lv_obj_add_event_cb(row, open_thread, LV_EVENT_CLICKED, (void *)(intptr_t)id);

  c5_ui_text(row, name_of(id), 9, 7, DARK, has_action ? 148 : 204);

  lv_obj_t *p = c5_ui_text(row, preview, 9, 32, MUTED, has_action ? 147 : 205);

  lv_obj_set_style_text_font(p, &lv_font_montserrat_12, 0);

  if (editable) {
    c5_ui_button(row, "Edit", 168, 12, 52, 32, 0x475569, edit_contact,
                 (void *)(intptr_t)id);
  } else if (is_chat) {
    lv_obj_t *del = c5_ui_button(row, LV_SYMBOL_TRASH, 168, 12, 52, 32,
                                 0xB91C1C, delete_chat, (void *)(intptr_t)id);

    lv_obj_set_event_bubble(del, false);
  }
}

static void view_contacts(void) {
  c5_ui_make_header("Contacts", true, c5_ui_to_chats, false);
  c5_ui_button(c5_ui_root, "+ Add", 164, 68, 70, 30, BLUE, edit_new, NULL);
  scroll_area = c5_ui_make_scroller(103, NAV_Y);
  const store_data_t *d = store_get();
  card(MESSENGER_LOCAL_ID, "Your local profile", scroll_area, false);
  /* Me is editable; not a radio recipient. */
  lv_obj_t *me = lv_obj_get_child(scroll_area, 0);
  lv_obj_remove_event_cb_with_user_data(me, open_thread,
                                        (void *)(intptr_t)MESSENGER_LOCAL_ID);
  lv_obj_add_event_cb(me, edit_self, LV_EVENT_CLICKED, NULL);
  c5_ui_button(me, "Edit", 168, 12, 52, 32, 0x475569, edit_self, NULL);
  for (size_t i = 0; i < d->contact_count; i++) {
    char sub[32];
    snprintf(sub, sizeof(sub), "Device ID: %ld", (long)d->contacts[i].id);
    card(d->contacts[i].id, sub, scroll_area, true);
  }
  card(MESSENGER_BROADCAST_ID, "Send to all devices", scroll_area, false);
  nav_bar(true);
}

static void refresh_thread(void) {
  if (!scroll_area)
    return;
  lv_obj_clean(scroll_area);
  const store_data_t *d = store_get();
  bool any = false;
  for (size_t i = 0; i < d->history_count; i++) {
    const store_message_t *m = &d->history[i];
    if (m->peer != peer)
      continue;
    any = true;
    lv_obj_t *b = lv_obj_create(scroll_area);
    lv_obj_set_width(b, 215);
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(
        b, lv_color_hex(m->outgoing ? 0xDCEAFE : 0xFFFFFF), 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_radius(b, 9, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 6, 0);
    lv_obj_set_scrollable(b, false);
    char who[32];
    snprintf(who, sizeof(who), "%s",
             m->outgoing ? store_get()->me_name : name_of(m->sender));
    lv_obj_t *l = c5_ui_text(b, who, 0, 0, MUTED, 195);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
    l = c5_ui_text(b, m->text, 0, 0, DARK, 195);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(b, 3, 0);
  }
  if (!any)
    c5_ui_text(scroll_area, "No messages yet", 6, 10, MUTED, 200);
  lv_obj_update_layout(scroll_area);
  lv_obj_scroll_to_y(scroll_area, LV_COORD_MAX, LV_ANIM_OFF);
}

static void input_click(lv_event_t *e) {
  active_input = lv_event_get_target(e);
  keyboard_open = true;
  draw_keyboard(true);
}

static void view_thread(void) {
  c5_ui_make_header(name_of(peer), true, c5_ui_to_chats, false);
  scroll_area = c5_ui_make_scroller(BODY_TOP, keyboard_open ? KEY_Y - COMPOSE_H
                                                            : H - COMPOSE_H);
  composer = c5_ui_panel(c5_ui_root, 0,
                         keyboard_open ? KEY_Y - COMPOSE_H : H - COMPOSE_H, W,
                         COMPOSE_H, 0xFFFFFF);
  message_input = lv_textarea_create(composer);
  lv_obj_set_pos(message_input, 4, 3);
  lv_obj_set_size(message_input, 166, 36);
  lv_textarea_set_one_line(message_input, true);
  lv_textarea_set_max_length(message_input, MESSENGER_MAX_TEXT);
  lv_textarea_set_placeholder_text(message_input, "Message...");
  lv_obj_set_style_pad_all(message_input, 5, 0);
  lv_textarea_set_text(message_input, draft);
  lv_obj_add_event_cb(message_input, input_click, LV_EVENT_CLICKED, NULL);
  c5_ui_button(composer, "Send", 174, 3, 62, 36, BLUE, send_message, NULL);
  keyboard = c5_ui_panel(c5_ui_root, 0, KEY_Y, W, KEY_H, 0xCBD5E1);
  active_input = message_input;
  refresh_thread();
  draw_keyboard(keyboard_open);
}

static void kb_key(lv_event_t *e);

static char key_chars[2][3][10][2];

static void key(lv_obj_t *parent, const char *caption, const char *data, int x,
                int y, int w, int h, bool action) {
  lv_obj_t *b =
      c5_ui_button(parent, caption, x, y, w, h, action ? 0x64748B : 0xFFFFFF,
                   kb_key, (void *)data);
  if (!action)
    lv_obj_set_style_text_color(lv_obj_get_child(b, 0), lv_color_hex(DARK), 0);
}
static void draw_keyboard(bool show) {
  keyboard_open = show;
  if (!keyboard)
    return;
  lv_obj_set_hidden(keyboard, !show);
  if (page == P_THREAD && composer && scroll_area) {
    int bottom = show ? KEY_Y - COMPOSE_H : H - COMPOSE_H;
    lv_obj_set_y(composer, bottom);
    lv_obj_set_height(scroll_area, bottom - BODY_TOP);
  }
  if (!show)
    return;
  lv_obj_clean(keyboard);
  const char *alpha[] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
  const char *digits[] = {"1234567890", "@#$%&*-+()", "!?/.:;,='\""};
  for (int r = 0; r < 3; r++) {
    const char *row = number_mode ? digits[r] : alpha[r];
    int n = (int)strlen(row);
    int kw = (W - 4 - 2 * (n - 1)) / n;
    int start = (W - (kw * n + 2 * (n - 1))) / 2;
    for (int i = 0; i < n; i++) {
      char *buf = key_chars[number_mode ? 1 : 0][r][i];
      buf[0] = row[i];
      buf[1] = 0;
      char cap[2] = {row[i], 0};
      if (shift && !number_mode && cap[0] >= 'a' && cap[0] <= 'z')
        cap[0] -= 32;
      key(keyboard, cap, buf, start + i * (kw + 2), 3 + r * 31, kw, 28, false);
    }
  }
  key(keyboard, number_mode ? "ABC" : "123", "MODE", 2, 98, 40, 29, true);
  key(keyboard, "Shift", "SHIFT", 44, 98, 42, 29, true);
  key(keyboard, "Space", "SPACE", 88, 98, 65, 29, true);
  key(keyboard, "Del", "DEL", 155, 98, 37, 29, true);
  key(keyboard, page == P_THREAD ? "Send" : "Done",
      page == P_THREAD ? "SEND" : "DONE", 194, 98, 44, 29, true);
}
static void kb_redraw(void *p) {
  (void)p;
  draw_keyboard(true);
}
static void kb_key(lv_event_t *e) {
  const char *s = (const char *)lv_event_get_user_data(e);
  if (!active_input || !s)
    return;
  if (!strcmp(s, "MODE")) {
    number_mode = !number_mode;
    lv_async_call(kb_redraw, NULL);
    return;
  }
  if (!strcmp(s, "SHIFT")) {
    shift = !shift;
    lv_async_call(kb_redraw, NULL);
    return;
  }
  if (!strcmp(s, "DEL")) {
    lv_textarea_delete_char(active_input);
    return;
  }
  if (!strcmp(s, "SPACE")) {
    lv_textarea_add_text(active_input, " ");
    return;
  }
  if (!strcmp(s, "SEND")) {
    send_message(NULL);
    return;
  }
  if (!strcmp(s, "DONE")) {
    draw_keyboard(false);
    return;
  }
  char letter[2] = {s[0], 0};
  if (shift && letter[0] >= 'a' && letter[0] <= 'z')
    letter[0] -= 32;
  lv_textarea_add_text(active_input, letter);
}
static void send_message(lv_event_t *e) {
  (void)e;
  if (!message_input)
    return;
  if (!c5_ui_radio_enabled) {
    lv_textarea_set_placeholder_text(message_input, "433 MHz is OFF");
    ESP_LOGW(TAG, "Send blocked: radio OFF");
    return;
  }
  const char *s = lv_textarea_get_text(message_input);
  if (!s || !s[0])
    return;
  esp_err_t err = messenger_send(peer, s);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Send failed: %s", esp_err_to_name(err));
    return;
  }
  messenger_message_t m = {.from = MESSENGER_LOCAL_ID,
                           .to = peer,
                           .timestamp = (uint64_t)esp_timer_get_time()};
  snprintf(m.text, sizeof(m.text), "%s", s);
  err = store_add_message(&m, true);
  if (err != ESP_OK)
    ESP_LOGE(TAG, "Message queued but not saved: %s", esp_err_to_name(err));
  draft[0] = 0;
  lv_textarea_set_text(message_input, "");
  refresh_thread();
  draw_keyboard(false);
}
static lv_obj_t *edit_text_field(int y, const char *value,
                                 const char *placeholder, int max) {
  lv_obj_t *t = lv_textarea_create(c5_ui_root);
  lv_obj_set_pos(t, 9, y);
  lv_obj_set_size(t, 222, 35);
  lv_textarea_set_one_line(t, true);
  lv_textarea_set_max_length(t, max);
  lv_textarea_set_placeholder_text(t, placeholder);
  lv_textarea_set_text(t, value);
  lv_obj_set_style_pad_all(t, 6, 0);
  lv_obj_add_event_cb(t, input_click, LV_EVENT_CLICKED, NULL);
  return t;
}
static void save_edit(lv_event_t *e) {
  (void)e;
  const char *name = edit_name ? lv_textarea_get_text(edit_name) : "";
  if (!name || !name[0]) {
    if (notice)
      lv_label_set_text(notice, "Enter a name");
    return;
  }
  esp_err_t err;
  if (edit_me)
    err = store_set_me(name);
  else {
    const char *idstr = lv_textarea_get_text(edit_id);
    char *end = NULL;
    long id = strtol(idstr, &end, 10);
    if (!idstr[0] || !end || *end != '\0' || id <= 0 || id > INT32_MAX ||
        id == MESSENGER_LOCAL_ID) {
      if (notice)
        lv_label_set_text(notice, "Invalid device ID");
      return;
    }
    if (editing_id > 0 && editing_id != (int32_t)id) {
      if (notice)
        lv_label_set_text(notice, "ID cannot change; add new");
      return;
    }
    err = store_upsert_contact((int32_t)id, name);
  }
  if (err != ESP_OK) {
    if (notice)
      lv_label_set_text(notice, "Could not save to NVS");
    return;
  }
  keyboard_open = false;
  bool from = edit_from_settings;
  edit_from_settings = false;
  c5_ui_render(from ? P_PROFILE : P_CONTACTS);
}
static void delete_contact(lv_event_t *e) {
  (void)e;
  if (editing_id <= 0)
    return;
  if (store_remove_contact(editing_id) == ESP_OK) {
    keyboard_open = false;
    c5_ui_render(P_CONTACTS);
  } else if (notice)
    lv_label_set_text(notice, "Could not delete contact");
}
static void edit_back(lv_event_t *e) {
  (void)e;
  keyboard_open = false;
  bool from = edit_from_settings;
  edit_from_settings = false;
  c5_ui_render(from ? P_PROFILE : P_CONTACTS);
}
static void view_edit(void) {
  c5_ui_make_header(edit_me ? "Edit Me"
                            : (editing_id > 0 ? "Edit Contact" : "Add Contact"),
                    true, edit_back, false);
  c5_ui_text(c5_ui_root, "Name", 9, 70, DARK, 200);
  const char *initial = "";
  char idstr[16] = "";
  if (edit_me)
    initial = store_get()->me_name;
  else if (editing_id > 0) {
    initial = name_of(editing_id);
    snprintf(idstr, sizeof(idstr), "%ld", (long)editing_id);
  }
  edit_name = edit_text_field(87, initial, "Name", STORE_NAME_MAX);
  if (!edit_me) {
    c5_ui_text(c5_ui_root, "Radio device ID", 9, 122, DARK, 200);
    edit_id = edit_text_field(138, idstr, "Device ID", 10);
  } else {
    edit_id = NULL;
    c5_ui_text(c5_ui_root, "My device ID: 2 (fixed)", 10, 140, MUTED, 220);
  }
  c5_ui_button(c5_ui_root, "Save", 9, keyboard_open ? 174 : 224,
               editing_id > 0 && !edit_me ? 107 : 222, keyboard_open ? 16 : 35,
               BLUE, save_edit, NULL);
  /* With keyboard shown, Save sits in the free strip above keys; keep a usable
   * 27px button instead. */
  lv_obj_t *save =
      lv_obj_get_child(c5_ui_root, lv_obj_get_child_count(c5_ui_root) - 1);
  if (keyboard_open) {
    lv_obj_set_y(save, 174);
    lv_obj_set_height(save, 16);
  }
  if (editing_id > 0 && !edit_me) {
    c5_ui_button(c5_ui_root, "Delete", 124, keyboard_open ? 174 : 224, 107,
                 keyboard_open ? 16 : 35, 0xB91C1C, delete_contact, NULL);
  }
  notice = c5_ui_text(c5_ui_root, "", 10, 205, 0xB91C1C, 220);
  keyboard = c5_ui_panel(c5_ui_root, 0, KEY_Y, W, KEY_H, 0xCBD5E1);
  /* Move feedback above keyboard if visible. */
  lv_obj_set_y(notice, keyboard_open ? 155 : 266);
  active_input = edit_name;
  draw_keyboard(keyboard_open);
}
/* New message chooser: search radio nodes or begin a direct-ID conversation. */
static void view_new(void) {
  c5_ui_make_header("New message", true, c5_ui_to_chats, false);
  c5_ui_button(c5_ui_root, "Search nearby devices", 7, 69, 226, 35, BLUE,
               to_search, NULL);
  c5_ui_text(c5_ui_root, "Contacts - tap to message", 10, 113, DARK, 220);
  scroll_area = c5_ui_make_scroller(140, 320);
  const store_data_t *d = store_get();
  for (size_t i = 0; i < d->contact_count; i++) {
    char sub[38];
    snprintf(sub, sizeof(sub), "ID %ld%s", (long)d->contacts[i].id,
             store_is_paired(d->contacts[i].id) ? "  |  Paired" : "");
    card(d->contacts[i].id, sub, scroll_area, false);
  }
  card(MESSENGER_BROADCAST_ID, "Broadcast", scroll_area, false);
  c5_ui_button(c5_ui_root, "+", 195, 107, 37, 29, 0x475569, edit_new, NULL);
}

static void to_search(lv_event_t *e) {
  (void)e;
  /* Keep devices already heard. Repeating Search must not clear the list. */
  esp_err_t err =
      c5_ui_radio_enabled ? messenger_search() : ESP_ERR_INVALID_STATE;
  if (err == ESP_OK) {
    snprintf(banner, sizeof(banner), "Searching... %u device(s) found",
             (unsigned)found_count);
  } else {
    snprintf(banner, sizeof(banner), "Search failed: %s", esp_err_to_name(err));
  }
  c5_ui_render(P_SEARCH);
}

static void open_devices(lv_event_t *e) {
  (void)e;
  /* Browse previously discovered devices without discarding them. */
  snprintf(banner, sizeof(banner), "%u device(s) found - tap Search again",
           (unsigned)found_count);
  c5_ui_render(P_SEARCH);
}

static void open_device(lv_event_t *e) {
  selected_id = (int32_t)(intptr_t)lv_event_get_user_data(e);
  outgoing_pair_pending = false;
  c5_ui_render(P_DEVICE);
}

static void view_search(void) {
  c5_ui_make_header("Find devices", true, c5_ui_to_new, false);
  c5_ui_button(c5_ui_root, "Search again", 7, 67, 226, 32, BLUE, to_search,
               NULL);
  c5_ui_text(c5_ui_root, banner, 8, 105, MUTED, 225);
  scroll_area = c5_ui_make_scroller(129, 320);
  if (!found_count)
    c5_ui_text(scroll_area, "No devices yet. Tap Search again.", 4, 7, MUTED,
               219);
  for (size_t i = 0; i < found_count; i++) {
    int32_t id = found_ids[i];
    char sub[44];
    snprintf(sub, sizeof(sub), "ID %ld  %s", (long)id,
             store_is_paired(id) ? "Paired" : "Select to pair");
    lv_obj_t *row = lv_obj_create(scroll_area);
    lv_obj_set_size(row, 228, 58);
    lv_obj_set_style_radius(row, 7, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_scrollable(row, false);
    lv_obj_add_event_cb(row, open_device, LV_EVENT_CLICKED,
                        (void *)(intptr_t)id);
    char name_buf[32];
    const char *name = store_contact_name(id, name_buf, sizeof(name_buf));
    c5_ui_text(row, name, 8, 5, DARK, 205);
    c5_ui_text(row, sub, 8, 30, MUTED, 210);
  }
}

static void pair_selected(lv_event_t *e) {
  (void)e;
  esp_err_t err = c5_ui_radio_enabled ? messenger_pair_request(selected_id)
                                      : ESP_ERR_INVALID_STATE;
  outgoing_pair_pending = (err == ESP_OK);
  snprintf(banner, sizeof(banner), "%s",
           outgoing_pair_pending ? "Pair request sent. Await reply."
                                 : "Unable to transmit request");
  c5_ui_render(P_DEVICE);
}

static void start_selected(lv_event_t *e) {
  (void)e;
  peer = selected_id;
  draft[0] = 0;
  keyboard_open = false;
  c5_ui_render(P_THREAD);
}

static void save_selected(lv_event_t *e) {
  (void)e;
  edit_me = false;
  editing_id = selected_id;
  /* Allow a discovered ID to become a new named contact via Edit. */
  keyboard_open = false;
  c5_ui_render(P_EDIT);
}

static void view_device(void) {
  c5_ui_make_header("Device", true, to_search, false);
  char b[70];
  snprintf(b, sizeof(b), "Device ID: %ld", (long)selected_id);
  c5_ui_text(c5_ui_root, b, 12, 76, DARK, 215);
  c5_ui_text(c5_ui_root,
             store_is_paired(selected_id) ? "Pairing: accepted"
                                          : "Pairing: not confirmed",
             12, 103, MUTED, 215);
  c5_ui_button(c5_ui_root, "Request pairing", 8, 140, 224, 38, BLUE,
               pair_selected, NULL);
  c5_ui_button(c5_ui_root, "Start conversation", 8, 186, 224, 38, 0x0F766E,
               start_selected, NULL);
  c5_ui_button(c5_ui_root, "Save / edit contact", 8, 232, 224, 38, 0x475569,
               save_selected, NULL);
  if (outgoing_pair_pending)
    c5_ui_text(c5_ui_root, banner, 8, 279, MUTED, 225);
  c5_ui_text(c5_ui_root, "Messages can be sent directly by ID.", 8, 301, MUTED,
             225);
}

static void request_accept(lv_event_t *e) {
  (void)e;
  int32_t id = incoming_request_id;
  if (id <= 0 || !c5_ui_radio_enabled)
    return;
  if (messenger_pair_reply(id, true) != ESP_OK) {
    snprintf(banner, sizeof(banner), "Pair reply failed");
    return;
  }
  esp_err_t err = store_set_paired(id, true);
  if (err != ESP_OK)
    ESP_LOGE(TAG, "Pair NVS: %s", esp_err_to_name(err));
  selected_id = id;
  incoming_request_id = 0;
  snprintf(banner, sizeof(banner), "Accepted ID %ld", (long)id);
  c5_ui_render(P_DEVICE);
}

static void request_deny(lv_event_t *e) {
  (void)e;
  if (incoming_request_id > 0 && c5_ui_radio_enabled)
    (void)messenger_pair_reply(incoming_request_id, false);
  incoming_request_id = 0;
  c5_ui_render(P_CHATS);
}

static void view_request(void) {
  c5_ui_make_header("Pair request", true, c5_ui_to_chats, false);
  char b[60];
  snprintf(b, sizeof(b), "Device %ld wants to pair", (long)incoming_request_id);
  c5_ui_text(c5_ui_root, b, 10, 90, DARK, 225);
  c5_ui_text(c5_ui_root, "Accept to save it as paired.", 10, 123, MUTED, 225);
  c5_ui_button(c5_ui_root, "Accept", 8, 178, 109, 42, 0x0F766E, request_accept,
               NULL);
  c5_ui_button(c5_ui_root, "Deny", 123, 178, 109, 42, 0xB91C1C, request_deny,
               NULL);
}

void c5_ui_settings_edit_profile(lv_event_t *e) {
  ensure_store();
  edit_from_settings = true;
  edit_self(e);
}
void screens_radio_disabled(void) {
  incoming_request_id = 0;
  outgoing_pair_pending = false;
}

static void mybt_back_home(void) { c5_ui_render(P_HOME); }

void c5_ui_render(page_t next) {
  if (screen_locked() && !lock_transition)
    return;
  if (next == P_SETTINGS && !settings_ready) {
    ensure_store();
    my_settings_init();
    settings_ready = true;
  }
  if (messenger_page(next) && !(next == P_EDIT && edit_from_settings) &&
      screens_ensure_messenger() != ESP_OK)
    return;
  if (settings_ready)
    my_settings_leave(page, next);
  if (page == P_THREAD && message_input &&
      (next == P_THREAD || next == P_LOCK_SCREEN_OFF)) {
    snprintf(draft, sizeof(draft), "%s", lv_textarea_get_text(message_input));
  }
  /* Stop playback before deleting its widgets, including on lock or pairing. */
  if (page == P_MJPEG)
    mjpeg_player_close();
  page = next;
  if (lv_screen_active() != c5_ui_root)
    lv_screen_load(c5_ui_root);
  scroll_area = composer = message_input = keyboard = edit_name = edit_id =
      active_input = notice = NULL;
  lv_obj_clean(c5_ui_root);
  lv_obj_set_style_bg_color(c5_ui_root, lv_color_hex(BG), 0);
  if (settings_ready && my_settings_render(page))
    return;
  switch (page) {
  case P_LOCK_SCREEN:
    lock_screen_create();
    break;
  case P_LOCK_SCREEN_OFF:
    lock_screen_off_create();
    break;
  case P_HOME:
    my_home_create();
    break;
  case P_CALENDAR:
    my_home_open_calendar();
    break;
  case P_FILES:
    my_home_open_files();
    break;
  case P_MJPEG:
    mjpeg_player_create(c5_ui_root, mjpeg_back_home);
    break;
  case P_CHATS:
    view_chats();
    break;
  case P_CONTACTS:
    view_contacts();
    break;
  case P_THREAD:
    view_thread();
    break;
  case P_EDIT:
    view_edit();
    break;
  case P_NEW:
    view_new();
    break;
  case P_SEARCH:
    view_search();
    break;
  case P_DEVICE:
    view_device();
    break;
  case P_REQUEST:
    view_request();
    break;
  case P_MY_BT:
    my_bluetooth_create(c5_ui_root, mybt_back_home);
    break;
  default:
    break;
  }
}
void screens_lock_toggle(void) {
  lock_transition = true;
  if (page == P_LOCK_SCREEN_OFF) {
    c5_ui_render(P_LOCK_SCREEN);
    lock_screen_off_power(false);
  } else {
    keyboard_open = false;
    c5_ui_render(P_LOCK_SCREEN_OFF);
    lock_screen_off_power(true);
  }
  lock_transition = false;
}

void screens_lock_unlock(void) {
  if (page != P_LOCK_SCREEN)
    return;
  lock_transition = true;
  keyboard_open = false;
  c5_ui_render(P_HOME);
  lock_transition = false;
}

void screens_init(void) {
  device_clock_init();
  c5_ui_root = lv_obj_create(NULL);
  lv_obj_remove_style_all(c5_ui_root);
  lv_obj_set_size(c5_ui_root, W, H);
  lv_obj_set_style_bg_color(c5_ui_root, lv_color_hex(BG), 0);
  lv_obj_set_style_bg_opa(c5_ui_root, LV_OPA_COVER, 0);
  lv_obj_set_scrollable(c5_ui_root, false);
  lv_screen_load(c5_ui_root);
  page = P_HOME;
  c5_ui_render(P_HOME);
  lock_screen_init();
  ESP_LOGI(TAG, "Home UI initialized; apps deferred");
}
void screens_tick(void) {
  if (!messenger_ready)
    return;
  messenger_message_t msg;
  bool changed = false;
  while (messenger_poll(&msg)) {
    if (!c5_ui_radio_enabled)
      continue;
    esp_err_t err = store_add_message(&msg, false);
    if (err != ESP_OK)
      ESP_LOGE(TAG, "RX NVS save error: %s", esp_err_to_name(err));
    changed = true;
  }
  messenger_event_t ev;
  bool search_changed = false;
  while (messenger_poll_event(&ev)) {
    if (!c5_ui_radio_enabled)
      continue;
    if (ev.device_id <= 0 || ev.device_id == MESSENGER_LOCAL_ID)
      continue;
    if (ev.type == MESSENGER_EVENT_FOUND) {
      bool exists = false;
      for (size_t i = 0; i < found_count; i++)
        if (found_ids[i] == ev.device_id)
          exists = true;
      if (!exists && found_count < FOUND_MAX) {
        found_ids[found_count++] = ev.device_id;
        ESP_LOGI(TAG, "Discovered radio device ID %ld (%u total)",
                 (long)ev.device_id, (unsigned)found_count);
        search_changed = true;
      }
    } else if (ev.type == MESSENGER_EVENT_PAIR_REQUEST) {
      incoming_request_id = ev.device_id;
      if (screen_locked())
        continue;
      if (page == P_THREAD && message_input)
        snprintf(draft, sizeof(draft), "%s",
                 lv_textarea_get_text(message_input));
      keyboard_open = false;
      c5_ui_render(P_REQUEST);
    } else if (ev.type == MESSENGER_EVENT_PAIR_ACCEPTED) {
      esp_err_t err = store_set_paired(ev.device_id, true);
      if (err != ESP_OK)
        ESP_LOGE(TAG, "Pair NVS: %s", esp_err_to_name(err));
      snprintf(banner, sizeof(banner), "ID %ld accepted pairing",
               (long)ev.device_id);
      outgoing_pair_pending = false;
      if (page == P_DEVICE && selected_id == ev.device_id)
        c5_ui_render(P_DEVICE);
    } else if (ev.type == MESSENGER_EVENT_PAIR_DENIED) {
      snprintf(banner, sizeof(banner), "ID %ld denied pairing",
               (long)ev.device_id);
      outgoing_pair_pending = true;
      if (page == P_DEVICE && selected_id == ev.device_id)
        c5_ui_render(P_DEVICE);
    }
  }
  if (search_changed && page == P_SEARCH) {
    snprintf(banner, sizeof(banner), "%u device(s) found",
             (unsigned)found_count);
    c5_ui_render(P_SEARCH);
  }
  if (changed && (page == P_CHATS || page == P_THREAD)) {
    if (page == P_THREAD && message_input)
      snprintf(draft, sizeof(draft), "%s", lv_textarea_get_text(message_input));
    c5_ui_render(page);
  }
}
