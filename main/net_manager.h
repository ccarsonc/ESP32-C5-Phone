
#pragma once
#include "esp_netif.h"
#include "esp_wifi.h"
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define NET_SAVED_MAX 5
#define NET_CONNECT_ATTEMPTS 3
typedef struct {
  bool enabled, scanning, connecting, associated, online, failed;
  int attempt, reason;
  esp_err_t error, save_error;
  uint8_t ssid[33];
  wifi_ap_record_t ap;
  esp_netif_ip_info_t ip;
} net_status_t;
typedef struct {
  uint8_t ssid[33];
  wifi_auth_mode_t authmode;
} net_saved_t;
void net_manager_init(void);
bool net_manager_enabled(void);
bool net_manager_online(void);
net_status_t net_manager_status(void);
esp_err_t net_manager_set_enabled(bool on);
esp_err_t net_manager_connect(const char *ssid, const char *password,
                              bool secured);
esp_err_t net_manager_edit(const char *ssid, const char *password);
esp_err_t net_manager_connect_saved(const char *ssid);
esp_err_t net_manager_disconnect(void);
esp_err_t net_manager_forget(const char *ssid);
unsigned net_manager_saved(net_saved_t out[NET_SAVED_MAX]);
esp_err_t net_manager_password(const char *ssid, char out[65]);
esp_err_t net_manager_scan(void);
unsigned net_manager_scan_results(wifi_ap_record_t *out, unsigned max,
                                  uint32_t *revision, esp_err_t *error);
#ifdef __cplusplus
}
#endif
