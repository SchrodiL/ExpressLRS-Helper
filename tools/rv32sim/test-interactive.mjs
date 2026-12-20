#!/usr/bin/env node
/*
 * Interactive Rv32Simulator parity + API tests:
 *   node tools/rv32sim/test-interactive.mjs
 *
 * Drives the bare-metal RV32IMC firmware (prebuilt/ui-interactive.elf) through
 * rv32-simulator.js and the committed wasm simulator (tools/simulator/vendor/
 * ui.wasm) with identical virtual-time scripts. At each checkpoint the panel
 * must be byte-identical, not merely "similar".
 */
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

import { Rv32Simulator, KEY_ADC } from './rv32-simulator.js';
import { packContainer } from '../simulator/js/format.js';
import { packTheme, UI_STYLE } from '../simulator/js/theme-format.js';

const here = dirname(fileURLToPath(import.meta.url));
const ELF_PATH = join(here, 'prebuilt', 'ui-interactive.elf');
const ELF_BYTES = readFileSync(ELF_PATH);
const REFERENCE_PANEL = readFileSync(join(here, 'tests', 'reference-panel-200ms.bin'));
const WASM_BYTES = readFileSync(join(here, '..', 'simulator', 'vendor', 'ui.wasm'));

const W = 240, H = 135, PIXELS = W * H, PANEL_BYTES = PIXELS * 2;
const REF_SHA = '10e960f68cefc1dbdcad675982ea2dfa102014fc033a0ca9d71638dcbc5d3591';

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------
const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');
const panelSha = (px) => sha256(Buffer.from(px.buffer, px.byteOffset, px.byteLength));

function panelDiff(a, b) {
  let n = 0;
  for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) n++;
  return n;
}

function panelAt(sim, ptr) {
  const bytes = sim.readMemory(ptr >>> 0, PANEL_BYTES);
  const out = new Uint16Array(PIXELS);
  for (let i = 0; i < PIXELS; i++) out[i] = bytes[i * 2] | (bytes[i * 2 + 1] << 8);
  return out;
}

function themePayload({
  version = 3, speed = 100, curve = 0, style = UI_STYLE.elrs,
  accent = 0xfb20, pages = 6, pageOrder = [0, 1, 2, 3, 4, 5],
  colors = null,
} = {}) {
  const cfg = {
    version,
    pageCount: pages,
    quickRows: 3,
    fontIndex: 0xff,
    pageOrder,
    sceneBg: new Array(25).fill(0xff),
    sceneDim: new Array(25).fill(0),
    quickRowOrder: [0, 1, 2],
    colors: colors ?? {
      bg: 0, panel: 0x0841, accent, alert: 0xf800, text: 0xef7d, textDim: 0x8410,
    },
    uiStyle: style,
  };
  if (version >= 3) {
    cfg.animSpeed = speed;
    cfg.animCurve = curve;
  }
  return packTheme(cfg);
}

function makeContainer(themeOpts = {}, extraEntries = []) {
  const theme = themePayload(themeOpts);
  return packContainer([
    { type: 0, format: 0, name: 'theme', data: theme },
    ...extraEntries,
  ]);
}

// ---------------------------------------------------------------------------
// wasm reference driver with the same small surface as Rv32Simulator
// ---------------------------------------------------------------------------
class Budget extends Error {}
const wasmImports = {
  env: { js_yield() { throw new Budget('yield'); } },
  wasi_snapshot_preview1: new Proxy({}, {
    get(_target, name) {
      if (name === 'proc_exit') return () => { throw new Budget('exit'); };
      return () => 0;
    },
  }),
};

async function createWasmDriver() {
  const { instance } = await WebAssembly.instantiate(WASM_BYTES, wasmImports);
  const ex = instance.exports;
  const memory = ex.memory;
  function doStep(ms) {
    const sp = ex.__stack_pointer.value;
    try {
      ex.sim_run(ms);
    } catch (e) {
      if (!(e instanceof Budget)) throw e;
    } finally {
      ex.__stack_pointer.value = sp;
    }
  }
  function loadContainer(bytes) {
    const ptr = ex.malloc(bytes.length);
    if (!ptr) throw new Error('simulator: out of memory loading the container');
    try {
      new Uint8Array(memory.buffer, ptr, bytes.length).set(bytes);
      const ok = ex.sim_load_assets(ptr, bytes.length);
      if (!ok) throw new Error('simulator: the firmware rejected the theme container');
      return true;
    } finally {
      ex.free(ptr);
    }
  }
  return {
    ex,
    memory,
    now: 0,
    step(ms) {
      doStep(ms);
      this.now = ms;
    },
    boot(container) {
      ex.sim_boot();
      ex.sim_clear_script();
      this.now = 0;
      try { ex.sim_load_params(); } catch (e) { console.warn(e); }
      if (container && container.length) loadContainer(container);
    },
    loadContainer,
    press(key, atMs = this.now, holdMs = 120) {
      const adc = KEY_ADC[key];
      if (adc === undefined) throw new Error(`simulator: unknown key "${key}"`);
      ex.sim_add_press(atMs, holdMs, adc);
    },
    longPress(key, atMs = this.now) { this.press(key, atMs, 900); },
    keyDown(key) {
      const adc = KEY_ADC[key];
      if (adc === undefined) throw new Error(`simulator: unknown key "${key}"`);
      ex.sim_key_down(adc);
    },
    keyUp() { ex.sim_key_up(); },
    readPanel() { return new Uint16Array(memory.buffer, ex.panel_fb(), PIXELS).slice(); },
    get pageCount() { return ex.sim_page_count(); },
  };
}

const STATE_FIELDS = [
  'sim_scene', 'sim_quick_page', 'sim_quick_row', 'sim_slide_active',
  'sim_monitor_mode', 'sim_ui_style', 'sim_theme_anim_speed', 'sim_theme_anim_curve',
  'sim_color_bg', 'sim_theme_color_panel', 'sim_theme_color_accent',
  'sim_theme_color_alert', 'sim_theme_color_text', 'sim_theme_color_text_dim',
  'sim_page_count', 'sim_now', 'panel_pushes',
];

function compareState(rv, wasm, label) {
  for (const name of STATE_FIELDS) {
    assert.equal(rv.ex[name](), wasm.ex[name](), `${label}: ${name}() differs from wasm`);
  }
  assert.equal(rv.ex.sim_theme_color_bg(), rv.ex.sim_color_bg(), `${label}: bg alias`);
  assert.equal(rv.readPanel().length, PIXELS, `${label}: panel size`);
}

function comparePanel(rv, wasm, label) {
  const a = rv.readPanel();
  const b = wasm.readPanel();
  const diff = panelDiff(a, b);
  assert.equal(diff, 0,
    `${label}: panel differs from wasm in ${diff} px ` +
    `(rv ${panelSha(a).slice(0, 12)} vs wasm ${panelSha(b).slice(0, 12)})`);
  return a;
}

function compareBoth(rv, wasm, label) {
  compareState(rv, wasm, label);
  return comparePanel(rv, wasm, label);
}

function pressBoth(rv, wasm, key, atMs, holdMs = 120) {
  rv.press(key, atMs, holdMs);
  wasm.press(key, atMs, holdMs);
}

// ---------------------------------------------------------------------------
// tiny test runner (keeps output compact and records timings)
// ---------------------------------------------------------------------------
const tests = [];
const test = (name, fn) => tests.push({ name, fn });

// ===========================================================================
// 1. API surface, load variants, default boot frame, ex getters, reset
// ===========================================================================
test('API surface, load paths, default boot frame, ex getters, reset', async () => {
  const REQUIRED_EX = [
    'sim_boot', 'sim_clear_script', 'sim_load_params', 'sim_params_loaded',
    'sim_load_assets', 'sim_set_connected', 'sim_enable_uid', 'sim_ota_set',
    'sim_add_press', 'sim_key_down', 'sim_key_up', 'sim_run', 'sim_now',
    'panel_fb', 'sim_fb', 'sim_scene', 'sim_quick_page', 'sim_quick_row',
    'sim_slide_active', 'sim_monitor_mode', 'sim_ui_style',
    'sim_theme_color_bg', 'sim_theme_color_panel', 'sim_theme_color_accent',
    'sim_theme_color_alert', 'sim_theme_color_text', 'sim_theme_color_text_dim',
    'sim_theme_anim_speed', 'sim_theme_anim_curve', 'sim_page_count', 'sim_page_at',
    'malloc', 'free', 'sim_color_bg', 'panel_pushes',
  ];
  assert.deepEqual(KEY_ADC, {
    center: 1615, up: 2330, left: 2540, right: 3325, down: 3820, none: 4095,
  });
  const sim = Rv32Simulator.fromBytes(ELF_BYTES);
  for (const name of REQUIRED_EX) {
    assert.equal(typeof sim.ex[name], 'function', `missing ex.${name}()`);
  }
  assert.equal(sim.ready, false);
  assert.equal(sim.now, 0);
  assert.equal(sim.pageCount, 0);
  assert.equal(sim.ex.sim_now(), 0);
  assert.equal(sim.ex.panel_pushes(), 0);
  assert.equal(sim.memory.base, 0x80000000);
  assert.equal(sim.memory.buffer, sim.sim.ram.buffer);
  assert.equal(typeof sim.memory.readBytes, 'function');
  assert.equal(typeof sim.ex.memory.readBytes, 'function');

  // load() accepts ArrayBuffer, URL/fetch, Response-like; fetch errors surface.
  const arrayBuffer = ELF_BYTES.buffer.slice(ELF_BYTES.byteOffset, ELF_BYTES.byteOffset + ELF_BYTES.byteLength);
  const fromBuffer = await Rv32Simulator.load(arrayBuffer);
  assert.equal(fromBuffer.ready, false);
  assert.equal(fromBuffer.now, 0);
  const realFetch = globalThis.fetch;
  let fetchedUrl = null;
  try {
    globalThis.fetch = async (url) => {
      fetchedUrl = String(url);
      return { ok: true, status: 200, arrayBuffer: async () => arrayBuffer };
    };
    const fromUrl = await Rv32Simulator.load('prebuilt/ui-interactive.elf');
    assert.equal(fetchedUrl, 'prebuilt/ui-interactive.elf');
    assert.equal(fromUrl.now, 0);
    const fromResponse = await Rv32Simulator.load({ arrayBuffer: async () => arrayBuffer });
    assert.equal(fromResponse.ready, false);
    globalThis.fetch = async () => ({ ok: false, status: 404 });
    await assert.rejects(() => Rv32Simulator.load('missing.elf'), /ui-interactive\.elf: HTTP 404/);
  } finally {
    globalThis.fetch = realFetch;
  }
  await assert.rejects(() => Rv32Simulator.load({ not: 'a url' }), /expects a URL/);

  // Default boot: stock palette, page table, parameter fixture.
  sim.boot();
  assert.equal(sim.ready, true);
  assert.equal(sim.now, 0);
  assert.equal(sim.pageCount, 5);
  assert.equal(sim.ex.sim_page_count(), 5);
  assert.deepEqual([0, 1, 2, 3, 4, 5, 6].map((i) => sim.ex.sim_page_at(i)), [1, 2, 3, 4, 5, 255, 255]);
  // Stock V2_C565 values from main/v2/v2_display.h.
  assert.equal(sim.ex.sim_color_bg(), 0x0000);
  assert.equal(sim.ex.sim_theme_color_bg(), 0x0000);
  assert.equal(sim.ex.sim_theme_color_panel(), 0x0862);
  assert.equal(sim.ex.sim_theme_color_accent(), 0xfb03);
  assert.equal(sim.ex.sim_theme_color_alert(), 0xf926);
  assert.equal(sim.ex.sim_theme_color_text(), 0xef7e);
  assert.equal(sim.ex.sim_theme_color_text_dim(), 0x8411);
  assert.equal(sim.ex.sim_ui_style(), 0);
  assert.equal(sim.ex.sim_theme_anim_speed(), 100);
  assert.equal(sim.ex.sim_theme_anim_curve(), 0);
  assert.equal(sim.ex.sim_scene(), 0);
  assert.equal(sim.ex.sim_monitor_mode(), 1);
  assert.equal(sim.ex.sim_quick_page(), 0);
  assert.equal(sim.ex.sim_quick_row(), 0);
  assert.equal(sim.ex.sim_slide_active(), 0);
  assert.equal(sim.ex.sim_params_loaded(), 1);
  assert.equal(sim.ex.sim_load_params(), 28);
  assert.equal(sim.ex.sim_params_loaded(), 1);

  // Unknown keys are rejected by both convenience methods.
  assert.throws(() => sim.press('sideways'), /unknown key/);
  assert.throws(() => sim.keyDown('sideways'), /unknown key/);

  // Boot to t=200 ms: exactly the committed wasm panel.
  const stepStart = performance.now();
  sim.step(200);
  const stepMs = performance.now() - stepStart;
  const stepInstr = sim.lastStepInstructions;
  assert.equal(sim.now, 200);
  assert.equal(sim.ex.sim_now(), 200);
  const panel = sim.readPanel();
  assert.equal(panel.length, PIXELS);
  assert.equal(Buffer.compare(Buffer.from(panel.buffer, panel.byteOffset, panel.byteLength), REFERENCE_PANEL), 0);
  assert.equal(panelSha(panel), REF_SHA);
  assert.equal(sim.ex.panel_pushes(), 2);
  assert.ok(sim.ex.panel_fb() > 0x80000000);
  assert.ok(sim.ex.sim_fb() > 0x80000000);
  assert.equal(panelDiff(panel, panelAt(sim, sim.ex.sim_fb())), 0, 'sim_fb matches pushed panel');
  assert.equal(panelDiff(panel, panelAt(sim, sim.ex.panel_fb())), 0, 'panel_fb matches pushed panel');
  assert.ok(stepInstr > 100000 && stepInstr < 2000000);

  // readPanel() returns a copy: mutating it must not alias guest RAM.
  const tampered = sim.readPanel();
  tampered[0] ^= 0xffff;
  assert.notEqual(sim.readPanel()[0], tampered[0]);

  // step() validates its target.
  assert.throws(() => sim.step(-1), /finite non-negative/);
  assert.throws(() => sim.step(Number.NaN), /finite non-negative/);

  // reset() reloads BSS/heap/host state; ex.sim_run() and sim_clear_script().
  sim.reset();
  assert.equal(sim.ready, false);
  assert.equal(sim.now, 0);
  assert.equal(sim.pageCount, 0);
  assert.equal(sim.ex.panel_pushes(), 0);
  sim.boot();
  assert.equal(sim.ex.sim_load_params(), 28);
  sim.ex.sim_add_press(50, 120, KEY_ADC.right);
  sim.ex.sim_clear_script();                  // must cancel the queued RIGHT
  sim.ex.sim_run(200);                        // ex.sim_run routes through rv_step
  assert.equal(sim.now, 200);
  assert.equal(sim.ex.sim_now(), 200);
  assert.equal(sim.ex.sim_scene(), 0, 'sim_clear_script did not cancel the queued press');
  assert.equal(panelSha(sim.readPanel()), REF_SHA, 'ex.sim_run(200) did not reproduce the frame');

  // loadContainer reports a rejected container, keeps the previous theme.
  const bad = makeContainer({ style: UI_STYLE.classic, pages: 6, version: 2 });
  bad[12] ^= 0xff;
  assert.throws(() => sim.loadContainer(bad), /rejected/);
  assert.ok(sim.lastError, 'rejected container should be recorded in lastError');
  assert.equal(sim.pageCount, 5, 'rejected container changed page count');

  return `boot+200 step ${stepMs.toFixed(1)} ms, ${stepInstr} instr (${(stepInstr / stepMs / 1000).toFixed(1)} MIPS)`;
});

// ===========================================================================
// 2. Monitor navigation, long-press settings, quick pages, held key
// ===========================================================================
test('monitor navigation, long-press settings, quick pages and key hold match wasm byte-for-byte', async () => {
  const rv = Rv32Simulator.fromBytes(ELF_BYTES);
  const wasm = await createWasmDriver();
  rv.boot();
  wasm.boot();
  let t = 200;
  rv.step(t); wasm.step(t);
  compareBoth(rv, wasm, 't=200 monitor home');

  const seenHashes = new Set();
  let rvStepMs = 0;
  let maxStepInstr = 0;
  let totalStepInstr = 0;
  const stepBoth = (ms) => {
    const t0 = performance.now();
    rv.step(ms);
    rvStepMs += performance.now() - t0;
    wasm.step(ms);
    t = ms;
    maxStepInstr = Math.max(maxStepInstr, rv.lastStepInstructions);
    totalStepInstr += rv.lastStepInstructions;
  };
  const tapBoth = (key, hold = 120, settle = 260) => {
    pressBoth(rv, wasm, key, t + 30, hold);
    stepBoth(t + 30 + hold + settle);
  };
  const settleBoth = (key, hold, settle) => {
    pressBoth(rv, wasm, key, t + 30, hold);
    stepBoth(t + 30 + hold + settle);
  };

  stepBoth(1400);
  let px = compareBoth(rv, wasm, 't=1400 monitor home');
  assert.equal(rv.ex.sim_scene(), 0);
  assert.equal(rv.ex.sim_monitor_mode(), 1);
  seenHashes.add(panelSha(px));

  tapBoth('right');
  assert.equal(rv.ex.sim_scene(), 16, 'RIGHT from monitor home opens telemetry link');
  px = compareBoth(rv, wasm, 'TLM_LINK');
  seenHashes.add(panelSha(px));
  tapBoth('right');
  assert.equal(rv.ex.sim_scene(), 17, 'RIGHT steps to battery telemetry');
  px = compareBoth(rv, wasm, 'TLM_BAT');
  seenHashes.add(panelSha(px));
  tapBoth('left');
  assert.equal(rv.ex.sim_scene(), 16, 'LEFT steps back');
  comparePanel(rv, wasm, 'back to TLM_LINK');
  tapBoth('left');
  assert.equal(rv.ex.sim_scene(), 0, 'LEFT returns to monitor home');
  compareBoth(rv, wasm, 'back to monitor home');
  tapBoth('up');
  assert.equal(rv.ex.sim_scene(), 22, 'UP opens About');
  px = compareBoth(rv, wasm, 'ABOUT');
  seenHashes.add(panelSha(px));
  tapBoth('down');
  assert.equal(rv.ex.sim_scene(), 0, 'DOWN closes About');
  compareBoth(rv, wasm, 'closed About');
  assert.ok(seenHashes.size >= 4, `expected distinct pages, saw ${seenHashes.size}`);

  // Long CENTER -> MODE_CONFIRM (15), tap CENTER -> settings mode.
  settleBoth('center', 950, 700);
  assert.equal(rv.ex.sim_scene(), 15, 'long CENTER opens the mode confirmation');
  assert.equal(rv.ex.sim_monitor_mode(), 1, 'dialog alone does not leave monitor mode');
  px = compareBoth(rv, wasm, 'MODE_CONFIRM dialog');
  seenHashes.add(panelSha(px));
  settleBoth('center', 120, 700);
  assert.equal(rv.ex.sim_scene(), 0, 'confirming returns to the device scene');
  assert.equal(rv.ex.sim_monitor_mode(), 0, 'CONFIRM enters settings mode');
  px = compareBoth(rv, wasm, 'settings device page');
  seenHashes.add(panelSha(px));

  tapBoth('right', 120, 260);
  assert.equal(rv.ex.sim_scene(), 2, 'RIGHT enters the quick scene');
  const quick1 = rv.ex.sim_quick_page();
  assert.ok(quick1 >= 0 && quick1 < 6, `quick page id ${quick1}`);
  px = compareBoth(rv, wasm, 'quick page 1');
  seenHashes.add(panelSha(px));
  assert.equal(rv.ex.sim_slide_active(), 0, 'slide settled after 260 ms');
  assert.equal(rv.ex.sim_quick_row(), 0);
  assert.equal(panelDiff(px, panelAt(rv, rv.ex.sim_fb())), 0, 'sim_fb == panel_fb on a settled frame');

  tapBoth('right', 120, 260);
  assert.equal(rv.ex.sim_scene(), 2);
  const quick2 = rv.ex.sim_quick_page();
  assert.notEqual(quick2, quick1, 'second RIGHT should move to another quick page');
  px = compareBoth(rv, wasm, 'quick page 2');
  seenHashes.add(panelSha(px));
  assert.ok(seenHashes.size >= 7, `expected >=7 distinct frames, saw ${seenHashes.size}`);

  // Held joystick: firmware debounce + auto-repeat; keyUp stops row changes.
  rv.keyDown('down');
  wasm.keyDown('down');
  const rows = [];
  const wasmRows = [];
  for (let i = 0; i < 60; i++) {
    const t0 = performance.now();
    t += 20;
    rv.step(t);
    rvStepMs += performance.now() - t0;
    wasm.step(t);
    const inst = rv.lastStepInstructions;
    maxStepInstr = Math.max(maxStepInstr, inst);
    totalStepInstr += inst;
    rows.push(rv.ex.sim_quick_row());
    wasmRows.push(wasm.ex.sim_quick_row());
    if (i % 10 === 0 || i === 59) {
      assert.equal(rows[i], wasmRows[i], `hold sample ${i}: row differs from wasm`);
      compareBoth(rv, wasm, `held DOWN sample ${i}`);
    }
  }
  assert.deepEqual(rows, wasmRows);
  let rowChanges = 0;
  for (let i = 1; i < rows.length; i++) if (rows[i] !== rows[i - 1]) rowChanges++;
  assert.ok(rowChanges >= 3, `holding DOWN moved rows ${rowChanges} times; expected auto-repeat`);
  assert.ok(new Set(rows).size >= 2, 'held key never left its first row');

  rv.keyUp();
  wasm.keyUp();
  t += 20;
  rv.step(t); wasm.step(t);
  compareBoth(rv, wasm, 'after keyUp');
  const settledRow = rv.ex.sim_quick_row();
  for (let i = 0; i < 30; i++) {
    t += 20;
    rv.step(t); wasm.step(t);
    assert.equal(rv.ex.sim_quick_row(), settledRow, 'row moved after key release');
  }
  compareBoth(rv, wasm, 'settled after release');

  const avg = Math.round(totalStepInstr / 87);
  return `87 steps, quick pages ${quick1}->${quick2}, hold changed row ${rowChanges}x; ` +
    `rv step time ${rvStepMs.toFixed(0)} ms, max ${maxStepInstr.toLocaleString()} instr/step, avg ${avg.toLocaleString()}`;
});

// ===========================================================================
// 3. v3 theme container, motion timing, 16/33 ms animation frames, reload
// ===========================================================================
test('v3 theme container, motion/colour queries, 16/33ms frame parity, reload and low-level ex APIs', async () => {
  const rv = Rv32Simulator.fromBytes(ELF_BYTES);
  const wasm = await createWasmDriver();
  const v3 = makeContainer({ version: 3, speed: 200, curve: 2, style: UI_STYLE.elrs,
    accent: 0xfb20, pages: 6, pageOrder: [0, 1, 2, 3, 4, 5] });
  rv.boot(v3);
  wasm.boot(v3);

  // Theme getters reflect the v3 container immediately after loadContainer().
  assert.equal(rv.pageCount, 6);
  assert.equal(rv.ex.sim_page_count(), 6);
  assert.deepEqual([0, 1, 2, 3, 4, 5, 6].map((i) => rv.ex.sim_page_at(i)), [0, 1, 2, 3, 4, 5, 255]);
  assert.equal(rv.ex.sim_ui_style(), UI_STYLE.elrs);
  assert.equal(rv.ex.sim_theme_anim_speed(), 200);
  assert.equal(rv.ex.sim_theme_anim_curve(), 2);
  assert.equal(rv.ex.sim_theme_color_accent(), 0xfb20);
  assert.equal(rv.ex.sim_theme_color_alert(), 0xf800);
  assert.equal(rv.ex.sim_theme_color_text(), 0xef7d);
  assert.equal(rv.ex.sim_theme_color_text_dim(), 0x8410);
  assert.equal(rv.ex.sim_theme_color_panel(), 0x0841);
  assert.equal(rv.ex.sim_theme_color_bg(), 0x0000);
  assert.equal(rv.ex.sim_theme_color_bg(), rv.ex.sim_color_bg());

  let t = 1400;
  rv.step(t); wasm.step(t);
  compareBoth(rv, wasm, 'ELRS v3 t=1400');
  const accentHits = rv.readPanel().filter((v) => v === 0xfb20).length;
  assert.ok(accentHits > 100, `theme accent not painted (${accentHits} px)`);

  // Exact editor flow from app.js: longPress(center, now+20), step(+20+900+700),
  // press(center, now+20), step(+20+120+700).
  rv.longPress('center', t + 20);
  wasm.longPress('center', t + 20);
  t = t + 20 + 900 + 700;
  rv.step(t); wasm.step(t);
  assert.equal(rv.ex.sim_scene(), 15, 'long CENTER opens MODE_CONFIRM');
  compareBoth(rv, wasm, 'ELRS MODE_CONFIRM');

  rv.press('center', t + 20);
  wasm.press('center', t + 20);
  t = t + 20 + 120 + 700;
  rv.step(t); wasm.step(t);
  assert.equal(rv.ex.sim_monitor_mode(), 0, 'CONFIRM enters settings mode');
  compareBoth(rv, wasm, 'ELRS settings entered');

  t += 1000;
  rv.step(t); wasm.step(t);
  compareBoth(rv, wasm, 'ELRS device settled');

  // 200% motion is active during the quick-page slide, then settles by 500 ms.
  const slideT0 = t;
  pressBoth(rv, wasm, 'right', slideT0 + 30, 120);
  const slideSamples = [];
  for (const at of [80, 130, 150, 170, 230, 330, 500]) {
    rv.step(slideT0 + at);
    wasm.step(slideT0 + at);
    compareBoth(rv, wasm, `slide sample +${at}`);
    slideSamples.push({
      at,
      scene: rv.ex.sim_scene(),
      slide: rv.ex.sim_slide_active(),
      quick: rv.ex.sim_quick_page(),
    });
  }
  assert.ok(slideSamples.some((s) => s.slide === 1), 'no sample saw sim_slide_active()==1');
  assert.ok(slideSamples.some((s) => s.slide === 0), 'slide never settled');
  const last = slideSamples[slideSamples.length - 1];
  assert.equal(last.scene, 2);
  assert.equal(last.slide, 0);
  t = slideT0 + 500;

  // Animated ELRS quick page: 16 ms and 33 ms frames both match wasm every step.
  const hashes16 = new Set();
  const instr16 = [];
  for (let i = 0; i < 8; i++) {
    t += 16;
    rv.step(t); wasm.step(t);
    const px = compareBoth(rv, wasm, `16ms frame ${i}`);
    hashes16.add(panelSha(px).slice(0, 12));
    instr16.push(rv.lastStepInstructions);
  }
  assert.ok(hashes16.size >= 3, `16ms frames looked static (${hashes16.size} unique)`);
  const hashes33 = new Set();
  const instr33 = [];
  for (let i = 0; i < 5; i++) {
    t += 33;
    rv.step(t); wasm.step(t);
    const px = compareBoth(rv, wasm, `33ms frame ${i}`);
    hashes33.add(panelSha(px).slice(0, 12));
    instr33.push(rv.lastStepInstructions);
  }
  assert.ok(hashes33.size >= 2, `33ms frames looked static (${hashes33.size} unique)`);

  // Reload a different v3 container using low-level ex.malloc / writeMemory /
  // sim_load_assets / free; mirror the same blob into the wasm reference.
  const v3b = makeContainer({
    version: 3, speed: 100, curve: 1, style: UI_STYLE.classic,
    accent: 0x1234, pages: 3, pageOrder: [0, 1, 2],
    colors: { bg: 0x001f, panel: 0x1111, accent: 0x1234, alert: 0x2222, text: 0x3333, textDim: 0x4444 },
  });
  const ptr = rv.ex.malloc(v3b.length) >>> 0;
  assert.ok(ptr >= 0x80000000, 'guest malloc returned no heap pointer');
  rv.writeMemory(ptr, v3b);
  assert.equal(rv.ex.sim_load_assets(ptr, v3b.length), 1, 'low-level sim_load_assets rejected v3b');
  rv.ex.free(ptr);
  wasm.loadContainer(v3b);

  assert.equal(rv.ex.sim_theme_anim_speed(), 100);
  assert.equal(rv.ex.sim_theme_anim_curve(), 1);
  assert.equal(rv.ex.sim_ui_style(), UI_STYLE.classic);
  assert.equal(rv.ex.sim_theme_color_bg(), 0x001f);
  assert.equal(rv.ex.sim_color_bg(), 0x001f);
  assert.equal(rv.ex.sim_theme_color_panel(), 0x1111);
  assert.equal(rv.ex.sim_theme_color_accent(), 0x1234);
  assert.equal(rv.ex.sim_theme_color_alert(), 0x2222);
  assert.equal(rv.ex.sim_theme_color_text(), 0x3333);
  assert.equal(rv.ex.sim_theme_color_text_dim(), 0x4444);
  assert.equal(rv.pageCount, 3);
  assert.deepEqual([0, 1, 2, 3].map((i) => rv.ex.sim_page_at(i)), [0, 1, 2, 255]);

  t += 1000;
  rv.step(t); wasm.step(t);
  compareBoth(rv, wasm, 'after low-level container reload');

  // The firmware keeps its own copy of the container: poison the freed block
  // (same-size allocation) and keep stepping; wasm and RV32 must stay identical.
  const poison = rv.ex.malloc(v3b.length) >>> 0;
  assert.ok(poison, 'second guest malloc failed');
  rv.writeMemory(poison, new Uint8Array(v3b.length).fill(0xff));
  rv.ex.free(poison);
  t += 600;
  rv.step(t); wasm.step(t);
  const afterPoison = compareBoth(rv, wasm, 'after poisoning freed container block');
  assert.ok(afterPoison.some((v) => v !== 0), 'panel went blank after container block was poisoned');

  // A larger container exercises the guest heap + interpreter byte copy.
  const bigEntries = [{
    type: 2, format: 0, name: 'big-image', width: 120, height: 100,
    data: new Uint8Array(120 * 100 * 2).fill(0x5a),
  }];
  const big = makeContainer({ version: 3, speed: 100, curve: 0, style: UI_STYLE.classic,
    accent: 0x07e0, pages: 5, pageOrder: [0, 1, 2, 3, 4] }, bigEntries);
  assert.ok(big.length > 24000, `large container unexpectedly small (${big.length})`);
  assert.equal(rv.loadContainer(big), true);
  assert.equal(rv.ex.sim_theme_color_accent(), 0x07e0);
  assert.equal(rv.pageCount, 5);
  wasm.loadContainer(big);
  t += 800;
  rv.step(t); wasm.step(t);
  compareBoth(rv, wasm, 'after large container load');

  // Corrupt container: rejected, previous theme untouched, simulation continues.
  const bad = v3b.slice();
  bad[12] ^= 0xff;
  assert.throws(() => rv.loadContainer(bad), /rejected/);
  assert.equal(rv.ex.sim_theme_color_accent(), 0x07e0, 'rejected container changed accent');
  assert.equal(rv.pageCount, 5, 'rejected container changed page count');
  t += 500;
  rv.step(t); wasm.step(t);
  compareBoth(rv, wasm, 'after corrupt container rejection');

  const avg16 = Math.round(instr16.reduce((a, b) => a + b, 0) / instr16.length);
  const avg33 = Math.round(instr33.reduce((a, b) => a + b, 0) / instr33.length);
  return `16ms frames: ${hashes16.size} unique, avg ${avg16.toLocaleString()} instr/frame; ` +
    `33ms frames: ${hashes33.size} unique, avg ${avg33.toLocaleString()} instr/frame`;
});

// ===========================================================================
// 4. sim_enable_uid: 4.1 UID keypad path
// ===========================================================================
test('sim_enable_uid opens the 4.1 UID/keypad path, matching wasm', async () => {
  const rv = Rv32Simulator.fromBytes(ELF_BYTES);
  const wasm = await createWasmDriver();
  rv.boot();
  wasm.boot();
  rv.ex.sim_enable_uid(1);
  wasm.ex.sim_enable_uid(1);

  let t = 1500;
  rv.step(t); wasm.step(t);
  compareBoth(rv, wasm, 'UID monitor home');
  let rvStepMs = 0;
  const stepBoth = (ms) => {
    const t0 = performance.now();
    rv.step(ms);
    rvStepMs += performance.now() - t0;
    wasm.step(ms);
    t = ms;
  };
  const pressAt = (key, at, hold) => {
    rv.press(key, at, hold);
    wasm.press(key, at, hold);
  };

  // Long CENTER (950) + settle 800 -> MODE_CONFIRM; CENTER 120 + settle 800 -> settings.
  pressAt('center', t + 30, 950);
  stepBoth(t + 30 + 950 + 800);
  assert.equal(rv.ex.sim_scene(), 15);
  compareBoth(rv, wasm, 'UID MODE_CONFIRM');
  pressAt('center', t + 30, 120);
  stepBoth(t + 30 + 120 + 800);
  assert.equal(rv.ex.sim_monitor_mode(), 0);
  compareBoth(rv, wasm, 'UID settings entered');

  // DOWN -> binding; RIGHT selects UID row; CENTER opens keypad (scene 4).
  pressAt('down', t + 30, 120);
  stepBoth(t + 30 + 120 + 260);
  assert.equal(rv.ex.sim_scene(), 3, 'DOWN should open BINDING');
  compareBoth(rv, wasm, 'UID binding page');
  pressAt('right', t + 30, 120);
  stepBoth(t + 30 + 120 + 260);
  assert.equal(rv.ex.sim_scene(), 3);
  compareBoth(rv, wasm, 'UID binding after RIGHT');
  pressAt('center', t + 30, 120);
  stepBoth(t + 30 + 120 + 260);
  assert.equal(rv.ex.sim_scene(), 4, 'CENTER on the UID row should open KEYPAD');
  compareBoth(rv, wasm, 'UID keypad');
  return `UID flow reached KEYPAD (scene 4); rv step time ${rvStepMs.toFixed(0)} ms`;
});

// ===========================================================================
// 5. sim_set_connected + sim_ota_set: OTA hotspot flow
// ===========================================================================
test('sim_set_connected and sim_ota_set drive the OTA hotspot flow, matching wasm', async () => {
  const rv = Rv32Simulator.fromBytes(ELF_BYTES);
  const wasm = await createWasmDriver();
  rv.boot();
  wasm.boot();

  let t = 1500;
  rv.step(t); wasm.step(t);
  compareBoth(rv, wasm, 'OTA connected monitor home');
  const connectedPanel = rv.readPanel();

  // Unplug the fake module -> the monitor home must visibly change.
  rv.ex.sim_set_connected(0);
  wasm.ex.sim_set_connected(0);
  t += 1000;
  rv.step(t); wasm.step(t);
  const unplugged = compareBoth(rv, wasm, 'OTA unplugged monitor home');
  assert.ok(panelDiff(connectedPanel, unplugged) > 100, 'sim_set_connected(0) had no visible effect');

  let rvStepMs = 0;
  const stepBoth = (ms) => {
    const t0 = performance.now();
    rv.step(ms);
    rvStepMs += performance.now() - t0;
    wasm.step(ms);
    t = ms;
  };
  const pressAt = (key, at, hold) => {
    rv.press(key, at, hold);
    wasm.press(key, at, hold);
  };

  // Hold DOWN 5.4 s on the unplugged monitor home -> OTA confirm dialog (15).
  pressAt('down', t + 30, 5400);
  stepBoth(t + 30 + 5400 + 800);
  assert.equal(rv.ex.sim_scene(), 15, '5.4s DOWN hold should open MODE_CONFIRM');
  assert.equal(rv.ex.sim_monitor_mode(), 1);
  compareBoth(rv, wasm, 'OTA confirm dialog');

  // CONFIRM -> OTA hotspot page (11).
  pressAt('center', t + 30, 120);
  stepBoth(t + 30 + 120 + 800);
  assert.equal(rv.ex.sim_scene(), 11, 'CONFIRM should open OTA_WIFI');
  assert.equal(rv.ex.sim_monitor_mode(), 1);
  compareBoth(rv, wasm, 'OTA hotspot page');

  stepBoth(t + 300);
  const otaA = compareBoth(rv, wasm, 'OTA +300ms');
  stepBoth(t + 300);
  const otaB = compareBoth(rv, wasm, 'OTA +600ms');

  // Upload progress must reach the progress bar and match wasm.
  rv.ex.sim_ota_set(40, 0);
  wasm.ex.sim_ota_set(40, 0);
  stepBoth(t + 400);
  const uploading = compareBoth(rv, wasm, 'OTA uploading 40%');
  assert.ok(panelDiff(otaB, uploading) > 20,
    'sim_ota_set(40,0) did not visibly change the OTA page');

  rv.ex.sim_ota_set(-1, 0);
  wasm.ex.sim_ota_set(-1, 0);
  stepBoth(t + 200);
  compareBoth(rv, wasm, 'OTA idle again');

  // OK CLOSE returns to the monitor home in monitor mode.
  pressAt('center', t + 30, 120);
  stepBoth(t + 30 + 120 + 700);
  assert.equal(rv.ex.sim_scene(), 0, 'OK CLOSE should return to the monitor home');
  assert.equal(rv.ex.sim_monitor_mode(), 1);
  compareBoth(rv, wasm, 'OTA closed');
  return `OTA flow reached scene 11, progress bar changed; rv step time ${rvStepMs.toFixed(0)} ms`;
});

// ===========================================================================
// 6. Many repeated steps / virtual time stability (5 s over 1000 calls)
// ===========================================================================
test('1000 repeated 5ms steps (5s virtual) resume cleanly with stable stack, matching wasm', async () => {
  const rv = Rv32Simulator.fromBytes(ELF_BYTES);
  const wasm = await createWasmDriver();
  rv.boot();
  wasm.boot();
  let t = 1400;
  rv.step(t); wasm.step(t);
  compareBoth(rv, wasm, 'stress t=1400');

  const spTop = (rv.sim.ramBase + rv.sim.ramSize - 16) >>> 0;
  let totalInstr = 0;
  let maxInstr = 0;
  let minInstr = Infinity;
  const t0 = performance.now();
  for (let i = 0; i < 1000; i++) {
    t += 5;
    rv.step(t);
    wasm.step(t);
    const inst = rv.lastStepInstructions;
    totalInstr += inst;
    if (inst > maxInstr) maxInstr = inst;
    if (inst < minInstr) minInstr = inst;
    assert.equal(rv.sim.regs[2] >>> 0, spTop, `guest sp drifted after step ${i}`);
    assert.equal(rv.now, t);
    if (i % 100 === 99 || i === 0) {
      compareBoth(rv, wasm, `stress step ${i + 1}`);
    }
  }
  const ms = performance.now() - t0;
  assert.equal(t, 6400);
  assert.equal(rv.ex.sim_now(), 6400);
  assert.equal(rv.ex.sim_scene(), 0);
  assert.equal(rv.ex.sim_monitor_mode(), 1);
  compareBoth(rv, wasm, 'stress final');
  return `1000 steps / 5s virtual, ${totalInstr.toLocaleString()} instr in ${ms.toFixed(0)} ms ` +
    `(${(totalInstr / ms / 1000).toFixed(1)} M instr/s), per step min ${minInstr} avg ` +
    `${Math.round(totalInstr / 1000)} max ${maxInstr}, sp stable 0x${spTop.toString(16)}`;
});

// ---------------------------------------------------------------------------
let passed = 0;
let failed = 0;
const started = performance.now();
for (const { name, fn } of tests) {
  const t0 = performance.now();
  try {
    const note = await fn();
    passed++;
    console.log(`ok ${passed} - ${name} (${(performance.now() - t0).toFixed(0)} ms)${note ? `\n       ${note}` : ''}`);
  } catch (error) {
    failed++;
    console.error(`not ok - ${name}`);
    console.error(error && error.stack ? error.stack : error);
  }
}
console.log(`\n${passed} passed, ${failed} failed in ${((performance.now() - started) / 1000).toFixed(1)} s`);
if (failed > 0) process.exitCode = 1;
