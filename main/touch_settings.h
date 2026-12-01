#pragma once
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
#define TOUCH_OFFSET_MIN (-5)
#define TOUCH_OFFSET_MAX 5
#define TOUCH_SCALE_MIN 80
#define TOUCH_SCALE_MAX 130
#define TOUCH_SCALE_DEFAULT 100
int touch_settings_get_x(void);
int touch_settings_get_y(void);
esp_err_t touch_settings_set(int x, int y);
int touch_settings_get_scale_x(void);
int touch_settings_get_scale_y(void);
esp_err_t touch_settings_set_scale(int x, int y);
#ifdef __cplusplus
}
#endif
