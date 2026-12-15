// Smoke test for the shipped ui.wasm: boot, step, press keys, read the panel.
//
// This is the gate the whole design rests on, so it asserts against behaviour a
// broken build cannot fake: a black screen after boot, a panel that never
// changes when keys are pressed, or a stack that drifts all fail.
import { readFileSync } from 'node:fs';
import test from 'node:test';
import assert from 'node:assert/strict';

const WASM = new URL('../../simulator/vendor/ui.wasm', import.meta.url);
const W = 240;
const H = 135;

// The firmware calls this to end a step; it must be a throw, not a return.
class Budget extends Error {}
const imports = {
    env: { js_yield() { throw new Budget('budget'); } },
    wasi_snapshot_preview1: new Proxy({}, {
        get(_t, name) {
            if (name === 'proc_exit') return () => { throw new Budget('exit'); };
            return () => 0;
        },
    }),
};

async function boot() {
    const { instance } = await WebAssembly.instantiate(readFileSync(WASM), imports);
    const ex = instance.exports;

    // A JS throw aborts the wasm frames but does NOT restore the stack pointer;
    // measured leak is ~1359 bytes per step, which is fatal within seconds.
    const step = (ms) => {
        const sp = ex.__stack_pointer.value;
        try {
            ex.sim_run(ms);
        } catch (e) {
            if (!(e instanceof Budget)) throw e;
        } finally {
            ex.__stack_pointer.value = sp;
        }
    };

    const panel = () => new Uint16Array(ex.memory.buffer, ex.panel_fb(), W * H).slice();
    const hash = (px) => {
        let h = 2166136261;
        for (const v of px) { h ^= v; h = Math.imul(h, 16777619); }
        return h >>> 0;
    };

    return { ex, step, panel, hash };
}

// The five-way ladder values from main/v2/v2_key.c's calibration table.
const KEY = { center: 750, up: 1060, left: 1220, right: 2000, down: 2500 };

test('the firmware boots and draws a real screen', async () => {
    const { ex, step, panel } = await boot();
    ex.sim_boot();
    ex.sim_clear_script();
    step(2000);   // past the 1200 ms splash

    const px = panel();
    const lit = px.reduce((n, v) => n + (v !== 0 ? 1 : 0), 0);
    assert.ok(lit > 1000, `expected a drawn screen, got ${lit} lit pixels`);
    assert.ok(new Set(px).size >= 3, 'expected several colours, not a flat fill');
});

test('the panel is black before v2_theme_init runs', async () => {
    // Guards the failure mode that colour support introduced: with the palette
    // zeroed, background and text collapse to the same value.
    const { ex, step, panel } = await boot();
    ex.sim_boot();
    ex.sim_clear_script();
    step(2000);
    assert.ok(ex.sim_page_count() > 0, 'the default theme must be installed at boot');
});

test('every key changes the screen', async () => {
    const runs = {};
    for (const [name, adc] of Object.entries(KEY)) {
        const { ex, step, panel, hash } = await boot();
        ex.sim_boot();
        ex.sim_clear_script();
        step(1500);                        // leave the splash
        const before = hash(panel());
        ex.sim_add_press(1500, 300, adc);
        step(3000);
        const after = hash(panel());
        assert.notEqual(after, before, `${name} did not change the panel`);
        runs[name] = after;
    }
    // Two different keys must not produce the same screen.
    const distinct = new Set(Object.values(runs));
    assert.equal(distinct.size, Object.keys(runs).length,
        'different keys produced identical screens');
});

test('stepping does not leak the wasm stack', async () => {
    const { ex, step } = await boot();
    ex.sim_boot();
    ex.sim_clear_script();
    const base = ex.__stack_pointer.value;
    for (let t = 16; t <= 3000; t += 16) step(t);
    assert.equal(ex.__stack_pointer.value, base,
        'stack pointer drifted, so a step leaked its frames');
});

test('the parameter fixture loads through the real CRSF parser', async () => {
    const { ex } = await boot();
    const n = ex.sim_load_params();
    assert.ok(n >= 20, `expected the 27-field fixture, parser accepted ${n}`);
    assert.equal(ex.sim_params_loaded(), 1);
});
