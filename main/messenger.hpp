#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define MESSENGER_LOCAL_ID 2
#define MESSENGER_BROADCAST_ID (-1)
#define MESSENGER_MAX_TEXT 40
typedef struct {
  int32_t from;
  int32_t to;
  uint64_t timestamp;
  char text[MESSENGER_MAX_TEXT + 1];
} messenger_message_t;
esp_err_t messenger_init(void);
esp_err_t messenger_send(int32_t recipient, const char *text);
bool messenger_poll(messenger_message_t *message);
typedef enum {
  MESSENGER_EVENT_FOUND,
  MESSENGER_EVENT_PAIR_REQUEST,
  MESSENGER_EVENT_PAIR_ACCEPTED,
  MESSENGER_EVENT_PAIR_DENIED
} messenger_event_type_t;
typedef struct {
  messenger_event_type_t type;
  int32_t device_id;
} messenger_event_t;
esp_err_t messenger_search(void);
esp_err_t messenger_pair_request(int32_t device_id);
esp_err_t messenger_pair_reply(int32_t device_id, bool accept);
bool messenger_poll_event(messenger_event_t *event);
// Synchronous driver lifecycle control; Settings persists the preference.
esp_err_t messenger_set_radio_enabled(bool enabled);
bool messenger_is_radio_enabled(void);
#ifdef __cplusplus
}
#endif
