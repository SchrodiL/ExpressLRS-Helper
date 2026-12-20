#pragma once
/*
 * Host build stand-in for the ESP-IDF ADC calibration API.
 *
 * The firmware calibrates raw ADC counts to millivolts and identifies the
 * five-way key on the calibrated scale. The host has no eFuse calibration
 * data, so tools/sim/host.c reproduces the curve measured on the bridge board
 * instead of failing calibration. See adc_cali_scheme.h.
 */
#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef void *adc_cali_handle_t;

int adc_cali_raw_to_voltage(adc_cali_handle_t handle, int raw, int *voltage);
