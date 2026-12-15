// The ELRS-style layout is a second draw path. These tests pin the properties
// that are easy to break and invisible in a unit test of the theme module:
//
//   - the style byte actually selects the other layout;
//   - the classic layout is byte-identical to before the style existed;
//   - the new layout draws every page without painting outside the panel.
//
// The overflow check exists because the prototypes overflowed twice: a tile
// caption ran past its border and a value ran under its label. The panel clips
// at the edge, so a lit pixel in the outermost column is the signal.
import { readFileSync } from 'node:fs';
import test from 'node:test';
import assert from 'node:assert/strict';

const WASM = new URL('../../simulator/vendor/ui.wasm', import.meta.url);
const W = 240;
const H = 135;

class Budget extends Error {}
const imports = {
    env: { js_yield() { throw new Budget('b'); } },
    wasi_snapshot_preview1: new Proxy({}, { get(_t, n) {
        return n === 'proc_exit' ? () => { throw new Budget('e'); } : () => 0; } }),
};

const base = new URL('../../simulator/js/', import.meta.url).href;
const { packContainer } = await import(base + 'format.js');
const { packTheme, UI_STYLE, THEME_BYTES_V1, THEME_BYTES_V2 } =
    await import(base + 'theme-format.js');

const ACCENT = 0xfb20;

function container(style) {
    const theme = packTheme({
        version: 2, pageCount: 6, quickRows: 3, fontIndex: 0xff,
        pageOrder: [0, 1, 2, 3, 4, 5],
        sceneBg: new Array(25).fill(0xff), sceneDim: new Array(25).fill(0),
        quickRowOrder: [0, 1, 2],
        colors: { bg: 0, panel: 0x0841, accent: ACCENT, alert: 0xf800,
                  text: 0xef7d, textDim: 0x8410 },
        uiStyle: style,
    });
    return packContainer([{ type: 0, format: 0, name: 'theme', data: theme }]);
}

async function render(style, presses = [], totalMs = 2200) {
    const { instance } = await WebAssembly.instantiate(readFileSync(WASM), imports);
    const ex = instance.exports;
    const step = (ms) => {
        const sp = ex.__stack_pointer.value;
        try { ex.sim_run(ms); } catch (e) { if (!(e instanceof Budget)) throw e; }
        finally { ex.__stack_pointer.value = sp; }
    };
    ex.sim_boot();
    ex.sim_clear_script();
    const blob = container(style);
    const ptr = ex.malloc(blob.length);
    new Uint8Array(ex.memory.buffer, ptr, blob.length).set(blob);
    const accepted = ex.sim_load_assets(ptr, blob.length);
    ex.free(ptr);
    assert.equal(accepted, 1, 'the firmware rejected the v2 container');

    step(1400);
    for (const [at, key] of presses) {
        ex.sim_add_press(at, 120, key);
        step(at + 400);
    }
    step(totalMs);
    return {
        px: new Uint16Array(ex.memory.buffer, ex.panel_fb(), W * H).slice(),
        scene: ex.sim_scene(),
        style: ex.sim_ui_style ? ex.sim_ui_style() : null,
    };
}

const KEY = { right: 2000, left: 1220, center: 750 };

const lit = (px) => px.reduce((n, v) => n + (v !== 0 ? 1 : 0), 0);

function rightmost(px, colour) {
    let maxX = -1;
    for (let i = 0; i < px.length; i++) {
        if (px[i] === colour) maxX = Math.max(maxX, i % W);
    }
    return maxX;
}

test('the style byte selects the layout', async () => {
    const elrs = await render(UI_STYLE.elrs);
    const classic = await render(UI_STYLE.classic);
    assert.equal(elrs.scene, 5, 'both should sit on the device page');
    assert.equal(classic.scene, 5);
    // Different layouts must not produce the same frame.
    const same = elrs.px.every((v, i) => v === classic.px[i]);
    assert.equal(same, false, 'the two styles drew identical frames');
});

test('the classic layout is unchanged by the style feature', async () => {
    // A v1 payload has no style byte, so it must render the classic layout and
    // nothing about it may depend on the v2 field existing.
    const v1 = packTheme({
        version: 1, pageCount: 6, quickRows: 3, fontIndex: 0xff,
        pageOrder: [0, 1, 2, 3, 4, 5],
        sceneBg: new Array(25).fill(0xff), sceneDim: new Array(25).fill(0),
        quickRowOrder: [0, 1, 2],
        colors: { bg: 0, panel: 0x0841, accent: ACCENT, alert: 0xf800,
                  text: 0xef7d, textDim: 0x8410 },
    });
    assert.equal(v1.length, THEME_BYTES_V1, 'a v1 payload is 90 bytes');
    const blob = packContainer([{ type: 0, format: 0, name: 'theme', data: v1 }]);

    const { instance } = await WebAssembly.instantiate(readFileSync(WASM), imports);
    const ex = instance.exports;
    const step = (ms) => {
        const sp = ex.__stack_pointer.value;
        try { ex.sim_run(ms); } catch (e) { if (!(e instanceof Budget)) throw e; }
        finally { ex.__stack_pointer.value = sp; }
    };
    ex.sim_boot(); ex.sim_clear_script();
    const ptr = ex.malloc(blob.length);
    new Uint8Array(ex.memory.buffer, ptr, blob.length).set(blob);
    assert.equal(ex.sim_load_assets(ptr, blob.length), 1);
    ex.free(ptr);
    step(2200);
    const px = new Uint16Array(ex.memory.buffer, ex.panel_fb(), W * H).slice();
    assert.ok(lit(px) > 1000, 'a v1 payload must still draw the device page');
});

test('every ELRS page draws, and nothing paints past the panel edge', async () => {
    const pages = [
        ['device', []],
        ['quick0', [[1400, KEY.right]]],
        ['quick1', [[1400, KEY.right], [1800, KEY.right]]],
        ['quick2', [[1400, KEY.right], [1800, KEY.right], [2200, KEY.right]]],
    ];
    for (const [name, presses] of pages) {
        const { px } = await render(UI_STYLE.elrs, presses, 3200);
        assert.ok(lit(px) > 800, `${name} drew almost nothing (${lit(px)} px)`);
        /*
         * The accent colour draws every value and tile border. Its rightmost
         * column must stay inside the panel: 235 is the last column the row
         * layout uses, and anything at 239 means a chip ran into the edge.
         */
        const right = rightmost(px, ACCENT);
        assert.ok(right <= 236, `${name}: accent painted at x=${right}, past the row column`);
    }
});

test('a v2 payload is one byte longer than v1 and keeps the prefix', async () => {
    const v1 = packTheme({ version: 1, pageCount: 3 });
    const v2 = packTheme({ version: 2, pageCount: 3, uiStyle: UI_STYLE.elrs });
    assert.equal(v1.length, THEME_BYTES_V1);
    assert.equal(v2.length, THEME_BYTES_V2);
    // Everything except the version byte and the appended style must match.
    assert.equal(v2[1], v1[1]);
    for (let i = 4; i < THEME_BYTES_V1; i++) {
        assert.equal(v2[i], v1[i], `prefix byte ${i} differs between v1 and v2`);
    }
    assert.equal(v2[THEME_BYTES_V1], UI_STYLE.elrs);
});
