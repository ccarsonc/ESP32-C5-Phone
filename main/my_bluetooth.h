#pragma once
#include <stdbool.h>
#include "lvgl.h"
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
/* UI lifecycle functions: call from the LVGL/application task. */
void my_bluetooth_create(lv_obj_t *parent, void (*back)(void));
void my_bluetooth_stop(void);
bool my_bluetooth_busy(void);
/* Bluetooth manager hooks. Register before starting the NimBLE host. */
esp_err_t my_bluetooth_register_service(void);
void my_bluetooth_host_reset(void);
#ifdef __cplusplus
}
#endif
