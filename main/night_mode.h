#pragma once
#include "esp_err.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Call on the LVGL thread after display and NVS initialization. */
esp_err_t night_mode_init(void);
esp_err_t night_mode_set(bool enabled);
bool night_mode_get(void);
/* Intensity is actual overlay opacity (0..75%); color 0=red, 100=orange. */
int night_mode_get_intensity(void);
int night_mode_get_color(void);
esp_err_t night_mode_set_intensity(int value);
esp_err_t night_mode_set_color(int value);
esp_err_t night_mode_save(void);
esp_err_t dark_mode_set(bool enabled);
bool dark_mode_get(void);
#ifdef __cplusplus
}
#endif
