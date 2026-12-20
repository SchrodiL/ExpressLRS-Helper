import test from 'node:test';
import assert from 'node:assert/strict';
import {
  rgb565,
  rgb565ToRgb,
  medianCut,
  quantize,
  rleEncode,
  rleDecode,
} from '../js/palette.js';

const WIDTH = 240;
const HEIGHT = 135;

function makeImage(width, height, pixel) {
  const data = new Uint8ClampedArray(width * height * 4);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const [r, g, b, a = 255] = pixel(x, y);
      const offset = (y * width + x) * 4;
      data[offset] = r;
      data[offset + 1] = g;
      data[offset + 2] = b;
      data[offset + 3] = a;
    }
  }
  return { width, height, data };
}

test('rgb565 / rgb565ToRgb round-trip within the 5-6-5 quantization step', () => {
  const samples = [0, 1, 7, 8, 15, 16, 31, 63, 64, 127, 128, 200, 254, 255];
  for (const r of samples) {
    for (const g of samples) {
      for (const b of samples) {
        const [outR, outG, outB] = rgb565ToRgb(rgb565(r, g, b));
        assert.ok(Math.abs(outR - r) <= 8, `red ${r} -> ${outR}`);
        assert.ok(Math.abs(outG - g) <= 4, `green ${g} -> ${outG}`);
        assert.ok(Math.abs(outB - b) <= 8, `blue ${b} -> ${outB}`);
      }
    }
  }

  // The macro's exact packing is part of the wire contract.
  assert.equal(rgb565(255, 0, 0), 0xf800);
  assert.equal(rgb565(0, 255, 0), 0x07e0);
  assert.equal(rgb565(0, 0, 255), 0x001f);
  assert.deepEqual(rgb565ToRgb(0xf800), [255, 0, 0]);
});

test('medianCut returns between 1 and maxColors entries', () => {
  const image = makeImage(64, 64, (x, y) => [
    (x * 7 + y * 3) & 0xff,
    (x * 5 + y * 11) & 0xff,
    (x * 13 + y * 2) & 0xff,
  ]);

  for (const limit of [1, 2, 16, 64, 256]) {
    const palette = medianCut(image, limit);
    assert.ok(palette instanceof Uint16Array);
    assert.ok(palette.length >= 1);
    assert.ok(palette.length <= limit, `${palette.length} <= ${limit}`);
    for (const value of palette) {
      assert.ok(value >= 0 && value <= 0xffff);
    }
  }

  const empty = makeImage(4, 4, () => [0, 0, 0]);
  const single = medianCut(empty, 16);
  assert.equal(single.length, 1);
  assert.equal(single[0], 0);
});

test('medianCut keeps every colour when they fit', () => {
  const image = makeImage(16, 16, (x, y) => [(x * 16) & 0xff, (y * 16) & 0xff, 0]);
  const palette = medianCut(image, 256);
  assert.ok(palette.length <= 256);
  assert.equal(new Set(palette).size, palette.length);
});

test('quantize never emits an index past the palette (16 and 256 colours)', () => {
  const image = makeImage(64, 64, (x, y) => [
    (x * 7 + y * 3) & 0xff,
    (x * 5 + y * 11) & 0xff,
    (x * 13 + y * 2) & 0xff,
  ]);

  for (const limit of [16, 256]) {
    const palette = medianCut(image, limit);
    assert.ok(palette.length >= 1);
    assert.ok(palette.length <= limit);

    for (const dither of [false, true]) {
      const indices = quantize(image, palette, { dither });
      assert.equal(indices.length, image.width * image.height);
      assert.ok(indices.every((index) => index < palette.length));
    }
  }
});

test('quantize rejects an empty palette', () => {
  const image = makeImage(2, 2, () => [0, 0, 0]);
  assert.throws(() => quantize(image, []), /palette/i);
});

test('rle shrinks a flat run and decodes back to the original', () => {
  const flat = new Uint8Array(100).fill(7);
  const encoded = rleEncode(flat);
  assert.equal(encoded.length, 2);
  assert.ok(encoded.length < flat.length);
  assert.deepEqual(encoded, Uint8Array.from([100, 7]));
  assert.deepEqual(rleDecode(encoded, flat.length), flat);
});

test('rle splits runs longer than 255 and decodes the full length', () => {
  const long = new Uint8Array(300).fill(3);
  const encoded = rleEncode(long);
  assert.deepEqual(encoded, Uint8Array.from([255, 3, 45, 3]));
  assert.deepEqual(rleDecode(encoded, long.length), long);
});

test('rle handles mixed runs, including a run past 255', () => {
  const indices = new Uint8Array(10 + 300 + 2);
  indices.fill(1, 0, 10);
  indices.fill(2, 10, 310);
  indices.fill(3, 310, 312);

  const encoded = rleEncode(indices);
  assert.deepEqual(
    encoded,
    Uint8Array.from([10, 1, 255, 2, 45, 2, 2, 3]),
  );
  assert.deepEqual(rleDecode(encoded, indices.length), indices);
});

test('rleDecode stops at a zero count and leaves a short tail as zeroes', () => {
  const decoded = rleDecode(Uint8Array.from([2, 5, 0, 0, 4, 9]), 5);
  assert.deepEqual(decoded, Uint8Array.from([5, 5, 0, 0, 0]));
});

test('a 240x135 RGBA image round-trips quantize -> rle -> decode', () => {
  const image = makeImage(WIDTH, HEIGHT, (x, y) => [
    (x * 3 + y) & 0xff,
    (y * 2 + x * 5) & 0xff,
    ((x ^ y) * 9) & 0xff,
  ]);
  const palette = medianCut(image, 32);
  const indices = quantize(image, palette, { dither: false });
  assert.equal(indices.length, WIDTH * HEIGHT);

  const encoded = rleEncode(indices);
  const decoded = rleDecode(encoded, WIDTH * HEIGHT);
  assert.equal(decoded.length, WIDTH * HEIGHT);
  assert.deepEqual(decoded, indices);
});

test('a dithered 240x135 image also survives the rle round-trip', () => {
  const image = makeImage(WIDTH, HEIGHT, (x, y) => [
    (x * 17 + y * 5) & 0xff,
    (x * 3 + y * 19) & 0xff,
    (x * 11 + y * 7) & 0xff,
  ]);
  const palette = medianCut(image, 16);
  const indices = quantize(image, palette, { dither: true });
  assert.ok(indices.every((index) => index < palette.length));

  const decoded = rleDecode(rleEncode(indices), WIDTH * HEIGHT);
  assert.deepEqual(decoded, indices);
});
