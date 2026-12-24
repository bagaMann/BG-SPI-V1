#!/usr/bin/env bash
# Called from the prepared SDK tree by build.sh
set -eu
root=$1
cc -std=c99 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie -Isrc/include "$root/tests/uart.c" src/tuya_uart.c -o uart-test
./uart-test
cc -std=gnu99 -O1 -fpack-struct -fshort-enums -fms-extensions -fno-builtin -no-pie -ffunction-sections -fdata-sections -Wl,--gc-sections -DROUTER=1 -DMCU_CORE_8258=1 -Isrc/include -Isrc/common -Itl_zigbee_sdk/{platform,proj/common,proj,platform/chip_8258,zigbee/common/includes,zigbee/zbapi,zigbee/bdb/includes,zigbee/gp,zigbee/zcl,zigbee/ota,zbhci} -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast "$root/tests/zcl_pool.c" tl_zigbee_sdk/zigbee/zcl/zcl.c -o zcl-test
./zcl-test
