#pragma once
#include <stdint.h>
typedef void *adc_oneshot_unit_handle_t;
typedef int adc_unit_t;
typedef int adc_channel_t;
typedef struct { int unit_id; } adc_oneshot_unit_init_cfg_t;
typedef struct { int bitwidth; int atten; } adc_oneshot_chan_cfg_t;
#define ADC_UNIT_1 0
#define ADC_CHANNEL_2 2
#define ADC_BITWIDTH_DEFAULT 12
#define ADC_ATTEN_DB_12 3
int adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *c, adc_oneshot_unit_handle_t *out);
int adc_oneshot_config_channel(adc_oneshot_unit_handle_t h, adc_channel_t ch, const adc_oneshot_chan_cfg_t *c);
int adc_oneshot_read(adc_oneshot_unit_handle_t h, adc_channel_t ch, int *out);
