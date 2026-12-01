#pragma once
#include "driver/gpio.h"
#include "driver/rmt_rx.h"
#include "driver/rmt_tx.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include <functional>
#include <stddef.h>
#include <stdint.h>
#include <string>
#ifndef COMMS_MAX_MESSAGE_SIZE
#define COMMS_MAX_MESSAGE_SIZE 128
#endif
#ifndef COMMS_MAGIC
#define COMMS_MAGIC 0x59424C31u
#endif
#ifndef COMMS_PROTOCOL_VERSION
#define COMMS_PROTOCOL_VERSION 1
#endif
struct comms_config_t {
  int tx_gpio = -1, rx_gpio = -1;
  int32_t device_id = 1;
  uint32_t baud_rate = 1000;
  bool enable_tx = true, enable_rx = true;
};
struct comms_message_t {
  int32_t sender_id = 0, receiver_id = 0;
  uint64_t time_sent = 0;
  std::string message;
};
class Comms {
public:
  using receive_callback_t = std::function<void(const comms_message_t &)>;
  Comms();
  ~Comms();
  Comms(const Comms &) = delete;
  Comms &operator=(const Comms &) = delete;
  esp_err_t begin(const comms_config_t &config);
  void end();
  esp_err_t send_text(int32_t receiver_id, const std::string &message,
                      uint64_t timestamp = 0);
  void poll();
  void on_receive(receive_callback_t callback);
  bool is_initialized() const;
  int32_t get_device_id() const;

private:
  static constexpr size_t PREAMBLE_SIZE = 4, HEADER_SIZE = 22, CRC_SIZE = 4;
  static constexpr size_t MAX_PACKET_SIZE =
      HEADER_SIZE + COMMS_MAX_MESSAGE_SIZE + CRC_SIZE;
  static constexpr size_t MAX_SYMBOLS = PREAMBLE_SIZE + MAX_PACKET_SIZE * 8;
  static uint32_t crc32(const uint8_t *, size_t);
  bool decode_packet(const uint8_t *, size_t, comms_message_t &);
  esp_err_t init_tx();
  esp_err_t init_rx();
  comms_config_t config_{};
  receive_callback_t receive_callback_{};
  bool initialized_ = false, tx_enabled_ = false, rx_enabled_ = false,
       rx_active_ = false;
  rmt_channel_handle_t tx_channel_ = nullptr, rx_channel_ = nullptr;
  rmt_encoder_handle_t tx_encoder_ = nullptr;
  QueueHandle_t rx_queue_ = nullptr;
  SemaphoreHandle_t tx_mutex_ = nullptr;
  alignas(64) rmt_symbol_word_t tx_symbols_[MAX_SYMBOLS]{};
};
