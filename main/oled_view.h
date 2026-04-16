#pragma once

#include <stdbool.h>

#include "freertos/FreeRTOS.h"

#include "crsf_driver.h"
#include "driver/gpio.h"

typedef enum {
    OLED_PAGE_DEVICE = 0,
    OLED_PAGE_PROTOCOL,
    OLED_PAGE_FIRMWARE,
    OLED_PAGE_MODEL_ID,
} oled_page_t;

typedef struct {
    bool ready;
    bool device_shown;
    bool disconnected_shown;
    bool waiting_shown;
    bool baudrate_override_active;
    uint32_t baudrate_override_value;
    TickType_t baudrate_override_until;
    TickType_t page_tick;
    oled_page_t page;
} oled_view_state_t;

void oled_view_init(oled_view_state_t *view, gpio_num_t scl_pin, gpio_num_t sda_pin);
void oled_view_show_baudrate(oled_view_state_t *view, uint32_t baudrate, TickType_t now);
void oled_view_update(oled_view_state_t *view, const crsf_status_t *status, TickType_t now);
