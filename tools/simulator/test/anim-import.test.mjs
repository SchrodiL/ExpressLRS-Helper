import test from 'node:test';
import assert from 'node:assert/strict';

import {
    framesToAnimEntry,
    animFrameStreams,
    animPalette,
    MAX_ANIM_FRAMES,
} from '../js/anim-import.js';
import { rleDecode } from '../js/rle.js';
import { PANEL_W, PANEL_H } from '../js/theme.js';

function makeFrame(colorAt) {
    const data = new Uint8ClampedArray(PANEL_W * PANEL_H * 4);
    for (let y = 0; y < PANEL_H; y++) {
        for (let x = 0; x < PANEL_W; x++) {
            const i = (y * PANEL_W + x) * 4;
            const [r, g, b] = colorAt(x, y);
            data[i] = r; data[i + 1] = g; data[i + 2] = b; data[i + 3] = 255;
        }
    }
    return { width: PANEL_W, height: PANEL_H, data };
}

const red = makeFrame(() => [255, 0, 0]);
const blue = makeFrame(() => [0, 0, 255]);

test('two frames encode with a length prefix on frame 0 too', () => {
    const entry = framesToAnimEntry([red, blue], 100, 'test');
    assert.equal(entry.frameCount, 2);
    assert.equal(entry.fpsX10, 100);
    assert.equal(entry.flags, entry.palette.length);

    const streams = animFrameStreams(entry);
    assert.equal(streams.length, 2);

    const paletteBytes = entry.flags * 2;
    const firstLen = entry.data[paletteBytes] | (entry.data[paletteBytes + 1] << 8) |
                     (entry.data[paletteBytes + 2] << 16) | (entry.data[paletteBytes + 3] << 24);
    assert.equal(firstLen, streams[0].length, 'frame 0 must carry its own length prefix');
});

test('each frame decodes back to its own colour', () => {
    const entry = framesToAnimEntry([red, blue], 100);
    const palette = animPalette(entry);
    const streams = animFrameStreams(entry);

    const decode = (stream) => {
        const flat = rleDecode(stream, PANEL_W * PANEL_H);
        return palette[flat[0]];
    };

    const first = decode(streams[0]);
    const second = decode(streams[1]);
    assert.notEqual(first, second, 'red and blue must not decode alike');
    assert.ok(palette.includes(first));
    assert.ok(palette.includes(second));
});

test('all frames share one palette', () => {
    const entry = framesToAnimEntry([red, blue], 100);
    assert.equal(entry.flags, entry.palette.length);
    assert.ok(entry.flags >= 2);
});

test('rejects too many, too few, wrong size and bad fps', () => {
    assert.throws(() => framesToAnimEntry([], 100), /at least one frame/);
    const many = Array.from({ length: MAX_ANIM_FRAMES + 1 }, () => red);
    assert.throws(() => framesToAnimEntry(many, 100), /at most/);
    assert.throws(() => framesToAnimEntry([{ width: 100, height: 100, data: new Uint8ClampedArray(40000) }], 100), /expected/);
    assert.throws(() => framesToAnimEntry([red], 0), /fpsX10/);
});
