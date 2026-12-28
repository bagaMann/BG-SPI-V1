#ifndef HOST_TEST
#include "tl_common.h"
#include "spi_diag.h"
#endif
#include "tuya_uart.h"

/* Explicit light control only. 0xff = unknown ZCL boolean. */
u8 bg_onoff = 0xff;
static u8 target_ok, waiting_state, target_value, uncertain;
static u32 write_start;
static volatile u32 bg_sws_command __attribute__((section(".sws_command"), aligned(4)));
static volatile u32 bg_sws_result __attribute__((section(".sws_result"), aligned(4)));
static volatile u32 rx_dma[80] __attribute__((aligned(4)));
static volatile u8 ring[1024];
static volatile u16 head, tail;
static volatile u32 faults;
static tuya_rx_t rx;
static u32 last_rx, last_faults, total, frames, tx_start;
static u16 sequence, pending_seq;
static u8 mode, pending, transmitting, product;
static u8 tx[32] __attribute__((aligned(4)));

/* The query ACK and the asynchronous DP report are independent. */
static u32 auto_due, query_start, reports;
static u8 automatic, attempts, last_network, announced, want_query;
static u8 watching, query_id, got_ack, got_report;

static bool start_frame(u8 cmd,const u8 *data,u8 len,u32 now);
static void strip_feedback(u8 id,u8 type,const u8 *p,u16 len);
#include "level.inc"
#include "strip.inc"

static void rx_irq(void)
{
    u32 n = rx_dma[0];
    const volatile u8 *p = (const volatile u8 *)(rx_dma + 1);
    if (n > sizeof(rx_dma)-4 || uart_is_parity_error()) {
        ++faults;
        drv_uart_exceptionProcess();
    } else {
        for (u32 i=0; i<n; i++) {
            u16 next = (head + 1) & (sizeof(ring)-1);
            if (next == tail) {
                ++faults;
                break;
            }
            ring[head] = p[i];
            head = next;
        }
    }
    rx_dma[0] = 0;
}

static void configure(u8 m)
{
    u32 baud = (m & 1) ? 115200 : 9600;
    u32 irq = drv_disable_irq();
    if ((mode ^ m) & 2) {
        u32 old_tx = mode & 2 ? GPIO_PC2 : GPIO_PB1;
        u32 old_rx = mode & 2 ? GPIO_PC3 : GPIO_PB7;
        gpio_set_output_en(old_tx, 0);
        gpio_set_output_en(old_rx, 0);
        gpio_set_func(old_tx, AS_GPIO);
        gpio_set_func(old_rx, AS_GPIO);
    }
    mode = m;
    head = tail = 0;
    rx_dma[0] = rx.used = rx.expected = 0;
    pending = transmitting = product = 0;
    halt_level();expect_dp=delayed_off=priming=probe=0;strip_reset();
    target_ok = waiting_state = 0;
    announced = 0xff;
    want_query = watching = 0;
    drv_uart_pin_set(m & 2 ? UART_TX_PC2 : UART_TX_PB1, m & 2 ? UART_RX_PC3 : UART_RX_PB7);
    dma_chn_irq_status_clr(FLD_DMA_CHN_UART_RX | FLD_DMA_CHN_UART_TX);
    drv_uart_init(baud, (u8 *)rx_dma, sizeof(rx_dma), rx_irq);
    drv_restore_irq(irq);
    printf("[UART] %s baud=%d 8N1\r\n", m & 2 ? "PC2/PC3" : "PB1/PB7", baud);
}

static void dump(const char *tag, const u8 *data, u16 n)
{
    const char digits[] = "0123456789ABCDEF";
    printf("[%s]", tag);
    for (u16 i=0; i<n; i++) {
        drv_putchar(' ');
        drv_putchar(digits[data[i] >> 4]);
        drv_putchar(digits[data[i] & 15]);
    }
    printf("\r\n");
}

static int has_pid(const u8 *p,u16 n) {
    while(n && p[n-1]<=32) n--;
    if(n<9 || p[0]!='{' || p[n-1]!='}') return 0;
    for(u16 i=1;i+6<n;i++) {
        if(p[i]!='"' || p[i+1]!='p' || p[i+2]!='"') continue;
        u16 j=i+3;
        while(j<n && p[j]<=32) j++;
        if(j>=n || p[j++]!=':') continue;
        while(j<n && p[j]<=32) j++;
        if(j+2>=n || p[j++]!='"' || p[j]=='"') continue;
        u16 start=j;
        while(j<n && p[j]!='"') j++;
        if (j<n-1) return j==start+8 && !memcmp(p+start,"gt5al3bl",8) ? 2 : 1;
    }
    return 0;
}

static void received(u16 seq, u8 cmd, const u8 *p, u16 n)
{
    frames++;
    printf("[V2] seq=%04x cmd=%02x len=%d\r\n", seq, cmd, n);
    if (pending && pending == cmd && pending_seq == seq) {
        if (cmd == 4) {
            if (n) return;
            printf("[LIGHT] ack seq=%04x\r\n",seq);
        }
        if (cmd == 2 && !n) {
            attempts = 0;
            announced = tx[12];
            want_query = announced;
            printf("[NET-ACK] status=%d\r\n",announced);
        }
        if (cmd == 0x28) {
            got_ack = 1;
            printf("[QUERY] ack id=%d\r\n",query_id);
        }
        pending = 0;
        bg_sws_result = 0x02000000u | ((u32)cmd << 16) | seq;
    }
    if (cmd == 1) {
        u8 pid = has_pid(p,n);
        target_ok = pid == 2;
        if (!pid) return;
        product = 1;
        attempts = 0;
        printf("[PRODUCT] ");
        for (u16 i=0; i<n && i<200; i++)
            drv_putchar(p[i]>=32 && p[i]<127 ? p[i] : '.');
        printf("\r\n");
    }
    if (cmd != 5 && cmd != 6 && cmd != 0x2c) return;
    while (n) {
        if (n < 4 || tuya_u16(p+2) > n-4) {
            printf("[DP] truncated\r\n");
            return;
        }
        u16 len = tuya_u16(p+2);
        printf("[DP] id=%d hex=%02x type=%02x len=%d\r\n",p[0],p[0],p[1],len);
        if (len) {
            if (target_ok) level_feedback(cmd,p[0],p[1],p+4,len);
            if (target_ok && p[0]==1 && p[1]==1 && len==1 && p[4]<=1) {
                bg_onoff = p[4];
                uncertain = 0;
                if (bg_onoff == target_value) {
                    waiting_state = 0;
                    /* gt5al3bl answers 04 with two 05 frames using its own sequence.
                     * Only the first matching DP1 completes this write. A spontaneous
                     * 06/2C updates state but cannot acknowledge a transport request. */
                    if (pending == 4 && !expect_dp && cmd == 5) {
                        pending = 0;
                        bg_sws_result = 0x03040000u | pending_seq;
                        printf("[LIGHT] confirmed tx=%04x rx=%04x DP1=%d\r\n",
                               pending_seq, seq, bg_onoff);
                    }
                }
                printf("[LIGHT] DP1=%d via=%02x seq=%04x\r\n",bg_onoff,cmd,seq);
            }
            ++reports;
            if (watching && (!query_id || p[0] == query_id)) got_report = 1;
            dump("VALUE",p+4,len > 48 ? 48 : len);
        }
        p += 4 + len;
        n -= 4 + len;
    }
}

/* DMA keeps ownership of tx until TX_DONE. No event pool, no spin loops. */
static bool start_frame(u8 cmd,const u8 *data,u8 len,u32 now)
{
    if (len>sizeof(tx)-4-TUYA_FRAME_OVERHEAD) return false;
    if (++sequence > 0xfff0) sequence = 1;
    tx[0]=tuya_encode(tx+4,sequence,cmd,data,len);
    tx[1] = tx[2] = tx[3] = 0;
    if (!uart_dma_send(tx)) {
        bg_sws_result = 0xe1000000u;
        printf("[TX] DMA busy\r\n");
        return false;
    }
    if (cmd == 0x28) {
        watching = 1;
        got_report = got_ack = 0;
        query_start = now;
        query_id = len ? data[0] : 0;
        printf("[QUERY] id=%d (0=all)\r\n",query_id);
    }
    pending_seq = sequence;
    tx_start = now;
    transmitting = 1;
    pending = cmd;
    bg_sws_result = 0x01000000u | ((u32)cmd << 16) | sequence;
    dump("TX", tx+4, tx[0]);
    return true;
}

static void request(u8 cmd,u8 value,u32 now)
{
    const u8 dp1[5]={1,1,0,1,value};
    if (cmd==4) start_frame(4,dp1,5,now);
    else start_frame(cmd,&value,(cmd==2 || (cmd==0x28 && value)) ? 1 : 0,now);
}

bool bg_switch(u8 command)
{
    if (target_ok && command==0 && expect_dp) {
        halt_level();
        delayed_off=1;
        return true;
    }
    if (!target_ok || pending || transmitting || expect_dp || delayed_off || command>2 ||
        (command==2 && (bg_onoff>1 || uncertain || waiting_state))) {
        printf("[LIGHT] rejected cmd=%d ready=%d busy=%d state=%d\r\n",command,target_ok,pending,bg_onoff);
        return false;
    }
    halt_level();
    u8 value = command==2 ? !bg_onoff : command;
    u32 now = bg_clock_ms(clock_time());
    request(4,value,now);
    if (pending!=4) return false;
    want_query = 0;
    write_start = now;
    target_value = value;
    waiting_state = uncertain = 1;
    printf("[LIGHT] requested=%d seq=%04x\r\n",value,pending_seq);
    return true;
}

void mcu_init(void)
{
    bg_sws_command = bg_sws_result = 0;
    reg_clk_en0 |= FLD_CLK0_UART_EN;
    configure(0);
    automatic = 1;
    attempts = 0;
    last_network = 0xff;
    auto_due = bg_clock_ms(clock_time()) + 800;
}

void mcu_poll(u8 network)
{
    u32 now = bg_clock_ms(clock_time());
    if (faults != last_faults) {
        u32 irq = drv_disable_irq();
        last_faults = faults;
        tail = head;
        drv_restore_irq(irq);
        rx.used = rx.expected = 0;
        printf("[RX] DMA/ring errors=%d\r\n",last_faults);
    }
    if (rx.used && now-last_rx > 100)
        rx.used = rx.expected = 0;
    /* Bound work even if an IRQ keeps feeding us noise. */
    u8 block[48], n=0;
    while (tail != head && n < sizeof(block)) {
        block[n++] = ring[tail];
        tail = (tail + 1) & (sizeof(ring)-1);
    }
    if (n) {
        last_rx = now;
        total += n;
        dump("RX", block, n);
        for (u8 i=0; i<n; i++) tuya_receive(&rx, block[i], received);
    }
    if (transmitting && now-tx_start >= 2 && !uart_tx_is_busy())
        transmitting = 0;
    if (transmitting && now-tx_start >= 100) {
        configure(mode);
        bg_sws_result = 0xe2000000u;
        printf("[TX] timeout, UART reset\r\n");
    }
    if (pending && now-tx_start >= 1500) {
        bg_sws_result = 0xe3000000u | ((u32)pending << 16) | pending_seq;
        printf("[V2] no matching reply cmd=%02x\r\n", pending);
        pending = 0;
    }
    if (waiting_state && now-write_start >= 4000) {
        waiting_state = 0;
        uncertain = 1;
        printf("[LIGHT] no matching DP1 target=%d last=%d\r\n",target_value,bg_onoff);
    }
    u32 word = bg_sws_command;
    if (watching && now-query_start >= 4000) {
        printf("[QUERY] id=%d ack=%d report=%d\r\n",query_id,got_ack,got_report);
        watching = 0;
    }
    if (network != last_network) {
        last_network = network;
        attempts = 0;
        want_query = 0;
    }
    if ((word >> 24) != 0xb6) {
        level_poll(now);
        strip_poll(now);
        if (expect_dp || motion.active) return;
        if (!automatic || pending || transmitting || (int32_t)(now-auto_due)<0) return;
        if (!product || announced != network) {
            if (attempts >= 3) return;
            ++attempts;
            request(product ? 2 : 1,network,now);
            auto_due = now + 2000;
        } else if (want_query && network && !watching) {
            want_query = 0;
            request(0x28,1,now);
        }
        return;
    }
    /* SWire writes little-endian bytes. Wait for the final command tag. */
    bg_sws_command = 0;
    if (word == 0xb6000000u) {
        printf("[STAT] mode=%d joined=%d product=%d bytes=%d frames=%d faults=%d logdrop=%d pending=%02x\r\n",
               mode, network, product, total, frames, faults, bg_log_drops(), pending);
        printf("[STAT] reports=%d auto=%d\r\n",reports,automatic);
    } else if (word==0xb604a500u || word==0xb604a501u) {
        printf("[LIGHT] SWS cmd=%02x\r\n",(u8)word);
        bg_switch((u8)word);
    } else if ((word & 0xffffff00u)==0xb6080000u) {
        u8 args[3]={(u8)word,0,0};
        printf("[LEVEL] SWS accepted=%d\r\n",bg_level_cmd(4,args,3));
    } else if ((word&0xffffff00u)==0xb60b0000u) {
        probe_minimum((u8)word,now);
    } else if ((word&0xfffffffeu)==0xb60c0000u) {
        preload=word&1;
        printf("[FADE] preload enabled=%d\r\n",preload);
    } else if (word==0xb6300000u || word==0xb6300001u) {
        u8 args[4]={0,254,0,0};
        if (!(word&1)) {args[0]=250;args[1]=0;}
        printf("[LEVEL] mode accepted=%d\r\n",bg_color_cmd(word&1?6:10,args,4));
    } else if (pending || transmitting || expect_dp) {
        printf("[SWS] busy, retry later\r\n");
    } else if ((word & 0xfffffffcu) == 0xb6010000u ||
               (word & 0xfffffffcu) == 0xb6100000u) {
        automatic = 0; /* manual pin selection takes priority until reboot */
        configure(word & 3);
        if (word & 0x10000) request(1,network,now);
    } else if (product && (word == 0xb6280000u || word == 0xb6020000u)) {
        want_query = 0;
        request((u8)(word >> 16),word == 0xb6020000u ? network : 0,now);
    } else if (product && (word & 0xffffff00u) == 0xb6290000u && (word & 0xff)) {
        want_query = 0;
        request(0x28,(u8)word,now);
    } else {
        printf("[SWS] rejected, check command and product response\r\n");
    }
}
