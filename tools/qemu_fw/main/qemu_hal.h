#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/* Start the UART1 task that injects five-way key presses from ASCII bytes. */
esp_err_t qemu_hal_start_key_input(void);

/* Direct key injection (raw ladder value, hold time in ms). */
void qemu_hal_key_inject(int key_adc, uint32_t hold_ms);

/* Panel / esp_rgb counters for the heartbeat log. */
uint32_t qemu_hal_panel_pushes(void);
uint32_t qemu_hal_rgb_triggers(void);
uint32_t qemu_hal_rgb_version(void);
