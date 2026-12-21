#pragma once

#include "driver/gpio.h"
#include "driver/uart.h"

// Module-side CRSF transport parameters.
#define CRSF_UART_NUM      UART_NUM_1
#define CRSF_GPIO_TXRX     GPIO_NUM_0
// Standard ELRS CRSF module-bay rate (3.75 Mbaud on this hardware, 2026-04).
#define CRSF_BAUDRATE      3750000
#define CRSF_MODEL_ID_DEFAULT 0

// Single-wire CRSF polarity (S.Port idles low, same as ExpressLRS
// UARTinverted = halfDuplex). Set to 0 for a non-inverted CRSF pad.
#define CRSF_TXRX_INVERTED 1

#define CRSF_LINK_TIMEOUT_MS 500
#define CRSF_MODULE_ALIVE_TIMEOUT_MS 1500

// Parameter request behavior. ELRS answers a parameter request within a few
// milliseconds; EdgeTX Lua waits 500 ms only because its UI ticks slowly.
// A lost half-duplex request used to stall the helper for half a second, so
// keep the retry window short while still allowing for slow module loops.
#define CRSF_PARAM_FIELD_TIMEOUT_MS      150
#define CRSF_PARAM_MAX_RETRIES           3     // 无应答重试次数，超过后跳过该字段

// ELRS Model Match masks the model ID to 6 bits (0..63).
#define CRSF_MODEL_ID_MAX                63u
