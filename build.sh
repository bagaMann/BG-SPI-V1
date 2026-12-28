#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

root=$PWD
upstream=https://github.com/slacky1965/ts0201_tz3000_zed.git
revision=9c2f404cebf4ee6f5771bb4de4fef6de89f872a7
tc32=${COMPILE_PREFIX:-/opt/tc32/bin/tc32}
cache=$root/.build/upstream.git

if ! command -v "${tc32}-elf-gcc" >/dev/null; then
    printf 'TC32 compiler not found: %s-elf-gcc\n' "$tc32" >&2
    exit 1
fi

mkdir -p "$root/.build"
if [[ ! -d "$cache" ]]; then
    git init --quiet --bare "$cache"
fi
if ! git --git-dir="$cache" cat-file -e "$revision^{commit}" 2>/dev/null; then
    git --git-dir="$cache" fetch --depth=1 "$upstream" "$revision"
fi
stage=$(mktemp -d "$root/.build/compile.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
git --git-dir="$cache" archive "$revision" makefile make tl_zigbee_sdk tools \
    src/common/comm_cfg.h src/include/stack_cfg.h | tar -xf - -C "$stage"
cp -a "$root/src/." "$stage/src/"
cat >> "$stage/tl_zigbee_sdk/proj/drivers/drv_nv.c" <<'EOF'

#if !FLASH_CAP_SIZE_1M || CHIP_TYPE != TLSR_8258_1M || NV_BASE_ADDRESS != 0x80000 || defined(NV_BASE_ADDRESS2)
#error Wrong NV layout for BG-SPI-V1
#endif
EOF
cp "$root/project.mk" "$stage/"
cd "$stage"
mkdir -p bin

# Route with the SDK router stack.
sed -i 's/-lzb_ed/-lzb_router/; s/-DEND_DEVICE=1/-DROUTER=1/; /^ZCL_VERSION_FILE :=/c\ZCL_VERSION_FILE :=' makefile
sed -i '/^[[:space:]]*#include "app_utility.h"/d; /APP_DEBUG(DEBUG_BIND_EN,/d' tl_zigbee_sdk/zigbee/bdb/bdb.c

# printf output is redirected to SWS. Do not initialize a GPIO debug TX.
sed -i '/^    DEBUG_TX_PIN_INIT();/d' tl_zigbee_sdk/proj/drivers/drv_hw.c
zcl_source=tl_zigbee_sdk/zigbee/zcl/zcl.c
python3 "$root/tests/test_zcl_cleanup.py" "$zcl_source"
# The SDK owns attrCmd even when the application has no foundation callback.
python3 "$root/tools/patch_zcl_cleanup.py" "$zcl_source"
python3 "$root/tools/patch_reporting_parser.py" "$zcl_source"
# Route only strip writes through the MCU queue. Do not copy unconfirmed
# values to the readable attributes. Keep SDK validation and response handling.
python3 - "$zcl_source" <<'PYHOOK'
import sys
from pathlib import Path
p=Path(sys.argv[1])
s=p.read_text()
needle="    if (enable) {\n        return zcl_setAttrVal(endpoint, clusterId, pWriteRec->attrID, pWriteRec->attrData);"
assert s.count(needle)==1
p.write_text(s.replace(needle,"""    if (endpoint==1 && clusterId==0x0300 && pWriteRec->attrID>=0xf101 && pWriteRec->attrID<=0xf103) {
        extern u8 bg_strip_write(u16,const u8 *,bool);
        return bg_strip_write(pWriteRec->attrID,pWriteRec->attrData,enable);
    }
""" + needle))
PYHOOK
bash "$root/tests/run.sh" "$root"
sws_address=0084ff00
command_address=0084fefc
result_address=0084fef8
link=tl_zigbee_sdk/platform/boot/8258/boot_8258.link
sed -i "s/PROVIDE(_stack_end_ = 0x850000);/PROVIDE(_stack_end_ = 0x$result_address);/" "$link"
sed -i "\$i\    .sws_result 0x$result_address (NOLOAD) : { KEEP(*(.sws_result)) }\n    .sws_command 0x$command_address (NOLOAD) : { KEEP(*(.sws_command)) }\n    .sws_mailbox 0x$sws_address (NOLOAD) : { KEEP(*(.sws_mailbox)) }\n    ASSERT(SIZEOF(.sws_result) == 4, \"Unexpected SWS result size\")\n    ASSERT(SIZEOF(.sws_command) == 4, \"Unexpected SWS command size\")\n    ASSERT(SIZEOF(.sws_mailbox) == 0x100, \"Unexpected SWS mailbox size\")" "$link"

options=(PROJECT_NAME=BG-SPI-V1 PROJECT_DEF= DEBUG=-DUART_PRINTF_MODE=1 "COMPILE_PREFIX=$tc32")
make "${options[@]}" pre-build
make "${options[@]}" -j2 out/BG-SPI-V1.elf
"${tc32}-elf-size" out/BG-SPI-V1.elf
"${tc32}-elf-objcopy" -O binary out/BG-SPI-V1.elf out/BG-SPI-V1.bin
python3 tools/tl_check_fw.py out/BG-SPI-V1.bin
symbols=$("${tc32}-elf-nm" out/BG-SPI-V1.elf)
for label in "bg_sws_mailbox:$sws_address" "bg_sws_command:$command_address" \
    "bg_sws_result:$result_address" "_stack_end_:$result_address"; do
    name=${label%:*}
    expected=${label#*:}
    actual=$(awk -v name="$name" '$3 == name {print $1}' <<< "$symbols")
    [[ "$actual" == "$expected" ]]
done
if grep -Eq ' (drv_uart_tx_start|malloc|calloc|realloc)$' <<< "$symbols"; then
    echo "Unexpected blocking TX or heap allocation" >&2
    exit 1
fi
mkdir -p "$root/bin"
cp out/BG-SPI-V1.bin "$root/bin/BG-SPI-V1_1.0.09.bin"
chmod 644 "$root/bin/BG-SPI-V1_1.0.09.bin"
python3 "$root/tools/pack.py" "$root/bin/BG-SPI-V1_1.0.09.bin"
