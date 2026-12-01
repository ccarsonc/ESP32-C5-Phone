
#pragma once
#include "esp_err.h"
#include "ui_internal.h"
#include <stdbool.h>

esp_err_t settings_radio_set_enabled(bool enabled);

void my_settings_init(void);
bool my_settings_render(page_t page);
void my_settings_leave(page_t old, page_t next);
