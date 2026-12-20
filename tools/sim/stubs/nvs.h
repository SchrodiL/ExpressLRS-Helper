#pragma once
#include <stdint.h>
#include <stddef.h>
typedef uint32_t nvs_handle_t;
#define ESP_ERR_NVS_NOT_FOUND 0x1102
int nvs_open(const char *ns, int mode, nvs_handle_t *out);
int nvs_get_blob(nvs_handle_t h, const char *k, void *out, size_t *len);
int nvs_set_blob(nvs_handle_t h, const char *k, const void *v, size_t len);
int nvs_commit(nvs_handle_t h);
void nvs_close(nvs_handle_t h);
#define NVS_READWRITE 1
#define NVS_READONLY 0
