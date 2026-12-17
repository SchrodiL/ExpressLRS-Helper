/*
 * Theme payload serialiser. Layout mirrors v2_theme_cfg_t in main/v2/v2_theme.h.
 *
 * v1 is 90 bytes: the struct only. v2 appends one ui_style byte at offset 90,
 * so the whole v1 prefix stays byte-identical. v3 appends two motion bytes at
 * offsets 91 and 92: animation speed (percent) and easing curve id. An old
 * firmware rejects a newer payload on its version byte instead of misreading
 * it, and this parser keeps accepting v1 and v2 with default motion.
 */

import { fillBytes, readU16, toBytes, u8, u16, writeU16 } from './bytes.js';

export const THEME_BYTES_V1 = 90;
export const THEME_BYTES_V2 = 91;
export const THEME_BYTES_V3 = 93;
/** What the editor writes by default: v3, with style and motion bytes. */
export const THEME_BYTES = THEME_BYTES_V3;

export const UI_STYLE = Object.freeze({
  classic: 0,
  elrs: 1,
});

export const ANIM_SPEED_MIN = 25;
export const ANIM_SPEED_MAX = 250;
export const ANIM_SPEED_DEFAULT = 100;

export const ANIM_CURVE = Object.freeze({
  standard: 0,
  linear: 1,
  easeIn: 2,
  easeOut: 3,
  easeInOut: 4,
});

const COLOR_KEYS = ['bg', 'panel', 'accent', 'alert', 'text', 'textDim'];
const VALID_CURVES = Object.values(ANIM_CURVE);

/**
 * Serialise a theme payload (v3 by default, 93 bytes).
 *
 * cfg fields: version, pageCount, quickRows, fontIndex, pageOrder[16],
 * sceneBg[25], sceneDim[25], quickRowOrder[8], colors {bg, panel, accent, alert,
 * text, textDim}, uiStyle (0 classic, 1 elrs), animSpeed (25..250), animCurve
 * (0..4).
 *
 * Pass version 1 to emit the legacy 90-byte payload or version 2 for the
 * 91-byte style payload; newer fields are then ignored because those versions
 * have no bytes for them.
 */
export function packTheme(cfg = {}) {
  const version = u8(cfg.version ?? 3, 'theme.version');
  if (version !== 1 && version !== 2 && version !== 3) {
    throw new RangeError(`theme.version must be 1, 2 or 3 (got ${version})`);
  }
  const withStyle = version >= 2;
  const withMotion = version >= 3;
  const length = withMotion ? THEME_BYTES_V3 : (withStyle ? THEME_BYTES_V2 : THEME_BYTES_V1);
  const out = new Uint8Array(length);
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
  if (withMotion) {
    const speed = cfg.animSpeed ?? ANIM_SPEED_DEFAULT;
    if (!Number.isInteger(speed) || speed < ANIM_SPEED_MIN || speed > ANIM_SPEED_MAX) {
      throw new RangeError(
        `theme.animSpeed must be ${ANIM_SPEED_MIN}..${ANIM_SPEED_MAX} (got ${speed})`);
    }
    const curve = cfg.animCurve ?? ANIM_CURVE.standard;
    if (!VALID_CURVES.includes(curve)) {
      throw new RangeError(`theme.animCurve must be 0..4 (got ${curve})`);
    }
    out[THEME_BYTES_V2] = speed;
    out[THEME_BYTES_V2 + 1] = curve;
  }
  return out;
}

/** Parse a v1 (90-byte), v2 (91-byte) or v3 (93-byte) theme payload. Throws when invalid. */
export function parseTheme(bytes) {
  const src = toBytes(bytes);
  if (src.length < THEME_BYTES_V1) throw new Error('theme payload too short');
  const version = src[0];
  if (version !== 1 && version !== 2 && version !== 3) {
    throw new Error(`unsupported theme version ${version}`);
  }
  if (version >= 2 && src.length < THEME_BYTES_V2) {
    throw new Error(`v${version} theme payload is missing its style byte`);
  }
  if (version === 3 && src.length < THEME_BYTES_V3) {
    throw new Error('v3 theme payload is missing its motion bytes');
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

  let animSpeed = ANIM_SPEED_DEFAULT;
  let animCurve = ANIM_CURVE.standard;
  if (version >= 3) {
    animSpeed = src[THEME_BYTES_V2];
    animCurve = src[THEME_BYTES_V2 + 1];
    if (!VALID_CURVES.includes(animCurve)) {
      throw new RangeError(`unknown animation curve ${animCurve}`);
    }
    if (animSpeed < ANIM_SPEED_MIN || animSpeed > ANIM_SPEED_MAX) {
      throw new RangeError(
        `animation speed ${animSpeed} outside ${ANIM_SPEED_MIN}..${ANIM_SPEED_MAX}`);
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
    animSpeed,
    animCurve,
  };
}
