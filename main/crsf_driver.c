#include "crsf_driver.h"

#include <string.h>
#include <strings.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "esp_check.h"
#include "esp_log.h"
#include "nvs.h"

#include "halfduplex_uart.h"
#include "user_config.h"
#include "crsf_device_info.h"
#include "crsf_params.h"
#include "fc_msp.h"
#include "module_command.h"
#include "module_config.h"
#include "module_family.h"

static const char *TAG = "crsf_tx";

// Historical fixed slot period kept for the diagnostic accessor below; the
// Route A bridge scheduler sends helper frames in real module-bus gaps instead
// of running a synthetic 2 ms CRSF master.
#define CRSF_SETTINGS_PERIOD_MS 2

// Short retry windows: ELRS answers a CRSF device ping or parameter request
// in a few milliseconds. A lost half-duplex frame should cost ~150 ms, not
// the 500 ms/1 s EdgeTX Lua UI timeouts.
#define CRSF_PARAM_AUTO_RETRY_MS  150u

#define CRSF_NVS_NAMESPACE        "helper"
#define CRSF_NVS_KEY_MODEL_ID     "model_id"

#define CRSF_ADDRESS_SOURCE_RADIO 0xEA
#define CRSF_ADDRESS_FC           0xC8
#define CRSF_ADDRESS_DEST_MODULE  0xEE
#define CRSF_ADDRESS_RX           0xEC
#define CRSF_ADDRESS_BROADCAST    0x00
#define CRSF_UART_SYNC            0xC8

#define CRSF_FRAMETYPE_GPS          0x02
#define CRSF_FRAMETYPE_GPS_TIME     0x03
#define CRSF_FRAMETYPE_VARIO        0x07
#define CRSF_FRAMETYPE_BATTERY      0x08
#define CRSF_FRAMETYPE_BARO         0x09
#define CRSF_FRAMETYPE_AIRSPEED     0x0A
#define CRSF_FRAMETYPE_RPM          0x0C
#define CRSF_FRAMETYPE_TEMP         0x0D
#define CRSF_FRAMETYPE_CELLS        0x0E
#define CRSF_FRAMETYPE_LINK_STATS   0x14
#define CRSF_FRAMETYPE_RC           0x16
#define CRSF_FRAMETYPE_ATTITUDE     0x1E
#define CRSF_FRAMETYPE_FLIGHT_MODE  0x21
#define CRSF_FRAMETYPE_HANDSET      0x3A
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

#define CRSF_RC_PAYLOAD_LEN 22
#define CRSF_RX_ACCUM_SIZE  256

typedef struct {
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
	uint16_t param_resp_count;     // 0x2B responses seen during the current load
	uint16_t param_timeout_count;  // fields skipped after retries
	uint8_t param_auto_retries;    // automatic reload attempts after partial loads
	TickType_t param_retry_due;    // 0 = none; reload deadline
	bool initial_query_initialized;
	bool settings_mode;
	bool model_id_bridge_pending;
	bool msp_pending;
	uint8_t msp_frame[32];
	size_t msp_len;
} crsf_runtime_state_t;

static crsf_status_t g_status;
static TickType_t g_last_alive_rx_tick = 0;
static crsf_runtime_state_t g_runtime;
static portMUX_TYPE g_runtime_lock = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE g_status_lock = portMUX_INITIALIZER_UNLOCKED;
static crsf_module_family_t s_module_family = CRSF_MODULE_FAMILY_UNKNOWN;
static crsf_link_stats_t g_link_stats;
static crsf_monitor_t g_monitor;
static crsf_elrs_status_t g_elrs_status;
static crsf_telemetry_t g_telemetry;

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
static TickType_t s_last_write_tx_tick = 0;

// TBS command parameters run a START -> POLL -> READY lifecycle; the driver
// keeps polling until the cached status settles.
#define CRSF_CMD_POLL_INTERVAL_MS 200u
#define CRSF_CMD_POLL_TIMEOUT_MS  10000u

typedef struct {
	bool active;
	bool seen_busy;
	uint8_t field_id;
	TickType_t next_tick;
	TickType_t deadline;
} crsf_cmd_poll_t;

static crsf_cmd_poll_t s_cmd_poll;

static void crsf_cmd_poll_clear(void)
{
	portENTER_CRITICAL(&g_runtime_lock);
	s_cmd_poll.active = false;
	s_cmd_poll.seen_busy = false;
	portEXIT_CRITICAL(&g_runtime_lock);
}

static void crsf_cmd_poll_arm(uint8_t field_id)
{
	const TickType_t now = xTaskGetTickCount();
	portENTER_CRITICAL(&g_runtime_lock);
	s_cmd_poll.active = true;
	s_cmd_poll.seen_busy = false;
	s_cmd_poll.field_id = field_id;
	s_cmd_poll.next_tick = now + pdMS_TO_TICKS(CRSF_CMD_POLL_INTERVAL_MS);
	s_cmd_poll.deadline = now + pdMS_TO_TICKS(CRSF_CMD_POLL_TIMEOUT_MS);
	portEXIT_CRITICAL(&g_runtime_lock);
}

/* Receiver Model ID lookup (CRSF parameter "Model Id" on the RX endpoint,
 * forwarded over the air link by the TX module). Runs during a CONFIG
 * session; the bridge scheduler interleaves its frames in module-bus gaps
 * while RC forwarding stays active. */
#define CRSF_RX_MODEL_PING_TIMEOUT_MS 2500u
#define CRSF_RX_MODEL_READ_TIMEOUT_MS 3000u
#define CRSF_RX_MODEL_MAX_ATTEMPTS    3u
#define CRSF_RX_MODEL_RETRY_MS        2000u
#define CRSF_RX_MODEL_REFRESH_MS      15000u

typedef enum {
	CRSF_RX_MODEL_IDLE = 0,
	CRSF_RX_MODEL_WAIT_INFO,
	CRSF_RX_MODEL_READ_READY,
	CRSF_RX_MODEL_WAIT_VALUE,
} crsf_rx_model_phase_t;

typedef struct {
	uint8_t phase;
	uint8_t fldcnt;
	uint8_t attempts;
	TickType_t deadline;
	TickType_t next_due;
} crsf_rx_model_state_t;

static crsf_rx_model_state_t s_rx_model;

static void crsf_rx_model_state_reset(void)
{
	memset(&s_rx_model, 0, sizeof(s_rx_model));
}

// ELRS 3.5 keeps a single pending parameter-write slot and only services it
// once per main loop. Pace queued writes so back-to-back saves (VTX band +
// Send VTx, profile restore) are not collapsed into the last one.
#define CRSF_PARAM_WRITE_SPACING_MS 20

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

static void crsf_runtime_refresh_model_id_frame(void)
{
	g_runtime.model_id_len = crsf_build_model_id_frame(g_runtime.model_id, g_runtime.model_id_frame);
}

static bool crsf_model_id_nvs_load(uint8_t *out)
{
	if (!out) {
		return false;
	}
	nvs_handle_t handle = 0;
	if (nvs_open(CRSF_NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
		return false;
	}
	uint8_t value = 0;
	const esp_err_t err = nvs_get_u8(handle, CRSF_NVS_KEY_MODEL_ID, &value);
	nvs_close(handle);
	if (err != ESP_OK || value > CRSF_MODEL_ID_MAX) {
		return false;
	}
	*out = value;
	return true;
}

static void crsf_model_id_nvs_save(uint8_t model_id)
{
	nvs_handle_t handle = 0;
	if (nvs_open(CRSF_NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
		return;
	}
	if (nvs_set_u8(handle, CRSF_NVS_KEY_MODEL_ID, model_id) == ESP_OK) {
		(void)nvs_commit(handle);
	}
	nvs_close(handle);
}

static uint32_t crsf_now_ms(void)
{
	return (uint32_t)((uint64_t)xTaskGetTickCount() * (uint64_t)portTICK_PERIOD_MS);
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
	uint8_t fldcnt;
	uint8_t fw_major;
	uint8_t fw_minor;
	uint8_t fw_revision;
} crsf_device_info_t;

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

	// The 0x29 name is NUL-terminated; prefer its own terminator over the
	// payload-size assumption so a module whose trailer is longer than ELRS's
	// still lands the name and the fw/fldcnt offsets after it correctly. Keep
	// the raw length for the field offsets and clamp it only for the local
	// name copy; using the clamped value for offsets would read fldcnt/firmware
	// from the wrong bytes for names longer than 31 characters.
	const size_t max_name_size = (size_t)(payload_len - 18U);
	const size_t name_size = crsf_device_info_name_size(frame, payload_len);
	if (name_size < max_name_size) {
		ESP_LOGI(TAG, "device info: NUL-terminated name is %u bytes, payload says %u",
				 (unsigned)name_size, (unsigned)max_name_size);
	}
	const size_t copy_size = (name_size > 31U) ? 31U : name_size;

	memset(info, 0, sizeof(*info));
	memcpy(info->device_name, &frame[5], copy_size);

	// Extract fldcnt from offset + 12 (following EdgeTX pattern)
	const size_t offset = 5 + name_size;
	if (offset + 13 <= (size_t)payload_len + 1U) {   // stays before the CRC byte
		info->fldcnt = frame[offset + 12];
	} else {
		ESP_LOGW(TAG, "fldcnt not available: offset+12=%u, frame_len=%u", offset + 12, (unsigned)frame_len);
	}
	
	info->fw_major = frame[14 + name_size];
	info->fw_minor = frame[15 + name_size];
	info->fw_revision = frame[16 + name_size];
	return true;
}

// Parse a 0x29 device info frame into the module status. Returns the
// module field count (0 for invalid frames or other device ids).
static uint8_t crsf_parse_device_info_to_status(const uint8_t *frame, size_t frame_len)
{
	crsf_device_info_t info;
	const uint8_t device_id = frame[4];

	if (!crsf_parse_device_info(frame, frame_len, &info)) {
		return 0;
	}
	if (device_id != CRSF_ADDRESS_DEST_MODULE) {
		return 0;
	}

	portENTER_CRITICAL(&g_status_lock);
	memcpy(g_status.device_name, info.device_name, sizeof(g_status.device_name));
	g_status.fw_major = info.fw_major;
	g_status.fw_minor = info.fw_minor;
	g_status.fw_revision = info.fw_revision;
	g_status.device_info_ready = true;
	portEXIT_CRITICAL(&g_status_lock);

	const crsf_module_family_t fam = crsf_module_family_from_name(info.device_name);
	if (fam != CRSF_MODULE_FAMILY_UNKNOWN) {
		crsf_driver_set_transport_family(fam);
	}
	ESP_LOGI(TAG, "device info: name=\"%s\" fldcnt=%u fw=%u.%u.%u",
			 info.device_name, (unsigned)info.fldcnt,
			 (unsigned)info.fw_major, (unsigned)info.fw_minor,
			 (unsigned)info.fw_revision);
	return info.fldcnt;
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
	g_link_stats.uplink_rssi1 = crsf_rssi_to_magnitude(frame[3]);
	g_link_stats.uplink_rssi2 = crsf_rssi_to_magnitude(frame[4]);
	g_link_stats.uplink_lq = frame[5] > 100 ? 100 : frame[5];
	g_link_stats.uplink_snr = (int8_t)frame[6];
	g_link_stats.active_antenna = frame[7];
	g_link_stats.rf_mode = frame[8];
	g_link_stats.tx_power = frame[9];
	g_link_stats.downlink_rssi = crsf_rssi_to_magnitude(frame[10]);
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
	g_monitor.channels_tick = xTaskGetTickCount();
	g_monitor.channels_valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

static void crsf_parse_param_write_echo(const uint8_t *frame, size_t frame_len)
{
	// The module echoes a 0x2D write as
	// [sync][len][0x2D][dest=radio 0xEA][origin=module 0xEE][field_id][value...][crc].
	if (frame_len < 7 || frame[3] != CRSF_ADDRESS_SOURCE_RADIO) {
		return;
	}
	const size_t value_len = frame_len - 7;   // exclude CRC byte
	if (value_len == 0) {
		return;
	}
	crsf_params_apply_write(CRSF_ADDRESS_DEST_MODULE, frame[5], &frame[6], value_len);
}

static void crsf_parse_elrs_status(const uint8_t *frame, size_t frame_len)
{
	// [sync][len][0x2E][dest][origin][pkt_bad][pkt_good_hi][pkt_good_lo][flags][msg...][crc]
	// The flags byte is at index 8 and the CRC is the last byte, so a frame
	// with an empty message is at least 10 bytes long. A 9-byte frame would
	// read the CRC as flags.
	if (frame_len < 10) {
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
	// FC replies to the helper's MSP-over-CRSF tunnel: dest 0xEA, origin
	// 0xC8 (flight controller). The fc_msp state machine reassembles chunks.
	if (frame_len >= 7 && frame[3] == CRSF_ADDRESS_SOURCE_RADIO &&
	    frame[4] == CRSF_ADDRESS_FC) {
		portENTER_CRITICAL(&g_status_lock);
		fc_msp_handle_response_frame(frame, frame_len, crsf_now_ms());
		portEXIT_CRITICAL(&g_status_lock);
		return;
	}
	// [sync][len][0x7B][dest=0xEA][origin=0xEE][0x30][size][0x2D][subcmd][data...][crc]
	// ELRS 4.1+ TX module RXTX endpoint reply (CRSFRouter::AddMspMessage puts
	// destination before origin in the extended header).
	if (frame_len < 16 || frame[3] != CRSF_ADDRESS_SOURCE_RADIO ||
	    frame[4] != CRSF_ADDRESS_DEST_MODULE || frame[5] != 0x30 ||
	    frame[7] != CRSF_MSP_ELRS_RXTX || frame[8] != CRSF_MSP_SUBCMD_UID) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	memcpy(g_status.uid, &frame[9], 6);
	g_status.uid_valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

static uint16_t crsf_be16(const uint8_t *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t crsf_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | p[3];
}

static int32_t crsf_be24s(const uint8_t *p)
{
	int32_t v = ((int32_t)p[0] << 16) | ((int32_t)p[1] << 8) | p[2];
	if (v & 0x00800000) {
		v |= (int32_t)0xFF000000;
	}
	return v;
}

// 0x08 battery sensor: voltage/current in 0.1 V / 0.1 A, capacity mAh,
// remaining %. Big-endian on the wire (CRSF2.md section 5).
static void crsf_parse_battery(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 12) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	g_telemetry.battery.voltage_dv = (int16_t)crsf_be16(&frame[3]);
	g_telemetry.battery.current_da = (int16_t)crsf_be16(&frame[5]);
	g_telemetry.battery.capacity_mah =
		((uint32_t)frame[7] << 16) | ((uint32_t)frame[8] << 8) | frame[9];
	g_telemetry.battery.remaining_pct = frame[10];
	g_telemetry.battery.last_tick = xTaskGetTickCount();
	g_telemetry.battery.valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

// 0x02 GPS: lat/lon deg * 1e7, groundspeed 0.1 km/h, heading 0.01 deg,
// altitude = metres + 1000, satellites in use.
static void crsf_parse_gps(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 19) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	g_telemetry.gps.latitude = (int32_t)crsf_be32(&frame[3]);
	g_telemetry.gps.longitude = (int32_t)crsf_be32(&frame[7]);
	g_telemetry.gps.groundspeed = crsf_be16(&frame[11]);
	g_telemetry.gps.heading = crsf_be16(&frame[13]);
	g_telemetry.gps.altitude = crsf_be16(&frame[15]);
	g_telemetry.gps.satellites = frame[17];
	g_telemetry.gps.last_tick = xTaskGetTickCount();
	g_telemetry.gps.valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

// 0x07 vario: vertical speed cm/s.
static void crsf_parse_vario(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 6) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	g_telemetry.vario.vspeed_cms = (int16_t)crsf_be16(&frame[3]);
	g_telemetry.vario.last_tick = xTaskGetTickCount();
	g_telemetry.vario.valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

// 0x09 baro altitude/vario: altitude (dm + 10000, or metres if bit 15 is
// set), vertical speed cm/s.
static void crsf_parse_baro(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 8) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	g_telemetry.baro.altitude = crsf_be16(&frame[3]);
	g_telemetry.baro.vspeed_cms = (int16_t)crsf_be16(&frame[5]);
	g_telemetry.baro.last_tick = xTaskGetTickCount();
	g_telemetry.baro.valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

// 0x0A airspeed: 0.1 km/h.
static void crsf_parse_airspeed(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 6) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	g_telemetry.airspeed.speed_0_1kmh = crsf_be16(&frame[3]);
	g_telemetry.airspeed.last_tick = xTaskGetTickCount();
	g_telemetry.airspeed.valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

// 0x1E attitude: pitch/roll/yaw in rad * 10000.
static void crsf_parse_attitude(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 10) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	g_telemetry.attitude.pitch = (int16_t)crsf_be16(&frame[3]);
	g_telemetry.attitude.roll = (int16_t)crsf_be16(&frame[5]);
	g_telemetry.attitude.yaw = (int16_t)crsf_be16(&frame[7]);
	g_telemetry.attitude.last_tick = xTaskGetTickCount();
	g_telemetry.attitude.valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

// 0x21 flight mode: NUL-terminated string payload.
static void crsf_parse_flight_mode(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 5) {
		return;
	}
	const size_t payload = frame_len - 4;   // type + data + crc (sync/len excluded)
	size_t n = payload < sizeof(g_telemetry.flight_mode.mode) - 1
			   ? payload
			   : sizeof(g_telemetry.flight_mode.mode) - 1;
	portENTER_CRITICAL(&g_status_lock);
	memcpy(g_telemetry.flight_mode.mode, &frame[3], n);
	g_telemetry.flight_mode.mode[n] = '\0';
	g_telemetry.flight_mode.last_tick = xTaskGetTickCount();
	g_telemetry.flight_mode.valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

// 0x3A handset sync: extended frame [sync][len][0x3A][dest][orig][0x10]
// [rate u32 BE][offset i32 BE], both in 0.1 us units.
static void crsf_parse_handset_sync(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 15 || frame[5] != 0x10) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	g_telemetry.handset_sync.rate_tenth_us = crsf_be32(&frame[6]);
	g_telemetry.handset_sync.offset_tenth_us = (int32_t)crsf_be32(&frame[10]);
	g_telemetry.handset_sync.last_tick = xTaskGetTickCount();
	g_telemetry.handset_sync.valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

// 0x03 GPS time: year u16 BE, month/day/hour/minute/second u8, ms u16 BE.
static void crsf_parse_gps_time(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 13) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	g_telemetry.gps_time.year = (int16_t)crsf_be16(&frame[3]);
	g_telemetry.gps_time.month = frame[5];
	g_telemetry.gps_time.day = frame[6];
	g_telemetry.gps_time.hour = frame[7];
	g_telemetry.gps_time.minute = frame[8];
	g_telemetry.gps_time.second = frame[9];
	g_telemetry.gps_time.millisecond = crsf_be16(&frame[10]);
	g_telemetry.gps_time.last_tick = xTaskGetTickCount();
	g_telemetry.gps_time.valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

// 0x0C RPM: source_id u8 + up to 19 signed 24-bit big-endian RPM values.
static void crsf_parse_rpm(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 5) {
		return;
	}
	const size_t payload = frame_len - 4;
	size_t count = (payload - 1) / 3;
	if (count > 19) {
		count = 19;
	}
	portENTER_CRITICAL(&g_status_lock);
	g_telemetry.rpm.source_id = frame[3];
	g_telemetry.rpm.motor_count = (uint8_t)count;
	for (size_t i = 0; i < count; i++) {
		g_telemetry.rpm.rpm[i] = crsf_be24s(&frame[4 + i * 3]);
	}
	g_telemetry.rpm.last_tick = xTaskGetTickCount();
	g_telemetry.rpm.valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

// 0x0D temperature: source_id u8 + up to 20 int16 BE values (0.1 degC).
static void crsf_parse_temp(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 6) {
		return;
	}
	const size_t payload = frame_len - 4;
	size_t count = (payload - 1) / 2;
	if (count > 20) {
		count = 20;
	}
	portENTER_CRITICAL(&g_status_lock);
	g_telemetry.temp.source_id = frame[3];
	g_telemetry.temp.sensor_count = (uint8_t)count;
	for (size_t i = 0; i < count; i++) {
		g_telemetry.temp.temp_dc[i] = (int16_t)crsf_be16(&frame[4 + i * 2]);
	}
	g_telemetry.temp.last_tick = xTaskGetTickCount();
	g_telemetry.temp.valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

// 0x0E cells: source_id u8 + up to 29 uint16 BE cell voltages in mV.
static void crsf_parse_cells(const uint8_t *frame, size_t frame_len)
{
	if (frame_len < 6) {
		return;
	}
	const size_t payload = frame_len - 4;
	size_t count = (payload - 1) / 2;
	if (count > 29) {
		count = 29;
	}
	portENTER_CRITICAL(&g_status_lock);
	g_telemetry.cells.source_id = frame[3];
	g_telemetry.cells.cell_count = (uint8_t)count;
	for (size_t i = 0; i < count; i++) {
		g_telemetry.cells.cell_mv[i] = crsf_be16(&frame[4 + i * 2]);
	}
	g_telemetry.cells.last_tick = xTaskGetTickCount();
	g_telemetry.cells.valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

static void crsf_rx_model_set_result(uint8_t value)
{
	portENTER_CRITICAL(&g_status_lock);
	g_status.rx_model_id = value;
	g_status.rx_model_id_valid = true;
	portEXIT_CRITICAL(&g_status_lock);
}

static void crsf_rx_model_fail_attempt(void)
{
	s_rx_model.phase = CRSF_RX_MODEL_IDLE;
	s_rx_model.attempts = 0;
	s_rx_model.next_due =
		xTaskGetTickCount() + pdMS_TO_TICKS(CRSF_RX_MODEL_RETRY_MS);
}

static void crsf_handle_rx_device_info(const uint8_t *frame, size_t frame_len)
{
	if (s_rx_model.phase != CRSF_RX_MODEL_WAIT_INFO) {
		return;
	}
	crsf_device_info_t info;
	if (!crsf_parse_device_info(frame, frame_len, &info) || info.fldcnt < 2) {
		crsf_rx_model_fail_attempt();
		return;
	}
	// RXParameters registers "Model Id" immediately before "Version", so it
	// is field count - 1 regardless of the target's optional parameters.
	s_rx_model.fldcnt = info.fldcnt;
	s_rx_model.phase = CRSF_RX_MODEL_READ_READY;
	s_rx_model.attempts = 0;
	s_rx_model.deadline =
		xTaskGetTickCount() + pdMS_TO_TICKS(CRSF_RX_MODEL_READ_TIMEOUT_MS);
}

static bool crsf_parse_rx_model_value(const uint8_t *frame, size_t frame_len,
                                      uint8_t *out)
{
	// [sync][len][0x2B][dest][origin][field][chunks_remain][parent][type]
	// [name NUL][value NUL][crc]
	if (!frame || !out || frame_len < 13) {
		return false;
	}
	const uint8_t type = frame[8] & 0x3F;
	if (type != PARAM_FIELD_INFO) {
		return false;
	}
	size_t pos = 9;
	while (pos < frame_len - 1 && frame[pos] != 0) {
		pos++;
	}
	if (pos >= frame_len - 1) {
		return false;
	}
	pos++;  // value starts after the name's NUL
	size_t end = pos;
	while (end < frame_len - 1 && frame[end] != 0) {
		end++;
	}
	const size_t vlen = end - pos;
	if (vlen == 0 || vlen > 8) {
		return false;
	}
	char buf[9];
	memcpy(buf, &frame[pos], vlen);
	buf[vlen] = 0;
	if (strcasecmp(buf, "Off") == 0) {
		*out = CRSF_RX_MODEL_ID_OFF;
		return true;
	}
	uint32_t value = 0;
	for (size_t i = 0; i < vlen; i++) {
		if (buf[i] < '0' || buf[i] > '9') {
			return false;
		}
		value = value * 10u + (uint32_t)(buf[i] - '0');
		if (value > 254u) {
			return false;
		}
	}
	*out = (uint8_t)value;
	return true;
}

static void crsf_handle_rx_model_response(const uint8_t *frame, size_t frame_len)
{
	if (s_rx_model.phase != CRSF_RX_MODEL_WAIT_VALUE || frame_len < 9) {
		return;
	}
	if (s_rx_model.fldcnt < 2 || frame[5] != (uint8_t)(s_rx_model.fldcnt - 1u)) {
		return;
	}
	if (frame[6] != 0) {
		return;  // "Model Id" is a short INFO string: one chunk only
	}
	uint8_t value = CRSF_RX_MODEL_ID_UNKNOWN;
	if (!crsf_parse_rx_model_value(frame, frame_len, &value)) {
		crsf_rx_model_fail_attempt();
		return;
	}
	crsf_rx_model_set_result(value);
	s_rx_model.phase = CRSF_RX_MODEL_IDLE;
	s_rx_model.attempts = 0;
	s_rx_model.next_due =
		xTaskGetTickCount() + pdMS_TO_TICKS(CRSF_RX_MODEL_REFRESH_MS);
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
			} else if (frame[2] == CRSF_FRAMETYPE_BATTERY) {
				crsf_parse_battery(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_GPS) {
				crsf_parse_gps(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_VARIO) {
				crsf_parse_vario(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_BARO) {
				crsf_parse_baro(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_AIRSPEED) {
				crsf_parse_airspeed(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_ATTITUDE) {
				crsf_parse_attitude(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_FLIGHT_MODE) {
				crsf_parse_flight_mode(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_HANDSET) {
				crsf_parse_handset_sync(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_GPS_TIME) {
				crsf_parse_gps_time(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_RPM) {
				crsf_parse_rpm(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_TEMP) {
				crsf_parse_temp(frame, frame_len);
			} else if (frame[2] == CRSF_FRAMETYPE_CELLS) {
				crsf_parse_cells(frame, frame_len);
			}

			// The bridge feed has already normalized module frames to 0xEA and
			// radio frames keep 0xEE, so the header byte tells the direction even
			// for compact telemetry frames (0x14, 0x08, ...).
			const bool from_module = (frame[0] == CRSF_ADDRESS_SOURCE_RADIO);

			{
				if (from_module) {
					g_last_alive_rx_tick = xTaskGetTickCount();
				}

				if (from_module) {
					portENTER_CRITICAL(&g_status_lock);
					g_status.connected = true;
					g_status.rx_valid_frames++;
					portEXIT_CRITICAL(&g_status_lock);
				}

				if (frame[2] == CRSF_FRAMETYPE_DEVICE_INFO) {
					if (frame[4] == CRSF_ADDRESS_RX) {
						crsf_handle_rx_device_info(frame, frame_len);
					} else {
					const uint8_t fldcnt = crsf_parse_device_info_to_status(frame, frame_len);
					if (from_module) {
						// query_completed 只表示当前链路已完成查询；首次初始化状态单独维护。
						bool first_query = !g_runtime.initial_query_initialized;
						portENTER_CRITICAL(&g_status_lock);
						g_status.query_completed = true;
						portEXIT_CRITICAL(&g_status_lock);
						if (fldcnt > 0) {
							g_runtime.pending_param_count = fldcnt;
							if (first_query) {
								g_runtime.param_load_enabled = false;
								g_runtime.param_request_field_id = 1;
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
					}
				} else if (frame[2] == CRSF_FRAMETYPE_PARAM_RESPONSE && frame_len >= 7) {
					// Only a response matching the outstanding request may advance the
					// loader (elrs.lua does the same device/field check).
					const uint8_t device_id = frame[4];
					const uint8_t field_id = frame[5];
					const uint8_t chunks_remain = frame[6];
					g_runtime.param_resp_count++;
					if (device_id == CRSF_ADDRESS_RX) {
						crsf_handle_rx_model_response(frame, frame_len);
					} else if (g_runtime.param_load_enabled && g_runtime.param_waiting_response &&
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
			// The header bytes may be payload data from a frame whose real
			// sync byte was lost; skip only this byte so a valid frame that
			// starts inside the rejected range can still be found.
			accum_start += 1;
			accum_len -= 1;
			continue;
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
	state->ping_waiting_reply = false;
	state->ping_reply_base = 0;
	state->ping_sent_tick = 0;
}

static void crsf_handle_module_alive_state(TickType_t now, crsf_soft_init_state_t *soft_init)
{
	(void)now;
	// Read the tick here: consume_rx updates g_last_alive_rx_tick after the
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
			fc_msp_cancel(FC_MSP_ERR_LINK_LOST);
			g_status.connected = false;
			g_status.query_completed = false;
			g_status.device_info_ready = false;
			memset(g_status.device_name, 0, sizeof(g_status.device_name));
			g_status.fw_major = 0;
			g_status.fw_minor = 0;
			g_status.fw_revision = 0;
			g_status.uid_valid = false;
			portEXIT_CRITICAL(&g_status_lock);
			g_last_alive_rx_tick = 0;
			crsf_soft_init_reset(soft_init);
			crsf_rx_model_state_reset();
			// 重置参数加载状态
			g_runtime.param_request_field_id = 1;
			g_runtime.param_request_chunk = 0;
			g_runtime.param_load_enabled = false;
			g_runtime.param_load_request = false;
			g_runtime.param_waiting_response = false;
			g_runtime.param_retry_count = 0;
			g_runtime.param_last_request_tick = 0;
			g_runtime.pending_param_count = 0;
			g_runtime.param_retry_due = 0;
			g_runtime.param_auto_retries = 0;
			g_runtime.initial_query_initialized = false;
			g_runtime.model_id_bridge_pending = false;
			crsf_params_end_load();
			// Drop the cached fields so the next module starts from a clean
			// slate (a refresh of the same module keeps its cache instead).
			crsf_params_reset_device(CRSF_ADDRESS_DEST_MODULE);
			crsf_push_event(CRSF_EVT_DISCONNECTED, 0);
		}
		return;
	}

	if (!g_runtime.module_alive) {
		// 仅标记 alive，不重置状态机
		g_runtime.module_alive = true;
		// The module may have rebooted or been powered up after the last
		// session: make sure it learns the helper's model ID again, whether
		// or not a CONFIG session is active.
		g_runtime.model_id_bridge_pending = true;
		crsf_push_event(CRSF_EVT_CONNECTED, 0);
	}
}

// TBS Agent paces fields around 200 ms; ELRS answers in a few milliseconds.
static uint32_t crsf_param_field_timeout_ms(void)
{
	switch (crsf_driver_get_module_family()) {
	case CRSF_MODULE_FAMILY_TBS:
		return 300;
	case CRSF_MODULE_FAMILY_ELRS:
		return 150;
	default:
		return 250;
	}
}

static uint32_t crsf_param_auto_retry_ms(void)
{
	return crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS
			   ? 300u
			   : CRSF_PARAM_AUTO_RETRY_MS;
}

static void crsf_param_finish_load(const char *reason, uint8_t code)
{
	if (!g_runtime.param_load_enabled && !g_runtime.param_waiting_response) {
		return;
	}
	ESP_LOGI(TAG, "Parameter load finished (%s): last field=%u",
			 reason, (unsigned)g_runtime.param_request_field_id);
	// If some fields parsed but the last field timed out, mark the cache
	// loaded now: the auto-retry below then refreshes fields in place instead
	// of calling crsf_params_reset_device() and wiping the whole tree.
	if (code == 1) {
		(void)crsf_params_mark_loaded(CRSF_ADDRESS_DEST_MODULE);
	}
	// A cold module can accept the first parameter read before its endpoint is
	// ready; retry a partially answered load a couple of times instead of
	// leaving the handset stuck with no settings until a manual reload.
	if (code == 1 &&
		(g_runtime.param_timeout_count > 0 || g_runtime.param_resp_count == 0) &&
		g_runtime.param_auto_retries < 3) {
		g_runtime.param_auto_retries++;
		g_runtime.param_retry_due = xTaskGetTickCount() + pdMS_TO_TICKS(crsf_param_auto_retry_ms());
		ESP_LOGI(TAG, "Parameter load incomplete, auto-retry %u scheduled",
				 (unsigned)g_runtime.param_auto_retries);
	} else if (code == 1) {
		g_runtime.param_auto_retries = 0;
	}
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
	// Field 0 is the root folder (HooJ) and is not used by the UI. ELRS
	// 3.5.4-3.6.4 stopped registering it, so asking for it would stall the
	// loader for three timeouts; real parameters are ids 1..fields_count.
	g_runtime.param_request_field_id = 1;
	g_runtime.param_request_chunk = 0;
	g_runtime.param_waiting_response = false;
	g_runtime.param_retry_count = 0;
	g_runtime.param_last_request_tick = now;
	g_runtime.param_resp_count = 0;
	g_runtime.param_timeout_count = 0;
	g_runtime.param_retry_due = 0;
	if (strcmp(reason, "manual-trigger") == 0) {
		g_runtime.param_auto_retries = 0;
	}

	ESP_LOGI(TAG, "Starting parameter load (%s): fields 1..%u query_completed=%d",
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

	// ELRS modules answer within 500 ms (EdgeTX Lua: 50 x 10 ms); this
	// helper only supports ELRS modules.
	const TickType_t timeout = pdMS_TO_TICKS(crsf_param_field_timeout_ms());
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
		g_runtime.param_timeout_count++;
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
		crsf_param_finish_load("all fields requested", 1);
		return 0;
	}

	if (g_runtime.param_request_field_id >= CRSF_PARAM_MAX) {
		crsf_param_finish_load("field limit reached", 2);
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

bool crsf_driver_param_load_active(void)
{
	return g_runtime.param_load_enabled || g_runtime.param_waiting_response;
}

bool crsf_driver_trigger_param_load(void)
{
	if (!g_runtime.settings_mode) {
		return false;
	}
	if (crsf_driver_param_load_active()) {
		return false;
	}
	// Do not let the BLE task pre-empt a pending driver auto-retry or spin
	// when device info did not advertise any fields.
	if (g_runtime.pending_param_count == 0 || g_runtime.param_retry_due != 0) {
		return false;
	}
	// Queue the request; the CRSF task owns all parameter state.
	portENTER_CRITICAL(&g_runtime_lock);
	g_runtime.param_load_request = true;
	portEXIT_CRITICAL(&g_runtime_lock);
	return true;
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

void crsf_driver_get_telemetry_snapshot(crsf_telemetry_t *out)
{
	if (!out) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	memcpy(out, &g_telemetry, sizeof(*out));
	portEXIT_CRITICAL(&g_status_lock);
}

bool crsf_driver_write_param(uint8_t device_id, uint8_t field_id,
                             const uint8_t *value, size_t len)
{
	if (!value || len == 0 || len > CRSF_MAX_FRAME_LEN - 7 ||
	    !g_runtime.settings_mode) {
		return false;
	}

	// TBS expects a START/CONFIRM step instead of the ELRS one-shot execute
	// value; map it here so the board UI and the BLE app share the path.
	uint8_t mapped = 0;
	if (device_id == CRSF_ADDRESS_DEST_MODULE && len == 1 &&
	    crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS) {
		crsf_param_field_t field;
		if (crsf_params_get_field_snapshot(device_id, field_id, &field) &&
		    (field.type & CRSF_PARAM_FIELD_TYPE_MASK) == PARAM_FIELD_COMMAND) {
			mapped = module_command_map_write(field.command_status, value[0]);
			value = &mapped;
			if (mapped == CRSF_CMD_STATUS_START ||
			    mapped == CRSF_CMD_STATUS_CONFIRM) {
				crsf_cmd_poll_arm(field_id);
			}
		}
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

bool crsf_driver_send_model_id(uint8_t model_id)
{
#if !ELRS_HELPER_ENABLE_ELRS
	// TBS-only build: there is no ELRS model-select command to stage.
	return false;
#endif
	if (model_id > CRSF_MODEL_ID_MAX) {
		return false;
	}
	bool changed = false;
	portENTER_CRITICAL(&g_runtime_lock);
	changed = (g_runtime.model_id != model_id);
	g_runtime.model_id = model_id;
	crsf_runtime_refresh_model_id_frame();
	// The bridge gap scheduler sends the pending frame in either mode.
	g_runtime.model_id_bridge_pending = true;
	portEXIT_CRITICAL(&g_runtime_lock);
	if (changed) {
		crsf_model_id_nvs_save(model_id);
	}
	return true;
}

bool crsf_driver_request_elrs_status(void)
{
#if !ELRS_HELPER_ENABLE_ELRS
	// TBS-only build: there is no ELRS status endpoint to ask.
	return false;
#endif
	if (crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS) {
		return false;
	}
	uint8_t zero = 0;
	// ELRS sends the 0x2E status when parameter 0 is written with value 0.
	return crsf_driver_write_param(CRSF_ADDRESS_DEST_MODULE, 0, &zero, 1);
}

bool crsf_driver_request_uid(void)
{
#if !ELRS_HELPER_ENABLE_ELRS
	return false;
#endif
	if (crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS) {
		return false;
	}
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
#if !ELRS_HELPER_ENABLE_ELRS
	return false;
#endif
	if (crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS) {
		return false;
	}
	// An empty payload clears the binding phrase (ELRS RxTxEndpoint accepts
	// payloadLen 0); non-empty phrases are limited by the 16-byte MSP slot.
	if ((!phrase && len > 0) || len > 16) {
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
	crsf_params_init();
	g_last_alive_rx_tick = 0;

	memset(&g_runtime, 0, sizeof(g_runtime));
	g_runtime.module_alive = false;
	uint8_t stored_model_id = (uint8_t)CRSF_MODEL_ID_DEFAULT;
	if (crsf_model_id_nvs_load(&stored_model_id)) {
		g_runtime.model_id = stored_model_id;
	} else {
		g_runtime.model_id = (uint8_t)CRSF_MODEL_ID_DEFAULT;
	}
	crsf_runtime_refresh_model_id_frame();
	g_runtime.ping_len = crsf_build_ping_frame(g_runtime.ping_frame);
	crsf_soft_init_reset(&g_runtime.soft_init);
	// EdgeTX sends the model-select command in the first CRSF slot after
	// boot, before the initial device ping; arm the same initial sync here.
	g_runtime.model_id_bridge_pending = true;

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

uint8_t crsf_driver_get_model_id(void)
{
	return g_runtime.model_id;
}

void crsf_driver_set_transport_family(crsf_module_family_t family)
{
	portENTER_CRITICAL(&g_status_lock);
	s_module_family = family;
	portEXIT_CRITICAL(&g_status_lock);
	if (family != CRSF_MODULE_FAMILY_TBS) {
		crsf_cmd_poll_clear();
	}
}

crsf_module_family_t crsf_driver_get_module_family(void)
{
	portENTER_CRITICAL(&g_status_lock);
	const crsf_module_family_t family = s_module_family;
	portEXIT_CRITICAL(&g_status_lock);
	return family;
}

uint32_t crsf_driver_get_current_baudrate(void)
{
	// Read the UART owner's live value: the link probe switches the module
	// line between candidates (3.75M / 400k / 115200) at runtime.
	return halfduplex_uart_get_baudrate();
}

uint32_t crsf_driver_get_current_period_ms(void)
{
	return CRSF_SETTINGS_PERIOD_MS;
}

int crsf_driver_send_frame_blocking(const uint8_t *buf, size_t len)
{
	if (!buf || len == 0U || !g_runtime.settings_mode) {
		return -1;
	}

	const int written = halfduplex_uart_send_blocking(buf, len);
	if (written != (int)len) {
		ESP_LOGW(TAG, "short write: %d/%d", written, (int)len);
	}

	return written;
}

static bool crsf_rx_model_send_ping(void)
{
	uint8_t frame[6];
	frame[0] = CRSF_UART_SYNC;
	frame[1] = 4;
	frame[2] = CRSF_FRAMETYPE_PING;
	frame[3] = CRSF_ADDRESS_RX;
	frame[4] = CRSF_ADDRESS_SOURCE_RADIO;
	frame[5] = crsf_crc8(&frame[2], 3);
	return crsf_driver_send_frame_blocking(frame, sizeof(frame)) ==
	       (int)sizeof(frame);
}

static bool crsf_rx_model_send_read(uint8_t field_id)
{
	uint8_t frame[CRSF_FRAME_MAX_LEN];
	const size_t len = crsf_params_build_request_frame(
		CRSF_ADDRESS_RX, field_id, 0, frame);
	return len > 0 &&
	       crsf_driver_send_frame_blocking(frame, len) == (int)len;
}

static bool crsf_rx_model_try_send(TickType_t now, const crsf_status_t *status)
{
#if !ELRS_HELPER_ENABLE_ELRS
	return false;
#endif
	if (crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS) {
		return false;
	}
	if (!g_runtime.settings_mode || !status->query_completed ||
	    !status->device_info_ready) {
		return false;
	}
	// Let the module parameter loader finish first; it already owns the bus.
	if (g_runtime.param_load_enabled || g_runtime.param_waiting_response) {
		return false;
	}
	crsf_elrs_status_t es;
	crsf_driver_get_elrs_status_snapshot(&es);
	const bool link_ok = es.valid && es.connected &&
		(now - es.last_tick) <= pdMS_TO_TICKS(3000);
	if (!link_ok) {
		if (s_rx_model.phase != CRSF_RX_MODEL_IDLE) {
			s_rx_model.phase = CRSF_RX_MODEL_IDLE;
			s_rx_model.attempts = 0;
		}
		return false;
	}

	switch (s_rx_model.phase) {
	case CRSF_RX_MODEL_IDLE:
		if ((int32_t)(now - s_rx_model.next_due) < 0) {
			return false;
		}
		if (!crsf_rx_model_send_ping()) {
			s_rx_model.next_due = now + pdMS_TO_TICKS(500);
			return true;
		}
		s_rx_model.phase = CRSF_RX_MODEL_WAIT_INFO;
		s_rx_model.attempts = 1;
		s_rx_model.deadline =
			now + pdMS_TO_TICKS(CRSF_RX_MODEL_PING_TIMEOUT_MS);
		return true;
	case CRSF_RX_MODEL_READ_READY:
		if (s_rx_model.fldcnt < 2) {
			crsf_rx_model_fail_attempt();
			return false;
		}
		if (!crsf_rx_model_send_read((uint8_t)(s_rx_model.fldcnt - 1u))) {
			s_rx_model.next_due = now + pdMS_TO_TICKS(500);
			s_rx_model.phase = CRSF_RX_MODEL_IDLE;
			return true;
		}
		s_rx_model.phase = CRSF_RX_MODEL_WAIT_VALUE;
		s_rx_model.attempts = 1;
		s_rx_model.deadline =
			now + pdMS_TO_TICKS(CRSF_RX_MODEL_READ_TIMEOUT_MS);
		return true;
	case CRSF_RX_MODEL_WAIT_INFO:
		if ((int32_t)(now - s_rx_model.deadline) < 0) {
			return false;
		}
		if (s_rx_model.attempts >= CRSF_RX_MODEL_MAX_ATTEMPTS) {
			crsf_rx_model_fail_attempt();
			return false;
		}
		if (!crsf_rx_model_send_ping()) {
			crsf_rx_model_fail_attempt();
			return false;
		}
		s_rx_model.attempts++;
		s_rx_model.deadline =
			now + pdMS_TO_TICKS(CRSF_RX_MODEL_PING_TIMEOUT_MS);
		return true;
	case CRSF_RX_MODEL_WAIT_VALUE:
		if ((int32_t)(now - s_rx_model.deadline) < 0) {
			return false;
		}
		if (s_rx_model.attempts >= CRSF_RX_MODEL_MAX_ATTEMPTS ||
		    s_rx_model.fldcnt < 2) {
			crsf_rx_model_fail_attempt();
			return false;
		}
		if (!crsf_rx_model_send_read((uint8_t)(s_rx_model.fldcnt - 1u))) {
			crsf_rx_model_fail_attempt();
			return false;
		}
		s_rx_model.attempts++;
		s_rx_model.deadline =
			now + pdMS_TO_TICKS(CRSF_RX_MODEL_READ_TIMEOUT_MS);
		return true;
	default:
		s_rx_model.phase = CRSF_RX_MODEL_IDLE;
		return false;
	}
}

// ---- Bridge mode ----

void crsf_driver_bridge_feed_frame(const uint8_t *frame, size_t len, bool from_radio)
{
	if (!frame || len < 4 || len > 64) {
		return;
	}
	uint8_t buf[64];
	memcpy(buf, frame, len);
	if (!from_radio) {
		// Rewrite the module sync byte (0xC8) to the radio's 0xEA; the CRC
		// starts at the frame type so it stays valid.
		buf[0] = CRSF_ADDRESS_SOURCE_RADIO;
	}
	portENTER_CRITICAL(&g_status_lock);
	g_status.rx_total_bytes += (uint32_t)len;
	portEXIT_CRITICAL(&g_status_lock);
	crsf_consume_rx_bytes(buf, len);
}

void crsf_driver_bridge_poll(void)
{
	const TickType_t now = xTaskGetTickCount();
	crsf_handle_module_alive_state(now, &g_runtime.soft_init);

	// Consume a parameter load request queued by the UI/BLE task.
	bool load_requested = false;
	portENTER_CRITICAL(&g_runtime_lock);
	if (g_runtime.param_load_request) {
		g_runtime.param_load_request = false;
		load_requested = true;
	}
	portEXIT_CRITICAL(&g_runtime_lock);
	if (load_requested && g_runtime.settings_mode) {
		crsf_start_param_load_now(now, "manual-trigger");
	}

	if (!g_runtime.settings_mode) {
		return;
	}

	if (!g_runtime.param_load_enabled &&
		g_runtime.param_retry_due != 0 &&
		(int32_t)(now - g_runtime.param_retry_due) >= 0) {
		g_runtime.param_retry_due = 0;
		crsf_start_param_load_now(now, "auto-retry");
	}

	crsf_param_timeout_check(now);
}

// Send the next helper-originated frame queued by the CONFIG session (BLE or
// local UI). The bridge calls this only when the module UART line has a free
// gap; no frame is sent here while just monitoring. Returns true when a frame
// was emitted (or an RX-model attempt consumed the slot).
static bool crsf_cmd_poll_try_send(TickType_t now)
{
	bool active = false;
	bool seen_busy = false;
	uint8_t field_id = 0;
	TickType_t next_tick = 0;
	TickType_t deadline = 0;

	portENTER_CRITICAL(&g_runtime_lock);
	active = s_cmd_poll.active;
	seen_busy = s_cmd_poll.seen_busy;
	field_id = s_cmd_poll.field_id;
	next_tick = s_cmd_poll.next_tick;
	deadline = s_cmd_poll.deadline;
	portEXIT_CRITICAL(&g_runtime_lock);
	if (!active) {
		return false;
	}
	if (crsf_driver_get_module_family() != CRSF_MODULE_FAMILY_TBS) {
		crsf_cmd_poll_clear();
		return false;
	}

	crsf_param_field_t field;
	if (!crsf_params_get_field_snapshot(CRSF_ADDRESS_DEST_MODULE, field_id, &field)) {
		crsf_cmd_poll_clear();
		return false;
	}
	if (field.command_status != CRSF_CMD_STATUS_READY) {
		seen_busy = true;
		portENTER_CRITICAL(&g_runtime_lock);
		s_cmd_poll.seen_busy = true;
		portEXIT_CRITICAL(&g_runtime_lock);
	}
	if (seen_busy && field.command_status == CRSF_CMD_STATUS_READY) {
		crsf_cmd_poll_clear();
		return false;
	}
	if ((int32_t)(now - next_tick) < 0) {
		return false;
	}
	if ((int32_t)(now - deadline) >= 0) {
		crsf_cmd_poll_clear();
		return false;
	}

	uint8_t frame[CRSF_MAX_FRAME_LEN];
	const uint8_t poll = CRSF_CMD_STATUS_POLL;
	const size_t len = crsf_params_build_write_frame(
		CRSF_ADDRESS_DEST_MODULE, field_id, &poll, 1, frame);
	if (len == 0) {
		crsf_cmd_poll_clear();
		return false;
	}
	(void)crsf_driver_send_frame_blocking(frame, len);
	portENTER_CRITICAL(&g_runtime_lock);
	s_cmd_poll.next_tick = now + pdMS_TO_TICKS(CRSF_CMD_POLL_INTERVAL_MS);
	portEXIT_CRITICAL(&g_runtime_lock);
	return true;
}

bool crsf_driver_bridge_send_pending(TickType_t now)
{
	if (!g_runtime.settings_mode) {
		return false;
	}

	// MSP-over-CRSF requests (UID read / bind phrase) go first.
	uint8_t msp_buf[32];
	size_t msp_len = 0;
	bool send_msp = false;
	portENTER_CRITICAL(&g_runtime_lock);
	if (g_runtime.msp_pending) {
		g_runtime.msp_pending = false;
		msp_len = g_runtime.msp_len;
		if (msp_len <= sizeof(msp_buf)) {
			memcpy(msp_buf, g_runtime.msp_frame, msp_len);
			send_msp = msp_len > 0;
		}
	}
	portEXIT_CRITICAL(&g_runtime_lock);
	if (send_msp) {
		(void)crsf_driver_send_frame_blocking(msp_buf, msp_len);
		return true;
	}

	// Parameter writes take priority over parameter reads and keep-alives;
	// pace them like EdgeTX Lua so queued saves are not coalesced.
	uint8_t write_buf[CRSF_MAX_FRAME_LEN];
	size_t write_len = 0;
	const bool write_slot_due =
		s_last_write_tx_tick == 0 ||
		(TickType_t)(now - s_last_write_tx_tick) >=
			pdMS_TO_TICKS(CRSF_PARAM_WRITE_SPACING_MS);
	if (write_slot_due && crsf_pop_write_frame(write_buf, &write_len)) {
		s_last_write_tx_tick = now;
		(void)crsf_driver_send_frame_blocking(write_buf, write_len);
		return true;
	}

	// TBS command progress polls (status POLL) until the module reports READY.
	if (crsf_cmd_poll_try_send(now)) {
		return true;
	}

	// Parameter read requests (0x2C).
	uint8_t tx_buf[CRSF_FRAME_MAX_LEN];
	const size_t tx_len = crsf_param_try_build_frame(tx_buf, now);
	if (tx_len > 0) {
		(void)crsf_driver_send_frame_blocking(tx_buf, tx_len);
		return true;
	}

	// Receiver Model ID lookup (ping/read) once the tree finished loading.
	const crsf_status_t *status = crsf_driver_get_status();
	if (crsf_rx_model_try_send(now, status)) {
		return true;
	}

	return false;
}

bool crsf_driver_bridge_send_ping(void)
{
	if (g_runtime.ping_len == 0) {
		return false;
	}
	const int written =
		halfduplex_uart_send_blocking(g_runtime.ping_frame, g_runtime.ping_len);
	return written == (int)g_runtime.ping_len;
}

bool crsf_driver_bridge_send_elrs_status_request(void)
{
#if !ELRS_HELPER_ENABLE_ELRS
	return false;
#endif
	if (crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS) {
		// This write to parameter 0 only triggers the ELRS 0x2E status reply;
		// never send it to a TBS module (field 0 does not exist there).
		return false;
	}
	uint8_t frame[CRSF_MAX_FRAME_LEN];
	const uint8_t zero = 0;
	const size_t len = crsf_params_build_write_frame(
		CRSF_ADDRESS_DEST_MODULE, 0, &zero, 1, frame);
	if (len == 0) {
		return false;
	}
	const int written = halfduplex_uart_send_blocking(frame, len);
	return written == (int)len;
}

bool crsf_driver_bridge_model_id_pending(void)
{
	portENTER_CRITICAL(&g_runtime_lock);
	const bool pending = g_runtime.model_id_bridge_pending &&
	                     g_runtime.model_id_len > 0;
	portEXIT_CRITICAL(&g_runtime_lock);
	return pending;
}

bool crsf_driver_bridge_send_model_id(void)
{
	if (crsf_driver_get_module_family() == CRSF_MODULE_FAMILY_TBS) {
		// TBS modules pick their model themselves; never send the ELRS
		// model-select command to them.
		portENTER_CRITICAL(&g_runtime_lock);
		g_runtime.model_id_bridge_pending = false;
		portEXIT_CRITICAL(&g_runtime_lock);
		return false;
	}
#if !ELRS_HELPER_ENABLE_ELRS
	portENTER_CRITICAL(&g_runtime_lock);
	g_runtime.model_id_bridge_pending = false;
	portEXIT_CRITICAL(&g_runtime_lock);
	return false;
#endif
	uint8_t frame[10];
	size_t len = 0;
	portENTER_CRITICAL(&g_runtime_lock);
	if (g_runtime.model_id_bridge_pending &&
	    g_runtime.model_id_len > 0 &&
	    g_runtime.model_id_len <= sizeof(frame)) {
		len = g_runtime.model_id_len;
		memcpy(frame, g_runtime.model_id_frame, len);
		// Clear before transmitting: a concurrent SET_MODEL_ID that updates
		// the frame while this send is in flight re-arms the flag and must
		// not be lost when the older frame finishes.
		g_runtime.model_id_bridge_pending = false;
	} else if (g_runtime.model_id_len == 0) {
		g_runtime.model_id_bridge_pending = false;
	}
	portEXIT_CRITICAL(&g_runtime_lock);
	if (len == 0) {
		return false;
	}
	const int written = halfduplex_uart_send_blocking(frame, len);
	if (written != (int)len) {
		portENTER_CRITICAL(&g_runtime_lock);
		g_runtime.model_id_bridge_pending = true;
		portEXIT_CRITICAL(&g_runtime_lock);
		return false;
	}
	return true;
}

void crsf_driver_set_bridge_settings_mode(bool enable)
{
	if (enable) {
		portENTER_CRITICAL(&g_status_lock);
		fc_msp_cancel(FC_MSP_ERR_CANCELLED);
		portEXIT_CRITICAL(&g_status_lock);
	}
	portENTER_CRITICAL(&g_runtime_lock);
	g_runtime.settings_mode = enable;
	// Starting or ending a CONFIG session cancels only helper-originated
	// configuration traffic. Link/telemetry state, module_alive, device info
	// and the forwarding queues stay untouched so RC forwarding continues.
	g_runtime.param_load_enabled = false;
	g_runtime.param_load_request = false;
	g_runtime.param_waiting_response = false;
	g_runtime.param_retry_count = 0;
	g_runtime.param_last_request_tick = 0;
	g_runtime.param_request_field_id = 1;
	g_runtime.param_request_chunk = 0;
	g_runtime.param_retry_due = 0;
	g_runtime.param_auto_retries = 0;
	g_runtime.msp_pending = false;
	g_write_head = 0;
	g_write_tail = 0;
	s_cmd_poll.active = false;
	s_cmd_poll.seen_busy = false;
	if (!enable && g_runtime.module_alive) {
		// Re-sync the model ID once after a CONFIG session: the module may
		// have rebooted during it (for example after a bind-phrase write).
		g_runtime.model_id_bridge_pending = true;
	}
	portEXIT_CRITICAL(&g_runtime_lock);

	s_last_write_tx_tick = 0;
	crsf_rx_model_state_reset();
	crsf_params_end_load();
	// Clear the parameter cache on both transitions: CONFIG always starts a
	// fresh tree load, and monitor mode must not keep a stale config cache.
	crsf_params_init();
}


// ---- FC mode fetch over CRSF MSP (bridge forwarding mode) ----

bool crsf_driver_fc_msp_start(void)
{
	portENTER_CRITICAL(&g_status_lock);
	if (g_runtime.settings_mode) {
		portEXIT_CRITICAL(&g_status_lock);
		return false;
	}
	const bool ok = fc_msp_begin(crsf_now_ms());
	portEXIT_CRITICAL(&g_status_lock);
	return ok;
}

void crsf_driver_fc_msp_cancel(uint8_t error)
{
	portENTER_CRITICAL(&g_status_lock);
	fc_msp_cancel(error);
	portEXIT_CRITICAL(&g_status_lock);
}

bool crsf_driver_fc_msp_active(void)
{
	portENTER_CRITICAL(&g_status_lock);
	fc_msp_status_t st;
	fc_msp_get_status(&st);
	portEXIT_CRITICAL(&g_status_lock);
	return st.state == FC_MSP_STATE_RUNNING;
}

void crsf_driver_bridge_fc_msp_tick(void)
{
	portENTER_CRITICAL(&g_status_lock);
	fc_msp_tick(crsf_now_ms());
	portEXIT_CRITICAL(&g_status_lock);
}

bool crsf_driver_bridge_fc_msp_wants_request(void)
{
	portENTER_CRITICAL(&g_status_lock);
	const bool wants = !g_runtime.settings_mode && fc_msp_wants_request();
	portEXIT_CRITICAL(&g_status_lock);
	return wants;
}

bool crsf_driver_bridge_fc_msp_send_request(void)
{
	uint8_t frame[FC_MSP_REQUEST_MAX];
	size_t len = 0;

	portENTER_CRITICAL(&g_status_lock);
	const bool ready = !g_runtime.settings_mode && fc_msp_wants_request() &&
	                   fc_msp_build_request(frame, sizeof(frame), &len);
	portEXIT_CRITICAL(&g_status_lock);
	if (!ready) {
		return false;
	}

	const int written = halfduplex_uart_send_blocking(frame, len);
	portENTER_CRITICAL(&g_status_lock);
	/* Even a short/failed write enters the in-flight state so the normal
	 * timeout/retry path drives the next attempt instead of hammering UART. */
	fc_msp_mark_request_sent(crsf_now_ms());
	portEXIT_CRITICAL(&g_status_lock);
	return written == (int)len;
}

void crsf_driver_get_fc_msp_status_snapshot(fc_msp_status_t *out)
{
	if (!out) {
		return;
	}
	portENTER_CRITICAL(&g_status_lock);
	fc_msp_get_status(out);
	portEXIT_CRITICAL(&g_status_lock);
}

bool crsf_driver_get_fc_msp_mode_snapshot(uint8_t index, fc_msp_mode_t *out)
{
	if (!out) {
		return false;
	}
	portENTER_CRITICAL(&g_status_lock);
	const bool ok = fc_msp_get_mode(index, out);
	portEXIT_CRITICAL(&g_status_lock);
	return ok;
}
