#include "v2_image.h"
#include <string.h>

#include "host_stubs.h"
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

/* Clear the pixel sink in tools/tests/host_stubs.c before each blit check. */
static void reset_pixels(void)
{
    g_px_writes = 0;
    g_last_px = 0;
    g_last_x = -1;
    g_last_y = -1;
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
    e.flags = 2;  /* explicit palette count: two entries */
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
    TEST_ASSERT(v2_image_palette(&e) != NULL);

    /* buffer too small -> false, no overflow */
    TEST_ASSERT(v2_image_decode(&e, out, 2) == false);

    /* index past palette count is clamped, not read past the table */
    e.format = V2_FMT_PAL8;
    g_payload[4] = 200;  /* only 2 palette entries */
    publish_payload();
    TEST_ASSERT(v2_image_decode(&e, out, sizeof(out)) == true);
    TEST_ASSERT(out[0] == 1);  /* clamped to last palette entry index */

    /* palette count above the PAL8 maximum is rejected */
    e.flags = 300;
    TEST_ASSERT(v2_image_decode(&e, out, sizeof(out)) == false);
    TEST_ASSERT(v2_image_palette(&e) == NULL);
    e.flags = 2;

    /* an odd payload address cannot be read as uint16_t palette entries */
    e.offset = TEST_PAYLOAD_OFFSET + 1;
    TEST_ASSERT(v2_image_palette(&e) == NULL);
    e.offset = TEST_PAYLOAD_OFFSET;

    /* RLE: length-prefixed [count][value] pairs expand */
    e.format = V2_FMT_PAL8_RLE;
    g_payload[4] = 0x02; g_payload[5] = 0x00;  /* stream length = 2 */
    g_payload[6] = 0x00; g_payload[7] = 0x00;
    g_payload[8] = 4; g_payload[9] = 0;        /* four zeros */
    e.length = 10;
    publish_payload();
    TEST_ASSERT(v2_image_decode(&e, out, sizeof(out)) == true);
    TEST_ASSERT(out[0] == 0 && out[3] == 0);

    /* frame index past the end is clamped to the last frame */
    e.format = V2_FMT_PAL8;
    e.frame_count = 2;
    e.length = 16;
    memset(g_payload + 8, 0, 8);
    publish_payload();
    TEST_ASSERT(v2_image_decode_frame(&e, 99, out, sizeof(out)) == true);

    /*
     * Two-frame RLE: each frame has its own length-prefixed stream. Four
     * palette entries are used here because index 3 must stay in range: every
     * decoded index is clamped to palette_count - 1.
     */
    e.format = V2_FMT_PAL8_RLE;
    e.width = 4;
    e.height = 1;
    e.frame_count = 2;
    e.flags = 4;
    memset(g_payload, 0, sizeof(g_payload));
    g_payload[0] = 0x00; g_payload[1] = 0xF8;  /* red   */
    g_payload[2] = 0xE0; g_payload[3] = 0x07;  /* green */
    g_payload[4] = 0x1F; g_payload[5] = 0x00;  /* blue  */
    g_payload[6] = 0xFF; g_payload[7] = 0xFF;  /* white */
    g_payload[8] = 0x02; g_payload[9] = 0x00;  /* frame 0 length = 2 */
    g_payload[10] = 0x00; g_payload[11] = 0x00;
    g_payload[12] = 0x04; g_payload[13] = 0x01;  /* four 1s */
    g_payload[14] = 0x02; g_payload[15] = 0x00;  /* frame 1 length = 2 */
    g_payload[16] = 0x00; g_payload[17] = 0x00;
    g_payload[18] = 0x04; g_payload[19] = 0x03;  /* four 3s */
    e.length = 20;
    publish_payload();
    TEST_ASSERT(v2_image_decode_frame(&e, 0, out, sizeof(out)) == true);
    TEST_ASSERT(out[0] == 1 && out[1] == 1 && out[2] == 1 && out[3] == 1);
    TEST_ASSERT(v2_image_decode_frame(&e, 1, out, sizeof(out)) == true);
    TEST_ASSERT(out[0] == 3 && out[1] == 3 && out[2] == 3 && out[3] == 3);

    /* truncated raw frame is rejected and clears the destination */
    e.format = V2_FMT_PAL8;
    e.width = 2;
    e.height = 2;
    e.frame_count = 1;
    e.flags = 2;
    e.length = 5;  /* palette + 1 of 4 index bytes */
    publish_payload();
    memset(out, 0xAA, sizeof(out));
    TEST_ASSERT(v2_image_decode(&e, out, sizeof(out)) == false);
    TEST_ASSERT(out[0] == 0 && out[1] == 0 && out[2] == 0 && out[3] == 0);

    /* a frame missing beyond a truncated payload is rejected */
    e.length = 8;
    e.frame_count = 2;
    publish_payload();
    TEST_ASSERT(v2_image_decode_frame(&e, 1, out, sizeof(out)) == false);

    /* truncated RLE frame (length prefix exceeds payload) is rejected */
    e.format = V2_FMT_PAL8_RLE;
    e.frame_count = 1;
    g_payload[4] = 0x04; g_payload[5] = 0x00;  /* declares 4 bytes */
    g_payload[6] = 0x00; g_payload[7] = 0x00;
    g_payload[8] = 0x00; g_payload[9] = 0x00;  /* only 2 remain */
    e.length = 10;
    publish_payload();
    memset(out, 0xAA, sizeof(out));
    TEST_ASSERT(v2_image_decode(&e, out, sizeof(out)) == false);
    TEST_ASSERT(out[0] == 0 && out[1] == 0 && out[2] == 0 && out[3] == 0);

    /* a complete but short RLE stream still leaves the tail zeroed */
    g_payload[4] = 0x02; g_payload[5] = 0x00;  /* frame length = 2 */
    g_payload[6] = 0x00; g_payload[7] = 0x00;
    g_payload[8] = 0x01; g_payload[9] = 0x01;  /* one pixel of index 1 */
    e.length = 10;
    publish_payload();
    memset(out, 0xAA, sizeof(out));
    TEST_ASSERT(v2_image_decode(&e, out, sizeof(out)) == true);
    TEST_ASSERT(out[0] == 1 && out[1] == 0 && out[2] == 0 && out[3] == 0);

    /* blit clips to [0,239] x [0,134] inside the loop */
    uint8_t bi[4] = { 0, 0, 0, 0 };
    uint16_t pal[2] = { 0xF800, 0x07E0 };

    reset_pixels();
    v2_image_blit(bi, 2, 2, pal, -1, 134);
    TEST_ASSERT(g_px_writes == 1);
    TEST_ASSERT(g_last_x == 0 && g_last_y == 134);
    TEST_ASSERT(g_last_px == pal[0]);

    reset_pixels();
    v2_image_blit(bi, 1, 1, pal, 240, 0);
    TEST_ASSERT(g_px_writes == 0);

    reset_pixels();
    v2_image_blit(bi, 1, 1, pal, 0, 135);
    TEST_ASSERT(g_px_writes == 0);

    /* dim 0 is exact, dim 255 is black, dim 128 halves the red channel */
    reset_pixels();
    v2_image_blit_dim(bi, 1, 1, pal, 0, 0, 0);
    TEST_ASSERT(g_px_writes == 1);
    TEST_ASSERT(g_last_px == 0xF800);

    reset_pixels();
    v2_image_blit_dim(bi, 1, 1, pal, 0, 0, 255);
    TEST_ASSERT(g_px_writes == 1);
    TEST_ASSERT(g_last_px == 0x0000);

    reset_pixels();
    v2_image_blit_dim(bi, 1, 1, pal, 0, 0, 128);
    TEST_ASSERT(g_px_writes == 1);
    TEST_ASSERT(g_last_px == 0x7800);
}
