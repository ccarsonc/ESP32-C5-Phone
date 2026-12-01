#include "bt_manager.h"
#include "my_bluetooth.h"
#include "services/gatt/ble_svc_gatt.h"
#include "esp_log.h"
#include "nvs.h"
#include "nimble/nimble_port.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "host/ble_att.h"
#include "services/gap/ble_svc_gap.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <stdatomic.h>

static const char *TAG = "BT_MANAGER";
static atomic_bool enabled, ready;
static bool initialized, fault;
static SemaphoreHandle_t host_done;
static atomic_int last_error;

/* Lifecycle calls are serialized by the application/UI task. */
static void synced(void) {
    int rc = ble_hs_util_ensure_addr(0);
    atomic_store(&ready, rc == 0);
    if (rc) ESP_LOGE(TAG, "Identity address: %d", rc);
}
static void reset(int reason) {
    atomic_store(&ready, false);
    my_bluetooth_host_reset();
    ESP_LOGW(TAG, "Host reset: %d", reason);
}
static void host_task(void *arg) {
    (void)arg;
    nimble_port_run();
    atomic_store(&ready, false);
    xSemaphoreGive(host_done);
    vTaskDelete(NULL);
}
static esp_err_t save(bool on) {
    nvs_handle_t h;
    esp_err_t err = nvs_open("c5_settings", NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(h, "bt", on);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}
static esp_err_t apply(bool on) {
    if (fault) return ESP_ERR_INVALID_STATE;
    if (on == atomic_load(&enabled)) return ESP_OK;
    if (on) {
        host_done = xSemaphoreCreateBinary();
        if (!host_done) return ESP_ERR_NO_MEM;
        esp_err_t err = nimble_port_init();
        if (err != ESP_OK) {
            vSemaphoreDelete(host_done); host_done = NULL;
            return err;
        }
        ble_hs_cfg.sync_cb = synced;
        ble_hs_cfg.reset_cb = reset;
        ble_svc_gap_init();
        ble_svc_gatt_init();
        err = my_bluetooth_register_service();
        if (err != ESP_OK) {
            if (nimble_port_deinit() != ESP_OK) fault = true;
            vSemaphoreDelete(host_done); host_done = NULL;
            return err;
        }
        (void)ble_att_set_preferred_mtu(247);
        int rc = ble_svc_gap_device_name_set(BT_DEVICE_NAME);
        if (rc != 0 || xTaskCreate(host_task, "c5_ble", 6144, NULL, 5, NULL) != pdPASS) {
            if (nimble_port_deinit() != ESP_OK) fault = true;
            vSemaphoreDelete(host_done); host_done = NULL;
            return rc ? ESP_FAIL : ESP_ERR_NO_MEM;
        }
        atomic_store(&enabled, true);
        return ESP_OK;
    }
    my_bluetooth_stop();
    int rc = nimble_port_stop();
    if (rc != 0) { ESP_LOGE(TAG, "Host stop: %d", rc); return ESP_FAIL; }
    if (xSemaphoreTake(host_done, pdMS_TO_TICKS(3000)) != pdTRUE) {
        fault = true;
        return ESP_ERR_TIMEOUT;
    }
    atomic_store(&enabled, false);
    atomic_store(&ready, false);
    esp_err_t err = nimble_port_deinit();
    vSemaphoreDelete(host_done); host_done = NULL;
    if (err != ESP_OK) fault = true;
    return err;
}
esp_err_t bt_manager_init(void) {
    if (initialized) return ESP_OK;
    initialized = true;
    uint8_t saved = 0;
    nvs_handle_t h;
    if (nvs_open("c5_settings", NVS_READONLY, &h) == ESP_OK) {
        (void)nvs_get_u8(h, "bt", &saved);
        nvs_close(h);
    }
    esp_err_t err = apply(saved != 0);
    atomic_store(&last_error, err);
    return err;
}
esp_err_t bt_manager_set_enabled(bool on) {
    if (!initialized) return ESP_ERR_INVALID_STATE;
    esp_err_t err = apply(on);
    if (err == ESP_OK) err = save(on);
    atomic_store(&last_error, err);
    if (err != ESP_OK) ESP_LOGE(TAG, "Change: %s", esp_err_to_name(err));
    else ESP_LOGI(TAG, "Bluetooth %s", on ? "enabled" : "disabled");
    return err;
}
bool bt_manager_enabled(void) { return atomic_load(&enabled); }
bool bt_manager_ready(void) { return bt_manager_enabled() && atomic_load(&ready); }
const char *bt_manager_status(void) {
    if (fault) return "Bluetooth fault; restart required";
    if (atomic_load(&last_error) != ESP_OK) return esp_err_to_name(atomic_load(&last_error));
    if (!bt_manager_enabled()) return "Bluetooth disabled";
    return atomic_load(&ready) ? "Bluetooth ready" : "Starting / synchronizing";
}
