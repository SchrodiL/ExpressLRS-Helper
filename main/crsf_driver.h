#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "esp_err.h"
#include "fc_msp.h"
#include "module_family.h"

#define CRSF_CHANNELS_COUNT 16
#define CRSF_FRAME_MAX_LEN  26

#define CRSF_RX_MODEL_ID_UNKNOWN 0xFFu
#define CRSF_RX_MODEL_ID_OFF     0xFEu

// ELRS sends link RSSI as a signed negative int8 stored in a uint8_t
// (e.g. -48 dBm -> 0xD0 = 208), while some handset paths use the CRSF
// positive magnitude convention (48). Normalise both to a positive dBm
// magnitude so the UI and alerts always see the same units.
static inline uint8_t crsf_rssi_to_magnitude(uint8_t raw)
{
	if (raw == 0) {
		return 0;
	}
	if (raw >= 128) {
		return (uint8_t)(256u - (unsigned)raw);
	}
	return raw;
}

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
	bool connected;
	bool query_completed;
	bool device_info_ready;
	char device_name[32];
	uint8_t fw_major;
	uint8_t fw_minor;
	uint8_t fw_revision;
	uint8_t uid[6];          // ELRS 4.1+ UID read over MSP-over-CRSF
	bool uid_valid;
	// Receiver Model ID read from the RX CRSF parameter "Model Id" over the
	// air link (0..254, 0xFE = Off, 0xFF = unknown).
	uint8_t rx_model_id;
	bool rx_model_id_valid;
	uint32_t rx_valid_frames;
	uint32_t rx_total_bytes;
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

// Passive monitor counters. Populated from every valid frame observed on the
// radio and module buses.
typedef struct {
	uint32_t radio_frames;    // dest 0xEE: radio -> module
	uint32_t module_frames;   // dest 0xEA: module -> radio
	uint32_t other_frames;
	uint32_t crc_errors;
	uint32_t total_frames;
	TickType_t last_radio_tick;
	TickType_t last_module_tick;
	TickType_t channels_tick;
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

// Standard CRSF telemetry frames forwarded by the module from the
// receiver/FC. Parsed passively on every valid frame (forwarding mode
// included); every member carries its own valid flag and last_tick.
typedef struct {
	bool valid;
	int16_t voltage_dv;      // 0.1 V
	int16_t current_da;      // 0.1 A
	uint32_t capacity_mah;   // consumed capacity, mAh
	uint8_t remaining_pct;   // 0..100 %
	TickType_t last_tick;
} crsf_battery_t;

typedef struct {
	bool valid;
	int32_t latitude;        // deg * 1e7
	int32_t longitude;       // deg * 1e7
	uint16_t groundspeed;    // 0.1 km/h
	uint16_t heading;        // 0.01 deg
	uint16_t altitude;       // m + 1000
	uint8_t satellites;
	TickType_t last_tick;
} crsf_gps_t;

typedef struct {
	bool valid;
	int16_t vspeed_cms;      // cm/s
	TickType_t last_tick;
} crsf_vario_t;

typedef struct {
	bool valid;
	uint16_t altitude;       // dm + 10000, or metres if bit 15 is set
	int16_t vspeed_cms;      // cm/s
	TickType_t last_tick;
} crsf_baro_t;

typedef struct {
	bool valid;
	uint16_t speed_0_1kmh;   // 0.1 km/h
	TickType_t last_tick;
} crsf_airspeed_t;

typedef struct {
	bool valid;
	int16_t pitch;           // rad * 10000
	int16_t roll;            // rad * 10000
	int16_t yaw;             // rad * 10000
	TickType_t last_tick;
} crsf_attitude_t;

typedef struct {
	bool valid;
	char mode[16];
	TickType_t last_tick;
} crsf_flight_mode_t;

typedef struct {
	bool valid;
	uint32_t rate_tenth_us;  // requested RC interval, 0.1 us units
	int32_t offset_tenth_us; // timing offset, 0.1 us units
	TickType_t last_tick;
} crsf_handset_sync_t;

typedef struct {
	bool valid;
	int16_t year;
	uint8_t month;
	uint8_t day;
	uint8_t hour;
	uint8_t minute;
	uint8_t second;
	uint16_t millisecond;
	TickType_t last_tick;
} crsf_gps_time_t;

typedef struct {
	bool valid;
	uint8_t source_id;
	uint8_t motor_count;
	int32_t rpm[19];         // signed 24-bit values, sign-extended
	TickType_t last_tick;
} crsf_rpm_t;

typedef struct {
	bool valid;
	uint8_t source_id;
	uint8_t sensor_count;
	int16_t temp_dc[20];     // deci-degrees C
	TickType_t last_tick;
} crsf_temp_t;

typedef struct {
	bool valid;
	uint8_t source_id;
	uint8_t cell_count;
	uint16_t cell_mv[29];    // millivolts per cell
	TickType_t last_tick;
} crsf_cells_t;

typedef struct {
	crsf_battery_t battery;
	crsf_gps_t gps;
	crsf_vario_t vario;
	crsf_baro_t baro;
	crsf_airspeed_t airspeed;
	crsf_attitude_t attitude;
	crsf_flight_mode_t flight_mode;
	crsf_handset_sync_t handset_sync;
	crsf_gps_time_t gps_time;
	crsf_rpm_t rpm;
	crsf_temp_t temp;
	crsf_cells_t cells;
} crsf_telemetry_t;

esp_err_t crsf_driver_init(void);
// CRSF-task internal view (not thread safe). UI tasks must use the snapshots below.
const crsf_status_t *crsf_driver_get_status(void);
// Thread-safe copy of the status for the UI task.
void crsf_driver_get_status_snapshot(crsf_status_t *out);

// 获取事件队列（供 ui_task 消费）
QueueHandle_t crsf_driver_get_event_queue(void);

size_t crsf_build_model_id_frame(uint8_t model_id, uint8_t out[10]);
size_t crsf_build_ping_frame(uint8_t out[6]);

uint8_t crsf_driver_get_model_id(void);
// Module family detected from the 0x29 device name (or the probe candidate).
// The driver gates ELRS-only traffic on it.
void crsf_driver_set_transport_family(crsf_module_family_t family);
crsf_module_family_t crsf_driver_get_module_family(void);
// Validate (0..63), persist to NVS and queue the CRSF model-select command
// (0x32/0x10/0x05, EdgeTX createCrossfireModelIDFrame framing). The bridge
// gap scheduler sends it in either monitor or CONFIG mode.
bool crsf_driver_send_model_id(uint8_t model_id);

int crsf_driver_send_frame_blocking(const uint8_t *buf, size_t len);

// True while a parameter-tree load is already running (CONFIG session).
// BLE reload handling uses this to coalesce duplicate requests instead of
// reporting FAILED while the in-flight load still refreshes the tree.
bool crsf_driver_param_load_active(void);
bool crsf_driver_trigger_param_load(void);

// Bridge mode: the bridge task forwards radio <-> module frames and feeds
// complete frames here for the passive monitor/telemetry snapshots. Helper
// frames are scheduled by the bridge in free gaps of the module UART; the
// traffic can include device ping/model ID, ELRS status query, FC MSP tunnel
// and, during CONFIG, parameter reads/writes, UID/bind phrase MSP and RX
// Model ID lookup. RC forwarding is never paused for any of them.
// from_radio=true: frame captured from the radio side (0xEE ... unchanged).
// from_radio=false: frame captured from the module side (0xC8 ...).
void crsf_driver_bridge_feed_frame(const uint8_t *frame, size_t len, bool from_radio);
// Call periodically from the bridge task: runs the module alive timeout and,
// during CONFIG, consumes parameter-load requests/auto-retries/timeouts.
void crsf_driver_bridge_poll(void);
// During a CONFIG session: send the next queued helper frame (UID/bind MSP,
// parameter write, parameter read request or RX Model ID lookup) on the
// module UART. The bridge calls this only when the line has a free gap.
bool crsf_driver_bridge_send_pending(TickType_t now);
// Send the device-ping frame (0x28) on the module UART from an idle gap.
bool crsf_driver_bridge_send_ping(void);
// Send the ELRS status request (param 0 = 0) on the module UART; the module
// answers with a 0x2E status frame.
bool crsf_driver_bridge_send_elrs_status_request(void);
// Tell the module the helper's persisted model ID (CRSF command
// 0x32/0x10/0x05, no reply). Pending is armed at boot, when the module comes
// alive and when the ID changes; the bridge sends it in a line gap.
bool crsf_driver_bridge_model_id_pending(void);
bool crsf_driver_bridge_send_model_id(void);

// CONFIG session ownership (local UI or BLE). Entering/leaving only cancels
// or prepares helper configuration traffic (parameter loader, write/MSP
// queues, parameter cache); RC forwarding, module liveness and telemetry
// state are kept running by the bridge scheduler.
void crsf_driver_set_bridge_settings_mode(bool enable);

// Flight-controller mode fetch over CRSF MSP (forwarding mode only).
// crsf_driver_fc_msp_start() queues a fetch; the bridge task drives the
// requests/replies. Results stay available until the next fetch or reset.
bool crsf_driver_fc_msp_start(void);
void crsf_driver_fc_msp_cancel(uint8_t error);
bool crsf_driver_fc_msp_active(void);
void crsf_driver_bridge_fc_msp_tick(void);
bool crsf_driver_bridge_fc_msp_wants_request(void);
bool crsf_driver_bridge_fc_msp_send_request(void);
void crsf_driver_get_fc_msp_status_snapshot(fc_msp_status_t *out);
bool crsf_driver_get_fc_msp_mode_snapshot(uint8_t index, fc_msp_mode_t *out);

// Link statistics / passive monitor snapshots for the UI task.
void crsf_driver_get_link_stats_snapshot(crsf_link_stats_t *out);
void crsf_driver_get_monitor_snapshot(crsf_monitor_t *out);
// Battery / GPS / vario / baro / airspeed / attitude / flight mode / handset
// sync / GPS time / RPM / temperature / per-cell voltage frames observed on
// the module bus.
void crsf_driver_get_telemetry_snapshot(crsf_telemetry_t *out);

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

uint32_t crsf_driver_get_current_baudrate(void);
uint32_t crsf_driver_get_current_period_ms(void);
