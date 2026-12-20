#pragma once
#include <stdint.h>
typedef int gpio_num_t;
typedef enum { GPIO_MODE_INPUT, GPIO_MODE_OUTPUT } gpio_mode_t;
typedef enum { GPIO_PULLUP_ENABLE, GPIO_PULLUP_DISABLE } gpio_pullup_t;
typedef enum { GPIO_PULLDOWN_ENABLE, GPIO_PULLDOWN_DISABLE } gpio_pulldown_t;
typedef enum { GPIO_INTR_DISABLE } gpio_int_type_t;
typedef struct { uint64_t pin_bit_mask; gpio_mode_t mode; gpio_pullup_t pull_up_en; gpio_pulldown_t pull_down_en; gpio_int_type_t intr_type; } gpio_config_t;
int gpio_config(const gpio_config_t *);
int gpio_set_level(gpio_num_t, uint32_t);
#define GPIO_NUM_1 1
#define GPIO_NUM_3 3
#define GPIO_NUM_4 4
#define GPIO_NUM_5 5
#define GPIO_NUM_6 6
#define GPIO_NUM_10 10
