import test from 'node:test';
import assert from 'node:assert/strict';

import {
    bakeFont,
    rasteriseFont,
    validateAtlas,
    packGlyphBitmap,
    columnBytes,
    FONT_CELL_H,
    FONT_HEADER_BYTES,
    FONT_GLYPH_BYTES,
    FONT_FIRST_CHAR,
    FONT_LAST_CHAR,
} from '../js/fontbake.js';

function blankRows(width) {
    return Array.from({ length: FONT_CELL_H }, () => Array(width).fill(false));
}

function glyph(code, width = 5, advance = 6, lit = null) {
    const rows = blankRows(width);
    if (lit) rows[lit[1]][lit[0]] = true;
    return { code, width, advance, rows };
}

test('printf-style ASCII range bakes 95 glyphs starting at 32', () => {
    const glyphs = [];
    for (let code = FONT_FIRST_CHAR; code <= FONT_LAST_CHAR; code++) {
        glyphs.push(glyph(code));
    }
    const bytes = bakeFont(glyphs);
    assert.equal(bytes[3], FONT_FIRST_CHAR);
    assert.equal(bytes[4] | (bytes[5] << 8), 95);
    const offset = bytes[8] | (bytes[9] << 8) | (bytes[10] << 16) | (bytes[11] << 24);
    assert.equal(offset, FONT_HEADER_BYTES + 95 * FONT_GLYPH_BYTES);
    assert.deepEqual(validateAtlas(bytes), { ok: true });
});

test('a single lit pixel round-trips through the MSB-first rule', () => {
    // row 0 is the most significant bit of the column byte at bpp 1
    const rows = blankRows(5);
    rows[0][0] = true;
    const bits = packGlyphBitmap(rows, 5);
    assert.equal(bits[0], 0x80);

    rows[0][0] = false;
    rows[6][0] = true;            // last row -> bit 1
    const last = packGlyphBitmap(rows, 5);
    assert.equal(last[0], 0x02);
});

test('every cell height column is one byte at bpp 1', () => {
    assert.equal(columnBytes(1, 7), 1);
    assert.equal(columnBytes(2, 7), 2);
    assert.equal(columnBytes(4, 7), 4);
});

test('payload length equals bitmap_offset plus the bitmap', () => {
    const glyphs = [glyph(65, 5, 6), glyph(66, 5, 6), glyph(67, 7, 8)];
    const bytes = bakeFont(glyphs);
    const bitmapBytes = 5 + 5 + 7;   // one byte per column at bpp 1
    assert.equal(bytes.length, FONT_HEADER_BYTES + 3 * FONT_GLYPH_BYTES + bitmapBytes);
});

test('rejects a zero advance, a non-contiguous range and a wrong cell height', () => {
    assert.throws(() => bakeFont([glyph(65, 5, 0)]), /advance/);
    assert.throws(() => bakeFont([glyph(65), glyph(67)]), /contiguous/);
    const tall = glyph(65);
    tall.rows.push(Array(5).fill(false));
    assert.throws(() => bakeFont([tall]), /must have 7 rows/);
});

test('validateAtlas mirrors the firmware rejections', () => {
    const good = bakeFont([glyph(65)]);
    assert.equal(validateAtlas(good).ok, true);

    const badVersion = Uint8Array.from(good); badVersion[0] = 2;
    assert.match(validateAtlas(badVersion).reason, /version/);

    const badH = Uint8Array.from(good); badH[1] = 8;
    assert.match(validateAtlas(badH).reason, /glyph_h/);

    const badBase = Uint8Array.from(good); badBase[2] = 0;
    assert.match(validateAtlas(badBase).reason, /baseline/);

    const badAdv = Uint8Array.from(good); badAdv[FONT_HEADER_BYTES + 3] = 0;
    assert.match(validateAtlas(badAdv).reason, /zero advance/);

    assert.equal(validateAtlas(new Uint8Array(4)).ok, false);
});

test('rasteriseFont converts metrics to panel pixels, not ten times them', () => {
  // A fake opentype font: 1000 units per em, every glyph 500 units wide.
  const fake = {
    unitsPerEm: 1000,
    getPath: () => ({ commands: [] }),
    getAdvanceValue: () => 500,
  };
  const glyphs = rasteriseFont(fake, { pxWidth: 6 });
  assert.equal(glyphs.length, 95);

  const a = glyphs.find((g) => g.code === 65);
  // 500 units at 6 px per 1000 units is 3 px, NOT 30.
  assert.ok(a.advance >= 2 && a.advance <= 4, `advance was ${a.advance}`);
  assert.ok(a.advance > a.width, 'advance must clear the glyph width');
  assert.ok(a.width >= 1 && a.width <= 6);

  const bytes = bakeFont(glyphs);
  assert.deepEqual(validateAtlas(bytes), { ok: true });
});