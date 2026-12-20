// The palette now comes from the theme. Two things must hold:
//   1. the default theme reproduces the historical colours exactly, so existing
//      devices look unchanged;
//   2. a custom theme actually reaches the panel, so colour editing is not a
//      no-op (it was, before v2_ui.c started calling the theme accessors).
import { readFileSync } from 'node:fs';
import test from 'node:test';
import assert from 'node:assert/strict';

const WASM = new URL('../../simulator/vendor/ui.wasm', import.meta.url);

class Budget extends Error {}
const imports = {
    env: { js_yield() { throw new Budget('b'); } },
    wasi_snapshot_preview1: new Proxy({}, {
        get(_t, n) { return n === 'proc_exit' ? () => { throw new Budget('e'); } : () => 0; },
    }),
};

async function boot(containerBytes) {
    const { instance } = await WebAssembly.instantiate(readFileSync(WASM), imports);
    const ex = instance.exports;
    const step = (ms) => {
        const sp = ex.__stack_pointer.value;
        try { ex.sim_run(ms); } catch (e) { if (!(e instanceof Budget)) throw e; }
        finally { ex.__stack_pointer.value = sp; }
    };
    const panel = () => new Uint16Array(ex.memory.buffer, ex.panel_fb(), 240 * 135).slice();
    ex.sim_boot();
    ex.sim_clear_script();
    if (containerBytes) {
        const ptr = ex.malloc(containerBytes.length);
        new Uint8Array(ex.memory.buffer, ptr, containerBytes.length).set(containerBytes);
        assert.equal(ex.sim_load_assets(ptr, containerBytes.length), 1,
            'the firmware rejected the test container');
        ex.free(ptr);
    }
    step(2000);
    return { ex, step, panel };
}

function rgb565(r, g, b) {
    return ((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3);
}

test('the default palette is the historical one', async () => {
    const { ex } = await boot(null);
    // Values from v2_display.h, which v2_theme.c installs as defaults.
    assert.equal(ex.sim_color_bg(), rgb565(0, 0, 0));
    assert.equal(ex.sim_theme_color_panel(), rgb565(12, 12, 16));
    assert.equal(ex.sim_theme_color_accent(), rgb565(255, 96, 28));
    assert.equal(ex.sim_theme_color_alert(), rgb565(255, 36, 48));
    assert.equal(ex.sim_theme_color_text(), rgb565(238, 238, 242));
    assert.equal(ex.sim_theme_color_text_dim(), rgb565(128, 128, 140));
});

test('the default palette is what the panel is actually drawn with', async () => {
    /*
     * The accessor checks above pass even if the UI ignored the theme and used
     * the stock macros. Check the rendered panel contains the stock colours.
     */
    const { panel } = await boot(null);
    const px = panel();
    const count = (c) => px.reduce((n, v) => n + (v === c ? 1 : 0), 0);
    assert.ok(count(rgb565(0, 0, 0)) > 1000, 'black page background expected');
    assert.ok(count(rgb565(255, 96, 28)) > 500, 'stock orange accent expected on the panel');
    assert.ok(count(rgb565(238, 238, 242)) > 1000, 'stock text colour expected on the panel');
    assert.ok(count(rgb565(128, 128, 140)) > 100, 'stock dim text expected on the panel');
});

test('a custom accent reaches the panel and replaces the stock one', async () => {
    const { Simulator } = await import('../../simulator/js/simulator.js');
    const { packContainer } = await import('../../simulator/js/format.js');
    const { packTheme } = await import('../../simulator/js/theme-format.js');

    globalThis.fetch = async () => ({
        ok: true, status: 200,
        arrayBuffer: async () => {
            const b = readFileSync(new URL('../../simulator/vendor/ui.rv32.elf', import.meta.url));
            return b.buffer.slice(b.byteOffset, b.byteOffset + b.byteLength);
        },
    });

    const accent = rgb565(0, 255, 0);   // pure green: impossible as a default
    const theme = packTheme({
        version: 1, pageCount: 6, quickRows: 3, fontIndex: 0xff,
        pageOrder: [0, 1, 2, 3, 4, 5],
        sceneBg: new Array(25).fill(0xff), sceneDim: new Array(25).fill(0),
        quickRowOrder: [0, 1, 2],
        colors: { bg: 0, panel: rgb565(12, 12, 16), accent,
                  alert: rgb565(255, 36, 48), text: rgb565(238, 238, 242),
                  textDim: rgb565(128, 128, 140) },
    });
    const blob = packContainer([{ type: 0, format: 0, name: 'theme', data: theme }]);

    const sim = await Simulator.load('ui.rv32.elf');
    sim.boot(blob);
    sim.step(2000);
    const px = sim.readPanel();
    const hits = px.reduce((n, v) => n + (v === accent ? 1 : 0), 0);
    assert.ok(hits > 100, `the theme accent must appear on the panel, found ${hits} px`);
    // If the UI still used the stock macro, the stock orange would be there too.
    const stock = px.reduce((n, v) => n + (v === rgb565(255, 96, 28) ? 1 : 0), 0);
    assert.equal(stock, 0, `stock orange still painted (${stock} px) - the UI ignored the theme`);
});

test('without a theme the built-in palette is used, not zeroes', async () => {
    // The failure mode colour support introduced: with the palette zeroed,
    // background and text collapse to one value and the panel renders black.
    const { ex, panel } = await boot(null);
    assert.ok(ex.sim_page_count() > 0, 'defaults must be installed at boot');
    const lit = panel().reduce((n, v) => n + (v !== 0 ? 1 : 0), 0);
    assert.ok(lit > 1000, `expected a drawn screen with the default palette, got ${lit}`);
});
