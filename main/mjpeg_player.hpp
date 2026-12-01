
#pragma once
#include "lvgl.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Call from LVGL context. Parent must remain valid until exit. */
void mjpeg_player_create(lv_obj_t *parent, void (*back)(void));
void mjpeg_player_close(void);
#ifdef __cplusplus
}
#endif
