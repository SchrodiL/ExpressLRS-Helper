#include <string.h>

#include "test_harness.h"
#include "v2_assets.h"

/*
 * The assertions below are the task brief's, verbatim. Two pieces of setup had
 * to be made consistent with the container layout the brief itself pins:
 *
 *  - The brief writes the first entry at g_blob + 16, but its header field list
 *    (magic, version, entry_count, total_len, crc32, reserved[3]) is 28 bytes,
 *    so entries start at sizeof(v2_asset_header_t). ENTRY_OFF tracks that.
 *  - The brief never fills in the header crc32 field, yet expects init() to
 *    succeed. init() validates the CRC, so seal_crc() stamps the real value
 *    after every mutation of the blob.
 */
#define ENTRY_OFF (sizeof(v2_asset_header_t))

/* Entries are read through v2_asset_entry_t pointers, so the blob must be
 * 4-byte aligned (the device gets this from mmap). */
_Alignas(4) static uint8_t g_blob[4096];

static void build_header(uint8_t *b, uint16_t entries, uint32_t total)
{
    memset(b, 0, 4096);
    uint32_t magic = 0x41524C45;
    memcpy(b + 0, &magic, 4);
    uint16_t ver = 1;
    memcpy(b + 4, &ver, 2);
    memcpy(b + 6, &entries, 2);
    memcpy(b + 8, &total, 4);
}

static uint32_t crc32_update(uint32_t c, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(c & 1u)));
        }
    }
    return c;
}

/* CRC over every byte except the four crc32 bytes, matching v2_assets.c. */
static void seal_crc(uint8_t *b, uint32_t total)
{
    size_t crc_off = offsetof(v2_asset_header_t, crc32);
    uint32_t c = crc32_update(0xFFFFFFFFu, b, crc_off);
    c = crc32_update(c, b + crc_off + 4, (size_t)total - crc_off - 4);
    c = ~c;
    memcpy(b + crc_off, &c, 4);
}

void test_assets(void)
{
    /* missing blob -> not ready, find returns NULL, no crash */
    /* (Review Focus #1: a device with no assets partition must boot normally) */
    v2_assets_test_set_blob(NULL, 0);
    TEST_ASSERT(v2_assets_init() == false);
    TEST_ASSERT(v2_assets_ready() == false);
    TEST_ASSERT(v2_assets_find(V2_ASSET_IMAGE, 0) == NULL);

    /* bad magic -> rejected */
    build_header(g_blob, 1, 4096);
    g_blob[0] = 0x00;
    v2_assets_test_set_blob(g_blob, 4096);
    TEST_ASSERT(v2_assets_init() == false);

    /* good magic, one image entry, payload readable */
    build_header(g_blob, 1, 4096);
    v2_asset_entry_t e;
    memset(&e, 0, sizeof(e));
    e.type = V2_ASSET_IMAGE;
    e.format = V2_FMT_PAL8;
    e.offset = 64;
    e.length = 32;
    e.width = 4;
    e.height = 8;
    e.frame_count = 1;
    memcpy(g_blob + ENTRY_OFF, &e, sizeof(e));
    g_blob[64] = 0xAB;
    seal_crc(g_blob, 4096);

    v2_assets_test_set_blob(g_blob, 4096);
    TEST_ASSERT(v2_assets_init() == true);
    const v2_asset_entry_t *found = v2_assets_find(V2_ASSET_IMAGE, 0);
    TEST_ASSERT(found != NULL);
    TEST_ASSERT(found->width == 4 && found->height == 8);
    TEST_ASSERT(v2_assets_data(found) != NULL);
    TEST_ASSERT(v2_assets_data(found)[0] == 0xAB);

    /* out-of-range index -> NULL */
    TEST_ASSERT(v2_assets_find(V2_ASSET_IMAGE, 5) == NULL);
    TEST_ASSERT(v2_assets_find(V2_ASSET_FONT, 0) == NULL);

    /* entry whose payload runs past the blob -> data() returns NULL */
    e.offset = 4090;
    e.length = 4096;
    memcpy(g_blob + ENTRY_OFF, &e, sizeof(e));
    seal_crc(g_blob, 4096);
    v2_assets_test_set_blob(g_blob, 4096);
    TEST_ASSERT(v2_assets_init() == true);
    const v2_asset_entry_t *oob = v2_assets_find(V2_ASSET_IMAGE, 0);
    TEST_ASSERT(oob != NULL);
    TEST_ASSERT(v2_assets_data(oob) == NULL);

    v2_assets_test_set_blob(NULL, 0);
}
