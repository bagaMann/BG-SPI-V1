OUT_DIR += /src /zigbee/bdb /zigbee/zdo
OBJS := $(filter-out $(OUT_PATH)/proj/drivers/drv_putchar.o,$(OBJS))
OBJS += \
    $(OUT_PATH)/src/main.o \
    $(OUT_PATH)/src/log.o \
    $(OUT_PATH)/src/mcu.o \
    $(OUT_PATH)/src/tuya_uart.o \
    $(OUT_PATH)/zigbee/bdb/bdb.o \
    $(OUT_PATH)/zigbee/zdo/zdp.o \
    $(OUT_PATH)/zigbee/zcl/zcl_reporting.o

$(OUT_PATH)/src/%.o: $(SRC_PATH)/%.c
	$(CC) $(GCC_FLAGS) $(INCLUDE_PATHS) -c -o"$@" "$<"

$(OUT_PATH)/zigbee/bdb/%.o: $(SDK_PATH)/zigbee/bdb/%.c
	$(CC) $(GCC_FLAGS) $(INCLUDE_PATHS) -c -o"$@" "$<"

$(OUT_PATH)/zigbee/zdo/%.o: $(SDK_PATH)/zigbee/zdo/%.c
	$(CC) $(GCC_FLAGS) $(INCLUDE_PATHS) -c -o"$@" "$<"
