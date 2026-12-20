/*
 * No-op implementations of the ESP-IDF symbols v2_display.c references.
 * The golden test only exercises the drawing primitives; the panel, SPI and
 * GPIO calls exist so the file links, and do nothing.
 */
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"

int gpio_config(const gpio_config_t *c) { (void)c; return 0; }
int gpio_set_level(gpio_num_t p, uint32_t l) { (void)p; (void)l; return 0; }
int gpio_set_pull_mode(gpio_num_t p, int m) { (void)p; (void)m; return 0; }
int gpio_pullup_en(gpio_num_t p) { (void)p; return 0; }
int gpio_pullup_dis(gpio_num_t p) { (void)p; return 0; }
int gpio_pulldown_en(gpio_num_t p) { (void)p; return 0; }
int gpio_pulldown_dis(gpio_num_t p) { (void)p; return 0; }
int gpio_set_direction(gpio_num_t p, int m) { (void)p; (void)m; return 0; }
int gpio_get_level(gpio_num_t p) { (void)p; return 0; }

int spi_bus_initialize(spi_host_device_t h, const spi_bus_config_t *b, int d)
{ (void)h; (void)b; (void)d; return 0; }

esp_err_t esp_lcd_new_panel_io_spi(esp_lcd_spi_bus_handle_t b,
                                   const esp_lcd_panel_io_spi_config_t *c,
                                   esp_lcd_panel_io_handle_t *o)
{ (void)b; (void)c; (void)o; return ESP_OK; }

esp_err_t esp_lcd_new_panel_st7789(esp_lcd_panel_io_handle_t io,
                                   const esp_lcd_panel_dev_config_t *c,
                                   esp_lcd_panel_handle_t *p)
{ (void)io; (void)c; (void)p; return ESP_OK; }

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
{ (void)p; (void)x0; (void)y0; (void)x1; (void)y1; (void)data; return ESP_OK; }
