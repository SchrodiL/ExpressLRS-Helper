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
	uint8_t uid[6];          // ELRS 4.1+ UID read over MSP-over-CRSF
	bool uid_valid;
	uint32_t rx_valid_frames;
	uint32_t rx_total_bytes;
	uint8_t active_device_id;
	uint8_t discovered_device_count;
} crsf_status_t;

// CRSF link statistics frame (0x14), as sent by the TX module to the handset.
typedef struct {
	bool valid;
	uint8_t uplink_rssi1;   // positive dBm magnitude, 0 = no signal
	uint8_t uplink_rssi2;
	uint8_t uplink_lq;      // 0..100
	int8_t uplink_snr;
	uint8_t active_antenna; // 0/1
	uint8_t rf_mode;        // CRSF RF mode index
	uint8_t tx_power;       // CRSF power index
	uint8_t downlink_rssi;
	uint8_t downlink_lq;
	int8_t downlink_snr;
	TickType_t last_tick;
} crsf_link_stats_t;

// Passive monitor counters. Populated from every valid frame on the wire,
// including frames the helper did not send (bypass/listen mode).
typedef struct {
	uint32_t radio_frames;    // dest 0xEE: radio -> module
	uint32_t module_frames;   // dest 0xEA: module -> radio
	uint32_t other_frames;
	uint32_t crc_errors;
	uint32_t total_frames;
	TickType_t last_radio_tick;
	TickType_t last_module_tick;
	bool channels_valid;
	uint16_t channels[CRSF_CHANNELS_COUNT];
	uint8_t last_frame[64];
	uint8_t last_len;
	uint8_t last_dest;
	uint8_t last_type;
} crsf_monitor_t;

// ELRS status frame (0x2E): module -> handset, sent on request (param 0 = 0).
typedef struct {
	bool valid;
	bool connected;       // bit0: module has an RF link with the receiver
	bool model_mismatch;  // bit2
	bool armed;           // bit3
	uint8_t flags;
	uint8_t pkts_bad;
	uint16_t pkts_good;
	char message[24];
	TickType_t last_tick;
} crsf_elrs_status_t;

esp_err_t crsf_driver_init(void);
// CRSF-task internal view (not thread safe). UI tasks must use the snapshots below.
const crsf_status_t *crsf_driver_get_status(void);
// Thread-safe copy of the status for the UI task.
void crsf_driver_get_status_snapshot(crsf_status_t *out);
// CRSF-task internal view (not thread safe).
const crsf_discovered_device_t *crsf_driver_get_discovered_device_by_id(uint8_t device_id);
// Thread-safe copy of a discovered device for the UI task.
bool crsf_driver_get_discovered_device_snapshot(uint8_t device_id, crsf_discovered_device_t *out);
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
// Update the model ID and send the 0x32 model frame on the next TX slot.
void crsf_driver_send_model_id(uint8_t model_id);

int crsf_driver_send_frame_blocking(const uint8_t *buf, size_t len);
void crsf_driver_poll_rx(void);

const crsf_status_t *crsf_driver_poll_and_handle_link(void);
void crsf_driver_run_tx_step(TickType_t now);
const crsf_status_t *crsf_driver_poll_and_process_replies(TickType_t now_after_tx);

bool crsf_driver_trigger_param_load(void);

// Bypass/listen mode (SW3): the radio drives SPORTI/SPORTO directly, so the
// MCU must stay in RX and never transmit on the shared single wire.
void crsf_driver_set_listen_only(bool enable);
bool crsf_driver_is_listen_only(void);

// Link statistics / passive monitor snapshots for the UI task.
void crsf_driver_get_link_stats_snapshot(crsf_link_stats_t *out);
void crsf_driver_get_monitor_snapshot(crsf_monitor_t *out);

// ELRS status (0x2E). Request it with a parameter-0 write of value 0.
bool crsf_driver_request_elrs_status(void);

// ELRS 4.1+ MSP-over-CRSF endpoint: read the receiver UID (reply lands in
// crsf_status_t.uid) and set the binding phrase (6 raw bytes). Both frames
// are queued and sent at the next CRSF slot, like parameter writes.
bool crsf_driver_request_uid(void);
bool crsf_driver_set_bind_phrase(const char *phrase, size_t len);
void crsf_driver_get_elrs_status_snapshot(crsf_elrs_status_t *out);

// Queue a 0x2D parameter write for the next CRSF slot.
bool crsf_driver_write_param(uint8_t device_id, uint8_t field_id,
                             const uint8_t *value, size_t len);

bool crsf_driver_request_next_baudrate(uint32_t *out_baudrate, uint32_t *out_period_ms);
uint32_t crsf_driver_get_current_baudrate(void);
uint32_t crsf_driver_get_current_period_ms(void);
uint8_t crsf_driver_get_baudrate_option_count(void);
uint32_t crsf_driver_preview_baudrate_from_current(uint8_t step_offset);
