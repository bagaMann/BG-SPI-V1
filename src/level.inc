/* Included by mcu.c: a single, replaceable motion and one outstanding UART
 * transaction. Active levels come only from the decoder. No event allocation. */
#define WHITE 0
#define COLOUR 1
static u8 delayed_off;
/* ZCL OnOffTransitionTime, tenths of a second. Only RAM, no flash writes. */
u16 bg_fade_ds=5;
#define FADE_TICK 80u
static u8 resume_level[2],fade_retry,fade_inflight;
static u32 fade_time(void) {return bg_fade_ds==0xffff ? 0 : (u32)bg_fade_ds*100u;}
#define LEVEL_MS 200u
u8 bg_level = 255, bg_hue = 255, bg_sat = 255, bg_color_mode = 255;
u16 bg_remaining, bg_mired = 0xffff;
static u8 active_mode=255, bank[2]={255,255}, hsv[11], have_hsv;
static u8 expect_dp, expect_len, expected[11];
static u32 sent_at;
/* Experimental per-mode minimum, only changed by an echoed SWS probe.
 * Never infer a new floor from an unsolicited report. */
static u8 floor_dp[2]={10,10}, probe, priming, preload=1;
static u16 raw_level(u8 b,u8 v);
static struct {
    u8 active, bank, power, setup, initial, target, started, off;
    u16 hue, sat, ct, ct_from;
    u8 ct_started, restore_white, fade, reassert, prepared;
    u32 ct_start, ct_ms;
    u32 start, duration;
} motion;

static void halt_level(void)
{
    motion.active = motion.fade = fade_retry = fade_inflight = 0;
    bg_remaining = 0;
}

static void refresh_level(void)
{
    bg_level = active_mode<2 ? bank[active_mode] : 255;
    bg_color_mode = active_mode==WHITE ? 2 : active_mode==COLOUR ? 0 : 255;
}
static u8 to_level(u16 v) { return v<=10 ? 1 : 1+((u32)(v-10)*253+495)/990; }
static u16 to_dp(u8 v) { return 10+((u32)(v-1)*990+126)/253; }
static u16 raw_level(u8 b,u8 v) {return v==1 ? floor_dp[b] : to_dp(v);}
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
        if (v>1000 || (id==3 && !v)) return;
        if (id==3) bank[WHITE]=to_level(v);
        else bg_mired=370-((u32)v*217+500)/1000;
    } else if (id==61 && !type && len==11 && !p[0] && p[1]==1 && !p[4]) {
        u16 h=tuya_u16(p+5),s=tuya_u16(p+7);
        v=tuya_u16(p+9);
        if (h>360 || s>1000 || !v || v>1000) return;
        memcpy(hsv,p,11); have_hsv=1;
        bg_hue=((u32)h*254+180)/360;
        bg_sat=((u32)s*254+500)/1000;
        bank[COLOUR]=to_level(v);
    } else if (id==53 || id==101 || id==102) {
        if (type!=(id==53 ? 2 : 4)) return;
        strip_feedback(id,type,p,len);
    } else if (!(id==1 && type==1 && len==1 && p[0]<=1)) return;
    refresh_level();
    if (id!=1) printf("[LEVEL] mode=%d level=%d white=%d colour=%d\r\n",active_mode,bg_level,bank[0],bank[1]);
    if (expect_dp==id && len==expect_len && !memcmp(expected,p,len)) {
        if (probe) {
            floor_dp[id==61]=probe;
            printf("[MIN] confirmed dp=%d raw=%d (RAM)\r\n",id,probe);
            probe=0;
        }
        if (priming) printf("[FADE] preload confirmed dp=%d\r\n",id);
        priming=0;
        fade_retry=fade_inflight=0;
        printf("[LEVEL] confirmed dp=%d via=%02x\r\n",id,cmd);
        expect_dp=0;
        if (pending==4) pending=0;
        bg_sws_result=0x03040000u|pending_seq;
    }
}

static void plan(u8 b,u8 from,u8 target,u32 ms,u8 power)
{
    motion.prepared=0;
    motion.reassert=motion.fade=fade_retry=fade_inflight=0;
    motion.bank=b;motion.initial=from;motion.target=target;
    motion.ct_started=motion.restore_white=0;
    motion.ct_ms=0;
    motion.duration=from==255 ? 0 : ms;
    motion.started=motion.setup=motion.off=0;
    motion.power=power; motion.active=1;
    bg_remaining=(motion.duration+99)/100;
    want_query=0;
}

/* Limit low-end dwell to one UART tick per available ZCL step.
 * Keep the configured duration for ordinary brightness ranges. */
static u32 ramp_time(u8 from,u8 to,u32 ms)
{
    u32 cap=(from>to ? from-to : to-from)*FADE_TICK;
    return ms<cap ? ms : cap;
}

/* The AT32 stores its last DP3/DP61 level. Fade down before DP1 off
 * so the next DP1 on starts near black, then restore the original target.
 * A new command replaces the ramp, never queue a stale OFF behind an ON. */
static bool power_transition(u8 command,u32 ms)
{
    u8 b=active_mode;
    if (!target_ok || command>2 || delayed_off) return false;
    if (b>1 || bank[b]==255 || (b==COLOUR && !have_hsv) ||
        (bg_onoff>1 && !motion.fade) || waiting_state || uncertain)
        return bg_switch(command);
    u8 goal=motion.fade ? !motion.off : bg_onoff;
    u8 on=command==2 ? !goal : command;
    if (motion.fade && goal==on) return true;
    if (!ms && !resume_level[b] && !motion.fade) return bg_switch(command);
    if (!motion.fade && !motion.active && !expect_dp && bg_onoff==on && !resume_level[b])
        return bg_switch(command);
    if (!on && !resume_level[b]) resume_level[b]=bank[b];
    if (on && !resume_level[b] && !bg_onoff && bank[b]>1) {
        /* No preceding fade-down (e.g. power cycle): avoid an artificial dip. */
        return bg_switch(1);
    }
    u8 target=on ? (resume_level[b] ? resume_level[b] : bank[b]) : 1;
    ms=ramp_time(bank[b],target,ms);
    plan(b,bank[b],target,ms,on);
    motion.fade=1;
    motion.off=!on;
    printf("[FADE] on=%d mode=%d from=%d to=%d ms=%d\r\n",on,b,bank[b],target,ms);
    return true;
}
bool bg_power(u8 command) {return power_transition(command,fade_time());}

/* ZCL step/move limits are in mireds. Zero requests the physical limit. */
static u16 bounded_ct(int value,u16 lo,u16 hi)
{
    return value<lo ? lo : value>hi ? hi : (u16)value;
}

static void stop_ct(void)
{
    if (motion.active && motion.setup && motion.bank==WHITE) halt_level();
}

bool bg_color_cmd(u8 cmd,const u8 *p,u16 len)
{
    if (cmd==0x47) {
        if (len!=0 && len!=2) return false;
        stop_ct();
        return true;
    }
    if (cmd!=6 && cmd!=10 && cmd!=0x4b && cmd!=0x4c) return false;
    u8 size=cmd==0x4b ? 7 : cmd==0x4c ? 9 : 4;
    if (len!=size && len!=size+2) return false;
    if (cmd==0x4b && !p[0]) {stop_ct();return true;}
    if (!target_ok || delayed_off) return false;
    u8 b=cmd==6 ? COLOUR : WHITE;
    u16 from=bg_mired==0xffff ? 250 : bg_mired;
    u16 ct=from, ds=0;
    u32 ms=0;
    if (cmd==6) {
        if (p[0]==255 || p[1]==255) return false;
    } else if (cmd==10) {
        ct=bounded_ct(le16(p),153,370);
        ds=le16(p+2);
    } else {
        u16 amount=le16(p+1);
        if ((p[0]!=1 && p[0]!=3) || !amount) return false;
        u16 lo=le16(p+size-4), hi=le16(p+size-2);
        if (lo<153) lo=153;
        if (!hi || hi>370) hi=370;
        if (lo>hi) return false;
        if (cmd==0x4b) {
            ct=p[0]==1 ? hi : lo;
            if ((p[0]==1 && from>hi) || (p[0]==3 && from<lo)) return false;
            u16 distance=ct>from ? ct-from : from-ct;
            ms=((u32)distance*1000+amount-1)/amount;
        } else {
            ct=bounded_ct((int)from+(p[0]==1 ? (int)amount : -(int)amount),lo,hi);
            ds=le16(p+3);
        }
    }
    if (ds && ds!=0xffff && ct!=from) ms=(u32)ds*100;
    u8 level=resume_level[b] ? resume_level[b] : (bank[b]==255 ? 64 : bank[b]);
    u32 wake=(resume_level[b] && bg_onoff==0 && !ms) ? ramp_time(1,level,fade_time()) : 0;
    resume_level[b]=0;
    plan(b,wake ? 1 : level,level,wake,1);
    motion.setup=1;
    motion.restore_white=active_mode!=WHITE || bank[WHITE]==255;
    motion.ct=ct;
    motion.ct_from=from;
    motion.ct_ms=ms;
    if (b==WHITE) {
        printf("[CT] cmd=%02x from=%d target=%d ms=%d\r\n",cmd,from,ct,ms);
    } else {
        motion.hue=((u32)p[0]*360+127)/254;
        motion.sat=((u32)p[1]*1000+127)/254;
    }
    return true;
}

bool bg_level_cmd(u8 cmd,const u8 *p,u16 len)
{
    if (cmd>7) return false;
    const u8 sizes[]={3,2,4,0};
    u8 op=cmd&3,with=cmd&4,n=sizes[op];
    if (len!=n && len!=n+2) return false;
    if (op==3) {if (!motion.fade && !(motion.setup && motion.bank==WHITE && motion.ct_ms)) halt_level();return true;}
    if (!target_ok || delayed_off) return false;
    if (!with && bg_onoff==0 && !(len==n+2 && (p[n]&p[n+1]&1))) return true;
    if (op==0 && !p[0] && with) {
        u16 ds=le16(p+1);
        return power_transition(0,(!ds || ds==0xffff) ? fade_time() : (u32)ds*100);
    }
    u8 b=motion.active && motion.setup ? motion.bank : active_mode;
    /* Missing boot report: explicit nonzero MoveToLevelWithOnOff starts
     * white. Do not overwrite a known scene, music or pending HS selection. */
    if (b==255 && cmd==4 && p[0]) {
        const u8 neutral[]={250,0,0,0};
        printf("[LEVEL] mode unknown, selecting white 250 mired\r\n");
        if (!bg_color_cmd(10,neutral,sizeof(neutral))) return false;
        b=WHITE;
    }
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
        /* Legacy senders encode 100% as 255. Only clamp absolute levels,
         * never a Move rate or the unknown readback sentinel. */
        if (!op && p[0]==255) printf("[LEVEL] 255 -> 254\r\n");
        dst=op ? (int)from+(p[0] ? -(int)p[1] : p[1]) : p[0];
        if (dst<0) dst=0;
        if (dst>254) dst=254;
        u16 ds=le16(p+n-2);
        ms=ds==0xffff ? 0 : (u32)ds*100;
    }
    bool wake=dst && with && !op && !ms && bg_onoff==0 && resume_level[b] && fade_time();
    if (wake) ms=ramp_time(from,dst,fade_time());
    resume_level[b]=0;
    if (motion.active && motion.setup && dst>0) {
        motion.target=dst;motion.duration=from==255?0:ms;
        return true;
    }
    plan(b,from,dst?dst:1,ms,with && dst);
    motion.fade=wake;
    motion.off=with && !dst;
    return true;
}

static void level_write(u8 id,u8 type,const u8 *value,u8 len,u32 now)
{
    u8 data[15]={id,type,0,len};
    memcpy(data+4,value,len);
    if (!start_frame(4,data,4+len,now)) {halt_level();return;}
    fade_inflight=motion.fade;
    expect_dp=id;expect_len=len;sent_at=now;
    memcpy(expected,value,len);
    printf("[LEVEL] send dp=%d seq=%04x\r\n",id,pending_seq);
}

static void write_minimum(u8 b,u8 raw,u32 now)
{
    u8 data[11]={0};
    if (b==COLOUR) memcpy(data,hsv,11);
    be16(data+(b==COLOUR?9:2),raw);
    level_write(b==COLOUR?61:3,b==COLOUR?0:2,data,b==COLOUR?11:4,now);
}

static void probe_minimum(u8 value,u32 now)
{
    if (!target_ok || !value || value>10 || active_mode>1 || bg_onoff!=1 ||
        bg_level!=1 || (active_mode==COLOUR && !have_hsv) || motion.active ||
        delayed_off || waiting_state || pending || expect_dp || transmitting) {
        printf("[MIN] select level 1 with light ON and idle first\r\n");
        return;
    }
    write_minimum(active_mode,value,now);
    if (expect_dp) {
        probe=value;
        printf("[MIN] test mode=%d raw=%d\r\n",active_mode,value);
    }
}

static void level_poll(u32 now)
{
    if (expect_dp && (priming || probe) && now-sent_at>=350u) {
        if (pending==4) pending=0;
        if (probe) printf("[MIN] no echo raw=%d, floor unchanged\r\n",probe);
        if (priming) printf("[FADE] preload unconfirmed, fallback\r\n");
        expect_dp=priming=probe=fade_inflight=0;
    }
    if (expect_dp && now-sent_at>=(fade_inflight ? 350u : 1500u)) {
        if (fade_inflight && pending==4) pending=0;
        if (motion.fade && !fade_inflight) {
            /* Superseded command timed out. Reassert requested power. */
            if (expect_dp==1) bg_onoff=255;
            if (expect_dp==3 || expect_dp==61) motion.reassert=1;
            expect_dp=0;
            return;
        }
        if (fade_inflight && !fade_retry && !transmitting && !pending && target_ok &&
            (expect_dp==1 || expect_dp==3 || expect_dp==61)) {
            u8 copy[11],id=expect_dp;
            memcpy(copy,expected,expect_len);
            fade_retry=1;expect_dp=0;
            printf("[FADE] retry dp=%d\r\n",id);
            level_write(id,id==1?1:id==3?2:0,copy,expect_len,now);
            return;
        }
        if (motion.fade && motion.off && expect_dp!=1) delayed_off=1;
        if (motion.fade && expect_dp==1) uncertain=1;
        printf("[LEVEL] no matching dp=%d\r\n",expect_dp);
        if (expect_dp!=53 && expect_dp!=101 && expect_dp!=102) halt_level();
        expect_dp=0;
        bg_sws_result=0xe3040000u|pending_seq;
    }
    if (delayed_off && !transmitting && !pending && !expect_dp) {
        delayed_off=0;
        bg_switch(0);
        return;
    }
    if (!motion.active || !target_ok || pending || transmitting || expect_dp || now-tx_start<(motion.fade?FADE_TICK:LEVEL_MS)) return;
    u8 b=motion.bank,one=1;
    if (motion.fade && !motion.started) {
        motion.initial=bank[b];
        motion.duration=ramp_time(motion.initial,motion.target,motion.duration);
        if (motion.off && bg_onoff==0) {halt_level();return;}
    }
    if (motion.power && bg_onoff!=1) {
        /* Re-send the selected HSV or white minimum before opening DP1.
         * Do not change modes or send unknown colours while powered down. */
        if (preload && motion.fade && !motion.prepared && bg_onoff==0 &&
            active_mode==b && bank[b]==1 && (b==WHITE || have_hsv)) {
            motion.prepared=1;
            printf("[FADE] preload mode=%d raw=%d\r\n",b,floor_dp[b]);
            write_minimum(b,floor_dp[b],now);
            priming=expect_dp!=0;
            return;
        }
        motion.power=0;level_write(1,1,&one,1,now);return;
    }
    if (motion.setup && active_mode!=b) {
        level_write(2,4,&b,1,now);return;
    }
    if (active_mode!=b) {halt_level();return;}
    if (motion.fade && motion.off && bg_onoff==0) {halt_level();return;}
    u8 buf[11]={0};
    if (motion.setup && b==WHITE) {
        if (!motion.ct_started) {motion.ct_start=now;motion.ct_started=1;}
        u32 passed=now-motion.ct_start;
        u16 ct=motion.ct;
        if (passed<motion.ct_ms) {
            int diff=(int)motion.ct-motion.ct_from;
            u32 step=(passed*(u32)(diff<0?-diff:diff)+motion.ct_ms/2)/motion.ct_ms;
            ct=diff<0 ? motion.ct_from-step : motion.ct_from+step;
            if (ct==bg_mired) return;
        }
        if (ct!=bg_mired) {
            be16(buf+2,((u32)(370-ct)*1000+108)/217);
            level_write(4,2,buf,4,now);return;
        }
        if (!motion.restore_white) motion.setup=0;
    }
    if (!motion.started) {motion.start=now;motion.started=1;}
    u32 elapsed=now-motion.start;
    u8 end=elapsed>=motion.duration, v=motion.target;
    if (!end) {
        int diff=(int)motion.target-motion.initial;
        u32 delta=(elapsed*(u32)(diff<0?-diff:diff)+motion.duration/2)/motion.duration;
        if (motion.fade) {
            /* Mirror a quadratic ramp for OFF. Fixed point stays within u32. */
            u32 t=diff<0 ? motion.duration-elapsed : elapsed;
            u32 q=(t*512u)/motion.duration;
            u32 d=((u32)(diff<0?-diff:diff)*q*q+131072u)>>18;
            v=(diff<0 ? motion.target : motion.initial)+d;
        } else v=diff<0 ? motion.initial-delta : motion.initial+delta;
        bg_remaining=(motion.duration-elapsed+99)/100;
        if (motion.fade && motion.off && bank[b]==1 && !motion.reassert) end=1;
        if (!end && v==bank[b] && !motion.setup) return;
    }
    if (end && motion.off && (bank[b]==1 || !motion.duration)) {
        if (motion.fade) {
            if (bg_onoff==0) {halt_level();return;}
            u8 zero=0;
            level_write(1,1,&zero,1,now);return;
        }
        halt_level();bg_switch(0);return;
    }
    if (end && !motion.setup && !motion.reassert && v==bank[b]) {
        if (motion.fade) resume_level[b]=0;
        printf("[LEVEL] unchanged current=%d target=%d\r\n",bank[b],v);
        halt_level();return;
    }
    if (b==WHITE) {
        be16(buf+2,raw_level(b,v));level_write(3,2,buf,4,now);
    } else {
        if (motion.setup) {
            buf[1]=1;buf[2]=1;buf[3]=0x14;
            be16(buf+5,motion.hue);be16(buf+7,motion.sat);
        } else if (have_hsv) memcpy(buf,hsv,11);
        else {halt_level();return;}
        be16(buf+9,raw_level(b,v));level_write(61,0,buf,11,now);
    }
    motion.reassert=0;
    motion.setup=0;
    if (end && !motion.off && !motion.fade) halt_level();
}
