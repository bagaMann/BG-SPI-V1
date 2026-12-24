"""Exercise the SDK command dispatcher with and without an application callback.

Run with the pinned SDK's zigbee/zcl/zcl.c path as the sole argument.
The finite-buffer harness replaces radio delivery and the allocator.
The dispatcher and attribute parsers execute their actual SDK source.
"""

from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from patch_zcl_cleanup import patch


def function(source, name):
    start = source.index("_CODE_ZCL_ " + name)
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


PRELUDE = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef int8_t s8;
typedef u8 status_t;
#define _CODE_ZCL_
#define ZCL_STA_SUCCESS 0
#define ZCL_STA_FAILURE 1
#define ZCL_STA_NOT_FOUND 0x8b
#define ZCL_STA_INSUFFICIENT_SPACE 0x89
#define ZCL_STA_UNSUP_GENERAL_COMMAND 0x82
#define ZCL_STA_UNSUP_MANU_GENERAL_COMMAND 0x83
#define ZCL_STA_CMD_HAS_RESP 0xff
#define ZCL_STA_UNSUP_CLUSTER_COMMAND 0x81
#define ZCL_STA_UNSUP_MANU_CLUSTER_COMMAND 0x84
#define ZCL_FRAME_CONTROL_MANU_SPECIFIC 4
#define ZCL_FRAME_TYPE_PROFILE_CMD 0
#define ZCL_CLUSTER_GEN_BASIC 0
#define ZCL_CLUSTER_GEN_IDENTIFY 3
#define ZCL_ATTRID_BASIC_DEV_ENABLED 0x12
#define ZCL_CMD_READ 0
#define ZCL_CMD_WRITE 2
#define MANUFACTURER_CODE_NONE 0
#define SECURITY_IN_APSLAYER 2
#define TRUE 1
#define UNICAST_MSG(msg) 1
#define TL_SETSTRUCTCONTENT(obj, value) memset(&(obj), value, sizeof(obj))
#define BUILD_U16(lo, hi) ((u16)(lo) | ((u16)(hi) << 8))
typedef union {
    struct {u8 type:2, manufSpec:1, dir:1, disDefResp:1, reserved:3;} bf;
    u8 byte;
} zclFrmCtrl_t;
typedef struct {zclFrmCtrl_t frmCtrl; u16 manufCode; u8 seqNum, cmd;} zclHdr_t;
typedef struct {
    struct {
        u16 cluster_id, profile_id, src_short_addr, dst_addr;
        u8 dst_ep, src_ep, security_status, lqi;
        s8 rssi;
    } indInfo;
    u16 asduLen;
    u8 asdu[64];
} apsdeDataInd_t;
typedef struct {
    u16 profileId, srcAddr, dstAddr;
    u8 srcEp, dstEp, seqNum, dirCluster, apsSec;
} zclIncomingAddrInfo_t;
typedef status_t (*cluster_forAppCb_t)(zclIncomingAddrInfo_t *, u8, void *);
typedef struct {
    cluster_forAppCb_t clusterAppCb;
    apsdeDataInd_t *msg;
    u8 *pData;
    void *attrCmd;
    u16 dataLen;
    zclIncomingAddrInfo_t addrInfo;
    zclHdr_t hdr;
} zclIncoming_t;
typedef struct {u16 manuCode; cluster_forAppCb_t clusterAppCb;
    status_t (*cmdHandlerFunc)(zclIncoming_t *);} clusterInfo_t;
typedef struct {u8 numAttr; u16 attrID[];} zclReadCmd_t;
typedef struct {u16 attrID; u8 dataType; u8 *attrData;} zclWriteRec_t;
typedef struct {u8 numAttr; zclWriteRec_t attrList[];} zclWriteCmd_t;
static struct {void (*hookFn)(zclIncoming_t *);} zcl_vars;
static int live, allocations, failures, hooks, defaults;
static bool fail_next_parse;
static void *ev_buf_allocate(u16 size)
{
    if (live >= 26) {++failures; return NULL;}
    void *ptr = calloc(1, size);
    assert(ptr);
    ++live;
    ++allocations;
    return ptr;
}
static void ev_buf_free(void *ptr)
{
    assert(ptr && live > 0);
    --live;
    free(ptr);
}
static status_t zcl_getAttrVal(u8 ep, u16 cluster, u16 attr, u16 *len, u8 *value)
{
    (void)ep; (void)cluster; (void)attr; (void)value;
    *len = 0;
    return ZCL_STA_NOT_FOUND;
}
static u16 zcl_getAttrSize(u8 type, u8 *data)
{
    (void)data;
    return type == 0x20 ? 1 : 2;
}
static clusterInfo_t *zcl_findCluster(u8 ep, u16 cluster)
{
    (void)ep; (void)cluster;
    return NULL;
}
static void zcl_sendDfltRsp(zclIncoming_t *cmd, u8 id, u8 status)
{
    (void)cmd; (void)id; (void)status;
    ++defaults;
}
"""


FOUNDATION = r"""
static u8 zcl_foundationCmdHandler(zclIncoming_t *cmd)
{
    if (fail_next_parse) {
        fail_next_parse = false;
        return ZCL_STA_INSUFFICIENT_SPACE;
    }
    if (cmd->hdr.cmd == ZCL_CMD_READ)
        cmd->attrCmd = zcl_parseInReadCmd(cmd);
    else if (cmd->hdr.cmd == ZCL_CMD_WRITE)
        cmd->attrCmd = zcl_parseInWriteCmd(cmd);
    else
        cmd->attrCmd = ev_buf_allocate(16);
    if (!cmd->attrCmd)
        return ZCL_STA_INSUFFICIENT_SPACE;
    return ZCL_STA_CMD_HAS_RESP;
}
static void application_hook(zclIncoming_t *cmd)
{
    assert(cmd->attrCmd && live >= 2);
    ++hooks;
}
"""


MAIN = r"""
static void deliver(u8 cmd, bool malformed)
{
    apsdeDataInd_t *msg = ev_buf_allocate(sizeof(*msg));
    if (!msg)
        return;
    msg->indInfo.cluster_id = 0x0406;
    msg->indInfo.dst_ep = 1;
    msg->indInfo.security_status = 1;
    msg->asdu[0] = 0x10;
    msg->asdu[1] = (u8)allocations;
    msg->asdu[2] = cmd;
    msg->asdu[3] = 0x20;
    msg->asdu[4] = 0;
    if (cmd == ZCL_CMD_WRITE) {
        msg->asdu[5] = 0x21;
        msg->asdu[6] = 5;
        msg->asdu[7] = 0;
        msg->asduLen = 8;
    } else {
        msg->asduLen = 5;
    }
    if (malformed)
        msg->asduLen = 2;
    zcl_cmdHandler(msg);
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    bool expect_leak = strcmp(argv[1], "leak") == 0;
    zcl_vars.hookFn = NULL;
    for (int i = 0; i < 10000; ++i)
        deliver((u8[]){0, 2, 4, 6, 7, 0x0b}[i % 6], false);
    if (expect_leak) {
        assert(live == 25 && failures > 0);
        printf("Original SDK: pool exhausted, %d buffers retained\n", live);
        return 0;
    }
    assert(live == 0 && failures == 0);
    zcl_vars.hookFn = application_hook;
    for (int i = 0; i < 10000; ++i)
        deliver(i % 2 ? 0 : 2, false);
    assert(live == 0 && failures == 0 && hooks == 10000);
    zcl_vars.hookFn = NULL;
    fail_next_parse = true;
    deliver(0, false);
    assert(live == 0 && defaults == 1);
    deliver(0, true);
    assert(live == 0);
    puts("Patched SDK: 20000 commands, zero retained buffers; callback and error paths verified");
}
"""


def run(source, directory, name, expectation):
    parsers = (
        function(source, "zclReadCmd_t *zcl_parseInReadCmd(")
        + function(source, "zclWriteCmd_t *zcl_parseInWriteCmd(")
    )
    dispatcher = function(source, "void zcl_cmdHandler(")
    path = directory / (name + ".c")
    path.write_text(PRELUDE + parsers + FOUNDATION + dispatcher + MAIN)
    executable = directory / name
    subprocess.run(
        ["cc", "-std=c99", "-Wall", "-Wextra", "-Werror",
         str(path), "-o", str(executable)],
        check=True,
    )
    subprocess.run([str(executable), expectation], check=True)


source = Path(sys.argv[1]).read_text()
with tempfile.TemporaryDirectory(prefix="bg-zcl-cleanup-") as temp:
    directory = Path(temp)
    run(source, directory, "original", "leak")
    run(patch(source), directory, "patched", "clean")
