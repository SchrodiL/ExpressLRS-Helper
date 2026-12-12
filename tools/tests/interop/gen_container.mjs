// Generate a deterministic asset container with the browser packer so the real
// firmware parser can be tested against it. Usage:
//   node tools/tests/interop/gen_container.mjs <output.bin>
import { writeFileSync } from 'node:fs';
import { packContainer, ASSET_TYPE, ASSET_FORMAT } from '../../simulator/js/format.js';
import { packTheme } from '../../simulator/js/theme-format.js';
import { framesToAnimEntry } from '../../simulator/js/anim-import.js';
import { bakeFont } from '../../simulator/js/fontbake.js';
import { PANEL_W, PANEL_H } from '../../simulator/js/theme.js';

const outPath = process.argv[2];
if (!outPath) {
    console.error('usage: gen_container.mjs <output.bin>');
    process.exit(2);
}

// ---- theme: 90 bytes, exercises order, both background namespaces, dim, colour
const theme = packTheme({
    version: 1,
    pageCount: 3,
    quickRows: 3,
    fontIndex: 1,
    pageOrder: [2, 0, 1],
    sceneBg: (() => {
        const b = new Array(25).fill(0xff);
        b[1] = 0x80;            // 0x80|0 -> animation ordinal 0
        b[2] = 0;               // image ordinal 0
        return b;
    })(),
    sceneDim: (() => {
        const d = new Array(25).fill(0);
        d[2] = 128;
        return d;
    })(),
    quickRowOrder: [2, 0, 1],
    colors: { bg: 0x0000, panel: 0x0861, accent: 0xfb6e, alert: 0xf923, text: 0xef7d, textDim: 0x8410 },
});

// ---- image: 4x4 PAL8, flags = 2 palette entries, red then green
const img = new Uint8Array(2 * 2 + 16);
img[0] = 0x00; img[1] = 0xf8;   // 0xF800 red, little-endian
img[2] = 0xe0; img[3] = 0x07;   // 0x07E0 green
for (let i = 0; i < 16; i++) {
    img[4 + i] = (i % 4 === 1 || i % 4 === 2) ? 1 : 0;
}

// ---- font: 7 px cell, 2 glyphs 'A' and 'B', 1 bpp, no lit pixels
// header is 12 bytes, glyph records are 8 bytes each, bitmap starts at 28.
const GLYPH_H = 7;
const glyphCount = 2;
const bitmapOffset = 12 + glyphCount * 8;
const font = new Uint8Array(bitmapOffset + 7 + 5);
font[0] = 1;                 // version
font[1] = GLYPH_H;           // glyph_h
font[2] = GLYPH_H;           // baseline
font[3] = 0x41;              // first_char 'A'
font[4] = glyphCount; font[5] = 0;   // glyph_count u16
font[6] = 1;                 // bpp
font[7] = 0;                 // reserved
font[8] = bitmapOffset & 0xff; font[9] = (bitmapOffset >> 8) & 0xff;
font[10] = 0; font[11] = 0;
// glyph A at offset 12: bitmap_off 0, width 7, advance 9  (record is 8 bytes)
font[12] = 0; font[13] = 0; font[14] = 7; font[15] = 9;
// glyph B at offset 20: bitmap_off 7, width 5, advance 7
font[20] = 7; font[21] = 0; font[22] = 5; font[23] = 7;

// ---- animation: 2 flat frames (red then green), shared palette via the module
const solid = (r, g, b) => {
    const data = new Uint8ClampedArray(PANEL_W * PANEL_H * 4);
    for (let i = 0; i < PANEL_W * PANEL_H; i++) {
        data[i * 4] = r; data[i * 4 + 1] = g; data[i * 4 + 2] = b; data[i * 4 + 3] = 255;
    }
    return { width: PANEL_W, height: PANEL_H, data };
};
const anim = framesToAnimEntry([solid(255, 0, 0), solid(0, 255, 0)], 100, 'anim0');

// ---- baked font: 2 glyphs, 'A' with a lit corner so the MSB-first rule shows
const blank = () => Array.from({ length: 7 }, () => Array(5).fill(false));
const rowsA = blank(); rowsA[0][0] = true;
const bakedFont = bakeFont([
    { code: 65, width: 5, advance: 9, rows: rowsA },
    { code: 66, width: 5, advance: 7, rows: blank() },
]);

const container = packContainer([
    { type: ASSET_TYPE.THEME, format: 0, flags: 0, width: 0, height: 0,
      frameCount: 0, fpsX10: 0, name: 'theme', data: theme },
    { type: ASSET_TYPE.IMAGE, format: ASSET_FORMAT.PAL8, flags: 2, width: 4, height: 4,
      frameCount: 1, fpsX10: 0, name: 'img0', data: img },
    { type: ASSET_TYPE.FONT, format: 0, flags: 0, width: 0, height: 0,
      frameCount: 0, fpsX10: 0, name: 'font0', data: font },
    { type: ASSET_TYPE.ANIM, format: anim.format, flags: anim.flags,
      width: anim.width, height: anim.height, frameCount: anim.frameCount,
      fpsX10: anim.fpsX10, name: 'anim0', data: anim.data },
    { type: ASSET_TYPE.FONT, format: 0, flags: 0, width: 0, height: 0,
      frameCount: 0, fpsX10: 0, name: 'baked', data: bakedFont },
]);
console.log('anim bytes', anim.data.length, 'flags', anim.flags, 'frames', anim.frameCount);
console.log('baked font bytes', bakedFont.length);

writeFileSync(outPath, container);
console.log(`wrote ${container.length} bytes to ${outPath}`);
