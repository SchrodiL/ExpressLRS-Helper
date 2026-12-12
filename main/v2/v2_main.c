#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "esp_task_wdt.h"
#include "nvs_flash.h"

#include "board.h"
#include "crsf_driver.h"
#include "halfduplex_uart.h"
#include "user_config.h"

#include "v2_assets.h"
#include "v2_config.h"
#include "v2_font.h"
#include "v2_key.h"
#include "v2_theme.h"
#include "v2_ui.h"

static const char *TAG = "main_v2";

static TaskHandle_t s_crsf_task_handle = NULL;
static esp_timer_handle_t s_crsf_timer = NULL;

// Runs in ISR context (ESP_TIMER_ISR) and may fire while the flash cache is
// disabled during an NVS/partition write, so it must live in IRAM.
static void IRAM_ATTR crsf_timer_callback(void *arg)
{
	BaseType_t higher_woken = pdFALSE;
	vTaskNotifyGiveFromISR(s_crsf_task_handle, &higher_woken);
	portYIELD_FROM_ISR(higher_woken);
}

static void crsf_task(void *arg)
{
	esp_task_wdt_add(NULL);

	while (1) {
		ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50));

		TickType_t now = xTaskGetTickCount();
		(void)crsf_driver_poll_and_handle_link();
		crsf_driver_run_tx_step(now);
		(void)crsf_driver_poll_and_process_replies(xTaskGetTickCount());

		esp_task_wdt_reset();
	}
}

void board_app_main(void)
{
	// Profile slots live in NVS; initialise it before the UI can touch them.
	esp_err_t nvs = nvs_flash_init();
	if (nvs == ESP_ERR_NVS_NO_FREE_PAGES || nvs == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		ESP_ERROR_CHECK(nvs_flash_erase());
		nvs = nvs_flash_init();
	}
	ESP_ERROR_CHECK(nvs);

	ESP_ERROR_CHECK(crsf_driver_init());
	ESP_ERROR_CHECK(v2_key_init());

	// Decide the boot mode before the CRSF task can transmit its first frame,
	// otherwise a bypass/listen boot would leak one ModelID frame.
	gpio_config_t mode_cfg = {
		.pin_bit_mask = 1ULL << V2_MODE_GPIO,
		.mode = GPIO_MODE_INPUT,
		.pull_up_en = GPIO_PULLUP_ENABLE,
		.pull_down_en = GPIO_PULLDOWN_DISABLE,
		.intr_type = GPIO_INTR_DISABLE,
	};
	ESP_ERROR_CHECK(gpio_config(&mode_cfg));
	ESP_LOGI(TAG, "mode gpio IO%d level=%d (bypass=%d)",
	         V2_MODE_GPIO, gpio_get_level(V2_MODE_GPIO), V2_MODE_BYPASS_LEVEL);
	if (gpio_get_level(V2_MODE_GPIO) == V2_MODE_BYPASS_LEVEL) {
		crsf_driver_set_listen_only(true);
		halfduplex_uart_set_baudrate(V2_LISTEN_BAUDRATE);
	}

	ESP_LOGI(TAG,
	         "ELRS helper V2: uart=%d pin=%d baud=%d polarity=%s",
	         CRSF_UART_NUM, CRSF_GPIO_TXRX,
	         (int)crsf_driver_get_current_baudrate(),
	         halfduplex_uart_get_inverted() ? "inverted (S.Port)" : "normal");

	xTaskCreate(crsf_task, "crsf", 4096, NULL, 5, &s_crsf_task_handle);

	const esp_timer_create_args_t timer_args = {
		.callback = crsf_timer_callback,
		.arg = NULL,
		.dispatch_method = ESP_TIMER_ISR,
		.name = "crsf_tick",
	};
	ESP_ERROR_CHECK(esp_timer_create(&timer_args, &s_crsf_timer));
	ESP_ERROR_CHECK(esp_timer_start_periodic(s_crsf_timer,
	                                         crsf_driver_get_current_period_ms() * 1000));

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

	// A freshly flashed OTA image boots in PENDING_VERIFY when rollback is
	// enabled; confirm it once the display and the tasks came up.
	if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
		ESP_LOGI(TAG, "OTA image marked valid");
	}

	ESP_LOGI(TAG, "tasks started: crsf(prio5) + ui(prio2)");
}
