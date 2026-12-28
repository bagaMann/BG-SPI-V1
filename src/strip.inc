/* EP1 Color Control extensions. Only UART feedback publishes a value.
 * One slot per setting, in chip/order/length priority, last request wins. */
u8 bg_chip=255, bg_order=255;
u16 bg_pixels=0xffff;
static const u8 strip_ids[]={102,101,53};
static u16 strip_next[3];
static u8 strip_mask;

static void strip_reset(void)
{
    strip_mask=0;
    bg_chip=bg_order=255;
    bg_pixels=0xffff;
}

/* Called by the SDK write hook after attribute type and access validation. */
u8 bg_strip_write(u16 attr,const u8 *p,bool apply)
{
    if (!p || attr<0xf101 || attr>0xf103) return 0x87;
    u8 i=attr==0xf102 ? 0 : attr==0xf101 ? 1 : 2;
    u16 v=i==2 ? le16(p) : p[0];
    if ((i==0 && v>9) || (i==1 && v>17) || (i==2 && (v<10 || v>1000))) return 0x87;
    if (!target_ok) return 1;
    if (apply) {
        strip_next[i]=v;
        strip_mask|=1u<<i;
        if (!i) bg_chip=255;
        else if (i==1) bg_order=255;
        else bg_pixels=0xffff;
        printf("[STRIP] queued dp=%d value=%d\r\n",strip_ids[i],v);
    }
    return 0;
}

static void strip_poll(u32 now)
{
    if (!strip_mask || !target_ok || pending || transmitting || expect_dp ||
        delayed_off || motion.active || now-tx_start<LEVEL_MS) return;
    u8 i=(strip_mask&1)?0:(strip_mask&2)?1:2;
    u16 v=strip_next[i];
    u8 buf[4]={0};
    strip_mask&=~(1u<<i);
    if (i==2) be16(buf+2,v);
    else buf[0]=v;
    level_write(strip_ids[i],i==2?2:4,buf,i==2?4:1,now);
}

/* Never let a delayed response overwrite a newer queued request. */
static void strip_feedback(u8 id,u8 type,const u8 *p,u16 len)
{
    u8 i=id==102?0:id==101?1:2;
    if (strip_mask&(1u<<i)) return;
    u16 v;
    if (i<2) {
        if (type!=4 || len!=1 || p[0]>(i?17:9)) return;
        v=p[0];
        if (i) bg_order=v;
        else bg_chip=v;
    } else {
        if (type!=2 || len!=4 || p[0] || p[1]) return;
        v=tuya_u16(p+2);
        if (v<10 || v>1000) return;
        bg_pixels=v;
    }
    printf("[STRIP] report dp=%d value=%d\r\n",id,v);
}
