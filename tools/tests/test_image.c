#include "v2_image.h"
#include <string.h>

#include "test_harness.h"

static uint8_t g_payload[512];

/*
 * The decoder reads the entry payload through v2_assets_data(), so the fixture
 * is published as the payload area of a minimal, valid container. Re-publish
 * after every edit to g_payload so the loader's view stays in sync.
 */
#define TEST_PAYLOAD_OFFSET 128
#define TEST_BLOB_SIZE (TEST_PAYLOAD_OFFSET + 512)

static uint8_t g_blob[TEST_BLOB_SIZE];
static uint8_t g_crc_scratch[TEST_BLOB_SIZE];

static void publish_payload(void)
{
    memset(g_blob, 0, sizeof(g_blob));
    memcpy(g_blob + TEST_PAYLOAD_OFFSET, g_payload, sizeof(g_payload));

    v2_asset_header_t *h = (v2_asset_header_t *)(void *)g_blob;
    h->magic = V2_ASSET_MAGIC;
    h->version = V2_ASSET_VERSION;
    h->entry_count = 0;
    h->total_len = (uint32_t)sizeof(g_blob);
    h->crc32 = 0;

    /* CRC covers [0..12) + [16..total_len); copy the two spans together. */
    memcpy(g_crc_scratch, g_blob, 12);
    memcpy(g_crc_scratch + 12, g_blob + 16, sizeof(g_blob) - 16u);
    h->crc32 = v2_assets_crc32(g_crc_scratch, sizeof(g_blob) - 4u);

    v2_assets_test_set_blob(g_blob, sizeof(g_blob));
    TEST_ASSERT(v2_assets_init() == true);
}

/*
 * Host link stub: the blit path calls v2_display_pixel, but v2_display.c is
 * not part of the host test link. Decoding assertions never paint.
 */
void v2_display_pixel(int x, int y, uint16_t color)
{
    (void)x;
    (void)y;
    (void)color;
}

void test_image(void)
{
    v2_asset_entry_t e;
    memset(&e, 0, sizeof(e));
    e.type = V2_ASSET_IMAGE;
    e.format = V2_FMT_PAL8;
    e.width = 2;
    e.height = 2;
    e.frame_count = 1;
    e.offset = TEST_PAYLOAD_OFFSET;

    /* palette: 2 entries, then 4 raw indices */
    g_payload[0] = 0x00; g_payload[1] = 0xF8;  /* red   */
    g_payload[2] = 0xE0; g_payload[3] = 0x07;  /* green */
    g_payload[4] = 0; g_payload[5] = 1;
    g_payload[6] = 1; g_payload[7] = 0;
    e.length = 8;
    publish_payload();

    uint8_t out[4];
    TEST_ASSERT(v2_image_decode(&e, out, sizeof(out)) == true);
    TEST_ASSERT(out[0] == 0 && out[1] == 1 && out[2] == 1 && out[3] == 0);

    /* buffer too small -> false, no overflow */
    TEST_ASSERT(v2_image_decode(&e, out, 2) == false);

    /* index past palette count is clamped, not read past the table */
    e.format = V2_FMT_PAL8;
    g_payload[4] = 200;  /* only 2 palette entries */
    publish_payload();
    TEST_ASSERT(v2_image_decode(&e, out, sizeof(out)) == true);
    TEST_ASSERT(out[0] == 1);  /* clamped to last palette entry index */

    /* RLE: [count][value] pairs expand */
    e.format = V2_FMT_PAL8_RLE;
    g_payload[4] = 4; g_payload[5] = 0;  /* four zeros */
    e.length = 6;
    publish_payload();
    TEST_ASSERT(v2_image_decode(&e, out, sizeof(out)) == true);
    TEST_ASSERT(out[0] == 0 && out[3] == 0);

    /* frame index past the end is clamped to the last frame */
    e.format = V2_FMT_PAL8;
    e.frame_count = 2;
    e.length = 8;
    publish_payload();
    TEST_ASSERT(v2_image_decode_frame(&e, 99, out, sizeof(out)) == true);
}
