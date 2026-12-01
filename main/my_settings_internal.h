
#pragma once
#include "my_settings.h"
extern lv_obj_t *c5_settings_scroll;
void settings_base(const char *title, lv_event_cb_t back);
void settings_line(const char *value);
void settings_row(const char *caption, page_t destination);
void settings_display_create(void);
void settings_display_leave(page_t old, page_t next);
void settings_touch_create(void);
void settings_calibration_create(void);
