/*
 * 90-byte theme payload serialiser. Layout mirrors v2_theme_cfg_t in
 * main/v2/v2_theme.h; format.js re-exports these helpers as its public API.
 */

import { fillBytes, readU16, toBytes, u8, u16, writeU16 } from './bytes.js';

export const THEME_BYTES = 90;

const COLOR_KEYS = ['bg', 'panel', 'accent', 'alert', 'text', 'textDim'];

/**
 * Serialise the 90-byte theme struct.
 *
 * cfg fields: version, pageCount, quickRows, pageOrder[16], sceneBg[25],
 * sceneDim[25], quickRowOrder[8] and colors {bg, panel, accent, alert, text,
 * textDim}. Omitted arrays get identity/NO_BG/zero defaults; colours default
 * to 0 so callers must supply the palette they intend.
 */
export function packTheme(cfg = {}) {
  const out = new Uint8Array(THEME_BYTES);
  out[0] = u8(cfg.version ?? 1, 'theme.version');
  out[1] = u8(cfg.pageCount ?? 0, 'theme.pageCount');
  out[2] = u8(cfg.quickRows ?? 0, 'theme.quickRows');
  out[3] = 0; // reserved, must be zero

  fillBytes(out, 4, 16, cfg.pageOrder, 0);
  if (cfg.pageOrder == null) {
    // Identity order is a useful starting point for a 16-page table.
    for (let i = 0; i < 16; i++) out[4 + i] = i;
  }
  fillBytes(out, 20, 25, cfg.sceneBg, 0xff);
  fillBytes(out, 45, 25, cfg.sceneDim, 0);
  fillBytes(out, 70, 8, cfg.quickRowOrder, 0xff);

  const colors = cfg.colors ?? cfg;
  COLOR_KEYS.forEach((key, index) => {
    writeU16(out, 78 + index * 2, u16(colors[key] ?? 0, `theme color ${key}`));
  });
  return out;
}

/** Parse a 90-byte (or longer) theme payload. Throws when invalid. */
export function parseTheme(bytes) {
  const src = toBytes(bytes);
  if (src.length < THEME_BYTES) throw new Error('theme payload too short');
  if (src[0] !== 1) throw new Error('theme version must be 1');
  if (src[3] !== 0) throw new Error('theme reserved byte must be 0');

  const colors = {};
  COLOR_KEYS.forEach((key, index) => {
    colors[key] = readU16(src, 78 + index * 2);
  });

  return {
    version: src[0],
    pageCount: src[1],
    quickRows: src[2],
    reserved: src[3],
    pageOrder: Array.from(src.subarray(4, 20)),
    sceneBg: Array.from(src.subarray(20, 45)),
    sceneDim: Array.from(src.subarray(45, 70)),
    quickRowOrder: Array.from(src.subarray(70, 78)),
    colors,
  };
}
