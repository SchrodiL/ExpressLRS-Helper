#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "esp_err.h"

#define CRSF_CHANNELS_COUNT 16
#define CRSF_FRAME_MAX_LEN  26
#define CRSF_DISCOVERED_DEVICES_MAX 8

// ---- EdgeTX-style event queue ----
// crsf_task 只收发包；所有需要打印/UI 处理的事件通过此队列发给低优先级 ui_task

typedef enum {
	CRSF_EVT_CONNECTED,       // 模块上线
	CRSF_EVT_DISCONNECTED,    // 模块掉线
	CRSF_EVT_DEVICE_INFO,     // 收到设备信息（device_id 放在 data.u8）
	CRSF_EVT_PARAMS_LOADED,   // 参数加载完成（device_id 放在 data.u8）
} crsf_event_type_t;

typedef struct {
	crsf_event_type_t type;
	union {
		uint8_t u8;
	} data;
} crsf_event_t;

typedef struct {
	bool active;
	bool is_elrs;
	uint8_t device_id;
	uint8_t fldcnt;
	uint32_t serial_number;
	char device_name[32];
	char protocol[16];
	uint8_t fw_major;
	uint8_t fw_minor;
	uint8_t fw_revision;
} crsf_discovered_device_t;

typedef struct {
	bool connected;
	bool query_completed;
	bool device_info_ready;
	char device_name[32];
	char protocol[16];
	uint8_t fw_major;
	uint8_t fw_minor;
	uint8_t fw_revision;
	uint32_t rx_valid_frames;
	uint32_t rx_total_bytes;
	uint8_t active_device_id;
	uint8_t discovered_device_count;
} crsf_status_t;

esp_err_t crsf_driver_init(void);
const crsf_status_t *crsf_driver_get_status(void);
const crsf_discovered_device_t *crsf_driver_get_discovered_device_by_id(uint8_t device_id);
size_t crsf_driver_get_discovered_device_count(void);
const crsf_discovered_device_t *crsf_driver_get_discovered_device(size_t index);

// 获取事件队列（供 ui_task 消费）
QueueHandle_t crsf_driver_get_event_queue(void);

size_t crsf_build_rc_frame(const uint16_t channels[CRSF_CHANNELS_COUNT],
							  uint8_t out[CRSF_FRAME_MAX_LEN]);
size_t crsf_build_model_id_frame(uint8_t model_id, uint8_t out[10]);
size_t crsf_build_ping_frame(uint8_t out[6]);
size_t crsf_driver_build_rc_frame_current(uint8_t out[CRSF_FRAME_MAX_LEN]);

void crsf_driver_set_channel_value(uint8_t channel_index, uint16_t value);
void crsf_driver_set_channels(const uint16_t channels[CRSF_CHANNELS_COUNT]);
void crsf_driver_get_channels(uint16_t out[CRSF_CHANNELS_COUNT]);
void crsf_driver_set_model_id(uint8_t model_id);
uint8_t crsf_driver_get_model_id(void);

int crsf_driver_send_frame_blocking(const uint8_t *buf, size_t len);
void crsf_driver_poll_rx(void);

const crsf_status_t *crsf_driver_poll_and_handle_link(void);
void crsf_driver_run_tx_step(TickType_t now);
const crsf_status_t *crsf_driver_poll_and_process_replies(TickType_t now_after_tx);

bool crsf_driver_trigger_param_load(void);

bool crsf_driver_request_next_baudrate(uint32_t *out_baudrate, uint32_t *out_period_ms);
uint32_t crsf_driver_get_current_baudrate(void);
uint32_t crsf_driver_get_current_period_ms(void);
uint8_t crsf_driver_get_baudrate_option_count(void);
uint32_t crsf_driver_preview_baudrate_from_current(uint8_t step_offset);
