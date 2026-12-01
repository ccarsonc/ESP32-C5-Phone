#pragma once
#include <stdint.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Call after nvs_flash_init(), before starting the radio. */
int32_t messenger_identity_get(void);
/* Persist for next boot; does not change the active radio identity. */
esp_err_t messenger_identity_save(int32_t id);
#ifdef __cplusplus
}
#endif
