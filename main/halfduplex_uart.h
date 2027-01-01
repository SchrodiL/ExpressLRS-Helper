#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t halfduplex_uart_init(void);
uint32_t halfduplex_uart_get_baudrate(void);
// Reconfigure the module-side line at runtime (TBS 400k / ELRS 3.75M probe).
// Waits for TX idle, flushes stale RX bytes and reconnects the GPIO matrix.
esp_err_t halfduplex_uart_set_line_config(uint32_t baud, bool inverted);
int halfduplex_uart_send_blocking(const uint8_t *buf, size_t len);
int halfduplex_uart_read_bytes(uint8_t *buf, size_t max_len);
void halfduplex_uart_flush_input(void);
// Block until the UART driver reports an RX/line event. Used by a helper task
// to wake the bridge task as soon as module bytes arrive instead of polling.
bool halfduplex_uart_wait_event(void);
