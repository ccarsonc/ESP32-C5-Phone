#include "driver/ledc.h"
#include "esp_log.h"
#include "lock_screen.h"
#include "ui_internal.h"

/* Must match the channel configured in backlight.c. */
#define BL_MODE LEDC_LOW_SPEED_MODE
#define BL_CHANNEL LEDC_CHANNEL_0

static const char *TAG = "LOCK_OFF";
static uint32_t saved_duty;
static bool powered_off;

void lock_screen_off_create(void) {
  lv_obj_set_style_bg_color(c5_ui_root, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(c5_ui_root, LV_OPA_COVER, 0);
}

void lock_screen_off_power(bool off) {
  if (off == powered_off)
    return;

  esp_err_t err;
  if (off) {
    saved_duty = ledc_get_duty(BL_MODE, BL_CHANNEL);
    /* Stop PWM and hold the active-high backlight output LOW. */
    err = ledc_stop(BL_MODE, BL_CHANNEL, 0);
  } else {
    /* Draw the lock screen before restoring illumination. */
    lv_refr_now(lv_display_get_default());
    err = ledc_set_duty(BL_MODE, BL_CHANNEL, saved_duty);
    if (err == ESP_OK)
      err = ledc_update_duty(BL_MODE, BL_CHANNEL);
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Backlight %s: %s", off ? "off" : "on", esp_err_to_name(err));
    return;
  }
  powered_off = off;
}
