#ifndef HOST_TEST
#include "tl_common.h"
#endif
#include "spi_diag.h"

/* Wire protocol based on pvvx/ZigbeeTLc src/sws_printf.{c,h}. */
#define SWS_CHUNK_SIZE 253
#define SWS_CLOSED 0xff
#define SWS_ACK_TIMEOUT_US 100000
#define LOG_QUEUE_SIZE 3072

/* TLSRPGM SWS mailbox. Reserved above the stack by the linker. */
volatile struct {
    u8 id;
    u8 len;
    u8 data[SWS_CHUNK_SIZE];
    u8 cur_len;
} bg_sws_mailbox __attribute__((section(".sws_mailbox"), aligned(4)));

typedef struct {
    u8 bytes[LOG_QUEUE_SIZE];
    u16 head;
    u16 tail;
} log_queue_t;

static log_queue_t sws_log;
static bool ready;
static u32 dropped;
u32 bg_log_drops(void) { return dropped; }
static bool sws_in_flight;
static u32 sws_sent_at;
static u8 sws_line[SWS_CHUNK_SIZE];
static u8 sws_line_len;
static bool sws_line_overflow;
static u32 clock_base_tick;
static u32 clock_ms;

/* Updated from the main loop, so the 32-bit hardware counter may wrap. */
u32 bg_clock_ms(u32 tick)
{
    u32 elapsed = tick - clock_base_tick;
    if (elapsed >= CLOCK_16M_SYS_TIMER_CLK_1MS) {
        u32 delta = elapsed / CLOCK_16M_SYS_TIMER_CLK_1MS;
        clock_base_tick += delta * CLOCK_16M_SYS_TIMER_CLK_1MS;
        clock_ms += delta;
    }
    return clock_ms;
}

static u8 log_pop(log_queue_t *queue)
{
    u8 byte = queue->bytes[queue->tail];
    queue->tail = (queue->tail + 1) % LOG_QUEUE_SIZE;
    return byte;
}

void bg_log_init(void)
{
    clock_base_tick = clock_time();

    bg_sws_mailbox.cur_len = 0;
    bg_sws_mailbox.id = 0x55;
    bg_sws_mailbox.len = 0;
    ready = true;
}

static void sws_timestamp(void)
{
    u32 ms = bg_clock_ms(clock_time());
    u32 seconds = ms / 1000u;
    u32 hours = seconds / 3600u;
    u32 minutes = seconds / 60u % 60u;
    seconds %= 60u;
    ms %= 1000u;

    sws_line[sws_line_len++] = '[';
    if (hours >= 1000u)
        sws_line[sws_line_len++] = '0' + hours / 1000u;
    if (hours >= 100u)
        sws_line[sws_line_len++] = '0' + hours / 100u % 10u;
    sws_line[sws_line_len++] = '0' + hours / 10u % 10u;
    sws_line[sws_line_len++] = '0' + hours % 10u;
    sws_line[sws_line_len++] = ':';
    sws_line[sws_line_len++] = '0' + minutes / 10u;
    sws_line[sws_line_len++] = '0' + minutes % 10u;
    sws_line[sws_line_len++] = ':';
    sws_line[sws_line_len++] = '0' + seconds / 10u;
    sws_line[sws_line_len++] = '0' + seconds % 10u;
    sws_line[sws_line_len++] = '.';
    sws_line[sws_line_len++] = '0' + ms / 100u;
    sws_line[sws_line_len++] = '0' + ms / 10u % 10u;
    sws_line[sws_line_len++] = '0' + ms % 10u;
    sws_line[sws_line_len++] = ']';
    sws_line[sws_line_len++] = ' ';
}

void drv_putchar(unsigned char byte)
{
    if (!ready)
        return;
    if (!sws_line_len)
        sws_timestamp();
    if (sws_line_len < sizeof(sws_line))
        sws_line[sws_line_len++] = byte;
    else
        sws_line_overflow = true;

    if (byte == '\n') {
        /* Keep the latest complete lines, including while the reader is away. */
        if (!sws_line_overflow) {
            u16 free = (sws_log.tail + LOG_QUEUE_SIZE - sws_log.head - 1) % LOG_QUEUE_SIZE;
            while (free < sws_line_len) {
                dropped++;
                do {
                    ++free;
                } while (log_pop(&sws_log) != '\n');
            }
            for (u8 i = 0; i < sws_line_len; ++i) {
                sws_log.bytes[sws_log.head] = sws_line[i];
                sws_log.head = (sws_log.head + 1) % LOG_QUEUE_SIZE;
            }
        }
        if (sws_line_overflow) dropped++;
        sws_line_len = 0;
        sws_line_overflow = false;
    }
}

void bg_log_poll(void)
{
    bg_sws_mailbox.id = 0x55;
    u8 len = bg_sws_mailbox.len;
    if (len == SWS_CLOSED)
        return;
    if (len) {
        if (sws_in_flight && clock_time_exceed(sws_sent_at, SWS_ACK_TIMEOUT_US)) {
            bg_sws_mailbox.len = SWS_CLOSED;
            bg_sws_mailbox.cur_len = 0;
            sws_in_flight = false;
        }
        return;
    }

    sws_in_flight = false;
    while (sws_log.tail != sws_log.head) {
        u8 byte = log_pop(&sws_log);
        u8 count = bg_sws_mailbox.cur_len;
        bg_sws_mailbox.data[count++] = byte;
        bg_sws_mailbox.cur_len = count;
        if (byte == '\n' || count == SWS_CHUNK_SIZE) {
            bg_sws_mailbox.cur_len = 0;
            sws_sent_at = clock_time();
            sws_in_flight = true;
            bg_sws_mailbox.len = count;
            break;
        }
    }
}
