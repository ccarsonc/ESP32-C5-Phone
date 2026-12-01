#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define RF433_MAX_BODY 128
#define RF433_MAX_PACKET (22 + RF433_MAX_BODY + 4)
typedef struct {
  uint16_t length;
  uint8_t data[RF433_MAX_PACKET];
} rf433_frame_t;
typedef struct {
  uint32_t edges, bits, bad_pulses, bad_header, bad_length, frames, dropped;
} rf433_stats_t;
/* Owns its GPIO interrupt on rx_gpio. Uses ESP timer microseconds and
 * FreeRTOS ISR queue. One receiver instance per firmware. */
esp_err_t rf433_edge_rx_init(int rx_gpio);
bool rf433_edge_rx_poll(rf433_frame_t *out);
void rf433_edge_rx_stats(rf433_stats_t *out);
void rf433_edge_rx_end(void);
#ifdef __cplusplus
}
#endif
