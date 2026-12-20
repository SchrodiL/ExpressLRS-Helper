// The ELRS-style layout is a second draw path. These tests pin the properties
// that are easy to break and invisible in a unit test of the theme module:
//
//   - the style byte actually selects the other layout;
//   - the classic layout matches a recorded frame baseline;
//   - every ELRS page draws real content and paints nothing outside the panel;
//   - page transitions, the device ambient animation and the edit cue are live;
//   - the v1/v2 payload prefix is byte-identical apart from the style byte.
//
// The firmware boots into its bridge/monitor mode (home page + telemetry ring),
// so tests that need the settings pages enter settings mode through the real
// long-press-CENTER confirmation dialog first.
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
// main/v2/v2_key.c's ladder calibration (2026-12-17 bridge board).
const KEY = { center: 1615, up: 2330, left: 2540, right: 3325, down: 3820 };

function container(style, quickRowOrder = [0, 1, 2]) {
    const theme = packTheme({
        version: 2, pageCount: 6, quickRows: 3, fontIndex: 0xff,
        pageOrder: [0, 1, 2, 3, 4, 5],
        sceneBg: new Array(25).fill(0xff), sceneDim: new Array(25).fill(0),
        quickRowOrder,
        colors: { bg: 0, panel: 0x0841, accent: ACCENT, alert: 0xf800,
                  text: 0xef7d, textDim: 0x8410 },
        uiStyle: style,
    });
    return packContainer([{ type: 0, format: 0, name: 'theme', data: theme }]);
}

/* A booted wasm instance with helpers bound to its panel. Pass a style to load
 * a theme; pass null to run with the firmware's built-in stock defaults. */
async function boot(style, containerOverride = null) {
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
        const blob = containerOverride ?? container(style);
        const ptr = ex.malloc(blob.length);
        new Uint8Array(ex.memory.buffer, ptr, blob.length).set(blob);
        const accepted = ex.sim_load_assets(ptr, blob.length);
        ex.free(ptr);
        assert.equal(accepted, 1, 'the firmware rejected the v2 container');
    }
    const panel = () => new Uint16Array(ex.memory.buffer, ex.panel_fb(), W * H).slice();
    let t = 1400;
    step(t);
    const driver = {
        now: () => t,
        advance: (ms) => { t += ms; step(t); },
        tap: (key, hold = 120) => {
            ex.sim_add_press(t + 30, hold, KEY[key]);
            t += 30 + hold + 260;
            step(t);
        },
        pressAndSettle: (key, hold, settle) => {
            ex.sim_add_press(t + 30, hold, KEY[key]);
            t += 30 + hold + settle;
            step(t);
        },
        enterSettings: () => {
            driver.pressAndSettle('center', 950, 700);
            assert.equal(ex.sim_scene(), 15, 'long CENTER must open the confirmation dialog');
            driver.pressAndSettle('center', 120, 700);
            assert.equal(ex.sim_monitor_mode(), 0, 'CONFIRM must enter settings mode');
        },
    };
    return { ex, step, panel, ...driver };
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
    /* Both boot into the monitor home page (SC_DEVICE, 0) in the two styles:
     * the ELRS header-page layout against the classic bridge page. */
    const elrs = await boot(UI_STYLE.elrs);
    const classic = await boot(UI_STYLE.classic);
    assert.equal(elrs.ex.sim_scene(), 0, 'boot should sit on the device page');
    assert.equal(classic.ex.sim_scene(), 0);
    assert.equal(elrs.ex.sim_ui_style(), UI_STYLE.elrs, 'firmware must report the ELRS style');
    assert.equal(classic.ex.sim_ui_style(), UI_STYLE.classic, 'firmware must report the classic style');
    // Different layouts must not produce the same frame.
    assert.notEqual(frameHash(elrs.panel()), frameHash(classic.panel()),
        'the two styles drew identical frames');
});

test('the classic layout matches its recorded frame baseline', async () => {
    /*
     * Pinned hashes of the classic pages, re-recorded after syncing the
     * upstream UI rewrite (monitor home, settings device page, first quick
     * page). They change if the classic drawing, its palette or the derived
     * greys drift by even one pixel.
     */
    const s = await boot(UI_STYLE.classic);
    s.advance(600);
    assert.equal(s.ex.sim_scene(), 0);
    assert.equal(frameHash(s.panel()), '2530f180', 'classic monitor home drifted');

    s.enterSettings();
    assert.equal(s.ex.sim_monitor_mode(), 0);
    assert.equal(frameHash(s.panel()), 'ea7c743b', 'classic settings device page drifted');

    s.tap('right');
    assert.equal(s.ex.sim_scene(), 2, 'RIGHT must reach the quick page');
    assert.equal(frameHash(s.panel()), '6402dc6d', 'classic quick page drifted');
});

test('the derived greys are the stock values, not off by one', async () => {
    /*
     * G1/G2/G4 are derived from text_dim by theme_dim(). Earlier coefficients
     * produced 6339 / 14823 / 19050 instead of the stock 6340 / 14824 / 19051,
     * so the "classic look is unchanged" claim was false by 1 LSB in blue. The
     * stock classic quick page draws G4 (19051 = 0x4a6b).
     */
    const s = await boot(null);
    s.enterSettings();
    s.tap('right');
    assert.equal(s.ex.sim_scene(), 2, 'RIGHT must reach the quick page');
    const px = s.panel();
    assert.ok(countColour(px, 19051) > 50, 'stock G4 (19051) missing from classic quick page');
    assert.equal(countColour(px, 19050), 0, 'derived G4 is 1 LSB low (19050)');
});

test('every ELRS page draws content, and nothing paints past the panel edge', async () => {
    const s = await boot(UI_STYLE.elrs);
    s.enterSettings();
    const pages = [
        ['device', () => s.panel()],
        ['quick0', () => { s.tap('right'); return s.panel(); }],
        ['quick1', () => { s.tap('right'); return s.panel(); }],
        ['quick2', () => { s.tap('right'); return s.panel(); }],
    ];
    for (const [name, grab] of pages) {
        const px = grab();
        assert.ok(lit(px) > 800, `${name} drew almost nothing (${lit(px)} px)`);
        /*
         * Non-vacuous: the accent colour draws every value, chip ring, tile
         * border and the header title, so require it to be present in quantity.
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

    const model = await boot(UI_STYLE.elrs);
    model.enterSettings();
    model.tap('center');
    assert.equal(model.ex.sim_scene(), 1, 'CENTER on the device page must open the model page');
    const mpx = model.panel();
    assert.ok(lit(mpx) > 800, `model drew almost nothing (${lit(mpx)} px)`);
    assert.ok(countColour(mpx, ACCENT) > 200, 'model page has almost no accent ink');
});

test('the model page id is not covered by the tile strip', async () => {
    /*
     * The model hero used to sit at scale 5 (rows 82..116) while the tile strip
     * started at row 106 and was drawn afterwards, erasing the bottom third of
     * the digits on every model page. The fix moves the hero above the tiles;
     * assert the id rows have ink and the strip starts below them.
     */
    const s = await boot(UI_STYLE.elrs);
    s.enterSettings();
    s.tap('center');
    assert.equal(s.ex.sim_scene(), 1);
    const px = s.panel();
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
    s.enterSettings();
    const t0 = s.now();
    s.ex.sim_add_press(t0 + 30, 120, KEY.right);
    const samples = [];
    for (const at of [80, 140, 200, 260, 320, 460]) {
        s.step(t0 + at);
        samples.push(s.panel());
    }
    const final = s.panel();
    // An early sample is mid-dissolve and differs from the final page.
    assert.ok(diffPixels(samples[0], final) > 0, 'no dissolve visible after the key press');
    // The dissolve completes: ask the firmware's own transition flag instead of
    // comparing frames (the ELRS pages animate all the time).
    assert.equal(s.ex.sim_slide_active(), 0, 'the dissolve never settled');
    assert.equal(s.ex.sim_scene(), 2);
});

test('the ELRS device page has an ambient animation', async () => {
    /*
     * Every ELRS page carries the header highlight, the breathing selection
     * band and the pulsing link pip; two frames 300 ms apart must differ by far
     * more than the old 4 tiny signal bars (which moved at most 68 px).
     */
    const s = await boot(UI_STYLE.elrs);
    s.enterSettings();
    const a = s.panel();
    s.advance(300);
    const b = s.panel();
    assert.ok(diffPixels(a, b) > 800,
        `the ELRS device page barely moves (${diffPixels(a, b)} px in 300 ms)`);
});

test('the quick and model pages animate with no input at all', async () => {
    const quick = await boot(UI_STYLE.elrs);
    quick.enterSettings();
    quick.tap('right');
    assert.equal(quick.ex.sim_scene(), 2);
    const q1 = quick.panel();
    quick.advance(300);
    const q2 = quick.panel();
    assert.ok(diffPixels(q1, q2) > 800,
        `the ELRS quick page is static (${diffPixels(q1, q2)} px in 300 ms)`);

    const model = await boot(UI_STYLE.elrs);
    model.enterSettings();
    model.tap('center');
    assert.equal(model.ex.sim_scene(), 1, 'CENTER on the device page must open the model page');
    const m1 = model.panel();
    model.advance(300);
    const m2 = model.panel();
    assert.ok(diffPixels(m1, m2) > 800,
        `the ELRS model page is static (${diffPixels(m1, m2)} px in 300 ms)`);
});

test('the ELRS selection band breathes between two tints', async () => {
    const s = await boot(UI_STYLE.elrs);
    s.enterSettings();
    s.tap('right');
    assert.equal(s.ex.sim_scene(), 2);
    const a = s.panel();
    s.advance(300);
    const b = s.panel();
    // (90, 28) is band: inside the selected row, clear of the label and value.
    assert.notEqual(a[28 * W + 90], b[28 * W + 90],
        'the selected row band never changes tint');
});

test('the ELRS header highlight glides across and turns back', async () => {
    /*
     * Rows 17..18 of the header are free of text, so the only non-panel pixels
     * there are the highlight. Track its left edge over three seconds: it has
     * to travel and reverse at least once - a blinking bar would not.
     */
    const s = await boot(UI_STYLE.elrs);
    s.enterSettings();
    const PANEL = s.ex.sim_theme_color_panel();
    const startAt = (px) => {
        for (let x = 0; x < W; x++) if (px[17 * W + x] !== PANEL) return x;
        return -1;
    };
    const xs = [];
    for (let i = 0; i < 22; i++) {
        s.advance(150);
        const x = startAt(s.panel());
        assert.ok(x >= 0 && x <= W - 40, `the highlight is off the panel (x=${x})`);
        xs.push(x);
    }
    let reversals = 0;
    for (let i = 1; i + 1 < xs.length; i++) {
        if (xs[i] > xs[i - 1] && xs[i] > xs[i + 1]) reversals++;
        if (xs[i] < xs[i - 1] && xs[i] < xs[i + 1]) reversals++;
    }
    assert.ok(Math.max(...xs) - Math.min(...xs) > 100,
        `the highlight barely moved: ${xs.join(',')}`);
    assert.ok(reversals >= 1, `the highlight never turned back: ${xs.join(',')}`);
});

test('entering edit mode visibly changes the ELRS screen', async () => {
    /*
     * Previously pressing CENTER changed 0 pixels in the ELRS layer: the
     * selected row looked identical in browse and edit mode, so the user was
     * never told they were editing.
     */
    const s = await boot(UI_STYLE.elrs);
    s.enterSettings();
    s.tap('right');
    assert.equal(s.ex.sim_scene(), 2);
    const browse = s.panel();
    s.tap('center');
    const edit = s.panel();
    assert.ok(diffPixels(browse, edit) > 200,
        `entering edit mode changed only ${diffPixels(browse, edit)} px`);
});

test('the ELRS edit frame pulses while editing and rests while browsing', async () => {
    const s = await boot(UI_STYLE.elrs);
    s.enterSettings();
    s.tap('right');
    assert.equal(s.ex.sim_scene(), 2);
    const rest = s.panel();
    s.advance(300);
    // Left border of the hero box, mid-height. Browsing paints it a fixed grey.
    assert.equal(rest[90 * W + 6], s.panel()[90 * W + 6],
        'the hero frame changed while merely browsing');

    s.tap('center');
    const tints = new Set();
    for (let i = 0; i < 7; i++) {
        s.advance(150);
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
     * the device page must alternate there. The device page is scene 0 in the
     * current scene_t, and the ELRS monitor home leaves (1, 100) clear of rows
     * and tiles so the background shows through.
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
        sceneBg: new Array(25).fill(0xff).map((_, scene) => (scene === 0 ? 0x80 : 0xff)),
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
    const s = await boot(UI_STYLE.elrs, blob);
    const seen = new Set();
    // 50 ms per frame; sample every 25 ms so both frames are visited.
    for (const at of [1600, 1625, 1650, 1675, 1700, 1725]) {
        s.step(at);
        seen.add(s.panel()[100 * W + 1]);
    }
    assert.equal(seen.size, 2, `expected both clip frames on screen, saw ${seen.size}`);
});

function containerV3({ speed = 100, curve = 0, style = UI_STYLE.elrs } = {}) {
    const theme = packTheme({
        version: 3, pageCount: 6, quickRows: 3, fontIndex: 0xff,
        pageOrder: [0, 1, 2, 3, 4, 5],
        sceneBg: new Array(25).fill(0xff), sceneDim: new Array(25).fill(0),
        quickRowOrder: [0, 1, 2],
        colors: { bg: 0, panel: 0x0841, accent: ACCENT, alert: 0xf800,
                  text: 0xef7d, textDim: 0x8410 },
        uiStyle: style, animSpeed: speed, animCurve: curve,
    });
    return packContainer([{ type: 0, format: 0, name: 'theme', data: theme }]);
}

test('the v3 motion profile reaches the firmware and changes transition timing', async () => {
    const defaults = await boot(UI_STYLE.elrs);
    assert.equal(defaults.ex.sim_theme_anim_speed(), 100);
    assert.equal(defaults.ex.sim_theme_anim_curve(), 0);

    const slow = await boot(UI_STYLE.elrs, containerV3({ speed: 50, curve: 2 }));
    assert.equal(slow.ex.sim_theme_anim_speed(), 50);
    assert.equal(slow.ex.sim_theme_anim_curve(), 2);

    const slideAt180 = async (speed) => {
        const s = await boot(UI_STYLE.elrs, containerV3({ speed }));
        s.enterSettings();
        // The particle transition from the confirm dialog also follows the
        // motion speed; let the slowest profile finish before the next key.
        s.advance(1000);
        const t0 = s.now();
        s.ex.sim_add_press(t0 + 30, 120, KEY.right);
        s.step(t0 + 180);
        return { active: s.ex.sim_slide_active(), scene: s.ex.sim_scene() };
    };
    // The default slide lasts 200 ms: 200% finishes in 100 ms, 50% takes 400 ms.
    const fast = await slideAt180(200);
    assert.equal(fast.scene, 2, 'the key must start the page change');
    assert.equal(fast.active, 0, 'a 200% slide must finish before 180 ms');
    const normal = await slideAt180(100);
    assert.equal(normal.active, 1, 'the default 200 ms slide is still running at 180 ms');
    const slowRun = await slideAt180(50);
    assert.equal(slowRun.active, 1, 'a 50% slide is still running at 180 ms');
});

test('the v3 easing curve changes the slide progression', async () => {
    const midSlide = async (curve) => {
        const s = await boot(UI_STYLE.elrs, containerV3({ speed: 100, curve }));
        s.enterSettings();
        s.advance(1000);
        const t0 = s.now();
        s.ex.sim_add_press(t0 + 30, 120, KEY.right);
        s.step(t0 + 130);
        return {
            active: s.ex.sim_slide_active(),
            scene: s.ex.sim_scene(),
            hash: frameHash(s.panel()),
        };
    };
    const linear = await midSlide(1);
    const easeIn = await midSlide(2);
    const easeOut = await midSlide(3);
    assert.equal(linear.scene, 2);
    assert.equal(linear.active, 1);
    assert.equal(easeIn.active, 1);
    assert.equal(easeOut.active, 1);
    assert.notEqual(linear.hash, easeIn.hash, 'ease in must differ from linear mid-slide');
    assert.notEqual(linear.hash, easeOut.hash, 'ease out must differ from linear mid-slide');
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
