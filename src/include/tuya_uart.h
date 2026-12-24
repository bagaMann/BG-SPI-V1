#pragma once

#include <stdint.h>

#define TUYA_PAYLOAD_MAX 246
#define TUYA_FRAME_OVERHEAD 9

typedef struct {
    uint8_t bytes[TUYA_PAYLOAD_MAX + TUYA_FRAME_OVERHEAD];
    uint16_t used;
    uint16_t expected;
} tuya_rx_t;

typedef void (*tuya_handler_t)(uint16_t seq, uint8_t cmd,
                              const uint8_t *data, uint16_t len);

uint16_t tuya_u16(const uint8_t *data);
uint16_t tuya_encode(uint8_t *frame, uint16_t seq, uint8_t cmd,
                     const uint8_t *data, uint16_t len);
void tuya_receive(tuya_rx_t *rx, uint8_t byte, tuya_handler_t handler);
