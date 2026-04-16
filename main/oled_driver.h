#pragma once

#include <stdint.h>

#include "driver/gpio.h"
#include "esp_err.h"

esp_err_t oled_driver_init(gpio_num_t scl_pin, gpio_num_t sda_pin);
esp_err_t oled_driver_fill_white(void);
esp_err_t oled_driver_fill_black(void);
esp_err_t oled_driver_show_device(const char *device_name);
esp_err_t oled_driver_show_protocol(const char *protocol, uint32_t serial_number);
esp_err_t oled_driver_show_baudrate(uint32_t baudrate);
esp_err_t oled_driver_show_firmware(uint8_t major, uint8_t minor, uint8_t revision);
esp_err_t oled_driver_show_model_id(uint8_t model_id);
esp_err_t oled_driver_show_waiting(void);
esp_err_t oled_driver_show_disconnected(void);
