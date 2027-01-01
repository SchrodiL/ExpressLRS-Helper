#include "crsf_params.h"

#include <string.h>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "esp_log.h"

static const char *TAG = "crsf_params";

// Only the ELRS TX module (0xEE) is ever loaded by this firmware, and the UI
// reads MODULE_ID only. One cache slot saves ~38 KB of DRAM so the idle WiFi
// OTA hotspot still has enough heap to start.
#define MAX_DEVICES 1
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

static void crsf_params_parse_field_payload(crsf_param_device_t *device,
										uint8_t field_id,
										const uint8_t *payload,
										size_t payload_len);

// Bumped whenever a field is parsed, so the UI can refresh its list.
static volatile uint32_t g_params_revision = 0;

// The bridge task fills/updates fields while the UI task copies snapshots of
// them, so field mutations and snapshot copies share one short spinlock.
static portMUX_TYPE s_params_lock = portMUX_INITIALIZER_UNLOCKED;

uint32_t crsf_params_get_revision(void)
{
	return g_params_revision;
}

void crsf_params_apply_field(uint8_t device_id, uint8_t field_id,
                             const uint8_t *payload, size_t len)
{
	if (!payload || len < 2 || field_id >= CRSF_PARAM_MAX) {
		return;
	}
	crsf_param_device_t *device = NULL;
	for (size_t i = 0; i < g_param_device_count; i++) {
		if (g_param_devices[i].device_id == device_id) {
			device = &g_param_devices[i];
			break;
		}
	}
	if (!device) {
		return;
	}
	crsf_params_parse_field_payload(device, field_id, payload, len);
	portENTER_CRITICAL(&s_params_lock);
	g_params_revision++;
	portEXIT_CRITICAL(&s_params_lock);
}

void crsf_params_set_loaded_callback(crsf_params_loaded_cb_t cb)
{
	g_loaded_cb = cb;
}

// Forward declaration
static size_t crsf_params_parse_string_at(const uint8_t *data, size_t offset, size_t max_len,
										  char *out, size_t out_len);
static size_t crsf_params_parse_raw_until_nul(const uint8_t *data, size_t offset, size_t max_len,
									 char *out, size_t out_len);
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

void crsf_params_init(void)
{
	memset(g_param_devices, 0, sizeof(g_param_devices));
	g_param_device_count = 0;
	memset(&g_param_request, 0, sizeof(g_param_request));
}

void crsf_params_reset_device(uint8_t device_id)
{
	// The memset covers the whole 64-field cache (~26 KB): keep it outside
	// the spinlock so interrupts are not masked for hundreds of microseconds.
	// A snapshot racing with this clear only sees zeroed fields (all arrays,
	// no pointers), which is harmless.
	for (size_t i = 0; i < g_param_device_count; i++) {
		if (g_param_devices[i].device_id == device_id) {
			memset(&g_param_devices[i], 0, sizeof(g_param_devices[i]));
			g_param_devices[i].device_id = device_id;
			return;
		}
	}

	// Add new device if not found
	if (g_param_device_count < MAX_DEVICES) {
		memset(&g_param_devices[g_param_device_count], 0,
		       sizeof(g_param_devices[g_param_device_count]));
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

	// A refresh of an already loaded module keeps the current fields in place:
	// every response overwrites its own slot as it arrives, so the UI never
	// sees an emptied cache (which showed up as the settings page blanking).
	if (!crsf_params_is_loaded(device_id)) {
		crsf_params_reset_device(device_id);
	}
	ESP_LOGI(TAG, "Starting load of parameter fields 1..%u for device 0x%02X",
			 field_count, device_id);
}

void crsf_params_end_load(void)
{
	g_param_request.in_progress = false;
	g_param_request.chunk_buffer_len = 0;
	g_param_request.chunks_remain = 0;
	g_param_request.current_field_index = 0;
}

// CRSF multibyte values are big endian (MSB first), see crsf.md.
static uint16_t crsf_read_u16_be(const uint8_t *data, size_t offset, size_t max_len)
{
	if (offset + 2 > max_len) return 0;
	return (uint16_t)(
		((uint16_t)data[offset] << 8) |
		(uint16_t)data[offset + 1]
	);
}

static int16_t crsf_read_i16_be(const uint8_t *data, size_t offset, size_t max_len)
{
	if (offset + 2 > max_len) return 0;
	return (int16_t)(
		((uint16_t)data[offset] << 8) |
		(uint16_t)data[offset + 1]
	);
}

static uint32_t crsf_read_u32_be(const uint8_t *data, size_t offset, size_t max_len)
{
	if (offset + 4 > max_len) return 0;
	return ((uint32_t)data[offset] << 24) |
		((uint32_t)data[offset + 1] << 16) |
		((uint32_t)data[offset + 2] << 8) |
		(uint32_t)data[offset + 3];
}

static int32_t crsf_read_i32_be(const uint8_t *data, size_t offset, size_t max_len)
{
	if (offset + 4 > max_len) return 0;
	return (int32_t)crsf_read_u32_be(data, offset, max_len);
}

static uint64_t crsf_read_u64_be(const uint8_t *data, size_t offset, size_t max_len)
{
	if (offset + 8 > max_len) return 0;
	return ((uint64_t)data[offset] << 56) |
		((uint64_t)data[offset + 1] << 48) |
		((uint64_t)data[offset + 2] << 40) |
		((uint64_t)data[offset + 3] << 32) |
		((uint64_t)data[offset + 4] << 24) |
		((uint64_t)data[offset + 5] << 16) |
		((uint64_t)data[offset + 6] << 8) |
		(uint64_t)data[offset + 7];
}

static int64_t crsf_read_i64_be(const uint8_t *data, size_t offset, size_t max_len)
{
	if (offset + 8 > max_len) return 0;
	return (int64_t)crsf_read_u64_be(data, offset, max_len);
}

static uint32_t crsf_params_pow10(uint8_t decimals)
{
	uint32_t result = 1;
	for (uint8_t i = 0; i < decimals && i < 6; i++) {
		result *= 10U;
	}
	return result;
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
			unsigned_value = crsf_read_u16_be(payload, offset, payload_len);
			signed_value = crsf_read_i16_be(payload, offset, payload_len);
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

		// The numeric representations share a union: 32-bit fields must be
		// written through the int32/uint32 members, 64-bit fields through the
		// int64/uint64 members. Writing a 64-bit member for a 32-bit field
		// would land on the wrong offsets inside the union.
		if (width == 4) {
			if (is_signed) {
				const int32_t value = crsf_read_i32_be(payload, offset, payload_len);
				switch (index) {
					case 0: field->value = (uint32_t)value; break;
					case 1: field->min = value; break;
					case 2: field->max = value; break;
					case 3: field->default_val = value; break;
				}
			} else {
				const uint32_t value = crsf_read_u32_be(payload, offset, payload_len);
				switch (index) {
					case 0: field->value = value; break;
					case 1: field->min = (int32_t)value; break;
					case 2: field->max = (int32_t)value; break;
					case 3: field->default_val = (int32_t)value; break;
				}
			}
		} else {
			if (is_signed) {
				const int64_t value = crsf_read_i64_be(payload, offset, payload_len);
				switch (index) {
					case 0: field->value_i64 = value; break;
					case 1: field->min_i64 = value; break;
					case 2: field->max_i64 = value; break;
					case 3: field->default_i64 = value; break;
				}
			} else {
				const uint64_t value = crsf_read_u64_be(payload, offset, payload_len);
				switch (index) {
					case 0: field->value_u64 = value; break;
					case 1: field->min_u64 = value; break;
					case 2: field->max_u64 = value; break;
					case 3: field->default_u64 = value; break;
				}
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
	// CRSF FLOAT payload: value/min/max/default are int32 (big endian),
	// followed by the decimal point count, int32 step and the unit string.
	int32_t value = 0;
	int32_t min = 0;
	int32_t max = 0;
	int32_t default_val = 0;
	uint8_t decimals = 0;
	int32_t step = 0;

	if (offset + 4 <= payload_len) {
		value = crsf_read_i32_be(payload, offset, payload_len);
		offset += 4;
	}
	if (offset + 4 <= payload_len) {
		min = crsf_read_i32_be(payload, offset, payload_len);
		offset += 4;
	}
	if (offset + 4 <= payload_len) {
		max = crsf_read_i32_be(payload, offset, payload_len);
		offset += 4;
	}
	if (offset + 4 <= payload_len) {
		default_val = crsf_read_i32_be(payload, offset, payload_len);
		offset += 4;
	}
	if (offset < payload_len) {
		decimals = payload[offset++];
		if (decimals > 3) {
			decimals = 3;
		}
	}
	if (offset + 4 <= payload_len) {
		step = crsf_read_i32_be(payload, offset, payload_len);
		offset += 4;
	}

	const float divisor = (float)crsf_params_pow10(decimals);
	field->value = (uint32_t)value;
	field->min = min;
	field->max = max;
	field->default_val = default_val;
	field->decimals = decimals;
	field->step = step;
	field->float_value = (float)value / divisor;
	field->float_min = (float)min / divisor;
	field->float_max = (float)max / divisor;
	field->float_default = (float)default_val / divisor;

	return crsf_params_parse_numeric_tail(payload, offset, payload_len, field->unit, sizeof(field->unit));
}

static size_t crsf_params_parse_select_field(crsf_param_field_t *field,
									 const uint8_t *payload,
									 size_t offset,
									 size_t payload_len)
{
	// Options string, current value, min, max, default, unit.
	const size_t opts_offset = offset;
	offset = crsf_params_parse_raw_until_nul(payload, offset, payload_len, field->values, sizeof(field->values));
	if (strchr(field->values, '?') != NULL) {
		char hex[3 * 48 + 1];
		size_t n = payload_len > opts_offset ? payload_len - opts_offset : 0;
		if (n > 48) {
			n = 48;
		}
		size_t w = 0;
		for (size_t i = 0; i < n && w + 4 < sizeof(hex); i++) {
			w += (size_t)snprintf(hex + w, sizeof(hex) - w, "%02X ", payload[opts_offset + i]);
		}
		hex[w] = 0;
		ESP_LOGI(TAG, "sel '%s' unknown bytes: %s", field->name, hex);
	}
	if (offset < payload_len) {
		field->value = payload[offset++];
	}
	for (int i = 0; i < 3 && offset < payload_len; i++) {
		offset++; // skip min/max/default (unused for selections)
	}
	if (offset < payload_len) {
		offset = crsf_params_parse_string_at(payload, offset, payload_len, field->unit, sizeof(field->unit));
	}
	return offset;
}

static size_t crsf_params_parse_string_field(crsf_param_field_t *field,
									 const uint8_t *payload,
									 size_t offset,
									 size_t payload_len)
{
	if (offset < payload_len) {
		offset = crsf_params_parse_string_at(payload, offset, payload_len,
										 field->string_value, sizeof(field->string_value));
	}
	// Optional maximum string length byte (see crsf.md STRING payload).
	if (offset < payload_len) {
		field->string_max_len = payload[offset++];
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
										size_t payload_len)
{
	if (!device || !payload || payload_len < 2) {
		return;
	}

	if (field_id >= CRSF_PARAM_MAX) {
		ESP_LOGW(TAG, "Field id %u exceeds cache limit %u, dropping", field_id, CRSF_PARAM_MAX);
		return;
	}

	// Parse into a local copy and publish it in one locked struct assignment,
	// so the UI never snapshots a half-cleared / half-filled field.
	crsf_param_field_t tmp_field;
	crsf_param_field_t *field = &tmp_field;
	memset(field, 0, sizeof(*field));
	field->id = field_id;

	size_t offset = 0;
	field->parent = payload[offset++];
	field->type = crsf_param_type_from_raw(payload[offset]);
	field->hidden = (payload[offset] & CRSF_PARAM_FIELD_HIDDEN_FLAG) ? true : false;
	// An out-of-range reply means the module has no such field. Treat it as
	// hidden so neither the board menu nor the BLE app lists it.
	if (field->type == PARAM_FIELD_OUT_OF_RANGE) {
		field->hidden = true;
	}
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
		case PARAM_FIELD_DEVICE_FOLDER:
		case PARAM_FIELD_OUT_OF_RANGE: {
			break;
		}

		default:
			ESP_LOGW(TAG, "Unknown parameter type: %u", field->type);
			break;
	}

	portENTER_CRITICAL(&s_params_lock);
	device->params[field_id] = tmp_field;
	if (field_id >= device->param_count) {
		device->param_count = (uint8_t)(field_id + 1);
	}
	portEXIT_CRITICAL(&s_params_lock);
}

// Parse string field at offset, returns new offset (0-terminated string)

// Decode one displayable character from a CRSF string. ELRS expresses switch
// positions with arrows in several encodings (UTF-8 U+2191/2193, U+25B2/25BC,
// U+21E7/21E9, GB2312 A1FC/A1FD), so normalise them to '^' and 'v'.
static char crsf_param_arrow_for_cp(uint32_t cp)
{
	switch (cp) {
	case 0x2191: case 0x25B2: case 0x21E7: case 0x2B06: return '^';
	case 0x2193: case 0x25BC: case 0x21E9: case 0x2B07: return 'v';
	default: return 0;
	}
}

static void crsf_param_take_char(const uint8_t *data, size_t max_len, size_t *cursor,
                                 char *out, size_t *out_len, size_t out_size)
{
	if (*cursor >= max_len || *out_len + 1 >= out_size) {
		return;
	}

	const uint8_t b = data[*cursor];
	uint32_t cp = 0;
	size_t n = 0;

	if (b < 0x80) {
		cp = b;
		n = 1;
	} else if ((b & 0xE0) == 0xC0 && *cursor + 1 < max_len) {
		cp = ((uint32_t)(b & 0x1F) << 6) | (data[*cursor + 1] & 0x3F);
		n = 2;
	} else if ((b & 0xF0) == 0xE0 && *cursor + 2 < max_len) {
		cp = ((uint32_t)(b & 0x0F) << 12) |
		     ((uint32_t)(data[*cursor + 1] & 0x3F) << 6) |
		     (data[*cursor + 2] & 0x3F);
		n = 3;
	} else if ((b & 0xF8) == 0xF0 && *cursor + 3 < max_len) {
		cp = ((uint32_t)(b & 0x07) << 18) |
		     ((uint32_t)(data[*cursor + 1] & 0x3F) << 12) |
		     ((uint32_t)(data[*cursor + 2] & 0x3F) << 6) |
		     (data[*cursor + 3] & 0x3F);
		n = 4;
	}

	// GB2312 arrows: A1 FC / A1 FD
	if (b == 0xA1 && *cursor + 1 < max_len &&
	    (data[*cursor + 1] == 0xFC || data[*cursor + 1] == 0xFD)) {
		out[(*out_len)++] = (data[*cursor + 1] == 0xFC) ? '^' : 'v';
		*cursor += 2;
		return;
	}

	const char arrow = crsf_param_arrow_for_cp(cp);
	if (arrow) {
		out[(*out_len)++] = arrow;
		*cursor += n;
		return;
	}
	if (cp >= 32 && cp <= 126) {
		out[(*out_len)++] = (char)cp;
		*cursor += n;
		return;
	}
	if (b == 0x18 || b == 0x19) {
		out[(*out_len)++] = (b == 0x18) ? '^' : 'v';
		(*cursor)++;
		return;
	}
	out[(*out_len)++] = '?';
	*cursor += (n ? n : 1);
}

static size_t crsf_params_parse_string_at(const uint8_t *data, size_t offset, size_t max_len,
										  char *out, size_t out_len)
{
	size_t len = 0;
	size_t cursor = offset;

	while (len < out_len - 1 && cursor < max_len && data[cursor] != 0) {
		crsf_param_take_char(data, max_len, &cursor, out, &len, out_len);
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
		crsf_param_take_char(data, max_len, &cursor, out, &len, out_len);
	}
	out[len] = 0;

	while (cursor < max_len && data[cursor] != 0) {
		cursor++;
	}

	return cursor + (cursor < max_len && data[cursor] == 0 ? 1 : 0);
}

void crsf_params_handle_response(const uint8_t *frame, size_t frame_len)
{
	if (!frame || frame_len < 9) {
		return;
	}

	if (frame[2] != CRSF_FRAMETYPE_PARAM_RESPONSE) {
		return;
	}

	// Ignore responses outside an active load (unsolicited/duplicate/command
	// status frames must not touch the reassembly buffer).
	if (!g_param_request.in_progress) {
		return;
	}

	// Compact layout: [sync][len][type][dest][device_id][field_id][chunks_remain]...
	const uint8_t device_id = frame[4];
	const uint8_t field_id = frame[5];
	const uint8_t chunks_remain = frame[6];

	if (field_id >= CRSF_PARAM_MAX) {
		ESP_LOGW(TAG, "Param response field id %u out of range (max %u)", field_id, CRSF_PARAM_MAX);
		return;
	}

	if (!g_param_request.chunk_buffer) {
		ESP_LOGW(TAG, "Param response with no reassembly buffer");
		return;
	}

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
								g_param_request.chunk_buffer_len);
		g_param_request.chunk_buffer_len = 0;
		g_param_request.chunks_remain = 0;
	}

	// Mark device as loaded when responses complete. Field ids are inclusive:
	// real parameters are 1..fields_count (0 is the unused root folder).
	if (chunks_remain == 0) {
		bool loaded_now = false;
		portENTER_CRITICAL(&s_params_lock);
		if (field_id >= g_param_request.field_count && g_param_request.device_id == device_id) {
			device->loaded = true;
			g_param_request.in_progress = false;
			// A refresh changes values/visibility without going through
			// apply_field, so bump the revision here too: the app uses it to
			// pick up hidden/visible changes and option list updates.
			g_params_revision++;
			loaded_now = true;
		}
		portEXIT_CRITICAL(&s_params_lock);
		// 通知 crsf_driver → 推送事件给 ui_task（不在此处打印）
		if (loaded_now && g_loaded_cb) {
			g_loaded_cb(device_id);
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
	// [0] = First byte 0xEE: EdgeTX crossfireTelemetryPush() emits the module
	//       address as the leading byte (ELRS accepts 0xEE or 0xC8 sync).
	// [1] = Length (payload bytes, excluding sync and length itself)
	// [2] = Type (0x2C for param request)
	// [3] = Destination device address (0xEE = module)
	// [4] = Origin address (0xEA = radio)
	// [5] = Field ID
	// [6] = Chunk
	// [7] = CRC
	
	out[0] = 0xEE;                      // MODULE_ADDRESS (EdgeTX Lua framing)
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

size_t crsf_params_build_write_frame(uint8_t device_id, uint8_t field_id, const uint8_t *value,
									 size_t value_len, uint8_t out[CRSF_MAX_FRAME_LEN])
{
	// [sync][len][type][dest][origin][field][value...][crc]
	// len counts type..crc, CRC covers type..value.
	// 7 + value_len must stay within the 64-byte CRSF frame limit.
	if (!out || !value || value_len == 0 || value_len > CRSF_MAX_FRAME_LEN - 7) {
		return 0;
	}

	// Match EdgeTX crossfireTelemetryPush(): the leading byte is the module
	// address 0xEE rather than 0xC8; ELRS accepts both.
	out[0] = 0xEE;                      // MODULE_ADDRESS (EdgeTX Lua framing)
	out[1] = (uint8_t)(5 + value_len);  // type + dest + origin + field + value + crc
	out[2] = CRSF_FRAMETYPE_PARAM_WRITE;
	out[3] = device_id;                 // Destination
	out[4] = 0xEA;                      // Origin
	out[5] = field_id;

	memcpy(&out[6], value, value_len);

	out[6 + value_len] = crsf_crc8(&out[2], 4 + value_len);

	// sync + len + (type..crc) = 2 + (5 + value_len)
	return 7 + value_len;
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
	if (field_id >= CRSF_PARAM_MAX) {
		return NULL;
	}
	const crsf_param_device_t *device = crsf_params_get_device(device_id);
	if (!device) {
		return NULL;
	}
	return &device->params[field_id];
}

bool crsf_params_get_field_snapshot(uint8_t device_id, uint8_t field_id,
                                    crsf_param_field_t *out)
{
	if (!out || field_id >= CRSF_PARAM_MAX) {
		return false;
	}
	const crsf_param_field_t *field = crsf_params_get_field(device_id, field_id);
	if (!field) {
		return false;
	}
	portENTER_CRITICAL(&s_params_lock);
	memcpy(out, field, sizeof(*out));
	portEXIT_CRITICAL(&s_params_lock);
	return true;
}

uint8_t crsf_params_get_count(uint8_t device_id)
{
	const crsf_param_device_t *device = crsf_params_get_device(device_id);
	if (!device) {
		return 0;
	}
	portENTER_CRITICAL(&s_params_lock);
	const uint8_t count = device->param_count;
	portEXIT_CRITICAL(&s_params_lock);
	return count;
}

bool crsf_params_is_loaded(uint8_t device_id)
{
	const crsf_param_device_t *device = crsf_params_get_device(device_id);
	if (!device) {
		return false;
	}
	portENTER_CRITICAL(&s_params_lock);
	const bool loaded = device->loaded;
	portEXIT_CRITICAL(&s_params_lock);
	return loaded;
}

bool crsf_params_mark_loaded(uint8_t device_id)
{
	crsf_param_device_t *device = NULL;
	for (size_t i = 0; i < g_param_device_count; i++) {
		if (g_param_devices[i].device_id == device_id) {
			device = &g_param_devices[i];
			break;
		}
	}
	if (!device) {
		return false;
	}
	bool newly_loaded = false;
	portENTER_CRITICAL(&s_params_lock);
	// param_count > 1 means at least one real field (id >= 1) was parsed.
	if (!device->loaded && device->param_count > 1) {
		device->loaded = true;
		g_params_revision++;
		newly_loaded = true;
	}
	portEXIT_CRITICAL(&s_params_lock);
	if (newly_loaded && g_loaded_cb) {
		g_loaded_cb(device_id);
	}
	return newly_loaded;
}

static uint32_t crsf_params_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

void crsf_params_apply_write(uint8_t device_id, uint8_t field_id,
                             const uint8_t *value, size_t len)
{
	crsf_param_device_t *device = (crsf_param_device_t *)crsf_params_get_device(device_id);
	if (!device || !value || len == 0 || field_id >= CRSF_PARAM_MAX) {
		return;
	}

	portENTER_CRITICAL(&s_params_lock);
	crsf_param_field_t *field = &device->params[field_id];
	const uint8_t type = field->type & CRSF_PARAM_FIELD_TYPE_MASK;

	switch (type) {
	case PARAM_FIELD_UINT8:
	case PARAM_FIELD_INT8:
	case PARAM_FIELD_SELECT:
		if (len >= 1) {
			field->value = value[0];
		}
		break;
	case PARAM_FIELD_UINT16:
	case PARAM_FIELD_INT16:
		if (len >= 2) {
			field->value = ((uint32_t)value[0] << 8) | value[1];
		}
		break;
	case PARAM_FIELD_UINT32:
	case PARAM_FIELD_INT32:
		if (len >= 4) {
			field->value = crsf_params_be32(value);
		}
		break;
	case PARAM_FIELD_UINT64:
	case PARAM_FIELD_INT64:
		if (len >= 8) {
			uint64_t raw = 0;
			for (size_t i = 0; i < 8; i++) {
				raw = (raw << 8) | value[i];
			}
			field->value_u64 = raw;
		}
		break;
	case PARAM_FIELD_FLOAT:
		if (len >= 4) {
			const int32_t raw = (int32_t)crsf_params_be32(value);
			float scale = 1.0f;
			for (uint8_t i = 0; i < field->decimals; i++) {
				scale *= 10.0f;
			}
			field->value = (uint32_t)raw;
			field->float_value = (float)raw / scale;
		}
		break;
	case PARAM_FIELD_STRING: {
		size_t n = len;
		if (n >= sizeof(field->string_value)) {
			n = sizeof(field->string_value) - 1;
		}
		memcpy(field->string_value, value, n);
		field->string_value[n] = '\0';
		break;
	}
	case PARAM_FIELD_COMMAND:
		if (len >= 1) {
			field->command_status = value[0];
		}
		break;
	default:
		break;
	}
	portEXIT_CRITICAL(&s_params_lock);
}
