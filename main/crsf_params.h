#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define CRSF_FRAME_MAX_LEN 26
#define CRSF_MAX_FRAME_LEN 64   // CRSF spec maximum, including sync byte and CRC

// CRSF Parameter frame types (EdgeTX aligned)
#define CRSF_FRAMETYPE_REQUEST_SETTINGS 0x2A
#define CRSF_FRAMETYPE_PARAM_REQUEST  0x2C
#define CRSF_FRAMETYPE_PARAM_RESPONSE 0x2B
#define CRSF_FRAMETYPE_PARAM_WRITE    0x2D
#define CRSF_FRAMETYPE_ELRS_INFO      0x2E

// Parameter field types (from EdgeTX)
typedef enum {
	PARAM_FIELD_UINT8 = 0,
	PARAM_FIELD_INT8 = 1,
	PARAM_FIELD_UINT16 = 2,
	PARAM_FIELD_INT16 = 3,
	PARAM_FIELD_UINT32 = 4,
	PARAM_FIELD_INT32 = 5,
	PARAM_FIELD_UINT64 = 6,
	PARAM_FIELD_INT64 = 7,
	PARAM_FIELD_FLOAT = 8,
	PARAM_FIELD_SELECT = 9,
	PARAM_FIELD_STRING = 10,
	PARAM_FIELD_FOLDER = 11,
	PARAM_FIELD_INFO = 12,
	PARAM_FIELD_COMMAND = 13,
	PARAM_FIELD_BACK = 14,
	PARAM_FIELD_DEVICE = 15,
	PARAM_FIELD_DEVICE_FOLDER = 16,
	PARAM_FIELD_OUT_OF_RANGE = 127,
} crsf_param_field_type_t;

#define CRSF_PARAM_FIELD_HIDDEN_FLAG 0x80
// ELRS 3.5 sets 0x40 on fields that only its own LUA script should hide.
// When talking to a generic handset origin (0xEA) it arrives unmodified, so
// the type bits are the low 6 bits only.
#define CRSF_PARAM_FIELD_ELRS_HIDDEN_FLAG 0x40
#define CRSF_PARAM_FIELD_TYPE_MASK 0x3F

/* Decode the 0x2B type byte: 0x7F is OUT_OF_RANGE regardless of the flags. */
static inline uint8_t crsf_param_type_from_raw(uint8_t raw)
{
	if ((raw & 0x7Fu) == (uint8_t)PARAM_FIELD_OUT_OF_RANGE) {
		return (uint8_t)PARAM_FIELD_OUT_OF_RANGE;
	}
	return raw & CRSF_PARAM_FIELD_TYPE_MASK;
}

// Maximum parameters per device. CRSF allows up to 64; ELRS reserves ids
// 0 (root folder) .. fields_count, so keep room for the full range.
#define CRSF_PARAM_MAX 64

// Parameter field definition (cached)
typedef struct {
	uint8_t id;
	uint8_t parent;
	uint8_t type;
	bool hidden;
	char name[32];

	// Numeric storage. A field has exactly one type, so the 32-bit,
	// unsigned 64-bit and signed 64-bit representations share one union.
	// Keeping all three sets separate cost 48 bytes per field (~6 KB here)
	// and DRAM is what the idle WiFi OTA hotspot depends on.
	union {
		struct {
			uint32_t value;
			int32_t min;
			int32_t max;
			int32_t default_val;
		};
		struct {
			uint64_t value_u64;
			uint64_t min_u64;
			uint64_t max_u64;
			uint64_t default_u64;
		};
		struct {
			int64_t value_i64;
			int64_t min_i64;
			int64_t max_i64;
			int64_t default_i64;
		};
	};
	uint8_t decimals;
	int32_t step;

	char unit[16];

	// Type-specific payload. A field has exactly one type (SELECT options,
	// INFO text, COMMAND state, numeric/FLOAT values or STRING text), so
	// these live in one union rather than side by side (~184 bytes saved
	// per field, ~11.5 KB for the 64-field cache).
	union {
		char values[320];
		struct {
			char info_value[48];
		};
		struct {
			uint8_t command_status;
			uint8_t command_timeout;
			char command_info[48];
		};
		struct {
			float float_value;
			float float_min;
			float float_max;
			float float_default;
		};
		struct {
			char string_value[64];
			uint8_t string_max_len;
		};
	};
} crsf_param_field_t;

// Parameter request state machine
typedef struct {
	uint8_t device_id;
	uint16_t field_count;
	uint8_t current_field_index;
	bool in_progress;
	uint8_t chunks_remain;
	uint8_t *chunk_buffer;
	size_t chunk_buffer_len;
} crsf_param_request_state_t;

// Parameter device cache
typedef struct {
	uint8_t device_id;
	uint8_t param_count;
	crsf_param_field_t params[CRSF_PARAM_MAX];
	bool loaded;
} crsf_param_device_t;

// Public API
void crsf_params_init(void);
void crsf_params_reset_device(uint8_t device_id);
void crsf_params_start_load(uint8_t device_id, uint16_t field_count);
void crsf_params_end_load(void);
void crsf_params_handle_response(const uint8_t *frame, size_t frame_len);
const crsf_param_field_t *crsf_params_get_field(uint8_t device_id, uint8_t field_id);
const crsf_param_device_t *crsf_params_get_device(uint8_t device_id);

// Thread-safe-ish copies for the UI task (fields are small and written only
// during load / write echo, so a snapshot may briefly straddle an update).
bool crsf_params_get_field_snapshot(uint8_t device_id, uint8_t field_id,
                                    crsf_param_field_t *out);
uint8_t crsf_params_get_count(uint8_t device_id);
bool crsf_params_is_loaded(uint8_t device_id);
// Mark a partially loaded tree as loaded once at least one field parsed, so
// an auto-retry preserves the cache instead of resetting the device.
bool crsf_params_mark_loaded(uint8_t device_id);
// Apply the value echoed back by the module after a 0x2D write.
void crsf_params_apply_write(uint8_t device_id, uint8_t field_id,
                             const uint8_t *value, size_t len);
// Apply an unsolicited 0x2B field update (value or visibility change).
void crsf_params_apply_field(uint8_t device_id, uint8_t field_id,
                             const uint8_t *payload, size_t len);
// Increments whenever a field is parsed by either path.
uint32_t crsf_params_get_revision(void);

// 参数加载完成回调（由 crsf_driver 注册，在 handle_response 内部调用）
typedef void (*crsf_params_loaded_cb_t)(uint8_t device_id);
void crsf_params_set_loaded_callback(crsf_params_loaded_cb_t cb);

size_t crsf_params_build_request_frame(uint8_t device_id, uint8_t field_id, uint8_t chunk,
									   uint8_t out[CRSF_FRAME_MAX_LEN]);
// Build a 0x2D parameter write frame.
// value_len is the type-dependent payload size: 1 byte for UINT8/INT8,
// TEXT_SELECTION and COMMAND status; 2 bytes for UINT16/INT16; 4 bytes for
// UINT32/INT32/FLOAT (big endian); up to 57 bytes for STRING.
// The destination buffer must hold CRSF_MAX_FRAME_LEN bytes.
// The device confirms a value write with a 0x2D echo (FLOAT/TEXT_SELECTION/
// STRING) or a 0x2B entry (COMMAND); ack handling is not wired up yet.
size_t crsf_params_build_write_frame(uint8_t device_id, uint8_t field_id, const uint8_t *value,
									 size_t value_len, uint8_t out[CRSF_MAX_FRAME_LEN]);
