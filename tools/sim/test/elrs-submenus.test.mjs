// ELRS submenu pages and actions, driven through the shipped wasm.
//
// The ELRS layout originally covered only the device, quick and model pages.
// Everything reached from them (binding, keypad, profiles, WiFi/BLE, OTA,
// monitor) fell back to the classic dark layout, and the simulator's stubs made
// those submenus misbehave: a saved profile stayed EMPTY (NVS always NOT_FOUND),
// BIND answered NOT AVAILABLE (no BIND command), and the WiFi status page
// dropped out after 1.5 s (the command never reported "executing").
//
// These tests pin the finished theme AND those actions:
//   - every submenu paints the ELRS header bar, an accent count and a hint row,
//     with no pixels outside the panel;
//   - a profile saved on the Confirm page shows up in its slot and list, and
//     Apply runs to completion and returns to the list;
//   - BIND gives animated feedback that clears again;
//   - the 4.1 UID path opens the keypad, types digits, sends the phrase, and
//     RTN deletes then leaves;
//   - the WiFi and BLE status pages lock while the mode runs and OK STOP leaves;
//   - the OTA hotspot opens after the idle window, shows upload progress and
//     closes on OK;
//   - the monitor pages take the ELRS header;
//   - classic submenus do not get the ELRS header bar.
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
const { packTheme, UI_STYLE } = await import(base + 'theme-format.js');

const PANEL = 0x0841;
const ACCENT = 0xfb20;

const ADC = { up: 1060, left: 1220, right: 2000, down: 2500, center: 750 };
const SC = {
    DEVICE: 5, MODEL: 6, QUICK: 7, BINDING: 8, KEYPAD: 9,
    WIFI: 14, BLE: 15, OTA_WIFI: 16, PROFILE: 17, PROFILE_SLOT: 18,
    PROFILE_CONFIRM: 19, MON_HOME: 20, MON_DEVICE: 24,
};

function container(style, quickRowOrder = [0, 1, 2]) {
    const theme = packTheme({
        version: 2, pageCount: 6, quickRows: 3, fontIndex: 0xff,
        pageOrder: [0, 1, 2, 3, 4, 5],
        sceneBg: new Array(25).fill(0xff), sceneDim: new Array(25).fill(0),
        quickRowOrder,
        colors: { bg: 0, panel: PANEL, accent: ACCENT, alert: 0xf800,
                  text: 0xef7d, textDim: 0x8410 },
        uiStyle: style,
    });
    return packContainer([{ type: 0, format: 0, name: 'theme', data: theme }]);
}

/*
 * Boot the simulator in the requested configuration and return a small driver
 * with absolute-time taps. Options:
 *   style          UI_STYLE.elrs (default) or .classic
 *   uid            pretend the module is ELRS 4.1 and exposes a UID
 *   monitor        boot with SW3 in monitor position (GPIO7 low)
 *   connected      false unplugs the fake module
 *   quickRowOrder  theme row order (e.g. [0,1,4] to expose BLE JOYSTICK)
 */
async function boot({ style = UI_STYLE.elrs, uid = false, monitor = false,
                      connected = true, quickRowOrder = [0, 1, 2] } = {}) {
    const { instance } = await WebAssembly.instantiate(readFileSync(WASM), imports);
    const ex = instance.exports;
    const step = (ms) => {
        const sp = ex.__stack_pointer.value;
        try { ex.sim_run(ms); } catch (e) { if (!(e instanceof Budget)) throw e; }
        finally { ex.__stack_pointer.value = sp; }
    };
    if (monitor) {
        ex.sim_set_monitor(1);
    }
    ex.sim_boot();
    ex.sim_clear_script();
    const blob = container(style, quickRowOrder);
    const ptr = ex.malloc(blob.length);
    new Uint8Array(ex.memory.buffer, ptr, blob.length).set(blob);
    const accepted = ex.sim_load_assets(ptr, blob.length);
    ex.free(ptr);
    assert.equal(accepted, 1, 'the firmware rejected the theme container');
    if (uid) {
        ex.sim_enable_uid(1);
    }
    if (!connected) {
        ex.sim_set_connected(0);
    }
    const panel = () => new Uint16Array(ex.memory.buffer, ex.panel_fb(), W * H).slice();

    let t = 0;
    const advanceTo = (ms) => { step(ms); t = ms; };
    const advance = (ms) => { t += ms; step(t); };
    const tap = (adc, hold = 120) => {
        const at = t + 50;
        ex.sim_add_press(at, hold, adc);
        t = at + hold + 260;
        step(t);
    };
    return { ex, step, panel, advanceTo, advance, tap, scene: () => ex.sim_scene() };
}

const diffPixels = (a, b) => {
    let n = 0;
    for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) n++;
    return n;
};

function regionDiff(a, b, x0, y0, x1, y1) {
    let n = 0;
    for (let y = y0; y < y1; y++) {
        for (let x = x0; x < x1; x++) {
            if (a[y * W + x] !== b[y * W + x]) n++;
        }
    }
    return n;
}

function countColour(px, colour) {
    let n = 0;
    for (let i = 0; i < px.length; i++) if (px[i] === colour) n++;
    return n;
}

/*
 * The ELRS pages share their chrome: a full-width panel-coloured header bar
 * (rows 0..18), accent ink on the page, a dim hint line at the bottom on the
 * submenus, and nothing painted in the last two body columns.
 */
function assertElrsChrome(px, name, { hint = true, edge = true, accent = true } = {}) {
    assert.equal(px[0], PANEL, `${name}: no ELRS header bar at (0,0)`);
    assert.equal(px[18 * W], PANEL, `${name}: the header bar does not reach row 18`);
    if (accent) {
        const accentPx = countColour(px, ACCENT);
        assert.ok(accentPx > 100, `${name}: only ${accentPx} accent pixels`);
    } else {
        // Data pages can be entirely dim ink (e.g. channels with no RC frames):
        // require drawn content instead of accent.
        let lit = 0;
        for (let i = 0; i < px.length; i++) if (px[i] !== 0) lit++;
        assert.ok(lit > 500, `${name}: almost nothing drawn (${lit} px)`);
    }
    if (edge) {
        let past = 0;
        for (let y = 19; y < H; y++) {
            for (let x = 238; x < W; x++) if (px[y * W + x] !== 0) past++;
        }
        assert.equal(past, 0, `${name}: ${past} body pixels painted past the content edge`);
    }
    if (hint) {
        let hintPx = 0;
        for (let y = 124; y < 132; y++) {
            for (let x = 0; x < W; x++) if (px[y * W + x] !== 0) hintPx++;
        }
        assert.ok(hintPx > 20, `${name}: no hint line at the bottom (${hintPx} px)`);
    }
}

test('every reachable ELRS submenu paints the ELRS header, accent and hints', async () => {
    {
        const s = await boot();
        s.advanceTo(1500);
        s.tap(ADC.down);
        assert.equal(s.scene(), SC.BINDING);
        assertElrsChrome(s.panel(), 'binding');
    }
    {
        const s = await boot();
        s.advanceTo(1500);
        s.tap(ADC.up);
        assert.equal(s.scene(), SC.PROFILE);
        assertElrsChrome(s.panel(), 'profile list');
        s.tap(ADC.center);
        assert.equal(s.scene(), SC.PROFILE_SLOT);
        assertElrsChrome(s.panel(), 'profile slot (empty)');
        s.tap(ADC.center);
        assert.equal(s.scene(), SC.PROFILE_CONFIRM);
        assertElrsChrome(s.panel(), 'profile confirm');
    }
    {
        const s = await boot({ uid: true });
        s.advanceTo(1500);
        s.tap(ADC.down);
        assert.equal(s.scene(), SC.BINDING);
        assertElrsChrome(s.panel(), 'binding (4.1 UID)');
        s.tap(ADC.right);
        s.tap(ADC.center);
        assert.equal(s.scene(), SC.KEYPAD);
        assertElrsChrome(s.panel(), 'keypad');
    }
    {
        const s = await boot();
        s.advanceTo(1500);
        for (let i = 0; i < 5; i++) s.tap(ADC.right);
        assert.equal(s.scene(), SC.QUICK);
        assert.equal(s.ex.sim_quick_page(), 4);
        s.tap(ADC.center);
        assert.equal(s.scene(), SC.WIFI);
        // The quick page's "SENT" toast overlays the header for 1.2 s.
        s.advance(1400);
        assertElrsChrome(s.panel(), 'wifi');
    }
    {
        const s = await boot({ quickRowOrder: [0, 1, 4] });
        s.advanceTo(1500);
        for (let i = 0; i < 5; i++) s.tap(ADC.right);
        s.tap(ADC.down);
        s.tap(ADC.down);
        assert.equal(s.ex.sim_quick_row(), 2, 'row 3 should be BLE JOYSTICK');
        s.tap(ADC.center);
        assert.equal(s.scene(), SC.BLE);
        s.advance(1400);
        assertElrsChrome(s.panel(), 'ble');
    }
    {
        const s = await boot({ connected: false });
        s.advanceTo(1500);
        s.advanceTo(62500);
        assert.equal(s.scene(), SC.OTA_WIFI);
        assertElrsChrome(s.panel(), 'ota wifi');
    }
    {
        const s = await boot({ monitor: true });
        s.advanceTo(1500);
        assert.equal(s.scene(), SC.MON_HOME);
        // The monitor bodies are the classic data pages (full-width rules are
        // part of them); only the header and accent checks apply.
        assertElrsChrome(s.panel(), 'monitor home', { hint: false, edge: false });
        for (const expected of [21, 22, 23, 24]) {
            s.tap(ADC.down);
            assert.equal(s.scene(), expected);
            assertElrsChrome(s.panel(), `monitor ${expected}`,
                { hint: false, edge: false, accent: expected === 24 });
        }
    }
});

test('the saved profile shows in its slot and list, and apply finishes', async () => {
    const s = await boot();
    s.advanceTo(1500);
    s.tap(ADC.up);
    assert.equal(s.scene(), SC.PROFILE);
    const emptyList = s.panel();
    s.tap(ADC.center);
    assert.equal(s.scene(), SC.PROFILE_SLOT);
    const emptySlot = s.panel();
    s.tap(ADC.center);
    assert.equal(s.scene(), SC.PROFILE_CONFIRM);
    const confirmSave = s.panel();
    s.tap(ADC.center);
    assert.equal(s.scene(), SC.PROFILE_SLOT, 'saving should return to the slot page');
    const savedSlot = s.panel();
    assert.ok(diffPixels(savedSlot, emptySlot) > 500,
        `the saved slot looks like the empty one (${diffPixels(savedSlot, emptySlot)} px changed)`);

    s.tap(ADC.left);
    assert.equal(s.scene(), SC.PROFILE);
    const savedList = s.panel();
    assert.ok(diffPixels(savedList, emptyList) > 300,
        `the profile list still shows EMPTY (${diffPixels(savedList, emptyList)} px changed)`);

    s.tap(ADC.center);
    assert.equal(s.scene(), SC.PROFILE_SLOT);
    const slotOverwrite = s.panel();
    s.tap(ADC.up);
    const slotApply = s.panel();
    assert.ok(diffPixels(slotApply, slotOverwrite) > 100,
        'UP did not move the highlight from OVERWRITE to APPLY');
    s.tap(ADC.center);
    assert.equal(s.scene(), SC.PROFILE_CONFIRM);
    const confirmApply = s.panel();
    assert.ok(diffPixels(confirmApply, confirmSave) > 100,
        'the confirm page does not distinguish SAVE from APPLY');
    s.tap(ADC.center);
    assert.equal(s.scene(), SC.PROFILE_CONFIRM, 'apply is paced and shows progress');
    const progressA = s.panel();
    s.advance(200);
    const progressB = s.panel();
    assert.ok(diffPixels(progressB, progressA) > 50, 'the applying page does not advance');
    let waited = 0;
    while (s.scene() !== SC.PROFILE && waited < 6000) {
        s.advance(200);
        waited += 200;
    }
    assert.equal(s.scene(), SC.PROFILE, 'apply never returned to the profile list');
});

test('BIND gives animated feedback and the flash clears', async () => {
    const s = await boot();
    s.advanceTo(1500);
    s.tap(ADC.down);
    assert.equal(s.scene(), SC.BINDING);
    // The value chip of the Bind row is filled and pulsing while the bind
    // runs. (170, 32) is inside the RUNNING chip, below its glyphs; the header
    // toast cannot reach row 32, so this measures the row, not "BINDING" on
    // screen. The red channel encodes the blend weight: the band is 3..8, the
    // pulsing fill starts at 18.
    const chipRed = () => (s.panel()[32 * W + 170] >> 11) & 0x1f;
    const idleRed = chipRed();
    assert.ok(idleRed <= 8, `the idle Bind chip should only show the band (red=${idleRed})`);
    s.tap(ADC.center);
    assert.equal(s.scene(), SC.BINDING, 'binding must not leave the page');
    const flash1 = chipRed();
    assert.ok(flash1 >= 12, `BIND did not fill the chip (red=${flash1})`);
    s.advance(180);
    const flash2 = chipRed();
    assert.notEqual(flash2, flash1, 'the BIND fill is not pulsing');
    s.advance(5400);
    const cleared = chipRed();
    assert.ok(cleared <= 8, `the BIND flash never cleared (red=${cleared})`);
});

test('the UID path opens the keypad, types, sends, and RTN deletes and leaves', async () => {
    const s = await boot({ uid: true });
    s.advanceTo(1500);
    s.tap(ADC.down);
    assert.equal(s.scene(), SC.BINDING);
    s.tap(ADC.right);
    s.tap(ADC.center);
    assert.equal(s.scene(), SC.KEYPAD);
    const keypad0 = s.panel();

    // The keypad opens on '0' (key 10); CENTER types it into the first slot.
    s.tap(ADC.center);
    const typed = s.panel();
    const slotChange = regionDiff(keypad0, typed, 0, 23, W, 41);
    assert.ok(slotChange > 30, `typing a digit did not update the phrase slots (${slotChange} px)`);
    s.advance(120);
    const later = s.panel();
    assert.ok(diffPixels(later, typed) > 100, 'the keypad is not animated');

    // RIGHT moves from '0' to OK; CENTER sends the phrase and returns to binding.
    s.tap(ADC.right);
    s.tap(ADC.center);
    s.advance(400);
    assert.equal(s.scene(), SC.BINDING, 'OK should send the phrase and return to the binding page');

    // Phrase is still the selected action; enter again, type, delete with RTN.
    s.tap(ADC.center);
    assert.equal(s.scene(), SC.KEYPAD);
    s.tap(ADC.center);
    const beforeDelete = s.panel();
    s.tap(ADC.left);   // '0' (10) -> RTN (9)
    s.tap(ADC.center);
    const afterDelete = s.panel();
    assert.ok(regionDiff(beforeDelete, afterDelete, 0, 23, W, 41) > 30,
        'RTN did not clear the typed digit');
    s.tap(ADC.center);   // RTN on an empty phrase leaves the keypad
    s.advance(400);
    assert.equal(s.scene(), SC.BINDING, 'RTN on an empty phrase should leave the keypad');
});

test('the WiFi status page locks, stays animated, and OK STOP returns to the quick page', async () => {
    const s = await boot();
    s.advanceTo(1500);
    for (let i = 0; i < 5; i++) s.tap(ADC.right);
    s.tap(ADC.center);
    assert.equal(s.scene(), SC.WIFI);
    // The quick page's "SENT" toast covers the header (and holds still) for
    // 1.2 s; measure the page after it has gone.
    s.advance(1400);
    const a = s.panel();
    const colours = new Set();
    for (let y = 23; y < 116; y++) {
        for (let x = 6; x < 96; x++) colours.add(a[y * W + x]);
    }
    assert.ok(colours.size >= 2, 'the QR block is blank');
    s.advance(300);
    const b = s.panel();
    assert.ok(diffPixels(b, a) > 80, `the WiFi page is static (${diffPixels(b, a)} px in 300 ms)`);
    s.advance(1800);
    assert.equal(s.scene(), SC.WIFI, 'the WiFi page dropped out although the mode is running');
    s.tap(ADC.center);   // OK STOP -> lcsCancel
    s.advance(1900);
    assert.equal(s.scene(), SC.QUICK, 'OK STOP did not leave the WiFi page');
    assert.equal(s.ex.sim_quick_page(), 4, 'it should land back on the WiFi/BLE quick page');
});

test('the BLE gamepad page is animated, stays locked, and OK STOP leaves it', async () => {
    const s = await boot({ quickRowOrder: [0, 1, 4] });
    s.advanceTo(1500);
    for (let i = 0; i < 5; i++) s.tap(ADC.right);
    s.tap(ADC.down);
    s.tap(ADC.down);
    s.tap(ADC.center);
    assert.equal(s.scene(), SC.BLE);
    const a = s.panel();
    s.advance(250);
    const b = s.panel();
    assert.ok(diffPixels(b, a) > 400,
        `the BLE page is static (${diffPixels(b, a)} px in 250 ms)`);
    s.advance(1800);
    assert.equal(s.scene(), SC.BLE, 'the BLE page dropped out although the mode is running');
    s.tap(ADC.center);
    s.advance(1900);
    assert.equal(s.scene(), SC.QUICK, 'OK STOP did not leave the BLE page');
    assert.equal(s.ex.sim_quick_page(), 4);
});

test('the OTA hotspot opens after the idle window, shows progress, and closes on OK', async () => {
    const s = await boot({ connected: false });
    s.advanceTo(1500);
    assert.equal(s.scene(), SC.DEVICE, 'an unplugged module should still show the device page');
    s.advanceTo(62500);
    assert.equal(s.scene(), SC.OTA_WIFI, 'the update hotspot page never opened');
    const a = s.panel();
    s.advance(300);
    const b = s.panel();
    assert.ok(diffPixels(b, a) > 80, `the OTA page is static (${diffPixels(b, a)} px in 300 ms)`);
    s.ex.sim_ota_set(40, 0);
    s.advance(400);
    const uploading = s.panel();
    assert.ok(regionDiff(b, uploading, 6, 118, 234, 122) > 20,
        'the OTA progress bar did not fill while uploading');
    s.ex.sim_ota_set(-1, 0);
    s.advance(200);
    s.tap(ADC.center);
    s.advance(400);
    assert.equal(s.scene(), SC.DEVICE, 'OK CLOSE did not return to the device page');
});

test('classic submenus do not get the ELRS header bar', async () => {
    const s = await boot({ style: UI_STYLE.classic });
    s.advanceTo(1400);
    s.tap(ADC.down);
    assert.equal(s.scene(), SC.BINDING);
    const px = s.panel();
    assert.equal(px[0], 0, 'the classic binding page painted the ELRS header bar');
});
