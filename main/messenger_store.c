#include "messenger_store.h"
#include "esp_log.h"
#include "nvs.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define STORE_MAGIC 0x43534D32u
#define STORE_VERSION 1u
static const char *TAG = "C5_STORE";
typedef struct {
  uint32_t magic, version;
  store_data_t data;
  uint32_t checksum;
} store_blob_t;
static store_blob_t db;
static void load_pairs(void);
static uint32_t checksum(const uint8_t *p, size_t n) {
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int b = 0; b < 8; b++)
      c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
  }
  return ~c;
}

static esp_err_t save(void) {
  db.magic = STORE_MAGIC;
  db.version = STORE_VERSION;
  db.checksum =
      checksum((const uint8_t *)&db, offsetof(store_blob_t, checksum));
  nvs_handle_t h;
  esp_err_t err = nvs_open("c5_msgs", NVS_READWRITE, &h);
  if (err != ESP_OK)
    return err;
  err = nvs_set_blob(h, "database", &db, sizeof(db));
  if (err == ESP_OK)
    err = nvs_commit(h);
  nvs_close(h);
  if (err != ESP_OK)
    ESP_LOGE(TAG, "NVS save failed: %s", esp_err_to_name(err));
  return err;
}

esp_err_t store_delete_chat(int32_t peer_id) {
  if (peer_id != MESSENGER_BROADCAST_ID &&
      (peer_id <= 0 || peer_id == MESSENGER_LOCAL_ID))
    return ESP_ERR_INVALID_ARG;

  size_t write_idx = 0;
  size_t old_count = db.data.history_count;
  for (size_t i = 0; i < old_count; i++) {
    if (db.data.history[i].peer == peer_id)
      continue;
    if (write_idx != i)
      db.data.history[write_idx] = db.data.history[i];
    write_idx++;
  }
  if (write_idx == old_count)
    return ESP_OK;

  memset(&db.data.history[write_idx], 0,
         (old_count - write_idx) * sizeof(db.data.history[0]));
  db.data.history_count = write_idx;

  esp_err_t err = save();
  if (err == ESP_OK)
    ESP_LOGI(TAG, "Deleted %u messages from chat %ld",
             (unsigned)(old_count - write_idx), (long)peer_id);
  else
    ESP_LOGE(TAG, "Failed to save deleted chat: %s", esp_err_to_name(err));
  return err;
}

void store_init(void) {
  memset(&db, 0, sizeof(db));
  nvs_handle_t h;
  bool loaded = false;
  if (nvs_open("c5_msgs", NVS_READONLY, &h) == ESP_OK) {
    size_t len = sizeof(db);
    if (nvs_get_blob(h, "database", &db, &len) == ESP_OK && len == sizeof(db) &&
        db.magic == STORE_MAGIC && db.version == STORE_VERSION &&
        db.data.contact_count <= STORE_CONTACTS_MAX &&
        db.data.history_count <= STORE_HISTORY_MAX &&
        db.checksum ==
            checksum((const uint8_t *)&db, offsetof(store_blob_t, checksum)))
      loaded = true;
    nvs_close(h);
  }
  if (!loaded) {
    memset(&db, 0, sizeof(db));
    snprintf(db.data.me_name, sizeof(db.data.me_name), "Me");
    db.data.contacts[0] = (store_contact_t){.id = 1, .name = "P4"};
    db.data.contacts[1] = (store_contact_t){.id = 3, .name = "Node 3"};
    db.data.contacts[2] = (store_contact_t){.id = 4, .name = "Node 4"};
    db.data.contact_count = 3;
    (void)save();
  }
  db.data.me_name[STORE_NAME_MAX] = '\0';
  for (size_t i = 0; i < db.data.contact_count; i++)
    db.data.contacts[i].name[STORE_NAME_MAX] = '\0';
  for (size_t i = 0; i < db.data.history_count; i++)
    db.data.history[i].text[MESSENGER_MAX_TEXT] = '\0';
  load_pairs();
  ESP_LOGI(TAG, "Loaded %u contacts, %u messages", db.data.contact_count,
           db.data.history_count);
}
const store_data_t *store_get(void) { return &db.data; }
esp_err_t store_set_me(const char *name) {
  if (!name || !name[0] || strlen(name) > STORE_NAME_MAX)
    return ESP_ERR_INVALID_ARG;
  snprintf(db.data.me_name, sizeof(db.data.me_name), "%s", name);
  return save();
}
esp_err_t store_upsert_contact(int32_t id, const char *name) {
  if (id <= 0 || id == MESSENGER_LOCAL_ID || !name || !name[0] ||
      strlen(name) > STORE_NAME_MAX)
    return ESP_ERR_INVALID_ARG;
  for (size_t i = 0; i < db.data.contact_count; i++)
    if (db.data.contacts[i].id == id) {
      snprintf(db.data.contacts[i].name, sizeof(db.data.contacts[i].name), "%s",
               name);
      return save();
    }
  if (db.data.contact_count >= STORE_CONTACTS_MAX)
    return ESP_ERR_NO_MEM;
  store_contact_t *c = &db.data.contacts[db.data.contact_count++];
  c->id = id;
  snprintf(c->name, sizeof(c->name), "%s", name);
  return save();
}
esp_err_t store_remove_contact(int32_t id) {
  for (size_t i = 0; i < db.data.contact_count; i++)
    if (db.data.contacts[i].id == id) {
      memmove(&db.data.contacts[i], &db.data.contacts[i + 1],
              (db.data.contact_count - i - 1) * sizeof(db.data.contacts[0]));
      db.data.contact_count--;
      return save();
    }
  return ESP_ERR_NOT_FOUND;
}
esp_err_t store_add_message(const messenger_message_t *msg, bool outgoing) {
  if (!msg || !msg->text[0])
    return ESP_ERR_INVALID_ARG;
  if (db.data.history_count == STORE_HISTORY_MAX) {
    memmove(db.data.history, db.data.history + 1,
            (STORE_HISTORY_MAX - 1) * sizeof(db.data.history[0]));
    db.data.history_count--;
  }
  store_message_t *h = &db.data.history[db.data.history_count++];
  memset(h, 0, sizeof(*h));
  h->peer = outgoing
                ? msg->to
                : (msg->to == MESSENGER_BROADCAST_ID ? MESSENGER_BROADCAST_ID
                                                     : msg->from);
  h->sender = msg->from;
  h->recipient = msg->to;
  h->timestamp = msg->timestamp;
  h->outgoing = outgoing ? 1 : 0;
  snprintf(h->text, sizeof(h->text), "%s", msg->text);
  return save();
}
const char *store_contact_name(int32_t id, char *fallback, size_t n) {
  if (id == MESSENGER_BROADCAST_ID)
    return "Broadcast";
  if (id == MESSENGER_LOCAL_ID)
    return db.data.me_name;
  for (size_t i = 0; i < db.data.contact_count; i++)
    if (db.data.contacts[i].id == id)
      return db.data.contacts[i].name;
  if (n) {
    snprintf(fallback, n, "Node %ld", (long)id);
    return fallback;
  }
  return "Unknown";
}

#define MAX_PAIRED_IDS 16
static int32_t paired_ids[MAX_PAIRED_IDS];
static size_t paired_count;

static void load_pairs(void) {
  paired_count = 0;
  memset(paired_ids, 0, sizeof(paired_ids));
  nvs_handle_t h;
  if (nvs_open("c5_pairs", NVS_READONLY, &h) != ESP_OK)
    return;
  size_t n = sizeof(paired_ids);
  if (nvs_get_blob(h, "ids", paired_ids, &n) == ESP_OK &&
      n % sizeof(int32_t) == 0) {
    paired_count = n / sizeof(int32_t);
    if (paired_count > MAX_PAIRED_IDS)
      paired_count = 0;
  }
  nvs_close(h);
}

bool store_is_paired(int32_t id) {
  for (size_t i = 0; i < paired_count; i++)
    if (paired_ids[i] == id)
      return true;
  return false;
}

esp_err_t store_set_paired(int32_t id, bool paired) {
  if (id <= 0 || id == MESSENGER_LOCAL_ID)
    return ESP_ERR_INVALID_ARG;
  bool exists = store_is_paired(id);
  if (paired && !exists) {
    if (paired_count >= MAX_PAIRED_IDS)
      return ESP_ERR_NO_MEM;
    paired_ids[paired_count++] = id;
  } else if (!paired && exists) {
    for (size_t i = 0; i < paired_count; i++)
      if (paired_ids[i] == id) {
        memmove(&paired_ids[i], &paired_ids[i + 1],
                (paired_count - i - 1) * sizeof(paired_ids[0]));
        --paired_count;
        break;
      }
  } else
    return ESP_OK;
  nvs_handle_t h;
  esp_err_t err = nvs_open("c5_pairs", NVS_READWRITE, &h);
  if (err != ESP_OK)
    return err;
  err = nvs_set_blob(h, "ids", paired_ids, paired_count * sizeof(int32_t));
  if (err == ESP_OK)
    err = nvs_commit(h);
  nvs_close(h);
  return err;
}
