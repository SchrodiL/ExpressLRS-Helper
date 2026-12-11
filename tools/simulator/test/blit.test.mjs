import test from 'node:test';
import assert from 'node:assert/strict';

import { createRaster } from '../js/raster.js';
import { WHITE } from '../js/raster.js';
import { rgb565 } from '../js/color.js';

function row(raster, y) {
  return Array.from(raster.pixels.subarray(y * raster.width, (y + 1) * raster.width));
}

const SENTINEL = 0x1234;

test('blit565 defaults to cover and centre-crops a wide source', () => {
  const r = createRaster(4, 4);
  r.clear(SENTINEL);

  // 4x2 source: columns 1,2,3,4.
  const source = Uint16Array.from([1, 2, 3, 4, 1, 2, 3, 4]);
  r.blit565(source, 4, 2);

  // Cover scale 2 -> 8x4, offset x = -2, so columns 1,1,2,2 are sampled.
  for (let y = 0; y < 4; y++) {
    assert.deepEqual(row(r, y), [2, 2, 3, 3], `row ${y}`);
  }
});

test('blit565 contain fits inside and leaves the rest untouched', () => {
  const r = createRaster(4, 4);
  r.clear(SENTINEL);

  const source = Uint16Array.from([7, 8, 9, 10, 11, 12, 13, 14]);
  r.blit565(source, 4, 2, { fit: 'contain' });

  assert.deepEqual(row(r, 0), [SENTINEL, SENTINEL, SENTINEL, SENTINEL]);
  assert.deepEqual(row(r, 1), [7, 8, 9, 10]);
  assert.deepEqual(row(r, 2), [11, 12, 13, 14]);
  assert.deepEqual(row(r, 3), [SENTINEL, SENTINEL, SENTINEL, SENTINEL]);
});

test('blit565 stretch maps the source onto the whole framebuffer', () => {
  const r = createRaster(4, 4);
  r.clear(SENTINEL);

  const source = Uint16Array.from([1, 2, 3, 4]);
  r.blit565(source, 2, 2, { fit: 'stretch' });

  assert.deepEqual(row(r, 0), [1, 1, 2, 2]);
  assert.deepEqual(row(r, 1), [1, 1, 2, 2]);
  assert.deepEqual(row(r, 2), [3, 3, 4, 4]);
  assert.deepEqual(row(r, 3), [3, 3, 4, 4]);
});

test('blit565 dims copied pixels without touching outside pixels', () => {
  const r = createRaster(4, 4);
  r.clear(SENTINEL);

  const source = Uint16Array.from([WHITE]);
  r.blit565(source, 1, 1, { fit: 'stretch', dim: 255 });
  assert.ok(row(r, 0).every((value) => value === 0));

  // dim 1 keeps one step off full white and matches v2_image.c component math.
  r.clear(0);
  r.blit565(Uint16Array.from([0xffff]), 1, 1, { fit: 'stretch', dim: 1 });
  assert.ok(row(r, 0).every((value) => value === 0xf7de));

  r.clear(SENTINEL);
  r.blit565(source, 1, 1, { fit: 'contain', dim: 255 });
  // Contain of a square in a square is full-frame, so all pixels are dimmed.
  assert.ok(row(r, 0).every((value) => value === 0));

  r.clear(SENTINEL);
  r.blit565(source, 1, 1, { fit: 'contain', dim: 0 });
  assert.ok(row(r, 0).every((value) => value === WHITE));
});

test('blitRGBA converts RGBA to RGB565 before copying', () => {
  const r = createRaster(2, 2);
  r.clear(0);

  const image = {
    width: 1,
    height: 1,
    data: Uint8ClampedArray.from([255, 0, 0, 255]),
  };
  r.blitRGBA(image, { fit: 'stretch' });

  const expected = rgb565(255, 0, 0);
  assert.equal(expected, 0xf800);
  assert.deepEqual(row(r, 0), [expected, expected]);
  assert.deepEqual(row(r, 1), [expected, expected]);
});

test('blit565 ignores empty sources and rejects truncated buffers', () => {
  const r = createRaster(4, 4);
  r.clear(SENTINEL);
  r.blit565(new Uint16Array(0), 0, 0);
  assert.ok(row(r, 0).every((value) => value === SENTINEL));

  assert.throws(() => r.blit565(Uint16Array.from([1]), 2, 2), /smaller/);
});
