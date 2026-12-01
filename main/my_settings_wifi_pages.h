
#pragma once
#include "lvgl.h"
#include "net_manager.h"
void wifi_credentials_open(lv_obj_t *parent, const char *ssid, bool secured,
                           bool edit);
bool wifi_credentials_visible(void);
void wifi_saved_open(lv_event_t *e);
bool wifi_saved_visible(void);
void wifi_credentials_close(void);
void wifi_saved_close(void);
