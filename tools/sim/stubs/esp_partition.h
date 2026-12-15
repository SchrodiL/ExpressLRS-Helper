#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
typedef int esp_partition_type_t;
typedef int esp_partition_subtype_t;
typedef int esp_partition_mmap_handle_t;
typedef int esp_partition_mmap_memory_t;
typedef struct {
    esp_partition_type_t type;
    esp_partition_subtype_t subtype;
    const char *label;
    uint32_t address;
    uint32_t size;
    bool readonly;
} esp_partition_t;
#define ESP_PARTITION_TYPE_DATA 1
#define ESP_PARTITION_MMAP_DATA 0
const esp_partition_t *esp_partition_find_first(esp_partition_type_t, esp_partition_subtype_t, const char *);
esp_err_t esp_partition_mmap(const esp_partition_t *, uint32_t, uint32_t, esp_partition_mmap_memory_t, const void **, esp_partition_mmap_handle_t *);
esp_err_t esp_partition_munmap(esp_partition_mmap_handle_t);
void sim_partition_set(const uint8_t *blob, uint32_t len);
