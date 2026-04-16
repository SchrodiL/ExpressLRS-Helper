#pragma once

#include "driver/gpio.h"
#include "driver/uart.h"

// User-tunable transport and timing parameters.
#define CRSF_UART_NUM      UART_NUM_1
#define CRSF_GPIO_TXRX     GPIO_NUM_0
#define CRSF_BAUDRATE      400000
#define CRSF_TXRX_GUARD_US 8
#define CRSF_MODEL_ID_DEFAULT 0
#define CRSF_CHANNEL_DEFAULT 992

#define CRSF_LINK_TIMEOUT_MS 500
#define CRSF_MODULE_ALIVE_TIMEOUT_MS 500

// Parameter request behavior
#define CRSF_PARAM_FIELD_TIMEOUT_MS_ELRS 500   // ELRS 模块 (对齐 EdgeTX Lua: 50×10ms)
#define CRSF_PARAM_FIELD_TIMEOUT_MS_TBS  5000  // TBS/非ELRS 模块 (对齐 EdgeTX Lua: 500×10ms)

// OLED 刷新最小间隔(ms)，避免 I2C 慢操作卡死主循环
#define OLED_UPDATE_INTERVAL_MS 50
#define OLED_BAUD_DISPLAY_HOLD_MS 1000
#define KEY_DOWN_BAUD_STEP_INTERVAL_MS 500

// OLED page rotation interval while connected
#define OLED_PAGE_SWITCH_MS 3000

// OLED panel mapping for a 72x40 panel on a 128-column controller
#define OLED_VISIBLE_WIDTH  72
#define OLED_VISIBLE_HEIGHT 40
#define OLED_COL_OFFSET     28
