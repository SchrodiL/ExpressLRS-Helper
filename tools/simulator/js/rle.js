/*
 * RLE codec for palette indices. Mirrors the [count][value] expansion in
 * main/v2/v2_image.c: count 0 ends the stream early and a short stream leaves
 * the destination tail untouched.
 */

/**
 * Encode indices as [count][value] pairs. Runs longer than 255 are emitted as
 * multiple pairs; a zero-length input produces a zero-length stream.
 */
export function rleEncode(indices) {
  const source =
    indices instanceof Uint8Array ? indices : Uint8Array.from(indices ?? []);
  if (source.length === 0) return new Uint8Array(0);

  // Worst case is one pair per pixel.
  const out = new Uint8Array(source.length * 2);
  let written = 0;
  let i = 0;
  while (i < source.length) {
    const value = source[i];
    let run = 1;
    while (run < 255 && i + run < source.length && source[i + run] === value) {
      run++;
    }
    out[written++] = run;
    out[written++] = value;
    i += run;
  }
  return out.slice(0, written);
}

/**
 * Decode an RLE stream, mirroring v2_image.c's decode_rle. Unfilled tail
 * pixels stay zero.
 */
export function rleDecode(bytes, pixelCount) {
  const source =
    bytes instanceof Uint8Array ? bytes : Uint8Array.from(bytes ?? []);
  const pixels = Math.max(0, pixelCount | 0);
  const out = new Uint8Array(pixels);
  let written = 0;

  for (let i = 0; i + 1 < source.length && written < pixels; i += 2) {
    const count = source[i];
    const value = source[i + 1];
    if (count === 0) break;
    const end = Math.min(pixels, written + count);
    out.fill(value, written, end);
    written = end;
  }
  return out;
}
