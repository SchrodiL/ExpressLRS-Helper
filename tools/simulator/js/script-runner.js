// Runs tools/tests/golden/script.txt through the editor raster. Kept separate
// from raster.js so the same operation list drives both renderers.
import { readFileSync } from 'node:fs';

/** Parse the shared golden script into typed operations. */
export function parseScript(text) {
    const ops = [];
    for (const raw of text.split(/\r?\n/)) {
        const line = raw.trim();
        if (line === '' || line.startsWith('#')) continue;

        const opMatch = /^([a-z]+)\s*(.*)$/.exec(line);
        if (!opMatch) continue;
        const [, op, rest] = opMatch;

        let tail = rest;
        let str = null;
        if (tail.startsWith('"')) {
            const [parsed, after] = readQuoted(tail);
            str = parsed;
            tail = after;
        }
        const nums = tail.trim() === '' ? [] : tail.trim().split(/\s+/);
        ops.push({ op, str, args: nums.map(toNumber) });
    }
    return ops;
}

function readQuoted(s) {
    let out = '';
    let i = 1;
    while (i < s.length && s[i] !== '"') {
        if (s[i] === '\\' && i + 1 < s.length) {
            i++;
            out += s[i] === 'n' ? '\n' : s[i];
            i++;
            continue;
        }
        out += s[i++];
    }
    return [out, s.slice(i + 1)];
}

function toNumber(tok) {
    if (/^0x[0-9a-f]+$/i.test(tok)) return parseInt(tok, 16);
    return Number(tok);
}

/** Apply parsed operations to a raster created by createRaster(). */
export function runScript(raster, ops) {
    for (const { op, str, args } of ops) {
        switch (op) {
            case 'clear':
                raster.clear(args[0] >>> 0);
                break;
            case 'fill':
                raster.fill(args[0], args[1], args[2], args[3], args[4] >>> 0);
                break;
            case 'hline':
                raster.hline(args[0], args[1], args[2], args[3] >>> 0);
                break;
            case 'vline':
                raster.vline(args[0], args[1], args[2], args[3] >>> 0);
                break;
            case 'rect':
                raster.rect(args[0], args[1], args[2], args[3], args[4] >>> 0);
                break;
            case 'dash':
                raster.dashedHline(args[0], args[1], args[2], args[3], args[4], args[5] >>> 0);
                break;
            case 'pixel':
                raster.pixel(args[0], args[1], args[2] >>> 0);
                break;
            case 'text':
                raster.text(args[0], args[1], str, args[2], args[3] >>> 0);
                break;
            case 'textright':
                raster.textRight(args[0], args[1], str, args[2], args[3] >>> 0);
                break;
            case 'textcenter':
                raster.textCenter(args[0], str, args[1], args[2] >>> 0);
                break;
            default:
                throw new Error(`unknown golden op: ${op}`);
        }
    }
    return raster;
}

/** Pack the raster's RGB565 pixels into little-endian bytes. */
export function toRgb565Bytes(raster) {
    const px = raster.pixels;
    const out = new Uint8Array(px.length * 2);
    for (let i = 0; i < px.length; i++) {
        out[i * 2] = px[i] & 0xff;
        out[i * 2 + 1] = (px[i] >> 8) & 0xff;
    }
    return out;
}

export function loadScript(path) {
    return parseScript(readFileSync(path, 'utf8'));
}
