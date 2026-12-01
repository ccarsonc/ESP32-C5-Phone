
#include "device_clock.h"
#include "ui_internal.h"
lv_obj_t *c5_ui_panel(lv_obj_t *parent, int x, int y, int w, int h,
                      uint32_t color) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(o, 0, 0);
  lv_obj_set_style_radius(o, 0, 0);
  lv_obj_set_style_pad_all(o, 0, 0);
  lv_obj_set_scrollable(o, false);
  return o;
}
lv_obj_t *c5_ui_text(lv_obj_t *parent, const char *s, int x, int y,
                     uint32_t color, int width) {
  lv_obj_t *l = lv_label_create(parent);
  lv_label_set_text(l, s);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
  lv_obj_set_pos(l, x, y);
  if (width > 0) {
    lv_obj_set_width(l, width);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  }
  return l;
}
lv_obj_t *c5_ui_button(lv_obj_t *parent, const char *caption, int x, int y,
                       int w, int h, uint32_t color, lv_event_cb_t cb,
                       void *ud) {
  lv_obj_t *b = lv_button_create(parent);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_style_radius(b, 7, 0);
  lv_obj_set_style_pad_all(b, 0, 0);
  if (cb)
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
  lv_obj_t *l = c5_ui_text(b, caption, 0, 0, 0xFFFFFF, 0);
  lv_obj_center(l);
  return b;
}
void c5_ui_make_header(const char *title, bool back, lv_event_cb_t back_cb,
                       bool new_button) {
  lv_obj_t *sb = c5_ui_panel(c5_ui_root, 0, 0, W, STATUS_H, 0x0B1220);

  device_clock_header(sb, 3);
  lv_obj_t *bar = c5_ui_panel(c5_ui_root, 0, STATUS_H, W, HEADER_H, DARK);

  if (back) {
    /* One clickable button containing both the arrow and the title. */
    int max_width = new_button ? 157 : W - 8;
    lv_obj_t *btn =
        c5_ui_button(bar, "<", 4, 5, max_width, 32, 0x334155, back_cb, NULL);
    lv_obj_t *arrow = lv_obj_get_child(btn, 0);
    lv_obj_align(arrow, LV_ALIGN_LEFT_MID, 9, 0);
    lv_obj_remove_flag(arrow, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *label = c5_ui_text(btn, title, 0, 0, 0xFFFFFF, 0);
    lv_obj_remove_flag(label, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_update_layout(label);

    int width = lv_obj_get_width(label) + 43;
    if (width > max_width)
      width = max_width;
    if (width < 44)
      width = 44;
    lv_obj_set_width(btn, width);
    lv_obj_set_width(label, width - 43);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_align(label, LV_ALIGN_LEFT_MID, 33, 0);
  } else {
    c5_ui_text(bar, title, 10, 13, 0xFFFFFF, new_button ? 150 : 220);
  }

  if (new_button)
    c5_ui_button(bar, "+ New", 166, 6, 69, 31, BLUE, c5_ui_to_new, NULL);
}

lv_obj_t *c5_ui_make_scroller(int top, int bottom) {
  lv_obj_t *p = c5_ui_panel(c5_ui_root, 0, top, W, bottom - top, BG);
  lv_obj_set_scrollable(p, true);
  lv_obj_set_scroll_dir(p, LV_DIR_VER);
  lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(p, 5, 0);
  lv_obj_set_style_pad_row(p, 5, 0);
  return p;
}
void ui_cancel_dialog(lv_event_t *e) {
  lv_obj_t *dialog = lv_event_get_user_data(e);

  if (dialog && lv_obj_is_valid(dialog))
    lv_obj_delete(dialog);
}
