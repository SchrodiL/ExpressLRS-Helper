#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define CRSF_FRAME_MAX_LEN 26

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
} crsf_param_field_type_t;

#define CRSF_PARAM_FIELD_HIDDEN_FLAG 0x80

// Maximum parameters per device (reduced to save RAM on ESP32-C3)
#define CRSF_PARAM_MAX 32

// Parameter field definition (cached)
typedef struct {
	uint8_t id;
	uint8_t parent;
	uint8_t type;
	bool hidden;
	char name[32];

	// Numeric storage
	uint32_t value;
	int32_t min;
	int32_t max;
	int32_t default_val;
	uint64_t value_u64;
	uint64_t min_u64;
	uint64_t max_u64;
	uint64_t default_u64;
	int64_t value_i64;
	int64_t min_i64;
	int64_t max_i64;
	int64_t default_i64;
	uint8_t decimals;

	char unit[8];
	char values[256];
	char info_value[64];
	uint8_t command_status;
	uint8_t command_timeout;
	char command_info[64];

	float float_value;
	float float_min;
	float float_max;
	float float_default;

	char string_value[64];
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
void crsf_params_handle_response(const uint8_t *frame, size_t frame_len);
const crsf_param_field_t *crsf_params_get_field(uint8_t device_id, uint8_t field_id);
const crsf_param_device_t *crsf_params_get_device(uint8_t device_id);
void crsf_params_print_device(uint8_t device_id);

// 参数加载完成回调（由 crsf_driver 注册，在 handle_response 内部调用）
typedef void (*crsf_params_loaded_cb_t)(uint8_t device_id);
void crsf_params_set_loaded_callback(crsf_params_loaded_cb_t cb);

size_t crsf_params_build_request_frame(uint8_t device_id, uint8_t field_id, uint8_t chunk,
									   uint8_t out[CRSF_FRAME_MAX_LEN]);
size_t crsf_params_build_request_settings_frame(uint8_t device_id,
											uint8_t out[CRSF_FRAME_MAX_LEN]);
size_t crsf_params_build_request_settings_frame_extended(uint8_t device_id,
												 uint8_t out[CRSF_FRAME_MAX_LEN]);
size_t crsf_params_build_write_frame(uint8_t device_id, uint8_t field_id, const uint8_t *value,
									 size_t value_len, uint8_t out[CRSF_FRAME_MAX_LEN]);
