#pragma once

#include <stdbool.h>
#include <stdint.h>

// Helper firmware update hotspot. The AP is only started on demand (idle
// with no RF module attached) and serves a single page with an upload form.
#define OTA_WIFI_SSID     "ELRS-HELPER"
#define OTA_WIFI_PASSWORD "elrshelper"
#define OTA_WIFI_ADDR     "10.0.0.1"

// Initialise WiFi/netif on first use, configure the AP and start the HTTP
// server. Returns false when the radio or the server could not be started.
bool ota_wifi_start(void);
void ota_wifi_stop(void);
bool ota_wifi_running(void);

// True while an image is being received/written; the UI locks meanwhile.
bool ota_wifi_busy(void);
// True after the image was accepted and the boot partition was switched.
bool ota_wifi_done(void);
// Reads and clears the failure latch (true once per failed upload).
bool ota_wifi_take_failed(void);
// 0..100 while uploading with a known length, -1 otherwise.
int ota_wifi_percent(void);
