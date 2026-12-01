
#pragma once

#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  NOTIFY_RADIO,
  NOTIFY_WIFI,
  NOTIFY_BT,
  NOTIFY_SOUND
} notification_control_t;

typedef struct {
  bool (*get_enabled)(notification_control_t control);
  void (*set_enabled)(notification_control_t control, bool enabled);

  uint8_t (*get_brightness)(void);
  void (*set_brightness)(uint8_t brightness);
} notification_controls_t;

void notification_menu_init(void);

void notification_menu_bind_controls(const notification_controls_t *controls);

void notification_menu_open(void);
void notification_menu_close(void);
bool notification_menu_is_open(void);

void notification_menu_post(const char *title, const char *message);

void notification_menu_clear(void);

void notification_menu_log(const char *message);
void notification_menu_capture_logs(void);

#ifdef __cplusplus
}
#endif
