/*
 * Panel recording: what the device actually shows is what v2_display pushed via
 * esp_lcd_panel_draw_bitmap, NOT the whole framebuffer. The dissolve transition
 * only exists in that push stream, so a simulator that reads s_fb would show
 * every page already complete and no animation at all.
 */
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_err.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"

#define PANEL_W 240
#define PANEL_H 135

/* What the glass shows. Starts black, exactly like a freshly reset ST7789. */
static uint16_t s_panel[PANEL_H][PANEL_W];
static uint32_t s_pushes;


int spi_bus_initialize(spi_host_device_t h, const spi_bus_config_t *b, int d)
{ (void)h; (void)b; (void)d; return 0; }

esp_err_t esp_lcd_new_panel_io_spi(esp_lcd_spi_bus_handle_t b,
                                   const esp_lcd_panel_io_spi_config_t *c,
                                   esp_lcd_panel_io_handle_t *o)
{ (void)b; (void)c; *o = (esp_lcd_panel_io_handle_t)1; return ESP_OK; }

esp_err_t esp_lcd_new_panel_st7789(esp_lcd_panel_io_handle_t io,
                                   const esp_lcd_panel_dev_config_t *c,
                                   esp_lcd_panel_handle_t *p)
{ (void)io; (void)c; *p = (esp_lcd_panel_handle_t)1; return ESP_OK; }

esp_err_t esp_lcd_panel_io_tx_param(esp_lcd_panel_io_handle_t io, int cmd,
                                    const void *param, size_t n)
{ (void)io; (void)cmd; (void)param; (void)n; return ESP_OK; }

esp_err_t esp_lcd_panel_io_tx_color(esp_lcd_panel_io_handle_t io, int cmd,
                                    const void *d, size_t n)
{ (void)io; (void)cmd; (void)d; (void)n; return ESP_OK; }

esp_err_t esp_lcd_panel_reset(esp_lcd_panel_handle_t p) { (void)p; return ESP_OK; }
esp_err_t esp_lcd_panel_init(esp_lcd_panel_handle_t p) { (void)p; return ESP_OK; }
esp_err_t esp_lcd_panel_invert_color(esp_lcd_panel_handle_t p, bool i) { (void)p; (void)i; return ESP_OK; }
esp_err_t esp_lcd_panel_swap_xy(esp_lcd_panel_handle_t p, bool s) { (void)p; (void)s; return ESP_OK; }
esp_err_t esp_lcd_panel_mirror(esp_lcd_panel_handle_t p, bool x, bool y) { (void)p; (void)x; (void)y; return ESP_OK; }
esp_err_t esp_lcd_panel_set_gap(esp_lcd_panel_handle_t p, int x, int y) { (void)p; (void)x; (void)y; return ESP_OK; }
esp_err_t esp_lcd_panel_disp_on_off(esp_lcd_panel_handle_t p, bool on) { (void)p; (void)on; return ESP_OK; }

esp_err_t esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t p, int x0, int y0,
                                    int x1, int y1, const void *data)
{
    (void)p;
    const uint16_t *src = (const uint16_t *)data;
    if (src == NULL || x1 <= x0 || y1 <= y0) {
        return ESP_OK;
    }
    const int w = x1 - x0;
    for (int y = y0; y < y1; y++) {
        if (y < 0 || y >= PANEL_H) continue;
        for (int x = x0; x < x1; x++) {
            if (x < 0 || x >= PANEL_W) continue;
            s_panel[y][x] = src[(y - y0) * w + (x - x0)];
        }
    }
    s_pushes++;
    return ESP_OK;
}

/* ---------------------------------------------------------------- exports */

__attribute__((export_name("panel_fb")))
const uint16_t *panel_fb(void) { return &s_panel[0][0]; }

__attribute__((export_name("panel_pushes")))
uint32_t panel_pushes(void) { return s_pushes; }
