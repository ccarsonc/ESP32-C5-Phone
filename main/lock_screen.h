#pragma once
#include <stdbool.h>
#include "esp_err.h"

/* All UI functions run under the LVGL lock. */
void lock_screen_init(void);
void lock_screen_create(void);
void lock_screen_off_create(void);
void lock_screen_off_power(bool off);
void screens_lock_toggle(void);
void screens_lock_unlock(void);
/* Implemented in main.c, controls the LCD panel itself. */
esp_err_t lock_screen_panel_power(bool on);
