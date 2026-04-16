#include "crsf_driver.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "esp_log.h"

#include "halfduplex_uart.h"
#include "user_config.h"
#include "crsf_params.h"

static const char *TAG = "crsf_tx";

// EdgeTX-aligned CRSF baudrate options and frame periods (ms).
static const uint32_t CRSF_BAUDRATE_TABLE[] = {115200, 400000, 921600, 1870000, 3750000, 5250000};
static const uint8_t CRSF_PERIOD_TABLE[] = {16, 4, 2, 2, 2, 2};

static uint32_t crsf_get_period_ms_for_baud(uint32_t baudrate)
{
	for (size_t i = 0; i < sizeof(CRSF_BAUDRATE_TABLE) / sizeof(CRSF_BAUDRATE_TABLE[0]); i++) {
		if (baudrate == CRSF_BAUDRATE_TABLE[i]) return CRSF_PERIOD_TABLE[i];
	}
	return 20;
}

// Align with ELRS Lua: fieldTimeout = time + (deviceIsELRS_TX and 50 or 500)
// getTime() unit is 10ms => ELRS=500ms, non-ELRS=5000ms.
static uint32_t crsf_get_param_field_timeout_ms(bool device_known, bool is_elrs)
{
	if (device_known) {
		return is_elrs ? CRSF_PARAM_FIELD_TIMEOUT_MS_ELRS
		               : CRSF_PARAM_FIELD_TIMEOUT_MS_TBS;
	}
	// Before device identity is known, default to ELRS cadence.
	return CRSF_PARAM_FIELD_TIMEOUT_MS_ELRS;
}

#define CRSF_ADDRESS_SOURCE_RADIO 0xEA
#define CRSF_ADDRESS_DEST_MODULE  0xEE
#define CRSF_ADDRESS_BROADCAST    0x00
#define CRSF_UART_SYNC            0xC8

#define CRSF_FRAMETYPE_RC          0x16
#define CRSF_FRAMETYPE_PING        0x28
#define CRSF_FRAMETYPE_DEVICE_INFO 0x29
#define CRSF_FRAMETYPE_PARAM_RESPONSE 0x2B
#define CRSF_FRAMETYPE_PARAM_REQUEST  0x2C
#define CRSF_FRAMETYPE_COMMAND     0x32

#define CRSF_SUBCMD           0x10
#define CRSF_CMD_MODEL_SELECT 0x05

#define CRSF_FRAME_LEN_RC   24
#define CRSF_RC_PAYLOAD_LEN 22
#define CRSF_RX_POLL_CHUNK  64
#define CRSF_RX_ACCUM_SIZE  256

typedef enum {
	CRSF_FRAME_MODELID = 0,
	CRSF_FRAME_MODELID_SENT,
} crsf_init_counter_t;

typedef struct {
	crsf_init_counter_t init_counter;
	bool modelid_waiting_reply;
	uint32_t modelid_reply_base;
	TickType_t modelid_sent_tick;
	bool ping_waiting_reply;
	uint32_t ping_reply_base;
	TickType_t ping_sent_tick;
} crsf_soft_init_state_t;

typedef struct {
	bool module_alive;
	uint8_t model_id;
	uint8_t rc_frame[CRSF_FRAME_MAX_LEN];
	uint8_t model_id_frame[10];
	uint8_t ping_frame[6];
	size_t model_id_len;
	size_t ping_len;
	crsf_soft_init_state_t soft_init;
	uint32_t param_request_counter;
	uint8_t param_request_field_id;
	uint8_t param_request_chunk;
	TickType_t param_load_start_tick;
	bool param_load_enabled;
	bool param_load_started;
	bool param_response_seen;
	bool param_waiting_response;
	uint8_t param_retry_count;
	TickType_t param_last_request_tick;
	uint16_t pending_param_count;
	bool initial_query_initialized;
	uint32_t current_baudrate;
	uint8_t baudrate_index;
	bool baudrate_change_pending;
	uint8_t pending_baudrate_index;
} crsf_runtime_state_t;

static crsf_status_t g_status;
static uint16_t g_channels[CRSF_CHANNELS_COUNT];
static crsf_discovered_device_t g_discovered_devices[CRSF_DISCOVERED_DEVICES_MAX];
static size_t g_discovered_device_count = 0;
static TickType_t g_last_valid_rx_tick = 0;
static TickType_t g_last_alive_rx_tick = 0;
static crsf_runtime_state_t g_runtime;
static portMUX_TYPE g_runtime_lock = portMUX_INITIALIZER_UNLOCKED;

// 事件队列：crsf_task 只收发包，其余事件投递到此队列供 ui_task 消费
#define CRSF_EVENT_QUEUE_LEN 8
static QueueHandle_t g_event_queue = NULL;

QueueHandle_t crsf_driver_get_event_queue(void)
{
	return g_event_queue;
}

static void crsf_push_event(crsf_event_type_t type, uint8_t data_u8)
{
	if (!g_event_queue) return;
	crsf_event_t evt = { .type = type, .data.u8 = data_u8 };
	// 非阻塞投递；队列满时丢弃（ui_task 太慢处理时不阻塞收发循环）
	xQueueSend(g_event_queue, &evt, 0);
}

static void crsf_clear_discovered_devices(void)
{
	memset(g_discovered_devices, 0, sizeof(g_discovered_devices));
	g_discovered_device_count = 0;
	g_status.discovered_device_count = 0;
	g_status.active_device_id = 0;
}

static crsf_discovered_device_t *crsf_get_or_add_discovered_device(uint8_t device_id)
{
	for (size_t i = 0; i < g_discovered_device_count; i++) {
		if (g_discovered_devices[i].active && g_discovered_devices[i].device_id == device_id) {
			return &g_discovered_devices[i];
		}
	}

	if (g_discovered_device_count >= CRSF_DISCOVERED_DEVICES_MAX) {
		return NULL;
	}

	crsf_discovered_device_t *device = &g_discovered_devices[g_discovered_device_count++];
	memset(device, 0, sizeof(*device));
	device->active = true;
	device->device_id = device_id;
	g_status.discovered_device_count = (uint8_t)g_discovered_device_count;
	return device;
}

static const crsf_discovered_device_t *crsf_get_discovered_device_by_id(uint8_t device_id)
{
	for (size_t i = 0; i < g_discovered_device_count; i++) {
		if (g_discovered_devices[i].active && g_discovered_devices[i].device_id == device_id) {
			return &g_discovered_devices[i];
		}
	}
	return NULL;
}

static void crsf_runtime_refresh_model_id_frame(void)
{
	g_runtime.model_id_len = crsf_build_model_id_frame(g_runtime.model_id, g_runtime.model_id_frame);
}

static size_t crsf_get_baudrate_table_size(void)
{
	return sizeof(CRSF_BAUDRATE_TABLE) / sizeof(CRSF_BAUDRATE_TABLE[0]);
}

static uint8_t crsf_find_baudrate_index(uint32_t baudrate)
{
	const size_t table_size = crsf_get_baudrate_table_size();
	for (size_t i = 0; i < table_size; i++) {
		if (CRSF_BAUDRATE_TABLE[i] == baudrate) {
			return (uint8_t)i;
		}
	}
	return 0;
}

static uint8_t crsf_crc8(const uint8_t *data, uint32_t len)
{
	uint8_t crc = 0;
	for (uint32_t i = 0; i < len; i++) {
		crc ^= data[i];
		for (uint8_t bit = 0; bit < 8; bit++) {
			crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0xD5) : (uint8_t)(crc << 1);
		}
	}
	return crc;
}

static uint8_t crsf_crc8_ba(const uint8_t *data, uint32_t len)
{
	uint8_t crc = 0;
	for (uint32_t i = 0; i < len; i++) {
		crc ^= data[i];
		for (uint8_t bit = 0; bit < 8; bit++) {
			crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0xBA) : (uint8_t)(crc << 1);
		}
	}
	return crc;
}

static uint16_t crsf_channel_sanitize(uint16_t value)
{
	return (uint16_t)(value & 0x07FFU);
}

static void crsf_pack_channels(const uint16_t channels[CRSF_CHANNELS_COUNT],
							   uint8_t payload[CRSF_RC_PAYLOAD_LEN])
{
	memset(payload, 0, CRSF_RC_PAYLOAD_LEN);

	uint32_t bit_index = 0;
	for (int ch = 0; ch < CRSF_CHANNELS_COUNT; ch++) {
		uint16_t v = channels[ch] & 0x07FF;
		for (int b = 0; b < 11; b++) {
			if (v & (1U << b)) {
				uint32_t out_bit = bit_index + (uint32_t)b;
				payload[out_bit / 8U] |= (uint8_t)(1U << (out_bit % 8U));
			}
		}
		bit_index += 11U;
	}
}

size_t crsf_build_rc_frame(const uint16_t channels[CRSF_CHANNELS_COUNT],
						  uint8_t out[CRSF_FRAME_MAX_LEN])
{
	uint8_t payload[CRSF_RC_PAYLOAD_LEN];
	crsf_pack_channels(channels, payload);

	out[0] = CRSF_ADDRESS_DEST_MODULE;
	out[1] = CRSF_FRAME_LEN_RC;
	out[2] = CRSF_FRAMETYPE_RC;
	memcpy(&out[3], payload, CRSF_RC_PAYLOAD_LEN);
	out[25] = crsf_crc8(&out[2], 1 + CRSF_RC_PAYLOAD_LEN);
	return 26;
}

size_t crsf_driver_build_rc_frame_current(uint8_t out[CRSF_FRAME_MAX_LEN])
{
	return crsf_build_rc_frame(g_channels, out);
}

void crsf_driver_set_channel_value(uint8_t channel_index, uint16_t value)
{
	if (channel_index >= CRSF_CHANNELS_COUNT) {
		return;
	}

	g_channels[channel_index] = crsf_channel_sanitize(value);
}

void crsf_driver_set_channels(const uint16_t channels[CRSF_CHANNELS_COUNT])
{
	if (!channels) {
		return;
	}

	for (int i = 0; i < CRSF_CHANNELS_COUNT; i++) {
		g_channels[i] = crsf_channel_sanitize(channels[i]);
	}
}

void crsf_driver_get_channels(uint16_t out[CRSF_CHANNELS_COUNT])
{
	if (!out) {
		return;
	}

	memcpy(out, g_channels, sizeof(g_channels));
}

size_t crsf_build_model_id_frame(uint8_t model_id, uint8_t out[10])
{
	out[0] = CRSF_UART_SYNC;
	out[1] = 8;
	out[2] = CRSF_FRAMETYPE_COMMAND;
	out[3] = CRSF_ADDRESS_DEST_MODULE;
	out[4] = CRSF_ADDRESS_SOURCE_RADIO;
	out[5] = CRSF_SUBCMD;
	out[6] = CRSF_CMD_MODEL_SELECT;
	out[7] = model_id;
	out[8] = crsf_crc8_ba(&out[2], 6);
	out[9] = crsf_crc8(&out[2], 7);
	return 10;
}

size_t crsf_build_ping_frame(uint8_t out[6])
{
	out[0] = CRSF_UART_SYNC;
	out[1] = 4;
	out[2] = CRSF_FRAMETYPE_PING;
	out[3] = CRSF_ADDRESS_BROADCAST;
	out[4] = CRSF_ADDRESS_SOURCE_RADIO;
	out[5] = crsf_crc8(&out[2], 3);
	return 6;
}

static bool crsf_is_valid_header(uint8_t b)
{
	return b == CRSF_UART_SYNC || b == CRSF_ADDRESS_SOURCE_RADIO ||
		   b == CRSF_ADDRESS_DEST_MODULE || b == 0xEC || b == CRSF_ADDRESS_BROADCAST;
}

typedef struct {
	char device_name[32];
	char protocol[16];
	uint8_t protocol_raw[4];
	uint8_t fldcnt;
	uint32_t serial_number;
	uint8_t fw_major;
	uint8_t fw_minor;
	uint8_t fw_revision;
} crsf_device_info_t;

static void crsf_format_protocol(const uint8_t raw[4], char out[16])
{
	if (memcmp(raw, "ELRS", 4) == 0) {
		out[0] = 'E';
		out[1] = 'L';
		out[2] = 'R';
		out[3] = 'S';
		out[4] = '\0';
		return;
	}

	const uint32_t serial =
		((uint32_t)raw[0] << 24) |
		((uint32_t)raw[1] << 16) |
		((uint32_t)raw[2] << 8) |
		((uint32_t)raw[3]);

	// 按用户需求：非 ELRS 统一显示为 TBS + 序列号
	(void)snprintf(out, 16, "TBS:%08lX", (unsigned long)serial);
}

static bool crsf_parse_device_info(const uint8_t *frame,
						   size_t frame_len,
						   crsf_device_info_t *info)
{
	if (!frame || !info || frame_len < 20 || frame[2] != CRSF_FRAMETYPE_DEVICE_INFO) {
		return false;
	}

	const uint8_t payload_len = frame[1];
	if (payload_len < 18 || frame_len < (size_t)payload_len + 2U) {
		return false;
	}

	uint8_t name_size = (uint8_t)(payload_len - 18U);
	if (name_size > 31U) {
		name_size = 31U;
	}

	memset(info, 0, sizeof(*info));
	memcpy(info->device_name, &frame[5], name_size);
	memcpy(info->protocol_raw, &frame[5 + name_size], 4U);
	crsf_format_protocol(info->protocol_raw, info->protocol);
	
	// 序列号按大端解析，避免平台字节序差异
	info->serial_number =
		((uint32_t)info->protocol_raw[0] << 24) |
		((uint32_t)info->protocol_raw[1] << 16) |
		((uint32_t)info->protocol_raw[2] << 8) |
		((uint32_t)info->protocol_raw[3]);
	
	// Extract fldcnt from offset + 12 (following EdgeTX pattern)
	const size_t offset = 5 + name_size;
	if (offset + 12 < frame_len) {
		info->fldcnt = frame[offset + 12];
		ESP_LOGD(TAG, "fldcnt raw byte at offset %u: 0x%02X (%u)", offset + 12, info->fldcnt, info->fldcnt);
	} else {
		ESP_LOGW(TAG, "fldcnt not available: offset+12=%u, frame_len=%u", offset + 12, (unsigned)frame_len);
	}
	
	info->fw_major = frame[14 + name_size];
	info->fw_minor = frame[15 + name_size];
	info->fw_revision = frame[16 + name_size];
	return true;
}

static void crsf_parse_device_info_to_status(const uint8_t *frame, size_t frame_len)
{
	crsf_device_info_t info;
	const uint8_t device_id = frame[4];

	if (!crsf_parse_device_info(frame, frame_len, &info)) {
		return;
	}

	ESP_LOGI(TAG, "Device info frame: id=0x%02X name=%s fldcnt=%u serial=0x%08lX", 
			device_id, info.device_name, info.fldcnt, (unsigned long)info.serial_number);

	// Update discovered device table (always, for all devices)
	crsf_discovered_device_t *device = crsf_get_or_add_discovered_device(device_id);
	if (device) {
		memcpy(device->device_name, info.device_name, sizeof(device->device_name));
		memcpy(device->protocol, info.protocol, sizeof(device->protocol));
		device->fldcnt = info.fldcnt;
		device->serial_number = info.serial_number;
		device->fw_major = info.fw_major;
		device->fw_minor = info.fw_minor;
		device->fw_revision = info.fw_revision;
		// ELRS 判断仅用于能力分支，protocol 显示始终使用模块原始回传
		device->is_elrs = (memcmp(info.protocol_raw, "ELRS", 4) == 0);
		
		ESP_LOGD(TAG, "Device 0x%02X stored: fldcnt=%u is_elrs=%d", device_id, device->fldcnt, device->is_elrs);
	}

	// Only update current status for the main module (device_id == 0xEE)
	if (device_id != CRSF_ADDRESS_DEST_MODULE) {
		ESP_LOGD(TAG, "Skipping status update for non-main device 0x%02X", device_id);
		return;
	}

	memcpy(g_status.device_name, info.device_name, sizeof(g_status.device_name));
	memcpy(g_status.protocol, info.protocol, sizeof(g_status.protocol));
	g_status.fw_major = info.fw_major;
	g_status.fw_minor = info.fw_minor;
	g_status.fw_revision = info.fw_revision;
	g_status.device_info_ready = true;
	g_status.active_device_id = device_id;
}

static void crsf_consume_rx_bytes(const uint8_t *data, size_t count)
{
	static uint8_t accum[CRSF_RX_ACCUM_SIZE];
	static size_t accum_start = 0;
	static size_t accum_len = 0;

	if (count == 0) {
		return;
	}

	if (accum_start + accum_len + count > sizeof(accum)) {
		if (accum_len > 0 && accum_start > 0) {
			memmove(accum, &accum[accum_start], accum_len);
		}
		accum_start = 0;
	}

	if (accum_start + accum_len + count > sizeof(accum)) {
		ESP_LOGW(TAG, "RX accum overflow, dropping buffered bytes");
		accum_start = 0;
		accum_len = 0;
	}

	memcpy(&accum[accum_start + accum_len], data, count);
	accum_len += count;

	while (accum_len >= 2) {
		uint8_t *frame = &accum[accum_start];

		if (!crsf_is_valid_header(frame[0])) {
			accum_start += 1;
			accum_len -= 1;
			continue;
		}

		const uint8_t payload_len = frame[1];
		if (payload_len < 2 || payload_len > 62) {
			accum_start += 1;
			accum_len -= 1;
			continue;
		}

		const size_t frame_len = (size_t)payload_len + 2;
		if (accum_len < frame_len) {
			break;
		}

		const uint8_t crc_rx = frame[frame_len - 1];
		const uint8_t crc_calc = crsf_crc8(&frame[2], payload_len - 1);

		if (crc_calc == crc_rx) {
			const bool is_local_rc_echo =
				(frame[0] == CRSF_ADDRESS_DEST_MODULE) && (frame[2] == CRSF_FRAMETYPE_RC);
			const bool from_module_ext =
				(payload_len >= 4) &&
				(frame[3] == CRSF_ADDRESS_SOURCE_RADIO) &&
				(frame[4] == CRSF_ADDRESS_DEST_MODULE);
			const bool from_module_compact =
				(frame[2] == CRSF_FRAMETYPE_PARAM_RESPONSE) && (payload_len >= 5) &&
				(frame[4] == CRSF_ADDRESS_DEST_MODULE);
			const bool from_module = from_module_ext || from_module_compact;

			if (!is_local_rc_echo) {
				g_last_alive_rx_tick = xTaskGetTickCount();

				if (from_module) {
					g_status.connected = true;
					g_last_valid_rx_tick = xTaskGetTickCount();
					g_status.rx_valid_frames++;
				}

				if (frame[2] == CRSF_FRAMETYPE_DEVICE_INFO) {
					crsf_parse_device_info_to_status(frame, frame_len);
					if (from_module) {
						// query_completed 只表示当前链路已完成查询；首次初始化状态单独维护，
						// 避免波特率切换后再次被视为“首次连接”。
						bool first_query = !g_runtime.initial_query_initialized;
						g_status.query_completed = true;
						const crsf_discovered_device_t *main_device = 
							crsf_driver_get_discovered_device_by_id(CRSF_ADDRESS_DEST_MODULE);
						if (main_device && main_device->fldcnt > 0) {
							g_runtime.pending_param_count = main_device->fldcnt;
							if (first_query) {
								g_runtime.param_load_start_tick = xTaskGetTickCount();
								g_runtime.param_load_enabled = false;
								g_runtime.param_load_started = false;
								g_runtime.param_request_field_id = 0;
								g_runtime.param_request_chunk = 0;
								g_runtime.param_response_seen = false;
								g_runtime.param_waiting_response = false;
								g_runtime.param_retry_count = 0;
								g_runtime.param_last_request_tick = 0;
							}
						}
						if (first_query) {
							g_runtime.initial_query_initialized = true;
						}
						// 推送事件让 ui_task 处理打印（不在收发循环里 log）
						crsf_push_event(CRSF_EVT_DEVICE_INFO, frame[4]);
					}
				} else if (frame[2] == CRSF_FRAMETYPE_PARAM_RESPONSE) {
					// Handle parameter response frame (0x2B)
					const uint8_t chunks_remain = (frame_len > 6) ? frame[6] : 0;
					g_runtime.param_response_seen = true;
					crsf_params_handle_response(frame, frame_len);
					if (g_runtime.param_load_enabled && g_runtime.param_waiting_response) {
						// Keep waiting across multi-chunk responses; advance only on last chunk.
						g_runtime.param_last_request_tick = xTaskGetTickCount();
						if (chunks_remain == 0) {
							g_runtime.param_waiting_response = false;
							g_runtime.param_retry_count = 0;
							g_runtime.param_request_chunk = 0;
							g_runtime.param_request_field_id++;
						} else {
							// Request next chunk of same field on next scheduler slot.
							g_runtime.param_waiting_response = false;
							g_runtime.param_retry_count = 0;
							g_runtime.param_request_chunk++;
						}
					}
				}
			}
		} else {
			ESP_LOGW(TAG,
					 "RX CRC fail: hdr=0x%02X len=%u type=0x%02X calc=0x%02X rx=0x%02X",
					 frame[0],
					 (unsigned)payload_len,
					 frame[2],
					 crc_calc,
					 crc_rx);
		}

		accum_start += frame_len;
		accum_len -= frame_len;

		if (accum_len == 0) {
			accum_start = 0;
		}
	}
}

static void crsf_soft_init_reset(crsf_soft_init_state_t *state)
{
	state->init_counter = CRSF_FRAME_MODELID;
	state->modelid_waiting_reply = false;
	state->modelid_reply_base = 0;
	state->modelid_sent_tick = 0;
	state->ping_waiting_reply = false;
	state->ping_reply_base = 0;
	state->ping_sent_tick = 0;
}

static void crsf_reset_link_runtime_state(void)
{
	g_runtime.module_alive = false;
	g_status.connected = false;
	g_status.query_completed = false;
	g_status.device_info_ready = false;
	memset(g_status.device_name, 0, sizeof(g_status.device_name));
	memset(g_status.protocol, 0, sizeof(g_status.protocol));
	g_status.fw_major = 0;
	g_status.fw_minor = 0;
	g_status.fw_revision = 0;
	g_status.active_device_id = 0;
	g_last_alive_rx_tick = 0;
	g_last_valid_rx_tick = 0;
	crsf_soft_init_reset(&g_runtime.soft_init);
	g_runtime.param_request_counter = 0;
	g_runtime.param_request_field_id = 0;
	g_runtime.param_request_chunk = 0;
	g_runtime.param_load_enabled = false;
	g_runtime.param_load_started = false;
	g_runtime.param_response_seen = false;
	g_runtime.param_waiting_response = false;
	g_runtime.param_retry_count = 0;
	g_runtime.param_last_request_tick = 0;
	g_runtime.pending_param_count = 0;
	crsf_clear_discovered_devices();
	crsf_params_init();
}

static void crsf_apply_pending_baudrate_change(void)
{
	uint8_t target_index = 0;
	bool has_pending = false;

	portENTER_CRITICAL(&g_runtime_lock);
	if (g_runtime.baudrate_change_pending) {
		target_index = g_runtime.pending_baudrate_index;
		g_runtime.baudrate_change_pending = false;
		has_pending = true;
	}
	portEXIT_CRITICAL(&g_runtime_lock);

	if (!has_pending) {
		return;
	}

	const size_t table_size = crsf_get_baudrate_table_size();
	if (target_index >= table_size) {
		ESP_LOGW(TAG, "invalid pending baud index: %u", target_index);
		return;
	}

	const uint32_t target_baudrate = CRSF_BAUDRATE_TABLE[target_index];
	if (target_baudrate == g_runtime.current_baudrate) {
		return;
	}

	if (halfduplex_uart_set_baudrate(target_baudrate) != ESP_OK) {
		ESP_LOGW(TAG, "baudrate switch failed: %lu", (unsigned long)target_baudrate);
		return;
	}

	g_runtime.current_baudrate = target_baudrate;
	g_runtime.baudrate_index = target_index;
	crsf_reset_link_runtime_state();

	ESP_LOGI(TAG,
			 "CRSF baudrate switched: %lu, period=%lums",
			 (unsigned long)g_runtime.current_baudrate,
			 (unsigned long)crsf_get_period_ms_for_baud(g_runtime.current_baudrate));
}
static void crsf_handle_module_alive_state(TickType_t now, crsf_soft_init_state_t *soft_init)
{
	if (soft_init->init_counter != CRSF_FRAME_MODELID) {
		const TickType_t timeout_ticks = pdMS_TO_TICKS(CRSF_MODULE_ALIVE_TIMEOUT_MS);
		const bool module_recently_alive =
			(g_last_alive_rx_tick != 0) && ((now - g_last_alive_rx_tick) <= timeout_ticks);

		if (!module_recently_alive) {
			if (g_runtime.module_alive) {
				g_runtime.module_alive = false;
				g_status.connected = false;
				g_status.query_completed = false;
				g_status.device_info_ready = false;
				memset(g_status.device_name, 0, sizeof(g_status.device_name));
				memset(g_status.protocol, 0, sizeof(g_status.protocol));
				g_status.fw_major = 0;
				g_status.fw_minor = 0;
				g_status.fw_revision = 0;
				g_status.active_device_id = 0;
				g_last_alive_rx_tick = 0;
				// 断连时重置 soft_init，下次重连重发 model ID
				crsf_soft_init_reset(soft_init);
				// 重置参数加载状态
				g_runtime.param_request_counter = 0;
				g_runtime.param_request_field_id = 0;
				g_runtime.param_request_chunk = 0;
				g_runtime.param_load_enabled = false;
				g_runtime.param_load_started = false;
				g_runtime.param_response_seen = false;
				g_runtime.param_waiting_response = false;
				g_runtime.param_retry_count = 0;
				g_runtime.param_last_request_tick = 0;
				g_runtime.pending_param_count = 0;
				g_runtime.initial_query_initialized = false;
				crsf_push_event(CRSF_EVT_DISCONNECTED, 0);
				ESP_LOGD(TAG, "TX disconnected");
			}
			return;
		}

		if (!g_runtime.module_alive) {
			// 仅标记 alive，不重置状态机
			// （model ID 已在 init 或断连后的首次循环中发送）
			g_runtime.module_alive = true;
			crsf_push_event(CRSF_EVT_CONNECTED, 0);
			ESP_LOGD(TAG, "TX connected");
		}
	}
}

static void crsf_send_modelid_step(const crsf_status_t *status,
							   TickType_t now,
							   const uint8_t *model_id_frame,
							   size_t model_id_len,
							   crsf_soft_init_state_t *soft_init)
{
	const int written = crsf_driver_send_frame_blocking(model_id_frame, model_id_len);
	if (written == (int)model_id_len) {
		ESP_LOGI(TAG, "send model id (fire-and-forget)");
	} else {
		ESP_LOGW(TAG, "send model id: tx failed (%d/%u)", written, (unsigned)model_id_len);
	}
	// Fire-and-forget: 不等回复，直接进入 ping 阶段
	soft_init->modelid_waiting_reply = false;
	soft_init->init_counter = CRSF_FRAME_MODELID_SENT;
}

static void crsf_send_query_ping_step(const crsf_status_t *status,
							   TickType_t now,
							   const uint8_t *ping_frame,
							   size_t ping_len,
							   crsf_soft_init_state_t *soft_init)
{
	const int written = crsf_driver_send_frame_blocking(ping_frame, ping_len);
	if (written == (int)ping_len) {
		soft_init->ping_waiting_reply = true;
		soft_init->ping_reply_base = status->rx_valid_frames;
		soft_init->ping_sent_tick = now;
	} else {
		ESP_LOGW(TAG, "send ping: tx failed (%d/%u)", written, (unsigned)ping_len);
	}
}

static bool crsf_start_param_load_now(TickType_t now, const char *reason)
{
	if (g_runtime.pending_param_count == 0) {
		ESP_LOGW(TAG, "Param load trigger ignored (%s): no pending params", reason);
		return false;
	}

	if (g_runtime.param_load_enabled || g_runtime.param_waiting_response) {
		ESP_LOGI(TAG, "Param load trigger ignored (%s): load already active", reason);
		return false;
	}

	g_runtime.param_load_enabled = true;
	g_runtime.param_load_started = true;
	g_runtime.param_request_field_id = 0;
	g_runtime.param_request_chunk = 0;
	g_runtime.param_response_seen = false;
	g_runtime.param_waiting_response = false;
	g_runtime.param_retry_count = 0;
	g_runtime.param_last_request_tick = now;

	ESP_LOGI(TAG, "Starting parameter load (%s): %u fields", reason, g_runtime.pending_param_count);
	crsf_params_start_load(CRSF_ADDRESS_DEST_MODULE, g_runtime.pending_param_count);
	return true;
}

// 参数等待超时状态机（仅更新状态，不发帧）
static void crsf_param_timeout_check(TickType_t now)
{
	if (!g_runtime.param_load_enabled || !g_runtime.param_waiting_response) {
		return;
	}

	// 查询当前目标模块是否已识别为 ELRS，动态选择超时（对齐 EdgeTX Lua）
	const crsf_discovered_device_t *active_dev =
		crsf_get_discovered_device_by_id(CRSF_ADDRESS_DEST_MODULE);
	const bool dev_known = (active_dev != NULL && active_dev->device_name[0] != '\0');
	const bool dev_is_elrs = dev_known && active_dev->is_elrs;
	const TickType_t timeout = pdMS_TO_TICKS(
		crsf_get_param_field_timeout_ms(dev_known, dev_is_elrs));
	if ((now - g_runtime.param_last_request_tick) < timeout) {
		return;
	}

	g_runtime.param_retry_count++;
	ESP_LOGW(TAG, "Param response timeout: field=%u chunk=%u, retry=%u",
			 g_runtime.param_request_field_id,
			 g_runtime.param_request_chunk,
			 g_runtime.param_retry_count);
	// EdgeTX 对齐：超时后继续重试当前 field/chunk，不在驱动层 skip 参数
	g_runtime.param_waiting_response = false;
}

// 尝试构建待发参数帧，返回帧长度（0=本周期无参数帧可发）
// 对齐 EdgeTX ELRS Lua：不发 0x2A，直接用 0x2C 逐个请求
static size_t crsf_param_try_build_frame(uint8_t *out, TickType_t now)
{
	if (!g_runtime.param_load_enabled || !g_status.query_completed) {
		return 0;
	}

	if (!g_runtime.param_waiting_response) {
		if (g_runtime.param_request_field_id < g_runtime.pending_param_count) {
			size_t len = crsf_params_build_request_frame(
				CRSF_ADDRESS_DEST_MODULE,
				g_runtime.param_request_field_id,
				g_runtime.param_request_chunk,
				out
			);
			if (len > 0) {
				g_runtime.param_waiting_response = true;
				g_runtime.param_last_request_tick = now;
				return len;
			}
		} else {
			ESP_LOGI(TAG, "Parameter request cycle finished up to field=%u", g_runtime.pending_param_count);
			g_runtime.param_load_enabled = false;
		}
	}

	return 0;
}

bool crsf_driver_trigger_param_load(void)
{
	return crsf_start_param_load_now(xTaskGetTickCount(), "manual-trigger");
}

static void crsf_process_reply_state(const crsf_status_t *status,
							 TickType_t now_after_tx,
							 crsf_soft_init_state_t *soft_init)
{
	if (soft_init->modelid_waiting_reply) {
		if (status->connected || status->rx_valid_frames > soft_init->modelid_reply_base) {
			ESP_LOGI(TAG, "model id reply: success");
			soft_init->modelid_waiting_reply = false;
		} else if ((now_after_tx - soft_init->modelid_sent_tick) > pdMS_TO_TICKS(CRSF_LINK_TIMEOUT_MS)) {
			ESP_LOGW(TAG, "model id reply: timeout");
			soft_init->modelid_waiting_reply = false;
		}
	}

	if (soft_init->ping_waiting_reply) {
		if (status->query_completed || status->rx_valid_frames > soft_init->ping_reply_base) {
			ESP_LOGI(TAG, "ping reply: success");
			soft_init->ping_waiting_reply = false;
		} else if ((now_after_tx - soft_init->ping_sent_tick) > pdMS_TO_TICKS(CRSF_LINK_TIMEOUT_MS)) {
			ESP_LOGW(TAG, "ping reply: timeout");
			soft_init->ping_waiting_reply = false;
		}
	}
}

static void crsf_on_params_loaded(uint8_t device_id)
{
	crsf_push_event(CRSF_EVT_PARAMS_LOADED, device_id);
}

esp_err_t crsf_driver_init(void)
{
	ESP_RETURN_ON_ERROR(halfduplex_uart_init(), TAG, "halfduplex_uart_init failed");

	// 创建事件队列（ui_task 消费）
	g_event_queue = xQueueCreate(CRSF_EVENT_QUEUE_LEN, sizeof(crsf_event_t));

	// 注册参数加载完成回调
	crsf_params_set_loaded_callback(crsf_on_params_loaded);

	memset(&g_status, 0, sizeof(g_status));
	crsf_clear_discovered_devices();
	crsf_params_init();
	g_last_valid_rx_tick = 0;
	g_last_alive_rx_tick = 0;

	for (int i = 0; i < CRSF_CHANNELS_COUNT; i++) {
		g_channels[i] = (uint16_t)CRSF_CHANNEL_DEFAULT;
	}

	memset(&g_runtime, 0, sizeof(g_runtime));
	g_runtime.module_alive = false;
	g_runtime.model_id = (uint8_t)CRSF_MODEL_ID_DEFAULT;
	g_runtime.current_baudrate = halfduplex_uart_get_baudrate();
	g_runtime.baudrate_index = crsf_find_baudrate_index(g_runtime.current_baudrate);
	g_runtime.baudrate_change_pending = false;
	g_runtime.pending_baudrate_index = g_runtime.baudrate_index;
	crsf_runtime_refresh_model_id_frame();
	g_runtime.ping_len = crsf_build_ping_frame(g_runtime.ping_frame);
	crsf_soft_init_reset(&g_runtime.soft_init);

	return ESP_OK;
}

const crsf_status_t *crsf_driver_get_status(void)
{
	return &g_status;
}

size_t crsf_driver_get_discovered_device_count(void)
{
	return g_discovered_device_count;
}

const crsf_discovered_device_t *crsf_driver_get_discovered_device(size_t index)
{
	if (index >= g_discovered_device_count) {
		return NULL;
	}

	return &g_discovered_devices[index];
}

const crsf_discovered_device_t *crsf_driver_get_discovered_device_by_id(uint8_t device_id)
{
	return crsf_get_discovered_device_by_id(device_id);
}

void crsf_driver_set_model_id(uint8_t model_id)
{
	g_runtime.model_id = model_id;
	crsf_runtime_refresh_model_id_frame();
	crsf_soft_init_reset(&g_runtime.soft_init);
	g_runtime.module_alive = false;
	g_status.query_completed = false;
}

uint8_t crsf_driver_get_model_id(void)
{
	return g_runtime.model_id;
}

bool crsf_driver_request_next_baudrate(uint32_t *out_baudrate, uint32_t *out_period_ms)
{
	const size_t table_size = crsf_get_baudrate_table_size();
	if (table_size == 0) {
		return false;
	}

	uint8_t next_index;
	portENTER_CRITICAL(&g_runtime_lock);
	const uint8_t base_index = g_runtime.baudrate_change_pending
		? g_runtime.pending_baudrate_index
		: g_runtime.baudrate_index;
	next_index = (uint8_t)((base_index + 1U) % table_size);
	g_runtime.pending_baudrate_index = next_index;
	g_runtime.baudrate_change_pending = true;
	portEXIT_CRITICAL(&g_runtime_lock);

	if (out_baudrate) {
		*out_baudrate = CRSF_BAUDRATE_TABLE[next_index];
	}
	if (out_period_ms) {
		*out_period_ms = crsf_get_period_ms_for_baud(CRSF_BAUDRATE_TABLE[next_index]);
	}

	return true;
}

uint32_t crsf_driver_get_current_baudrate(void)
{
	return g_runtime.current_baudrate;
}

uint32_t crsf_driver_get_current_period_ms(void)
{
	return crsf_get_period_ms_for_baud(g_runtime.current_baudrate);
}

uint8_t crsf_driver_get_baudrate_option_count(void)
{
	return (uint8_t)crsf_get_baudrate_table_size();
}

uint32_t crsf_driver_preview_baudrate_from_current(uint8_t step_offset)
{
	const size_t table_size = crsf_get_baudrate_table_size();
	if (table_size == 0) {
		return g_runtime.current_baudrate;
	}

	uint8_t base_index;
	portENTER_CRITICAL(&g_runtime_lock);
	base_index = g_runtime.baudrate_index;
	portEXIT_CRITICAL(&g_runtime_lock);

	const uint8_t target_index = (uint8_t)((base_index + step_offset) % table_size);
	return CRSF_BAUDRATE_TABLE[target_index];
}

int crsf_driver_send_frame_blocking(const uint8_t *buf, size_t len)
{
	if (!buf || len == 0U) {
		return -1;
	}

	const int written = halfduplex_uart_send_blocking(buf, len);
	if (written != (int)len) {
		ESP_LOGW(TAG, "short write: %d/%d", written, (int)len);
	}

	return written;
}

void crsf_driver_poll_rx(void)
{
	uint8_t rx_buf[CRSF_RX_POLL_CHUNK];

	while (1) {
		int n = halfduplex_uart_read_bytes(rx_buf, sizeof(rx_buf));
		if (n <= 0) {
			break;
		}
		g_status.rx_total_bytes += (uint32_t)n;
		crsf_consume_rx_bytes(rx_buf, (size_t)n);
	}
}

const crsf_status_t *crsf_driver_poll_and_handle_link(void)
{
	crsf_driver_poll_rx();
	return crsf_driver_get_status();
}

void crsf_driver_run_tx_step(TickType_t now)
{
	crsf_apply_pending_baudrate_change();
	const crsf_status_t *status = crsf_driver_get_status();
	crsf_handle_module_alive_state(now, &g_runtime.soft_init);

	// 参数状态机：仅做超时处理；启动只允许手动触发（上键）
	crsf_param_timeout_check(now);

	// ---- EdgeTX 风格 if-else 链：每周期严格只发一帧 ----
	uint8_t tx_buf[CRSF_FRAME_MAX_LEN];
	size_t tx_len = 0;

	if (g_runtime.soft_init.init_counter == CRSF_FRAME_MODELID) {
		// ① ModelID（fire-and-forget）
		crsf_send_modelid_step(status, now,
					   g_runtime.model_id_frame,
					   g_runtime.model_id_len,
					   &g_runtime.soft_init);
	} else if (!status->query_completed) {
		// ② Ping（设备发现）或 RC 保活
		bool should_ping = false;
		if (!g_runtime.soft_init.ping_waiting_reply) {
			should_ping = true;
		} else if ((now - g_runtime.soft_init.ping_sent_tick) > pdMS_TO_TICKS(200)) {
			g_runtime.soft_init.ping_waiting_reply = false;
			should_ping = true;
		}
		if (should_ping) {
			crsf_send_query_ping_step(status, now,
						   g_runtime.ping_frame,
						   g_runtime.ping_len,
						   &g_runtime.soft_init);
		} else {
			tx_len = crsf_driver_build_rc_frame_current(tx_buf);
			(void)crsf_driver_send_frame_blocking(tx_buf, tx_len);
		}
	} else if ((tx_len = crsf_param_try_build_frame(tx_buf, now)) > 0) {
		// ③ 参数请求帧（替代本周期的 RC）
		(void)crsf_driver_send_frame_blocking(tx_buf, tx_len);
	} else {
		// ④ 默认：RC 通道帧 (0x16)
		tx_len = crsf_driver_build_rc_frame_current(tx_buf);
		(void)crsf_driver_send_frame_blocking(tx_buf, tx_len);
	}
}

const crsf_status_t *crsf_driver_poll_and_process_replies(TickType_t now_after_tx)
{
	crsf_driver_poll_rx();
	const crsf_status_t *status = crsf_driver_get_status();
	crsf_process_reply_state(status, now_after_tx, &g_runtime.soft_init);
	return status;
}
