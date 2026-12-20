/*
 * Frame-sequence animation: frame-index math plus a thin decode call.
 *
 * No static buffer lives here on purpose. The decoded frame belongs to the
 * caller's buffer (v2_ui.c's heap-allocated background index buffer), because
 * a second 32.4 KB frame would not fit in the ~28 KB of free static DRAM.
 */
#include "v2_anim.h"

/* v2_image.h pulls in v2_assets.h and nothing ESP-IDF specific, so this
 * translation unit compiles unchanged on the host test build. */
#include "v2_image.h"

/*
 * fps_x10 is frames per second times 10, so the frame reached after
 * elapsed_ms is (elapsed_ms * fps_x10 / 1000) / 10.
 *
 * The product needs 64 bits: the worst case the callers can hand in,
 * 0xFFFFFFFF * 0xFFFF, overflows 32 bits. The modulo keeps the result inside
 * [0, frame_count) for any elapsed time, including a wrapped millisecond
 * counter, so an index can never step outside the clip.
 */
uint16_t v2_anim_frame_for(uint16_t fps_x10, uint32_t elapsed_ms,
                           uint16_t frame_count)
{
    if (fps_x10 == 0u || frame_count == 0u) {
        /* No rate or no frames: pin to frame 0 rather than divide by zero or
         * index past an empty clip. */
        return 0u;
    }

    const uint64_t ticks = ((uint64_t)elapsed_ms * (uint64_t)fps_x10) / 1000u;
    const uint64_t frame = ticks / 10u;
    return (uint16_t)(frame % (uint64_t)frame_count);
}

bool v2_anim_usable(const v2_asset_entry_t *e)
{
    if (e == NULL) {
        return false;
    }
    if (e->frame_count == 0u || e->fps_x10 == 0u) {
        return false;
    }
    /* Checked per side: width * height as a product would be computed in
     * size_t, and the two non-zero checks say the same thing without the
     * multiplication. */
    if (e->width == 0u || e->height == 0u) {
        return false;
    }
    return v2_assets_data(e) != NULL;
}

bool v2_anim_decode(const v2_asset_entry_t *e, uint16_t frame,
                    uint8_t *dst, size_t dst_len)
{
    if (dst == NULL || !v2_anim_usable(e)) {
        return false;
    }
    /* v2_image_decode_frame already clamps an out-of-range frame to the last
     * one and honours the entry's palette count and the RLE length prefix. */
    return v2_image_decode_frame(e, frame, dst, dst_len);
}
