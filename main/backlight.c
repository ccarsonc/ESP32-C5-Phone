#include "backlight.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "nvs.h"

#define BL_GPIO 25
#define BL_MODE LEDC_LOW_SPEED_MODE
#define BL_TIMER LEDC_TIMER_0
#define BL_CHANNEL LEDC_CHANNEL_0
#define BL_MAX_DUTY 1023

static const char *TAG = "BACKLIGHT";
static int brightness = 100;
static bool initialized = false;

esp_err_t backlight_init(void) {
  if (initialized)
    return ESP_OK;

  nvs_handle_t handle;
  uint8_t saved = 100;

  if (nvs_open("c5_settings", NVS_READONLY, &handle) == ESP_OK) {
    nvs_get_u8(handle, "brightness", &saved);
    nvs_close(handle);
  }

  brightness = saved >= 5 && saved <= 100 ? saved : 100;

  ledc_timer_config_t timer = {.speed_mode = BL_MODE,
                               .duty_resolution = LEDC_TIMER_10_BIT,
                               .timer_num = BL_TIMER,
                               .freq_hz = 5000,
                               .clk_cfg = LEDC_AUTO_CLK};

  esp_err_t err = ledc_timer_config(&timer);

  if (err != ESP_OK)
    return err;

  ledc_channel_config_t channel = {.gpio_num = BL_GPIO,
                                   .speed_mode = BL_MODE,
                                   .channel = BL_CHANNEL,
                                   .intr_type = LEDC_INTR_DISABLE,
                                   .timer_sel = BL_TIMER,
                                   .duty = brightness * BL_MAX_DUTY / 100,
                                   .hpoint = 0};

  err = ledc_channel_config(&channel);

  if (err != ESP_OK)
    return err;

  initialized = true;

  ESP_LOGI(TAG, "Brightness: %d%%", brightness);

  return ESP_OK;
}

esp_err_t backlight_set(int value) {
  if (!initialized)
    return ESP_ERR_INVALID_STATE;

  if (value < 5)
    value = 5;

  if (value > 100)
    value = 100;

  uint32_t duty = value * BL_MAX_DUTY / 100;

  esp_err_t err = ledc_set_duty(BL_MODE, BL_CHANNEL, duty);

  if (err != ESP_OK)
    return err;

  err = ledc_update_duty(BL_MODE, BL_CHANNEL);

  if (err == ESP_OK)
    brightness = value;

  return err;
}

int backlight_get(void) { return brightness; }

esp_err_t backlight_save(void) {
  nvs_handle_t handle;

  esp_err_t err = nvs_open("c5_settings", NVS_READWRITE, &handle);

  if (err != ESP_OK)
    return err;

  err = nvs_set_u8(handle, "brightness", (uint8_t)brightness);

  if (err == ESP_OK)
    err = nvs_commit(handle);

  nvs_close(handle);

  return err;
}