extern "C" {
#include "messenger.hpp"
}
#include "comms.hpp"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include <cstring>

#define RADIO_TX_GPIO 26
#define RADIO_RX_GPIO 8
static const char *TAG = "C5_MESSENGER";
static Comms radio;
static QueueHandle_t tx_queue, rx_queue, event_queue;
static SemaphoreHandle_t send_lock, radio_lock;
// Lock order: radio_lock, then send_lock. RX callbacks may enqueue.
static bool radio_enabled;
static uint32_t radio_epoch;
static bool initialized;
struct control_slot_t {
  int32_t to;
  char type;
  int64_t at;
};
static control_slot_t recent[32];
struct outgoing_message_t {
  int32_t to;
  uint32_t epoch;
  char text[MESSENGER_MAX_TEXT + 1];
};

static void tx_task(void *) {
  outgoing_message_t item{};
  for (;;) {
    if (xQueueReceive(tx_queue, &item, portMAX_DELAY) != pdTRUE)
      continue;
    bool control = strlen(item.text) == 5 && !strncmp(item.text, "~M1:", 4);
    if (control)
      vTaskDelay(pdMS_TO_TICKS(300 + esp_random() % 600));
    xSemaphoreTake(radio_lock, portMAX_DELAY);
    if (!radio_enabled || item.epoch != radio_epoch) {
      xSemaphoreGive(radio_lock);
      continue;
    }
    esp_err_t err = radio.send_text(item.to, item.text);
    xSemaphoreGive(radio_lock);
    ESP_LOGI(TAG, "TX result to=%ld body=%s result=%s", (long)item.to,
             item.text, esp_err_to_name(err));
    if (control)
      vTaskDelay(pdMS_TO_TICKS(1200));
  }
}

static void queue_control_event(messenger_event_type_t type, int32_t from) {
  if (!event_queue)
    return;
  messenger_event_t ev{};
  ev.type = type;
  ev.device_id = from;
  if (xQueueSend(event_queue, &ev, 0) != pdTRUE)
    ESP_LOGW(TAG, "Control event queue full");
}

/* Reserved ASCII control payloads, kept inside the existing YBL1 packet.
 * D = discovery query; H = here; P = pair request; A = accept; N = deny.
 * Hardware broadcast is not secure or private; pairing is consent/UI only. */
static bool process_control(int32_t from, int32_t to, const char *payload) {
  if (strncmp(payload, "~M1:", 4) != 0)
    return false;
  if (strlen(payload) != 5)
    return true;
  switch (payload[4]) {
  case 'D':
    /* A discovery requester is itself a nearby device. Publish it to
     * the UI as soon as we receive its validated broadcast, rather
     * than requiring an additional ~M1:H from the requester. */
    queue_control_event(MESSENGER_EVENT_FOUND, from);
    if (to == MESSENGER_BROADCAST_ID) {
      esp_err_t reply = messenger_send(from, "~M1:H");
      if (reply != ESP_OK)
        ESP_LOGW(TAG, "Discovery reply to %ld not queued: %s", (long)from,
                 esp_err_to_name(reply));
    }
    break;
  case 'H':
    queue_control_event(MESSENGER_EVENT_FOUND, from);
    break;
  case 'P':
    if (to == MESSENGER_LOCAL_ID)
      queue_control_event(MESSENGER_EVENT_PAIR_REQUEST, from);
    break;
  case 'A':
    if (to == MESSENGER_LOCAL_ID)
      queue_control_event(MESSENGER_EVENT_PAIR_ACCEPTED, from);
    break;
  case 'N':
    if (to == MESSENGER_LOCAL_ID)
      queue_control_event(MESSENGER_EVENT_PAIR_DENIED, from);
    break;
  default:
    break;
  }
  return true;
}

static void received(const comms_message_t &packet) {
  if (packet.message.empty() || packet.message.size() > MESSENGER_MAX_TEXT)
    return;
  static int32_t last_sender = 0;
  static uint64_t last_timestamp = 0;
  if (packet.sender_id == last_sender && packet.time_sent == last_timestamp)
    return;
  last_sender = packet.sender_id;
  last_timestamp = packet.time_sent;
  messenger_message_t message{};
  message.from = packet.sender_id;
  message.to = packet.receiver_id;
  message.timestamp = packet.time_sent;
  memcpy(message.text, packet.message.data(), packet.message.size());
  message.text[packet.message.size()] = 0;
  ESP_LOGI(TAG, "RX valid from=%ld to=%ld text=%s", (long)message.from,
           (long)message.to, message.text);
  if (!process_control(message.from, message.to, message.text) &&
      xQueueSend(rx_queue, &message, 0) != pdTRUE)
    ESP_LOGW(TAG, "Message queue full");
}
static void rx_task(void *) {
  for (;;) {
    xSemaphoreTake(radio_lock, portMAX_DELAY);
    const bool enabled = radio_enabled;
    if (enabled)
      radio.poll();
    xSemaphoreGive(radio_lock);
    vTaskDelay(enabled ? 1 : pdMS_TO_TICKS(50) + 1);
  }
}

// Called with both locks held, or during single-threaded initialization.
static esp_err_t start_radio(void) {
  comms_config_t config{};
  config.tx_gpio = RADIO_TX_GPIO;
  config.rx_gpio = RADIO_RX_GPIO;
  config.device_id = MESSENGER_LOCAL_ID;
  config.enable_tx = config.enable_rx = true;
  esp_err_t err = radio.begin(config);
  if (err == ESP_OK)
    radio.on_receive(received);
  return err;
}

static void idle_tx_pin(void) {
  // The external ASK/OOK transmitter must not see a floating DATA pin.
  gpio_set_level((gpio_num_t)RADIO_TX_GPIO, 0);
  gpio_set_direction((gpio_num_t)RADIO_TX_GPIO, GPIO_MODE_OUTPUT);
  gpio_set_level((gpio_num_t)RADIO_TX_GPIO, 0);
}

static bool load_radio_preference(void) {
  nvs_handle_t nvs;
  uint8_t value = 1;
  if (nvs_open("c5_settings", NVS_READONLY, &nvs) == ESP_OK) {
    if (nvs_get_u8(nvs, "radio", &value) != ESP_OK)
      value = 1;
    nvs_close(nvs);
  }
  return value != 0;
}

esp_err_t messenger_init(void) {
  // Initialize once during application startup, before other callers run.
  if (initialized)
    return ESP_OK;
  tx_queue = xQueueCreate(8, sizeof(outgoing_message_t));
  rx_queue = xQueueCreate(12, sizeof(messenger_message_t));
  event_queue = xQueueCreate(16, sizeof(messenger_event_t));
  send_lock = xSemaphoreCreateMutex();
  radio_lock = xSemaphoreCreateMutex();
  esp_err_t err = ESP_ERR_NO_MEM;
  TaskHandle_t tx = nullptr;
  if (!tx_queue || !rx_queue || !event_queue || !send_lock || !radio_lock)
    goto fail;
  // Do not initialize the RF driver on boot when saved setting is OFF.
  if (load_radio_preference()) {
    err = start_radio();
    if (err != ESP_OK)
      goto fail;
    radio_enabled = true;
  } else {
    idle_tx_pin();
  }
  err = ESP_ERR_NO_MEM;
  if (xTaskCreate(tx_task, "radio_tx", 4096, nullptr, 5, &tx) != pdPASS)
    goto fail;
  initialized = true;
  if (xTaskCreate(rx_task, "radio_rx", 4096, nullptr, 6, nullptr) != pdPASS)
    goto fail;
  ESP_LOGI(TAG, "433 MHz %s", radio_enabled ? "ON" : "OFF (saved preference)");
  return ESP_OK;
fail:
  initialized = false;
  radio_enabled = false;
  if (tx)
    vTaskDelete(tx);
  radio.end();
  idle_tx_pin();
  if (tx_queue)
    vQueueDelete(tx_queue);
  if (rx_queue)
    vQueueDelete(rx_queue);
  if (event_queue)
    vQueueDelete(event_queue);
  if (send_lock)
    vSemaphoreDelete(send_lock);
  if (radio_lock)
    vSemaphoreDelete(radio_lock);
  tx_queue = rx_queue = event_queue = nullptr;
  send_lock = radio_lock = nullptr;
  return err;
}

extern "C" esp_err_t messenger_set_radio_enabled(bool enabled) {
  if (!initialized) {
    esp_err_t err = messenger_init();
    if (err != ESP_OK)
      return err;
  }
  // Wait for any current transmission / RX callback to finish.
  if (xSemaphoreTake(radio_lock, pdMS_TO_TICKS(2500)) != pdTRUE)
    return ESP_ERR_TIMEOUT;
  xSemaphoreTake(send_lock, portMAX_DELAY);
  esp_err_t err = ESP_OK;
  if (enabled != radio_enabled) {
    radio_enabled = false;
    ++radio_epoch; // invalidates packets already dequeued by TX worker
    xQueueReset(tx_queue);
    xQueueReset(rx_queue);
    xQueueReset(event_queue);
    memset(recent, 0, sizeof(recent));
    if (enabled) {
      err = start_radio();
      radio_enabled = (err == ESP_OK);
      if (!radio_enabled)
        idle_tx_pin();
    } else {
      radio.end();
      idle_tx_pin();
    }
    ESP_LOGI(TAG, "433 MHz %s (%s)", radio_enabled ? "ON" : "OFF",
             esp_err_to_name(err));
  }
  xSemaphoreGive(send_lock);
  xSemaphoreGive(radio_lock);
  return err;
}

extern "C" bool messenger_is_radio_enabled(void) {
  if (!initialized)
    return false;
  xSemaphoreTake(send_lock, portMAX_DELAY);
  bool enabled = radio_enabled;
  xSemaphoreGive(send_lock);
  return enabled;
}

esp_err_t messenger_send(int32_t recipient, const char *text) {
  if (!initialized)
    return ESP_ERR_INVALID_STATE;
  if (!text || recipient == MESSENGER_LOCAL_ID)
    return ESP_ERR_INVALID_ARG;
  size_t length = strnlen(text, MESSENGER_MAX_TEXT + 1);
  if (!length || length > MESSENGER_MAX_TEXT || length > 40)
    return ESP_ERR_INVALID_SIZE;
  outgoing_message_t item{};
  item.to = recipient;
  memcpy(item.text, text, length);
  const bool control = length == 5 && !strncmp(text, "~M1:", 4);
  if (xSemaphoreTake(send_lock, pdMS_TO_TICKS(100)) != pdTRUE)
    return ESP_ERR_TIMEOUT;
  if (!radio_enabled) {
    xSemaphoreGive(send_lock);
    return ESP_ERR_INVALID_STATE;
  }
  item.epoch = radio_epoch;
  if (!control) {
    esp_err_t err =
        xQueueSend(tx_queue, &item, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
    xSemaphoreGive(send_lock);
    return err;
  }
  int64_t now = esp_timer_get_time();
  size_t slot = 0;
  const int64_t interval = text[4] == 'P' ? 8000000LL : 3000000LL;
  for (size_t i = 0; i < 32; ++i) {
    if (recent[i].type == text[4] && recent[i].to == recipient) {
      if (now - recent[i].at < interval) {
        xSemaphoreGive(send_lock);
        return ESP_OK; /* already scheduled recently */
      }
      slot = i;
      break;
    }
    if (recent[i].at < recent[slot].at)
      slot = i;
  }
  esp_err_t err = ESP_ERR_TIMEOUT;
  if (xQueueSend(tx_queue, &item, 0) == pdTRUE) {
    recent[slot] = control_slot_t{recipient, text[4], now};
    err = ESP_OK;
  }
  xSemaphoreGive(send_lock);
  return err;
}

bool messenger_poll(messenger_message_t *message) {
  if (!initialized || !message)
    return false;
  if (xSemaphoreTake(send_lock, 0) != pdTRUE)
    return false;
  bool ok = radio_enabled && xQueueReceive(rx_queue, message, 0) == pdTRUE;
  xSemaphoreGive(send_lock);
  return ok;
}

esp_err_t messenger_search(void) {
  return messenger_send(MESSENGER_BROADCAST_ID, "~M1:D");
}

esp_err_t messenger_pair_request(int32_t id) {
  if (id <= 0 || id == MESSENGER_LOCAL_ID)
    return ESP_ERR_INVALID_ARG;
  return messenger_send(id, "~M1:P");
}

esp_err_t messenger_pair_reply(int32_t id, bool accept) {
  if (id <= 0 || id == MESSENGER_LOCAL_ID)
    return ESP_ERR_INVALID_ARG;
  return messenger_send(id, accept ? "~M1:A" : "~M1:N");
}

bool messenger_poll_event(messenger_event_t *event) {
  if (!initialized || !event)
    return false;
  if (xSemaphoreTake(send_lock, 0) != pdTRUE)
    return false;
  bool ok = radio_enabled && xQueueReceive(event_queue, event, 0) == pdTRUE;
  xSemaphoreGive(send_lock);
  return ok;
}
