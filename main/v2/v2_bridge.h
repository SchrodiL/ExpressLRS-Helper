#pragma once

#include <stdbool.h>

#include "esp_err.h"

// Starts the bridge task: radio side (GPIO7, CRSF2 416000 8N0.5 via RMT)
// <-> module side (GPIO0, standard CRSF 3.75M 8N1 via halfduplex_uart).
// The radio's 0xEE frames are forwarded unchanged to the module; module
// replies (0xC8 ...) are rewritten to 0xEA ... and transmitted back to the
// radio inside its reply window (after the ~800 us release, before the next
// channel frame).
esp_err_t v2_bridge_start(void);

// Settings mode: close RC forwarding and let the helper act as the CRSF
// master on the module bus (device ping / parameter read / write).
void v2_bridge_set_settings_mode(bool enable);
