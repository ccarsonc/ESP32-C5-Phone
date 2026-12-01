#include "calculator.hpp"
#include "lvgl.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
lv_obj_t *screen = nullptr, *display = nullptr, *history = nullptr;
calculator_back_cb_t back_cb = nullptr;
char entry[32] = "0";
double accumulator = 0;
char pending = 0;
bool fresh = true, failed = false;

void refresh() { lv_label_set_text(display, entry); }
void reset() {
  std::strcpy(entry, "0");
  accumulator = 0;
  pending = 0;
  fresh = true;
  failed = false;
  lv_label_set_text(history, "");
  refresh();
}
void format(double value) {
  if (!std::isfinite(value)) {
    std::strcpy(entry, "Error");
    failed = true;
    pending = 0;
    lv_label_set_text(history, "");
  } else
    std::snprintf(entry, sizeof(entry), "%.10g", value == 0 ? 0.0 : value);
  refresh();
}
double number() { return std::strtod(entry, nullptr); }
void evaluate() {
  const double rhs = number();
  switch (pending) {
  case '+':
    accumulator += rhs;
    break;
  case '-':
    accumulator -= rhs;
    break;
  case '*':
    accumulator *= rhs;
    break;
  case '/':
    accumulator = rhs == 0 ? NAN : accumulator / rhs;
    break;
  default:
    accumulator = rhs;
    break;
  }
  format(accumulator);
}
void press(lv_event_t *e) {
  const char *key = static_cast<const char *>(lv_event_get_user_data(e));
  if (!std::strcmp(key, "AC")) {
    reset();
    return;
  }
  if (failed) {
    if ((key[0] >= '0' && key[0] <= '9') || key[0] == '.')
      reset();
    else
      return;
  }
  if ((key[0] >= '0' && key[0] <= '9') || key[0] == '.') {
    if (fresh) {
      std::strcpy(entry, "0");
      fresh = false;
    }
    if (key[0] == '.' && std::strchr(entry, '.'))
      return;
    if (key[0] != '.' && !std::strcmp(entry, "0"))
      entry[0] = '\0';
    if (std::strlen(entry) < 12)
      std::strcat(entry, key);
    refresh();
    return;
  }
  if (!std::strcmp(key, "DEL")) {
    if (!fresh) {
      size_t n = std::strlen(entry);
      if (n)
        entry[n - 1] = '\0';
      if (!entry[0] || !std::strcmp(entry, "-"))
        std::strcpy(entry, "0");
      refresh();
    }
    return;
  }
  if (!std::strcmp(key, "+/-") || !std::strcmp(key, "%")) {
    if (fresh && pending)
      std::strcpy(entry, "0");
    format(number() * (!std::strcmp(key, "%") ? 0.01 : -1.0));
    fresh = false;
    return;
  }
  if (key[0] == '=') {
    if (pending)
      evaluate();
    pending = 0;
    fresh = true;
    lv_label_set_text(history, "");
    return;
  }
  if (pending && !fresh)
    evaluate();
  else if (!pending)
    accumulator = number();
  if (failed)
    return;
  pending = key[0];
  fresh = true;
  char line[48];
  std::snprintf(line, sizeof(line), "%.10g %s", accumulator,
                pending == '*'   ? "x"
                : pending == '/' ? "/"
                                 : key);
  lv_label_set_text(history, line);
}
void deleted(lv_event_t *) { screen = display = history = nullptr; }
void go_back(lv_event_t *) {
  lv_obj_t *old = screen;
  auto callback = back_cb;
  if (callback)
    callback();
  if (screen == old && old && lv_screen_active() != old)
    lv_obj_delete(old);
}
lv_obj_t *button(lv_obj_t *parent, const char *caption, int x, int y, int w,
                 int h, uint32_t color, lv_event_cb_t cb,
                 const char *data = nullptr) {
  lv_obj_t *b = lv_button_create(parent);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_radius(b, 8, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
  lv_obj_set_style_border_width(b, 0, 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_style_text_color(b, lv_color_white(), 0);
  lv_obj_t *label = lv_label_create(b);
  lv_label_set_text(label, caption);
  lv_obj_center(label);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, const_cast<char *>(data));
  return b;
}
} // namespace
extern "C" void calculator_open(calculator_back_cb_t back) {
  if (!back)
    return;
  if (screen) {
    lv_screen_load(screen);
    return;
  }
  back_cb = back;
  screen = lv_obj_create(nullptr);
  lv_obj_add_event_cb(screen, deleted, LV_EVENT_DELETE, nullptr);
  lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(screen, lv_color_hex(0x0B1220), 0);
  lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
  const int w = lv_display_get_horizontal_resolution(lv_display_get_default());
  const int h = lv_display_get_vertical_resolution(lv_display_get_default());
  button(screen, "<  Calculator", 6, 5, w - 12, 33, 0x1E293B, go_back);
  history = lv_label_create(screen);
  lv_obj_set_pos(history, 10, 44);
  lv_obj_set_width(history, w - 20);
  lv_obj_set_style_text_align(history, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_set_style_text_color(history, lv_color_hex(0x94A3B8), 0);
  display = lv_label_create(screen);
  lv_obj_set_pos(display, 8, 65);
  lv_obj_set_width(display, w - 16);
  lv_label_set_long_mode(display, LV_LABEL_LONG_CLIP);
  lv_obj_set_style_text_align(display, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_set_style_text_color(display, lv_color_white(), 0);
#if LV_FONT_MONTSERRAT_24
  lv_obj_set_style_text_font(display, &lv_font_montserrat_24, 0);
#endif
  static const char *keys[5][4] = {{"AC", "+/-", "%", "/"},
                                   {"7", "8", "9", "*"},
                                   {"4", "5", "6", "-"},
                                   {"1", "2", "3", "+"},
                                   {"DEL", "0", ".", "="}};
  const int top = 103, gap = 5, margin = 6;
  for (int r = 0; r < 5; r++)
    for (int c = 0; c < 4; c++) {
      int x = margin + c * (w - 2 * margin + gap) / 4;
      int right = margin + (c + 1) * (w - 2 * margin + gap) / 4 - gap;
      int y = top + r * (h - top - margin + gap) / 5;
      int bottom = top + (r + 1) * (h - top - margin + gap) / 5 - gap;
      const char *k = keys[r][c];
      const char *caption = !std::strcmp(k, "*") ? "x" : k;
      uint32_t color = c == 3 ? (r == 4 ? 0x2563EB : 0xB45309)
                       : (r == 0 || (r == 4 && c == 0)) ? 0x475569
                                                        : 0x243247;
      button(screen, caption, x, y, right - x, bottom - y, color, press, k);
    }
  reset();
  lv_screen_load(screen);
}
