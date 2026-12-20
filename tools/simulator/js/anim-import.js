// Animation frame import: quantise a sequence of 240x135 frames against ONE
// shared palette and emit a PAL8_RLE ASSET_ANIM entry.
//
// Firmware contract (main/v2/v2_image.c): every RLE frame, including frame 0,
// carries a 4-byte little-endian length prefix, and an entry's `flags` holds
// the real palette size (0 would mean "nominal 256", which we never want).
import { ASSET_FORMAT, ASSET_TYPE } from './format.js';
import { medianCut, quantize } from './palette.js';
import { rleEncode } from './rle.js';
import { PANEL_H, PANEL_W } from './theme.js';

export const MAX_ANIM_FRAMES = 64;

function writeU16(out, offset, value) {
    out[offset] = value & 0xff;
    out[offset + 1] = (value >> 8) & 0xff;
}

function writeU32(out, offset, value) {
    out[offset] = value & 0xff;
    out[offset + 1] = (value >>> 8) & 0xff;
    out[offset + 2] = (value >>> 16) & 0xff;
    out[offset + 3] = (value >>> 24) & 0xff;
}

function assertFrame(frame, index) {
    if (!frame || !frame.data) {
        throw new Error(`frame ${index} has no pixel data`);
    }
    if (frame.width !== PANEL_W || frame.height !== PANEL_H) {
        throw new Error(
            `frame ${index} is ${frame.width}x${frame.height}, expected ${PANEL_W}x${PANEL_H}`);
    }
    const need = PANEL_W * PANEL_H * 4;
    if (frame.data.length < need) {
        throw new Error(`frame ${index} is shorter than ${PANEL_W}x${PANEL_H} RGBA`);
    }
}

/**
 * Build a histogram source that spans every frame so the palette is shared.
 * medianCut only reads .data, so stacking the frames vertically is enough.
 */
function stackFrames(frames) {
    const per = PANEL_W * PANEL_H * 4;
    const out = new Uint8ClampedArray(per * frames.length);
    frames.forEach((frame, i) => out.set(frame.data.subarray(0, per), i * per));
    return { width: PANEL_W, height: PANEL_H * frames.length, data: out };
}

/**
 * Quantise frames against one palette and pack them as an animation entry.
 *
 * @param {ImageData[]} frames  240x135 RGBA frames
 * @param {number} fpsX10       frames per second times 10 (e.g. 100 = 10 fps)
 * @param {string} [name]       16-byte ASCII name for the container
 */
export function framesToAnimEntry(frames, fpsX10, name = 'anim') {
    if (!Array.isArray(frames) || frames.length === 0) {
        throw new Error('an animation needs at least one frame');
    }
    if (frames.length > MAX_ANIM_FRAMES) {
        throw new Error(`at most ${MAX_ANIM_FRAMES} frames are supported`);
    }
    const rate = Math.trunc(Number(fpsX10));
    if (!Number.isFinite(rate) || rate <= 0 || rate > 0xffff) {
        throw new Error('fpsX10 must be 1..65535');
    }
    frames.forEach(assertFrame);

    const palette = medianCut(stackFrames(frames), 256);
    const paletteBytes = palette.length * 2;

    const streams = frames.map((frame) => {
        const indices = quantize(frame, palette, { dither: false });
        const rle = rleEncode(indices);
        const block = new Uint8Array(4 + rle.length);
        writeU32(block, 0, rle.length);
        block.set(rle, 4);
        return block;
    });

    const total = paletteBytes + streams.reduce((n, b) => n + b.length, 0);
    const data = new Uint8Array(total);

    for (let i = 0; i < palette.length; i++) {
        writeU16(data, i * 2, palette[i]);
    }
    let at = paletteBytes;
    for (const block of streams) {
        data.set(block, at);
        at += block.length;
    }

    return {
        type: ASSET_TYPE.ANIM,
        format: ASSET_FORMAT.PAL8_RLE,
        flags: palette.length,
        width: PANEL_W,
        height: PANEL_H,
        frameCount: frames.length,
        fpsX10: rate,
        name,
        data,
        palette,
    };
}

/**
 * Walk the packed animation the same way main/v2/v2_image.c does: palette first,
 * then one [u32 len][stream] block per frame starting at frame 0.
 * Exposed for tests and for the preview.
 */
export function animFrameStreams(entry) {
    const count = entry.flags === 0 ? 256 : entry.flags;
    const paletteBytes = count * 2;
    const frames = [];
    let at = paletteBytes;
    for (let i = 0; i < entry.frameCount; i++) {
        if (at + 4 > entry.data.length) break;
        const len = entry.data[at] | (entry.data[at + 1] << 8) |
                    (entry.data[at + 2] << 16) | (entry.data[at + 3] << 24);
        at += 4;
        const end = Math.min(at + len, entry.data.length);
        frames.push(entry.data.subarray(at, end));
        at = end;
    }
    return frames;
}

/** Palette of a packed animation entry as RGB565 values. */
export function animPalette(entry) {
    const count = entry.flags === 0 ? 256 : entry.flags;
    const out = new Uint16Array(count);
    for (let i = 0; i < count; i++) {
        out[i] = entry.data[i * 2] | (entry.data[i * 2 + 1] << 8);
    }
    return out;
}

/**
 * Decode one frame of a packed animation straight to RGB565 using its palette,
 * so the preview can blit it through raster.blit565() exactly like a static
 * background. Mirrors v2_image.c: RLE [count][value], index clamped to the
 * palette size.
 */
export function animFrameRgb565(entry, frameIndex) {
    const palette = animPalette(entry);
    const streams = animFrameStreams(entry);
    const count = streams.length;
    const out = new Uint16Array(PANEL_W * PANEL_H);
    if (count === 0) return out;

    const index = Math.max(0, Math.min(count - 1, Math.trunc(frameIndex) || 0));
    const stream = streams[index];
    const pixels = PANEL_W * PANEL_H;
    const last = palette.length - 1;

    let at = 0;
    let p = 0;
    while (at + 1 < stream.length && p < pixels) {
        const run = stream[at];
        const value = stream[at + 1];
        at += 2;
        if (run === 0) break;
        const color = palette[value > last ? last : value];
        const end = Math.min(pixels, p + run);
        while (p < end) out[p++] = color;
    }
    return out;
}