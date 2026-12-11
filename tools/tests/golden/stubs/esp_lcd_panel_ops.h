#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_lcd_panel_io.h"

typedef struct esp_lcd_panel_t *esp_lcd_panel_handle_t;

typedef struct {
    int reset_gpio_num;
    int rgb_ele_order;
    int data_endian;
    int bits_per_pixel;
    int vendor_config;
} esp_lcd_panel_dev_config_t;

#define LCD_RGB_ELEMENT_ORDER_RGB 0
#define LCD_RGB_DATA_ENDIAN_LITTLE 0
#define LCD_RGB_DATA_ENDIAN_BIG 1

esp_err_t esp_lcd_panel_reset(esp_lcd_panel_handle_t);
esp_err_t esp_lcd_panel_init(esp_lcd_panel_handle_t);
esp_err_t esp_lcd_panel_invert_color(esp_lcd_panel_handle_t, bool);
esp_err_t esp_lcd_panel_swap_xy(esp_lcd_panel_handle_t, bool);
esp_err_t esp_lcd_panel_mirror(esp_lcd_panel_handle_t, bool, bool);
esp_err_t esp_lcd_panel_set_gap(esp_lcd_panel_handle_t, int, int);
esp_err_t esp_lcd_panel_disp_on_off(esp_lcd_panel_handle_t, bool);
esp_err_t esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t, int, int, int, int, const void *);
