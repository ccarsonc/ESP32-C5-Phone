
#include "net_manager.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "nvs.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "C5_WIFI";
static bool initialized;
static wifi_ap_record_t scan_records[24];
static uint16_t scan_count;
static uint32_t scan_revision;
static esp_err_t scan_error;
static int64_t scan_deadline;
static atomic_bool enabled;
static esp_netif_t *sta;
static atomic_bool scan_done, got_ip, disconnected;
static atomic_int disconnect_reason;
static atomic_bool scanning;
static atomic_bool connecting, associated, failed;
static atomic_int connection_error, attempt_number;
static SemaphoreHandle_t connection_lock;
static int64_t deadline_us, retry_at_us;
static bool retry_wait, was_online;
#define CONNECT_ATTEMPTS NET_CONNECT_ATTEMPTS
#define ATTEMPT_TIMEOUT_US (45000000LL)
#define RETRY_DELAY_US (1500000LL)

static bool handlers_registered;
static atomic_bool save_pending;
static atomic_int credential_save_error;

#define SAVED_WIFI_MAX 5
#define SAVED_WIFI_VERSION 2u

typedef struct {
  uint32_t version;
  uint8_t ssid[32];
  uint8_t password[64];
  uint32_t authmode;
} saved_wifi_t;

typedef struct {
  uint32_t version;
  uint32_t count;
  saved_wifi_t items[SAVED_WIFI_MAX]; /* most recently connected first */
} saved_wifi_list_t;

static saved_wifi_list_t saved_networks = {.version = SAVED_WIFI_VERSION};
static esp_err_t saved_load_error = ESP_OK;

/* All access to the saved list is serialized by connection_lock. */
static esp_err_t write_saved_list(const saved_wifi_list_t *list) {
  nvs_handle_t h;
  esp_err_t err = nvs_open("c5_settings", NVS_READWRITE, &h);
  if (err != ESP_OK)
    return err;
  err = nvs_set_blob(h, "wifi_list", list, sizeof(*list));
  if (err == ESP_OK)
    err = nvs_commit(h);
  nvs_close(h);
  return err;
}

static bool valid_saved(const saved_wifi_t *item) {
  return item->version == 1 && item->ssid[0] &&
         (item->authmode == WIFI_AUTH_OPEN ||
          item->authmode == WIFI_AUTH_WPA_PSK);
}

static esp_err_t load_saved_list(void) {
  saved_wifi_list_t list = {.version = SAVED_WIFI_VERSION};
  nvs_handle_t h;
  esp_err_t err = nvs_open("c5_settings", NVS_READONLY, &h);
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return ESP_OK;
  if (err != ESP_OK)
    return err;
  size_t size = sizeof(list);
  err = nvs_get_blob(h, "wifi_list", &list, &size);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    saved_wifi_t old = {0};
    size = sizeof(old);
    err = nvs_get_blob(h, "wifi_creds", &old, &size);
    nvs_close(h);
    if (err == ESP_ERR_NVS_NOT_FOUND)
      return ESP_OK;
    if (err != ESP_OK)
      return err;
    if (size != sizeof(old) || !valid_saved(&old))
      return ESP_ERR_INVALID_STATE;
    memset(&list, 0, sizeof(list));
    list.version = SAVED_WIFI_VERSION;
    list.count = 1;
    list.items[0] = old;
    err = write_saved_list(&list);
    if (err != ESP_OK)
      return err;
  } else {
    nvs_close(h);
    if (err != ESP_OK)
      return err;
    if (size != sizeof(list) || list.version != SAVED_WIFI_VERSION ||
        list.count > SAVED_WIFI_MAX)
      return ESP_ERR_INVALID_STATE;
    for (unsigned i = 0; i < list.count; ++i)
      if (!valid_saved(&list.items[i]))
        return ESP_ERR_INVALID_STATE;
  }
  saved_networks = list;
  return ESP_OK;
}

static int find_saved(const uint8_t *ssid) {
  for (unsigned i = 0; i < saved_networks.count; ++i)
    if (!memcmp(saved_networks.items[i].ssid, ssid, 32))
      return (int)i;
  return -1;
}

static esp_err_t commit_saved(const saved_wifi_list_t *next) {
  if (saved_load_error != ESP_OK)
    return saved_load_error;
  esp_err_t err = write_saved_list(next);
  if (err == ESP_OK) {
    saved_networks = *next;
  }
  return err;
}

static void saved_to_config(const saved_wifi_t *item, wifi_config_t *config) {
  memset(config, 0, sizeof(*config));
  memcpy(config->sta.ssid, item->ssid, sizeof(config->sta.ssid));
  memcpy(config->sta.password, item->password, sizeof(config->sta.password));
  config->sta.threshold.authmode = item->authmode;
  config->sta.pmf_cfg.capable = true;
}

static esp_err_t save_credentials(void) {
  wifi_config_t config = {0};
  esp_err_t err = esp_wifi_get_config(WIFI_IF_STA, &config);
  if (err != ESP_OK)
    return err;
  saved_wifi_t item = {.version = 1, .authmode = config.sta.threshold.authmode};
  memcpy(item.ssid, config.sta.ssid, sizeof(item.ssid));
  memcpy(item.password, config.sta.password, sizeof(item.password));
  saved_wifi_list_t next = saved_networks;
  int index = find_saved(item.ssid);
  if (index < 0) {
    if (next.count < SAVED_WIFI_MAX)
      ++next.count;
    index = (int)next.count - 1;
  }
  for (int i = index; i > 0; --i)
    next.items[i] = next.items[i - 1];
  next.items[0] = item;
  err = commit_saved(&next);
  memset(&config, 0, sizeof(config));
  memset(&item, 0, sizeof(item));
  memset(&next, 0, sizeof(next));
  return err;
}

static esp_err_t load_credentials(wifi_config_t *config) {
  if (saved_load_error != ESP_OK)
    return saved_load_error;
  if (!saved_networks.count)
    return ESP_ERR_NVS_NOT_FOUND;
  saved_to_config(&saved_networks.items[0], config);
  return ESP_OK;
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id,
                       void *data) {
  (void)arg;
  if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE)
    atomic_store(&scan_done, true);
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    wifi_event_sta_disconnected_t *event = data;
    atomic_store(&disconnect_reason, event ? event->reason : 0);
    atomic_store(&got_ip, false);
    atomic_store(&disconnected, true);
    atomic_store(&associated, false);
    ESP_LOGW(TAG, "Disconnected: reason=%d", event ? event->reason : 0);
  }
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
    atomic_store(&associated, true);
    ESP_LOGI(TAG, "Associated; waiting for DHCP");
  }
  if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    ip_event_got_ip_t *event = data;
    if (event && event->esp_netif == sta && enabled)
      atomic_store(&got_ip, true);
  }
}

static esp_err_t prepare(void) {
  if (initialized)
    return ESP_OK;
  esp_err_t err = esp_netif_init();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
    return err;
  err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
    return err;
  if (!sta)
    sta = esp_netif_create_default_wifi_sta();
  if (!sta)
    return ESP_ERR_NO_MEM;

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();

  cfg.static_rx_buf_num = 6;
  cfg.dynamic_rx_buf_num = 16;
  cfg.rx_ba_win = 6;

  err = esp_wifi_init(&cfg);
  if (err != ESP_OK)
    return err;
  err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
  if (err == ESP_OK)
    err = esp_wifi_set_mode(WIFI_MODE_STA);
  if (err != ESP_OK) {
    esp_wifi_deinit();
    return err;
  }
  if (!handlers_registered) {
    err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event,
                                     NULL);
    if (err == ESP_OK) {
      err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                       wifi_event, NULL);
      if (err != ESP_OK)
        esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event);
    }
    if (err != ESP_OK) {
      esp_wifi_deinit();
      return err;
    }
    handlers_registered = true;
  }
  initialized = true;
  return ESP_OK;
}

/* Connection state is serviced by a dedicated task, never an LVGL timer.
 * UI operations and the task serialize driver transitions with this mutex. */
static void clear_connection(void) {
  atomic_store(&connecting, false);
  atomic_store(&associated, false);
  atomic_store(&got_ip, false);
  atomic_store(&disconnected, false);
  atomic_store(&save_pending, false);
  atomic_store(&failed, false);
  atomic_store(&connection_error, ESP_OK);
  atomic_store(&disconnect_reason, 0);
  atomic_store(&attempt_number, 0);
  retry_wait = false;
  was_online = false;
}

static esp_err_t apply(bool on) {
  if (on == enabled)
    return ESP_OK;

  esp_err_t err;

  if (on) {
    err = prepare();

    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Prepare failed: %s", esp_err_to_name(err));
      return err;
    }

    /* Start Wi-Fi BEFORE configuring band mode. */
    err = esp_wifi_start();

    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Start failed: %s", esp_err_to_name(err));
      return err;
    }

    /* Enable automatic 2.4 GHz and 5 GHz selection. */
    err = esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);

    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Band mode failed: %s", esp_err_to_name(err));

      esp_wifi_stop();
      return err;
    }

    esp_err_t ps = esp_wifi_set_ps(WIFI_PS_NONE);

    if (ps != ESP_OK)
      ESP_LOGW(TAG, "Power save: %s", esp_err_to_name(ps));

    clear_connection();
    enabled = true;

    ESP_LOGI(TAG, "Wi-Fi started successfully");
    ESP_LOGI(TAG, "Dual-band mode enabled");

    return ESP_OK;
  }

  err = esp_wifi_stop();

  if (err != ESP_OK)
    return err;

  enabled = false;
  clear_connection();

  ESP_LOGI(TAG, "Wi-Fi stopped");

  return ESP_OK;
}

static void configure_station(wifi_config_t *config) {
  config->sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
  config->sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
  config->sta.threshold.rssi = -100;
  config->sta.pmf_cfg.capable = true;
  config->sta.pmf_cfg.required = false;
  config->sta.failure_retry_cnt = 0; /* task owns retry policy */
  config->sta.channel = 0;
  config->sta.bssid_set = false;
}

static esp_err_t attempt_connect(void) {
  atomic_store(&got_ip, false);
  atomic_store(&associated, false);
  atomic_store(&disconnected, false);
  atomic_store(&disconnect_reason, 0);
  atomic_fetch_add(&attempt_number, 1);
  deadline_us = esp_timer_get_time() + ATTEMPT_TIMEOUT_US;
  ESP_LOGI(TAG, "Connection attempt %d/%d", atomic_load(&attempt_number),
           CONNECT_ATTEMPTS);
  return esp_wifi_connect();
}

static void finish_failure(esp_err_t err) {
  atomic_store(&connecting, false);
  atomic_store(&save_pending, false);
  atomic_store(&associated, false);
  atomic_store(&got_ip, false);
  atomic_store(&connection_error, err);
  atomic_store(&failed, true);
  retry_wait = false;
  ESP_LOGW(TAG, "Connection stopped: %s, reason=%d", esp_err_to_name(err),
           atomic_load(&disconnect_reason));
}

/* Caller holds connection_lock. Reset STA before changing an active network. */
static esp_err_t begin_connection(wifi_config_t *config, bool persist) {
  if (!enabled || scanning)
    return ESP_ERR_INVALID_STATE;
  wifi_ap_record_t current;
  bool active = atomic_load(&attempt_number) > 0 || atomic_load(&connecting) ||
                atomic_load(&got_ip) ||
                esp_wifi_sta_get_ap_info(&current) == ESP_OK;
  if (active) {
    esp_err_t err = esp_wifi_stop();
    if (err != ESP_OK)
      return err;
    clear_connection();
    err = esp_wifi_start();
    if (err != ESP_OK) {
      enabled = false;
      return err;
    }
    err = esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
    if (err != ESP_OK)
      return err;
    (void)esp_wifi_set_ps(WIFI_PS_NONE);
  }
  clear_connection();
  configure_station(config);
  ESP_LOGI(TAG, "Target SSID=%.32s auth threshold=%d", (char *)config->sta.ssid,
           config->sta.threshold.authmode);
  esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, config);
  if (err != ESP_OK)
    return err;
  atomic_store(&credential_save_error, ESP_OK);
  atomic_store(&save_pending, persist);
  atomic_store(&attempt_number, 0);
  atomic_store(&connecting, true);
  /* Brief settling window also drains disconnect events from a previous STA. */
  retry_wait = true;
  retry_at_us = esp_timer_get_time() + 500000;
  return ESP_OK;
}

static void reconnect_saved(void) {
  wifi_config_t config = {0};
  esp_err_t err = load_credentials(&config);
  if (err == ESP_OK)
    err = begin_connection(&config, false);
  if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND)
    ESP_LOGW(TAG, "Restore credentials: %s", esp_err_to_name(err));
  memset(&config, 0, sizeof(config));
}

static void connection_task(void *arg) {
  (void)arg;
  for (;;) {
    xSemaphoreTake(connection_lock, portMAX_DELAY);
    int64_t now = esp_timer_get_time();
    if (scanning &&
        (atomic_exchange(&scan_done, false) || now >= scan_deadline)) {
      scan_count = 24;
      if (now >= scan_deadline) {
        esp_wifi_scan_stop();
        scan_error = ESP_ERR_TIMEOUT;
      } else
        scan_error = esp_wifi_scan_get_ap_records(&scan_count, scan_records);
      if (scan_error != ESP_OK) {
        esp_wifi_clear_ap_list();
        scan_count = 0;
      }
      scanning = false;
      ++scan_revision;
    }
    if (enabled && atomic_load(&connecting)) {
      if (retry_wait) {
        if (now >= retry_at_us && !scanning) {
          retry_wait = false;
          esp_err_t err = attempt_connect();
          if (err != ESP_OK) {
            ESP_LOGW(TAG, "esp_wifi_connect: %s", esp_err_to_name(err));
            if (atomic_load(&attempt_number) >= CONNECT_ATTEMPTS)
              finish_failure(err);
            else {
              retry_wait = true;
              retry_at_us = now + RETRY_DELAY_US;
            }
          }
        }
      } else if (atomic_load(&got_ip)) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
          atomic_store(&connecting, false);
          atomic_store(&failed, false);
          was_online = true;
          if (atomic_exchange(&save_pending, false)) {
            esp_err_t err = save_credentials();
            atomic_store(&credential_save_error, err);
            ESP_LOGI(TAG, "Credential save: %s", esp_err_to_name(err));
          }
          ESP_LOGI(TAG, "Connected: %.32s channel=%u RSSI=%d", (char *)ap.ssid,
                   ap.primary, ap.rssi);
        } else
          atomic_store(&got_ip, false);
      } else {
        bool disconnected_now = atomic_exchange(&disconnected, false);
        bool timeout = now >= deadline_us;
        if (disconnected_now || timeout) {
          if (timeout) {
            ESP_LOGW(TAG, "Attempt timed out; disconnecting");
            (void)esp_wifi_disconnect();
          }
          if (atomic_load(&attempt_number) >= CONNECT_ATTEMPTS) {
            finish_failure(timeout ? ESP_ERR_TIMEOUT : ESP_OK);
          } else {
            retry_wait = true;
            retry_at_us = now + RETRY_DELAY_US;
          }
        }
      }
    } else if (enabled && was_online && !atomic_load(&got_ip) && !scanning) {
      was_online = false;
      atomic_store(&connecting, true);
      atomic_store(&attempt_number, 0);
      retry_wait = true;
      retry_at_us = now + RETRY_DELAY_US;
    }
    xSemaphoreGive(connection_lock);
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

static esp_err_t save(bool on) {
  nvs_handle_t handle;
  esp_err_t err = nvs_open("c5_settings", NVS_READWRITE, &handle);
  if (err != ESP_OK)
    return err;
  err = nvs_set_u8(handle, "wifi", on ? 1 : 0);
  if (err == ESP_OK)
    err = nvs_commit(handle);
  nvs_close(handle);
  return err;
}

void net_manager_init(void) {
  nvs_handle_t handle;
  uint8_t value = 0;
  if (nvs_open("c5_settings", NVS_READONLY, &handle) == ESP_OK) {
    if (nvs_get_u8(handle, "wifi", &value) != ESP_OK)
      value = 0;
    nvs_close(handle);
  }
  if (connection_lock)
    return;
  if (!connection_lock) {
    connection_lock = xSemaphoreCreateMutex();
    if (!connection_lock) {
      ESP_LOGE(TAG, "No connection mutex");
      return;
    }
    if (xTaskCreate(connection_task, "wifi_conn", 6144, NULL, 5, NULL) !=
        pdPASS) {
      vSemaphoreDelete(connection_lock);
      connection_lock = NULL;
      ESP_LOGE(TAG, "No connection task");
      return;
    }
  }
  xSemaphoreTake(connection_lock, portMAX_DELAY);
  saved_load_error = load_saved_list();
  if (saved_load_error != ESP_OK)
    ESP_LOGW(TAG, "Saved networks: %s", esp_err_to_name(saved_load_error));
  esp_err_t err = apply(value != 0);
  if (err != ESP_OK)
    ESP_LOGE(TAG, "Restore: %s", esp_err_to_name(err));
  else if (enabled)
    reconnect_saved();
  xSemaphoreGive(connection_lock);
}

bool net_manager_enabled(void) { return enabled; }

static bool target_matches(const uint8_t *ssid) {
  wifi_config_t config = {0};
  bool match = enabled && esp_wifi_get_config(WIFI_IF_STA, &config) == ESP_OK &&
               !memcmp(config.sta.ssid, ssid, 32);
  memset(&config, 0, sizeof(config));
  return match;
}

static bool target_active(const uint8_t *ssid) {
  return target_matches(ssid) &&
         (connecting || associated || got_ip || was_online);
}

/* Caller holds connection_lock. Clear retry state before disconnecting. */
static esp_err_t disconnect_current(void) {
  clear_connection();

  esp_err_t err = esp_wifi_stop();
  if (err != ESP_OK)
    return err;
  err = esp_wifi_start();
  if (err != ESP_OK) {
    enabled = false;
    return err;
  }
  (void)esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
  (void)esp_wifi_set_ps(WIFI_PS_NONE);
  clear_connection();
  return ESP_OK;
}

static bool lock(void) {
  return connection_lock &&
         xSemaphoreTake(connection_lock, portMAX_DELAY) == pdTRUE;
}
static void unlock(void) { xSemaphoreGive(connection_lock); }
static bool ssid_key(const char *s, uint8_t key[32]) {
  if (!s || !*s || strlen(s) > 32)
    return false;
  memset(key, 0, 32);
  memcpy(key, s, strlen(s));
  return true;
}
static void cancel_scan(void) {
  if (scanning) {
    esp_wifi_scan_stop();
    esp_wifi_clear_ap_list();
    scanning = false;
    atomic_store(&scan_done, false);
  }
  scan_count = 0;
  scan_error = ESP_OK;
  ++scan_revision;
}
bool net_manager_online(void) { return enabled && got_ip; }
net_status_t net_manager_status(void) {
  net_status_t x = {0};
  if (!lock())
    return x;
  x.enabled = enabled;
  x.scanning = scanning;
  x.connecting = connecting;
  x.associated = associated;
  x.online = enabled && got_ip;
  x.failed = failed;
  x.attempt = attempt_number;
  x.reason = disconnect_reason;
  x.error = connection_error;
  x.save_error = credential_save_error;
  if (enabled) {
    wifi_config_t c = {0};
    if (esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK)
      memcpy(x.ssid, c.sta.ssid, 32);
    memset(&c, 0, sizeof(c));
    if (x.online) {
      esp_wifi_sta_get_ap_info(&x.ap);
      esp_netif_get_ip_info(sta, &x.ip);
    }
  }
  unlock();
  return x;
}
esp_err_t net_manager_set_enabled(bool on) {
  if (!lock())
    return ESP_ERR_INVALID_STATE;
  bool old = enabled;
  esp_err_t e = ESP_OK;
  if (old != on) {
    if (!on)
      cancel_scan();
    e = apply(on);
    if (e == ESP_OK) {
      e = save(on);
      if (e != ESP_OK)
        (void)apply(old);
    }
    if (enabled)
      reconnect_saved();
  }
  unlock();
  return e;
}
static esp_err_t make_config(const char *ssid, const char *pass, bool secured,
                             wifi_config_t *c) {
  if (!ssid_key(ssid, c->sta.ssid) || !pass || strlen(pass) > 63 ||
      (secured && strlen(pass) < 8) || (!secured && *pass))
    return ESP_ERR_INVALID_ARG;
  memcpy(c->sta.password, pass, strlen(pass));
  c->sta.threshold.authmode = secured ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
  return ESP_OK;
}
esp_err_t net_manager_connect(const char *ssid, const char *pass,
                              bool secured) {
  wifi_config_t c = {0};
  esp_err_t e = make_config(ssid, pass, secured, &c);
  if (e == ESP_OK) {
    if (!lock())
      e = ESP_ERR_INVALID_STATE;
    else {
      e = connecting ? ESP_ERR_INVALID_STATE : begin_connection(&c, true);
      unlock();
    }
  }
  memset(&c, 0, sizeof(c));
  return e;
}
esp_err_t net_manager_edit(const char *ssid, const char *pass) {
  wifi_config_t c = {0};
  esp_err_t e = make_config(ssid, pass, pass && *pass, &c);
  if (e != ESP_OK)
    return e;
  if (!lock()) {
    memset(&c, 0, sizeof(c));
    return ESP_ERR_INVALID_STATE;
  }
  int i = find_saved(c.sta.ssid);
  if (i < 0)
    e = ESP_ERR_NOT_FOUND;
  else if (scanning || connecting)
    e = ESP_ERR_INVALID_STATE;
  else if (enabled)
    e = begin_connection(&c, true);
  else {
    saved_wifi_list_t next = saved_networks;
    memcpy(next.items[i].password, c.sta.password, 64);
    next.items[i].authmode = c.sta.threshold.authmode;
    e = commit_saved(&next);
    memset(&next, 0, sizeof(next));
  }
  unlock();
  memset(&c, 0, sizeof(c));
  return e;
}
esp_err_t net_manager_connect_saved(const char *ssid) {
  uint8_t key[32];
  if (!ssid_key(ssid, key))
    return ESP_ERR_INVALID_ARG;
  if (!lock())
    return ESP_ERR_INVALID_STATE;
  int i = find_saved(key);
  esp_err_t e = ESP_ERR_NOT_FOUND;
  if (i >= 0) {
    wifi_config_t c;
    saved_to_config(&saved_networks.items[i], &c);
    e = begin_connection(&c, true);
    memset(&c, 0, sizeof(c));
  }
  unlock();
  return e;
}
esp_err_t net_manager_disconnect(void) {
  if (!lock())
    return ESP_ERR_INVALID_STATE;
  esp_err_t e = ESP_ERR_INVALID_STATE;
  if (enabled) {
    cancel_scan();
    e = disconnect_current();
  }
  unlock();
  return e;
}
esp_err_t net_manager_forget(const char *ssid) {
  uint8_t key[32];
  if (!ssid_key(ssid, key))
    return ESP_ERR_INVALID_ARG;
  if (!lock())
    return ESP_ERR_INVALID_STATE;
  int i = find_saved(key);
  esp_err_t e = ESP_ERR_NOT_FOUND;
  if (i >= 0) {
    saved_wifi_list_t next = saved_networks;
    for (unsigned j = i; j + 1 < next.count; j++)
      next.items[j] = next.items[j + 1];
    memset(&next.items[--next.count], 0, sizeof(next.items[0]));
    e = commit_saved(&next);
    memset(&next, 0, sizeof(next));
    if (e == ESP_OK && target_active(key)) {
      cancel_scan();
      e = disconnect_current();
    }
  }
  unlock();
  return e;
}
unsigned net_manager_saved(net_saved_t out[NET_SAVED_MAX]) {
  if (!out || !lock())
    return 0;
  unsigned n = saved_networks.count;
  for (unsigned i = 0; i < n; i++) {
    memset(&out[i], 0, sizeof(out[i]));
    memcpy(out[i].ssid, saved_networks.items[i].ssid, 32);
    out[i].authmode = saved_networks.items[i].authmode;
  }
  unlock();
  return n;
}
esp_err_t net_manager_password(const char *ssid, char out[65]) {
  uint8_t key[32];
  if (!out)
    return ESP_ERR_INVALID_ARG;
  memset(out, 0, 65);
  if (!ssid_key(ssid, key))
    return ESP_ERR_INVALID_ARG;
  if (!lock())
    return ESP_ERR_INVALID_STATE;
  int i = find_saved(key);
  if (i >= 0)
    memcpy(out, saved_networks.items[i].password, 64);
  unlock();
  return i >= 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}
esp_err_t net_manager_scan(void) {
  if (!lock())
    return ESP_ERR_INVALID_STATE;
  esp_err_t e = ESP_ERR_INVALID_STATE;
  if (enabled && !scanning && !connecting) {
    wifi_scan_config_t c = {0};
    c.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    atomic_store(&scan_done, false);
    e = esp_wifi_scan_start(&c, false);
    if (e == ESP_OK) {
      scanning = true;
      scan_deadline = esp_timer_get_time() + 30000000LL;
    }
  }
  unlock();
  return e;
}
unsigned net_manager_scan_results(wifi_ap_record_t *out, unsigned max,
                                  uint32_t *revision, esp_err_t *error) {
  if (!lock())
    return 0;
  unsigned n = scan_count < max ? scan_count : max;
  if (out)
    memcpy(out, scan_records, n * sizeof(*out));
  if (revision)
    *revision = scan_revision;
  if (error)
    *error = scan_error;
  unlock();
  return n;
}
