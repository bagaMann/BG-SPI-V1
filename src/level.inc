/* Included by mcu.c: a single, replaceable motion and one outstanding UART
 * transaction. Active levels come only from the decoder. No event allocation. */
#define WHITE 0
#define COLOUR 1
static u8 delayed_off;
#define LEVEL_MS 200u
u8 bg_level = 255, bg_hue = 255, bg_sat = 255, bg_color_mode = 255;
u16 bg_remaining, bg_mired = 0xffff;
static u8 active_mode=255, bank[2]={255,255}, hsv[11], have_hsv;
static u8 expect_dp, expect_len, expected[11];
static u32 sent_at;
static struct {
    u8 active, bank, power, setup, initial, target, started, off;
    u16 hue, sat, ct;
    u32 start, duration;
} motion;

static void halt_level(void)
{
    motion.active = 0;
    bg_remaining = 0;
}

static void refresh_level(void)
{
    bg_level = active_mode<2 ? bank[active_mode] : 255;
    bg_color_mode = active_mode==WHITE ? 2 : active_mode==COLOUR ? 0 : 255;
}
static u8 to_level(u16 v) { return 1+((u32)(v-10)*253+495)/990; }
static u16 to_dp(u8 v) { return 10+((u32)(v-1)*990+126)/253; }
static u16 le16(const u8 *p) {return p[0] | ((u16)p[1]<<8);}
static void be16(u8 *p,u16 v) {p[0]=v>>8;p[1]=v;}
static void level_feedback(u8 cmd,u8 id,u8 type,const u8 *p,u16 len)
{
    u16 v;
    if (id==2 && type==4 && len==1 && p[0]<=3) {
        active_mode=p[0];
        if (motion.active && motion.bank!=active_mode && !motion.setup) halt_level();
    } else if ((id==3 || id==4) && type==2 && len==4 && !p[0] && !p[1]) {
        v=tuya_u16(p+2);
        if (v>1000 || (id==3 && v<10)) return;
        if (id==3) bank[WHITE]=to_level(v);
        else bg_mired=370-((u32)v*217+500)/1000;
    } else if (id==61 && !type && len==11 && !p[0] && p[1]==1 && !p[4]) {
        u16 h=tuya_u16(p+5),s=tuya_u16(p+7);
        v=tuya_u16(p+9);
        if (h>360 || s>1000 || v<10 || v>1000) return;
        memcpy(hsv,p,11); have_hsv=1;
        bg_hue=((u32)h*254+180)/360;
        bg_sat=((u32)s*254+500)/1000;
        bank[COLOUR]=to_level(v);
    } else if (!(id==1 && type==1 && len==1 && p[0]<=1)) return;
    refresh_level();
    if (id!=1) printf("[LEVEL] mode=%d level=%d white=%d colour=%d\r\n",active_mode,bg_level,bank[0],bank[1]);
    if (expect_dp==id && len==expect_len && !memcmp(expected,p,len)) {
        printf("[LEVEL] confirmed dp=%d via=%02x\r\n",id,cmd);
        expect_dp=0;
        if (pending==4) pending=0;
        bg_sws_result=0x03040000u|pending_seq;
    }
}

static void plan(u8 b,u8 from,u8 target,u32 ms,u8 power)
{
    motion.bank=b;motion.initial=from;motion.target=target;
    motion.duration=from==255 ? 0 : ms;
    motion.started=motion.setup=motion.off=0;
    motion.power=power; motion.active=1;
    bg_remaining=(motion.duration+99)/100;
    want_query=0;
}

/* Mode selection is explicit. Never infer a colour from a scene or music. */
bool bg_color_cmd(u8 cmd,const u8 *p,u16 len)
{
    if (!target_ok || delayed_off || (len!=4 && len!=6) || (cmd!=6 && cmd!=10)) return false;
    u8 b=cmd==10 ? WHITE : COLOUR;
    u16 ct=le16(p);
    if ((b==WHITE && (ct<153 || ct>370)) || (b==COLOUR && (p[0]>254 || p[1]>254))) return false;
    u8 level=bank[b]==255 ? 64 : bank[b];
    plan(b,level,level,0,1);
    motion.setup=1;
    motion.ct=ct;
    motion.hue=((u32)p[0]*360+127)/254;
    motion.sat=((u32)p[1]*1000+127)/254;
    return true;
}

bool bg_level_cmd(u8 cmd,const u8 *p,u16 len)
{
    if (cmd>7) return false;
    const u8 sizes[]={3,2,4,0};
    u8 op=cmd&3,with=cmd&4,n=sizes[op];
    if (len!=n && len!=n+2) return false;
    if (op==3) {halt_level();return true;}
    if (!target_ok || delayed_off) return false;
    if (!with && bg_onoff==0 && !(len==n+2 && (p[n]&p[n+1]&1))) return true;
    if (op==0 && !p[0] && with && (!le16(p+1) || active_mode>1 || bg_level==255)) return bg_switch(0);
    u8 b=motion.active && motion.setup ? motion.bank : active_mode;
    if (b>1 || (b==COLOUR && !have_hsv && expect_dp!=61 && !(motion.active && motion.setup))) {
        printf("[LEVEL] select white or colour first\r\n"); return false;
    }
    u8 from=bank[b];
    if (op && (from==255 || p[0]>1)) return false;
    int dst=0;
    u32 ms=0;
    if (op==1) {
        if (!p[1]) return false;
        dst=p[0] ? (with?0:1) : 254;
        u8 rate=p[1]==255 ? 50 : p[1];
        ms=(u32)(p[0] ? from-dst : dst-from)*1000/rate;
    } else {
        if (!op && p[0]==255) return false;
        dst=op ? (int)from+(p[0] ? -(int)p[1] : p[1]) : p[0];
        if (dst<0) dst=0;
        if (dst>254) dst=254;
        u16 ds=le16(p+n-2);
        ms=ds==0xffff ? 0 : (u32)ds*100;
    }
    if (motion.active && motion.setup && dst>0) {
        motion.target=dst;motion.duration=from==255?0:ms;
        return true;
    }
    plan(b,from,dst?dst:1,ms,with && dst);
    motion.off=with && !dst;
    return true;
}

static void level_write(u8 id,u8 type,const u8 *value,u8 len,u32 now)
{
    u8 data[15]={id,type,0,len};
    memcpy(data+4,value,len);
    if (!start_frame(4,data,4+len,now)) {halt_level();return;}
    expect_dp=id;expect_len=len;sent_at=now;
    memcpy(expected,value,len);
    printf("[LEVEL] send dp=%d seq=%04x\r\n",id,pending_seq);
}

static void level_poll(u32 now)
{
    if (expect_dp && now-sent_at>=1500) {
        printf("[LEVEL] no matching dp=%d\r\n",expect_dp);
        expect_dp=0;halt_level();
        bg_sws_result=0xe3040000u|pending_seq;
    }
    if (delayed_off && !transmitting && !pending && !expect_dp) {
        delayed_off=0;
        bg_switch(0);
        return;
    }
    if (!motion.active || !target_ok || pending || transmitting || expect_dp || now-tx_start<LEVEL_MS) return;
    u8 b=motion.bank,one=1;
    if (motion.power && bg_onoff!=1) {
        motion.power=0;level_write(1,1,&one,1,now);return;
    }
    if (motion.setup && active_mode!=b) {
        level_write(2,4,&b,1,now);return;
    }
    if (active_mode!=b) {halt_level();return;}
    u8 buf[11]={0};
    if (motion.setup && b==WHITE && bg_mired!=motion.ct) {
        be16(buf+2,((u32)(370-motion.ct)*1000+108)/217);
        level_write(4,2,buf,4,now);return;
    }
    if (!motion.started) {motion.start=now;motion.started=1;}
    u32 elapsed=now-motion.start;
    u8 end=elapsed>=motion.duration, v=motion.target;
    if (!end) {
        int diff=(int)motion.target-motion.initial;
        u32 delta=(elapsed*(u32)(diff<0?-diff:diff)+motion.duration/2)/motion.duration;
        v=diff<0 ? motion.initial-delta : motion.initial+delta;
        bg_remaining=(motion.duration-elapsed+99)/100;
        if (v==bank[b] && !motion.setup) return;
    }
    if (end && motion.off && (bank[b]==1 || !motion.duration)) {
        halt_level();bg_switch(0);return;
    }
    if (end && !motion.setup && v==bank[b]) {halt_level();return;}
    if (b==WHITE) {
        be16(buf+2,to_dp(v));level_write(3,2,buf,4,now);
    } else {
        if (motion.setup) {
            buf[1]=1;buf[2]=1;buf[3]=0x14;
            be16(buf+5,motion.hue);be16(buf+7,motion.sat);
        } else if (have_hsv) memcpy(buf,hsv,11);
        else {halt_level();return;}
        be16(buf+9,to_dp(v));level_write(61,0,buf,11,now);
    }
    motion.setup=0;
    if (end && !motion.off) halt_level();
}
