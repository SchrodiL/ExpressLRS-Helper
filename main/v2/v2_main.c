#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "nvs_flash.h"

#include "ble_app.h"
#include "crsf_driver.h"
#include "halfduplex_uart.h"
#include "user_config.h"

#include "v2_assets.h"
#include "v2_bridge.h"
#include "v2_config.h"
#include "v2_font.h"
#include "v2_key.h"
#include "v2_theme.h"
#include "v2_ui.h"

static const char *TAG = "main_v2";

void v2_app_main(void)
{
	// Profile slots live in NVS; initialise it before the UI can touch them.
	esp_err_t nvs = nvs_flash_init();
	if (nvs == ESP_ERR_NVS_NO_FREE_PAGES || nvs == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		ESP_ERROR_CHECK(nvs_flash_erase());
		nvs = nvs_flash_init();
	}
	ESP_ERROR_CHECK(nvs);

	// Module side: GPIO0 half-duplex UART, standard CRSF 3.75M inverted 8N1.
	ESP_ERROR_CHECK(crsf_driver_init());
	ESP_ERROR_CHECK(v2_key_init());

	ESP_LOGI(TAG,
	         "ELRS helper V2 bridge: module IO%d %lu 8N1 | radio IO%d %d 8N0.5",
	         CRSF_GPIO_TXRX, (unsigned long)crsf_driver_get_current_baudrate(),
	         V2_RADIO_GPIO, V2_RADIO_BAUDRATE);

	// The assets partition is optional: a blank or invalid blob only means the
	// UI falls back to its built-in look, so never abort the boot here.
	if (!v2_assets_init()) {
		ESP_LOGW(TAG, "assets partition missing or invalid; using built-in look");
	}

	// After the assets: the theme lives in that partition, and a missing or
	// invalid entry only means the built-in defaults stay installed.
	v2_theme_init();
	// Apply the theme font before the first draw. 0xFF means "built-in".
	if (v2_theme_font_index() != 0xFF) {
		if (!v2_font_set_active(v2_theme_font_index())) {
			ESP_LOGW(TAG, "theme font %u rejected; using built-in",
			         (unsigned)v2_theme_font_index());
		}
	}

	v2_ui_start();
	ESP_ERROR_CHECK(v2_bridge_start());

	const uint32_t heap_before_ble = esp_get_free_heap_size();
	ESP_LOGI(TAG, "free heap before BLE: %lu bytes",
	         (unsigned long)heap_before_ble);
	const esp_err_t ble_err = ble_app_start();
	if (ble_err != ESP_OK) {
		ESP_LOGE(TAG, "BLE start failed: %s", esp_err_to_name(ble_err));
	}
	const uint32_t heap_after_ble = esp_get_free_heap_size();
	ESP_LOGI(TAG, "free heap after BLE: %lu bytes (delta %ld)",
	         (unsigned long)heap_after_ble,
	         (long)heap_after_ble - (long)heap_before_ble);

	// A freshly flashed OTA image boots in PENDING_VERIFY when rollback is
	// enabled; confirm it once the display and the tasks came up.
	if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
		ESP_LOGI(TAG, "OTA image marked valid");
	}

	ESP_LOGI(TAG, "tasks started: bridge(prio6) + ui(prio2)");
}
