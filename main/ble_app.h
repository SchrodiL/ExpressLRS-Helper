#pragma once

#include "esp_err.h"

/* Default BLE protocol PIN (decimal, sent as u32 LE in AUTH). */
#define BLE_APP_PIN 123456u

/*
 * Start the NimBLE peripheral GATT server implementing docs/ble-protocol.md
 * (advertised name "ELRS-Helper", command/response/telemetry characteristics).
 * Safe to call once after NVS, the CRSF driver, the UI and the bridge started.
 */
esp_err_t ble_app_start(void);
