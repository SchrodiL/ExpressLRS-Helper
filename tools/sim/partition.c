/*
 * ESP-IDF partition shim: makes the REAL v2_assets_init() mmap path work on the
 * host, so the container is parsed by the same code the device runs. Defining
 * ESP_PLATFORM therefore needs no #ifdef in the firmware - the simulator
 * supplies the partition instead of the test seam.
 *
 * The shim OWNS A COPY of the container. It used to keep the caller's pointer,
 * and the JS loader frees its temporary buffer right after the call: every
 * background or font lookup after that read freed wasm memory (the tests only
 * passed because the freed bytes happened to still be intact).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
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
static uint8_t *s_blob;
static uint32_t s_len;

/* Called by the host before v2_assets_init(). Copies the container so the
 * caller may free its own buffer immediately. */
void sim_partition_set(const uint8_t *blob, uint32_t len)
{
    free(s_blob);
    s_blob = NULL;
    s_len = 0;
    if (blob != NULL && len > 0) {
        s_blob = (uint8_t *)malloc(len);
        if (s_blob != NULL) {
            memcpy(s_blob, blob, len);
            s_len = len;
        }
    }
    s_part.type = ESP_PARTITION_TYPE_DATA;
    s_part.subtype = 0x40;
    s_part.label = "assets";
    s_part.address = 0x360000;
    s_part.size = s_len;
    s_part.readonly = true;
}

/* The shim's copy, for a caller that needs to re-point v2_assets.c at it on a
 * reload (see sim_load_assets in host.c). */
const uint8_t *sim_partition_blob(void)
{
    return s_blob;
}

uint32_t sim_partition_len(void)
{
    return s_len;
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
