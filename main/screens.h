#pragma once

#include "esp_err.h"
#include "include/lvgl/lv_types.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* All functions must be called while holding the LVGL port lock. */
void screens_init(void);
void screens_tick(void);
esp_err_t screens_ensure_messenger(void);
bool screens_messenger_ready(void);
void c5_ui_to_mjpeg(lv_event_t *e);

bool screens_radio_enabled(void);

bool screens_messenger_ready(void);

esp_err_t screens_ensure_messenger(void);

void screens_radio_disabled(void);

#ifdef __cplusplus
}
#endif
