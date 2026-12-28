#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#define HOST_TEST
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
static u32 ticks, reg_clk_en0, speed, selected, sent;
static bool busy, parity;
enum {GPIO_PB1=1, GPIO_PB7=7, GPIO_PC2=12, GPIO_PC3=13, AS_GPIO=0,
      UART_TX_PC2=12, UART_TX_PB1=1, UART_RX_PC3=13, UART_RX_PB7=7,
      FLD_DMA_CHN_UART_RX=1, FLD_DMA_CHN_UART_TX=2, FLD_CLK0_UART_EN=1};
#define CLOCK_16M_SYS_TIMER_CLK_1MS 16000u
#define clock_time() ticks
#define clock_time_exceed(t,u) ((u32)(ticks-(t)) > (u)*16u)
#define drv_disable_irq() 0
#define drv_restore_irq(x) ((void)(x))
#define gpio_set_output_en(x,v) ((void)(x))
#define gpio_set_func(x,v) ((void)(x))
#define dma_chn_irq_status_clr(x) ((void)(x))
#define uart_is_parity_error() parity
#define drv_uart_exceptionProcess() (parity=false)
#define uart_tx_is_busy() busy
static void drv_uart_pin_set(int t,int r) { selected=t; assert((t==1 && r==7)||(t==12 && r==13)); }
static void drv_uart_init(u32 b,u8 *p,u16 n,void (*cb)(void)) {speed=b;assert(p && n==320 && cb);}
static u8 uart_dma_send(u8 *p) {
    assert(p[0]==24 || p[0]==17 || p[0]==14 || p[0]==9 || p[0]==10);
    assert(p[9]==4 || p[9]==1 || p[9]==2 || p[9]==0x28);
    assert(!p[1] && !p[2] && !p[3]);
    sent++;
    return 1;
}
#include "../src/log.c"
static int emit(const char *fmt,...) {
    char line[256]; va_list args;
    va_start(args,fmt);
    int n=vsnprintf(line,sizeof line,fmt,args);
    va_end(args);
    assert(n>=0 && n<256);
    for(int i=0;i<n;i++)drv_putchar(line[i]);
    return n;
}
#define printf emit
#include "../src/mcu.c"
#undef printf
static void step(u32 ms,u32 cmd) {
    ticks+=ms*16000;bg_sws_command=cmd;mcu_poll(1);bg_log_poll();
}
static void feed(u8 *p,u16 n) {
    rx_dma[0]=n;
    memcpy((void *)(rx_dma+1),p,n);rx_irq();
}
static void echo_level(u8 id) {
    u8 frame[64];
    assert(expect_dp==id && pending==4 && tx[12]==id);
    feed(frame,tuya_encode(frame,0x5555,5,tx+12,tx[0]-9));
    step(60,0);
    assert(!expect_dp && (!pending || tx[12]==1));
}

static void finish_fade(u8 id,u8 up) {
    u8 before=bg_level;
    int writes=0;
    for(int i=0;i<32 && (motion.active || expect_dp);i++){
        step(40,0);
        if (!expect_dp) continue;
        if (expect_dp==1) {
            assert(tx[16]==up && bg_level==1);
            echo_level(1);
        } else {
            assert(expect_dp==id);
            echo_level(id);
            assert(up ? bg_level>=before : bg_level<=before);
            before=bg_level;writes++;
        }
    }
    assert(!motion.active && !pending && !expect_dp && bg_onoff==up && writes>=3);
}
static void minimum_cycle(u8 id)
{
    u8 b=active_mode,start=bg_level;
    step(220,0);
    assert(!motion.active && start>1);
    step(220,0xb60b0001);
    assert(!probe && !expect_dp);
    assert(bg_level_cmd(4,(const u8[]){1,0,0},3));step(220,0);echo_level(id);
    assert(bg_level==1);
    bg_fade_ds=30;
    assert(bg_power(0) && !motion.duration && !bg_remaining);
    step(25,0);assert(expect_dp==1 && tx[16]==0);echo_level(1);step(25,0);
    assert(!motion.active && bg_onoff==0);
    assert(bg_power(1));step(100,0);
    assert(priming && expect_dp==id && !bg_onoff);
    if (id==61) assert(!memcmp(tx+16,hsv,9));
    if (id==3) step(351,0); /* missing preload ACK must not block ON */
    else {echo_level(id);step(25,0);}
    assert(!priming && expect_dp==1 && tx[16]==1);echo_level(1);step(25,0);
    assert(!motion.active && bg_level==1 && bg_onoff==1);
    step(200,0xb60b0001);
    assert(probe==1 && expect_dp==id && tuya_u16(tx+(id==3?18:25))==1);
    echo_level(id);assert(bg_level==1 && floor_dp[b]==1 && floor_dp[1-b]==10);
    step(200,0xb60b0005);step(351,0);
    assert(!probe && !expect_dp && floor_dp[b]==1);
    step(200,0xb60b000a);echo_level(id);
    assert(floor_dp[b]==10);
    step(200,0xb60c0000);
    assert(bg_power(0));step(80,0);echo_level(1);step(80,0);
    assert(bg_power(1));step(80,0);assert(expect_dp==1 && !priming);
    echo_level(1);step(80,0);step(100,0xb60c0001);
    assert(bg_level_cmd(4,(u8[]){start,0,0},3));step(220,0);echo_level(id);
    assert(bg_level==start && preload);
    assert(ramp_time(2,1,3000)==80 && ramp_time(254,1,3000)==3000);
    bg_fade_ds=5;
}
static void fade_cycle(u8 id) {
    minimum_cycle(id);
    u8 start=bg_level, b=active_mode;
    assert(bg_power(0));finish_fade(id,0);
    assert(bg_level==1 && resume_level[b]==start);
    assert(bg_power(1));finish_fade(id,1);
    assert(bg_level==start && !resume_level[b]);
    assert(bg_power(2));step(100,0);step(100,0);
    assert(expect_dp==id);
    step(351,0);assert(fade_retry && expect_dp==id);echo_level(id);
    assert(bg_power(2));finish_fade(id,1);
    assert(bg_level==start);
}
static void test_levels(void) {
    const u8 half[]={127,0,0}, ct[]={250,0,0,0}, red[]={0,254,0,0};
    const u8 full[]={254,10,0}, down[]={1,50}, up[]={0,20,0,0}, zero[]={0,0,0};
    for(int i=1;i<=254;i++)assert(to_level(to_dp(i))==i);
    assert(!bg_color_cmd(6,red,2));
    assert(!bg_level_cmd(1,down,2));
    /* Reboot with no mode report, followed by confirmed OFF. */
    bg_onoff=0;
    assert(bg_level_cmd(4,half,3));
    step(300,0);echo_level(1);assert(bg_onoff==1);
    step(140,0);echo_level(2);
    step(140,0);echo_level(4);
    step(140,0);echo_level(3);
    assert(bg_level==127 && active_mode==WHITE && bg_mired==250);
    active_mode=bank[WHITE]=255;bg_mired=0xffff;bg_onoff=0;refresh_level();
    assert(!bg_level_cmd(1,down,1) && !bg_level_cmd(8,down,2));
    step(300,0xb6300000);step(1,0);echo_level(1);assert(bg_onoff==1);step(140,0);echo_level(2);
    step(140,0);echo_level(4);
    step(140,0);echo_level(3);
    assert(bg_mired==250 && bg_level==64 && bg_color_mode==2);
    /* Bound brightness, 255 from a legacy sender must become 254 / DP3=1000. */
    const u8 legacy[]={255,0,0};
    assert(bg_level_cmd(4,legacy,3));step(140,0);
    assert(tx[12]==3 && tuya_u16(tx+18)==1000);echo_level(3);
    assert(bg_level==254 && bank[WHITE]==254);
    assert(bg_level_cmd(0,legacy,3));step(140,0);assert(!motion.active && !pending);
    /* Hold, release while a DP is in flight, step with limits, timed absolute. */
    const u8 warmer[]={1,50,0,0,0,0,0},cooler[]={3,50,0,0,0,0,0,0,0};
    const u8 stop[]={0,0,0,0,0,0,0};
    const u8 limited[]={1,255,0,0,0,153,0,44,1,1,1};
    const u8 to280[]={24,1,4,0,0,0};
    assert(!bg_color_cmd(0x4b,warmer,6) && !bg_color_cmd(0x4c,cooler,8));
    assert(bg_color_cmd(0x4b,warmer,7));step(2,0);step(200,0);
    assert(expect_dp==4 && bg_color_cmd(0x47,NULL,0));echo_level(4);
    assert(bg_mired==260 && !motion.active);
    assert(bg_color_cmd(0x4c,cooler,9));step(140,0);echo_level(4);
    assert(bg_mired==210);
    assert(bg_color_cmd(0x4c,limited,11));step(140,0);echo_level(4);
    assert(bg_mired==300);
    assert(bg_color_cmd(10,to280,6));step(140,0);step(200,0);echo_level(4);
    assert(bg_mired==290);step(140,0);echo_level(4);
    assert(bg_mired==280 && bg_level==254);
    assert(bg_color_cmd(0x4b,warmer,7));step(140,0);step(200,0);echo_level(4);
    assert(bg_color_cmd(0x4b,stop,7));step(200,0);
    assert(!motion.active && !pending && bg_mired==290);
    assert(bg_color_cmd(10,ct,4));step(5,0);echo_level(4);step(140,0);
    assert(bg_mired==250 && !pending && !motion.active);
    assert(bg_level_cmd(4,half,3));step(140,0);
    assert(bg_level==254);echo_level(3);assert(bg_level==127);
    assert(bg_color_cmd(6,red,4));step(140,0);echo_level(2);
    step(140,0);
    const u8 immediate[]={64,0,0};
    assert(bg_level_cmd(4,immediate,3)); /* second ZCL packet during first HSV write */
    echo_level(61);
    assert(bg_level==64 && bg_color_mode==0 && bg_hue==0 && bg_sat==254);
    u8 old[9];memcpy(old,hsv,9);
    fade_cycle(61);assert(!memcmp(hsv,old,9));
    assert(bg_level_cmd(0,full,3)); step(140,0);
    for(int i=0;i<5;i++){step(i?140:200,0);echo_level(61);assert(!memcmp(hsv,old,9));}
    assert(bg_level==254 && !bg_remaining && !motion.active);
    assert(bg_level_cmd(5,down,2)); step(140,0);step(200,0);echo_level(61);
    assert(bg_level==244 && bg_level_cmd(7,NULL,0));
    u32 count=sent;step(1000,0); assert(sent==count && !bg_remaining);
    assert(bg_level_cmd(2,up,4)); step(1,0);echo_level(61);assert(bg_level==254);
    assert(bg_color_cmd(10,ct,4));step(140,0);echo_level(2);
    step(140,0);echo_level(3);assert(bg_level==127 && bank[1]==254);
    assert(bg_level_cmd(1,down,2));step(140,0);step(200,0);echo_level(3);
    assert(bg_level_cmd(3,NULL,0) && bg_level==117);
    assert(bg_level_cmd(6,up,4)); step(140,0);
    assert(expect_dp==3 && !bg_switch(1)); step(1600,0);
    assert(!expect_dp && !motion.active && bg_level==117);
    fade_cycle(3);
    /* Lost DP1 OFF: retry once, then honour an immediate ON instead of
     * replaying the old request after its acknowledgement. */
    assert(bg_level_cmd(4,zero,3));
    step(100,0);step(510,0);echo_level(3);
    step(40,0);assert(expect_dp==1 && tx[16]==0);
    step(351,0);assert(fade_retry && expect_dp==1 && tx[16]==0);
    assert(bg_power(1));
    echo_level(1);finish_fade(3,1);assert(bg_level==117);
    /* Reverse while an unacknowledged dim command is in flight. */
    assert(bg_power(0));step(100,0);step(100,0);
    assert(expect_dp==3 && bg_power(1));
    u32 before_timeout=sent;
    step(1600,0);assert(sent==before_timeout && !expect_dp);
    step(100,0);step(510,0);
    assert(expect_dp==3 && tuya_u16(tx+18)==to_dp(117));echo_level(3);step(40,0);
    assert(!motion.active && bg_onoff==1 && bg_level==117);
    bg_fade_ds=0;
    assert(bg_level_cmd(4,zero,3));step(210,0);
    assert(pending==4 && tx[12]==1 && tx[16]==0);
    step(4200,0);
    assert(bg_color_cmd(6,red,4));step(210,0);
    assert(bg_switch(0) && delayed_off);echo_level(2);
    assert(!delayed_off && tx[12]==1 && tx[16]==0);
    step(4200,0);
}
int main(void) {
    ticks=UINT32_MAX-40000;
    bg_log_init();mcu_init();
    step(1,0xb6280000);step(1,0xb6040000);
    assert(sent==0);
    step(1,0xb6010000);
    const u8 q[]={0x55,0xaa,2,0,1,1,0,0,3};
    assert(sent==1 && !memcmp(tx+4,q,9));
    step(10,0xb6010002); assert(sent==1);
    step(1500,0); assert(bg_sws_result==0xe3010001);
    step(1,0xb6010003); assert(selected==12 && speed==115200);
    u8 f[256],data[246]="{\"p\":\"gt5al3bl\"}";
    u16 n=tuya_encode(f,2,1,data,strlen((char*)data));
    f[n-1]^=1;feed(f,n);step(4,0);assert(!product && !frames);
    f[n-1]^=1;feed(f,6);step(1,0);feed(f+6,n-6);step(1,0);
    assert(product && frames==1 && bg_sws_result==0x02010002);
    step(1,0xb6280000); assert(sent==3 && tx[9]==0x28);
    step(4,0);step(1500,0xb6020000); assert(sent==4 && tx[12]==1);
    busy=true;step(105,0);busy=false;assert(bg_sws_result==0xe2000000);
    feed(f,5); step(1,0);step(110,0);assert(!rx.used);
    rx_dma[0]=0xffffffffu;rx_irq();parity=true;feed(f,n);
    for(int i=0;i<6;i++)feed(f,255);
    step(1,0);assert(faults>=3 && head==tail);
    assert(!tuya_encode(f,1,1,data,247));
    memset(data,0xff,sizeof data);
    for(int i=0;i<10000;i++){
        n=tuya_encode(f,i,6,data,sizeof data);
        feed(f,n);
        while(head!=tail)step(1,0);
    }
    assert(frames==10001 && sent==4 && dropped && bg_sws_mailbox.len==255);
    for(int i=0;i<100;i++){bg_sws_mailbox.len=0;step(1,0);assert(bg_sws_mailbox.len<=253);}
    assert(sws_log.tail==sws_log.head);
    step(1,0xb6100000); assert(selected==1 && speed==9600 && sent==4);
    mcu_init();
    step(801,0); assert(sent==5 && pending==1);
    const u8 pid[]="{\"p\":\"gt5al3bl\"}";
    feed(f,tuya_encode(f,pending_seq,1,pid,sizeof(pid)-1)); step(80,0);
    step(2000,0); assert(sent==6 && pending==2 && tx[12]==1);
    feed(f,tuya_encode(f,pending_seq,2,NULL,0)); step(30,0);
    step(2000,0); assert(sent==7 && pending==0x28 && tx[0]==10 && tx[12]==1);
    feed(f,tuya_encode(f,pending_seq,0x28,NULL,0)); step(25,0);
    assert(got_ack && !got_report && !pending);
    step(4000,0); assert(!watching && !got_report && sent==7);
    step(1,0x00290003); assert(sent==7 && bg_sws_command);
    step(1,0xb6290003); assert(sent==8 && tx[12]==3 && query_id==3);
    const u8 dp[]={3,2,0,4,0,0,1,0};
    feed(f,tuya_encode(f,90,6,dp,sizeof(dp))); step(15,0);
    assert(got_report && !got_ack);
    feed(f,tuya_encode(f,pending_seq,0x28,NULL,0)); step(15,0);
    assert(got_ack && got_report);
    step(4010,0xb6280000); assert(tx[0]==9 && query_id==0);
    step(4010,0); assert(!pending && !watching);
    mcu_poll(0); assert(pending==2 && tx[12]==0);
    mcu_init();
    for(int i=0;i<8;i++)step(2100,0);
    assert(attempts==3 && sent==13);
    assert(!bg_switch(1));
    feed(f,tuya_encode(f,101,1,pid,sizeof(pid)-1));step(10,0);
    assert(pending==2); feed(f,tuya_encode(f,pending_seq,2,NULL,0));step(25,0);
    assert(target_ok && bg_onoff==255 && !bg_switch(2));
    step(10,0xb604a500);
    const u8 off[]={1,1,0,1,0};
    assert(tx[0]==14 && tx[9]==4 && !memcmp(tx+12,off,5) && !bg_switch(1));
    feed(f,tuya_encode(f,pending_seq,4,NULL,0));step(30,0);
    assert(!pending && bg_onoff==255 && !bg_switch(2));
    const u8 invalid[]={1,1,0,1,2};
    feed(f,tuya_encode(f,99,6,invalid,5));step(30,0); assert(bg_onoff==255);
    feed(f,tuya_encode(f,100,5,off,5));step(30,0);
    assert(bg_onoff==0 && !waiting_state && bg_switch(2) && tx[16]==1);
    step(4100,0);assert(bg_onoff==0 && !bg_switch(2));
    const u8 on[]={1,1,0,1,1};
    feed(f,tuya_encode(f,101,6,on,5));step(30,0);
    assert(bg_onoff==1 && bg_switch(2) && tx[16]==0);
    /* Replay both frames of the observed OFF response with independent sequence IDs. */
    const u16 off_seq=pending_seq;
    feed(f,tuya_encode(f,70,5,on,5));step(8,0);
    assert(pending==4 && waiting_state);
    feed(f,tuya_encode(f,71,5,invalid,5));step(8,0);
    assert(pending==4 && waiting_state);
    u8 pair[]={0x55,0xaa,2,0,0x4d,5,0,5,1,1,0,1,0,0x5b,
               0x55,0xaa,2,0,0x4e,5,0,5,1,1,0,1,0,0x5c};
    feed(pair,sizeof(pair));step(40,0);
    assert(bg_onoff==0 && !pending && !waiting_state && bg_sws_result==(0x03040000u|off_seq));
    assert(bg_switch(1));
    feed(f,tuya_encode(f,0x4e,5,off,5));step(5,0);
    assert(pending==4 && waiting_state);
    feed(f,tuya_encode(f,0x4f,5,on,5));step(51,0);
    assert(!pending && bg_onoff==1 && !waiting_state);
    u32 done=bg_sws_result;
    step(4100,0); assert(done==bg_sws_result);
    test_levels();
    const u8 chip[]={3}, grb[]={2}, rgb[]={0}, count[]={60,0}, max[]={232,3};
    assert(bg_strip_write(0xf103,(u8[]){9,0},1)==0x87);
    assert(bg_strip_write(0xf103,(u8[]){233,3},1)==0x87);
    assert(bg_strip_write(0xf102,(u8[]){10},1)==0x87);
    assert(bg_strip_write(0xf101,(u8[]){18},1)==0x87);
    assert(!bg_strip_write(0xf103,count,0) && !strip_mask);
    assert(!bg_strip_write(0xf103,count,1));
    assert(!bg_strip_write(0xf101,rgb,1));
    assert(!bg_strip_write(0xf101,grb,1));
    assert(!bg_strip_write(0xf102,chip,1));
    step(300,0);assert(tx[13]==4 && tx[16]==3 && bg_chip==255);
    echo_level(102);assert(bg_chip==3);
    step(140,0);assert(tx[13]==4 && tx[16]==2);
    echo_level(101);assert(bg_order==2);
    step(140,0);assert(tx[13]==2 && !memcmp(tx+16,(u8[]){0,0,0,60},4));
    echo_level(53);assert(bg_pixels==60 && !strip_mask);
    assert(!bg_strip_write(0xf103,max,1));step(140,0);
    assert(tuya_u16(tx+18)==1000);echo_level(53);assert(bg_pixels==1000);
    assert(!bg_strip_write(0xf101,rgb,1));step(140,0);
    step(1600,0);assert(!expect_dp && bg_order==255);
    assert(!bg_strip_write(0xf101,rgb,1));step(140,0);
    echo_level(101);assert(bg_order==0);
    const u8 other[]="{\"p\":\"other\"}";
    feed(f,tuya_encode(f,102,1,other,sizeof(other)-1));step(10,0);
    assert(!target_ok && !bg_switch(0));
    printf("UART + SWS OK: %u valid frames, bounded overflow, DMA timeout, timer wrap and reader recovery\n",frames);
}
