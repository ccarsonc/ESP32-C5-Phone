
#include "esp_log.h"
#include "my_settings_internal.h"
#include "touch_settings.h"
#include <stdio.h>
static const char *TAG = "C5_TOUCH";
/* Full-screen calibration canvas with compact floating controls. */
static lv_obj_t *cal_values[4], *cal_status, *cal_dot, *cal_coords;
static lv_obj_t *cal_controls;

static void cal_sync(void) {
  lv_label_set_text_fmt(cal_values[0], "X %d%%", touch_settings_get_scale_x());
  lv_label_set_text_fmt(cal_values[1], "Y %d%%", touch_settings_get_scale_y());
  lv_label_set_text_fmt(cal_values[2], "X %+d px", touch_settings_get_x());
  lv_label_set_text_fmt(cal_values[3], "Y %+d px", touch_settings_get_y());
}

static void cal_result(esp_err_t err) {
  lv_label_set_text(cal_status, err == ESP_OK ? "Saved" : "Save failed");
  if (err != ESP_OK)
    ESP_LOGE(TAG, "Calibration: %s", esp_err_to_name(err));
  cal_sync();
}

static int cal_clamp(int v, int lo, int hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

static void cal_step(lv_event_t *e) {
  intptr_t action = (intptr_t)lv_event_get_user_data(e);
  int axis = (int)(action / 2);
  int delta = (action & 1) ? 1 : -1;
  int x, y;
  esp_err_t err;
  if (axis < 2) {
    x = touch_settings_get_scale_x();
    y = touch_settings_get_scale_y();
    if (axis == 0)
      x = cal_clamp(x + delta, TOUCH_SCALE_MIN, TOUCH_SCALE_MAX);
    else
      y = cal_clamp(y + delta, TOUCH_SCALE_MIN, TOUCH_SCALE_MAX);
    err = touch_settings_set_scale(x, y);
  } else {
    x = touch_settings_get_x();
    y = touch_settings_get_y();
    if (axis == 2)
      x = cal_clamp(x + delta, TOUCH_OFFSET_MIN, TOUCH_OFFSET_MAX);
    else
      y = cal_clamp(y + delta, TOUCH_OFFSET_MIN, TOUCH_OFFSET_MAX);
    err = touch_settings_set(x, y);
  }
  cal_result(err);
}

static void cal_reset(lv_event_t *e) {
  (void)e;
  esp_err_t a = touch_settings_set(0, 0);
  esp_err_t b =
      touch_settings_set_scale(TOUCH_SCALE_DEFAULT, TOUCH_SCALE_DEFAULT);
  cal_result(a != ESP_OK ? a : b);
}

static void cal_back(lv_event_t *e) {
  (void)e;
  c5_ui_render(P_TOUCH);
}

static void cal_toggle(lv_event_t *e) {
  (void)e;
  bool hidden = lv_obj_has_flag(cal_controls, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_hidden(cal_controls, !hidden);
  lv_label_set_text(lv_obj_get_child(lv_event_get_current_target(e), 0),
                    hidden ? "Hide" : "Show");
}

static void cal_track(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
    lv_obj_set_hidden(cal_dot, true);
    return;
  }
  if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING)
    return;
  lv_indev_t *indev = lv_indev_active();
  if (!indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER)
    return;
  lv_point_t pt;
  lv_indev_get_point(indev, &pt);
  lv_obj_set_pos(cal_dot, pt.x - 5, pt.y - 5);
  lv_obj_set_hidden(cal_dot, false);
  lv_label_set_text_fmt(cal_coords, "X:%d Y:%d", (int)pt.x, (int)pt.y);
}

void settings_calibration_create(void) {
  lv_obj_t *canvas = c5_ui_panel(c5_ui_root, 0, 0, W, H, 0xB0B0B0);
  lv_obj_add_flag(canvas, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
  /* Reference grid spans the physical display, not a smaller test area. */
  for (int x = 0; x < W; x += 20) {
    lv_obj_t *line = c5_ui_panel(canvas, x, 0, 1, H, 0x929292);
    lv_obj_remove_flag(line, LV_OBJ_FLAG_CLICKABLE);
  }
  for (int y = 0; y < H; y += 20) {
    lv_obj_t *line = c5_ui_panel(canvas, 0, y, W, 1, 0x929292);
    lv_obj_remove_flag(line, LV_OBJ_FLAG_CLICKABLE);
  }
  for (int y = 10; y <= 310; y += 150) {
    for (int x = 10; x <= 230; x += 110) {
      lv_obj_t *h = c5_ui_panel(canvas, x - 7, y, 15, 1, 0xFFFFFF);
      lv_obj_t *v = c5_ui_panel(canvas, x, y - 7, 1, 15, 0xFFFFFF);
      lv_obj_remove_flag(h, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_remove_flag(v, LV_OBJ_FLAG_CLICKABLE);
    }
  }
  cal_dot = c5_ui_panel(canvas, 0, 0, 10, 10, 0xFF0000);
  lv_obj_set_style_radius(cal_dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_remove_flag(cal_dot, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_hidden(cal_dot, true);
  lv_obj_add_event_cb(canvas, cal_track, LV_EVENT_ALL, NULL);

  cal_coords = c5_ui_text(c5_ui_root, "X:-- Y:--", 72, 6, DARK, 98);
  lv_obj_set_style_text_font(cal_coords, &lv_font_montserrat_12, 0);
  lv_obj_remove_flag(cal_coords, LV_OBJ_FLAG_CLICKABLE);
  c5_ui_button(c5_ui_root, "< Back", 3, 2, 65, 32, 0x334155, cal_back, NULL);
  c5_ui_button(c5_ui_root, "Hide", 174, 2, 63, 32, 0x334155, cal_toggle, NULL);

  cal_controls = c5_ui_panel(c5_ui_root, 42, 68, 156, 184, 0x334155);
  lv_obj_set_style_radius(cal_controls, 8, 0);
  lv_obj_set_style_bg_opa(cal_controls, LV_OPA_80, 0);
  lv_obj_remove_flag(cal_controls, LV_OBJ_FLAG_CLICKABLE);
  for (int i = 0; i < 4; ++i) {
    int y = 4 + i * 34;
    c5_ui_button(cal_controls, "-", 3, y, 35, 32, BLUE, cal_step,
                 (void *)(intptr_t)(i * 2));
    cal_values[i] = c5_ui_text(cal_controls, "", 40, y + 8, 0xFFFFFF, 76);
    lv_obj_set_style_text_align(cal_values[i], LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(cal_values[i], &lv_font_montserrat_12, 0);
    lv_obj_remove_flag(cal_values[i], LV_OBJ_FLAG_CLICKABLE);
    c5_ui_button(cal_controls, "+", 118, y, 35, 32, BLUE, cal_step,
                 (void *)(intptr_t)(i * 2 + 1));
  }
  c5_ui_button(cal_controls, "Reset", 3, 142, 72, 38, 0x475569, cal_reset,
               NULL);
  cal_status = c5_ui_text(cal_controls, "Saved", 78, 154, 0xFFFFFF, 75);
  lv_obj_set_style_text_font(cal_status, &lv_font_montserrat_12, 0);
  lv_obj_remove_flag(cal_status, LV_OBJ_FLAG_CLICKABLE);
  cal_sync();
}

static lv_obj_t *touch_value_labels[2];
static lv_obj_t *touch_save_label;

static void touch_sync(void) {
  lv_label_set_text_fmt(touch_value_labels[0], "%+d px",
                        touch_settings_get_x());
  lv_label_set_text_fmt(touch_value_labels[1], "%+d px",
                        touch_settings_get_y());
}

static void touch_apply(int x, int y) {
  if (x < TOUCH_OFFSET_MIN)
    x = TOUCH_OFFSET_MIN;
  if (x > TOUCH_OFFSET_MAX)
    x = TOUCH_OFFSET_MAX;
  if (y < TOUCH_OFFSET_MIN)
    y = TOUCH_OFFSET_MIN;
  if (y > TOUCH_OFFSET_MAX)
    y = TOUCH_OFFSET_MAX;
  esp_err_t err = touch_settings_set(x, y);
  lv_label_set_text(touch_save_label, err == ESP_OK ? "Saved automatically"
                                                    : "Save failed; check log");
  if (err != ESP_OK)
    ESP_LOGE(TAG, "Touch setting: %s", esp_err_to_name(err));
  touch_sync();
}

static void touch_step_clicked(lv_event_t *e) {
  intptr_t action = (intptr_t)lv_event_get_user_data(e);
  int step = (action & 1) ? 1 : -1;
  int x = touch_settings_get_x();
  int y = touch_settings_get_y();
  if (action >= 2)
    y += step;
  else
    x += step;
  touch_apply(x, y);
}

static void touch_reset_clicked(lv_event_t *e) {
  (void)e;
  touch_apply(0, 0);
}

static void touch_stepper_create(int axis) {
  lv_obj_t *row = c5_ui_panel(c5_settings_scroll, 0, 0, 226, 73, 0xFFFFFF);
  lv_obj_set_style_radius(row, 8, 0);
  c5_ui_text(row, axis ? "Y offset (+ up)" : "X offset (+ right)", 10, 5, DARK,
             205);
  lv_obj_t *stepper = c5_ui_panel(row, 12, 25, 202, 43, BG);
  lv_obj_set_style_radius(stepper, 8, 0);
  intptr_t action = axis * 2;
  c5_ui_button(stepper, "-", 4, 2, 46, 39, BLUE, touch_step_clicked,
               (void *)action);
  touch_value_labels[axis] = c5_ui_text(stepper, "", 54, 12, DARK, 94);
  lv_obj_set_style_text_align(touch_value_labels[axis], LV_TEXT_ALIGN_CENTER,
                              0);
  c5_ui_button(stepper, "+", 152, 2, 46, 39, BLUE, touch_step_clicked,
               (void *)(action + 1));
}

/* Draw the corrected LVGL pointer relative to the test box. */
static void touch_test_event(lv_event_t *e) {
  lv_obj_t *box = lv_event_get_current_target(e);
  lv_obj_t *dot = (lv_obj_t *)lv_event_get_user_data(e);
  lv_event_code_t code = lv_event_get_code(e);
  lv_obj_t *scroller = lv_obj_get_parent(box);

  if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
    lv_obj_set_hidden(dot, true);
    lv_obj_set_scrollable(scroller, true);
    return;
  }
  if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING)
    return;

  lv_indev_t *indev = lv_indev_active();
  if (!indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER)
    return;

  /* Prevent the settings page from scrolling while testing a drag. */
  lv_obj_set_scrollable(scroller, false);
  lv_point_t point;
  lv_area_t area;
  lv_indev_get_point(indev, &point);
  lv_obj_get_coords(box, &area);

  if (point.x < area.x1 || point.x > area.x2 || point.y < area.y1 ||
      point.y > area.y2) {
    lv_obj_set_hidden(dot, true);
    return;
  }

  /* Center the 10px dot on the actual corrected touch coordinate. */
  lv_obj_set_pos(dot, point.x - area.x1 - 5, point.y - area.y1 - 5);
  lv_obj_set_hidden(dot, false);
}

static void touch_test_create(void) {
  settings_line("Touch test: press and drag below.");
  lv_obj_t *box = c5_ui_panel(c5_settings_scroll, 0, 0, 226, 150, 0xB0B0B0);
  lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
  lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
  lv_obj_t *dot = c5_ui_panel(box, 0, 0, 10, 10, 0xFF0000);
  lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_hidden(dot, true);
  lv_obj_add_event_cb(box, touch_test_event, LV_EVENT_ALL, dot);
}

static lv_obj_t *touch_scale_labels[2];
static lv_obj_t *touch_scale_save_label;

static void touch_scale_sync(void) {
  lv_label_set_text_fmt(touch_scale_labels[0], "%d%%",
                        touch_settings_get_scale_x());
  lv_label_set_text_fmt(touch_scale_labels[1], "%d%%",
                        touch_settings_get_scale_y());
}

static void touch_scale_apply(int x, int y) {
  if (x < TOUCH_SCALE_MIN)
    x = TOUCH_SCALE_MIN;
  if (x > TOUCH_SCALE_MAX)
    x = TOUCH_SCALE_MAX;
  if (y < TOUCH_SCALE_MIN)
    y = TOUCH_SCALE_MIN;
  if (y > TOUCH_SCALE_MAX)
    y = TOUCH_SCALE_MAX;
  esp_err_t err = touch_settings_set_scale(x, y);
  lv_label_set_text(touch_scale_save_label, err == ESP_OK
                                                ? "Scaling saved automatically"
                                                : "Save failed; check log");
  if (err != ESP_OK)
    ESP_LOGE(TAG, "Touch scale: %s", esp_err_to_name(err));
  touch_scale_sync();
}

static void touch_scale_step_clicked(lv_event_t *e) {
  intptr_t action = (intptr_t)lv_event_get_user_data(e);
  int step = (action & 1) ? 1 : -1;
  int x = touch_settings_get_scale_x();
  int y = touch_settings_get_scale_y();
  if (action >= 2)
    y += step;
  else
    x += step;
  touch_scale_apply(x, y);
}

static void touch_scale_reset_clicked(lv_event_t *e) {
  (void)e;
  touch_scale_apply(TOUCH_SCALE_DEFAULT, TOUCH_SCALE_DEFAULT);
}

static void touch_scale_stepper_create(int axis) {
  lv_obj_t *row = c5_ui_panel(c5_settings_scroll, 0, 0, 226, 73, 0xFFFFFF);
  lv_obj_set_style_radius(row, 8, 0);
  c5_ui_text(row, axis ? "Y Scale" : "X Scale", 10, 5, DARK, 205);
  lv_obj_t *stepper = c5_ui_panel(row, 12, 25, 202, 43, BG);
  lv_obj_set_style_radius(stepper, 8, 0);
  intptr_t action = axis * 2;
  c5_ui_button(stepper, "-", 4, 2, 46, 39, BLUE, touch_scale_step_clicked,
               (void *)action);
  touch_scale_labels[axis] = c5_ui_text(stepper, "", 54, 12, DARK, 94);
  lv_obj_set_style_text_align(touch_scale_labels[axis], LV_TEXT_ALIGN_CENTER,
                              0);
  c5_ui_button(stepper, "+", 152, 2, 46, 39, BLUE, touch_scale_step_clicked,
               (void *)(action + 1));
}

static void touch_scale_create(void) {
  settings_line("Touch Scaling");
  settings_line("Increase scale if touches drift toward the center.");
  touch_scale_stepper_create(0);
  touch_scale_stepper_create(1);
  c5_ui_button(c5_settings_scroll, "Reset scaling", 0, 0, 226, 36, 0x475569,
               touch_scale_reset_clicked, NULL);
  touch_scale_save_label = c5_ui_text(
      c5_settings_scroll, "Scaling saved automatically", 0, 0, MUTED, 224);
  settings_line("Range: 80% to 130%. Default: 100%.");
  touch_scale_sync();
}

void settings_touch_create(void) {
  settings_base("Touch Settings", c5_ui_to_settings);
  touch_stepper_create(0);
  touch_stepper_create(1);
  c5_ui_button(c5_settings_scroll, "Reset offsets", 0, 0, 226, 36, 0x475569,
               touch_reset_clicked, NULL);
  touch_save_label =
      c5_ui_text(c5_settings_scroll, "Saved automatically", 0, 0, MUTED, 224);
  settings_line("Range: -5 to +5 pixels per axis.");
  touch_sync();
  touch_test_create();
  touch_scale_create();
  settings_line("Full-screen Calibration");
  settings_row("Calibration Scale", P_TOUCH_CALIBRATION);
  settings_line("Adjust scaling and offsets on the full-screen test grid.");
}
