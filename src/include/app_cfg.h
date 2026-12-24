#pragma once

#define ON 1
#define OFF 0

#include "version_cfg.h"

#define CLOCK_SYS_CLOCK_HZ 48000000
#define PM_ENABLE OFF
#define PA_ENABLE OFF
#define TOUCHLINK_SUPPORT OFF
#define FIND_AND_BIND_SUPPORT OFF
#define MODULE_WATCHDOG_ENABLE ON
#define MODULE_UART_ENABLE OFF
#define VOLTAGE_DETECT_ENABLE OFF
/* Unbonded VBAT-sense pad: flash writes on Zbit must not drive a board signal. */
#define VOLTAGE_DETECT_ADC_PIN GPIO_PC5
#define USB_PRINTF_MODE OFF
/* SDK printf initialization only; drv_putchar writes exclusively to SWS. */
#define DEBUG_INFO_TX_PIN GPIO_PB1
#define DEBUG_BAUDRATE 115200

#define ZCL_OTA_SUPPORT ON

#include "stack_cfg.h"

typedef enum {
    EV_POLL_ED_DETECT,
    EV_POLL_HCI,
    EV_POLL_IDLE,
    EV_POLL_MAX,
} ev_poll_e;
