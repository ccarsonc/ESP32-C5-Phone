#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize once after NVS and before opening the Wi-Fi settings page. */
void settings_wifi_init(void);
bool settings_wifi_enabled(void);
void settings_wifi_create(void);

#ifdef __cplusplus
}
#endif
