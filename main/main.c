#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_task_wdt.h"

#include "crsf_driver.h"
#include "crsf_params.h"
#include "oled_view.h"
#include "user_config.h"
#include "key_adc.h"

static const char *TAG = "main";

// ---- CRSF 高优先级任务（类似 EdgeTX Mixer task）----
// 职责：只收发 CRSF 帧 + 喂狗。不做任何打印、UI 操作。
static TaskHandle_t s_crsf_task_handle = NULL;
static esp_timer_handle_t s_crsf_timer = NULL;

static void crsf_timer_callback(void *arg)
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

// ---- UI 低优先级任务（类似 EdgeTX Menus task）----
// 职责：处理 CRSF 事件打印、按键输入、OLED 刷新。
// 所有耗时的 log / display 操作都在这里，不影响收发循环。
static void ui_task(void *arg)
{
	oled_view_state_t oled_view;
	oled_view_init(&oled_view, GPIO_NUM_6, GPIO_NUM_5);

	QueueHandle_t evt_q = crsf_driver_get_event_queue();
	key_adc_dir_t last_dir = KEY_ADC_NONE;
	TickType_t last_adc_tick = 0;
	TickType_t last_oled_tick = 0;
	TickType_t last_down_baud_step_tick = 0;
	TickType_t down_baud_apply_due_tick = 0;
	uint32_t last_baudrate = crsf_driver_get_current_baudrate();
	uint8_t pending_baud_steps = 0;
	bool down_baud_apply_pending = false;

	while (1) {
		TickType_t now = xTaskGetTickCount();
		uint32_t current_baudrate = crsf_driver_get_current_baudrate();
		if (current_baudrate != last_baudrate) {
			const uint32_t period_ms = crsf_driver_get_current_period_ms();
			if (s_crsf_timer != NULL) {
				esp_err_t stop_err = esp_timer_stop(s_crsf_timer);
				if (stop_err != ESP_OK && stop_err != ESP_ERR_INVALID_STATE) {
					ESP_LOGW(TAG, "Failed to stop CRSF timer: 0x%x", (unsigned)stop_err);
				}
				esp_err_t start_err = esp_timer_start_periodic(s_crsf_timer, period_ms * 1000);
				if (start_err != ESP_OK) {
					ESP_LOGW(TAG, "Failed to start CRSF timer: 0x%x", (unsigned)start_err);
				} else {
					ESP_LOGI(TAG, "CRSF timer updated: baud=%lu period=%lums",
							 (unsigned long)current_baudrate,
							 (unsigned long)period_ms);
				}
			}
			last_baudrate = current_baudrate;
		}

		// --- 处理 CRSF 事件（打印、调试信息）---
		crsf_event_t evt;
		while (xQueueReceive(evt_q, &evt, 0) == pdTRUE) {
			switch (evt.type) {
			case CRSF_EVT_CONNECTED:
				ESP_LOGI(TAG, "TX connected");
				break;
			case CRSF_EVT_DISCONNECTED:
				ESP_LOGW(TAG, "TX disconnected");
				break;
			case CRSF_EVT_DEVICE_INFO: {
				const crsf_discovered_device_t *dev =
					crsf_driver_get_discovered_device_by_id(evt.data.u8);
				if (dev) {
					ESP_LOGI(TAG, "Device 0x%02X: %s | %s | FW %u.%u.%u | fldcnt=%u | is_elrs=%d",
						evt.data.u8,
						dev->device_name[0] ? dev->device_name : "(unknown)",
						dev->protocol[0]    ? dev->protocol    : "?",
						dev->fw_major, dev->fw_minor, dev->fw_revision,
						dev->fldcnt, dev->is_elrs);
				}
				break;
			}
			case CRSF_EVT_PARAMS_LOADED:
				ESP_LOGI(TAG, "Params loaded for device 0x%02X, printing...", evt.data.u8);
				// crsf_params_print_device 在低优先级任务里执行，不影响收发
				crsf_params_print_device(evt.data.u8);
				break;
			}
		}

		// --- 按键扫描（每 20ms）---
		if ((now - last_adc_tick) >= pdMS_TO_TICKS(20)) {
			last_adc_tick = now;
			key_adc_dir_t dir = key_adc_get();
			const key_adc_dir_t prev_dir = last_dir;
			if (dir != last_dir && dir != KEY_ADC_NONE) {
				ESP_LOGI(TAG, "KEY: %s", key_adc_dir_name(dir));
				if (dir == KEY_ADC_UP) {
					ESP_LOGI(TAG, "Trigger param load by UP key");
					crsf_driver_trigger_param_load();
				}
				last_dir = dir;
			}

			if (dir == KEY_ADC_DOWN) {
				const uint8_t max_steps = crsf_driver_get_baudrate_option_count();
				const TickType_t min_step_ticks =
					pdMS_TO_TICKS(KEY_DOWN_BAUD_STEP_INTERVAL_MS);
				const bool down_edge = (prev_dir != KEY_ADC_DOWN);
				const bool down_repeat = (last_down_baud_step_tick != 0) &&
					((now - last_down_baud_step_tick) >= min_step_ticks);

				if (down_edge || down_repeat) {
					pending_baud_steps++;
					const uint8_t preview_step = (uint8_t)(pending_baud_steps % max_steps);
					oled_view_show_baudrate(&oled_view, crsf_driver_preview_baudrate_from_current(preview_step), now);
					down_baud_apply_pending = true;
					down_baud_apply_due_tick = now + pdMS_TO_TICKS(KEY_DOWN_BAUD_STEP_INTERVAL_MS);
					last_down_baud_step_tick = now;
					ESP_LOGI(TAG, "Queue baud step: pending=%u",
							 (unsigned)pending_baud_steps);
				}
			}
		}

		if (down_baud_apply_pending && now >= down_baud_apply_due_tick) {
			const uint8_t max_steps = crsf_driver_get_baudrate_option_count();
			const uint8_t net_steps = (max_steps > 0) ? (pending_baud_steps % max_steps) : 0;
			if (net_steps > 0) {
				uint32_t req_baudrate = 0;
				uint32_t req_period_ms = 0;
				for (uint8_t i = 0; i < net_steps; i++) {
					crsf_driver_request_next_baudrate(&req_baudrate, &req_period_ms);
				}
				ESP_LOGI(TAG,
						 "Apply deferred baud switch: net_steps=%u target=%lu (period=%lums)",
						 (unsigned)net_steps,
						 (unsigned long)req_baudrate,
						 (unsigned long)req_period_ms);
			}

			pending_baud_steps = 0;
			down_baud_apply_pending = false;
		}

		// --- OLED 刷新（每 50ms）---
		if ((now - last_oled_tick) >= pdMS_TO_TICKS(OLED_UPDATE_INTERVAL_MS)) {
			last_oled_tick = now;
			const crsf_status_t *status = crsf_driver_get_status();
			oled_view_update(&oled_view, status, now);
		}

		// 让出 CPU，等待下一个事件或超时
		vTaskDelay(pdMS_TO_TICKS(10));
	}
}

void app_main(void)
{
	ESP_ERROR_CHECK(crsf_driver_init());
	ESP_ERROR_CHECK(key_adc_init());

	ESP_LOGI(TAG,
			 "CRSF TX started: uart=%d, pin=%d, baud=%d, period=%ums",
			 CRSF_UART_NUM,
			 CRSF_GPIO_TXRX,
			 (int)crsf_driver_get_current_baudrate(),
			 (unsigned)crsf_driver_get_current_period_ms());

	// ① CRSF 高优先级任务（prio=5，只收发，类似 EdgeTX Mixer prio=4）
	xTaskCreate(crsf_task, "crsf", 4096, NULL, 5, &s_crsf_task_handle);

	// ② UI 低优先级任务（prio=2，事件+按键+OLED，类似 EdgeTX Menus prio=1）
	xTaskCreate(ui_task, "ui", 4096, NULL, 2, NULL);

	// ③ esp_timer 精确周期定时器（类似 EdgeTX TIM12 硬件定时器）
	const esp_timer_create_args_t timer_args = {
		.callback = crsf_timer_callback,
		.arg = NULL,
		.dispatch_method = ESP_TIMER_ISR,
		.name = "crsf_tick",
	};
	ESP_ERROR_CHECK(esp_timer_create(&timer_args, &s_crsf_timer));
	ESP_ERROR_CHECK(esp_timer_start_periodic(s_crsf_timer, crsf_driver_get_current_period_ms() * 1000));

	ESP_LOGI(TAG, "Architecture: ISR(%ums)->crsf_task(prio5) | ui_task(prio2)",
			 (unsigned)crsf_driver_get_current_period_ms());
}
