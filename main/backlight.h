#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t backlight_init(void);
esp_err_t backlight_set(int brightness);
int backlight_get(void);
esp_err_t backlight_save(void);

#ifdef __cplusplus
}
#endif