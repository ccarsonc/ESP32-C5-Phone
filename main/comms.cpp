#include "comms.hpp"
extern "C" {
#include "rf433_edge_rx.h"
}

#include <inttypes.h>
#include <string.h>

#include "driver/rmt_encoder.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "COMMS";

// The RF module itself supplies the 433 MHz carrier. These timings describe
// the baseband OOK envelope on the module DATA pin, in microseconds.
static constexpr uint32_t RMT_RESOLUTION_HZ = 1000000;
static constexpr uint16_t PULSE_SHORT_US = 400;
static constexpr uint16_t PULSE_LONG_US = 800;

Comms::Comms() = default;

Comms::~Comms() { end(); }

uint32_t Comms::crc32(const uint8_t *data, size_t length) {
  uint32_t crc = 0xFFFFFFFFu;

  for (size_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
  }

  return ~crc;
}

esp_err_t Comms::begin(const comms_config_t &config) {
  if (initialized_) {
    end();
  }

  if ((!config.enable_tx && !config.enable_rx) ||
      (config.enable_tx && config.tx_gpio < 0) ||
      (config.enable_rx && config.rx_gpio < 0) || config.baud_rate == 0 ||
      COMMS_MAX_MESSAGE_SIZE == 0 || COMMS_MAX_MESSAGE_SIZE > 255) {
    return ESP_ERR_INVALID_ARG;
  }

  config_ = config;

  if (config_.enable_rx) {
    esp_err_t err = init_rx();
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "RX initialization failed: %s", esp_err_to_name(err));
      end();
      return err;
    }
  }

  if (config_.enable_tx) {
    esp_err_t err = init_tx();
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "TX initialization failed: %s", esp_err_to_name(err));
      end();
      return err;
    }
  }

  initialized_ = true;

  ESP_LOGI(TAG, "433 MHz ASK/OOK communications initialized");
  ESP_LOGI(TAG, "Device ID: %" PRId32, config_.device_id);
  ESP_LOGI(TAG, "TX: %s, GPIO %d", config_.enable_tx ? "enabled" : "disabled",
           config_.tx_gpio);
  ESP_LOGI(TAG, "RX: %s, GPIO %d", config_.enable_rx ? "enabled" : "disabled",
           config_.rx_gpio);

  return ESP_OK;
}

esp_err_t Comms::init_tx() {
  if (tx_mutex_ == nullptr) {
    tx_mutex_ = xSemaphoreCreateMutex();
    if (tx_mutex_ == nullptr)
      return ESP_ERR_NO_MEM;
  }
  rmt_tx_channel_config_t tx_config = {};
  tx_config.gpio_num = static_cast<gpio_num_t>(config_.tx_gpio);
  tx_config.clk_src = RMT_CLK_SRC_DEFAULT;
  tx_config.resolution_hz = RMT_RESOLUTION_HZ;
  tx_config.mem_block_symbols = 48; // ESP32-C5 native RMT block size
  tx_config.trans_queue_depth = 2;
  tx_config.flags.with_dma = false;

  esp_err_t err = rmt_new_tx_channel(&tx_config, &tx_channel_);
  if (err != ESP_OK) {
    return err;
  }

  rmt_copy_encoder_config_t encoder_config = {};
  err = rmt_new_copy_encoder(&encoder_config, &tx_encoder_);
  if (err != ESP_OK) {
    return err;
  }

  err = rmt_enable(tx_channel_);
  if (err == ESP_OK)
    tx_enabled_ = true;
  return err;
}

esp_err_t Comms::init_rx() {
  // GPIO edge decoder assembles full 433 MHz packets despite the noisy
  // early RMT RX completions on these inexpensive ASK/OOK receivers.
  // TX remains RMT and the wire packet format is unchanged.
  esp_err_t err = rf433_edge_rx_init(config_.rx_gpio);
  rx_enabled_ = (err == ESP_OK);
  return err;
}

esp_err_t Comms::send_text(int32_t receiver_id, const std::string &message,
                           uint64_t timestamp) {
  if (!initialized_ || !config_.enable_tx || tx_channel_ == nullptr) {
    return ESP_ERR_INVALID_STATE;
  }

  if (message.empty() || message.size() > COMMS_MAX_MESSAGE_SIZE ||
      message.size() > 40) {
    return ESP_ERR_INVALID_ARG;
  }

  if (tx_mutex_ == nullptr ||
      xSemaphoreTake(tx_mutex_, pdMS_TO_TICKS(5000)) != pdTRUE) {
    return ESP_ERR_TIMEOUT;
  }

  uint8_t packet[MAX_PACKET_SIZE] = {};
  size_t offset = 0;

  // Magic
  packet[offset++] = static_cast<uint8_t>(COMMS_MAGIC >> 24);
  packet[offset++] = static_cast<uint8_t>(COMMS_MAGIC >> 16);
  packet[offset++] = static_cast<uint8_t>(COMMS_MAGIC >> 8);
  packet[offset++] = static_cast<uint8_t>(COMMS_MAGIC);

  // Protocol version
  packet[offset++] = COMMS_PROTOCOL_VERSION;

  // Sender ID
  const uint32_t sender = static_cast<uint32_t>(config_.device_id);
  for (int i = 3; i >= 0; --i) {
    packet[offset++] = static_cast<uint8_t>(sender >> (i * 8));
  }

  // Receiver ID
  const uint32_t receiver = static_cast<uint32_t>(receiver_id);
  for (int i = 3; i >= 0; --i) {
    packet[offset++] = static_cast<uint8_t>(receiver >> (i * 8));
  }

  // Timestamp
  if (timestamp == 0) {
    timestamp = static_cast<uint64_t>(esp_timer_get_time());
  }
  for (int i = 7; i >= 0; --i) {
    packet[offset++] = static_cast<uint8_t>(timestamp >> (i * 8));
  }

  packet[offset++] = static_cast<uint8_t>(message.size());
  memcpy(&packet[offset], message.data(), message.size());
  offset += message.size();

  const uint32_t crc = crc32(packet, offset);
  packet[offset++] = static_cast<uint8_t>(crc >> 24);
  packet[offset++] = static_cast<uint8_t>(crc >> 16);
  packet[offset++] = static_cast<uint8_t>(crc >> 8);
  packet[offset++] = static_cast<uint8_t>(crc);

  // One RMT symbol per bit. A 1 is long-high/short-low; a 0 is
  // short-high/long-low. The receiver uses the same timing convention.
  // Reuse the DMA-safe, cache-line-aligned member buffer.
  // Only the first symbol_count words are transmitted.
  rmt_symbol_word_t *symbols = tx_symbols_;
  size_t symbol_count = 0;

  for (size_t i = 0; i < PREAMBLE_SIZE; ++i) {
    rmt_symbol_word_t &symbol = symbols[symbol_count++];
    symbol.duration0 = PULSE_LONG_US;
    symbol.level0 = 1;
    symbol.duration1 = PULSE_SHORT_US;
    symbol.level1 = 0;
  }

  for (size_t i = 0; i < offset; ++i) {
    for (int bit = 7; bit >= 0; --bit) {
      const bool value = ((packet[i] >> bit) & 1u) != 0;
      rmt_symbol_word_t &symbol = symbols[symbol_count++];
      symbol.duration0 =
          static_cast<uint16_t>(value ? PULSE_LONG_US : PULSE_SHORT_US);
      symbol.level0 = 1;
      symbol.duration1 =
          static_cast<uint16_t>(value ? PULSE_SHORT_US : PULSE_LONG_US);
      symbol.level1 = 0;
    }
  }

  rmt_transmit_config_t tx_settings = {};
  tx_settings.loop_count = 0;

  esp_err_t err =
      rmt_transmit(tx_channel_, tx_encoder_, symbols,
                   symbol_count * sizeof(rmt_symbol_word_t), &tx_settings);

  if (err == ESP_OK) {
    err = rmt_tx_wait_all_done(tx_channel_, -1);
  }
  xSemaphoreGive(tx_mutex_);
  return err;
}

bool Comms::decode_packet(const uint8_t *data, size_t length,
                          comms_message_t &message) {
  if (data == nullptr || length < HEADER_SIZE + CRC_SIZE ||
      length > MAX_PACKET_SIZE) {
    return false;
  }

  size_t offset = 0;

  const uint32_t magic = (static_cast<uint32_t>(data[offset]) << 24) |
                         (static_cast<uint32_t>(data[offset + 1]) << 16) |
                         (static_cast<uint32_t>(data[offset + 2]) << 8) |
                         data[offset + 3];
  offset += 4;

  if (magic != COMMS_MAGIC || data[offset++] != COMMS_PROTOCOL_VERSION) {
    return false;
  }

  uint32_t sender = 0;
  for (int i = 0; i < 4; ++i) {
    sender = (sender << 8) | data[offset++];
  }

  uint32_t receiver = 0;
  for (int i = 0; i < 4; ++i) {
    receiver = (receiver << 8) | data[offset++];
  }

  uint64_t timestamp = 0;
  for (int i = 0; i < 8; ++i) {
    timestamp = (timestamp << 8) | data[offset++];
  }

  const uint8_t message_length = data[offset++];

  if (message_length == 0 || message_length > COMMS_MAX_MESSAGE_SIZE ||
      length != offset + message_length + CRC_SIZE) {
    return false;
  }

  const uint32_t received_crc =
      (static_cast<uint32_t>(data[length - 4]) << 24) |
      (static_cast<uint32_t>(data[length - 3]) << 16) |
      (static_cast<uint32_t>(data[length - 2]) << 8) | data[length - 1];

  if (received_crc != crc32(data, length - CRC_SIZE)) {
    return false;
  }

  message.sender_id = static_cast<int32_t>(sender);
  message.receiver_id = static_cast<int32_t>(receiver);
  message.time_sent = timestamp;
  message.message.assign(reinterpret_cast<const char *>(&data[offset]),
                         message_length);

  return true;
}

void Comms::poll() {
  if (!initialized_ || !config_.enable_rx)
    return;
  static int64_t last_report = 0;
  const int64_t now = esp_timer_get_time();
  if (now - last_report >= 5000000) {
    rf433_stats_t st{};
    rf433_edge_rx_stats(&st);
    ESP_LOGI(TAG,
             "RX GPIO%d ID=%" PRId32 " edges=%" PRIu32 " bits=%" PRIu32
             " badpulse=%" PRIu32 " badheader=%" PRIu32 " badlength=%" PRIu32
             " frames=%" PRIu32 " dropped=%" PRIu32,
             config_.rx_gpio, config_.device_id, st.edges, st.bits,
             st.bad_pulses, st.bad_header, st.bad_length, st.frames,
             st.dropped);
    last_report = now;
  }
  rf433_frame_t frame{};
  for (unsigned n = 0; n < 8 && rf433_edge_rx_poll(&frame); ++n) {
    comms_message_t message;
    if (!decode_packet(frame.data, frame.length, message)) {
      ESP_LOGW(TAG, "433 RX invalid packet / CRC, len=%u",
               (unsigned)frame.length);
      continue;
    }
    if (message.sender_id <= 0 || message.sender_id == config_.device_id ||
        (message.receiver_id != config_.device_id &&
         message.receiver_id != -1)) {
      ESP_LOGW(TAG,
               "RX address rejected: from=%" PRId32 " to=%" PRId32
               " local=%" PRId32,
               message.sender_id, message.receiver_id, config_.device_id);
      continue;
    }
    ESP_LOGI(TAG, "433 RX valid from=%" PRId32 " to=%" PRId32 " len=%u",
             message.sender_id, message.receiver_id,
             (unsigned)message.message.size());
    if (receive_callback_)
      receive_callback_(message);
  }
}

void Comms::on_receive(receive_callback_t callback) {
  receive_callback_ = callback;
}

bool Comms::is_initialized() const { return initialized_; }

int32_t Comms::get_device_id() const { return config_.device_id; }

void Comms::end() {
  initialized_ = false;
  rx_active_ = false;
  if (rx_enabled_) {
    rf433_edge_rx_end();
    rx_enabled_ = false;
  }

  if (tx_channel_ != nullptr) {
    if (tx_enabled_) {
      rmt_disable(tx_channel_);
      tx_enabled_ = false;
    }
    rmt_del_channel(tx_channel_);
    tx_channel_ = nullptr;
  }

  if (tx_encoder_ != nullptr) {
    rmt_del_encoder(tx_encoder_);
    tx_encoder_ = nullptr;
  }

  if (rx_channel_ != nullptr) {
    if (rx_enabled_) {
      rmt_disable(rx_channel_);
      rx_enabled_ = false;
    }
    rmt_del_channel(rx_channel_);
    rx_channel_ = nullptr;
  }

  if (rx_queue_ != nullptr) {
    vQueueDelete(rx_queue_);
    rx_queue_ = nullptr;
  }

  if (tx_mutex_ != nullptr) {
    vSemaphoreDelete(tx_mutex_);
    tx_mutex_ = nullptr;
  }

  ESP_LOGI(TAG, "Communication stopped");
}
