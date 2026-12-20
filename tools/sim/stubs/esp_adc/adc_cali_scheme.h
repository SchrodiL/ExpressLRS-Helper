#pragma once
/*
 * Host build stand-in for the ESP-IDF curve-fitting ADC calibration scheme.
 *
 * Only the calls main/v2/v2_key.c makes are declared. The host implementation
 * in tools/sim/host.c always succeeds and maps raw counts through the curve
 * measured on the real bridge board, so the simulator exercises the same
 * millivolt path as the device.
 */
#include <stdbool.h>
#include <stdint.h>

#include "esp_adc/adc_cali.h"

typedef struct {
    int unit_id;
    int chan;
    int atten;
    int bitwidth;
} adc_cali_curve_fitting_config_t;

int adc_cali_create_scheme_curve_fitting(
    const adc_cali_curve_fitting_config_t *config, adc_cali_handle_t *ret_handle);
