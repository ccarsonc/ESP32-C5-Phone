
#include "notification_controls.h"
#include "notification_menu.h"

#include "backlight.h"
#include "esp_err.h"
#include "esp_log.h"
#include "my_settings.h"
#include "net_manager.h"
#include "screens.h"

#include "bt_manager.h"
#include <stdbool.h>
#include <stdint.h>

static const char *TAG = "QUICK_CONTROLS";

static bool get_enabled(notification_control_t control) {
  switch (control) {
  case NOTIFY_RADIO:
    return screens_radio_enabled();

  case NOTIFY_WIFI:
    return net_manager_enabled();

  case NOTIFY_BT:
    return bt_manager_enabled();

  case NOTIFY_SOUND:
    return false;

  default:
    return false;
  }
}

static void set_enabled(notification_control_t control, bool enabled) {
  esp_err_t err = ESP_OK;

  switch (control) {
  case NOTIFY_RADIO:
    err = settings_radio_set_enabled(enabled);
    break;

  case NOTIFY_WIFI:
    err = net_manager_set_enabled(enabled);
    break;

  case NOTIFY_BT:
    err = bt_manager_set_enabled(enabled);
    break;

  case NOTIFY_SOUND:
    err = ESP_ERR_NOT_SUPPORTED;
    break;

  default:
    return;
  }

  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Control %d: %s", control, esp_err_to_name(err));
  }
}

static uint8_t get_brightness(void) {
  int value = backlight_get();

  if (value < 0)
    value = 0;

  if (value > 100)
    value = 100;

  return (uint8_t)value;
}

static void set_brightness(uint8_t brightness) {
  if (brightness < 5)
    brightness = 5;

  if (brightness > 100)
    brightness = 100;

  esp_err_t err = backlight_set(brightness);

  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Brightness: %s", esp_err_to_name(err));
  }
}

void notification_controls_init(void) {
  static const notification_controls_t binding = {
      .get_enabled = get_enabled,
      .set_enabled = set_enabled,
      .get_brightness = get_brightness,
      .set_brightness = set_brightness};

  notification_menu_bind_controls(&binding);

  ESP_LOGI(TAG, "Notification controls connected");
}
