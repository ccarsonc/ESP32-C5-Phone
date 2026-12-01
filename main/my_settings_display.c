#include "backlight.h"
#include "esp_log.h"
#include "my_settings_internal.h"
#include "night_mode.h"
#include <stdio.h>
static const char *TAG = "C5_DISPLAY";
#define BRIGHTNESS_MIN 5
#define BRIGHTNESS_MAX 100
#define BRIGHTNESS_STEP 5

static lv_obj_t *brightness_slider;
static lv_obj_t *brightness_label;
static lv_obj_t *brightness_step_label;
static bool brightness_dirty;
static bool brightness_syncing;

static void brightness_sync(void) {
  int value = backlight_get();
  brightness_syncing = true;
  lv_slider_set_value(brightness_slider, value, LV_ANIM_OFF);
  lv_label_set_text_fmt(brightness_label, "%d%%", value);
  lv_label_set_text_fmt(brightness_step_label, "%d%%", value);
  brightness_syncing = false;
}

static void brightness_save_setting(void) {
  if (!brightness_dirty)
    return;
  esp_err_t err = backlight_save();
  if (err == ESP_OK)
    brightness_dirty = false;
  else
    ESP_LOGE(TAG, "Save brightness: %s", esp_err_to_name(err));
}

static void brightness_apply(int value) {
  if (value < BRIGHTNESS_MIN)
    value = BRIGHTNESS_MIN;
  if (value > BRIGHTNESS_MAX)
    value = BRIGHTNESS_MAX;
  if (value != backlight_get()) {
    esp_err_t err = backlight_set(value);
    if (err == ESP_OK)
      brightness_dirty = true;
    else
      ESP_LOGE(TAG, "Brightness: %s", esp_err_to_name(err));
  }
  brightness_sync();
}

static void brightness_changed(lv_event_t *e) {
  if (brightness_syncing)
    return;
  brightness_apply(lv_slider_get_value(lv_event_get_target(e)));
}

static void brightness_released(lv_event_t *e) {
  (void)e;
  brightness_save_setting();
}

static void brightness_step_clicked(lv_event_t *e) {
  int step = (int)(intptr_t)lv_event_get_user_data(e);
  brightness_apply(backlight_get() + step);
  brightness_save_setting();
}

static lv_obj_t *night_controls;
static lv_obj_t *night_intensity_label;
static lv_obj_t *night_color_label;
static bool night_slider_syncing;
static lv_obj_t *night_sliders[2];
static lv_obj_t *night_step_labels[2];
#define NIGHT_STEP 5

static void night_save_settings(void) {
  esp_err_t err = night_mode_save();
  if (err != ESP_OK)
    ESP_LOGE(TAG, "Save night filter: %s", esp_err_to_name(err));
}

static void night_slider_released(lv_event_t *e) {
  (void)e;
  night_save_settings();
}

static void night_apply(bool is_color, int value) {
  int max = is_color ? 100 : 75;
  if (value < 0)
    value = 0;
  if (value > max)
    value = max;
  int index = is_color ? 1 : 0;
  int actual = is_color ? night_mode_get_color() : night_mode_get_intensity();
  if (value != actual) {
    esp_err_t err = is_color ? night_mode_set_color(value)
                             : night_mode_set_intensity(value);
    if (err != ESP_OK)
      ESP_LOGE(TAG, "Night filter: %s", esp_err_to_name(err));
  }
  actual = is_color ? night_mode_get_color() : night_mode_get_intensity();
  night_slider_syncing = true;
  lv_slider_set_value(night_sliders[index], actual, LV_ANIM_OFF);
  lv_label_set_text_fmt(is_color ? night_color_label : night_intensity_label,
                        "%d%%", actual);
  lv_label_set_text_fmt(night_step_labels[index], "%d%%", actual);
  night_slider_syncing = false;
}

static void night_slider_changed(lv_event_t *e) {
  if (night_slider_syncing)
    return;
  bool is_color = (intptr_t)lv_event_get_user_data(e) != 0;
  night_apply(is_color, lv_slider_get_value(lv_event_get_target(e)));
}

static void night_step_clicked(lv_event_t *e) {
  intptr_t action = (intptr_t)lv_event_get_user_data(e);
  bool is_color = action >= 2;
  int step = (action & 1) ? NIGHT_STEP : -NIGHT_STEP;
  int value = is_color ? night_mode_get_color() : night_mode_get_intensity();
  night_apply(is_color, value + step);
  night_save_settings();
}

static void night_slider_create(lv_obj_t *parent, int y, bool is_color) {
  c5_ui_text(parent, is_color ? "Color" : "Intensity", 12, y, DARK, 140);
  lv_obj_t *label = c5_ui_text(parent, "", 160, y, DARK, 56);
  int value = is_color ? night_mode_get_color() : night_mode_get_intensity();
  if (is_color)
    night_color_label = label;
  else
    night_intensity_label = label;
  lv_label_set_text_fmt(label, "%d%%", value);
  lv_obj_t *slider = lv_slider_create(parent);
  night_sliders[is_color ? 1 : 0] = slider;
  lv_obj_set_size(slider, 190, 12);
  lv_obj_set_pos(slider, 18, y + 30);
  lv_slider_set_range(slider, 0, is_color ? 100 : 75);
  lv_slider_set_value(slider, value, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(
      slider, lv_color_hex(is_color ? 0xB91C1C : 0xCBD5E1), LV_PART_MAIN);
  if (is_color) {
    lv_obj_set_style_bg_grad_color(slider, lv_color_hex(0xF97316),
                                   LV_PART_MAIN);
    lv_obj_set_style_bg_grad_dir(slider, LV_GRAD_DIR_HOR, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slider, LV_OPA_TRANSP, LV_PART_INDICATOR);
  } else {
    lv_obj_set_style_bg_color(slider, lv_color_hex(0xC2410C),
                              LV_PART_INDICATOR);
  }
  lv_obj_set_style_bg_color(slider, lv_color_hex(0xEA580C), LV_PART_KNOB);
  lv_obj_add_event_cb(slider, night_slider_changed, LV_EVENT_VALUE_CHANGED,
                      (void *)(intptr_t)is_color);
  lv_obj_add_event_cb(slider, night_slider_released, LV_EVENT_RELEASED, NULL);
  lv_obj_add_event_cb(slider, night_slider_released, LV_EVENT_PRESS_LOST, NULL);
  c5_ui_text(parent, is_color ? "Red" : "Light", 12, y + 49, MUTED, 80);
  c5_ui_text(parent, is_color ? "Orange" : "Strong", 154, y + 49, MUTED, 66);
  lv_obj_t *stepper = c5_ui_panel(parent, 12, y + 72, 202, 46, BG);
  lv_obj_set_style_radius(stepper, 8, 0);
  intptr_t action = is_color ? 2 : 0;
  c5_ui_button(stepper, "-", 4, 3, 46, 40, 0xC2410C, night_step_clicked,
               (void *)action);
  lv_obj_t *step_label = c5_ui_text(stepper, "", 54, 14, DARK, 94);
  night_step_labels[is_color ? 1 : 0] = step_label;
  lv_obj_set_style_text_align(step_label, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_text_fmt(step_label, "%d%%", value);
  c5_ui_button(stepper, "+", 152, 3, 46, 40, 0xC2410C, night_step_clicked,
               (void *)(action + 1));
}

static void display_mode_changed(lv_event_t *e) {
  lv_obj_t *sw = lv_event_get_target(e);
  bool night = (intptr_t)lv_event_get_user_data(e) != 0;
  bool enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
  esp_err_t err = night ? night_mode_set(enabled) : dark_mode_set(enabled);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Display mode: %s", esp_err_to_name(err));
    bool actual = night ? night_mode_get() : dark_mode_get();
    if (actual)
      lv_obj_add_state(sw, LV_STATE_CHECKED);
    else
      lv_obj_remove_state(sw, LV_STATE_CHECKED);
  }
  if (night && night_controls) {
    lv_obj_set_hidden(night_controls, !night_mode_get());
    if (!night_mode_get())
      night_save_settings();
  }
}

static void display_mode_row(const char *title, const char *subtitle,
                             bool night) {
  lv_obj_t *row = c5_ui_panel(c5_settings_scroll, 0, 0, 226, 50, 0xFFFFFF);
  lv_obj_set_style_radius(row, 8, 0);
  c5_ui_text(row, title, 10, 5, DARK, 145);
  lv_obj_t *desc = c5_ui_text(row, subtitle, 10, 27, MUTED, 145);
  lv_obj_set_style_text_font(desc, &lv_font_montserrat_12, 0);
  lv_obj_t *sw = lv_switch_create(row);
  lv_obj_set_size(sw, 50, 27);
  lv_obj_set_pos(sw, 166, 11);
  if (night ? night_mode_get() : dark_mode_get())
    lv_obj_add_state(sw, LV_STATE_CHECKED);
  lv_obj_add_event_cb(sw, display_mode_changed, LV_EVENT_VALUE_CHANGED,
                      (void *)(intptr_t)night);
}

void settings_display_create(void) {
  settings_base("Display", c5_ui_to_settings);

  lv_obj_t *container =
      c5_ui_panel(c5_settings_scroll, 0, 0, 226, 142, 0xFFFFFF);
  lv_obj_set_style_radius(container, 8, 0);
  c5_ui_text(container, "Brightness", 12, 12, DARK, 140);
  brightness_label = c5_ui_text(container, "", 160, 12, DARK, 56);

  brightness_slider = lv_slider_create(container);
  lv_obj_set_size(brightness_slider, 190, 12);
  lv_obj_set_pos(brightness_slider, 18, 48);
  lv_slider_set_range(brightness_slider, BRIGHTNESS_MIN, BRIGHTNESS_MAX);
  lv_obj_set_style_bg_color(brightness_slider, lv_color_hex(0xCBD5E1),
                            LV_PART_MAIN);
  lv_obj_set_style_bg_color(brightness_slider, lv_color_hex(BLUE),
                            LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(brightness_slider, lv_color_hex(BLUE),
                            LV_PART_KNOB);
  lv_obj_add_event_cb(brightness_slider, brightness_changed,
                      LV_EVENT_VALUE_CHANGED, NULL);
  lv_obj_add_event_cb(brightness_slider, brightness_released, LV_EVENT_RELEASED,
                      NULL);
  lv_obj_add_event_cb(brightness_slider, brightness_released,
                      LV_EVENT_PRESS_LOST, NULL);

  /* Stepper directly below the slider. */
  lv_obj_t *stepper = c5_ui_panel(container, 12, 82, 202, 46, BG);
  lv_obj_set_style_radius(stepper, 8, 0);
  c5_ui_button(stepper, "-", 4, 3, 46, 40, BLUE, brightness_step_clicked,
               (void *)(intptr_t)(-BRIGHTNESS_STEP));
  brightness_step_label = c5_ui_text(stepper, "", 54, 14, DARK, 94);
  lv_obj_set_style_text_align(brightness_step_label, LV_TEXT_ALIGN_CENTER, 0);
  c5_ui_button(stepper, "+", 152, 3, 46, 40, BLUE, brightness_step_clicked,
               (void *)(intptr_t)BRIGHTNESS_STEP);

  brightness_sync();
  display_mode_row("Dark Mode", "Theme coming later", false);
  display_mode_row("Night Mode", "Warm color filter", true);
  night_controls = c5_ui_panel(c5_settings_scroll, 0, 0, 226, 270, 0xFFFFFF);
  lv_obj_set_style_radius(night_controls, 8, 0);
  night_slider_create(night_controls, 8, false);
  night_slider_create(night_controls, 140, true);
  lv_obj_set_hidden(night_controls, !night_mode_get());
  settings_line("Resolution: 240 x 320");
  settings_line("Orientation: Portrait");
  settings_line("Touch: XPT2046");
  settings_line("Brightness is saved automatically.");
}
void settings_display_leave(page_t old, page_t next) {
  if (old == P_DISPLAY && next != P_DISPLAY) {
    brightness_save_setting();
    night_save_settings();
  }
  night_controls = NULL;
  night_intensity_label = NULL;
  night_color_label = NULL;
  night_sliders[0] = night_sliders[1] = NULL;
  night_step_labels[0] = night_step_labels[1] = NULL;
  brightness_slider = brightness_label = brightness_step_label = NULL;
}
