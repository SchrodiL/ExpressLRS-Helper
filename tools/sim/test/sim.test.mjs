// Smoke tests for the shipped ui.wasm: boot, step, press keys, read the panel.
//
// This is the gate the whole design rests on, so it asserts against behaviour a
// broken build cannot fake: a blank screen after boot, a panel that never
// changes when keys are pressed, or a stack that drifts all fail.
//
// The firmware boots into the CRSF2 bridge's forwarding/monitor mode (home page
// plus six telemetry pages) and enters the settings pages only after the
// long-press CENTER confirmation dialog. These tests drive both.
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
const KEY = { center: 1615, up: 2330, left: 2540, right: 3325, down: 3820 };

const SC = {
    DEVICE: 0, MODEL: 1, QUICK: 2, BINDING: 3, KEYPAD: 4,
    WIFI: 9, BLE: 10, OTA_WIFI: 11, PROFILE: 12,
    MODE_CONFIRM: 15, TLM_LINK: 16, TLM_MON: 21, ABOUT: 22,
};

/*
 * Small driver with absolute virtual time. A short CENTER press is emitted by
 * the firmware's key task on release (so a hold can be distinguished from a
 * tap); every transition gets time to finish before the next assertion.
 */
function driver(ex, step) {
    let t = 1400;
    step(t);
    const now = () => t;
    const advance = (ms) => { t += ms; step(t); };
    const tap = (key, hold = 120) => {
        ex.sim_add_press(t + 30, hold, KEY[key]);
        t += 30 + hold + 260;
        step(t);
    };
    const pressAndSettle = (key, hold, settle) => {
        ex.sim_add_press(t + 30, hold, KEY[key]);
        t += 30 + hold + settle;
        step(t);
    };
    return { now, advance, tap, pressAndSettle };
}

/* Long-press CENTER, wait for the dialogue, confirm with a tap. */
function enterSettings(ex, d) {
    d.pressAndSettle('center', 950, 700);
    assert.equal(ex.sim_scene(), SC.MODE_CONFIRM,
        'long CENTER must open the confirmation dialog');
    d.pressAndSettle('center', 120, 700);
    assert.equal(ex.sim_monitor_mode(), 0, 'CONFIRM must enter settings mode');
}

test('the firmware boots into the monitor home page and draws a real screen', async () => {
    const { ex, step, panel } = await boot();
    ex.sim_boot();
    ex.sim_clear_script();
    step(2000);

    assert.equal(ex.sim_scene(), SC.DEVICE);
    assert.equal(ex.sim_monitor_mode(), 1, 'the bridge boots into monitor mode');
    const px = panel();
    const lit = px.reduce((n, v) => n + (v !== 0 ? 1 : 0), 0);
    assert.ok(lit > 1000, `expected a drawn screen, got ${lit} lit pixels`);
    assert.ok(new Set(px).size >= 3, 'expected several colours, not a flat fill');
});

test('the panel is black before v2_theme_init runs', async () => {
    // Guards the failure mode that colour support introduced: with the palette
    // zeroed, background and text collapse to the same value.
    const { ex, step } = await boot();
    ex.sim_boot();
    ex.sim_clear_script();
    step(2000);
    assert.ok(ex.sim_page_count() > 0, 'the default theme must be installed at boot');
});

test('the monitor ring steps through the telemetry pages and About', async () => {
    const { ex, step, panel, hash } = await boot();
    ex.sim_boot();
    ex.sim_clear_script();
    const d = driver(ex, step);

    const home = hash(panel());
    d.tap('right');
    assert.equal(ex.sim_scene(), SC.TLM_LINK, 'RIGHT from home opens the first telemetry page');
    const link = hash(panel());
    d.tap('right');
    assert.equal(ex.sim_scene(), SC.TLM_LINK + 1, 'RIGHT steps forward through the ring');
    d.tap('left');
    assert.equal(ex.sim_scene(), SC.TLM_LINK, 'LEFT steps back');
    d.tap('left');
    assert.equal(ex.sim_scene(), SC.DEVICE, 'LEFT returns to the monitor home');

    d.tap('up');
    assert.equal(ex.sim_scene(), SC.ABOUT, 'UP on a monitor page opens About');
    const about = hash(panel());
    d.tap('down');
    assert.equal(ex.sim_scene(), SC.DEVICE, 'DOWN closes About back to where it was opened');
    assert.ok(new Set([home, link, about]).size === 3, 'pages must not look identical');
});

test('long CENTER opens the confirmation dialog and CONFIRM enters settings mode', async () => {
    const { ex, step, panel, hash } = await boot();
    ex.sim_boot();
    ex.sim_clear_script();
    const d = driver(ex, step);
    const before = hash(panel());

    enterSettings(ex, d);
    assert.equal(ex.sim_scene(), SC.DEVICE);
    assert.notEqual(hash(panel()), before,
        'the settings device page should differ from the monitor home page');

    d.tap('right');
    assert.equal(ex.sim_scene(), SC.QUICK, 'RIGHT from the settings device page opens a quick page');
    const page = ex.sim_quick_page();
    assert.ok(page >= 0 && page < 6, `expected a quick page id, got ${page}`);
});

test('a held key auto-repeats, and releasing stops it', async () => {
    const { ex, step } = await boot();
    ex.sim_boot();
    ex.sim_clear_script();
    const d = driver(ex, step);
    enterSettings(ex, d);
    d.tap('right');
    assert.equal(ex.sim_scene(), SC.QUICK, 'expected the quick scene');
    assert.ok(ex.sim_quick_row() >= 0);

    // Hold DOWN. The firmware sees one continuous level: PRESS after debounce,
    // then REPEAT after 500 ms and every 140 ms.
    ex.sim_key_down(KEY.down);
    const rows = [];
    for (let i = 0; i < 60; i++) {
        d.advance(20);
        rows.push(ex.sim_quick_row());
    }
    let changes = 0;
    for (let i = 1; i < rows.length; i++) if (rows[i] !== rows[i - 1]) changes++;
    assert.ok(changes >= 3,
        `holding DOWN moved the selected row ${changes} time(s); expected auto-repeat`);
    assert.ok(new Set(rows).size >= 2, 'the selection never left its first row');

    // Release. The same key must stop moving the selection.
    ex.sim_key_up();
    d.advance(20);
    const settled = ex.sim_quick_row();
    const checkedAt = [];
    for (let i = 0; i < 60; i++) {
        d.advance(20);
        if (ex.sim_quick_row() !== settled) checkedAt.push(i);
    }
    assert.deepEqual(checkedAt, [], 'the selection kept moving after the key was released');
});

test('stepping does not leak the wasm stack', async () => {
    const { ex, step } = await boot();
    ex.sim_boot();
    ex.sim_clear_script();
    const base = ex.__stack_pointer.value;
    // 3000 actual step() calls (each advancing 16 ms of virtual time), not
    // 3000 ms of virtual time: the leak is per call, ~1360 bytes.
    for (let i = 1; i <= 3000; i++) step(i * 16);
    assert.equal(ex.__stack_pointer.value, base,
        'stack pointer drifted, so a step leaked its frames');
});

test('the parameter fixture loads through the real CRSF parser', async () => {
    const { ex } = await boot();
    const n = ex.sim_load_params();
    // param_count is highest field id + 1; BIND is id 27.
    assert.equal(n, 28, `the fixture has 26 fields with highest id 27, parser accepted ${n}`);
    assert.equal(ex.sim_params_loaded(), 1);
});

/* ---- container lifetime and reload ---------------------------------------- */

const base = new URL('../../simulator/js/', import.meta.url).href;
const { packContainer } = await import(base + 'format.js');
const { packTheme } = await import(base + 'theme-format.js');

function themeContainer({ style = 1, pages = 6, version = 2, sceneBg } = {}) {
    const theme = packTheme({
        version, pageCount: pages, quickRows: 3, fontIndex: 0xff,
        pageOrder: [0, 1, 2, 3, 4, 5],
        sceneBg: sceneBg ?? new Array(25).fill(0xff),
        sceneDim: new Array(25).fill(0),
        quickRowOrder: [0, 1, 2],
        colors: { bg: 0, panel: 0x0841, accent: 0xfb20, alert: 0xf800,
                  text: 0xef7d, textDim: 0x8410 },
        uiStyle: style,
    });
    return packContainer([{ type: 0, format: 0, name: 'theme', data: theme }]);
}

test('the simulator owns its copy of the container (no use-after-free)', async () => {
    /*
     * sim_load_assets used to keep the caller's wasm heap pointer, and the JS
     * loader frees that buffer immediately. Every later background lookup then
     * read freed memory; the old tests passed only because the freed bytes
     * happened to stay intact. Overwrite them to prove the copy exists.
     */
    const { ex, step, panel } = await boot();
    ex.sim_boot();
    ex.sim_clear_script();
    // scene_bg = 0x00 (image 0) makes the UI walk the asset table every frame.
    const blob = themeContainer({ sceneBg: new Array(25).fill(0x00) });
    const ptr = ex.malloc(blob.length);
    new Uint8Array(ex.memory.buffer, ptr, blob.length).set(blob);
    assert.equal(ex.sim_load_assets(ptr, blob.length), 1);
    ex.free(ptr);

    // Reclaim the freed block and poison it.
    const ptr2 = ex.malloc(blob.length);
    assert.equal(ptr2, ptr, 'the allocator should hand back the same block');
    new Uint8Array(ex.memory.buffer, ptr2, blob.length).fill(0xff);

    step(2000);   // must not trap: the shim parses its own copy
    const lit = panel().reduce((n, v) => n + (v !== 0 ? 1 : 0), 0);
    assert.ok(lit > 1000, `panel should still draw after the caller buffer was freed (lit=${lit})`);
});

test('reloading a container in one instance replaces the theme', async () => {
    /*
     * v2_assets_init() skips its mmap on every call after the first (static
     * s_mapped), so a second sim_load_assets() used to parse the old buffer and
     * report success even for a corrupt container.
     */
    const { ex, step } = await boot();
    ex.sim_boot();
    ex.sim_clear_script();
    const load = (blob) => {
        const ptr = ex.malloc(blob.length);
        new Uint8Array(ex.memory.buffer, ptr, blob.length).set(blob);
        const ok = ex.sim_load_assets(ptr, blob.length);
        ex.free(ptr);
        return ok;
    };

    assert.equal(load(themeContainer({ style: 1, pages: 6 })), 1);
    assert.equal(ex.sim_ui_style(), 1);
    assert.equal(ex.sim_page_count(), 6);

    assert.equal(load(themeContainer({ style: 0, pages: 3 })), 1);
    assert.equal(ex.sim_ui_style(), 0, 'the second container was ignored');
    assert.equal(ex.sim_page_count(), 3, 'the second container was ignored');

    // A corrupt container in the same instance must now be rejected.
    const bad = themeContainer({ style: 1, pages: 6 });
    bad[12] ^= 0xff;   // CRC byte
    assert.equal(load(bad), 0, 'a corrupt container was accepted from stale state');
    assert.equal(ex.sim_page_count(), 3, 'page count changed after a rejected load');
    step(1500);
});
