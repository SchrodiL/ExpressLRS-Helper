/*
 * Theme payload serialiser. Layout mirrors v2_theme_cfg_t in main/v2/v2_theme.h.
 *
 * v1 is 90 bytes: the struct only. v2 appends one ui_style byte at offset 90, so
 * the whole v1 prefix stays byte-identical and an old firmware rejects a v2
 * payload on its version byte instead of misreading it.
 */

import { fillBytes, readU16, toBytes, u8, u16, writeU16 } from './bytes.js';

export const THEME_BYTES_V1 = 90;
export const THEME_BYTES_V2 = 91;
/** What the editor writes by default: v2, so the style byte is present. */
export const THEME_BYTES = THEME_BYTES_V2;

export const UI_STYLE = Object.freeze({
  classic: 0,
  elrs: 1,
});

const COLOR_KEYS = ['bg', 'panel', 'accent', 'alert', 'text', 'textDim'];

/**
 * Serialise a theme payload (v2 by default, 91 bytes).
 *
 * cfg fields: version, pageCount, quickRows, fontIndex, pageOrder[16],
 * sceneBg[25], sceneDim[25], quickRowOrder[8], colors {bg, panel, accent, alert,
 * text, textDim}, and uiStyle (0 classic, 1 elrs).
 *
 * Pass version 1 to emit the legacy 90-byte payload; uiStyle is then ignored,
 * because v1 has no byte for it.
 */
export function packTheme(cfg = {}) {
  const version = u8(cfg.version ?? 2, 'theme.version');
  if (version !== 1 && version !== 2) {
    throw new RangeError(`theme.version must be 1 or 2 (got ${version})`);
  }
  const withStyle = version === 2;
  const out = new Uint8Array(withStyle ? THEME_BYTES_V2 : THEME_BYTES_V1);
  out[0] = version;
  out[1] = u8(cfg.pageCount ?? 0, 'theme.pageCount');
  out[2] = u8(cfg.quickRows ?? 0, 'theme.quickRows');
  out[3] = u8(cfg.fontIndex ?? 0xff, 'theme.fontIndex'); // 0xFF = built-in font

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

  if (withStyle) {
    const style = cfg.uiStyle ?? UI_STYLE.classic;
    if (style !== UI_STYLE.classic && style !== UI_STYLE.elrs) {
      throw new RangeError(`theme.uiStyle must be 0 or 1 (got ${style})`);
    }
    out[THEME_BYTES_V1] = style;
  }
  return out;
}

/** Parse a v1 (90-byte) or v2 (91-byte) theme payload. Throws when invalid. */
export function parseTheme(bytes) {
  const src = toBytes(bytes);
  if (src.length < THEME_BYTES_V1) throw new Error('theme payload too short');
  const version = src[0];
  if (version !== 1 && version !== 2) throw new Error(`unsupported theme version ${version}`);
  if (version === 2 && src.length < THEME_BYTES_V2) {
    throw new Error('v2 theme payload is missing its style byte');
  }

  const colors = {};
  COLOR_KEYS.forEach((key, index) => {
    colors[key] = readU16(src, 78 + index * 2);
  });

  let uiStyle = UI_STYLE.classic;
  if (version >= 2) {
    uiStyle = src[THEME_BYTES_V1];
    // The firmware rejects a payload with an unknown style outright (falling
    // back to its built-in defaults). The parser matches that: accepting it
    // here would let the editor treat a theme as valid that the device ignores.
    if (uiStyle !== UI_STYLE.classic && uiStyle !== UI_STYLE.elrs) {
      throw new RangeError(`unknown theme style ${uiStyle}`);
    }
  }

  return {
    version,
    pageCount: src[1],
    quickRows: src[2],
    fontIndex: src[3],
    pageOrder: Array.from(src.subarray(4, 20)),
    sceneBg: Array.from(src.subarray(20, 45)),
    sceneDim: Array.from(src.subarray(45, 70)),
    quickRowOrder: Array.from(src.subarray(70, 78)),
    colors,
    uiStyle,
  };
}
