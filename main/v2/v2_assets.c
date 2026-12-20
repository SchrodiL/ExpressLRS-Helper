#include "v2_assets.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "esp_partition.h"
#endif

/*
 * Wire layout pinned by the struct declarations. The plan text claims a
 * 32-byte header and 32-byte entries, but its own field lists sum to 28 and
 * 40 bytes:
 *   header: 4+2+2+4+4+3*4 = 28
 *   entry:  1+1+2+4+4+2+2+2+2+16+4 = 40
 * The field lists are the shared contract with the browser packer, so the
 * assertions below pin those real sizes and every field offset.
 */
_Static_assert(sizeof(v2_asset_header_t) == 28, "asset header must be 28 bytes");
_Static_assert(sizeof(v2_asset_entry_t) == 40, "asset entry must be 40 bytes");
_Static_assert(offsetof(v2_asset_header_t, magic) == 0, "header.magic offset");
_Static_assert(offsetof(v2_asset_header_t, crc32) == 12, "header.crc32 offset");
_Static_assert(offsetof(v2_asset_header_t, reserved) == 16, "header.reserved offset");
_Static_assert(offsetof(v2_asset_entry_t, offset) == 4, "entry.offset offset");
_Static_assert(offsetof(v2_asset_entry_t, length) == 8, "entry.length offset");
_Static_assert(offsetof(v2_asset_entry_t, name) == 20, "entry.name offset");
_Static_assert(offsetof(v2_asset_entry_t, reserved) == 36, "entry.reserved offset");

/* The container holds at most this much before the editor must fail. */
#define V2_ASSET_CAPACITY 0xA0000u
#define V2_ASSET_PARTITION_LABEL "assets"
#define V2_ASSET_PARTITION_SUBTYPE 0x40

static const uint8_t *s_blob;
static size_t s_len;
static const v2_asset_header_t *s_hdr;
static const v2_asset_entry_t *s_entries;
static bool s_ready;

#ifdef ESP_PLATFORM
static const char *TAG = "assets";
static esp_partition_mmap_handle_t s_map_handle;
static bool s_mapped;
#endif

/* Keep the CRC register across calls so header and body share one loop. */
static uint32_t crc32_update(uint32_t c, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int b = 0; b < 8; b++) {
            c = (c >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(c & 1u)));
        }
    }
    return c;
}

/* Public: standard CRC32 over one span, exposed for the browser-contract test. */
uint32_t v2_assets_crc32(const uint8_t *data, size_t len)
{
    return ~crc32_update(0xFFFFFFFFu, data, len);
}

void v2_assets_test_set_blob(const uint8_t *blob, size_t len)
{
    s_blob = blob;
    s_len = blob ? len : 0;
    s_ready = false;
    s_hdr = NULL;
    s_entries = NULL;
}

/* Validate the mapped blob. Fills s_hdr/s_entries and sets s_ready on success. */
static bool assets_parse(void)
{
    if (s_blob == NULL || s_len < sizeof(v2_asset_header_t)) {
        return false;
    }

    const v2_asset_header_t *h = (const v2_asset_header_t *)(const void *)s_blob;
    if (h->magic != V2_ASSET_MAGIC || h->version != V2_ASSET_VERSION) {
        return false;
    }
    if (h->total_len < sizeof(v2_asset_header_t) || h->total_len > s_len) {
        return false;
    }

    const size_t entry_bytes = (size_t)h->entry_count * sizeof(v2_asset_entry_t);
    if (sizeof(v2_asset_header_t) + entry_bytes > h->total_len) {
        return false;
    }

    /* CRC covers every byte except the four crc32 bytes, so a packer can leave
     * the field zeroed while computing and store the result afterwards. */
    const size_t crc_off = offsetof(v2_asset_header_t, crc32);
    uint32_t c = crc32_update(0xFFFFFFFFu, s_blob, crc_off);
    c = crc32_update(c, s_blob + crc_off + sizeof(uint32_t),
                     (size_t)h->total_len - crc_off - sizeof(uint32_t));
    if (~c != h->crc32) {
        return false;
    }

    s_hdr = h;
    s_entries = (const v2_asset_entry_t *)(const void *)(s_blob + sizeof(v2_asset_header_t));
    s_ready = true;
    return true;
}

bool v2_assets_init(void)
{
    s_ready = false;
    s_hdr = NULL;
    s_entries = NULL;

#ifdef ESP_PLATFORM
    if (!s_mapped) {
        const esp_partition_t *part = esp_partition_find_first(
            ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)V2_ASSET_PARTITION_SUBTYPE,
            V2_ASSET_PARTITION_LABEL);
        if (part == NULL) {
            ESP_LOGW(TAG, "assets partition not found");
            return false;
        }
        const void *ptr = NULL;
        esp_err_t err = esp_partition_mmap(part, 0, part->size, ESP_PARTITION_MMAP_DATA,
                                           &ptr, &s_map_handle);
        if (err != ESP_OK || ptr == NULL) {
            ESP_LOGW(TAG, "assets mmap failed (0x%x)", err);
            return false;
        }
        s_blob = (const uint8_t *)ptr;
        s_len = part->size;
        s_mapped = true;
    }
#endif

    bool ok = assets_parse();

#ifdef ESP_PLATFORM
    if (!ok && s_mapped) {
        /* Do not hold MMU pages for an unusable partition. */
        esp_partition_munmap(s_map_handle);
        s_mapped = false;
        s_blob = NULL;
        s_len = 0;
    }
#endif

    return ok;
}

bool v2_assets_ready(void)
{
    return s_ready;
}

const v2_asset_entry_t *v2_assets_find(v2_asset_type_t type, uint16_t index)
{
    if (!s_ready || s_hdr == NULL || s_entries == NULL) {
        return NULL;
    }
    uint16_t seen = 0;
    for (uint16_t i = 0; i < s_hdr->entry_count; i++) {
        if (s_entries[i].type != (uint8_t)type) {
            continue;
        }
        if (seen == index) {
            return &s_entries[i];
        }
        seen++;
    }
    return NULL;
}

const uint8_t *v2_assets_data(const v2_asset_entry_t *e)
{
    if (!s_ready || s_blob == NULL || e == NULL) {
        return NULL;
    }
    /* Bound by the container's own length as well as the mapped region: a
     * stale byte range past total_len can survive a shorter rewrite because the
     * flasher does not erase the tail of the partition. */
    const uint32_t limit = (s_hdr != NULL && s_hdr->total_len < s_len)
                               ? s_hdr->total_len
                               : (uint32_t)s_len;
    if (e->offset > limit || e->length > limit - e->offset) {
        return NULL;
    }
    return s_blob + e->offset;
}

uint32_t v2_assets_used_bytes(void)
{
    return s_hdr != NULL ? s_hdr->total_len : 0u;
}

uint32_t v2_assets_capacity_bytes(void)
{
    return V2_ASSET_CAPACITY;
}
