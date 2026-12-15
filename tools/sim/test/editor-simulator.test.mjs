// The editor's simulator module must drive the shipped wasm and produce frames.
//
// This tests simulator.js itself (the module app.js imports), not the wasm in
// isolation: the stack discipline and the container round-trip live there.
import { readFileSync } from 'node:fs';
import test from 'node:test';
import assert from 'node:assert/strict';

import { Simulator, KEY_ADC } from '../../simulator/js/simulator.js';
import { packContainer } from '../../simulator/js/format.js';
import { packTheme } from '../../simulator/js/theme-format.js';

const WASM_PATH = new URL('../../simulator/vendor/ui.wasm', import.meta.url);

// Simulator.load() fetches; Node has no document, so serve from disk instead.
globalThis.fetch = async (url) => {
    const path = String(url).includes('ui.wasm') ? WASM_PATH : new URL(String(url), WASM_PATH);
    const bytes = readFileSync(path);
    return {
        ok: true,
        status: 200,
        arrayBuffer: async () => bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength),
    };
};

function themeContainer(overrides = {}) {
    const theme = packTheme({
        version: 1,
        pageCount: 6,
        quickRows: 3,
        fontIndex: 0xff,
        pageOrder: [0, 1, 2, 3, 4, 5],
        sceneBg: new Array(25).fill(0xff),
        sceneDim: new Array(25).fill(0),
        quickRowOrder: [0, 1, 2],
        colors: {
            bg: 0x0000, panel: 0x0841, accent: 0xfb20,
            alert: 0xf800, text: 0xef7d, textDim: 0x8410,
        },
        ...overrides,
    });
    return packContainer([{ type: 0, format: 0, name: 'theme', data: theme }]);
}

test('the simulator boots and paints a non-empty panel', async () => {
    const sim = await Simulator.load('ui.wasm');
    sim.boot(themeContainer());
    sim.step(2000);

    const px = sim.readPanel();
    assert.equal(px.length, 240 * 135);
    const lit = px.reduce((n, v) => n + (v !== 0 ? 1 : 0), 0);
    assert.ok(lit > 1000, `expected a drawn panel, got ${lit} lit pixels`);
});

test('a key press reaches the firmware', async () => {
    const sim = await Simulator.load('ui.wasm');
    sim.boot(themeContainer());
    sim.step(1500);
    const before = sim.readPanel();

    sim.press('right', 1500);
    sim.step(2500);
    const after = sim.readPanel();

    let diff = 0;
    for (let i = 0; i < before.length; i++) if (before[i] !== after[i]) diff++;
    assert.ok(diff > 500, `RIGHT should change the screen, only ${diff} px differ`);
});

test('unknown keys are rejected instead of silently ignored', async () => {
    const sim = await Simulator.load('ui.wasm');
    sim.boot(themeContainer());
    assert.throws(() => sim.press('sideways'), /unknown key/);
    assert.equal(typeof KEY_ADC.center, 'number');
});

test('a container the firmware rejects is reported, not swallowed', async () => {
    const sim = await Simulator.load('ui.wasm');
    sim.boot();
    // A container with a bad CRC: the firmware must refuse it, and loadContainer
    // must surface that instead of leaving a preview that disagrees with the device.
    const bad = themeContainer();
    bad[12] ^= 0xff;
    assert.throws(() => sim.loadContainer(bad), /rejected/);
});

test('the theme colour actually reaches the panel', async () => {
    // A distinctive accent that cannot be a default: pure red.
    const sim = await Simulator.load('ui.wasm');
    sim.boot(themeContainer({
        colors: { bg: 0x0000, panel: 0x0841, accent: 0xf800,
                  alert: 0x07e0, text: 0xffff, textDim: 0x8410 },
    }));
    sim.step(2000);
    const px = sim.readPanel();
    const accent = px.reduce((n, v) => n + (v === 0xf800 ? 1 : 0), 0);
    assert.ok(accent > 100, `expected the theme accent on the panel, found ${accent} px`);
});

test('repeated stepping does not leak the stack', async () => {
    const sim = await Simulator.load('ui.wasm');
    sim.boot(themeContainer());
    const base = sim.ex.__stack_pointer.value;
    for (let t = 16; t <= 2000; t += 16) sim.step(t);
    assert.equal(sim.ex.__stack_pointer.value, base);
});
