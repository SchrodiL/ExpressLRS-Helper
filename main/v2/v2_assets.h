#pragma once
/*
 * Binary asset container ("ELRA") and read-only loader.
 *
 * The container is a single little-endian blob:
 *
 *   [0 .. 28)                  v2_asset_header_t
 *   [28 .. 28 + n*40)          n * v2_asset_entry_t table
 *   [aligned payloads .. total_len)  raw asset bytes
 *
 * The header and every entry are plain C structs with no implicit padding, so
 * the in-memory layout is the wire layout. v2_assets.c pins this with static
 * assertions.
 *
 * CRC32 is IEEE 802.3 (reflected, polynomial 0xEDB88320, initial value
 * 0xFFFFFFFF, final complement). It covers every byte of the container except
 * the four bytes of the crc32 field itself.
 *
 * NOTE ON SIZES: the plan text calls this a "32-byte header" and "32-byte
 * entries", but the field lists it also pins sum to 28 and 40 bytes
 * (4+2+2+4+4+12 and 1+1+2+4+4+2+2+2+2+16+4). The field lists are the real
 * contract and are what the browser packer must reproduce byte for byte.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define V2_ASSET_MAGIC   0x41524C45u  /* "ELRA" */
#define V2_ASSET_VERSION 1

typedef enum {
    V2_ASSET_THEME = 0,
    V2_ASSET_FONT  = 1,
    V2_ASSET_IMAGE = 2,
    V2_ASSET_ANIM  = 3,
} v2_asset_type_t;

typedef enum {
    V2_FMT_RGB565   = 0,
    V2_FMT_PAL8     = 1,
    V2_FMT_PAL4     = 2,
    V2_FMT_PAL8_RLE = 3,
    V2_FMT_PAL4_RLE = 4,
} v2_asset_format_t;

typedef struct {
    uint8_t  type;
    uint8_t  format;
    uint16_t flags;
    uint32_t offset;
    uint32_t length;
    uint16_t width;
    uint16_t height;
    uint16_t frame_count;
    uint16_t fps_x10;
    char     name[16];
    uint32_t reserved;
} v2_asset_entry_t;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t entry_count;
    uint32_t total_len;
    uint32_t crc32;
    uint32_t reserved[3];
} v2_asset_header_t;

/* Open the "assets" partition and map it read-only. False on any failure.
 * On the host build there is no partition: the test seam below supplies the
 * data instead, so this returns false until a blob has been set. */
bool v2_assets_init(void);
bool v2_assets_ready(void);
const v2_asset_entry_t *v2_assets_find(v2_asset_type_t type, uint16_t index);
const uint8_t *v2_assets_data(const v2_asset_entry_t *e);
uint32_t v2_assets_used_bytes(void);
uint32_t v2_assets_capacity_bytes(void);

/* Test seam: supply a blob instead of a real partition. Pass NULL to clear. */
void v2_assets_test_set_blob(const uint8_t *blob, size_t len);

/* Standard IEEE 802.3 CRC32 (reflected, polynomial 0xEDB88320, initial value
 * 0xFFFFFFFF, final complement) over a contiguous span. Exposed so the host
 * tests can pin the exact algorithm the browser packer (Task 10) must
 * reproduce; production code uses it internally for container validation. */
uint32_t v2_assets_crc32(const uint8_t *data, size_t len);
