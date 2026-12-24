#include "tuya_uart.h"

#define SYNC_FIRST 0x55
#define SYNC_SECOND 0xaa
#define VERSION 0x02

uint16_t tuya_u16(const uint8_t *data)
{
    return ((uint16_t)data[0] << 8) | data[1];
}

static uint8_t checksum(const uint8_t *bytes, uint16_t size)
{
    uint8_t sum = 0;
    for (uint16_t i = 0; i < size; ++i)
        sum += bytes[i];
    return sum;
}

uint16_t tuya_encode(uint8_t *frame, uint16_t seq, uint8_t cmd,
                     const uint8_t *data, uint16_t len)
{
    if (len > TUYA_PAYLOAD_MAX)
        return 0;
    frame[0] = SYNC_FIRST;
    frame[1] = SYNC_SECOND;
    frame[2] = VERSION;
    frame[3] = seq >> 8;
    frame[4] = seq;
    frame[5] = cmd;
    frame[6] = len >> 8;
    frame[7] = len;
    for (uint16_t i = 0; i < len; ++i)
        frame[8 + i] = data[i];
    frame[8 + len] = checksum(frame, 8 + len);
    return len + TUYA_FRAME_OVERHEAD;
}

static void restart(tuya_rx_t *rx, uint8_t byte)
{
    rx->expected = 0;
    rx->used = 0;
    if (byte == SYNC_FIRST)
        rx->bytes[rx->used++] = byte;
}

void tuya_receive(tuya_rx_t *rx, uint8_t byte, tuya_handler_t handler)
{
    if (!rx->used || (rx->used == 1 && byte != SYNC_SECOND) ||
        (rx->used == 2 && byte != VERSION)) {
        restart(rx, byte);
        return;
    }

    rx->bytes[rx->used++] = byte;
    if (rx->used == 8) {
        uint16_t len = tuya_u16(rx->bytes + 6);
        if (len > TUYA_PAYLOAD_MAX)
            restart(rx, byte);
        else
            rx->expected = len + TUYA_FRAME_OVERHEAD;
    }

    if (rx->expected && rx->used == rx->expected) {
        if (checksum(rx->bytes, rx->used - 1) == byte) {
            handler(tuya_u16(rx->bytes + 3), rx->bytes[5],
                    rx->bytes + 8, rx->used - TUYA_FRAME_OVERHEAD);
            restart(rx, 0);
        } else {
            restart(rx, byte);
        }
    }
}
