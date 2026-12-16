#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t halfduplex_uart_init(void);
esp_err_t halfduplex_uart_set_baudrate(uint32_t baudrate);
uint32_t halfduplex_uart_get_baudrate(void);
int halfduplex_uart_send_blocking(const uint8_t *buf, size_t len);
int halfduplex_uart_read_bytes(uint8_t *buf, size_t max_len);

// Line polarity. S.Port (external module bay single wire) is inverted.
bool halfduplex_uart_get_inverted(void);

// Change the line polarity at runtime (used by the CRSF2 telemetry test
// firmware). The bus must be idle / in RX when this is called.
void halfduplex_uart_set_inverted(bool inverted);
