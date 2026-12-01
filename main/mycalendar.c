
#include "device_clock.h"
#include "mycalendar.h"
#include "nvs.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define MAX_NOTES 48
#define BG 0xF1F5F9
#define DARK 0x101827
#define BLUE 0x2563EB
typedef struct {
  uint32_t date;
  char title[40], note[128];
  uint8_t hour, minute, color, all_day;
} entry_t;
static entry_t entries[MAX_NOTES];
static const uint32_t colors[] = {0x2563EB, 0x16A34A, 0xEA580C, 0xDC2626};
static lv_obj_t *root, *dialog, *title_in, *note_in, *hour_in, *minute_in,
    *color_in, *all_in, *error_label, *kb;
static void (*leave)(void);
static int year, month, day, slot;
static bool loaded;
static void home(void);
static void calendar(void);
static void editor(int index);
static uint32_t key(int y, int m, int d) { return y * 10000u + m * 100u + d; }
static void load(void) {
  if (loaded)
    return;
  nvs_handle_t n;
  if (nvs_open("mycalendar", NVS_READONLY, &n) == ESP_OK) {
    size_t z = sizeof entries;
    if (nvs_get_blob(n, "notes_v1", entries, &z) != ESP_OK ||
        z != sizeof entries)
      memset(entries, 0, sizeof entries);
    nvs_close(n);
  }
  loaded = true;
}
static esp_err_t persist(void) {
  nvs_handle_t n;
  esp_err_t e = nvs_open("mycalendar", NVS_READWRITE, &n);
  if (e != ESP_OK)
    return e;
  e = nvs_set_blob(n, "notes_v1", entries, sizeof entries);
  if (e == ESP_OK)
    e = nvs_commit(n);
  nvs_close(n);
  return e;
}
static lv_obj_t *panel(lv_obj_t *p, int x, int y, int w, int h, uint32_t c) {
  lv_obj_t *o = lv_obj_create(p);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_pad_all(o, 0, 0);
  lv_obj_set_style_border_width(o, 0, 0);
  lv_obj_set_style_radius(o, 0, 0);
  lv_obj_set_style_bg_color(o, lv_color_hex(c), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_scrollable(o, false);
  return o;
}
static lv_obj_t *label(lv_obj_t *p, const char *s, int x, int y, int w,
                       uint32_t c) {
  lv_obj_t *l = lv_label_create(p);
  lv_label_set_text(l, s);
  lv_obj_set_pos(l, x, y);
  lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
  if (w) {
    lv_obj_set_width(l, w);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  }
  return l;
}
static lv_obj_t *button(lv_obj_t *p, const char *s, int x, int y, int w, int h,
                        uint32_t c, lv_event_cb_t cb, intptr_t arg) {
  lv_obj_t *b = lv_button_create(p);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_pad_all(b, 0, 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_style_radius(b, 5, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(c), 0);
  lv_obj_t *l = label(b, s, 0, 0, 0, 0xFFFFFF);
  lv_obj_center(l);
  if (cb)
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)arg);
  return b;
}
static void reset(void) {
  lv_obj_clean(root);
  dialog = NULL;
  kb = NULL;
  lv_obj_set_style_bg_color(root, lv_color_hex(BG), 0);
  lv_obj_t *s = panel(root, 0, 0, 240, 20, DARK);
  label(s, "MyCalendar", 5, 2, 120, 0xFFFFFF);
  device_clock_header(s, 3);
}
static void back_home(lv_event_t *e) {
  (void)e;
  home();
}
static void exit_app(lv_event_t *e) {
  (void)e;
  if (leave)
    leave();
}
static void view(lv_event_t *e) {
  (void)e;
  calendar();
}
static void today(void) {
  struct tm t;
  if (device_clock_now(&t)) {
    year = t.tm_year + 1900;
    month = t.tm_mon + 1;
    day = t.tm_mday;
  } else {
    year = 2026;
    month = 1;
    day = 1;
  }
}
static void jump(lv_event_t *e) {
  (void)e;
  today();
  calendar();
}
static void home_tick(lv_timer_t *t) {
  lv_obj_t *l = lv_timer_get_user_data(t);
  struct tm now;
  char b[80];
  if (device_clock_now(&now))
    strftime(b, sizeof b, "%A\n%B %d, %Y\n%H:%M:%S", &now);
  else
    snprintf(b, sizeof b, "Clock not set\nOpen Settings > Date & Time");
  lv_label_set_text(l, b);
}
static void del_timer(lv_event_t *e) {
  lv_timer_delete(lv_event_get_user_data(e));
}
static void home(void) {
  reset();
  button(root, "< Home", 4, 25, 84, 32, DARK, exit_app, 0);
  label(root, "MyCalendar", 99, 34, 137, DARK);
  lv_obj_t *l = label(root, "", 10, 77, 220, DARK);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_timer_t *t = lv_timer_create(home_tick, 1000, l);
  if (t) {
    lv_obj_add_event_cb(l, del_timer, LV_EVENT_DELETE, t);
    home_tick(t);
  }
  button(root, "View Calendar", 10, 155, 220, 44, BLUE, view, 0);
  button(root, "Go to Today", 10, 208, 220, 38, 0x334155, jump, 0);
  int count = 0;
  for (int i = 0; i < MAX_NOTES; i++)
    if (entries[i].date)
      count++;
  char b[48];
  snprintf(b, sizeof b, "Saved notes: %d / %d", count, MAX_NOTES);
  label(root, b, 12, 264, 216, DARK);
}
static void nav(lv_event_t *e) {
  int delta = (int)(intptr_t)lv_event_get_user_data(e);
  int n = year * 12 + month - 1 + delta;
  if (n < 2000 * 12 || n >= 2100 * 12)
    return;
  year = n / 12;
  month = n % 12 + 1;
  calendar();
}
static void close_dialog(lv_event_t *e) {
  (void)e;
  calendar();
}
static void choose(lv_event_t *e) {
  editor((int)(intptr_t)lv_event_get_user_data(e));
}
static void day_click(lv_event_t *e) {
  day = (int)(intptr_t)lv_event_get_user_data(e);
  dialog = panel(root, 4, 48, 232, 266, 0xFFFFFF);
  lv_obj_set_style_border_width(dialog, 2, 0);
  char b[48];
  snprintf(b, sizeof b, "%04d-%02d-%02d", year, month, day);
  label(dialog, b, 8, 8, 150, DARK);
  button(dialog, "X", 187, 4, 36, 30, DARK, close_dialog, 0);
  lv_obj_t *list = panel(dialog, 5, 40, 218, 172, BG);
  lv_obj_set_scrollable(list, true);
  int row = 0;
  for (int i = 0; i < MAX_NOTES; i++)
    if (entries[i].date == key(year, month, day)) {
      entry_t *a = &entries[i];
      if (a->all_day)
        snprintf(b, sizeof b, "All day  %.25s", a->title);
      else
        snprintf(b, sizeof b, "%02u:%02u  %.25s", a->hour, a->minute, a->title);
      lv_obj_t *bt = button(list, b, 2, row++ * 38, 210, 35,
                            colors[a->color % 4], choose, i);
      lv_obj_t *l = lv_obj_get_child(bt, 0);
      lv_obj_set_width(l, 200);
      lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    }
  if (!row)
    label(list, "No notes yet", 8, 10, 200, DARK);
  button(dialog, "+ Add note", 6, 219, 218, 36, BLUE, choose, -1);
}
static void calendar(void) {
  reset();
  button(root, "<", 3, 24, 32, 32, DARK, back_home, 0);
  button(root, "<", 39, 24, 30, 32, BLUE, nav, -1);
  button(root, ">", 205, 24, 32, 32, BLUE, nav, 1);
  static const char *months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  char b[32];
  snprintf(b, sizeof b, "%s %d", months[month - 1], year);
  lv_obj_t *l = label(root, b, 72, 32, 130, DARK);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  const char *wd[] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
  for (int i = 0; i < 7; i++)
    label(root, wd[i], 5 + i * 34, 62, 32, DARK);
  struct tm first = {
      .tm_year = year - 1900, .tm_mon = month - 1, .tm_mday = 1, .tm_isdst = 0};
  mktime(&first);
  struct tm now;
  bool has = device_clock_now(&now);
  for (int d = 1; d <= device_clock_days(year, month); d++) {
    int k = first.tm_wday + d - 1;
    bool is_today = has && year == now.tm_year + 1900 &&
                    month == now.tm_mon + 1 && d == now.tm_mday;
    snprintf(b, sizeof b, "%d", d);
    lv_obj_t *bt = button(root, b, 2 + (k % 7) * 34, 82 + (k / 7) * 34, 32, 32,
                          is_today ? BLUE : 0x475569, day_click, d);
    unsigned mask = 0;
    for (int i = 0; i < MAX_NOTES; i++)
      if (entries[i].date == key(year, month, d))
        mask |= 1u << (entries[i].color % 4);
    int x = 3;
    for (int c = 0; c < 4; c++)
      if (mask & (1u << c)) {
        lv_obj_t *dot = panel(bt, x, 25, 5, 5, colors[c]);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        x += 7;
      }
  }
  button(root, "Today", 4, 290, 72, 27, BLUE, jump, 0);
  label(root, "Dots = saved notes", 82, 296, 155, DARK);
}
static void keyboard_event(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_height(dialog, 292);
  }
}
static void focus(lv_event_t *e) {
  lv_keyboard_set_textarea(kb, lv_event_get_target(e));
  lv_obj_remove_flag(kb, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_height(dialog, 160);
  lv_obj_scroll_to_view(lv_event_get_target(e), LV_ANIM_OFF);
}
static lv_obj_t *input(int y, int h, const char *s, int max, bool single) {
  lv_obj_t *a = lv_textarea_create(dialog);
  lv_obj_set_pos(a, 5, y);
  lv_obj_set_size(a, 218, h);
  lv_textarea_set_one_line(a, single);
  lv_textarea_set_max_length(a, max);
  lv_textarea_set_text(a, s);
  lv_obj_add_event_cb(a, focus, LV_EVENT_FOCUSED, NULL);
  lv_obj_add_event_cb(a, focus, LV_EVENT_CLICKED, NULL);
  return a;
}
static void save_note(lv_event_t *e) {
  bool remove = (intptr_t)lv_event_get_user_data(e) != 0;
  int i = slot;
  if (i < 0) {
    for (i = 0; i < MAX_NOTES && entries[i].date; i++)
      ;
    if (i == MAX_NOTES) {
      lv_label_set_text(error_label, "Calendar full");
      return;
    }
  }
  entry_t old = entries[i];
  if (remove)
    memset(&entries[i], 0, sizeof entries[i]);
  else {
    const char *s = lv_textarea_get_text(title_in);
    if (!*s) {
      lv_label_set_text(error_label, "Title required");
      return;
    }
    entry_t a = {.date = key(year, month, day),
                 .hour = lv_dropdown_get_selected(hour_in),
                 .minute = lv_dropdown_get_selected(minute_in),
                 .color = lv_dropdown_get_selected(color_in),
                 .all_day = lv_obj_has_state(all_in, LV_STATE_CHECKED)};
    snprintf(a.title, sizeof a.title, "%s", s);
    snprintf(a.note, sizeof a.note, "%s", lv_textarea_get_text(note_in));
    entries[i] = a;
  }
  esp_err_t err = persist();
  if (err != ESP_OK) {
    entries[i] = old;
    lv_label_set_text(error_label, esp_err_to_name(err));
    return;
  }
  calendar();
}
static lv_obj_t *dropdown(int x, int y, int w, int count, int selected) {
  char b[240] = {0};
  size_t pos = 0;
  for (int i = 0; i < count; i++)
    pos += snprintf(b + pos, sizeof b - pos, "%s%02d", i ? "\n" : "", i);
  lv_obj_t *o = lv_dropdown_create(dialog);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, 34);
  lv_dropdown_set_options(o, b);
  lv_dropdown_set_selected(o, selected);
  return o;
}
static void editor(int index) {
  slot = index;
  lv_obj_delete(dialog);
  dialog = panel(root, 4, 24, 232, 292, 0xFFFFFF);
  lv_obj_set_scrollable(dialog, true);
  entry_t a = {0};
  if (index >= 0)
    a = entries[index];
  label(dialog, index < 0 ? "Add note" : "Edit note", 6, 5, 150, DARK);
  button(dialog, "X", 188, 2, 35, 29, DARK, close_dialog, 0);
  title_in = input(34, 35, a.title, 39, true);
  lv_textarea_set_placeholder_text(title_in, "Title");
  note_in = input(74, 57, a.note, 127, false);
  lv_textarea_set_placeholder_text(note_in, "Note / description");
  hour_in = dropdown(5, 137, 67, 24, a.hour);
  minute_in = dropdown(77, 137, 67, 60, a.minute);
  all_in = lv_checkbox_create(dialog);
  lv_obj_set_pos(all_in, 150, 143);
  lv_checkbox_set_text(all_in, "All day");
  lv_obj_set_style_text_font(all_in, &lv_font_montserrat_12, 0);
  if (a.all_day)
    lv_obj_add_state(all_in, LV_STATE_CHECKED);
  color_in = lv_dropdown_create(dialog);
  lv_obj_set_pos(color_in, 5, 177);
  lv_obj_set_size(color_in, 218, 33);
  lv_dropdown_set_options(color_in, "Blue\nGreen\nOrange\nRed");
  lv_dropdown_set_selected(color_in, a.color % 4);
  button(dialog, "Save", 5, 216, index < 0 ? 218 : 105, 34, BLUE, save_note, 0);
  if (index >= 0)
    button(dialog, "Delete", 116, 216, 107, 34, 0xDC2626, save_note, 1);
  error_label = label(dialog, "", 5, 258, 218, 0xDC2626);
  kb = lv_keyboard_create(root);
  lv_obj_set_size(kb, 240, 132);
  lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_event_cb(kb, keyboard_event, LV_EVENT_ALL, NULL);
}
void mycalendar_create(lv_obj_t *r, void (*back)(void)) {
  root = r;
  leave = back;
  load();
  today();
  home();
}
