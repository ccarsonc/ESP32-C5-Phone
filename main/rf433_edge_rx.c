#include "rf433_edge_rx.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include <stdbool.h>
#include <string.h>

static const char *TAG = "RF433_EDGE";
static QueueHandle_t frames_queue;
static int rx_pin = -1;
/* Only accessed by GPIO ISR, except stats, which may be sampled by task. */
static volatile rf433_stats_t stats;
static uint64_t rise_time, fall_time;
static bool have_rise, have_fall;
static uint8_t ones, bit_count, current;
static rf433_frame_t assembling;
static size_t expected;
static bool collecting;

static void IRAM_ATTR reset_parser(void) {
  ones = 0;
  bit_count = 0;
  current = 0;
  assembling.length = 0;
  expected = 0;
  collecting = false;
}

static void IRAM_ATTR feed_bit(bool bit, BaseType_t *wake) {
  ++stats.bits;
  if (!collecting) {
    if (bit) {
      if (ones < 255)
        ++ones;
      return;
    }
    if (ones < 4) {
      ones = 0;
      return;
    }
    /* Preamble = at least 4 ones. First data bit of magic 0x59 is 0. */
    collecting = true;
    ones = 0;
  }
  current = (uint8_t)((current << 1) | (bit ? 1u : 0u));
  if (++bit_count != 8)
    return;
  bit_count = 0;
  if (assembling.length >= RF433_MAX_PACKET) {
    ++stats.bad_length;
    reset_parser();
    return;
  }
  assembling.data[assembling.length++] = current;
  current = 0;
  if (assembling.length == 4) {
    if (assembling.data[0] != 0x59 || assembling.data[1] != 0x42 ||
        assembling.data[2] != 0x4c || assembling.data[3] != 0x31) {
      ++stats.bad_header;
      reset_parser();
      return;
    }
  }
  if (assembling.length == 5 && assembling.data[4] != 1) {
    ++stats.bad_header;
    reset_parser();
    return;
  }
  if (assembling.length == 22) {
    uint8_t body = assembling.data[21];
    if (!body || body > RF433_MAX_BODY) {
      ++stats.bad_length;
      reset_parser();
      return;
    }
    expected = 22 + body + 4;
  }
  if (expected && assembling.length == expected) {
    if (xQueueSendFromISR(frames_queue, &assembling, wake) == pdTRUE)
      ++stats.frames;
    else
      ++stats.dropped;
    reset_parser();
  }
}

static void IRAM_ATTR edge_isr(void *arg) {
  (void)arg;
  uint64_t now = (uint64_t)esp_timer_get_time();
  int level = gpio_get_level((gpio_num_t)rx_pin);
  ++stats.edges;
  if (level) {
    if (have_fall) {
      uint64_t low = now - fall_time;
      /* Normal low intervals are 400/800us. A long quiet gap
       * ends the previous frame; huge noise gaps must not be decoded. */
      if (low < 180 || low > 1500)
        reset_parser();
    } else
      reset_parser();
    rise_time = now;
    have_rise = true;
  } else {
    if (!have_rise) {
      fall_time = now;
      have_fall = true;
      return;
    }
    uint64_t high = now - rise_time;
    fall_time = now;
    have_fall = true;
    have_rise = false;
    /* Encode 0=400us HIGH, 1=800us HIGH. Reject glitches. */
    bool bit;
    if (high >= 230 && high <= 590)
      bit = false;
    else if (high >= 610 && high <= 1050)
      bit = true;
    else {
      ++stats.bad_pulses;
      reset_parser();
      return;
    }
    BaseType_t wake = pdFALSE;
    feed_bit(bit, &wake);
    if (wake)
      portYIELD_FROM_ISR();
  }
}

esp_err_t rf433_edge_rx_init(int gpio) {
  if (frames_queue)
    return (rx_pin == gpio) ? ESP_OK : ESP_ERR_INVALID_STATE;
  frames_queue = xQueueCreate(8, sizeof(rf433_frame_t));
  if (!frames_queue)
    return ESP_ERR_NO_MEM;
  rx_pin = gpio;
  gpio_config_t cfg = {0};
  cfg.pin_bit_mask = 1ULL << gpio;
  cfg.mode = GPIO_MODE_INPUT;
  cfg.pull_up_en = GPIO_PULLUP_DISABLE;
  cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
  cfg.intr_type = GPIO_INTR_ANYEDGE;
  esp_err_t err = gpio_config(&cfg);
  if (err == ESP_OK) {
    err = gpio_install_isr_service(0);
    if (err == ESP_ERR_INVALID_STATE)
      err = ESP_OK; // BSP already installed service
  }
  if (err == ESP_OK)
    err = gpio_isr_handler_add((gpio_num_t)gpio, edge_isr, NULL);
  if (err != ESP_OK) {
    vQueueDelete(frames_queue);
    frames_queue = NULL;
    rx_pin = -1;
    return err;
  }
  ESP_LOGI(TAG, "433 MHz edge RX GPIO%d active", gpio);
  return ESP_OK;
}

bool rf433_edge_rx_poll(rf433_frame_t *out) {
  return frames_queue && out && xQueueReceive(frames_queue, out, 0) == pdTRUE;
}

void rf433_edge_rx_stats(rf433_stats_t *out) {
  if (!out)
    return;
  out->edges = stats.edges;
  out->bits = stats.bits;
  out->bad_pulses = stats.bad_pulses;
  out->bad_header = stats.bad_header;
  out->bad_length = stats.bad_length;
  out->frames = stats.frames;
  out->dropped = stats.dropped;
}

void rf433_edge_rx_end(void) {
  if (rx_pin >= 0) {
    gpio_intr_disable((gpio_num_t)rx_pin);
    gpio_isr_handler_remove((gpio_num_t)rx_pin);
    gpio_reset_pin((gpio_num_t)rx_pin);
  }

  if (frames_queue != NULL) {
    vQueueDelete(frames_queue);
    frames_queue = NULL;
  }

  rx_pin = -1;

  rise_time = 0;
  fall_time = 0;
  have_rise = false;
  have_fall = false;

  reset_parser();

  memset((void *)&stats, 0, sizeof(stats));

  ESP_LOGI(TAG, "433 MHz edge RX stopped");
}