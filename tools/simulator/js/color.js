/*
 * RGB565 colour helpers. The packing formula matches v2_display.h's V2_C565
 * macro so palette entries are byte-identical to the firmware's built-ins.
 */

/** Pack 8-bit RGB into RGB565. */
export function rgb565(r, g, b) {
  return (((r & 0xf8) << 8) | ((g & 0xfc) << 3) | ((b & 0xff) >>> 3)) >>> 0;
}

export function expand5(value) {
  return (value << 3) | (value >> 2);
}

export function expand6(value) {
  return (value << 2) | (value >> 4);
}

/** Expand an RGB565 value to 8-bit RGB with bit replication. */
export function rgb565ToRgb(value) {
  const v = value & 0xffff;
  return [
    expand5((v >>> 11) & 0x1f),
    expand6((v >>> 5) & 0x3f),
    expand5(v & 0x1f),
  ];
}
