// Font baking: turn rasterised 7 px glyphs into the firmware's atlas format.
//
// Firmware contract (main/v2/v2_font.c):
//   header 12 bytes: version@0 (=1), glyph_h@1 (=7), baseline@2 (=7),
//                    first_char@3, glyph_count u16@4, bpp@6, reserved@7,
//                    bitmap_offset u32@8
//   glyph record 8 bytes: bitmap_off u16@0, width u8@2, advance u8@3,
//                    bearing_x i8@4, bearing_y i8@5, reserved u8@6, pad u8@7
//   bitmap: column-major, MSB-first. For column c, row r occupies the bpp-wide
//   field starting at bit r*bpp counted from the most significant bit of the
//   column's first byte. This is the OPPOSITE of the built-in 5x7 tables.
//
// bpp is fixed at 1: the firmware paints the full colour for any non-zero field
// (`atlas_field(...) == 0` is the only skip test), so 2 and 4 bpp cost more
// bytes for no extra shading.

export const FONT_CELL_H = 7;
export const FONT_BPP = 1;
export const FONT_FIRST_CHAR = 32;
export const FONT_LAST_CHAR = 126;
export const FONT_HEADER_BYTES = 12;
export const FONT_GLYPH_BYTES = 8;

/** Bytes per glyph column for the given bpp/cell height. */
export function columnBytes(bpp = FONT_BPP, cellH = FONT_CELL_H) {
    return Math.ceil((cellH * bpp) / 8);
}

function writeU16(out, offset, value) {
    out[offset] = value & 0xff;
    out[offset + 1] = (value >> 8) & 0xff;
}

function writeU32(out, offset, value) {
    out[offset] = value & 0xff;
    out[offset + 1] = (value >>> 8) & 0xff;
    out[offset + 2] = (value >>> 16) & 0xff;
    out[offset + 3] = (value >>> 24) & 0xff;
}

/**
 * Pack MSB-first column-major bits.
 * rows[row][col] is true for a lit pixel.
 */
export function packGlyphBitmap(rows, width, bpp = FONT_BPP, cellH = FONT_CELL_H) {
    const colBytes = columnBytes(bpp, cellH);
    const out = new Uint8Array(colBytes * width);

    for (let col = 0; col < width; col++) {
        for (let row = 0; row < cellH; row++) {
            const lit = rows[row]?.[col] ?? false;
            if (!lit) continue;
            const bit = row * bpp;
            const byte = col * colBytes + (bit >> 3);
            const shift = 8 - bpp - (bit & 7);
            const field = (1 << bpp) - 1;      // any non-zero field paints
            out[byte] |= field << shift;
        }
    }
    return out;
}

/**
 * Build a complete font payload.
 *
 * @param {Array<{code:number, width:number, advance:number, rows:boolean[][]}>} glyphs
 *        Sorted by code, contiguous from `firstChar`. `rows` is [row][col], 7 rows.
 * @returns {Uint8Array}
 */
export function bakeFont(glyphs, { bpp = FONT_BPP, cellH = FONT_CELL_H } = {}) {
    if (!Array.isArray(glyphs) || glyphs.length === 0) {
        throw new Error('a font needs at least one glyph');
    }
    if (cellH !== FONT_CELL_H) {
        throw new Error(`glyphs must be ${FONT_CELL_H} px tall; bigger type uses the scale argument`);
    }

    const sorted = [...glyphs].sort((a, b) => a.code - b.code);
    const first = sorted[0].code;
    for (let i = 1; i < sorted.length; i++) {
        if (sorted[i].code !== sorted[i - 1].code + 1) {
            throw new Error('glyph codes must be contiguous');
        }
    }
    for (const g of sorted) {
        if (!Number.isInteger(g.width) || g.width <= 0 || g.width > 255) {
            throw new Error(`glyph ${g.code} has an invalid width`);
        }
        if (!Number.isInteger(g.advance) || g.advance <= 0 || g.advance > 255) {
            throw new Error(`glyph ${g.code} needs an advance of 1..255`);
        }
        if (g.rows.length !== cellH) {
            throw new Error(`glyph ${g.code} must have ${cellH} rows`);
        }
    }

    const colBytes = columnBytes(bpp, cellH);
    const bitmapOffset = FONT_HEADER_BYTES + sorted.length * FONT_GLYPH_BYTES;
    const bitmapBytes = sorted.reduce((n, g) => n + g.width * colBytes, 0);
    const out = new Uint8Array(bitmapOffset + bitmapBytes);

    out[0] = 1;                 // version
    out[1] = cellH;             // glyph_h
    out[2] = cellH;             // baseline: reserved, must equal the cell
    out[3] = first;             // first_char
    writeU16(out, 4, sorted.length);
    out[6] = bpp;
    out[7] = 0;                 // reserved
    writeU32(out, 8, bitmapOffset);

    let at = bitmapOffset;
    sorted.forEach((g, i) => {
        const rec = FONT_HEADER_BYTES + i * FONT_GLYPH_BYTES;
        writeU16(out, rec + 0, at - bitmapOffset);   // bitmap_off, relative
        out[rec + 2] = g.width;
        out[rec + 3] = g.advance;
        out[rec + 4] = 0;       // bearing_x
        out[rec + 5] = 0;       // bearing_y
        out[rec + 6] = 0;       // reserved
        out[rec + 7] = 0;       // pad

        const bits = packGlyphBitmap(g.rows, g.width, bpp, cellH);
        out.set(bits, at);
        at += bits.length;
    });

    return out;
}

/**
 * Mirror of v2_font.c's install_atlas() validation, so the editor refuses to
 * ship a font the firmware would reject.
 * @returns {{ok:boolean, reason?:string}}
 */
export function validateAtlas(bytes) {
    if (!bytes || bytes.length < FONT_HEADER_BYTES) {
        return { ok: false, reason: 'shorter than the header' };
    }
    const version = bytes[0];
    const glyphH = bytes[1];
    const baseline = bytes[2];
    const first = bytes[3];
    const count = bytes[4] | (bytes[5] << 8);
    const bpp = bytes[6];
    const bitmapOffset = bytes[8] | (bytes[9] << 8) | (bytes[10] << 16) | (bytes[11] << 24);

    if (version !== 1) return { ok: false, reason: 'version must be 1' };
    if (glyphH !== FONT_CELL_H) return { ok: false, reason: `glyph_h must be ${FONT_CELL_H}` };
    if (baseline !== FONT_CELL_H) return { ok: false, reason: `baseline must be ${FONT_CELL_H}` };
    if (bpp !== 1 && bpp !== 2 && bpp !== 4) return { ok: false, reason: 'bpp must be 1, 2 or 4' };
    if (count === 0) return { ok: false, reason: 'no glyphs' };
    if (first + count > 256) return { ok: false, reason: 'glyph range past 255' };

    const tableBytes = FONT_HEADER_BYTES + count * FONT_GLYPH_BYTES;
    if (tableBytes > bytes.length) return { ok: false, reason: 'glyph table past the payload' };
    if (bitmapOffset < tableBytes) return { ok: false, reason: 'bitmap overlaps the glyph table' };
    if (bitmapOffset > bytes.length) return { ok: false, reason: 'bitmap offset past the payload' };

    for (let i = 0; i < count; i++) {
        const advance = bytes[FONT_HEADER_BYTES + i * FONT_GLYPH_BYTES + 3];
        if (advance === 0) return { ok: false, reason: `glyph ${i} has a zero advance` };
    }
    return { ok: true };
}

/**
 * Rasterise ASCII 32..126 from an injected opentype.js font object into 7 px
 * boolean cells. Takes `opentype` as a parameter so tests can pass a fake.
 *
 * @param {{stringToGlyphs:Function, getAdvanceValue:Function}} font
 * @param {{pxWidth?:number}} [opts]
 */
export function rasteriseFont(font, { pxWidth = 6 } = {}) {
    const glyphs = [];
    const scale = pxWidth / (font.unitsPerEm || 1000);

    for (let code = FONT_FIRST_CHAR; code <= FONT_LAST_CHAR; code++) {
        const ch = String.fromCharCode(code);
        // Render at 10x the cell so outline points survive integer rounding,
        // then divide back down to panel pixels.
        const size = pxWidth * 10;
        const path = font.getPath(ch, 0, 0, size);
        const rows = Array.from({ length: FONT_CELL_H }, () => Array(pxWidth).fill(false));

        for (const cmd of path.commands ?? []) {
            if (cmd.type !== 'M' && cmd.type !== 'L' && cmd.type !== 'Q' && cmd.type !== 'C') {
                continue;
            }
            const x = Math.round(cmd.x / 10);
            const y = FONT_CELL_H - 1 - Math.round(cmd.y / 10);
            if (y >= 0 && y < FONT_CELL_H && x >= 0 && x < pxWidth) {
                rows[y][x] = true;
            }
        }

        // Ink width, so narrow letters do not reserve a full cell.
        let ink = 0;
        for (let col = 0; col < pxWidth; col++) {
            if (rows.some((row) => row[col])) ink = col + 1;
        }
        const width = Math.max(1, Math.min(pxWidth, ink || 1));

        // Metrics advance is in font units; `scale` already converts units to
        // panel pixels, so there is no extra factor of 10.
        const metrics = font.getAdvanceValue(ch) * scale;
        const advance = Math.max(width + 1, Math.round(metrics), 1);

        glyphs.push({
            code,
            width,
            advance: Math.min(255, advance),
            rows,
        });
    }
    return glyphs;
}
