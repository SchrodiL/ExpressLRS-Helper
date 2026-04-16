#include "oled_driver.h"

#include <ctype.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>

#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"

#include "user_config.h"

static const char *TAG = "oled";

#define OLED_I2C_PORT      I2C_NUM_0
#define OLED_I2C_FREQ_HZ   400000
#define OLED_I2C_ADDR      0x3C
#define OLED_HEIGHT        OLED_VISIBLE_HEIGHT
#define OLED_PAGES         ((OLED_HEIGHT + 7) / 8)
#define OLED_CMD_PREFIX    0x00
#define OLED_DATA_PREFIX   0x40
#define OLED_WIDTH         OLED_VISIBLE_WIDTH
#define OLED_TEXT_COLS     (OLED_WIDTH / 6)

static bool s_i2c_ready = false;
static i2c_master_bus_handle_t s_i2c_bus = NULL;
static i2c_master_dev_handle_t s_oled_dev = NULL;

static esp_err_t oled_write_cmd(uint8_t cmd);
static esp_err_t oled_write_data(const uint8_t *data, size_t len);
static size_t oled_prepare_text(const char *text, char *out, size_t out_size);

static const uint8_t s_font_digits[10][5] = {
	{0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00},
	{0x62, 0x51, 0x49, 0x49, 0x46}, {0x22, 0x49, 0x49, 0x49, 0x36},
	{0x18, 0x14, 0x12, 0x7F, 0x10}, {0x2F, 0x49, 0x49, 0x49, 0x31},
	{0x3E, 0x49, 0x49, 0x49, 0x32}, {0x01, 0x71, 0x09, 0x05, 0x03},
	{0x36, 0x49, 0x49, 0x49, 0x36}, {0x26, 0x49, 0x49, 0x49, 0x3E},
};

static const uint8_t s_font_upper[26][5] = {
	{0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36},
	{0x3E, 0x41, 0x41, 0x41, 0x22}, {0x7F, 0x41, 0x41, 0x22, 0x1C},
	{0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x09, 0x01},
	{0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F},
	{0x00, 0x41, 0x7F, 0x41, 0x00}, {0x20, 0x40, 0x41, 0x3F, 0x01},
	{0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
	{0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F},
	{0x3E, 0x41, 0x41, 0x41, 0x3E}, {0x7F, 0x09, 0x09, 0x09, 0x06},
	{0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46},
	{0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01},
	{0x3F, 0x40, 0x40, 0x40, 0x3F}, {0x1F, 0x20, 0x40, 0x20, 0x1F},
	{0x7F, 0x20, 0x18, 0x20, 0x7F}, {0x63, 0x14, 0x08, 0x14, 0x63},
	{0x03, 0x04, 0x78, 0x04, 0x03}, {0x61, 0x51, 0x49, 0x45, 0x43},
};

static const uint8_t s_font_blank[5] = {0, 0, 0, 0, 0};
static const uint8_t s_font_dot[5] = {0x00, 0x60, 0x60, 0x00, 0x00};

static const uint8_t *oled_glyph_for_char(char c)
{
	if (c >= '0' && c <= '9') {
		return s_font_digits[(int)(c - '0')];
	}
	if (c == '.') {
		return s_font_dot;
	}
	c = (char)toupper((unsigned char)c);
	if (c >= 'A' && c <= 'Z') {
		return s_font_upper[(int)(c - 'A')];
	}
	return s_font_blank;
}

static esp_err_t oled_set_page_start(uint8_t page)
{
	ESP_RETURN_ON_ERROR(oled_write_cmd((uint8_t)(0xB0 | page)), TAG, "set page failed");
	ESP_RETURN_ON_ERROR(oled_write_cmd((uint8_t)(OLED_COL_OFFSET & 0x0F)), TAG, "set col low failed");
	ESP_RETURN_ON_ERROR(oled_write_cmd((uint8_t)(0x10 | ((OLED_COL_OFFSET >> 4) & 0x0F))), TAG,
					"set col high failed");
	return ESP_OK;
}

static esp_err_t oled_draw_text_line(uint8_t page, const char *text)
{
	uint8_t row[OLED_WIDTH];
	char clipped[OLED_TEXT_COLS + 1];
	size_t clipped_len = 0;
	size_t x = 0;
	memset(row, 0, sizeof(row));
	memset(clipped, 0, sizeof(clipped));

	clipped_len = oled_prepare_text(text, clipped, sizeof(clipped));
	if (clipped_len > 0) {
		x = (OLED_WIDTH - (clipped_len * 6U)) / 2U;
		for (size_t i = 0; i < clipped_len; i++) {
			const uint8_t *g = oled_glyph_for_char(clipped[i]);
			for (int k = 0; k < 5; k++) {
				row[x++] = g[k];
			}
			row[x++] = 0x00;
		}
	}

	ESP_RETURN_ON_ERROR(oled_set_page_start(page), TAG, "set line page failed");
	ESP_RETURN_ON_ERROR(oled_write_data(row, sizeof(row)), TAG, "write line failed");
	return ESP_OK;
}

static size_t oled_prepare_text(const char *text, char *out, size_t out_size)
{
	size_t max_chars = 0;
	size_t text_len = 0;

	if (!out || out_size == 0) {
		return 0;
	}

	out[0] = '\0';
	if (!text || text[0] == '\0') {
		return 0;
	}

	max_chars = out_size - 1;
	text_len = strlen(text);
	if (text_len <= max_chars) {
		memcpy(out, text, text_len);
		out[text_len] = '\0';
		return text_len;
	}

	if (max_chars <= 3) {
		memcpy(out, text, max_chars);
		out[max_chars] = '\0';
		return max_chars;
	}

	memcpy(out, text, max_chars - 3);
	out[max_chars - 3] = '.';
	out[max_chars - 2] = '.';
	out[max_chars - 1] = '.';
	out[max_chars] = '\0';
	return max_chars;
}

static esp_err_t oled_write_cmd(uint8_t cmd)
{
	uint8_t buf[2] = {OLED_CMD_PREFIX, cmd};
	return i2c_master_transmit(s_oled_dev, buf, sizeof(buf), 100);
}

static esp_err_t oled_write_data(const uint8_t *data, size_t len)
{
	uint8_t tx[1 + OLED_WIDTH];
	if (!data || len > OLED_WIDTH) {
		return ESP_ERR_INVALID_ARG;
	}
	tx[0] = OLED_DATA_PREFIX;
	memcpy(&tx[1], data, len);
	return i2c_master_transmit(s_oled_dev, tx, len + 1, 100);
}

esp_err_t oled_driver_init(gpio_num_t scl_pin, gpio_num_t sda_pin)
{
	i2c_master_bus_config_t bus_cfg = {
		.i2c_port = OLED_I2C_PORT,
		.sda_io_num = sda_pin,
		.scl_io_num = scl_pin,
		.clk_source = I2C_CLK_SRC_DEFAULT,
		.glitch_ignore_cnt = 7,
		.flags.enable_internal_pullup = true,
	};
	i2c_device_config_t dev_cfg = {
		.dev_addr_length = I2C_ADDR_BIT_LEN_7,
		.device_address = OLED_I2C_ADDR,
		.scl_speed_hz = OLED_I2C_FREQ_HZ,
	};

	if (s_i2c_bus == NULL) {
		ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &s_i2c_bus), TAG, "i2c_new_master_bus failed");
	}
	if (s_oled_dev == NULL) {
		ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_oled_dev), TAG,
							"i2c_master_bus_add_device failed");
	}

	const uint8_t init_seq[] = {
		0xAE, 0xD5, 0x80, 0xA8, (uint8_t)(OLED_HEIGHT - 1), 0xD3, 0x00, 0x40,
		0x8D, 0x14, 0x20, 0x02, 0xA1, 0xC8, 0xDA, 0x12,
		0x81, 0xCF, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6,
		0xAF,
	};

	for (size_t i = 0; i < sizeof(init_seq); i++) {
		ESP_RETURN_ON_ERROR(oled_write_cmd(init_seq[i]), TAG, "oled init cmd failed");
	}

	s_i2c_ready = true;
	ESP_LOGI(TAG, "OLED init done: SCL=%d SDA=%d", (int)scl_pin, (int)sda_pin);
	return ESP_OK;
}

esp_err_t oled_driver_fill_white(void)
{
	if (!s_i2c_ready) {
		return ESP_ERR_INVALID_STATE;
	}

	uint8_t row[OLED_WIDTH];
	memset(row, 0xFF, sizeof(row));

	for (uint8_t page = 0; page < OLED_PAGES; page++) {
		ESP_RETURN_ON_ERROR(oled_write_cmd((uint8_t)(0xB0 | page)), TAG, "set page failed");
		ESP_RETURN_ON_ERROR(oled_write_cmd(0x00), TAG, "set col low failed");
		ESP_RETURN_ON_ERROR(oled_write_cmd(0x10), TAG, "set col high failed");
		ESP_RETURN_ON_ERROR(oled_write_data(row, sizeof(row)), TAG, "write page failed");
	}

	ESP_LOGI(TAG, "OLED test pattern: full white");
	return ESP_OK;
}

esp_err_t oled_driver_fill_black(void)
{
	if (!s_i2c_ready) {
		return ESP_ERR_INVALID_STATE;
	}

	uint8_t row[OLED_WIDTH];
	memset(row, 0x00, sizeof(row));

	for (uint8_t page = 0; page < OLED_PAGES; page++) {
		ESP_RETURN_ON_ERROR(oled_set_page_start(page), TAG, "set page failed");
		ESP_RETURN_ON_ERROR(oled_write_data(row, sizeof(row)), TAG, "write page failed");
	}

	return ESP_OK;
}

esp_err_t oled_driver_show_device(const char *device_name)
{
	if (!s_i2c_ready) {
		return ESP_ERR_INVALID_STATE;
	}

	char manufacturer_line[OLED_TEXT_COLS + 1];
	char device_line[OLED_TEXT_COLS + 1];
	const char *model_name = NULL;
	size_t manufacturer_len = 0;
	memset(manufacturer_line, 0, sizeof(manufacturer_line));
	memset(device_line, 0, sizeof(device_line));

	if (device_name && device_name[0] != '\0') {
		model_name = strchr(device_name, ' ');
		if (model_name) {
			manufacturer_len = (size_t)(model_name - device_name);
			if (manufacturer_len > OLED_TEXT_COLS) {
				manufacturer_len = OLED_TEXT_COLS;
			}
			memcpy(manufacturer_line, device_name, manufacturer_len);
			manufacturer_line[manufacturer_len] = '\0';
			model_name++;
			while (*model_name == ' ') {
				model_name++;
			}
			if (*model_name != '\0') {
				strncpy(device_line, model_name, OLED_TEXT_COLS);
			} else {
				strncpy(device_line, "UNKNOWN", OLED_TEXT_COLS);
			}
		} else {
			strncpy(manufacturer_line, device_name, OLED_TEXT_COLS);
			strncpy(device_line, "UNKNOWN", OLED_TEXT_COLS);
		}
	} else {
		strncpy(manufacturer_line, "UNKNOWN", OLED_TEXT_COLS);
		strncpy(device_line, "UNKNOWN", OLED_TEXT_COLS);
	}

	ESP_RETURN_ON_ERROR(oled_driver_fill_black(), TAG, "clear black failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(0, "DEVICE"), TAG, "draw title failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(2, manufacturer_line), TAG, "draw manufacturer failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(4, device_line), TAG, "draw device failed");
	return ESP_OK;
}

esp_err_t oled_driver_show_protocol(const char *protocol, uint32_t serial_number)
{
	if (!s_i2c_ready) {
		return ESP_ERR_INVALID_STATE;
	}

	char protocol_line[OLED_TEXT_COLS + 1] = {0};
	char serial_line[OLED_TEXT_COLS + 1] = {0};
	const char *protocol_text = (protocol && protocol[0] != '\0') ? protocol : "UNKNOWN";
	const char *sep = strchr(protocol_text, ':');

	if (sep) {
		size_t n = (size_t)(sep - protocol_text);
		if (n > OLED_TEXT_COLS) {
			n = OLED_TEXT_COLS;
		}
		memcpy(protocol_line, protocol_text, n);
		protocol_line[n] = '\0';
		(void)snprintf(serial_line, sizeof(serial_line), "SN %s", sep + 1);
	} else {
		strncpy(protocol_line, protocol_text, OLED_TEXT_COLS);
		if (serial_number != 0U) {
			(void)snprintf(serial_line, sizeof(serial_line), "SN %08lX", (unsigned long)serial_number);
		}
	}

	ESP_RETURN_ON_ERROR(oled_driver_fill_black(), TAG, "clear black failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(0, "PROTOCOL"), TAG, "draw title failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(2, protocol_line), TAG, "draw protocol failed");
	if (serial_line[0] != '\0') {
		ESP_RETURN_ON_ERROR(oled_draw_text_line(4, serial_line), TAG, "draw serial failed");
	}
	return ESP_OK;
}

esp_err_t oled_driver_show_baudrate(uint32_t baudrate)
{
	if (!s_i2c_ready) {
		return ESP_ERR_INVALID_STATE;
	}

	char baudrate_text[OLED_TEXT_COLS + 1];
	if ((baudrate % 1000000U) == 0U) {
		(void)snprintf(baudrate_text, sizeof(baudrate_text), "%luM",
				       (unsigned long)(baudrate / 1000000U));
	} else if (baudrate >= 1000000U) {
		const uint32_t whole = baudrate / 1000000U;
		const uint32_t frac = (baudrate % 1000000U) / 10000U;
		if ((frac % 10U) == 0U) {
			(void)snprintf(baudrate_text, sizeof(baudrate_text), "%lu.%01luM",
				       (unsigned long)whole,
				       (unsigned long)(frac / 10U));
		} else {
			(void)snprintf(baudrate_text, sizeof(baudrate_text), "%lu.%02luM",
				       (unsigned long)whole,
				       (unsigned long)frac);
		}
	} else {
		(void)snprintf(baudrate_text, sizeof(baudrate_text), "%luK",
				       (unsigned long)(baudrate / 1000U));
	}

	ESP_RETURN_ON_ERROR(oled_driver_fill_black(), TAG, "clear black failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(0, "BAUD"), TAG, "draw title failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(2, baudrate_text), TAG, "draw baudrate failed");
	return ESP_OK;
}

esp_err_t oled_driver_show_firmware(uint8_t major, uint8_t minor, uint8_t revision)
{
	if (!s_i2c_ready) {
		return ESP_ERR_INVALID_STATE;
	}

	char version_text[OLED_TEXT_COLS + 1];
	snprintf(version_text, sizeof(version_text), "%u.%u.%u", major, minor, revision);

	ESP_RETURN_ON_ERROR(oled_driver_fill_black(), TAG, "clear black failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(0, "FIRMWARE"), TAG, "draw title failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(2, "VERSION"), TAG, "draw version label failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(4, version_text), TAG, "draw version value failed");
	return ESP_OK;
}

esp_err_t oled_driver_show_model_id(uint8_t model_id)
{
	if (!s_i2c_ready) {
		return ESP_ERR_INVALID_STATE;
	}

	char model_id_text[3];
	snprintf(model_id_text, sizeof(model_id_text), "%02u", (unsigned)(model_id % 100U));

	ESP_RETURN_ON_ERROR(oled_driver_fill_black(), TAG, "clear black failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(0, "MODEL ID"), TAG, "draw title failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(2, model_id_text), TAG, "draw model id value failed");
	return ESP_OK;
}

esp_err_t oled_driver_show_waiting(void)
{
	if (!s_i2c_ready) {
		return ESP_ERR_INVALID_STATE;
	}

	ESP_RETURN_ON_ERROR(oled_driver_fill_black(), TAG, "clear black failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(0, "WAITING"), TAG, "draw waiting failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(2, "FOR"), TAG, "draw for failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(4, "CONNECTION"), TAG, "draw connection failed");
	return ESP_OK;
}

esp_err_t oled_driver_show_disconnected(void)
{
	if (!s_i2c_ready) {
		return ESP_ERR_INVALID_STATE;
	}

	ESP_RETURN_ON_ERROR(oled_driver_fill_black(), TAG, "clear black failed");
	ESP_RETURN_ON_ERROR(oled_draw_text_line(2, "DISCONNECTED"), TAG, "draw disconnected failed");
	return ESP_OK;
}
