#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

// Radio-side link (SPORTI, PL18 Ultra CRSF2) on V2_RADIO_GPIO.
// Hardware RMT RX/TX implementing 416000 baud, 8N0.5, non-inverted, with
// half-duplex output release between frames.
esp_err_t v2_radio_link_init(void);

// Called from the owner task. Returns a complete, CRC-valid CRSF frame when
// the RMT RX job finished since the last call (and re-arms reception).
bool v2_radio_link_poll_rx(uint8_t out[64], size_t *out_len, int64_t *done_us);

// Pre-build the RMT TX symbols for one CRSF frame without driving the line.
// Call before waiting for a half-duplex reply window, then send the prepared
// frame with v2_radio_link_send_prepared() when the window opens.
bool v2_radio_link_prepare_tx(const uint8_t *frame, size_t len);
bool v2_radio_link_send_prepared(void);

// Transmit one CRSF frame as 8N0.5. Stops RMT RX while driving the line and
// releases the pad (input + pull-up) before returning.
bool v2_radio_link_send(const uint8_t *frame, size_t len);

// Diagnostic counters: completed RMT bursts seen on the line and bursts that
// failed framing/CRC validation.
void v2_radio_link_get_rx_counters(uint32_t *events, uint32_t *bad);
