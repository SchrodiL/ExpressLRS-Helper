// The ELRS-style layout is a second draw path. These tests pin the properties
// that are easy to break and invisible in a unit test of the theme module:
//
//   - the style byte actually selects the other layout;
//   - the classic layout matches a recorded frame baseline;
//   - every ELRS page draws real content and paints nothing outside the panel;
//   - page transitions, the device ambient animation and the edit cue are live;
//   - the v1/v2 payload prefix is byte-identical apart from the style byte.
//
// The earlier version of this file was critiqued for tests that passed without
// exercising anything: "classic unchanged" only checked there were >1000 lit
// pixels, and the overflow check passed when there were no accent pixels at
// all. Those assertions now require real content (accent pixel counts) and a
// recorded baseline hash.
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
const { framesToAnimEntry } = await import(base + 'anim-import.js');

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

/* A booted wasm instance with helpers bound to its panel. Pass a style to load
 * a theme; pass null to run with the firmware's built-in stock defaults. */
async function boot(style) {
    const { instance } = await WebAssembly.instantiate(readFileSync(WASM), imports);
    const ex = instance.exports;
    const step = (ms) => {
        const sp = ex.__stack_pointer.value;
        try { ex.sim_run(ms); } catch (e) { if (!(e instanceof Budget)) throw e; }
        finally { ex.__stack_pointer.value = sp; }
    };
    ex.sim_boot();
    ex.sim_clear_script();
    if (style !== null && style !== undefined) {
        const blob = container(style);
        const ptr = ex.malloc(blob.length);
        new Uint8Array(ex.memory.buffer, ptr, blob.length).set(blob);
        const accepted = ex.sim_load_assets(ptr, blob.length);
        ex.free(ptr);
        assert.equal(accepted, 1, 'the firmware rejected the v2 container');
    }
    const panel = () => new Uint16Array(ex.memory.buffer, ex.panel_fb(), W * H).slice();
    const key = (k, atMs, holdMs = 120) => ex.sim_add_press(atMs, holdMs, k);
    return { ex, step, panel, key };
}

const KEY = { right: 2000, left: 1220, center: 750, up: 1060 };

async function render(style, presses = [], totalMs = 2200) {
    const s = await boot(style);
    s.step(1400);
    for (const [at, k] of presses) {
        s.key(k, at);
        s.step(at + 400);
    }
    s.step(totalMs);
    return {
        px: s.panel(),
        scene: s.ex.sim_scene(),
        style: s.ex.sim_ui_style(),
    };
}

const lit = (px) => px.reduce((n, v) => n + (v !== 0 ? 1 : 0), 0);

function countColour(px, colour) {
    let n = 0;
    for (let i = 0; i < px.length; i++) if (px[i] === colour) n++;
    return n;
}

function rightmost(px, colour) {
    let maxX = -1;
    for (let i = 0; i < px.length; i++) {
        if (px[i] === colour) maxX = Math.max(maxX, i % W);
    }
    return maxX;
}

function frameHash(px) {
    let h = 2166136261;
    for (const v of px) { h ^= v; h = Math.imul(h, 16777619); }
    return (h >>> 0).toString(16);
}

function diffPixels(a, b) {
    let n = 0;
    for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) n++;
    return n;
}

test('the style byte selects the layout', async () => {
    const elrs = await render(UI_STYLE.elrs);
    const classic = await render(UI_STYLE.classic);
    assert.equal(elrs.scene, 5, 'both should sit on the device page');
    assert.equal(classic.scene, 5);
    assert.equal(elrs.style, UI_STYLE.elrs, 'firmware must report the ELRS style');
    assert.equal(classic.style, UI_STYLE.classic, 'firmware must report the classic style');
    // Different layouts must not produce the same frame.
    assert.notEqual(frameHash(elrs.px), frameHash(classic.px),
        'the two styles drew identical frames');
});

test('the classic layout matches its recorded frame baseline', async () => {
    /*
     * A pinned hash of the classic pages, recorded after the theme colour and
     * theme_dim fixes. It changes if the classic layout, its palette or the
     * derived greys drift by even one pixel - which the previous version of this
     * test ("lit > 1000") could not detect.
     */
    const device = await render(UI_STYLE.classic, [], 2000);
    assert.equal(frameHash(device.px), 'd0fc1ce8',
        'classic device page drifted from the recorded baseline');

    const quick = await render(UI_STYLE.classic, [[1400, KEY.right]], 3000);
    assert.equal(quick.scene, 7, 'RIGHT must reach the quick page');
    assert.equal(frameHash(quick.px), '6402dc6d',
        'classic quick page drifted from the recorded baseline');
});

test('the derived greys are the stock values, not off by one', async () => {
    /*
     * G1/G2/G4 are derived from text_dim by theme_dim(). Earlier coefficients
     * produced 6339 / 14823 / 19050 instead of the stock 6340 / 14824 / 19051,
     * so the "classic look is unchanged" claim was false by 1 LSB in blue. The
     * classic quick page draws G4 (19051 = 0x4a6b) when the stock theme (no
     * container) is active.
     */
    const s = await boot(null);
    s.step(1400);
    s.key(KEY.right, 1400);
    s.step(3000);
    const px = s.panel();
    assert.ok(countColour(px, 19051) > 50, 'stock G4 (19051) missing from classic quick page');
    assert.equal(countColour(px, 19050), 0, 'derived G4 is 1 LSB low (19050)');
});

test('every ELRS page draws content, and nothing paints past the panel edge', async () => {
    const pages = [
        ['device', []],
        ['quick0', [[1400, KEY.right]]],
        ['quick1', [[1400, KEY.right], [1800, KEY.right]]],
        ['quick2', [[1400, KEY.right], [1800, KEY.right], [2200, KEY.right]]],
        ['model', [[1400, KEY.center]]],
    ];
    for (const [name, presses] of pages) {
        const { px } = await render(UI_STYLE.elrs, presses, 3200);
        assert.ok(lit(px) > 800, `${name} drew almost nothing (${lit(px)} px)`);
        /*
         * Non-vacuous: the accent colour draws every value, chip ring, tile
         * border and the header title, so require it to be present in quantity.
         * An earlier version returned -1 when there were no accent pixels and
         * passed `-1 <= 236` on a blank screen.
         */
        const accentPx = countColour(px, ACCENT);
        assert.ok(accentPx > 200, `${name}: only ${accentPx} accent pixels - is anything drawn?`);
        const right = rightmost(px, ACCENT);
        assert.ok(right <= 236, `${name}: accent painted at x=${right}, past the row column`);
        /*
         * The body (below the header bar, which is full width) must leave the
         * last two columns empty. Checked for every colour, not just accent: a
         * white overflow at x=239 previously slipped through.
         */
        let edge = 0;
        for (let y = 19; y < H; y++) {
            for (let x = 238; x < W; x++) {
                if (px[y * W + x] !== 0) edge++;
            }
        }
        assert.equal(edge, 0, `${name}: ${edge} body pixels painted in the last two columns`);
    }
});

test('the model page id is not covered by the tile strip', async () => {
    /*
     * The model hero used to sit at scale 5 (rows 82..116) while the tile strip
     * started at row 106 and was drawn afterwards, erasing the bottom third of
     * the digits on every model page. The fix moves the hero above the tiles;
     * assert the id rows have ink and the strip starts below them.
     */
    const { px } = await render(UI_STYLE.elrs, [[1400, KEY.center]], 3200);
    let idInk = 0;
    for (let y = 70; y < 98; y++) {
        for (let x = 10; x < 80; x++) if (px[y * W + x] !== 0) idInk++;
    }
    assert.ok(idInk > 200, `expected the model id glyphs in rows 70..97, got ${idInk} px`);
    // Row 106 is the top border of the tile strip; the id must end before it.
    let idAtTiles = 0;
    for (let y = 100; y < 106; y++) {
        for (let x = 10; x < 80; x++) if (px[y * W + x] !== 0) idAtTiles++;
    }
    assert.equal(idAtTiles, 0, 'stray pixels between the hero box and the tile strip');
});

test('the page transition is animated in the ELRS layer', async () => {
    const s = await boot(UI_STYLE.elrs);
    s.step(1400);
    s.key(KEY.right, 1400);
    const samples = [];
    for (const t of [1460, 1520, 1580, 1640, 1740, 1900]) {
        s.step(t);
        samples.push(s.panel());
    }
    const final = samples[samples.length - 1];
    // The first sampled frame is mid-dissolve and differs from the final page.
    assert.ok(diffPixels(samples[0], final) > 0, 'no dissolve visible after the key press');
    // The dissolve completes. The frames themselves keep changing now that the
    // ELRS pages animate all the time, so "last two frames are identical" no
    // longer distinguishes a finished dissolve from a running one; ask the
    // firmware's own transition flag instead.
    assert.equal(s.ex.sim_slide_active(), 0, 'the dissolve never settled');
});

test('the ELRS device page has an ambient animation', async () => {
    /*
     * The classic device page sweeps the antenna arcs; for the ELRS layout the
     * sweep is disabled (the icon would overlap the Antenna row), and the page
     * carries the header highlight, the breathing selection band, the pulsing
     * link pip and the signal-bar wave instead. Two frames 300 ms apart must
     * differ by far more than the old 4 tiny bars (which moved at most 68 px).
     */
    const s = await boot(UI_STYLE.elrs);
    s.step(1600);
    const a = s.panel();
    s.step(1900);
    const b = s.panel();
    assert.ok(diffPixels(a, b) > 800,
        `the ELRS device page barely moves (${diffPixels(a, b)} px in 300 ms)`);
});

test('the quick and model pages animate with no input at all', async () => {
    // Both pages used to be completely still (0 changed pixels).
    const quick = await boot(UI_STYLE.elrs);
    quick.key(KEY.right, 1400);
    quick.step(1900);
    const q1 = quick.panel();
    quick.step(2200);
    const q2 = quick.panel();
    assert.ok(diffPixels(q1, q2) > 800,
        `the ELRS quick page is static (${diffPixels(q1, q2)} px in 300 ms)`);

    const model = await boot(UI_STYLE.elrs);
    model.key(KEY.center, 1400);
    model.step(1900);
    assert.equal(model.ex.sim_scene(), 6, 'CENTER on the device page must open the model page');
    const m1 = model.panel();
    model.step(2200);
    const m2 = model.panel();
    assert.ok(diffPixels(m1, m2) > 800,
        `the ELRS model page is static (${diffPixels(m1, m2)} px in 300 ms)`);
});

test('the ELRS selection band breathes between two tints', async () => {
    const s = await boot(UI_STYLE.elrs);
    s.key(KEY.right, 1400);
    s.step(1900);
    const a = s.panel();
    s.step(2200);
    const b = s.panel();
    // (60,28) is band, to the right of the label and left of the value chip.
    assert.notEqual(a[28 * W + 60], b[28 * W + 60],
        'the selected row band never changes tint');
});

test('the ELRS header highlight glides across and turns back', async () => {
    /*
     * Rows 17..18 of the header are free of text, so the only non-panel pixels
     * there are the highlight. Track its left edge over a full sweep: it has to
     * travel one way, turn, and come back - a blinking bar would not.
     */
    const s = await boot(UI_STYLE.elrs);
    const PANEL = s.ex.sim_theme_color_panel();
    const start = (px) => {
        for (let x = 0; x < W; x++) if (px[17 * W + x] !== PANEL) return x;
        return -1;
    };
    const at = {};
    for (const t of [1500, 1800, 2200, 2600, 3200, 3600]) {
        s.step(t);
        at[t] = start(s.panel());
    }
    for (const [t, x] of Object.entries(at)) {
        assert.ok(x >= 0 && x <= W - 40, `t=${t}: the highlight is off the panel (x=${x})`);
    }
    assert.ok(at[2200] < at[1800] - 20, `highlight did not glide left: ${at[1800]} -> ${at[2200]}`);
    assert.ok(at[3200] > at[2600] + 20, `highlight did not turn back: ${at[2600]} -> ${at[3200]}`);
});

test('the boot splash shows a progress bar filling over the splash', async () => {
    const s = await boot(UI_STYLE.elrs);
    const samples = [];
    for (const t of [150, 450, 750, 1050]) {
        s.step(t);
        const px = s.panel();
        let accent = 0;
        for (let x = 24; x < 144; x++) {
            if (px[123 * W + x] === ACCENT) accent++;
        }
        samples.push(accent);
    }
    for (let i = 1; i < samples.length; i++) {
        assert.ok(samples[i] > samples[i - 1] + 10,
            `splash progress did not grow: ${samples.join(' -> ')}`);
    }
    assert.ok(samples[samples.length - 1] > 90,
        `splash progress stalls near the end: ${samples.join(' -> ')}`);
});

test('the ELRS edit frame pulses while editing and rests while browsing', async () => {
    const s = await boot(UI_STYLE.elrs);
    s.key(KEY.right, 1400);
    s.step(1900);
    const rest = s.panel();
    s.step(2200);
    // Left border of the hero box, mid-height. Browsing paints it a fixed grey.
    assert.equal(rest[90 * W + 6], s.panel()[90 * W + 6],
        'the hero frame changed while merely browsing');

    s.key(KEY.center, 2200);
    const tints = new Set();
    for (const t of [2500, 2650, 2800, 2950, 3100, 3250, 3400]) {
        s.step(t);
        tints.add(s.panel()[90 * W + 6]);
    }
    assert.ok(tints.size >= 3,
        `the edit frame did not pulse (only ${tints.size} distinct border colours)`);
});

test('an animated background plays frame by frame in the simulator', async () => {
    /*
     * Theme background animations (asset type 3) are a separate path from the
     * built-in page motion: the firmware decodes the next frame of the clip and
     * blits it before drawing the page. A two-frame red/blue clip assigned to
     * the device page must alternate there.
     */
    const red = new Uint8ClampedArray(W * H * 4);
    const blue = new Uint8ClampedArray(W * H * 4);
    for (let i = 0; i < W * H; i++) {
        red[i * 4] = 255; red[i * 4 + 3] = 255;
        blue[i * 4 + 2] = 255; blue[i * 4 + 3] = 255;
    }
    const anim = framesToAnimEntry([
        { width: W, height: H, data: red },
        { width: W, height: H, data: blue },
    ], 200, 'blink');
    const theme = packTheme({
        version: 2, pageCount: 6, quickRows: 3, fontIndex: 0xff,
        pageOrder: [0, 1, 2, 3, 4, 5],
        sceneBg: new Array(25).fill(0xff).map((_, scene) => (scene === 5 ? 0x80 : 0xff)),
        sceneDim: new Array(25).fill(0),
        quickRowOrder: [0, 1, 2],
        colors: { bg: 0, panel: 0x0841, accent: ACCENT, alert: 0xf800,
                  text: 0xef7d, textDim: 0x8410 },
        uiStyle: UI_STYLE.elrs,
    });
    const blob = packContainer([
        { type: 0, format: 0, name: 'theme', data: theme },
        anim,
    ]);
    const { instance } = await WebAssembly.instantiate(readFileSync(WASM), imports);
    const ex = instance.exports;
    const step = (ms) => {
        const sp = ex.__stack_pointer.value;
        try { ex.sim_run(ms); } catch (e) { if (!(e instanceof Budget)) throw e; }
        finally { ex.__stack_pointer.value = sp; }
    };
    ex.sim_boot();
    ex.sim_clear_script();
    const ptr = ex.malloc(blob.length);
    new Uint8Array(ex.memory.buffer, ptr, blob.length).set(blob);
    assert.equal(ex.sim_load_assets(ptr, blob.length), 1, 'the firmware rejected the animated background');
    ex.free(ptr);
    const panel = () => new Uint16Array(ex.memory.buffer, ex.panel_fb(), W * H).slice();
    step(1600);
    const seen = new Set();
    // 50 ms per frame; sample every 25 ms so both frames are visited.
    for (const t of [1600, 1625, 1650, 1675, 1700, 1725]) {
        step(t);
        seen.add(panel()[100 * W + 1]);   // left margin, clear of rows and tiles
    }
    assert.equal(seen.size, 2, `expected both clip frames on screen, saw ${seen.size}`);
});

test('entering edit mode visibly changes the ELRS screen', async () => {
    /*
     * Previously pressing CENTER changed 0 pixels in the ELRS layer: the
     * selected row looked identical in browse and edit mode, so the user was
     * never told they were editing.
     */
    const s = await boot(UI_STYLE.elrs);
    s.step(1400);
    s.key(KEY.right, 1400);
    s.step(1900);
    const browse = s.panel();
    s.key(KEY.center, 1900);
    s.step(2400);
    const edit = s.panel();
    assert.ok(diffPixels(browse, edit) > 200,
        `entering edit mode changed only ${diffPixels(browse, edit)} px`);
});

test('a v2 payload is one byte longer than v1 and keeps the prefix', async () => {
    const v1 = packTheme({ version: 1, pageCount: 3 });
    const v2 = packTheme({ version: 2, pageCount: 3, uiStyle: UI_STYLE.elrs });
    assert.equal(v1.length, THEME_BYTES_V1);
    assert.equal(v2.length, THEME_BYTES_V2);
    // Every prefix byte except the version byte (0) must match: 1..89.
    for (let i = 1; i < THEME_BYTES_V1; i++) {
        assert.equal(v2[i], v1[i], `prefix byte ${i} differs between v1 and v2`);
    }
    assert.equal(v2[THEME_BYTES_V1], UI_STYLE.elrs);
});
