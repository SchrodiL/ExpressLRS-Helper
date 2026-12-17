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


static const uint8_t s_font_lower[26][5] = {
	{0x20, 0x54, 0x54, 0x54, 0x78}, {0x7F, 0x48, 0x44, 0x44, 0x38},
	{0x38, 0x44, 0x44, 0x44, 0x20}, {0x38, 0x44, 0x44, 0x48, 0x7F},
	{0x38, 0x54, 0x54, 0x54, 0x18}, {0x08, 0x7E, 0x09, 0x01, 0x02},
	{0x0C, 0x52, 0x52, 0x52, 0x3E}, {0x7F, 0x08, 0x04, 0x04, 0x78},
	{0x00, 0x44, 0x7D, 0x40, 0x00}, {0x20, 0x40, 0x40, 0x3D, 0x00},
	{0x7F, 0x10, 0x28, 0x44, 0x00}, {0x00, 0x41, 0x7F, 0x40, 0x00},
	{0x7C, 0x04, 0x18, 0x04, 0x78}, {0x7C, 0x08, 0x04, 0x04, 0x78},
	{0x38, 0x44, 0x44, 0x44, 0x38}, {0xFC, 0x18, 0x24, 0x24, 0x18},
	{0x18, 0x24, 0x24, 0x18, 0xFC}, {0x7C, 0x08, 0x04, 0x04, 0x08},
	{0x48, 0x54, 0x54, 0x54, 0x20}, {0x04, 0x3F, 0x44, 0x40, 0x20},
	{0x3C, 0x40, 0x40, 0x20, 0x7C}, {0x1C, 0x20, 0x40, 0x20, 0x1C},
	{0x3C, 0x40, 0x30, 0x40, 0x3C}, {0x44, 0x28, 0x10, 0x28, 0x44},
	{0x4C, 0x90, 0x90, 0x90, 0x7C}, {0x44, 0x64, 0x54, 0x4C, 0x44},
};

static const uint8_t s_font_blank[5] = {0, 0, 0, 0, 0};
static const uint8_t s_font_dot[5] = {0x00, 0x60, 0x60, 0x00, 0x00};
static const uint8_t s_font_dash[5] = {0x08, 0x08, 0x08, 0x08, 0x08};
static const uint8_t s_font_colon[5] = {0x00, 0x36, 0x36, 0x00, 0x00};
static const uint8_t s_font_pct[5] = {0x62, 0x64, 0x08, 0x13, 0x23};
static const uint8_t s_font_slash[5] = {0x20, 0x10, 0x08, 0x04, 0x02};
static const uint8_t s_font_plus[5] = {0x08, 0x08, 0x3E, 0x08, 0x08};
static const uint8_t s_font_lt[5] = {0x08, 0x14, 0x22, 0x41, 0x00};
static const uint8_t s_font_gt[5] = {0x00, 0x41, 0x22, 0x14, 0x08};
static const uint8_t s_font_underscore[5] = {0x40, 0x40, 0x40, 0x40, 0x40};
static const uint8_t s_font_bar[5] = {0x00, 0x00, 0x7F, 0x00, 0x00};
static const uint8_t s_font_bang[5] = {0x00, 0x00, 0x5F, 0x00, 0x00};
static const uint8_t s_font_query[5] = {0x02, 0x01, 0x51, 0x09, 0x06};
static const uint8_t s_font_caret[5] = {0x04, 0x02, 0x01, 0x02, 0x04};

// Stacked "H over Z" unit in one glyph cell: packet-rate values such as
// "500Hz" keep the same font scale as the other option values.
static const uint8_t s_font_hz[5] = {0x57, 0x72, 0x72, 0x52, 0x57};

static const uint8_t *glyph_for_char(char c)
{
	if (c >= '0' && c <= '9') {
		return s_font_digits[(int)(c - '0')];
	}
	switch (c) {
	case ' ': return s_font_blank;
	case '.': return s_font_dot;
	case '-': return s_font_dash;
	case ':': return s_font_colon;
	case '%': return s_font_pct;
	case '/': return s_font_slash;
	case '+': return s_font_plus;
	case '<': return s_font_lt;
	case '>': return s_font_gt;
	case '_': return s_font_underscore;
	case '|': return s_font_bar;
	case '!': return s_font_bang;
	case '?': return s_font_query;
	case '^': return s_font_caret;
	case '~': return s_font_hz;
	default: break;
	}
	if (c >= 'A' && c <= 'Z') {
		return s_font_upper[(int)(c - 'A')];
	}
	if (c >= 'a' && c <= 'z') {
		return s_font_lower[(int)(c - 'a')];
	}
	return s_font_blank;
}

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

v2_color_t v2_display_block_color(int x, int y, int w, int h)
{
	int x0 = x < 0 ? 0 : x;
	int y0 = y < 0 ? 0 : y;
	int x1 = x + w;
	int y1 = y + h;
	if (x1 > LCD_H_RES) {
		x1 = LCD_H_RES;
	}
	if (y1 > LCD_V_RES) {
		y1 = LCD_V_RES;
	}
	v2_color_t best = V2_BG;
	int best_b = 0;
	for (int yy = y0; yy < y1; yy++) {
		const uint16_t *row = &s_fb[yy * LCD_H_RES];
		for (int xx = x0; xx < x1; xx++) {
			const v2_color_t c = row[xx];
			const int b = (int)((c >> 11) & 0x1F) +
			              2 * (int)((c >> 5) & 0x3F) +
			              (int)(c & 0x1F);
			if (b > best_b) {
				best_b = b;
				best = c;
			}
		}
	}
	return best;
}

v2_color_t v2_display_block_fg(int x, int y, int w, int h, v2_color_t bg)
{
	int x0 = x < 0 ? 0 : x;
	int y0 = y < 0 ? 0 : y;
	int x1 = x + w;
	int y1 = y + h;
	if (x1 > LCD_H_RES) {
		x1 = LCD_H_RES;
	}
	if (y1 > LCD_V_RES) {
		y1 = LCD_V_RES;
	}
	/*
	 * Most frequent colour that is not the page background. The former helper
	 * picked the brightest pixel, which assumed a dark page; on a light theme
	 * the background is the brightest colour and every particle vanished.
	 */
	v2_color_t cols[16];
	int counts[16];
	int n = 0;
	for (int yy = y0; yy < y1; yy++) {
		const uint16_t *row = &s_fb[yy * LCD_H_RES];
		for (int xx = x0; xx < x1; xx++) {
			const v2_color_t c = row[xx];
			if (c == bg) {
				continue;
			}
			int k = 0;
			while (k < n && cols[k] != c) {
				k++;
			}
			if (k == n) {
				if (n < 16) {
					cols[n] = c;
					counts[n] = 1;
					n++;
				}
			} else {
				counts[k]++;
			}
		}
	}
	if (n == 0) {
		return bg;
	}
	int best = 0;
	for (int k = 1; k < n; k++) {
		if (counts[k] > counts[best]) {
			best = k;
		}
	}
	return cols[best];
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

void v2_display_text_fit(int x, int y, int w, const char *text, int scale,
                         v2_color_t color)
{
	if (!text || scale <= 0) {
		return;
	}
	const int n = (int)strlen(text);
	if (n <= 0) {
		return;
	}
	const int pw = text_pixel_w(scale);
	const int ph = scale == 1 ? 1 : scale;
	const int gw = CHAR_W * pw;
	if (n == 1 || w <= gw) {
		v2_display_text(x, y, text, scale, color);
		return;
	}
	for (int i = 0; i < n; i++) {
		const int gx = x + (i * (w - gw)) / (n - 1);
		const uint8_t *g = glyph_for_char(text[i]);
		for (int col = 0; col < CHAR_W; col++) {
			const uint8_t bits = g[col];
			for (int row = 0; row < CHAR_H; row++) {
				if ((bits & (1U << row)) == 0) {
					continue;
				}
				v2_display_fill(gx + col * pw, y + row * ph, pw, ph, color);
			}
		}
	}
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
