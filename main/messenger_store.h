#pragma once
#include "esp_err.h"
#include "messenger.hpp"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define STORE_CONTACTS_MAX 16
#define STORE_HISTORY_MAX 72
#define STORE_NAME_MAX 23

typedef struct {
  int32_t id;
  char name[STORE_NAME_MAX + 1];
} store_contact_t;
typedef struct {
  int32_t peer;
  int32_t sender;
  int32_t recipient;
  uint64_t timestamp;
  uint8_t outgoing;
  char text[MESSENGER_MAX_TEXT + 1];
} store_message_t;

typedef struct {
  char me_name[STORE_NAME_MAX + 1];
  store_contact_t contacts[STORE_CONTACTS_MAX];
  uint16_t contact_count;
  store_message_t history[STORE_HISTORY_MAX];
  uint16_t history_count;
} store_data_t;

void store_init(void);
const store_data_t *store_get(void);
esp_err_t store_set_me(const char *name);
esp_err_t store_upsert_contact(int32_t id, const char *name);
esp_err_t store_remove_contact(int32_t id);
esp_err_t store_add_message(const messenger_message_t *message, bool outgoing);
const char *store_contact_name(int32_t id, char *fallback,
                               size_t fallback_size);

/* Pairing is persisted separately to preserve existing contacts/history NVS. */
bool store_is_paired(int32_t id);
esp_err_t store_set_paired(int32_t id, bool paired);
esp_err_t store_delete_chat(int32_t peer_id);