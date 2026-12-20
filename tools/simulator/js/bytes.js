/*
 * Little-endian byte helpers and the IEEE 802.3 CRC32 used by the asset
 * container. Shared by format.js and theme-format.js.
 */

export const CRC_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let i = 0; i < 256; i++) {
    let c = i;
    for (let bit = 0; bit < 8; bit++) {
      c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    }
    table[i] = c >>> 0;
  }
  return table;
})();

export function toBytes(input) {
  if (input instanceof Uint8Array) return input;
  if (ArrayBuffer.isView(input)) {
    return new Uint8Array(input.buffer, input.byteOffset, input.byteLength);
  }
  if (input instanceof ArrayBuffer) return new Uint8Array(input);
  throw new TypeError('expected a Uint8Array, typed array or ArrayBuffer');
}

export function crcUpdate(register, bytes) {
  let c = register >>> 0;
  for (let i = 0; i < bytes.length; i++) {
    c = (c >>> 8) ^ CRC_TABLE[(c ^ bytes[i]) & 0xff];
  }
  return c >>> 0;
}

export function crcFinish(register) {
  return (register ^ 0xffffffff) >>> 0;
}

/** Standard IEEE 802.3 CRC32. Known answer: crc32("123456789") = 0xCBF43926. */
export function crc32(bytes) {
  return crcFinish(crcUpdate(0xffffffff, toBytes(bytes)));
}

export function readU16(bytes, offset) {
  return bytes[offset] | (bytes[offset + 1] << 8);
}

export function readU32(bytes, offset) {
  return (
    (bytes[offset] |
      (bytes[offset + 1] << 8) |
      (bytes[offset + 2] << 16) |
      (bytes[offset + 3] << 24)) >>>
    0
  );
}

export function writeU16(bytes, offset, value) {
  bytes[offset] = value & 0xff;
  bytes[offset + 1] = (value >>> 8) & 0xff;
}

export function writeU32(bytes, offset, value) {
  bytes[offset] = value & 0xff;
  bytes[offset + 1] = (value >>> 8) & 0xff;
  bytes[offset + 2] = (value >>> 16) & 0xff;
  bytes[offset + 3] = (value >>> 24) & 0xff;
}

export function u8(value, name) {
  if (!Number.isInteger(value) || value < 0 || value > 0xff) {
    throw new RangeError(`${name} must be an integer in 0..255`);
  }
  return value;
}

export function u16(value, name) {
  if (!Number.isInteger(value) || value < 0 || value > 0xffff) {
    throw new RangeError(`${name} must be an integer in 0..65535`);
  }
  return value;
}

export function align4(value) {
  return (value + 3) & ~3;
}

/** Copy a byte array into a fixed-width field, padding with `fallback`. */
export function fillBytes(out, offset, length, values, fallback) {
  if (values == null) {
    out.fill(fallback & 0xff, offset, offset + length);
    return;
  }
  if (values.length > length) {
    throw new RangeError(`array is longer than its ${length}-byte field`);
  }
  out.fill(fallback & 0xff, offset, offset + length);
  for (let i = 0; i < values.length; i++) {
    out[offset + i] = u8(values[i], 'theme array entry');
  }
}
