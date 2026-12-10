#include "v2_image.h"

#ifdef ESP_PLATFORM
#include "v2_display.h"
#else
/*
 * Host tests compile and link this file without v2_display.c. v2_display.h
 * includes ESP-IDF's esp_err.h, which the host include path does not provide,
 * so declare the single framebuffer entry point used by the blit here. The
 * signature is identical: v2_color_t is a plain uint16_t.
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
 * Number of palette entries actually present in the payload.
 *
 * A well-formed asset carries the nominal palette (256 or 16 entries). The
 * fixture and hand-trimmed blobs may be smaller, so when the payload cannot
 * hold the nominal palette the leading bytes are treated as a compact palette
 * sized to whatever the index data leaves behind. Clamping to this count is
 * what keeps a truncated blob from reading past the table.
 *
 * Raw: palette bytes = length - index bytes.
 * RLE: the stream length is not known up front, so reserve at least one
 *      [count][value] pair when deriving the compact size.
 */
static uint16_t palette_entries_for(const image_format_t *fmt, size_t length,
                                    size_t pixels)
{
    if (fmt->rle) {
        if (length < 2u) {
            return 0;
        }
        size_t nominal_bytes = (size_t)fmt->nominal_palette * 2u;
        if (length >= nominal_bytes) {
            return fmt->nominal_palette;
        }
        size_t entries = (length - 2u) / 2u;
        return entries > 0u ? (uint16_t)entries : 0;
    }

    size_t data_bytes = raw_data_bytes(fmt, pixels);
    if (length < data_bytes) {
        return 0;
    }
    size_t nominal_bytes = (size_t)fmt->nominal_palette * 2u;
    if (length >= nominal_bytes + data_bytes) {
        return fmt->nominal_palette;
    }
    size_t entries = (length - data_bytes) / 2u;
    return entries > 0u ? (uint16_t)entries : 0;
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

/* Copy packed indices, low nibble first for 4bpp. Missing tail bytes are a
 * truncated file and simply leave the rest of dst untouched. */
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

/* Bytes consumed by one RLE stream, including a terminating zero-count pair. */
static size_t rle_stream_bytes(const uint8_t *stream, size_t length)
{
    size_t in = 0;

    while (in + 1u < length) {
        uint8_t count = stream[in];
        in += 2u;
        if (count == 0u) {
            break;
        }
    }
    return in;
}

/*
 * RLE frame layout: the palette, frame 0's stream directly after it, then one
 * [u32 length][stream] block per later frame. Frame 0 has no prefix because
 * v2_image_decode() reads that stream directly; decode_frame() walks the
 * prefixed frames after it. When later frames follow, frame 0's stream must be
 * ended by a zero-count pair so the walk can find the first prefix.
 */
static bool rle_frame_span(const uint8_t *payload, size_t length,
                           size_t palette_bytes, uint16_t frame, size_t *pos,
                           size_t *span)
{
    size_t at = palette_bytes;

    if (frame == 0u) {
        if (at > length) {
            at = length;
        }
        *pos = at;
        *span = length - at;
        return true;
    }

    at += rle_stream_bytes(payload + at, length - at);
    for (uint16_t f = 1; f <= frame; f++) {
        if (at + 4u > length) {
            *pos = length;
            *span = 0;
            return true;
        }
        uint32_t frame_len = read_le32(payload + at);
        at += 4u;
        size_t room = length - at;
        if ((size_t)frame_len > room) {
            frame_len = (uint32_t)room;
        }
        if (f == frame) {
            *pos = at;
            *span = (size_t)frame_len;
            return true;
        }
        at += (size_t)frame_len;
    }

    *pos = length;
    *span = 0;
    return true;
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

    size_t pixels = (size_t)e->width * (size_t)e->height;
    if (dst_len < pixels) {
        return false;
    }

    image_format_t fmt;
    if (!format_info(e->format, &fmt)) {
        return false;
    }

    const uint8_t *payload = v2_assets_data(e);
    if (payload == NULL) {
        return false;
    }

    size_t length = (size_t)e->length;
    uint16_t entries = palette_entries_for(&fmt, length, pixels);
    if (entries == 0u) {
        return false;
    }
    size_t palette_bytes = (size_t)entries * 2u;
    if (palette_bytes > length) {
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
        size_t stride = palette_bytes + raw_data_bytes(&fmt, pixels);
        size_t frame_start = (size_t)selected * stride;
        if (frame_start >= length) {
            /* A frame past the end of a truncated file is not a crash. */
            return true;
        }
        if (palette_bytes > length - frame_start) {
            return true;
        }
        pos = frame_start + palette_bytes;
        span = length - pos;
    }

    if (pos >= length || span == 0u) {
        return true;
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
    const uint8_t *payload = v2_assets_data(e);
    return payload != NULL ? (const uint16_t *)(const void *)payload : NULL;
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
