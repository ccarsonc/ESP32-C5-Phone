#pragma once
#include "esp_err.h"
#include "lvgl.h"
#include <stdbool.h>
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif
void device_clock_init(void);
int device_clock_days(int y, int m);
bool device_clock_now(struct tm *out);
/* Public setter retains 24-hour input for existing callers. */
esp_err_t device_clock_set(int y, int m, int d, int h, int min);
esp_err_t device_clock_sync(void);
void device_clock_header(lv_obj_t *p, int y);
void device_clock_settings(lv_obj_t *p);
#ifdef __cplusplus
}
#endif
