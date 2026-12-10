#include "crsf_driver.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "esp_check.h"
#include "esp_log.h"

#include "halfduplex_uart.h"
#include "user_config.h"
#include "crsf_params.h"

static const char *TAG = "crsf_tx";

// EdgeTX-aligned CRSF baudrate options and frame periods (ms).
static const uint32_t CRSF_BAUDRATE_TABLE[] = {115200, 400000, 416000, 921600, 1870000, 3750000, 5250000};
static const uint8_t CRSF_PERIOD_TABLE[] = {16, 4, 4, 2, 2, 2, 2};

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
#define CRSF_FRAMETYPE_LINK_STATS  0x14
#define CRSF_FRAMETYPE_PING        0x28
#define CRSF_FRAMETYPE_DEVICE_INFO 0x29
#define CRSF_FRAMETYPE_PARAM_RESPONSE 0x2B
#define CRSF_FRAMETYPE_PARAM_REQUEST  0x2C
#define CRSF_FRAMETYPE_PARAM_WRITE    0x2D
#define CRSF_FRAMETYPE_COMMAND     0x32
#define CRSF_FRAMETYPE_ELRS_STATUS 0x2E
#define CRSF_FRAMETYPE_MSP_REQ   0x7A
#define CRSF_FRAMETYPE_MSP_RESP  0x7B
#define CRSF_FRAMETYPE_MSP_WRITE 0x7C

// ELRS 4.1+ MSP-over-CRSF endpoint (MSP_ELRS_RXTX_CONFIG) and its sub-commands.
#define CRSF_MSP_ELRS_RXTX     0x2D
#define CRSF_MSP_SUBCMD_UID    0x00
#define CRSF_MSP_SUBCMD_PHRASE 0x01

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
	bool ping_waiting_reply;
	uint32_t ping_reply_base;
	TickType_t ping_sent_tick;
} crsf_soft_init_state_t;

typedef struct {
	bool module_alive;
	uint8_t model_id;
	uint8_t model_id_frame[10];
	uint8_t ping_frame[6];
	size_t model_id_len;
	size_t ping_len;
	crsf_soft_init_state_t soft_init;
	uint8_t param_request_field_id;
	uint8_t param_request_chunk;
	bool param_load_enabled;
	bool param_load_request;
	bool param_waiting_response;
	uint8_t param_retry_count;
	TickType_t param_last_request_tick;
	uint16_t pending_param_count;
	bool initial_query_initialized;
	uint32_t current_baudrate;
	uint8_t baudrate_index;
	bool baudrate_change_pending;
	uint8_t pending_baudrate_index;
	bool listen_only;
	bool model_id_pending;
	bool msp_pending;
	uint8_t msp_frame[32];
	size_t msp_len;
} crsf_runtime_state_t;

static crsf_status_t g_status;
static uint16_t g_channels[CRSF_CHANNELS_COUNT];
static crsf_discovered_device_t g_discovered_devices[CRSF_DISCOVERED_DEVICES_MAX];
static size_t g_discovered_device_count = 0;
static TickType_t g_last_alive_rx_tick = 0;
static crsf_runtime_state_t g_runtime;
static portMUX_TYPE g_runtime_lock = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE g_status_lock = portMUX_INITIALIZER_UNLOCKED;
static crsf_link_stats_t g_link_stats;
static crsf_monitor_t g_monitor;
static crsf_elrs_status_t g_elrs_status;

#define CRSF_WRITE_QUEUE_LEN 4
typedef struct {
	uint8_t device_id;
	uint8_t field_id;
	uint8_t len;
	uint8_t value[CRSF_MAX_FRAME_LEN - 7];
} crsf_write_req_t;
static crsf_write_req_t g_write_queue[CRSF_WRITE_QUEUE_LEN];
static uint8_t g_write_head = 0;
static uint8_t g_write_tail = 0;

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
	portENTER_CRITICAL(&g_status_lock);
	memset(g_discovered_devices, 0, sizeof(g_discovered_devices));
	g_discovered_device_count = 0;
	g_status.discovered_device_count = 0;
	g_status.active_device_id = 0;
	portEXIT_CRITICAL(&g_status_lock);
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

static size_t crsf_build_msp_rxtx_frame(uint8_t type, uint8_t subcmd,
										const uint8_t *data, size_t data_len,
										uint8_t *out, size_t out_sz)
{
	// sync | len | type | dest | origin | 0x30 | size | 0x2D | subcmd | data | crc
	const size_t total = 10 + data_len;
	if (!out || data_len > 16 || out_sz < total) {
		return 0;
	}
	size_t n = 0;
	out[n++] = CRSF_UART_SYNC;
	out[n++] = (uint8_t)(total - 2);
	out[n++] = type;
	out[n++] = CRSF_ADDRESS_DEST_MODULE;
	out[n++] = CRSF_ADDRESS_SOURCE_RADIO;
	out[n++] = 0x30;
	out[n++] = (uint8_t)(data_len + 1);
	out[n++] = CRSF_MSP_ELRS_RXTX;
	out[n++] = subcmd;
	if (data_len > 0) {
		memcpy(&out[n], data, data_len);
		n += data_len;
	}
	out[n] = crsf_crc8(&out[2], n - 2);
	return n + 1;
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

	portENTER_CRITICAL(&g_status_lock);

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
	}

	// Only update current status for the main module (device_id == 0xEE)
	if (device_id == CRSF_ADDRESS_DEST_MODULE) {
		memcpy(g_status.device_name, info.device_name, sizeof(g_status.device_name));
		memcpy(g_status.protocol, info.protocol, sizeof(g_status.protocol));
		g_status.fw_major = info.fw_major;
		g_status.fw_minor = info.fw_minor;
		g_status.fw_revision = info.fw_revision;
		g_status.device_info_ready = true;
		g_status.active_device_id = device_id;
	}

	portEXIT_CRITICAL(&g_status_lock);
}

static void crsf_monitor_note_frame(const uint8_t *frame, size_t frame_len)
{
	const TickType_t now = xTaskGetTickCount();

	portENTER_CRITICAL(&g_status_lock);
	g_monitor.total_frames++;
	if (frame_len > sizeof(g_monitor.last_frame)) {
		frame_len = sizeof(g_monitor.last_frame);
	}
	memcpy(g_monitor.last_frame, frame, frame_len);
	g_monitor.last_len = (uint8_t)frame_len;
	g_monitor.last_dest = frame[0];
	g_monitor.last_type = frame[2];
	if (frame[0] == CRSF_ADDRESS_DEST_MODULE) {
		g_monitor.radio_frames++;
		g_monitor.last_radio_tick = now;
	} else if (frame[0] == CRSF_ADDRESS_SOURCE_RADIO) {
		g_monitor.module_frames++;
		g_monitor.last_module_tick = now;
	} else {
		g_monitor.other_frames++;
	}
	portEXIT_CRITICAL(&g_status_lock);
}

static void crsf_parse_link_stats(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 14) {
		return;
	}

	portENTER_CRITICAL(&g_status_lock);
	g_link_stats.uplink_rssi1 = frame[3];
	g_link_stats.uplink_rssi2 = frame[4];
	g_link_stats.uplink_lq = frame[5] > 100 ? 100 : frame[5];
	g_link_stats.uplink_snr = (int8_t)frame[6];
	g_link_stats.active_antenna = frame[7];
	g_link_stats.rf_mode = frame[8];
	g_link_stats.tx_power = frame[9];
	g_link_stats.downlink_rssi = frame[10];
	g_link_stats.downlink_lq = frame[11] > 100 ? 100 : frame[11];
	g_link_stats.downlink_snr = (int8_t)frame[12];
	g_link_stats.last_tick = xTaskGetTickCount();
	g_link_stats.valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

static void crsf_parse_rc_channels(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 3 + CRSF_RC_PAYLOAD_LEN + 1) {
		return;
	}

	uint16_t channels[CRSF_CHANNELS_COUNT];
	uint32_t bitbuf = 0;
	int bits = 0;
	int ch = 0;

	for (size_t i = 3; i < 3 + CRSF_RC_PAYLOAD_LEN && ch < CRSF_CHANNELS_COUNT; i++) {
		bitbuf |= (uint32_t)frame[i] << bits;
		bits += 8;
		while (bits >= 11 && ch < CRSF_CHANNELS_COUNT) {
			channels[ch++] = (uint16_t)(bitbuf & 0x07FF);
			bitbuf >>= 11;
			bits -= 11;
		}
	}
	if (ch != CRSF_CHANNELS_COUNT) {
		return;
	}

	portENTER_CRITICAL(&g_status_lock);
	memcpy(g_monitor.channels, channels, sizeof(channels));
	g_monitor.channels_valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

static void crsf_parse_param_write_echo(const uint8_t *frame, size_t frame_len)
{
	// The module answers a 0x2D write with dest = radio (0xEA).
	if (frame_len < 6 || frame[3] != CRSF_ADDRESS_SOURCE_RADIO) {
		return;
	}
	const size_t value_len = frame_len - 6;
	if (value_len == 0) {
		return;
	}
	crsf_params_apply_write(CRSF_ADDRESS_DEST_MODULE, frame[4], &frame[5], value_len);
}

static void crsf_parse_elrs_status(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 9) {
		return;
	}

	crsf_elrs_status_t st;
	memset(&st, 0, sizeof(st));
	st.pkts_bad = frame[5];
	st.pkts_good = (uint16_t)(((uint16_t)frame[6] << 8) | frame[7]);
	st.flags = frame[8];
	st.connected = (st.flags & 0x01) != 0;
	st.model_mismatch = (st.flags & 0x04) != 0;
	st.armed = (st.flags & 0x08) != 0;

	size_t msg_len = (frame_len > 10) ? frame_len - 10 : 0;   // up to the CRC
	if (msg_len > sizeof(st.message) - 1) {
		msg_len = sizeof(st.message) - 1;
	}
	if (msg_len > 0) {
		memcpy(st.message, &frame[9], msg_len);
	}
	st.message[msg_len] = 0;
	st.valid = true;
	st.last_tick = xTaskGetTickCount();

	portENTER_CRITICAL(&g_status_lock);
	g_elrs_status = st;
	portEXIT_CRITICAL(&g_status_lock);
}

static void crsf_parse_msp_resp(const uint8_t *frame, size_t frame_len)
{
	// [0xC8][len][0x7B][origin][dest][0x30][size][0x2D][subcmd][data...][crc]
	if (frame_len < 16 || frame[5] != 0x30 || frame[7] != CRSF_MSP_ELRS_RXTX ||
	    frame[8] != CRSF_MSP_SUBCMD_UID) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	memcpy(g_status.uid, &frame[9], 6);
	g_status.uid_valid = true;
	portEXIT_CRITICAL(&g_status_lock);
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
			crsf_monitor_note_frame(frame, frame_len);
			if (frame[2] == CRSF_FRAMETYPE_LINK_STATS) {
				crsf_parse_link_stats(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_RC) {
				crsf_parse_rc_channels(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_PARAM_WRITE) {
				crsf_parse_param_write_echo(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_ELRS_STATUS) {
				crsf_parse_elrs_status(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_MSP_RESP) {
				crsf_parse_msp_resp(frame, frame_len);
			}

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
					portENTER_CRITICAL(&g_status_lock);
					g_status.connected = true;
					g_status.rx_valid_frames++;
					portEXIT_CRITICAL(&g_status_lock);
				}

				if (frame[2] == CRSF_FRAMETYPE_DEVICE_INFO) {
					crsf_parse_device_info_to_status(frame, frame_len);
					if (from_module) {
						// query_completed 只表示当前链路已完成查询；首次初始化状态单独维护，
						// 避免波特率切换后再次被视为“首次连接”。
						bool first_query = !g_runtime.initial_query_initialized;
						portENTER_CRITICAL(&g_status_lock);
						g_status.query_completed = true;
						portEXIT_CRITICAL(&g_status_lock);
						const crsf_discovered_device_t *main_device =
							crsf_driver_get_discovered_device_by_id(CRSF_ADDRESS_DEST_MODULE);
						if (main_device && main_device->fldcnt > 0) {
							g_runtime.pending_param_count = main_device->fldcnt;
							if (first_query) {
								g_runtime.param_load_enabled = false;
								g_runtime.param_request_field_id = 0;
								g_runtime.param_request_chunk = 0;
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
				} else if (frame[2] == CRSF_FRAMETYPE_PARAM_RESPONSE && frame_len >= 7) {
					// Only a response matching the outstanding request may advance the
					// loader (elrs.lua does the same device/field check).
					const uint8_t device_id = frame[4];
					const uint8_t field_id = frame[5];
					const uint8_t chunks_remain = frame[6];
					if (g_runtime.param_load_enabled && g_runtime.param_waiting_response &&
						device_id == CRSF_ADDRESS_DEST_MODULE &&
						field_id == g_runtime.param_request_field_id) {
						crsf_params_handle_response(frame, frame_len);
						// Keep waiting across multi-chunk responses; advance only on last chunk.
						g_runtime.param_waiting_response = false;
						g_runtime.param_retry_count = 0;
						if (chunks_remain == 0) {
							g_runtime.param_request_chunk = 0;
							g_runtime.param_request_field_id++;
						} else {
							// Request next chunk of same field on next scheduler slot.
							g_runtime.param_request_chunk++;
						}
					} else if (device_id == CRSF_ADDRESS_DEST_MODULE &&
					           chunks_remain == 0 && frame_len > 8) {
						// Unsolicited parameter update: value echo, command status
						// or a visibility (hidden flag) change after a write.
						crsf_params_apply_field(device_id, field_id, &frame[7],
						                        frame_len - 8);
					}
				}
			}
		} else {
			portENTER_CRITICAL(&g_status_lock);
			g_monitor.crc_errors++;
			portEXIT_CRITICAL(&g_status_lock);
			ESP_LOGD(TAG,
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
	state->ping_waiting_reply = false;
	state->ping_reply_base = 0;
	state->ping_sent_tick = 0;
}

static void crsf_reset_link_runtime_state(void)
{
	g_runtime.module_alive = false;

	portENTER_CRITICAL(&g_status_lock);
	g_status.connected = false;
	g_status.query_completed = false;
	g_status.device_info_ready = false;
	memset(g_status.device_name, 0, sizeof(g_status.device_name));
	memset(g_status.protocol, 0, sizeof(g_status.protocol));
	g_status.fw_major = 0;
	g_status.fw_minor = 0;
	g_status.fw_revision = 0;
	memset(g_status.uid, 0, sizeof(g_status.uid));
	g_status.uid_valid = false;
	g_status.active_device_id = 0;
	g_link_stats.valid = false;
	g_monitor.channels_valid = false;
	g_elrs_status.valid = false;
	portEXIT_CRITICAL(&g_status_lock);

	g_last_alive_rx_tick = 0;
	crsf_soft_init_reset(&g_runtime.soft_init);
	g_runtime.param_request_field_id = 0;
	g_runtime.param_request_chunk = 0;
	g_runtime.param_load_enabled = false;
	g_runtime.param_load_request = false;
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
	(void)now;
	if (soft_init->init_counter != CRSF_FRAME_MODELID) {
		// Read the tick here: poll_rx updates g_last_alive_rx_tick after the
		// caller sampled `now`, and the unsigned subtraction would underflow
		// into a huge "silence" that forces a reconnect every cycle.
		const TickType_t now_check = xTaskGetTickCount();
		const TickType_t timeout_ticks = pdMS_TO_TICKS(CRSF_MODULE_ALIVE_TIMEOUT_MS);
		const bool module_recently_alive =
			(g_last_alive_rx_tick != 0) && ((now_check - g_last_alive_rx_tick) <= timeout_ticks);

		if (!module_recently_alive) {
			if (g_runtime.module_alive) {
				g_runtime.module_alive = false;
				portENTER_CRITICAL(&g_status_lock);
				g_status.connected = false;
				g_status.query_completed = false;
				g_status.device_info_ready = false;
				memset(g_status.device_name, 0, sizeof(g_status.device_name));
				memset(g_status.protocol, 0, sizeof(g_status.protocol));
				g_status.fw_major = 0;
				g_status.fw_minor = 0;
				g_status.fw_revision = 0;
				g_status.active_device_id = 0;
				portEXIT_CRITICAL(&g_status_lock);
				g_last_alive_rx_tick = 0;
				// 断连时重置 soft_init，下次重连重发 model ID
				crsf_soft_init_reset(soft_init);
				// 重置参数加载状态
				g_runtime.param_request_field_id = 0;
				g_runtime.param_request_chunk = 0;
				g_runtime.param_load_enabled = false;
				g_runtime.param_load_request = false;
				g_runtime.param_waiting_response = false;
				g_runtime.param_retry_count = 0;
				g_runtime.param_last_request_tick = 0;
				g_runtime.pending_param_count = 0;
				g_runtime.initial_query_initialized = false;
				crsf_params_end_load();
				// Drop the cached fields so the next module starts from a clean
				// slate (a refresh of the same module keeps its cache instead).
				crsf_params_reset_device(CRSF_ADDRESS_DEST_MODULE);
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

static void crsf_send_modelid_step(const uint8_t *model_id_frame,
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

static void crsf_param_finish_load(const char *reason)
{
	if (!g_runtime.param_load_enabled && !g_runtime.param_waiting_response) {
		return;
	}
	ESP_LOGI(TAG, "Parameter load finished (%s): last field=%u",
			 reason, (unsigned)g_runtime.param_request_field_id);
	g_runtime.param_load_enabled = false;
	g_runtime.param_waiting_response = false;
	g_runtime.param_request_chunk = 0;
	g_runtime.param_retry_count = 0;
	crsf_params_end_load();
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
	// Field ids are inclusive: ELRS uses 0 (root folder) .. fields_count.
	g_runtime.param_request_field_id = 0;
	g_runtime.param_request_chunk = 0;
	g_runtime.param_waiting_response = false;
	g_runtime.param_retry_count = 0;
	g_runtime.param_last_request_tick = now;

	ESP_LOGI(TAG, "Starting parameter load (%s): fields 0..%u query_completed=%d",
			 reason, (unsigned)g_runtime.pending_param_count,
			 g_status.query_completed ? 1 : 0);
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
	g_runtime.param_waiting_response = false;
	if (g_runtime.param_retry_count >= CRSF_PARAM_MAX_RETRIES) {
		// Older ELRS firmwares do not expose field 0 and unknown ids never
		// answer; skip the field instead of stalling the whole load.
		ESP_LOGW(TAG, "Param field %u unanswered after %u tries, skipping",
				 (unsigned)g_runtime.param_request_field_id,
				 (unsigned)g_runtime.param_retry_count);
		g_runtime.param_retry_count = 0;
		g_runtime.param_request_chunk = 0;
		if (g_runtime.param_request_field_id < 0xFFU) {
			g_runtime.param_request_field_id++;
		}
	} else {
		ESP_LOGW(TAG, "Param response timeout: field=%u chunk=%u, retry=%u",
				 (unsigned)g_runtime.param_request_field_id,
				 (unsigned)g_runtime.param_request_chunk,
				 (unsigned)g_runtime.param_retry_count);
	}
}

// 尝试构建待发参数帧，返回帧长度（0=本周期无参数帧可发）
// 对齐 EdgeTX ELRS Lua：不发 0x2A，直接用 0x2C 逐个请求
static size_t crsf_param_try_build_frame(uint8_t *out, TickType_t now)
{
	// Do not gate on query_completed: a manual reload started during the
	// initial handshake would otherwise stall silently (no requests, no
	// timeouts, load never finishes).
	if (!g_runtime.param_load_enabled) {
		return 0;
	}

	if (g_runtime.param_waiting_response) {
		return 0;
	}

	if (g_runtime.param_request_field_id > g_runtime.pending_param_count) {
		crsf_param_finish_load("all fields requested");
		return 0;
	}

	if (g_runtime.param_request_field_id >= CRSF_PARAM_MAX) {
		crsf_param_finish_load("field limit reached");
		return 0;
	}

	size_t len = crsf_params_build_request_frame(
		CRSF_ADDRESS_DEST_MODULE,
		g_runtime.param_request_field_id,
		g_runtime.param_request_chunk,
		out
	);
	if (len > 0) {
		g_runtime.param_waiting_response = true;
		g_runtime.param_last_request_tick = now;
	}
	return len;
}

bool crsf_driver_trigger_param_load(void)
{
	// Queue the request; the CRSF task owns all parameter state.
	portENTER_CRITICAL(&g_runtime_lock);
	g_runtime.param_load_request = true;
	portEXIT_CRITICAL(&g_runtime_lock);
	return true;
}

void crsf_driver_set_listen_only(bool enable)
{
	portENTER_CRITICAL(&g_runtime_lock);
	g_runtime.listen_only = enable;
	if (enable) {
		// Drop anything queued while we are not allowed to transmit.
		g_runtime.param_load_request = false;
		g_runtime.param_waiting_response = false;
		g_runtime.param_load_enabled = false;
		g_runtime.baudrate_change_pending = false;
		g_write_head = 0;
		g_write_tail = 0;
	}
	portEXIT_CRITICAL(&g_runtime_lock);
}

bool crsf_driver_is_listen_only(void)
{
	bool listen_only;
	portENTER_CRITICAL(&g_runtime_lock);
	listen_only = g_runtime.listen_only;
	portEXIT_CRITICAL(&g_runtime_lock);
	return listen_only;
}

void crsf_driver_get_link_stats_snapshot(crsf_link_stats_t *out)
{
	if (!out) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	memcpy(out, &g_link_stats, sizeof(*out));
	portEXIT_CRITICAL(&g_status_lock);
}

void crsf_driver_get_monitor_snapshot(crsf_monitor_t *out)
{
	if (!out) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	memcpy(out, &g_monitor, sizeof(*out));
	portEXIT_CRITICAL(&g_status_lock);
}

bool crsf_driver_write_param(uint8_t device_id, uint8_t field_id,
                             const uint8_t *value, size_t len)
{
	if (!value || len == 0 || len > CRSF_MAX_FRAME_LEN - 7) {
		return false;
	}

	bool queued = false;
	portENTER_CRITICAL(&g_runtime_lock);
	const uint8_t next = (uint8_t)((g_write_tail + 1) % CRSF_WRITE_QUEUE_LEN);
	if (next != g_write_head) {
		crsf_write_req_t *req = &g_write_queue[g_write_tail];
		req->device_id = device_id;
		req->field_id = field_id;
		req->len = (uint8_t)len;
		memcpy(req->value, value, len);
		g_write_tail = next;
		queued = true;
	}
	portEXIT_CRITICAL(&g_runtime_lock);
	return queued;
}

void crsf_driver_send_model_id(uint8_t model_id)
{
	portENTER_CRITICAL(&g_runtime_lock);
	g_runtime.model_id = model_id;
	crsf_runtime_refresh_model_id_frame();
	g_runtime.model_id_pending = true;
	portEXIT_CRITICAL(&g_runtime_lock);
}

bool crsf_driver_request_elrs_status(void)
{
	uint8_t zero = 0;
	// ELRS sends the 0x2E status when parameter 0 is written with value 0.
	return crsf_driver_write_param(CRSF_ADDRESS_DEST_MODULE, 0, &zero, 1);
}

bool crsf_driver_request_uid(void)
{
	uint8_t frame[16];
	const size_t len = crsf_build_msp_rxtx_frame(CRSF_FRAMETYPE_MSP_REQ,
	                                             CRSF_MSP_SUBCMD_UID, NULL, 0,
	                                             frame, sizeof(frame));
	if (len == 0) {
		return false;
	}
	portENTER_CRITICAL(&g_runtime_lock);
	memcpy(g_runtime.msp_frame, frame, len);
	g_runtime.msp_len = len;
	g_runtime.msp_pending = true;
	portEXIT_CRITICAL(&g_runtime_lock);
	return true;
}

bool crsf_driver_set_bind_phrase(const char *phrase, size_t len)
{
	if (!phrase || len == 0 || len > 16) {
		return false;
	}
	uint8_t frame[32];
	const size_t flen = crsf_build_msp_rxtx_frame(CRSF_FRAMETYPE_MSP_WRITE,
	                                              CRSF_MSP_SUBCMD_PHRASE,
	                                              (const uint8_t *)phrase, len,
	                                              frame, sizeof(frame));
	if (flen == 0) {
		return false;
	}
	portENTER_CRITICAL(&g_runtime_lock);
	memcpy(g_runtime.msp_frame, frame, flen);
	g_runtime.msp_len = flen;
	g_runtime.msp_pending = true;
	portEXIT_CRITICAL(&g_runtime_lock);
	return true;
}

void crsf_driver_get_elrs_status_snapshot(crsf_elrs_status_t *out)
{
	if (!out) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	memcpy(out, &g_elrs_status, sizeof(*out));
	portEXIT_CRITICAL(&g_status_lock);
}

static bool crsf_pop_write_frame(uint8_t *out, size_t *out_len)
{
	crsf_write_req_t req;
	bool have = false;

	portENTER_CRITICAL(&g_runtime_lock);
	if (g_write_head != g_write_tail) {
		req = g_write_queue[g_write_head];
		g_write_head = (uint8_t)((g_write_head + 1) % CRSF_WRITE_QUEUE_LEN);
		have = true;
	}
	portEXIT_CRITICAL(&g_runtime_lock);

	if (!have) {
		return false;
	}

	*out_len = crsf_params_build_write_frame(req.device_id, req.field_id,
	                                         req.value, req.len, out);
	return *out_len > 0;
}

static void crsf_process_reply_state(const crsf_status_t *status,
							 TickType_t now_after_tx,
							 crsf_soft_init_state_t *soft_init)
{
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
	if (!g_event_queue) {
		ESP_LOGE(TAG, "Failed to create CRSF event queue");
		return ESP_ERR_NO_MEM;
	}

	// 注册参数加载完成回调
	crsf_params_set_loaded_callback(crsf_on_params_loaded);

	memset(&g_status, 0, sizeof(g_status));
	crsf_clear_discovered_devices();
	crsf_params_init();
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

void crsf_driver_get_status_snapshot(crsf_status_t *out)
{
	if (!out) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	*out = g_status;
	portEXIT_CRITICAL(&g_status_lock);
}

bool crsf_driver_get_discovered_device_snapshot(uint8_t device_id, crsf_discovered_device_t *out)
{
	bool found = false;
	if (!out) {
		return false;
	}
	portENTER_CRITICAL(&g_status_lock);
	const crsf_discovered_device_t *device = crsf_get_discovered_device_by_id(device_id);
	if (device) {
		*out = *device;
		found = true;
	}
	portEXIT_CRITICAL(&g_status_lock);
	return found;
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
	portENTER_CRITICAL(&g_status_lock);
	g_status.query_completed = false;
	portEXIT_CRITICAL(&g_status_lock);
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
		portENTER_CRITICAL(&g_status_lock);
		g_status.rx_total_bytes += (uint32_t)n;
		portEXIT_CRITICAL(&g_status_lock);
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
	bool listen_only;
	portENTER_CRITICAL(&g_runtime_lock);
	listen_only = g_runtime.listen_only;
	portEXIT_CRITICAL(&g_runtime_lock);

	if (!listen_only) {
		crsf_apply_pending_baudrate_change();
	}

	// Consume a parameter load request queued by the UI task.
	bool load_requested = false;
	portENTER_CRITICAL(&g_runtime_lock);
	if (g_runtime.param_load_request) {
		g_runtime.param_load_request = false;
		load_requested = true;
	}
	portEXIT_CRITICAL(&g_runtime_lock);
	if (load_requested && !listen_only) {
		crsf_start_param_load_now(now, "manual-trigger");
	}

	const crsf_status_t *status = crsf_driver_get_status();
	crsf_handle_module_alive_state(now, &g_runtime.soft_init);

	// 参数状态机：仅做超时处理；启动只允许手动触发（上键）
	crsf_param_timeout_check(now);

	if (listen_only) {
		// The radio is talking to the module; we only parse RX.
		return;
	}

	// A model-ID change requested by the UI goes out immediately.
	bool send_model_id = false;
	portENTER_CRITICAL(&g_runtime_lock);
	if (g_runtime.model_id_pending) {
		g_runtime.model_id_pending = false;
		send_model_id = true;
	}
	portEXIT_CRITICAL(&g_runtime_lock);
	if (send_model_id) {
		(void)crsf_driver_send_frame_blocking(g_runtime.model_id_frame, g_runtime.model_id_len);
		return;
	}

	// MSP-over-CRSF requests (UID read / bind phrase) also go out at once.
	// Copy under the lock: another request may overwrite the slot meanwhile.
	uint8_t msp_buf[32];
	size_t msp_len = 0;
	bool send_msp = false;
	portENTER_CRITICAL(&g_runtime_lock);
	if (g_runtime.msp_pending) {
		g_runtime.msp_pending = false;
		memcpy(msp_buf, g_runtime.msp_frame, g_runtime.msp_len);
		msp_len = g_runtime.msp_len;
		send_msp = true;
	}
	portEXIT_CRITICAL(&g_runtime_lock);
	if (send_msp) {
		(void)crsf_driver_send_frame_blocking(msp_buf, msp_len);
		return;
	}

	// Parameter writes take priority over keep-alive frames (EdgeTX does the
	// same: a pending config write replaces one RC slot).
	uint8_t write_buf[CRSF_MAX_FRAME_LEN];
	size_t write_len = 0;
	if (crsf_pop_write_frame(write_buf, &write_len)) {
		(void)crsf_driver_send_frame_blocking(write_buf, write_len);
		return;
	}

	// ---- EdgeTX 风格 if-else 链：每周期严格只发一帧 ----
	uint8_t tx_buf[CRSF_FRAME_MAX_LEN];
	size_t tx_len = 0;

	if (g_runtime.soft_init.init_counter == CRSF_FRAME_MODELID) {
		// ① ModelID（fire-and-forget）
		crsf_send_modelid_step(g_runtime.model_id_frame,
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
