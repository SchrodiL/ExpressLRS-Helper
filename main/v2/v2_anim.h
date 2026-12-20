#pragma once
/*
 * Frame-sequence animation playback.
 *
 * This module owns no frame buffer. Static DRAM has only ~28 KB free and
 * v2_ui.c already holds a heap-allocated 32.4 KB palette-index buffer for
 * backgrounds, so a clip decodes into that shared buffer and the UI paints
 * from it. v2_anim is therefore pure logic: frame-index math plus a thin
 * decode call.
 *
 * The caller drives the clock. There is no tick function and no second timer:
 * the UI loop already redraws at its own frame interval, and the frame index
 * below is a pure function of elapsed time, so the animation simply advances
 * with the redraws that already happen.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "v2_assets.h"

/*
 * Frame index for an elapsed time. Clamped: fps_x10 == 0 or frame_count == 0
 * pins the index to 0; a huge elapsed time still lands in [0, frame_count).
 */
uint16_t v2_anim_frame_for(uint16_t fps_x10, uint32_t elapsed_ms,
                           uint16_t frame_count);

/* Decode one frame of an animation entry into the caller's buffer. */
bool v2_anim_decode(const v2_asset_entry_t *e, uint16_t frame,
                    uint8_t *dst, size_t dst_len);

/* True when an animation entry is usable: non-NULL payload, frame_count > 0,
 * fps_x10 > 0, and width*height > 0. */
bool v2_anim_usable(const v2_asset_entry_t *e);
