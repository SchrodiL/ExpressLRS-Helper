/*
 * ESP-IDF partition shim: makes the REAL v2_assets_init() mmap path work on the
 * host, so the container is parsed by the same code the device runs. Defining
 * ESP_PLATFORM therefore needs no #ifdef in the firmware - the simulator
 * supplies the partition instead of the test seam.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "esp_err.h"

/* Mirrors the fields v2_assets.c touches. */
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

static esp_partition_t s_part;
static const uint8_t *s_blob;
static uint32_t s_len;

/* Called by the host before v2_assets_init(). */
void sim_partition_set(const uint8_t *blob, uint32_t len)
{
    s_blob = blob;
    s_len = len;
    s_part.type = ESP_PARTITION_TYPE_DATA;
    s_part.subtype = 0x40;
    s_part.label = "assets";
    s_part.address = 0x360000;
    s_part.size = len;
    s_part.readonly = true;
}

const esp_partition_t *esp_partition_find_first(esp_partition_type_t type,
                                                esp_partition_subtype_t subtype,
                                                const char *label)
{
    (void)type; (void)subtype; (void)label;
    if (s_blob == NULL || s_len == 0) {
        return NULL;   /* no container loaded: exactly like a blank partition */
    }
    return &s_part;
}

esp_err_t esp_partition_mmap(const esp_partition_t *part, uint32_t offset,
                             uint32_t size, esp_partition_mmap_memory_t memory,
                             const void **out_ptr, esp_partition_mmap_handle_t *out_handle)
{
    (void)memory;
    if (part == NULL || out_ptr == NULL || offset > s_len) {
        return ESP_FAIL;
    }
    if (size > s_len - offset) {
        return ESP_FAIL;
    }
    *out_ptr = s_blob + offset;
    if (out_handle != NULL) {
        *out_handle = 1;
    }
    return ESP_OK;
}

esp_err_t esp_partition_munmap(esp_partition_mmap_handle_t handle)
{
    (void)handle;
    return ESP_OK;
}
