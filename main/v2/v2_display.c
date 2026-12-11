#include "v2_display.h"

#include <ctype.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_log.h"

#include "v2_config.h"
#include "v2_font.h"
#include "v2_font_5x7.h"

static const char *TAG = "lcd";

#define CHAR_W 5
#define CHAR_H 7
#define CHAR_ADVANCE 6

static esp_lcd_panel_handle_t s_panel = NULL;
static esp_lcd_panel_io_handle_t s_io = NULL;
static bool s_ready = false;
static uint16_t s_fb[LCD_H_RES * LCD_V_RES];
// Staging buffer for one dissolve strip (rows in s_fb are 240 px wide, so a
// partial-width rectangle cannot be passed to the panel in place).
#define V2_STRIP_ROWS 8
static uint16_t s_strip[LCD_H_RES * V2_STRIP_ROWS];

static inline void put_pixel(int x, int y, v2_color_t color)
{
	if ((unsigned)x >= LCD_H_RES || (unsigned)y >= LCD_V_RES) {
		return;
	}
	s_fb[y * LCD_H_RES + x] = color;
}

void v2_display_clear(v2_color_t color)
{
	const size_t n = sizeof(s_fb) / sizeof(s_fb[0]);
	for (size_t i = 0; i < n; i++) {
		s_fb[i] = color;
	}
}

void v2_display_pixel(int x, int y, v2_color_t color)
{
	put_pixel(x, y, color);
}

void v2_display_fill(int x, int y, int w, int h, v2_color_t color)
{
	if (w <= 0 || h <= 0) {
		return;
	}
	int x0 = x < 0 ? 0 : x;
	int y0 = y < 0 ? 0 : y;
	int x1 = x + w;
	int y1 = y + h;
	if (x1 > LCD_H_RES) x1 = LCD_H_RES;
	if (y1 > LCD_V_RES) y1 = LCD_V_RES;
	for (int yy = y0; yy < y1; yy++) {
		uint16_t *row = &s_fb[yy * LCD_H_RES];
		for (int xx = x0; xx < x1; xx++) {
			row[xx] = color;
		}
	}
}

void v2_display_rect(int x, int y, int w, int h, v2_color_t color)
{
	if (w <= 0 || h <= 0) {
		return;
	}
	v2_display_hline(x, y, w, color);
	v2_display_hline(x, y + h - 1, w, color);
	v2_display_vline(x, y, h, color);
	v2_display_vline(x + w - 1, y, h, color);
}

void v2_display_hline(int x, int y, int w, v2_color_t color)
{
	v2_display_fill(x, y, w, 1, color);
}

void v2_display_vline(int x, int y, int h, v2_color_t color)
{
	v2_display_fill(x, y, 1, h, color);
}

void v2_display_dashed_hline(int x, int y, int w, int dash, int gap, v2_color_t color)
{
	if (dash <= 0 || gap < 0) {
		return;
	}
	for (int i = 0; i < w; i += dash + gap) {
		int len = w - i;
		if (len > dash) {
			len = dash;
		}
		v2_display_fill(x + i, y, len, 1, color);
	}
}

// This panel drops 1 px wide vertical strokes, so scale-1 text is drawn with
// every glyph pixel two pixels wide (height stays 7 px).
static int text_advance(int scale)
{
	// Built-in monospace estimate. Per-character advances come from
	// v2_font_advance(); with no atlas active both produce the same numbers.
	return v2_font_advance('0', scale);
}

static int text_pixel_w(int scale)
{
	return scale == 1 ? 2 : scale;
}

void v2_display_text(int x, int y, const char *text, int scale, v2_color_t color)
{
	if (!text || scale <= 0) {
		return;
	}
	if (v2_font_active()) {
		v2_font_draw(x, y, text, scale, color);
		return;
	}
	const int pw = text_pixel_w(scale);
	const int ph = scale == 1 ? 1 : scale;
	for (const char *p = text; *p != 0; p++) {
		const uint8_t *g = glyph_for_char(*p);
		for (int col = 0; col < CHAR_W; col++) {
			const uint8_t bits = g[col];
			for (int row = 0; row < CHAR_H; row++) {
				if ((bits & (1U << row)) == 0) {
					continue;
				}
				v2_display_fill(x + col * pw, y + row * ph, pw, ph, color);
			}
		}
		x += text_advance(scale);
		if (x >= LCD_H_RES) {
			break;
		}
	}
}

int v2_display_text_width(const char *text, int scale)
{
	if (!text) {
		return 0;
	}
	if (v2_font_active()) {
		return v2_font_text_width(text, scale);
	}
	const int n = (int)strlen(text);
	if (n <= 0) {
		return 0;
	}
	const int adv = text_advance(scale);
	const int last = scale == 1 ? 2 : scale;
	return n * adv - last;
}

// Wide-body variant: every glyph pixel is pw x ph screen pixels, so width and
// height can be stretched independently of each other.
int v2_display_text_width_stretch(const char *text, int pw)
{
	if (!text || pw <= 0) {
		return 0;
	}
	const int n = (int)strlen(text);
	if (n <= 0) {
		return 0;
	}
	return n * CHAR_ADVANCE * pw - pw;
}

void v2_display_text_stretch(int x, int y, const char *text, int pw, int ph,
                             v2_color_t color)
{
	if (!text || pw <= 0 || ph <= 0) {
		return;
	}
	for (const char *p = text; *p != 0; p++) {
		const uint8_t *g = glyph_for_char(*p);
		for (int col = 0; col < CHAR_W; col++) {
			const uint8_t bits = g[col];
			for (int row = 0; row < CHAR_H; row++) {
				if ((bits & (1U << row)) == 0) {
					continue;
				}
				v2_display_fill(x + col * pw, y + row * ph, pw, ph, color);
			}
		}
		x += CHAR_ADVANCE * pw;
		if (x >= LCD_H_RES) {
			break;
		}
	}
}

void v2_display_text_stretch_clip(int x, int y, int max_x, const char *text,
                                  int pw, int ph, v2_color_t color)
{
	if (!text || pw <= 0 || ph <= 0) {
		return;
	}
	char buf[48];
	size_t n = strlen(text);
	if (n >= sizeof(buf)) {
		n = sizeof(buf) - 1;
	}
	memcpy(buf, text, n);
	buf[n] = '\0';

	int max_chars = (max_x - x) / (CHAR_ADVANCE * pw);
	if (max_chars <= 0) {
		return;
	}
	if ((int)strlen(buf) > max_chars) {
		if (max_chars > 3) {
			buf[max_chars - 3] = '.';
			buf[max_chars - 2] = '.';
			buf[max_chars - 1] = '.';
			buf[max_chars] = '\0';
		} else {
			buf[max_chars] = '\0';
		}
	}
	v2_display_text_stretch(x, y, buf, pw, ph, color);
}

void v2_display_text_center(int y, const char *text, int scale, v2_color_t color)
{
	const int w = v2_display_text_width(text, scale);
	v2_display_text((LCD_H_RES - w) / 2, y, text, scale, color);
}

void v2_display_text_right(int x_right, int y, const char *text, int scale, v2_color_t color)
{
	const int w = v2_display_text_width(text, scale);
	v2_display_text(x_right - w, y, text, scale, color);
}

void v2_display_text_clip(int x, int y, int max_x, const char *text, int scale,
                          v2_color_t color)
{
	if (!text || scale <= 0) {
		return;
	}
	char buf[48];
	size_t n = strlen(text);
	if (n >= sizeof(buf)) {
		n = sizeof(buf) - 1;
	}
	memcpy(buf, text, n);
	buf[n] = '\0';

	int max_chars = (max_x - x) / text_advance(scale);
	if (max_chars <= 0) {
		return;
	}
	if ((int)strlen(buf) > max_chars) {
		if (max_chars > 3) {
			buf[max_chars - 3] = '.';
			buf[max_chars - 2] = '.';
			buf[max_chars - 1] = '.';
			buf[max_chars] = '\0';
		} else {
			buf[max_chars] = '\0';
		}
	}
	v2_display_text(x, y, buf, scale, color);
}

void v2_display_flush_strip(int x, int y, int w, int h, uint8_t edge_mask)
{
	if (!s_ready || !s_panel || w <= 0 || h <= 0 ||
	    w > LCD_H_RES || h > V2_STRIP_ROWS) {
		return;
	}
	if (x < 0 || y < 0 || x + w > LCD_H_RES || y + h > LCD_V_RES) {
		return;
	}

	for (int row = 0; row < h; row++) {
		memcpy(&s_strip[row * w], &s_fb[(y + row) * LCD_H_RES + x],
		       (size_t)w * sizeof(uint16_t));
	}

	if (edge_mask) {
		// speckle the frontier edges with orange pixels so the boundary
		// looks like a ragged, peeling edge rather than a straight cut
		uint32_t rnd = 0x9E3779B9u ^ ((uint32_t)x * 73856093u) ^
		               ((uint32_t)y * 19349663u);
		for (int row = 0; row < h; row++) {
			for (int col = 0; col < w; col++) {
				uint8_t side = 0;
				if (row == 0) {
					side = 1u << 0;
				} else if (row == h - 1) {
					side = 1u << 1;
				}
				if (col == 0) {
					side |= 1u << 2;
				} else if (col == w - 1) {
					side |= 1u << 3;
				}
				if (!(side & edge_mask)) {
					continue;
				}
				rnd = rnd * 1664525u + 1013904223u;
				if (rnd & 0x80000000u) {
					// chunky 2x2 orange specks, kept inside the strip
					int bx = (col + 1 >= w) ? w - 2 : col;
					int by = (row + 1 >= h) ? h - 2 : row;
					if (bx < 0) {
						bx = 0;
					}
					if (by < 0) {
						by = 0;
					}
					const int ex = (bx + 2 > w) ? w : bx + 2;
					const int ey = (by + 2 > h) ? h : by + 2;
					for (int yy = by; yy < ey; yy++) {
						for (int xx = bx; xx < ex; xx++) {
							s_strip[yy * w + xx] = V2_ORANGE;
						}
					}
				}
			}
		}
	}

	esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel, x, y, x + w, y + h, s_strip);
	if (err == ESP_OK && s_io) {
		(void)esp_lcd_panel_io_tx_param(s_io, 0x00, NULL, 0);
	}
}

void v2_display_flush(void)
{
	if (!s_ready || !s_panel) {
		return;
	}
	esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_H_RES, LCD_V_RES, s_fb);
	if (err == ESP_OK && s_io) {
		// Recycle the queued color chunks before the caller refills s_fb.
		(void)esp_lcd_panel_io_tx_param(s_io, 0x00, NULL, 0);
	}
}

bool v2_display_ready(void)
{
	return s_ready;
}

esp_err_t v2_display_init(void)
{
	if (s_ready) {
		return ESP_OK;
	}

	spi_bus_config_t bus_cfg = {
		.mosi_io_num = LCD_PIN_MOSI,
		.miso_io_num = -1,
		.sclk_io_num = LCD_PIN_SCLK,
		.quadwp_io_num = -1,
		.quadhd_io_num = -1,
		.max_transfer_sz = LCD_H_RES * 16 * 2,
	};
	ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_SPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO), TAG,
	                    "spi bus init failed");

	esp_lcd_panel_io_spi_config_t io_cfg = {
		.cs_gpio_num = LCD_PIN_CS,
		.dc_gpio_num = LCD_PIN_DC,
		.spi_mode = 0,
		.pclk_hz = LCD_PIXEL_CLOCK_HZ,
		.trans_queue_depth = 10,
		.lcd_cmd_bits = 8,
		.lcd_param_bits = 8,
	};
	esp_lcd_panel_io_handle_t io = NULL;
	ESP_RETURN_ON_ERROR(
		esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_SPI_HOST, &io_cfg, &io),
		TAG, "panel io init failed");

	esp_lcd_panel_dev_config_t panel_cfg = {
		.reset_gpio_num = LCD_PIN_RST,
		.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
		.data_endian = LCD_USE_LITTLE_ENDIAN ? LCD_RGB_DATA_ENDIAN_LITTLE
		                                     : LCD_RGB_DATA_ENDIAN_BIG,
		.bits_per_pixel = 16,
	};
	ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(io, &panel_cfg, &s_panel), TAG,
	                    "panel create failed");
	s_io = io;

	ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "panel reset failed");
	ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "panel init failed");
	ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(s_panel, LCD_INVERT_COLOR != 0), TAG,
	                    "panel invert failed");
	ESP_RETURN_ON_ERROR(esp_lcd_panel_swap_xy(s_panel, LCD_SWAP_XY != 0), TAG,
	                    "panel swap failed");
	ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(s_panel, LCD_MIRROR_X != 0, LCD_MIRROR_Y != 0),
	                    TAG, "panel mirror failed");
	ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(s_panel, LCD_X_GAP, LCD_Y_GAP), TAG,
	                    "panel gap failed");
	ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel, true), TAG, "panel on failed");

	gpio_config_t bl_cfg = {
		.pin_bit_mask = 1ULL << LCD_PIN_BL,
		.mode = GPIO_MODE_OUTPUT,
		.pull_up_en = GPIO_PULLUP_DISABLE,
		.pull_down_en = GPIO_PULLDOWN_DISABLE,
		.intr_type = GPIO_INTR_DISABLE,
	};
	ESP_RETURN_ON_ERROR(gpio_config(&bl_cfg), TAG, "backlight gpio failed");
	gpio_set_level(LCD_PIN_BL, LCD_BL_ACTIVE_HIGH ? 1 : 0);

	s_ready = true;
	v2_display_clear(V2_BG);
	v2_display_flush();

	ESP_LOGI(TAG, "ST7789 %dx%d ready: SCLK=%d MOSI=%d CS=%d DC=%d RST=%d BL=%d",
	         LCD_H_RES, LCD_V_RES, LCD_PIN_SCLK, LCD_PIN_MOSI, LCD_PIN_CS,
	         LCD_PIN_DC, LCD_PIN_RST, LCD_PIN_BL);
	return ESP_OK;
}

#if defined(V2_GOLDEN_TEST)
/* Host-only readback for the golden-image parity test. Never compiled into the
 * device image: tools/tests/golden passes -DV2_GOLDEN_TEST. */
const v2_color_t *v2_display_golden_fb(void)
{
	return s_fb;
}
#endif
