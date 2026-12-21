#pragma once

#include "esp_err.h"

/* Default BLE protocol PIN (decimal, sent as u32 LE in AUTH). */
#define BLE_APP_PIN 123456u

/*
 * Start the NimBLE peripheral GATT server implementing docs/ble-protocol.md
 * (advertised name "ELRS-Helper", command/response/telemetry characteristics).
 * Safe to call once after NVS, the CRSF driver, the UI and the bridge started,
 * and again after ble_app_stop().
 */
esp_err_t ble_app_start(void);

/*
 * Stop the NimBLE host and controller, delete the BLE application task and
 * release their heap for the OTA hotspot. Call from a task other than the BLE
 * app task; ble_app_start() resumes advertising afterwards. Safe when
 * already stopped (returns ESP_OK). Returns an error without stopping when
 * the host or BLE task cannot be quiesced.
 */
esp_err_t ble_app_stop(void);
