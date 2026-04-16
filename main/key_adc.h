#pragma once
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    KEY_ADC_NONE = 0,
    KEY_ADC_UP,
    KEY_ADC_DOWN,
    KEY_ADC_LEFT,
    KEY_ADC_RIGHT,
    KEY_ADC_CENTER,
} key_adc_dir_t;

esp_err_t key_adc_init(void);
key_adc_dir_t key_adc_get(void);
const char *key_adc_dir_name(key_adc_dir_t dir);
