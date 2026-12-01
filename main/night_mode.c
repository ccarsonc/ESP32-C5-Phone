#include "night_mode.h"
#include "esp_log.h"
#include "lvgl.h"
#include "nvs.h"

#define NIGHT_DEFAULT_INTENSITY 40
#define NIGHT_DEFAULT_COLOR 100
static uint8_t intensity = NIGHT_DEFAULT_INTENSITY;
static uint8_t color = NIGHT_DEFAULT_COLOR;
static bool parameters_dirty;

static uint32_t tint_color(void) {
  return 0xA00000u | (((uint32_t)color * 64u / 100u) << 8);
}
static lv_obj_t *overlay;
static bool night_enabled, dark_enabled;
static bool initialized;

static esp_err_t save_value(const char *key, uint8_t value) {
  nvs_handle_t h;
  esp_err_t err = nvs_open("c5_settings", NVS_READWRITE, &h);
  if (err != ESP_OK)
    return err;
  err = nvs_set_u8(h, key, value);
  if (err == ESP_OK)
    err = nvs_commit(h);
  nvs_close(h);
  return err;
}

static void overlay_deleted(lv_event_t *e) {
  (void)e;
  overlay = NULL;
}

static esp_err_t ensure_overlay(void) {
  if (overlay)
    return ESP_OK;
  if (!lv_display_get_default())
    return ESP_ERR_INVALID_STATE;
  overlay = lv_obj_create(lv_layer_top());
  if (!overlay)
    return ESP_ERR_NO_MEM;
  lv_obj_remove_style_all(overlay);
  lv_obj_set_size(overlay, lv_pct(100), lv_pct(100));
  lv_obj_set_pos(overlay, 0, 0);
  lv_obj_set_style_bg_color(overlay, lv_color_hex(tint_color()), 0);
  lv_obj_set_style_bg_opa(overlay,
                          (lv_opa_t)((uint32_t)intensity * 255u / 100u), 0);
  lv_obj_remove_flag(overlay, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_event_cb(overlay, overlay_deleted, LV_EVENT_DELETE, NULL);
  return ESP_OK;
}

static void apply_night(void) {
  lv_obj_set_style_bg_color(overlay, lv_color_hex(tint_color()), 0);
  lv_obj_set_style_bg_opa(overlay,
                          (lv_opa_t)((uint32_t)intensity * 255u / 100u), 0);
  if (night_enabled) {
    lv_obj_move_foreground(overlay);
    lv_obj_remove_flag(overlay, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);
  }
}

esp_err_t night_mode_init(void) {
  esp_err_t err = ensure_overlay();
  if (err != ESP_OK)
    return err;
  if (!initialized) {
    nvs_handle_t h;
    if (nvs_open("c5_settings", NVS_READONLY, &h) == ESP_OK) {
      uint8_t value = 0;
      if (nvs_get_u8(h, "night_mode", &value) == ESP_OK)
        night_enabled = value != 0;
      if (nvs_get_u8(h, "dark_mode", &value) == ESP_OK)
        dark_enabled = value != 0;
      if (nvs_get_u8(h, "night_intensity", &value) == ESP_OK && value <= 75)
        intensity = value;
      if (nvs_get_u8(h, "night_color", &value) == ESP_OK && value <= 100)
        color = value;
      nvs_close(h);
    }
    initialized = true;
  }
  apply_night();
  return ESP_OK;
}

esp_err_t night_mode_set(bool enabled) {
  esp_err_t err = night_mode_init();
  if (err != ESP_OK)
    return err;
  if (enabled == night_enabled)
    return ESP_OK;
  err = save_value("night_mode", enabled);
  if (err != ESP_OK)
    return err;
  night_enabled = enabled;
  apply_night();
  return ESP_OK;
}

bool night_mode_get(void) { return night_enabled; }
bool dark_mode_get(void) { return dark_enabled; }

/* Preference only; actual theme implementation will be added later. */
esp_err_t dark_mode_set(bool enabled) {
  if (enabled == dark_enabled)
    return ESP_OK;
  esp_err_t err = save_value("dark_mode", enabled);
  if (err == ESP_OK)
    dark_enabled = enabled;
  return err;
}

int night_mode_get_intensity(void) { return intensity; }
int night_mode_get_color(void) { return color; }

esp_err_t night_mode_set_intensity(int value) {
  if (value < 0 || value > 75)
    return ESP_ERR_INVALID_ARG;
  esp_err_t err = night_mode_init();
  if (err != ESP_OK)
    return err;
  if (intensity != value) {
    intensity = (uint8_t)value;
    parameters_dirty = true;
    apply_night();
  }
  return ESP_OK;
}

esp_err_t night_mode_set_color(int value) {
  if (value < 0 || value > 100)
    return ESP_ERR_INVALID_ARG;
  esp_err_t err = night_mode_init();
  if (err != ESP_OK)
    return err;
  if (color != value) {
    color = (uint8_t)value;
    parameters_dirty = true;
    apply_night();
  }
  return ESP_OK;
}

esp_err_t night_mode_save(void) {
  if (!parameters_dirty)
    return ESP_OK;
  nvs_handle_t h;
  esp_err_t err = nvs_open("c5_settings", NVS_READWRITE, &h);
  if (err != ESP_OK)
    return err;
  err = nvs_set_u8(h, "night_intensity", intensity);
  if (err == ESP_OK)
    err = nvs_set_u8(h, "night_color", color);
  if (err == ESP_OK)
    err = nvs_commit(h);
  nvs_close(h);
  if (err == ESP_OK)
    parameters_dirty = false;
  return err;
}
