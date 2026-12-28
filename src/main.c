#include "zb_common.h"
#include "zcl_include.h"
#include "bdb.h"
#include "ota.h"
#include "spi_diag.h"

#if CHIP_TYPE != TLSR_8258_1M || NV_BASE_ADDRESS != 0x80000 || FLASH_ADDR_OF_OTA_IMAGE != 0x40000 || FLASH_OTA_IMAGE_MAX_SIZE != 0x40000 || CFG_FACTORY_RST_CNT != 0xFC000
#error Invalid ZT2S flash layout
#endif

#define ENDPOINT 1
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define READ ACCESS_CONTROL_READ
#define OTA_QUERY_SECONDS 21600

static u8 zcl_version = 3;
static u8 application_version = APP_RELEASE;
static u8 manufacturer[] = {8, 'b','a','g','a','M','a','n','n'};
static u8 model[] = {9, 'B','G','-','S','P','I','-','V','1'};
static u8 build_id[] = {6, '1','.','0','.','1','0'};
static u8 power_source = 1;
static u16 basic_revision = 1;
static u16 identify_revision = 1;
static u16 identify_time;
static bool join_pending;
static bool network_was_joined;
static u32 next_join_ms;
static bool commissioning_ready;
static bool joined;

static const zclAttrInfo_t basic_attrs[] = {
    {ZCL_ATTRID_BASIC_ZCL_VER, ZCL_DATA_TYPE_UINT8, READ, &zcl_version},
    {ZCL_ATTRID_BASIC_APP_VER, ZCL_DATA_TYPE_UINT8, READ, &application_version},
    {ZCL_ATTRID_BASIC_MFR_NAME, ZCL_DATA_TYPE_CHAR_STR, READ, manufacturer},
    {ZCL_ATTRID_BASIC_MODEL_ID, ZCL_DATA_TYPE_CHAR_STR, READ, model},
    {ZCL_ATTRID_BASIC_POWER_SOURCE, ZCL_DATA_TYPE_ENUM8, READ, &power_source},
    {ZCL_ATTRID_BASIC_SW_BUILD_ID, ZCL_DATA_TYPE_CHAR_STR, READ, build_id},
    {ZCL_ATTRID_GLOBAL_CLUSTER_REVISION, ZCL_DATA_TYPE_UINT16, READ, (u8 *)&basic_revision},
};
static const zclAttrInfo_t identify_attrs[] = {
    {ZCL_ATTRID_IDENTIFY_TIME, ZCL_DATA_TYPE_UINT16, READ | ACCESS_CONTROL_WRITE,
        (u8 *)&identify_time},
    {ZCL_ATTRID_GLOBAL_CLUSTER_REVISION, ZCL_DATA_TYPE_UINT16, READ, (u8 *)&identify_revision},
};

static u32 identify_tick;
static status_t identify_cmd(zclIncomingAddrInfo_t *addr, u8 cmd, void *payload)
{
    (void)addr;
    if (cmd == ZCL_CMD_TRIGGER_EFFECT) return ZCL_STA_UNSUP_CLUSTER_COMMAND;
    if (cmd == ZCL_CMD_IDENTIFY && payload) {
        identify_time = ((zcl_identifyCmd_t *)payload)->identifyTime;
        identify_tick = bg_clock_ms(clock_time());
        printf("[ID] seconds=%d\r\n", identify_time);
    }
    return ZCL_STA_SUCCESS;
}
static u16 switch_revision = 1;
static const zclAttrInfo_t switch_attrs[] = {
    {ZCL_ATTRID_ONOFF, ZCL_DATA_TYPE_BOOLEAN, READ | ACCESS_CONTROL_REPORTABLE, &bg_onoff},
    {ZCL_ATTRID_GLOBAL_CLUSTER_REVISION, ZCL_DATA_TYPE_UINT16, READ, (u8 *)&switch_revision},
};

/* Return busy/unknown failures to ZCL. SDK onOff wrapper ignores app status. */
static status_t switch_command(zclIncoming_t *m)
{
    u8 cmd = m->hdr.cmd;
    if (m->hdr.frmCtrl.bf.dir != ZCL_FRAME_CLIENT_SERVER_DIR || cmd > ZCL_CMD_ONOFF_TOGGLE || m->dataLen)
        return ZCL_STA_UNSUP_CLUSTER_COMMAND;
    printf("[LIGHT] ZCL cmd=%02x src=%04x seq=%d\r\n",cmd,m->msg->indInfo.src_short_addr,m->hdr.seqNum);
    return bg_power(cmd) ? ZCL_STA_SUCCESS : ZCL_STA_FAILURE;
}

static status_t switch_register(u8 ep,u16 manufacturer_code,u8 count,const zclAttrInfo_t attrs[],cluster_forAppCb_t cb)
{
    return zcl_registerCluster(ep,ZCL_CLUSTER_GEN_ON_OFF,manufacturer_code,count,attrs,switch_command,cb);
}

#define LEVEL ZCL_CLUSTER_GEN_LEVEL_CONTROL
#define COLOR ZCL_CLUSTER_LIGHTING_COLOR_CONTROL
#define RR (READ|ACCESS_CONTROL_REPORTABLE)
static u8 low=1,high=254,options=0;
static u16 min_ct=153,max_ct=370,capabilities=0x11,revision=1;
static const zclAttrInfo_t levels[]={
    {0x0010,ZCL_DATA_TYPE_UINT16,READ|ACCESS_CONTROL_WRITE,(u8 *)&bg_fade_ds},
    {0,ZCL_DATA_TYPE_UINT8,RR,&bg_level},
    {1,ZCL_DATA_TYPE_UINT16,READ,(u8 *)&bg_remaining},
    {2,ZCL_DATA_TYPE_UINT8,READ,&low},
    {3,ZCL_DATA_TYPE_UINT8,READ,&high},
    {0xf,ZCL_DATA_TYPE_BITMAP8,READ,&options},
    {0xfffd,ZCL_DATA_TYPE_UINT16,READ,(u8 *)&revision},
};
static const zclAttrInfo_t colors[]={
    {0xf101,ZCL_DATA_TYPE_ENUM8,READ|ACCESS_CONTROL_WRITE,&bg_order},
    {0xf102,ZCL_DATA_TYPE_ENUM8,READ|ACCESS_CONTROL_WRITE,&bg_chip},
    {0xf103,ZCL_DATA_TYPE_UINT16,READ|ACCESS_CONTROL_WRITE,(u8 *)&bg_pixels},
    {0,ZCL_DATA_TYPE_UINT8,RR,&bg_hue},
    {1,ZCL_DATA_TYPE_UINT8,RR,&bg_sat},
    {7,ZCL_DATA_TYPE_UINT16,RR,(u8 *)&bg_mired},
    {8,ZCL_DATA_TYPE_ENUM8,RR,&bg_color_mode},
    {0x400a,ZCL_DATA_TYPE_BITMAP16,READ,(u8 *)&capabilities},
    {0x400b,ZCL_DATA_TYPE_UINT16,READ,(u8 *)&min_ct},
    {0x400c,ZCL_DATA_TYPE_UINT16,READ,(u8 *)&max_ct},
    {0xfffd,ZCL_DATA_TYPE_UINT16,READ,(u8 *)&revision},
};
static status_t adjust(zclIncoming_t *m)
{
    u16 cluster=m->msg->indInfo.cluster_id;
    u8 cmd=m->hdr.cmd;
    if (m->hdr.frmCtrl.bf.dir != ZCL_FRAME_CLIENT_SERVER_DIR ||
        (cluster==LEVEL ? cmd>7 : (cmd!=6 && cmd!=10 && cmd!=0x47 && cmd!=0x4b && cmd!=0x4c))) return ZCL_STA_UNSUP_CLUSTER_COMMAND;
    bool ok=cluster==LEVEL ? bg_level_cmd(cmd,m->pData,m->dataLen) : bg_color_cmd(cmd,m->pData,m->dataLen);
    printf("[LEVEL] cluster=%04x cmd=%02x src=%04x accepted=%d\r\n",cluster,cmd,m->msg->indInfo.src_short_addr,ok);
    return ok ? ZCL_STA_SUCCESS : ZCL_STA_FAILURE;
}
static status_t reg_level(u8 ep,u16 code,u8 n,const zclAttrInfo_t a[],cluster_forAppCb_t cb)
{ return zcl_registerCluster(ep,LEVEL,code,n,a,adjust,cb); }
static status_t reg_color(u8 ep,u16 code,u8 n,const zclAttrInfo_t a[],cluster_forAppCb_t cb)
{ return zcl_registerCluster(ep,COLOR,code,n,a,adjust,cb); }
static const zcl_specClusterInfo_t clusters[] = {
    {LEVEL, MANUFACTURER_CODE_NONE, COUNT(levels),levels,reg_level,NULL},
    {COLOR, MANUFACTURER_CODE_NONE, COUNT(colors),colors,reg_color,NULL},
    {ZCL_CLUSTER_GEN_ON_OFF, MANUFACTURER_CODE_NONE, COUNT(switch_attrs), switch_attrs, switch_register, NULL},
    {ZCL_CLUSTER_GEN_BASIC, MANUFACTURER_CODE_NONE, COUNT(basic_attrs),
        basic_attrs, zcl_basic_register, NULL},
    {ZCL_CLUSTER_GEN_IDENTIFY, MANUFACTURER_CODE_NONE, COUNT(identify_attrs),
        identify_attrs, zcl_identify_register, identify_cmd},
};
static u16 server_clusters[] = {
    ZCL_CLUSTER_GEN_BASIC, ZCL_CLUSTER_GEN_IDENTIFY, ZCL_CLUSTER_GEN_ON_OFF, LEVEL, COLOR,
};
static u16 client_clusters[] = {ZCL_CLUSTER_OTA};
static af_simple_descriptor_t endpoint = {
    HA_PROFILE_ID, HA_DEV_EXTENDED_COLOR_LIGHT, ENDPOINT, 1, 0,
    COUNT(server_clusters), COUNT(client_clusters), server_clusters, client_clusters,
};

static void ota_event(u8 event, u8 status)
{
    printf("[OTA] event=%d status=%02x\r\n", event, status);
    if (event == OTA_EVT_COMPLETE) {
        if (status == ZCL_STA_SUCCESS)
            ota_mcuReboot();
        else
            ota_queryStart(OTA_QUERY_SECONDS);
    }
}

static ota_callBack_t ota_callbacks = {ota_event};
static ota_preamble_t ota_info = {
    .fileVer = FILE_VERSION,
    .imageType = IMAGE_TYPE,
    .manufacturerCode = MANUFACTURER_CODE_TELINK,
};

/* Retry factory-new joining without a timer that stops permanently after the first join. */
static void poll_join(u32 now)
{
    if (!commissioning_ready)
        return;
    const bool network_up = zb_isDeviceJoinedNwk();
    const bool factory_new = zb_isDeviceFactoryNew();
    if (network_up) {
        network_was_joined = true;
        join_pending = false;
        return;
    }
    if (network_was_joined && factory_new) {
        /* An actual Leave cleared NWK data. Refresh BDB's cached network flag.
         * This is not a factory reset: application settings remain in NV. */
        commissioning_ready = false;
        join_pending = false;
        network_was_joined = false;
        printf("[NET] left; restarting commissioning\r\n");
        tl_bdbReset();
        return;
    }
    if (!factory_new) {
        join_pending = false;
        return;
    }
    if (!join_pending) {
        next_join_ms = now + 2000;
        join_pending = true;
    }
    if ((s32)(now - next_join_ms) >= 0 && bdb_isIdle() && zdo_ifZdoNwkManagerIdle()) {
        printf("[NET] steer=%02x\r\n", bdb_networkSteerStart());
        next_join_ms = now + 15000;
    }
}

static void bdb_initialized(u8 status, u8 stored_network)
{
    addrExt_t ieee;
    zb_getLocalExtAddr(ieee);
    commissioning_ready = true;
    printf("[NET] init=%02x stored=%d joined=%d\r\n",
           status, stored_network, zb_isDeviceJoinedNwk());
    printf("[NET] nv=%05x factory=%d short=%04x ieee=%02x%02x%02x%02x%02x%02x%02x%02x\r\n",
           NV_BASE_ADDRESS, zb_isDeviceFactoryNew(), zb_getLocalShortAddr(),
           ieee[7], ieee[6], ieee[5], ieee[4], ieee[3], ieee[2], ieee[1], ieee[0]);
    join_pending = false;
}

static void bdb_commissioned(u8 status, void *arg)
{
    (void)arg;
    printf("[NET] commission=%02x joined=%d\r\n", status, zb_isDeviceJoinedNwk());
}

static void identify(u8 ep, u16 source, u16 seconds)
{
    printf("[NET] identify ep=%d src=%04x seconds=%d\r\n", ep, source, seconds);
}

static bdb_appCb_t bdb_callbacks = {bdb_initialized, bdb_commissioned, identify, NULL};
static zdo_appIndCb_t zdo_callbacks = {.zdpStartDevCnfCb = bdb_zdoStartDevCnf};
static bdb_commissionSetting_t commission = {
    .linkKey.tcLinkKey.keyType = SS_GLOBAL_LINK_KEY,
    .linkKey.tcLinkKey.key = (u8 *)tcLinkKeyCentralDefault,
    .linkKey.distributeLinkKey.keyType = MASTER_KEY,
    .linkKey.distributeLinkKey.key = (u8 *)linkKeyDistributedMaster,
};

static void zcl_event(zclIncoming_t *cmd)
{
    const u16 cluster_id = cmd->msg->indInfo.cluster_id;
    if (cluster_id == ZCL_CLUSTER_GEN_IDENTIFY && (cmd->hdr.cmd == ZCL_CMD_WRITE ||
            cmd->hdr.cmd == ZCL_CMD_WRITE_UNDIVIDED || cmd->hdr.cmd == ZCL_CMD_WRITE_NO_RSP))
        identify_tick = bg_clock_ms(clock_time());
    printf("[ZCL] cluster=%04x cmd=%02x seq=%d src=%04x\r\n",
           cluster_id, cmd->hdr.cmd, cmd->hdr.seqNum, cmd->msg->indInfo.src_short_addr);
}

int main(void)
{
    drv_platform_init();
    os_init(false);
    bg_log_init();
    printf("[BOOT] BG-SPI-V1 1.0.10 router ZT2S\r\n");
    mcu_init();

    zb_init();
    zb_zdoCbRegister(&zdo_callbacks);
    zcl_init(zcl_event);
    af_endpointRegister(ENDPOINT, &endpoint, zcl_rx_handler, NULL);
    zcl_reportingTabInit();
    zcl_register(ENDPOINT, COUNT(clusters), (zcl_specClusterInfo_t *)clusters);
    ota_init(OTA_TYPE_CLIENT, &endpoint, &ota_info, &ota_callbacks);
    bdb_init(&endpoint, &commission, &bdb_callbacks, 1);

    drv_enable_irq();
    drv_wd_setInterval(600);
    drv_wd_start();
    for (;;) {
        u32 now = bg_clock_ms(clock_time());
        poll_join(now);
        bool network_up = commissioning_ready && zb_isDeviceJoinedNwk();
        if (network_up && !joined)
            ota_queryStart(OTA_QUERY_SECONDS);
        joined = network_up;
        mcu_poll(joined ? 1 : 0);
        if (identify_time && (u32)(now - identify_tick) >= 1000) {
            --identify_time;
            identify_tick += 1000;
        }
        report_handler();
        bg_log_poll();
        ev_main();
        drv_wd_clear();
        tl_zbTaskProcedure();
        drv_wd_clear();
    }
}
