#pragma once
/*
 * Host-side stand-ins for the ESP-IDF symbols the pure-logic modules touch.
 *
 * This header must stay tiny: types, error codes and no-op logging only, so the
 * real firmware .c files can be compiled unchanged by the host compiler.
 */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_LOGW(tag, fmt, ...) ((void)0)
#define ESP_LOGI(tag, fmt, ...) ((void)0)
#define ESP_LOGE(tag, fmt, ...) ((void)0)
