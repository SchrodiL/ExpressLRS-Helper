#pragma once

#include "driver/gpio.h"
#include "driver/uart.h"

// Shared transport parameters for both board variants.
#define CRSF_UART_NUM      UART_NUM_1
#define CRSF_GPIO_TXRX     GPIO_NUM_0
// 3.75 Mbaud is the rate that connected reliably on this hardware (2026-04).
// 416 kbaud is only used for bypass/listen (PL18 Ultra module bay), see
// V2_LISTEN_BAUDRATE in v2/v2_config.h.
#define CRSF_BAUDRATE      3750000
#define CRSF_MODEL_ID_DEFAULT 0
#define CRSF_CHANNEL_DEFAULT 992

// Single-wire CRSF polarity (S.Port idles low, same as ExpressLRS
// UARTinverted = halfDuplex). Set to 0 for a non-inverted CRSF pad.
#define CRSF_TXRX_INVERTED 1

#define CRSF_LINK_TIMEOUT_MS 500
#define CRSF_MODULE_ALIVE_TIMEOUT_MS 500

// Parameter request behavior
#define CRSF_PARAM_FIELD_TIMEOUT_MS_ELRS 500   // ELRS 模块 (对齐 EdgeTX Lua: 50×10ms)
#define CRSF_PARAM_FIELD_TIMEOUT_MS_TBS  5000  // TBS/非ELRS 模块 (对齐 EdgeTX Lua: 500×10ms)
#define CRSF_PARAM_MAX_RETRIES           3     // 无应答重试次数，超过后跳过该字段
