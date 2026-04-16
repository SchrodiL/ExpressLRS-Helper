#include "crsf_params.h"

#include <string.h>
#include <stdio.h>

#include "esp_log.h"

static const char *TAG = "crsf_params";

#define MAX_DEVICES 8
#define PARAM_CHUNK_BUFFER_MAX 512

// CRC calculation (same as crsf_driver)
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

// Device parameter caches
static crsf_param_device_t g_param_devices[MAX_DEVICES];
static size_t g_param_device_count = 0;

// Current parameter request state
static crsf_param_request_state_t g_param_request;
static uint8_t g_param_chunk_buffer[PARAM_CHUNK_BUFFER_MAX];

// 参数加载完成回调（由 crsf_driver 注册）
static crsf_params_loaded_cb_t g_loaded_cb = NULL;

void crsf_params_set_loaded_callback(crsf_params_loaded_cb_t cb)
{
	g_loaded_cb = cb;
}

// Forward declaration
static size_t crsf_params_parse_string_at(const uint8_t *data, size_t offset, size_t max_len,
										  char *out, size_t out_len);
static size_t crsf_params_parse_raw_until_nul(const uint8_t *data, size_t offset, size_t max_len,
									 char *out, size_t out_len);
static const char *crsf_params_type_name(uint8_t type);
static size_t crsf_params_parse_small_numeric_field(crsf_param_field_t *field,
										const uint8_t *payload,
										size_t offset,
										size_t payload_len,
										bool is_signed,
										size_t width);
static size_t crsf_params_parse_large_numeric_field(crsf_param_field_t *field,
										const uint8_t *payload,
										size_t offset,
										size_t payload_len,
										bool is_signed,
										size_t width);
static size_t crsf_params_parse_float_field(crsf_param_field_t *field,
									const uint8_t *payload,
									size_t offset,
									size_t payload_len);
static size_t crsf_params_parse_select_field(crsf_param_field_t *field,
									 const uint8_t *payload,
									 size_t offset,
									 size_t payload_len);
static size_t crsf_params_parse_string_field(crsf_param_field_t *field,
									 const uint8_t *payload,
									 size_t offset,
									 size_t payload_len);
static size_t crsf_params_parse_info_field(crsf_param_field_t *field,
									 const uint8_t *payload,
									 size_t offset,
									 size_t payload_len);
static size_t crsf_params_parse_command_field(crsf_param_field_t *field,
										const uint8_t *payload,
										size_t offset,
										size_t payload_len);
static void crsf_params_print_field_value(const crsf_param_field_t *field);

void crsf_params_init(void)
{
	memset(g_param_devices, 0, sizeof(g_param_devices));
	g_param_device_count = 0;
	memset(&g_param_request, 0, sizeof(g_param_request));
}

void crsf_params_reset_device(uint8_t device_id)
{
	for (size_t i = 0; i < g_param_device_count; i++) {
		if (g_param_devices[i].device_id == device_id) {
			memset(&g_param_devices[i], 0, sizeof(g_param_devices[i]));
			g_param_devices[i].device_id = device_id;
			return;
		}
	}

	// Add new device if not found
	if (g_param_device_count < MAX_DEVICES) {
		g_param_devices[g_param_device_count].device_id = device_id;
		g_param_device_count++;
	}
}

void crsf_params_start_load(uint8_t device_id, uint16_t field_count)
{
	g_param_request.device_id = device_id;
	g_param_request.field_count = field_count;
	g_param_request.current_field_index = 0;
	g_param_request.in_progress = (field_count > 0);
	g_param_request.chunks_remain = 0;
	g_param_request.chunk_buffer = g_param_chunk_buffer;
	g_param_request.chunk_buffer_len = 0;

	crsf_params_reset_device(device_id);
	ESP_LOGI(TAG, "Starting load of %u parameters for device 0x%02X", field_count, device_id);
}

// Read little-endian uint32 from buffer
static uint32_t crsf_read_u32_le(const uint8_t *data, size_t offset, size_t max_len)
{
	if (offset + 4 > max_len) return 0;
	return (uint32_t)(
		(uint32_t)data[offset] |
		((uint32_t)data[offset+1] << 8) |
		((uint32_t)data[offset+2] << 16) |
		((uint32_t)data[offset+3] << 24)
	);
}

// Read IEEE 754 float from buffer
static float crsf_read_float_le(const uint8_t *data, size_t offset, size_t max_len)
{
	if (offset + 4 > max_len) return 0.0f;
	uint32_t u32 = crsf_read_u32_le(data, offset, max_len);
	float result;
	memcpy(&result, &u32, sizeof(float));
	return result;
}

// Read little-endian int16 from buffer
static int16_t crsf_read_i16_le(const uint8_t *data, size_t offset, size_t max_len)
{
	if (offset + 2 > max_len) return 0;
	return (int16_t)(
		(uint16_t)data[offset] |
		((uint16_t)data[offset+1] << 8)
	);
}

// Read little-endian uint16 from buffer
static uint16_t crsf_read_u16_le(const uint8_t *data, size_t offset, size_t max_len)
{
	if (offset + 2 > max_len) return 0;
	return (uint16_t)(
		(uint16_t)data[offset] |
		((uint16_t)data[offset+1] << 8)
	);
}

static int32_t crsf_read_i32_le(const uint8_t *data, size_t offset, size_t max_len)
{
	if (offset + 4 > max_len) return 0;
	return (int32_t)crsf_read_u32_le(data, offset, max_len);
}

static uint64_t crsf_read_u64_le(const uint8_t *data, size_t offset, size_t max_len)
{
	if (offset + 8 > max_len) return 0;
	return (uint64_t)data[offset] |
		((uint64_t)data[offset + 1] << 8) |
		((uint64_t)data[offset + 2] << 16) |
		((uint64_t)data[offset + 3] << 24) |
		((uint64_t)data[offset + 4] << 32) |
		((uint64_t)data[offset + 5] << 40) |
		((uint64_t)data[offset + 6] << 48) |
		((uint64_t)data[offset + 7] << 56);
}

static int64_t crsf_read_i64_le(const uint8_t *data, size_t offset, size_t max_len)
{
	if (offset + 8 > max_len) return 0;
	return (int64_t)crsf_read_u64_le(data, offset, max_len);
}

static size_t crsf_params_parse_numeric_tail(const uint8_t *payload,
									 size_t offset,
									 size_t payload_len,
									 char *unit,
									 size_t unit_len)
{
	if (offset < payload_len) {
		return crsf_params_parse_string_at(payload, offset, payload_len, unit, unit_len);
	}
	return offset;
}

static size_t crsf_params_parse_small_numeric_field(crsf_param_field_t *field,
										const uint8_t *payload,
										size_t offset,
										size_t payload_len,
										bool is_signed,
										size_t width)
{
	for (size_t index = 0; index < 4; index++) {
		if (offset + width > payload_len) {
			break;
		}

		int32_t signed_value = 0;
		uint32_t unsigned_value = 0;
		if (width == 1) {
			unsigned_value = payload[offset];
			signed_value = (int8_t)payload[offset];
		} else {
			unsigned_value = crsf_read_u16_le(payload, offset, payload_len);
			signed_value = crsf_read_i16_le(payload, offset, payload_len);
		}

		switch (index) {
			case 0:
				field->value = is_signed ? (uint32_t)signed_value : unsigned_value;
				break;
			case 1:
				field->min = is_signed ? signed_value : (int32_t)unsigned_value;
				break;
			case 2:
				field->max = is_signed ? signed_value : (int32_t)unsigned_value;
				break;
			case 3:
				field->default_val = is_signed ? signed_value : (int32_t)unsigned_value;
				break;
		}

		offset += width;
	}

	return crsf_params_parse_numeric_tail(payload, offset, payload_len, field->unit, sizeof(field->unit));
}

static size_t crsf_params_parse_large_numeric_field(crsf_param_field_t *field,
										const uint8_t *payload,
										size_t offset,
										size_t payload_len,
										bool is_signed,
										size_t width)
{
	for (size_t index = 0; index < 4; index++) {
		if (offset + width > payload_len) {
			break;
		}

		if (is_signed) {
			int64_t value = (width == 4) ? (int64_t)crsf_read_i32_le(payload, offset, payload_len)
									  : crsf_read_i64_le(payload, offset, payload_len);
			switch (index) {
				case 0: field->value_i64 = value; break;
				case 1: field->min_i64 = value; break;
				case 2: field->max_i64 = value; break;
				case 3: field->default_i64 = value; break;
			}
		} else {
			uint64_t value = (width == 4) ? (uint64_t)crsf_read_u32_le(payload, offset, payload_len)
									   : crsf_read_u64_le(payload, offset, payload_len);
			switch (index) {
				case 0: field->value_u64 = value; break;
				case 1: field->min_u64 = value; break;
				case 2: field->max_u64 = value; break;
				case 3: field->default_u64 = value; break;
			}
		}

		offset += width;
	}

	return crsf_params_parse_numeric_tail(payload, offset, payload_len, field->unit, sizeof(field->unit));
}

static size_t crsf_params_parse_float_field(crsf_param_field_t *field,
									const uint8_t *payload,
									size_t offset,
									size_t payload_len)
{
	if (offset + 4 <= payload_len) {
		field->float_value = crsf_read_float_le(payload, offset, payload_len);
		field->value = (uint32_t)field->float_value;
		offset += 4;
	}
	if (offset + 4 <= payload_len) {
		field->float_min = crsf_read_float_le(payload, offset, payload_len);
		field->min = (int32_t)field->float_min;
		offset += 4;
	}
	if (offset + 4 <= payload_len) {
		field->float_max = crsf_read_float_le(payload, offset, payload_len);
		field->max = (int32_t)field->float_max;
		offset += 4;
	}
	if (offset + 4 <= payload_len) {
		field->float_default = crsf_read_float_le(payload, offset, payload_len);
		field->default_val = (int32_t)field->float_default;
		offset += 4;
	}
	if (offset < payload_len) {
		field->decimals = payload[offset++];
	}

	return crsf_params_parse_numeric_tail(payload, offset, payload_len, field->unit, sizeof(field->unit));
}

static size_t crsf_params_parse_select_field(crsf_param_field_t *field,
									 const uint8_t *payload,
									 size_t offset,
									 size_t payload_len)
{
	offset = crsf_params_parse_raw_until_nul(payload, offset, payload_len, field->values, sizeof(field->values));
	if (offset < payload_len) {
		field->value = payload[offset++];
	}
	return offset;
}

static size_t crsf_params_parse_string_field(crsf_param_field_t *field,
									 const uint8_t *payload,
									 size_t offset,
									 size_t payload_len)
{
	if (offset < payload_len) {
		return crsf_params_parse_string_at(payload, offset, payload_len, field->string_value, sizeof(field->string_value));
	}
	return offset;
}

static size_t crsf_params_parse_info_field(crsf_param_field_t *field,
									 const uint8_t *payload,
									 size_t offset,
									 size_t payload_len)
{
	if (offset < payload_len) {
		return crsf_params_parse_string_at(payload, offset, payload_len, field->info_value, sizeof(field->info_value));
	}
	return offset;
}

static size_t crsf_params_parse_command_field(crsf_param_field_t *field,
										const uint8_t *payload,
										size_t offset,
										size_t payload_len)
{
	if (offset < payload_len) {
		field->command_status = payload[offset++];
	}
	if (offset < payload_len) {
		field->command_timeout = payload[offset++];
	}
	if (offset < payload_len) {
		return crsf_params_parse_string_at(payload, offset, payload_len, field->command_info, sizeof(field->command_info));
	}
	return offset;
}

static void crsf_params_parse_field_payload(crsf_param_device_t *device,
										uint8_t field_id,
										const uint8_t *payload,
										size_t payload_len,
										uint8_t chunks_remain)
{
	if (!device || !payload || payload_len < 2) {
		return;
	}

	crsf_param_field_t *field = &device->params[field_id];
	memset(field, 0, sizeof(*field));
	field->id = field_id;

	size_t offset = 0;
	field->parent = payload[offset++];
	field->type = payload[offset] & 0x7F;
	field->hidden = (payload[offset] & CRSF_PARAM_FIELD_HIDDEN_FLAG) ? true : false;
	offset++;

	// Parse name string
	if (payload_len > offset) {
		offset = crsf_params_parse_string_at(payload, offset, payload_len, field->name, sizeof(field->name));
	}

	// Parse value data based on type
	switch (field->type) {
		case PARAM_FIELD_UINT8: {
			offset = crsf_params_parse_small_numeric_field(field, payload, offset, payload_len, false, 1);
			break;
		}

		case PARAM_FIELD_INT8: {
			offset = crsf_params_parse_small_numeric_field(field, payload, offset, payload_len, true, 1);
			break;
		}

		case PARAM_FIELD_UINT16: {
			offset = crsf_params_parse_small_numeric_field(field, payload, offset, payload_len, false, 2);
			break;
		}

		case PARAM_FIELD_INT16: {
			offset = crsf_params_parse_small_numeric_field(field, payload, offset, payload_len, true, 2);
			break;
		}

		case PARAM_FIELD_UINT32: {
			offset = crsf_params_parse_large_numeric_field(field, payload, offset, payload_len, false, 4);
			break;
		}

		case PARAM_FIELD_INT32: {
			offset = crsf_params_parse_large_numeric_field(field, payload, offset, payload_len, true, 4);
			break;
		}

		case PARAM_FIELD_UINT64: {
			offset = crsf_params_parse_large_numeric_field(field, payload, offset, payload_len, false, 8);
			break;
		}

		case PARAM_FIELD_INT64: {
			offset = crsf_params_parse_large_numeric_field(field, payload, offset, payload_len, true, 8);
			break;
		}

		case PARAM_FIELD_FLOAT: {
			offset = crsf_params_parse_float_field(field, payload, offset, payload_len);
			break;
		}

		case PARAM_FIELD_SELECT: {
			offset = crsf_params_parse_select_field(field, payload, offset, payload_len);
			break;
		}

		case PARAM_FIELD_STRING: {
			offset = crsf_params_parse_string_field(field, payload, offset, payload_len);
			break;
		}

		case PARAM_FIELD_INFO: {
			offset = crsf_params_parse_info_field(field, payload, offset, payload_len);
			break;
		}

		case PARAM_FIELD_COMMAND: {
			offset = crsf_params_parse_command_field(field, payload, offset, payload_len);
			break;
		}

		case PARAM_FIELD_BACK:
		case PARAM_FIELD_FOLDER:
		case PARAM_FIELD_DEVICE:
		case PARAM_FIELD_DEVICE_FOLDER: {
			break;
		}

		default:
			ESP_LOGW(TAG, "Unknown parameter type: %u", field->type);
			break;
	}

	if (field_id >= device->param_count) {
		device->param_count = field_id + 1;
	}
}

// Parse string field at offset, returns new offset (0-terminated string)
static size_t crsf_params_parse_string_at(const uint8_t *data, size_t offset, size_t max_len,
										  char *out, size_t out_len)
{
	size_t len = 0;
	size_t cursor = offset;

	while (len < out_len - 1 && cursor < max_len && data[cursor] != 0) {
		unsigned char ch = data[cursor];
		if (ch < 32 || ch > 126) {
			break;
		}
		out[len++] = (char)ch;
		cursor++;
	}
	out[len] = 0;

	while (cursor < max_len && data[cursor] != 0) {
		cursor++;
	}

	return cursor + (cursor < max_len && data[cursor] == 0 ? 1 : 0);
}

static size_t crsf_params_parse_raw_until_nul(const uint8_t *data, size_t offset, size_t max_len,
									 char *out, size_t out_len)
{
	size_t len = 0;
	size_t cursor = offset;

	while (len < out_len - 1 && cursor < max_len && data[cursor] != 0) {
		unsigned char ch = data[cursor];
		if (ch < 32 || ch > 126) {
			break;
		}
		out[len++] = (char)ch;
		cursor++;
	}
	out[len] = 0;

	while (cursor < max_len && data[cursor] != 0) {
		cursor++;
	}

	return cursor + (cursor < max_len && data[cursor] == 0 ? 1 : 0);
}

static const char *crsf_params_type_name(uint8_t type)
{
	switch (type) {
		case PARAM_FIELD_UINT8: return "uint8";
		case PARAM_FIELD_INT8: return "int8";
		case PARAM_FIELD_UINT16: return "uint16";
		case PARAM_FIELD_INT16: return "int16";
		case PARAM_FIELD_UINT32: return "uint32";
		case PARAM_FIELD_INT32: return "int32";
		case PARAM_FIELD_UINT64: return "uint64";
		case PARAM_FIELD_INT64: return "int64";
		case PARAM_FIELD_FLOAT: return "float";
		case PARAM_FIELD_SELECT: return "select";
		case PARAM_FIELD_STRING: return "string";
		case PARAM_FIELD_FOLDER: return "folder";
		case PARAM_FIELD_INFO: return "info";
		case PARAM_FIELD_COMMAND: return "command";
		case PARAM_FIELD_BACK: return "back";
		case PARAM_FIELD_DEVICE: return "device";
		case PARAM_FIELD_DEVICE_FOLDER: return "device_folder";
		default: return "unknown";
	}
}

void crsf_params_handle_response(const uint8_t *frame, size_t frame_len)
{
	if (!frame || frame_len < 9) {
		ESP_LOGD(TAG, "Response frame too short: %u bytes", (unsigned)frame_len);
		return;
	}

	if (frame[2] != CRSF_FRAMETYPE_PARAM_RESPONSE) {
		ESP_LOGD(TAG, "Not a param response: type=0x%02X", frame[2]);
		return;
	}

	// Compact layout: [sync][len][type][dest][device_id][field_id][chunks_remain]...
	const uint8_t device_id = frame[4];
	const uint8_t field_id = frame[5];
	const uint8_t chunks_remain = frame[6];

	// Get or create device in cache
	crsf_param_device_t *device = NULL;
	for (size_t i = 0; i < g_param_device_count; i++) {
		if (g_param_devices[i].device_id == device_id) {
			device = &g_param_devices[i];
			break;
		}
	}

	if (!device) {
		ESP_LOGW(TAG, "Device 0x%02X not in cache", device_id);
		return;
	}

	// Reassemble multi-chunk payload: [parent][type][name]...[tail]
	const size_t data_offset = 7;
	if (frame_len <= data_offset + 1) {
		return;
	}
	const size_t data_len = (frame_len - 1) - data_offset; // exclude CRC

	if (field_id != g_param_request.current_field_index || device_id != g_param_request.device_id) {
		g_param_request.current_field_index = field_id;
		g_param_request.chunk_buffer_len = 0;
		g_param_request.chunks_remain = 0;
	} else if (g_param_request.chunk_buffer_len > 0 && g_param_request.chunks_remain > 0 &&
			   chunks_remain != (uint8_t)(g_param_request.chunks_remain - 1)) {
		ESP_LOGW(TAG,
				 "Out-of-order param chunk: device=0x%02X field=%u got=%u expected=%u",
				 device_id,
				 field_id,
				 chunks_remain,
				 (uint8_t)(g_param_request.chunks_remain - 1));
		g_param_request.chunk_buffer_len = 0;
		g_param_request.chunks_remain = 0;
		return;
	}

	if (g_param_request.chunk_buffer_len + data_len > PARAM_CHUNK_BUFFER_MAX) {
		ESP_LOGW(TAG, "Param chunk buffer overflow for field %u", field_id);
		g_param_request.chunk_buffer_len = 0;
		return;
	}

	memcpy(g_param_request.chunk_buffer + g_param_request.chunk_buffer_len, frame + data_offset, data_len);
	g_param_request.chunk_buffer_len += data_len;
	g_param_request.chunks_remain = chunks_remain;

	if (chunks_remain == 0) {
		crsf_params_parse_field_payload(device,
								field_id,
								g_param_request.chunk_buffer,
								g_param_request.chunk_buffer_len,
								chunks_remain);
		g_param_request.chunk_buffer_len = 0;
		g_param_request.chunks_remain = 0;
	}

	// Mark device as loaded when responses complete
	if (chunks_remain == 0) {
		if (field_id + 1 >= g_param_request.field_count && g_param_request.device_id == device_id) {
			device->loaded = true;
			g_param_request.in_progress = false;
			// 通知 crsf_driver → 推送事件给 ui_task（不在此处打印）
			if (g_loaded_cb) {
				g_loaded_cb(device_id);
			}
		}
	}
}

size_t crsf_params_build_request_frame(uint8_t device_id, uint8_t field_id, uint8_t chunk,
									   uint8_t out[CRSF_FRAME_MAX_LEN])
{
	if (!out || CRSF_FRAME_MAX_LEN < 9) {
		return 0;
	}

	// CRSF extended frame format (aligned with EdgeTX ELRS Lua):
	// [0] = SYNC (0xC8)
	// [1] = Length (payload bytes, excluding sync and length itself)
	// [2] = Type (0x2C for param request)
	// [3] = Destination device address (0xEE = module)
	// [4] = Origin address (0xEA = radio)
	// [5] = Field ID
	// [6] = Chunk
	// [7] = CRC
	
	out[0] = 0xC8;                      // SYNC
	out[1] = 6;                          // Length: type(1) + dest(1) + origin(1) + field(1) + chunk(1) + crc(1)
	out[2] = CRSF_FRAMETYPE_PARAM_REQUEST;
	out[3] = device_id;                  // Destination (0xEE)
	out[4] = 0xEA;                       // Origin: CRSF_ADDRESS_RADIO (was wrongly device_id)
	out[5] = field_id;
	out[6] = chunk;

	// CRC over frame type through chunk
	out[7] = crsf_crc8(&out[2], 5);

	return 8;
}

size_t crsf_params_build_request_settings_frame(uint8_t device_id,
											uint8_t out[CRSF_FRAME_MAX_LEN])
{
	if (!out || CRSF_FRAME_MAX_LEN < 8) {
		return 0;
	}

	(void)device_id;
	// Minimal format: [sync][len=3][type=0x2A][dest][crc]
	out[0] = 0xC8;
	out[1] = 3;
	out[2] = CRSF_FRAMETYPE_REQUEST_SETTINGS;
	out[3] = 0xEE;
	out[4] = crsf_crc8(&out[2], 2);

	return 5;
}

size_t crsf_params_build_request_settings_frame_extended(uint8_t device_id,
												 uint8_t out[CRSF_FRAME_MAX_LEN])
{
	if (!out || CRSF_FRAME_MAX_LEN < 8) {
		return 0;
	}

	// Extended fallback: [sync][len=5][type=0x2A][dest][src][device][crc]
	out[0] = 0xC8;
	out[1] = 5;
	out[2] = CRSF_FRAMETYPE_REQUEST_SETTINGS;
	out[3] = 0xEE;
	out[4] = 0xEA;
	out[5] = device_id;
	out[6] = crsf_crc8(&out[2], 4);

	return 7;
}

size_t crsf_params_build_write_frame(uint8_t device_id, uint8_t field_id, const uint8_t *value,
									 size_t value_len, uint8_t out[CRSF_FRAME_MAX_LEN])
{
	if (!out || !value || value_len == 0 || value_len > 4) {
		return 0;
	}

	// Limit frame size
	if (CRSF_FRAME_MAX_LEN < 10 + value_len) {
		return 0;
	}

	out[0] = 0xC8;                      // SYNC
	out[1] = (uint8_t)(6 + value_len);  // Length: type(1) + dest(1) + source(1) + device(1) + field(1) + value(variable) + crc(1)
	out[2] = CRSF_FRAMETYPE_PARAM_WRITE;
	out[3] = 0xEE;                      // Destination
	out[4] = 0xEA;                      // Source
	out[5] = device_id;
	out[6] = field_id;

	// Copy value bytes
	memcpy(&out[7], value, value_len);

	// CRC over type through value
	out[7 + value_len] = crsf_crc8(&out[2], 5 + value_len);

	return 8 + value_len;
}

const crsf_param_device_t *crsf_params_get_device(uint8_t device_id)
{
	for (size_t i = 0; i < g_param_device_count; i++) {
		if (g_param_devices[i].device_id == device_id) {
			return &g_param_devices[i];
		}
	}
	return NULL;
}

const crsf_param_field_t *crsf_params_get_field(uint8_t device_id, uint8_t field_id)
{
	const crsf_param_device_t *device = crsf_params_get_device(device_id);
	if (!device) {
		return NULL;
	}
	return &device->params[field_id];
}

// Helper: Print SELECT options with semicolon separators
static void crsf_params_print_select_options(const char *label, const char *options_str)
{
	if (!options_str || !options_str[0]) {
		ESP_LOGI(TAG, "%s(none)", label);
		return;
	}
	
	// Convert semicolon separators to ',' for display
	// Make a copy to avoid modifying the original
	char display_str[256];
	size_t dst = 0;
	for (size_t src = 0; src < sizeof(display_str) - 1 && options_str[src]; src++) {
		if (options_str[src] == 0x3B) {
			// Replace semicolon with comma for readability
			if (dst < sizeof(display_str) - 1) {
				display_str[dst++] = ',';
			}
		} else {
			if (dst < sizeof(display_str) - 1) {
				display_str[dst++] = options_str[src];
			}
		}
	}
	display_str[dst] = 0;
	
	ESP_LOGI(TAG, "%s[%s]", label, display_str);
}

static void crsf_params_print_select_current(const crsf_param_field_t *field)
{
	char selected[64];
	size_t selected_len = 0;
	uint32_t current_index = 0;
	uint32_t target_index = field->value;
	const char *options = field->values;

	selected[0] = 0;
	for (size_t i = 0; options[i] != 0; i++) {
		if (options[i] == ';') {
			if (current_index == target_index) {
				break;
			}
			current_index++;
			selected_len = 0;
			selected[0] = 0;
			continue;
		}
		if (current_index == target_index && selected_len < sizeof(selected) - 1) {
			selected[selected_len++] = options[i];
			selected[selected_len] = 0;
		}
	}

	if (selected[0]) {
		ESP_LOGI(TAG, "       selection=%u [%s]", (unsigned)field->value, selected);
	} else {
		ESP_LOGI(TAG, "       selection=%u", (unsigned)field->value);
	}
}

// Helper: Print string with binary data filtered
static void crsf_params_print_string(const char *label, const char *str)
{
	if (!str || !str[0]) {
		ESP_LOGI(TAG, "%s(empty)", label);
		return;
	}
	
	// Check if string contains non-printable characters
	bool has_binary = false;
	for (const char *p = str; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c < 32 || c > 126) {
			has_binary = true;
			break;
		}
	}
	
	if (has_binary) {
		ESP_LOGI(TAG, "%s[BINARY DATA - corrupted]", label);
	} else {
		ESP_LOGI(TAG, "%s[%s]", label, str);
	}
}

static void crsf_params_print_field_value(const crsf_param_field_t *field)
{
	switch (field->type) {
		case PARAM_FIELD_UINT8:
		case PARAM_FIELD_INT8:
		case PARAM_FIELD_UINT16:
		case PARAM_FIELD_INT16: {
			const char *unit = field->unit[0] ? field->unit : "";
			ESP_LOGI(TAG, "       val=%ld min=%ld max=%ld default=%ld %s",
					(long)field->value, (long)field->min, (long)field->max,
					(long)field->default_val, unit);
			break;
		}

		case PARAM_FIELD_UINT32:
		case PARAM_FIELD_UINT64: {
			const char *unit = field->unit[0] ? field->unit : "";
			ESP_LOGI(TAG, "       val=%llu min=%llu max=%llu default=%llu %s",
					(unsigned long long)field->value_u64,
					(unsigned long long)field->min_u64,
					(unsigned long long)field->max_u64,
					(unsigned long long)field->default_u64,
					unit);
			break;
		}

		case PARAM_FIELD_INT32:
		case PARAM_FIELD_INT64: {
			const char *unit = field->unit[0] ? field->unit : "";
			ESP_LOGI(TAG, "       val=%lld min=%lld max=%lld default=%lld %s",
					(long long)field->value_i64,
					(long long)field->min_i64,
					(long long)field->max_i64,
					(long long)field->default_i64,
					unit);
			break;
		}

		case PARAM_FIELD_FLOAT: {
			const char *unit = field->unit[0] ? field->unit : "";
			ESP_LOGI(TAG, "       val=%.2f min=%.2f max=%.2f default=%.2f decimals=%u %s",
					(double)field->float_value, (double)field->float_min,
					(double)field->float_max, (double)field->float_default,
					field->decimals, unit);
			break;
		}

		case PARAM_FIELD_SELECT:
			crsf_params_print_select_current(field);
			crsf_params_print_select_options("       options=", field->values[0] ? field->values : "(none)");
			break;

		case PARAM_FIELD_STRING:
			crsf_params_print_string("       val=", field->string_value[0] ? field->string_value : "(empty)");
			break;

		case PARAM_FIELD_INFO:
			crsf_params_print_string("       info=", field->info_value[0] ? field->info_value : "(empty)");
			break;

		case PARAM_FIELD_COMMAND:
			ESP_LOGI(TAG, "       status=%u timeout=%u ms", field->command_status, field->command_timeout);
			crsf_params_print_string("       info=", field->command_info[0] ? field->command_info : "(empty)");
			break;

		case PARAM_FIELD_FOLDER:
		case PARAM_FIELD_BACK:
		case PARAM_FIELD_DEVICE:
		case PARAM_FIELD_DEVICE_FOLDER:
		default:
			break;
	}
}

// Debug-print all loaded parameters for a device
void crsf_params_print_device(uint8_t device_id)
{
	const crsf_param_device_t *device = crsf_params_get_device(device_id);
	if (!device) {
		ESP_LOGW(TAG, "Device 0x%02X not in cache", device_id);
		return;
	}

	ESP_LOGI(TAG, "");
	ESP_LOGI(TAG, "============================================");
	ESP_LOGI(TAG, "  Device 0x%02X Parameters (loaded=%d)", device_id, device->loaded);
	ESP_LOGI(TAG, "============================================");
	
	for (uint8_t i = 0; i < device->param_count; i++) {
		const crsf_param_field_t *field = &device->params[i];
		ESP_LOGI(TAG, "  [%2u] %s", i, field->name[0] ? field->name : "(unnamed)");
		ESP_LOGI(TAG, "       type=%s parent=%u hidden=%d", crsf_params_type_name(field->type), field->parent, field->hidden);
		crsf_params_print_field_value(field);
	}
	
	ESP_LOGI(TAG, "============================================");
	ESP_LOGI(TAG, "");
}
