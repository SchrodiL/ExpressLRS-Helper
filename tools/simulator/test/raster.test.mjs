import test from 'node:test';
import assert from 'node:assert/strict';
import {
  createRaster,
  glyphForChar,
  FONT_UPPER,
  WHITE,
  BG,
} from '../js/raster.js';
import { SCENES, drawScene } from '../js/scenes.js';

function litPixels(raster) {
  const out = [];
  for (let y = 0; y < raster.height; y++) {
    for (let x = 0; x < raster.width; x++) {
      if (raster.pixels[y * raster.width + x] !== 0) out.push([x, y]);
    }
  }
  return out;
}

test('textWidth subtracts the last pixel width, not the full advance', () => {
  const r = createRaster(240, 135);
  assert.equal(r.textWidth('AB', 2), 22);
  assert.equal(r.textWidth('A', 2), 10);
  assert.equal(r.textWidth('ABCD', 1), 46);
  assert.equal(r.textWidth('', 2), 0);
});

test('built-in glyphs are column-major and LSB-first', () => {
  assert.deepEqual(glyphForChar('I'), [0x00, 0x41, 0x7f, 0x41, 0x00]);
  assert.deepEqual(glyphForChar('A'), FONT_UPPER[0]);
  // Unknown characters fall back to the blank glyph.
  assert.deepEqual(glyphForChar('~'), [0, 0, 0, 0, 0]);
});

test('scale-1 text stretches each glyph pixel to 2 px and stops at 10', () => {
  const r = createRaster(240, 135);
  r.clear(BG);
  r.text(0, 0, 'I', 1, WHITE);

  assert.equal(r.textWidth('I', 1), 10);
  // The 'I' glyph lights columns 1..3, so screen columns 2..7.
  assert.notEqual(r.pixels[0 * 240 + 2], 0);
  assert.notEqual(r.pixels[0 * 240 + 3], 0);
  assert.notEqual(r.pixels[0 * 240 + 4], 0);

  for (const [x] of litPixels(r)) {
    assert.ok(x >= 0 && x <= 9, `lit pixel at x=${x}`);
  }
  for (let y = 0; y < 135; y++) {
    assert.equal(r.pixels[y * 240 + 10], 0);
  }
});

test('textRight never produces a lit pixel with x > 239', () => {
  const r = createRaster(240, 135);
  r.clear(BG);
  r.textRight(239, 0, 'WIDE TEXT', 3, WHITE);

  const lit = litPixels(r);
  assert.ok(lit.length > 0);
  assert.ok(lit.every(([x]) => x <= 239));
  assert.ok(lit.some(([x]) => x >= 230));
});

test('fill ignores non-positive width or height', () => {
  const r = createRaster(240, 135);
  r.clear(BG);
  const before = Array.from(r.pixels);
  r.fill(10, 10, -5, 20, WHITE);
  r.fill(10, 20, 20, -5, WHITE);
  r.fill(10, 10, 0, 0, WHITE);
  assert.deepEqual(Array.from(r.pixels), before);
});

test('fill clips to the framebuffer at the bottom-right corner', () => {
  const r = createRaster(240, 135);
  r.clear(BG);
  r.fill(239, 134, 5, 5, WHITE);

  const lit = litPixels(r);
  assert.deepEqual(lit, [[239, 134]]);
});

test('dashedHline writes dash and gap runs exactly', () => {
  const r = createRaster(240, 135);
  r.clear(BG);
  r.dashedHline(0, 0, 10, 3, 2, WHITE);

  const columns = new Set(litPixels(r).map(([x]) => x));
  for (const x of [0, 1, 2, 5, 6, 7]) assert.ok(columns.has(x), `column ${x} lit`);
  for (const x of [3, 4, 8, 9]) assert.ok(!columns.has(x), `column ${x} blank`);
});

test('flush produces RGBA for the editor canvas', () => {
  const r = createRaster(240, 135);
  r.clear(BG);
  r.fill(0, 0, 1, 1, WHITE);
  const image = r.flush();
  assert.equal(image.width, 240);
  assert.equal(image.height, 135);
  assert.equal(image.data.length, 240 * 135 * 4);
  assert.notEqual(image.data[0] + image.data[1] + image.data[2], 0);
  assert.equal(image.data[3], 255);
});

test('every reachable scene draws and leaves at least one lit pixel', () => {
  const r = createRaster(240, 135);
  assert.ok(SCENES.length > 0);
  for (const scene of SCENES) {
    assert.doesNotThrow(() => scene.draw(r, {}), scene.id);
    assert.ok(litPixels(r).length > 0, `${scene.id} drew nothing`);
  }
});

test('drawScene rejects unknown scene ids', () => {
  const r = createRaster(240, 135);
  assert.throws(() => drawScene('nope', r, {}), /unknown scene/);
});

test('page thumbnails follow the theme style and palette', () => {
  const palette = {
    bg: 0x0000, panel: 0x001f, accent: 0x07e0,
    alert: 0xf800, text: 0xffff, textDim: 0x8410,
  };
  const hash = (px) => {
    let h = 2166136261;
    for (const v of px) { h ^= v; h = Math.imul(h, 16777619); }
    return h >>> 0;
  };
  const draw = (id, state) => {
    const r = createRaster(240, 135);
    drawScene(id, r, state);
    return { r, h: hash(r.pixels) };
  };

  const classic = draw('device', { palette, uiStyle: 0 });
  const elrs = draw('device', { palette, uiStyle: 1 });
  assert.notEqual(classic.h, elrs.h, 'ELRS device thumbnail must differ from classic');
  // The custom palette colours must actually be painted.
  assert.ok(classic.r.pixels.includes(0x07e0), 'custom accent missing from classic device thumbnail');
  assert.ok(elrs.r.pixels.includes(0x001f), 'custom panel missing from ELRS device header');
  // Classic quick pages differ between styles too.
  const qClassic = draw('quick2', { palette, uiStyle: 0 });
  const qElrs = draw('quick2', { palette, uiStyle: 1 });
  assert.notEqual(qClassic.h, qElrs.h, 'ELRS quick thumbnail must differ from classic');
  // Changing the palette changes the rendered thumbnail even in the same style.
  const elrsOther = draw('device', {
    palette: { ...palette, bg: 0xf800, accent: 0xffe0 },
    uiStyle: 1,
  });
  assert.notEqual(elrsOther.h, elrs.h, 'thumbnail did not follow the palette');
});
