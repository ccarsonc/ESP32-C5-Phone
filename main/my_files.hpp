#pragma once
#include "lvgl.h"
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Call from LVGL task. Parent is the existing 240x320 screen. */
void my_files_create(lv_obj_t *parent, void (*back)(void));
esp_err_t my_files_mount(void);
esp_err_t my_files_unmount(void);
bool my_files_is_mounted(void);
#ifdef __cplusplus
}
#endif
