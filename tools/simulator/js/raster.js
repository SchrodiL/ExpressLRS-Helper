/*
 * Browser-side mirror of the firmware framebuffer primitives.
 *
 * The pixel format is RGB565, matching main/v2/v2_display.c. Glyph tables are
 * column-major and LSB-first: byte `col` of a glyph holds bit `row` for the
 * pixel at (col, row). This is the opposite of the font-atlas format.
 */

import { rgb565, rgb565ToRgb } from './color.js';

export const CHAR_W = 5;
export const CHAR_H = 7;
export const CHAR_ADVANCE = 6;

// Copied verbatim from main/v2/v2_font_5x7.h so the editor has one source of
// truth for the built-in font.
export const FONT_DIGITS = [
  [0x3e, 0x51, 0x49, 0x45, 0x3e], [0x00, 0x42, 0x7f, 0x40, 0x00],
  [0x62, 0x51, 0x49, 0x49, 0x46], [0x22, 0x49, 0x49, 0x49, 0x36],
  [0x18, 0x14, 0x12, 0x7f, 0x10], [0x2f, 0x49, 0x49, 0x49, 0x31],
  [0x3e, 0x49, 0x49, 0x49, 0x32], [0x01, 0x71, 0x09, 0x05, 0x03],
  [0x36, 0x49, 0x49, 0x49, 0x36], [0x26, 0x49, 0x49, 0x49, 0x3e],
];

export const FONT_UPPER = [
  [0x7e, 0x11, 0x11, 0x11, 0x7e], [0x7f, 0x49, 0x49, 0x49, 0x36],
  [0x3e, 0x41, 0x41, 0x41, 0x22], [0x7f, 0x41, 0x41, 0x22, 0x1c],
  [0x7f, 0x49, 0x49, 0x49, 0x41], [0x7f, 0x09, 0x09, 0x09, 0x01],
  [0x3e, 0x41, 0x49, 0x49, 0x7a], [0x7f, 0x08, 0x08, 0x08, 0x7f],
  [0x00, 0x41, 0x7f, 0x41, 0x00], [0x20, 0x40, 0x41, 0x3f, 0x01],
  [0x7f, 0x08, 0x14, 0x22, 0x41], [0x7f, 0x40, 0x40, 0x40, 0x40],
  [0x7f, 0x02, 0x0c, 0x02, 0x7f], [0x7f, 0x04, 0x08, 0x10, 0x7f],
  [0x3e, 0x41, 0x41, 0x41, 0x3e], [0x7f, 0x09, 0x09, 0x09, 0x06],
  [0x3e, 0x41, 0x51, 0x21, 0x5e], [0x7f, 0x09, 0x19, 0x29, 0x46],
  [0x46, 0x49, 0x49, 0x49, 0x31], [0x01, 0x01, 0x7f, 0x01, 0x01],
  [0x3f, 0x40, 0x40, 0x40, 0x3f], [0x1f, 0x20, 0x40, 0x20, 0x1f],
  [0x7f, 0x20, 0x18, 0x20, 0x7f], [0x63, 0x14, 0x08, 0x14, 0x63],
  [0x03, 0x04, 0x78, 0x04, 0x03], [0x61, 0x51, 0x49, 0x45, 0x43],
];

export const FONT_LOWER = [
  [0x20, 0x54, 0x54, 0x54, 0x78], [0x7f, 0x48, 0x44, 0x44, 0x38],
  [0x38, 0x44, 0x44, 0x44, 0x20], [0x38, 0x44, 0x44, 0x48, 0x7f],
  [0x38, 0x54, 0x54, 0x54, 0x18], [0x08, 0x7e, 0x09, 0x01, 0x02],
  [0x0c, 0x52, 0x52, 0x52, 0x3e], [0x7f, 0x08, 0x04, 0x04, 0x78],
  [0x00, 0x44, 0x7d, 0x40, 0x00], [0x20, 0x40, 0x40, 0x3d, 0x00],
  [0x7f, 0x10, 0x28, 0x44, 0x00], [0x00, 0x41, 0x7f, 0x40, 0x00],
  [0x7c, 0x04, 0x18, 0x04, 0x78], [0x7c, 0x08, 0x04, 0x04, 0x78],
  [0x38, 0x44, 0x44, 0x44, 0x38], [0xfc, 0x18, 0x24, 0x24, 0x18],
  [0x18, 0x24, 0x24, 0x18, 0xfc], [0x7c, 0x08, 0x04, 0x04, 0x08],
  [0x48, 0x54, 0x54, 0x54, 0x20], [0x04, 0x3f, 0x44, 0x40, 0x20],
  [0x3c, 0x40, 0x40, 0x20, 0x7c], [0x1c, 0x20, 0x40, 0x20, 0x1c],
  [0x3c, 0x40, 0x30, 0x40, 0x3c], [0x44, 0x28, 0x10, 0x28, 0x44],
  [0x4c, 0x90, 0x90, 0x90, 0x7c], [0x44, 0x64, 0x54, 0x4c, 0x44],
];

export const FONT_BLANK = [0, 0, 0, 0, 0];

const FONT_SYMBOLS = {
  ' ': FONT_BLANK,
  '.': [0x00, 0x60, 0x60, 0x00, 0x00],
  '-': [0x08, 0x08, 0x08, 0x08, 0x08],
  ':': [0x00, 0x36, 0x36, 0x00, 0x00],
  '%': [0x62, 0x64, 0x08, 0x13, 0x23],
  '/': [0x20, 0x10, 0x08, 0x04, 0x02],
  '+': [0x08, 0x08, 0x3e, 0x08, 0x08],
  '<': [0x08, 0x14, 0x22, 0x41, 0x00],
  '>': [0x00, 0x41, 0x22, 0x14, 0x08],
  '_': [0x40, 0x40, 0x40, 0x40, 0x40],
  '|': [0x00, 0x00, 0x7f, 0x00, 0x00],
  '!': [0x00, 0x00, 0x5f, 0x00, 0x00],
  '?': [0x02, 0x01, 0x51, 0x09, 0x06],
  '^': [0x04, 0x02, 0x01, 0x02, 0x04],
};

export const FONT_SYMBOLS_MAP = Object.freeze(FONT_SYMBOLS);

/** Built-in glyph lookup, matching glyph_for_char() in v2_font_5x7.h. */
export function glyphForChar(c) {
  if (c >= '0' && c <= '9') return FONT_DIGITS[c.charCodeAt(0) - 48];
  if (c >= 'A' && c <= 'Z') return FONT_UPPER[c.charCodeAt(0) - 65];
  if (c >= 'a' && c <= 'z') return FONT_LOWER[c.charCodeAt(0) - 97];
  return FONT_SYMBOLS[c] ?? FONT_BLANK;
}

// Built-in palette, byte-identical to the V2_* macros in v2_display.h.
export const BG = rgb565(0, 0, 0);
export const PANEL = rgb565(12, 12, 16);
export const G1 = rgb565(26, 26, 32);
export const G2 = rgb565(60, 60, 70);
export const G3 = rgb565(128, 128, 140);
export const G4 = rgb565(76, 76, 88);
export const WHITE = rgb565(238, 238, 242);
export const ORANGE = rgb565(255, 96, 28);
export const RED = rgb565(255, 36, 48);
export const GREEN = rgb565(80, 220, 120);

export const COLORS = Object.freeze({
  bg: BG, panel: PANEL, g1: G1, g2: G2, g3: G3, g4: G4,
  white: WHITE, orange: ORANGE, red: RED, green: GREEN,
});

const FIT_MODES = new Set(['cover', 'contain', 'stretch']);

function normalizeFit(fit) {
  return FIT_MODES.has(fit) ? fit : 'cover';
}

function clampDim(dim) {
  const value = Number(dim);
  if (!Number.isFinite(value)) return 0;
  return Math.max(0, Math.min(255, Math.trunc(value)));
}

/**
 * Darken an RGB565 colour towards black. Dim runs 0 (unchanged) to 255 (black).
 * The arithmetic mirrors v2_image.c's dim_color(): each 5/6/5 component is
 * floor-scaled independently, so the editor matches the firmware exactly.
 */
function dim565(color, dim) {
  const amount = clampDim(dim);
  if (amount === 0) return color & 0xffff;
  const v = color & 0xffff;
  const scale = 255 - amount;
  const r = Math.floor((((v >>> 11) & 0x1f) * scale) / 255);
  const g = Math.floor((((v >>> 5) & 0x3f) * scale) / 255);
  const b = Math.floor(((v & 0x1f) * scale) / 255);
  return ((r << 11) | (g << 5) | b) & 0xffff;
}

/*
 * Geometry for a fit mode. `cover` and `contain` preserve the source aspect and
 * centre the result; `stretch` fills the destination exactly. Rounded integer
 * sizes keep the nearest-neighbour mapping independent of the host's float
 * rounding. Negative offsets are expected for cover.
 */
function fitRect(srcW, srcH, dstW, dstH, fit) {
  if (fit === 'stretch') {
    return { x: 0, y: 0, w: dstW, h: dstH };
  }
  const scale = fit === 'cover'
    ? Math.max(dstW / srcW, dstH / srcH)
    : Math.min(dstW / srcW, dstH / srcH);
  const w = Math.max(1, Math.round(srcW * scale));
  const h = Math.max(1, Math.round(srcH * scale));
  return {
    x: Math.trunc((dstW - w) / 2),
    y: Math.trunc((dstH - h) / 2),
    w,
    h,
  };
}

function textAdvance(scale) {
  return scale === 1 ? 2 * CHAR_ADVANCE : CHAR_ADVANCE * scale;
}

function textPixelW(scale) {
  return scale === 1 ? 2 : scale;
}

function textPixelH(scale) {
  return scale === 1 ? 1 : scale;
}

/**
 * Create a 240x135 RGB565 raster with the firmware's display primitives.
 *
 * `pixels` is the raw Uint16Array, exposed so parity tests can compare values
 * directly. `flush()` returns ImageData (or an ImageData-like object when the
 * global is unavailable, as in Node) for the editor canvas.
 */
export function createRaster(width = 240, height = 135) {
  const w = Math.max(1, Math.trunc(width));
  const h = Math.max(1, Math.trunc(height));
  const pixels = new Uint16Array(w * h);

  function putPixel(x, y, color) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    pixels[y * w + x] = color & 0xffff;
  }

  function fill(x, y, fw, fh, color) {
    if (fw <= 0 || fh <= 0) return;
    const x0 = x < 0 ? 0 : x;
    const y0 = y < 0 ? 0 : y;
    const x1 = Math.min(w, x + fw);
    const y1 = Math.min(h, y + fh);
    const value = color & 0xffff;
    for (let yy = y0; yy < y1; yy++) {
      const row = yy * w;
      for (let xx = x0; xx < x1; xx++) pixels[row + xx] = value;
    }
  }

  function hline(x, y, lineW, color) {
    fill(x, y, lineW, 1, color);
  }

  function vline(x, y, lineH, color) {
    fill(x, y, 1, lineH, color);
  }

  function rect(x, y, rw, rh, color) {
    if (rw <= 0 || rh <= 0) return;
    hline(x, y, rw, color);
    hline(x, y + rh - 1, rw, color);
    vline(x, y, rh, color);
    vline(x + rw - 1, y, rh, color);
  }

  function dashedHline(x, y, dw, dash, gap, color) {
    if (dash <= 0 || gap < 0) return;
    for (let i = 0; i < dw; i += dash + gap) {
      const len = Math.min(dash, dw - i);
      fill(x + i, y, len, 1, color);
    }
  }

  function textWidth(str, scale) {
    if (str == null) return 0;
    const n = str.length;
    if (n <= 0) return 0;
    const adv = textAdvance(scale);
    const last = scale === 1 ? 2 : scale;
    return n * adv - last;
  }

  function text(x, y, str, scale, color) {
    if (str == null || scale <= 0) return;
    const pw = textPixelW(scale);
    const ph = textPixelH(scale);
    let px = x;
    for (const c of str) {
      const glyph = glyphForChar(c);
      for (let col = 0; col < CHAR_W; col++) {
        const bits = glyph[col];
        for (let row = 0; row < CHAR_H; row++) {
          if ((bits & (1 << row)) === 0) continue;
          fill(px + col * pw, y + row * ph, pw, ph, color);
        }
      }
      px += textAdvance(scale);
      if (px >= w) break;
    }
  }

  function textRight(xRight, y, str, scale, color) {
    text(xRight - textWidth(str, scale), y, str, scale, color);
  }

  function textCenter(y, str, scale, color) {
    text(Math.trunc((w - textWidth(str, scale)) / 2), y, str, scale, color);
  }

  function textClip(x, y, maxX, str, scale, color) {
    if (str == null || scale <= 0) return;
    const maxChars = Math.trunc((maxX - x) / textAdvance(scale));
    if (maxChars <= 0) return;
    let out = str;
    if (str.length > maxChars) {
      out = maxChars > 3
        ? `${str.slice(0, maxChars - 3)}...`
        : str.slice(0, maxChars);
    }
    text(x, y, out, scale, color);
  }

  function segBar(x, y, barW, barH, segs, filled, on, off) {
    if (segs <= 0 || barW <= 0) return;
    let step = Math.trunc(barW / segs);
    if (step < 3) step = 3;
    let segW = step - 2;
    if (segW < 1) segW = 1;
    for (let i = 0; i < segs; i++) {
      fill(x + i * step, y, segW, barH, i < filled ? on : off);
    }
  }

  function line(x0, y0, x1, y1, color) {
    let ax = x0;
    let ay = y0;
    const dx = Math.abs(x1 - x0);
    const dy = -Math.abs(y1 - y0);
    const sx = x0 < x1 ? 1 : -1;
    const sy = y0 < y1 ? 1 : -1;
    let err = dx + dy;
    for (;;) {
      putPixel(ax, ay, color);
      if (ax === x1 && ay === y1) break;
      const e2 = 2 * err;
      if (e2 >= dy) {
        err += dy;
        ax += sx;
      }
      if (e2 <= dx) {
        err += dx;
        ay += sy;
      }
    }
  }

  function graph(x, y, gw, gh, hist, lo, hi, zeroIsGap, color) {
    if (!hist || hist.length < 2 || gw <= 0 || gh <= 0) return;
    const n = hist.length;
    let prevX = -1;
    let prevY = 0;
    for (let i = 0; i < n; i++) {
      const v = hist[i];
      const px = x + Math.trunc((i * (gw - 1)) / (n - 1));
      if (zeroIsGap && v === 0) {
        prevX = -1;
        continue;
      }
      let py = y + Math.trunc(((v - lo) * (gh - 1)) / (hi - lo));
      if (py < y) py = y;
      if (py >= y + gh) py = y + gh - 1;
      if (prevX >= 0) line(prevX, prevY, px, py, color);
      prevX = px;
      prevY = py;
    }
  }

  function flush() {
    let image;
    if (typeof globalThis.ImageData === 'function') {
      image = new globalThis.ImageData(w, h);
    } else {
      image = { width: w, height: h, data: new Uint8ClampedArray(w * h * 4) };
    }
    const data = image.data;
    for (let i = 0; i < pixels.length; i++) {
      const [r, g, b] = rgb565ToRgb(pixels[i]);
      const o = i * 4;
      data[o] = r;
      data[o + 1] = g;
      data[o + 2] = b;
      data[o + 3] = 255;
    }
    return image;
  }

  /**
   * Copy RGB565 pixels into the framebuffer.
   *
   * `fit` is cover (default, fills and centre-crops), contain (fits inside and
   * leaves the rest of the framebuffer untouched) or stretch (exact fill).
   * Sampling is nearest-neighbour with no smoothing. `dim` optionally darkens
   * the copied pixels by 0..255. Only pixels inside the drawn rectangle are
   * written; the caller keeps responsibility for clearing beforehand.
   */
  function blit565(srcPixels, srcW, srcH, options = {}) {
    const sw = Math.max(0, Math.trunc(srcW));
    const sh = Math.max(0, Math.trunc(srcH));
    if (sw === 0 || sh === 0) return;

    const src = srcPixels instanceof Uint16Array
      ? srcPixels
      : Uint16Array.from(srcPixels ?? []);
    if (src.length < sw * sh) throw new RangeError('blit source is smaller than its dimensions');

    const fit = normalizeFit(options.fit);
    const dim = clampDim(options.dim);
    const rect = fitRect(sw, sh, w, h, fit);

    const x0 = Math.max(0, rect.x);
    const y0 = Math.max(0, rect.y);
    const x1 = Math.min(w, rect.x + rect.w);
    const y1 = Math.min(h, rect.y + rect.h);

    for (let y = y0; y < y1; y++) {
      const sy = Math.min(sh - 1, Math.floor(((y - rect.y) * sh) / rect.h));
      const srcRow = sy * sw;
      const dstRow = y * w;
      for (let x = x0; x < x1; x++) {
        const sx = Math.min(sw - 1, Math.floor(((x - rect.x) * sw) / rect.w));
        const color = src[srcRow + sx] & 0xffff;
        pixels[dstRow + x] = dim === 0 ? color : dim565(color, dim);
      }
    }
  }

  /**
   * Convert RGBA ImageData to RGB565 and blit it. Extra alpha bytes are
   * ignored: the framebuffer is opaque and the firmware paints backgrounds
   * without blending.
   */
  function blitRGBA(imageData, options = {}) {
    if (!imageData || !imageData.data) throw new TypeError('imageData is required');
    const sw = Math.max(0, imageData.width | 0);
    const sh = Math.max(0, imageData.height | 0);
    if (sw === 0 || sh === 0) return;

    const data = imageData.data;
    const pixels16 = new Uint16Array(sw * sh);
    for (let i = 0; i < pixels16.length; i++) {
      const o = i * 4;
      pixels16[i] = rgb565(data[o], data[o + 1], data[o + 2]);
    }
    blit565(pixels16, sw, sh, options);
  }

  return {
    width: w,
    height: h,
    pixels,
    clear(color = 0) { pixels.fill(color & 0xffff); },
    pixel: putPixel,
    fill,
    rect,
    hline,
    vline,
    dashedHline,
    text,
    textRight,
    textCenter,
    textWidth,
    textClip,
    segBar,
    graph,
    blit565,
    blitRGBA,
    flush,
  };
}
