#include "key_adc.h"
#include "esp_adc/adc_oneshot.h"

#define KEY_ADC_CHANNEL    ADC_CHANNEL_2  // GPIO2
#define KEY_ADC_UNIT       ADC_UNIT_1

static adc_oneshot_unit_handle_t adc_handle = NULL;

esp_err_t key_adc_init(void)
{
    adc_oneshot_unit_init_cfg_t init_cfg = {
        .unit_id = KEY_ADC_UNIT,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_cfg, &adc_handle));

    adc_oneshot_chan_cfg_t chan_cfg = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        .atten = ADC_ATTEN_DB_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_handle, KEY_ADC_CHANNEL, &chan_cfg));
    return ESP_OK;
}

key_adc_dir_t key_adc_get(void)
{
    int val = 0;
    esp_err_t err = adc_oneshot_read(adc_handle, KEY_ADC_CHANNEL, &val);
    if (err != ESP_OK) return KEY_ADC_NONE;
    // Direction remap (clockwise): RIGHT->UP, DOWN->RIGHT, LEFT->DOWN, UP->LEFT
    if (val >= 600 && val <= 900) return KEY_ADC_LEFT;
    if (val >= 2900 && val <= 3100) return KEY_ADC_RIGHT;
    if (val >= 4000 && val <= 4200) return KEY_ADC_DOWN;
    if (val >= 1400 && val <= 1600) return KEY_ADC_UP;
    return KEY_ADC_CENTER;
}

const char *key_adc_dir_name(key_adc_dir_t dir)
{
    switch (dir) {
        case KEY_ADC_UP: return "UP";
        case KEY_ADC_DOWN: return "DOWN";
        case KEY_ADC_LEFT: return "LEFT";
        case KEY_ADC_RIGHT: return "RIGHT";
        case KEY_ADC_CENTER: return "CENTER";
        default: return "NONE";
    }
}
