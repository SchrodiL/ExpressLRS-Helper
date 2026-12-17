/*
 * Binary asset container ("ELRA") packer and parser.
 *
 * This module is the browser-side mirror of main/v2/v2_assets.h. The wire
 * layout is little-endian and must stay byte compatible with the firmware:
 *
 *   header  28 bytes: magic u32 @0, version u16 @4, entry_count u16 @6,
 *                     total_len u32 @8, crc32 u32 @12, reserved u32[3] @16
 *   entry   40 bytes: type u8 @0, format u8 @1, flags u16 @2, offset u32 @4,
 *                     length u32 @8, width u16 @12, height u16 @14,
 *                     frame_count u16 @16, fps_x10 u16 @18, name char[16] @20,
 *                     reserved u32 @36
 *
 * CRC32 covers every byte except the four crc32 bytes: [0..12) + [16..total_len).
 * Payloads follow the entry table, each starting on a 4-byte boundary.
 */

import {
  align4,
  crcFinish,
  crcUpdate,
  readU16,
  readU32,
  toBytes,
  u8,
  u16,
  writeU16,
  writeU32,
} from './bytes.js';

export { crc32 } from './bytes.js';
export {
  THEME_BYTES,
  THEME_BYTES_V1,
  THEME_BYTES_V2,
  THEME_BYTES_V3,
  UI_STYLE,
  packTheme,
  parseTheme,
} from './theme-format.js';

export const MAGIC = 0x41524c45; // "ELRA"
export const VERSION = 1;

export const ASSET_TYPE = Object.freeze({
  THEME: 0,
  FONT: 1,
  IMAGE: 2,
  ANIM: 3,
});

export const ASSET_FORMAT = Object.freeze({
  RGB565: 0,
  PAL8: 1,
  PAL4: 2,
  PAL8_RLE: 3,
  PAL4_RLE: 4,
});

export const HEADER_BYTES = 28;
export const ENTRY_BYTES = 40;

/**
 * Pack entries into one ELRA container.
 *
 * Each entry is {type, format, flags, width, height, frameCount, fpsX10, name,
 * data}. Missing scalar fields default to 0; `data` defaults to empty. Payloads
 * are written in entry order, each starting at a 4-byte boundary.
 */
export function packContainer(entries = []) {
  if (!Array.isArray(entries)) throw new TypeError('entries must be an array');
  if (entries.length > 0xffff) throw new RangeError('too many entries');

  const tableEnd = HEADER_BYTES + entries.length * ENTRY_BYTES;
  const offsets = [];
  let totalLen = align4(tableEnd);
  for (const entry of entries) {
    const data = toBytes(entry.data ?? new Uint8Array(0));
    offsets.push(totalLen);
    totalLen = align4(totalLen + data.length);
  }

  const out = new Uint8Array(totalLen);
  writeU32(out, 0, MAGIC);
  writeU16(out, 4, VERSION);
  writeU16(out, 6, entries.length);
  writeU32(out, 8, totalLen);
  // crc32 @12 stays zero until the rest of the blob is final.
  // reserved @16..28 stays zero.

  entries.forEach((entry, index) => {
    const base = HEADER_BYTES + index * ENTRY_BYTES;
    const data = toBytes(entry.data ?? new Uint8Array(0));
    const name = entry.name ?? '';

    out[base] = u8(entry.type ?? 0, 'entry.type');
    out[base + 1] = u8(entry.format ?? 0, 'entry.format');
    writeU16(out, base + 2, u16(entry.flags ?? 0, 'entry.flags'));
    writeU32(out, base + 4, offsets[index]);
    writeU32(out, base + 8, data.length);
    writeU16(out, base + 12, u16(entry.width ?? 0, 'entry.width'));
    writeU16(out, base + 14, u16(entry.height ?? 0, 'entry.height'));
    writeU16(out, base + 16, u16(entry.frameCount ?? 0, 'entry.frameCount'));
    writeU16(out, base + 18, u16(entry.fpsX10 ?? 0, 'entry.fpsX10'));
    for (let i = 0; i < 16 && i < name.length; i++) {
      out[base + 20 + i] = name.charCodeAt(i) & 0xff;
    }
    // reserved @base+36 stays zero.
    out.set(data, offsets[index]);
  });

  let register = crcUpdate(0xffffffff, out.subarray(0, 12));
  register = crcUpdate(register, out.subarray(16, totalLen));
  writeU32(out, 12, crcFinish(register));
  return out;
}

/**
 * Parse and validate an ELRA container. Throws on bad magic, version, length
 * or CRC. Entry payloads are returned as copies, not views into `bytes`.
 */
export function parseContainer(bytes) {
  const src = toBytes(bytes);
  if (src.length < HEADER_BYTES) throw new Error('container too short');

  const magic = readU32(src, 0);
  if (magic !== MAGIC) throw new Error('bad container magic');

  const version = readU16(src, 4);
  if (version !== VERSION) throw new Error('bad container version');

  const entryCount = readU16(src, 6);
  const totalLen = readU32(src, 8);
  if (totalLen < HEADER_BYTES || totalLen > src.length) {
    throw new Error('container total_len is outside the buffer');
  }

  const tableEnd = HEADER_BYTES + entryCount * ENTRY_BYTES;
  if (tableEnd > totalLen) {
    throw new Error('container entry table exceeds total_len');
  }

  let register = crcUpdate(0xffffffff, src.subarray(0, 12));
  register = crcUpdate(register, src.subarray(16, totalLen));
  const actual = crcFinish(register);
  const stored = readU32(src, 12);
  if (actual !== stored) {
    throw new Error(`container crc mismatch: stored ${stored}, computed ${actual}`);
  }

  const entries = [];
  for (let index = 0; index < entryCount; index++) {
    const base = HEADER_BYTES + index * ENTRY_BYTES;
    const offset = readU32(src, base + 4);
    const length = readU32(src, base + 8);
    if (offset > totalLen || length > totalLen - offset) {
      throw new Error(`container entry ${index} payload is outside total_len`);
    }

    const nameBytes = src.subarray(base + 20, base + 36);
    let name = '';
    for (let i = 0; i < nameBytes.length && nameBytes[i] !== 0; i++) {
      name += String.fromCharCode(nameBytes[i]);
    }

    entries.push({
      type: src[base],
      format: src[base + 1],
      flags: readU16(src, base + 2),
      offset,
      length,
      width: readU16(src, base + 12),
      height: readU16(src, base + 14),
      frameCount: readU16(src, base + 16),
      fpsX10: readU16(src, base + 18),
      name,
      reserved: readU32(src, base + 36),
      data: src.slice(offset, offset + length),
    });
  }

  return {
    header: {
      magic,
      version,
      entryCount,
      totalLen,
      crc32: stored,
      reserved: [readU32(src, 16), readU32(src, 20), readU32(src, 24)],
    },
    entries,
  };
}
