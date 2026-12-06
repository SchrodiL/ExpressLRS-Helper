#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef enum {
    V2_KEY_NONE = 0,
    V2_KEY_UP,
    V2_KEY_DOWN,
    V2_KEY_LEFT,
    V2_KEY_RIGHT,
    V2_KEY_CENTER,
} v2_key_t;

typedef enum {
    V2_KEY_EVT_PRESS = 0,
    V2_KEY_EVT_REPEAT,
    V2_KEY_EVT_LONG,
    V2_KEY_EVT_RELEASE,
} v2_key_evt_t;

typedef struct {
    v2_key_t key;
    v2_key_evt_t evt;
} v2_key_event_t;

esp_err_t v2_key_init(void);
// Poll the ADC and pop at most one event. Call every ~20 ms.
bool v2_key_poll(v2_key_event_t *out);

const char *v2_key_name(v2_key_t key);

// Calibration / diagnostics.
int v2_key_get_raw(void);          // last raw ADC sample
v2_key_t v2_key_get_raw_key(void); // raw sample mapped by the current table
uint8_t v2_key_cal_count(void);
int v2_key_cal_center(uint8_t i);
v2_key_t v2_key_cal_key(uint8_t i);
