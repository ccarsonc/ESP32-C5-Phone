#pragma once
#include <stdbool.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
#define BT_DEVICE_NAME "YellowBox-C5"
esp_err_t bt_manager_init(void);
esp_err_t bt_manager_set_enabled(bool enabled);
bool bt_manager_enabled(void);
bool bt_manager_ready(void);
const char *bt_manager_status(void);
#ifdef __cplusplus
}
#endif
