#pragma once

#include <stdbool.h>

#include "esp_err.h"

// Starts the bridge task: radio side (GPIO7, CRSF2 416000 8N0.5 via RMT)
// <-> module side (GPIO0, standard CRSF 3.75M 8N1 via halfduplex_uart).
// The radio's 0xEE frames are forwarded unchanged to the module; module
// replies (0xC8 ...) are rewritten to 0xEA ... and transmitted back to the
// radio inside its reply window (after the ~800 us release, before the next
// channel frame). 0x14 link-stat replies are additionally translated from
// standard CRSF signed RSSI bytes to CRSF2/PL18 0..100 values linearized over
// the current RF mode's sensitivity range (one sensitivity table shared by
// all ELRS firmware versions; active antenna mirrored to offset 1, CRC
// recomputed).
esp_err_t v2_bridge_start(void);

// Local-UI CONFIG session request: lets the helper act as a CRSF config host
// on the module bus (parameter read/write, MODEL ID, binding, etc.) while the
// bridge keeps forwarding RC frames and module telemetry. Helper frames are
// injected in free UART gaps. Returns true when accepted; enabling fails
// (false) while BLE owns config or OTA is claimed.
bool v2_bridge_set_settings_mode(bool enable);

// BLE-owned CONFIG session. It is an independent request from the local UI:
// settings_req = UI request || BLE request. Entering refuses (returns false)
// while the physical UI owns or has requested a CONFIG session, or while OTA
// is claimed. While BLE owns config, v2_bridge_ble_config_active() is true so
// the UI can block its own settings/OTA entry gestures. RC forwarding remains
// active in either owner's CONFIG session.
bool v2_bridge_ble_config_enter(void);
void v2_bridge_ble_config_exit(void);
bool v2_bridge_ble_config_active(void);

// Helper OTA Wi-Fi mode claim, mutually exclusive with BLE config and local
// CONFIG session. Claimed before starting the hotspot and released when leaving
// the OTA page. Returns false while another owner is active.
bool v2_bridge_ota_enter(void);
void v2_bridge_ota_exit(void);
bool v2_bridge_ota_active(void);

// True while the bridge task has actually entered a CONFIG session (either
// owner). RC forwarding is not paused by this state.
bool v2_bridge_settings_active(void);
