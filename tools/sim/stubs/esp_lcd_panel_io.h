#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef int esp_err_t;
#define ESP_OK 0

typedef struct esp_lcd_panel_io_t *esp_lcd_panel_io_handle_t;
typedef void *esp_lcd_spi_bus_handle_t;

typedef struct {
    int cs_gpio_num;
    int dc_gpio_num;
    int spi_mode;
    int pclk_hz;
    int trans_queue_depth;
    int lcd_cmd_bits;
    int lcd_param_bits;
    int on_color_trans_done;
    void *user_ctx;
    int cs_ena_pretrans;
    int cs_ena_posttrans;
} esp_lcd_panel_io_spi_config_t;

esp_err_t esp_lcd_panel_io_tx_param(esp_lcd_panel_io_handle_t, int cmd, const void *param, size_t param_size);
esp_err_t esp_lcd_panel_io_tx_color(esp_lcd_panel_io_handle_t, int cmd, const void *data, size_t size);
