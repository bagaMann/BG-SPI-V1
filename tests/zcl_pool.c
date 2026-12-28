/* Native test of the actual SDK zcl.c. Only the transport and buffer pool
 * are simulated. No target IRQ or radio behavior is assumed here. */
#define main target_main
#include "../src/main.c"
#undef main
#undef printf
extern int printf(const char *, ...);
extern void abort(void);
#define CHECK(expr) do { if(!(expr)) {printf("CHECK failed at %d: %s\n", __LINE__, #expr); __builtin_exit(1);} } while(0)

void zcl_cmdHandler(void *);
sys_diagnostics_t g_sysDiags;
u32 drv_u32Rand(void) {return 1;}
static void hook(zclIncoming_t *cmd);
u8 bg_strip_write(u16 attr,const u8 *p,bool apply) {
    CHECK(attr==0xf103 && p[0]==60 && !p[1] && apply);
    return 0;
}
static unsigned int held, sent, hooks, peak;
static u8 pool[32][512], used[32];
static u8 expected;
static void hook(zclIncoming_t *cmd){CHECK(cmd->attrCmd);hooks++;}
u8 *ev_buf_allocate(u16 size) {
    CHECK(size>0 && size<=512);
    for(unsigned int i=0;i<COUNT(pool);i++) if(!used[i]) {
        used[i]=1;
        if(++held>peak) peak=held;
        return pool[i];
    }
    return NULL;
}
buf_sts_t ev_buf_free(u8 *p) {
    for(unsigned int i=0;i<COUNT(pool);i++) if(p==pool[i]) {
        CHECK(used[i]);used[i]=0;held--;return BUFFER_SUCC;
    }
    abort();
}
u8 af_dataSend(u8 epNum,epInfo_t *dst,u16 cluster,u16 len,u8 *bytes,u8 *counter){
    CHECK(epNum==1 && bytes[2]==expected);
    if(expected==7) CHECK(len>=4 && bytes[3]!=0);
    if(expected==1) {
        CHECK(cluster==0 && len==17 && bytes[5]==0 && bytes[7]==9);
        CHECK(!memcmp(bytes+8,"BG-SPI-V1",9));
    }
    sent++;return RET_OK;
}
void ota_upgradeAbort(void){abort();}
reportCfgInfo_t *zcl_reportCfgInfoEntryFind(u8 e,u16 c,u16 a){return NULL;}
reportCfgInfo_t *zcl_reportCfgInfoEntryFreeGet(void){static reportCfgInfo_t r;return &r;}
void zcl_reportCfgInfoEntryRst(reportCfgInfo_t *p){}
void zcl_reportCfgInfoEntryUpdate(reportCfgInfo_t *p,u8 e,u16 pr,u16 c,zclCfgReportRec_t *a){}
nv_sts_t zcl_reportingTab_save(void){return NV_SUCC;}
static void packet(u16 c, const u8 *data,u8 len,u8 response) {
    apsdeDataInd_t *msg=(void *)ev_buf_allocate(sizeof(*msg)+len);
    CHECK(msg);
    memset(msg,0,sizeof(*msg));
    msg->indInfo.cluster_id=c; msg->indInfo.dst_ep=1;msg->indInfo.src_ep=1;
    msg->indInfo.profile_id=260;msg->indInfo.security_status=1;
    msg->asduLen=len;memcpy(msg->asdu,data,len);
    expected=response;
    unsigned int before=sent;
    zcl_cmdHandler(msg);
    CHECK(sent==before+(response!=0));
}
int main(void) {
    const u8 read[]={0x10,1,0,5,0};
    const u8 write[]={0x10,2,2,0,0,0x21,15,0};
    const u8 cfg[]={0x10,3,6,0,7,0,0x30,1,0,60,0};
    const u8 def[]={0x10,4,0x0b,0x0a,0};
    for(int pass=0;pass<2;pass++){
        zcl_init(pass ? hook : NULL);
        CHECK(!zcl_registerCluster(1,0,0,COUNT(basic_attrs),basic_attrs,NULL,NULL));
        CHECK(!zcl_registerCluster(1,3,0,COUNT(identify_attrs),identify_attrs,NULL,NULL));
        for(int i=0;i<5000;i++){
            packet(0,read,sizeof read,1);CHECK(!held);
            packet(3,write,sizeof write,4);CHECK(!held && identify_time==15);
            packet(0,cfg,sizeof cfg,7);CHECK(!held);
            packet(0,def,sizeof def,0);CHECK(!held);
        }
    }
    CHECK(hooks==20000 && sent==30000);
    static u16 pixels=0xffff;
    static const zclAttrInfo_t strip[]={{0xf103,ZCL_DATA_TYPE_UINT16,READ|ACCESS_CONTROL_WRITE,(u8 *)&pixels}};
    CHECK(!zcl_registerCluster(1,0x300,0,1,strip,NULL,NULL));
    const u8 set_pixels[]={0x10,3,2,3,0xf1,0x21,60,0};
    packet(0x300,set_pixels,sizeof set_pixels,4);
    CHECK(!held && pixels==0xffff && hooks==20001);
    printf("ZCL: 40001 frames, %u replies, held=%u, peak=%u\n",sent,held,peak);
}
