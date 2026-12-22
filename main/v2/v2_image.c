#include "v2_image.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include "v2_display.h"
#else
/*
 * Same signature as v2_display_pixel() in v2_display.h. That header cannot be
 * included directly on the host because it pulls in ESP-IDF's esp_err.h, so
 * the host declaration is repeated here and defined in tools/tests/host_stubs.c.
 */
void v2_display_pixel(int x, int y, uint16_t color);
#endif

/* Framebuffer bounds, pinned by the panel driver. */
#define V2_IMAGE_PANEL_W 240
#define V2_IMAGE_PANEL_H 135

typedef struct {
    bool rle;
    bool bpp8;
    uint16_t nominal_palette;
} image_format_t;

/*
 * Decode the format into the properties that drive palette sizing. RGB565 is
 * deliberately rejected: its pixels are colours, not palette indices.
 */
static bool format_info(uint8_t format, image_format_t *out)
{
    switch ((v2_asset_format_t)format) {
    case V2_FMT_PAL8:
        out->rle = false;
        out->bpp8 = true;
        out->nominal_palette = 256;
        return true;
    case V2_FMT_PAL4:
        out->rle = false;
        out->bpp8 = false;
        out->nominal_palette = 16;
        return true;
    case V2_FMT_PAL8_RLE:
        out->rle = true;
        out->bpp8 = true;
        out->nominal_palette = 256;
        return true;
    case V2_FMT_PAL4_RLE:
        out->rle = true;
        out->bpp8 = false;
        out->nominal_palette = 16;
        return true;
    case V2_FMT_RGB565:
    default:
        return false;
    }
}

/* Bytes occupied by packed (non-RLE) index data for one frame. */
static size_t raw_data_bytes(const image_format_t *fmt, size_t pixels)
{
    if (fmt->bpp8) {
        return pixels;
    }
    return (pixels + 1u) / 2u;
}

/*
 * Palette count comes from the entry: flags == 0 means the format's nominal
 * count. The palette must fit inside the payload, and an entry count above the
 * format maximum is an inconsistency rather than something to clamp.
 */
static bool palette_info(const v2_asset_entry_t *e, const image_format_t *fmt,
                         size_t length, uint16_t *entries,
                         size_t *palette_bytes)
{
    uint16_t count = e->flags;
    if (count == 0u) {
        count = fmt->nominal_palette;
    }
    if (count > fmt->nominal_palette) {
        return false;
    }

    size_t bytes = (size_t)count * 2u;
    if (bytes > length) {
        return false;
    }

    *entries = count;
    *palette_bytes = bytes;
    return true;
}

static uint8_t clamp_index(uint8_t index, uint16_t entries)
{
    uint16_t last = entries > 0u ? (uint16_t)(entries - 1u) : 0u;
    return index > last ? (uint8_t)last : index;
}

/* Expand [count][value] pairs. A zero count, a short stream or a full
 * destination all end the expansion; nothing is ever written past pixels. */
static void decode_rle(const uint8_t *stream, size_t length, uint8_t *dst,
                       size_t pixels, uint16_t entries)
{
    size_t in = 0;
    size_t out = 0;

    while (in + 1u < length && out < pixels) {
        uint8_t count = stream[in++];
        uint8_t value = clamp_index(stream[in++], entries);
        if (count == 0u) {
            break;
        }
        for (uint16_t n = 0; n < count && out < pixels; n++) {
            dst[out++] = value;
        }
    }
}

/* Copy packed indices, low nibble first for 4bpp. The caller only passes a
 * full frame span; dst is zero-initialised before decoding. */
static void decode_raw(const uint8_t *data, size_t length, uint8_t *dst,
                       size_t pixels, const image_format_t *fmt,
                       uint16_t entries)
{
    size_t out = 0;

    if (fmt->bpp8) {
        size_t count = length < pixels ? length : pixels;
        while (out < count) {
            dst[out] = clamp_index(data[out], entries);
            out++;
        }
        return;
    }

    size_t bytes = length;
    for (size_t i = 0; i < bytes && out < pixels; i++) {
        dst[out++] = clamp_index((uint8_t)(data[i] & 0x0Fu), entries);
        if (out < pixels) {
            dst[out++] = clamp_index((uint8_t)(data[i] >> 4), entries);
        }
    }
}

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/*
 * Every RLE frame is preceded by a 4-byte little-endian length. Walk the
 * length-prefixed blocks from the end of the palette up to the requested frame;
 * a missing prefix or a block running past the payload is a truncated file.
 */
static bool rle_frame_span(const uint8_t *payload, size_t length,
                           size_t palette_bytes, uint16_t frame, size_t *pos,
                           size_t *span)
{
    size_t at = palette_bytes;

    for (uint16_t f = 0; f <= frame; f++) {
        if (at + 4u > length) {
            return false;
        }
        uint32_t frame_len = read_le32(payload + at);
        at += 4u;
        size_t room = length - at;
        if ((size_t)frame_len > room) {
            return false;
        }
        if (f == frame) {
            *pos = at;
            *span = (size_t)frame_len;
            return true;
        }
        at += (size_t)frame_len;
    }

    return false;
}

static bool decode_frame_internal(const v2_asset_entry_t *e, uint16_t frame,
                                  uint8_t *dst, size_t dst_len)
{
    if (e == NULL || dst == NULL) {
        return false;
    }
    if (e->width == 0u || e->height == 0u) {
        return false;
    }

    if ((size_t)e->width > SIZE_MAX / (size_t)e->height) {
        return false;
    }
    size_t pixels = (size_t)e->width * (size_t)e->height;
    if (dst_len < pixels) {
        return false;
    }
    /* Every decode result, successful or not, leaves deterministic indices:
     * truncated/short frames never expose stale bytes to the blitter. */
    memset(dst, 0, pixels);

    image_format_t fmt;
    if (!format_info(e->format, &fmt)) {
        return false;
    }

    const uint8_t *payload = v2_assets_data(e);
    if (payload == NULL) {
        return false;
    }

    size_t length = (size_t)e->length;
    uint16_t entries;
    size_t palette_bytes;
    if (!palette_info(e, &fmt, length, &entries, &palette_bytes)) {
        return false;
    }

    uint16_t frame_limit = e->frame_count > 0u ? e->frame_count : 1u;
    uint16_t selected = frame < frame_limit ? frame : (uint16_t)(frame_limit - 1u);

    size_t pos;
    size_t span;
    if (fmt.rle) {
        if (!rle_frame_span(payload, length, palette_bytes, selected, &pos,
                            &span)) {
            return false;
        }
    } else {
        size_t data_bytes = raw_data_bytes(&fmt, pixels);
        size_t stride = palette_bytes + data_bytes;
        if ((size_t)selected > (SIZE_MAX - stride) / stride) {
            return false;
        }
        size_t frame_start = (size_t)selected * stride;
        if (frame_start >= length) {
            return false;
        }
        if (stride > length - frame_start) {
            return false;
        }
        pos = frame_start + palette_bytes;
        span = data_bytes;
    }

    if (pos >= length || span == 0u) {
        return false;
    }

    const uint8_t *src = payload + pos;
    if (fmt.rle) {
        decode_rle(src, span, dst, pixels, entries);
    } else {
        decode_raw(src, span, dst, pixels, &fmt, entries);
    }
    return true;
}

bool v2_image_decode(const v2_asset_entry_t *e, uint8_t *dst, size_t dst_len)
{
    return decode_frame_internal(e, 0u, dst, dst_len);
}

bool v2_image_decode_frame(const v2_asset_entry_t *e, uint16_t frame,
                           uint8_t *dst, size_t dst_len)
{
    return decode_frame_internal(e, frame, dst, dst_len);
}

const uint16_t *v2_image_palette(const v2_asset_entry_t *e)
{
    if (e == NULL) {
        return NULL;
    }

    image_format_t fmt;
    if (!format_info(e->format, &fmt)) {
        return NULL;
    }

    uint16_t count = e->flags;
    if (count == 0u) {
        count = fmt.nominal_palette;
    }
    if (count > fmt.nominal_palette) {
        return NULL;
    }
    if ((size_t)count * 2u > (size_t)e->length) {
        return NULL;
    }

    const uint8_t *payload = v2_assets_data(e);
    if (payload == NULL) {
        return NULL;
    }
    if (((uintptr_t)payload & 1u) != 0u) {
        return NULL;
    }
    return (const uint16_t *)(const void *)payload;
}

/* Blend one RGB565 colour toward black by dim/255 using integer math only. */
static uint16_t dim_color(uint16_t color, uint8_t dim)
{
    uint32_t scale = 255u - dim;
    uint32_t r = ((uint32_t)color >> 11) & 0x1Fu;
    uint32_t g = ((uint32_t)color >> 5) & 0x3Fu;
    uint32_t b = (uint32_t)color & 0x1Fu;

    r = (r * scale) / 255u;
    g = (g * scale) / 255u;
    b = (b * scale) / 255u;

    return (uint16_t)((r << 11) | (g << 5) | b);
}

void v2_image_blit(const uint8_t *indices, uint16_t w, uint16_t h,
                   const uint16_t *palette, int x, int y)
{
    if (indices == NULL || palette == NULL) {
        return;
    }

    for (uint16_t row = 0; row < h; row++) {
        int py = y + (int)row;
        if (py < 0 || py >= V2_IMAGE_PANEL_H) {
            continue;
        }
        const uint8_t *line = indices + (size_t)row * (size_t)w;
        for (uint16_t col = 0; col < w; col++) {
            int px = x + (int)col;
            if (px < 0 || px >= V2_IMAGE_PANEL_W) {
                continue;
            }
            v2_display_pixel(px, py, palette[line[col]]);
        }
    }
}

void v2_image_blit_dim(const uint8_t *indices, uint16_t w, uint16_t h,
                       const uint16_t *palette, int x, int y, uint8_t dim)
{
    if (indices == NULL || palette == NULL) {
        return;
    }
    if (dim == 0) {
        // No dim configured (the default): skip the per-pixel scaling work.
        v2_image_blit(indices, w, h, palette, x, y);
        return;
    }

    for (uint16_t row = 0; row < h; row++) {
        int py = y + (int)row;
        if (py < 0 || py >= V2_IMAGE_PANEL_H) {
            continue;
        }
        const uint8_t *line = indices + (size_t)row * (size_t)w;
        for (uint16_t col = 0; col < w; col++) {
            int px = x + (int)col;
            if (px < 0 || px >= V2_IMAGE_PANEL_W) {
                continue;
            }
            v2_display_pixel(px, py, dim_color(palette[line[col]], dim));
        }
    }
}
