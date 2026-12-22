/*
 * Rv32Simulator - drop-in interactive driver for the bare-metal RV32IMC
 * firmware UI, executing the real compiled ELF in rv32.js.
 *
 * Public class API mirrors tools/simulator/js/simulator.js where it makes sense:
 *   static async load(urlOrBytes), static fromBytes(bytes), reset()
 *   step(targetMs), boot(containerBytes), loadContainer(bytes)
 *   press(key, atMs, holdMs), longPress(key, atMs), keyDown(key), keyUp()
 *   readPanel(), readFramebuffer(), get pageCount()
 *
 * Additional host/runtime surface:
 *   ex                 compatibility object with all sim_* host queries/mutators
 *   sim                underlying RV32 instance (for debugging / raw memory)
 *   readMemory(addr,len), writeMemory(addr, bytes)
 *   lastStepInstructions, totalInstructions, lastError, now, ready
 *
 * Works in browsers and Node (no Node-only APIs). The ELF must be built by
 * tools/rv32sim/build.mjs (prebuilt/ui-interactive.elf).
 */
import { RV32 } from './rv32.js';

const PANEL_W = 240;
const PANEL_H = 135;
const PANEL_BYTES = PANEL_W * PANEL_H * 2;
const TAP_MS = 120;
const DEFAULT_STEP_BUDGET = 250_000_000;
const DEFAULT_HOST_BUDGET = 20_000_000;
const STARTUP_BUDGET = 2_000_000;

// Same five-way ladder values as tools/simulator/js/simulator.js and
// main/v2/v2_key.c's calibration table.
export const KEY_ADC = Object.freeze({
  center: 1615,
  up: 2330,
  left: 2540,
  right: 3325,
  down: 3820,
  none: 4095,
});

// Host exports retained in ui-interactive.elf's symbol table by build.mjs.
// Return kinds: 'i' = signed int (matches wasm i32 JS results), 'u' = uint32
// (timestamps / guest pointers), 'v' = void.
const HOST_METHODS = {
  // libc heap for loadContainer and low-level compatibility
  malloc: 'u',
  free: 'v',
  // booting, host fixtures, assets
  sim_boot: 'v',
  sim_clear_script: 'v',
  sim_load_params: 'i',
  sim_params_loaded: 'i',
  sim_load_assets: 'i',
  sim_set_connected: 'v',
  sim_enable_uid: 'v',
  sim_ota_set: 'v',
  // input
  sim_add_press: 'v',
  sim_key_down: 'v',
  sim_key_up: 'v',
  // time and frame readback
  sim_now: 'u',
  panel_fb: 'u',
  panel_pushes: 'i',
  sim_fb: 'u',
  // UI state queries
  sim_scene: 'i',
  sim_quick_page: 'i',
  sim_quick_row: 'i',
  sim_slide_active: 'i',
  sim_monitor_mode: 'i',
  sim_ui_style: 'i',
  // theme queries ("bg" is sim_theme_color_bg, a thin wrapper added in rv_host.c,
  // plus host.c's original sim_color_bg for backwards compatibility)
  sim_color_bg: 'i',
  sim_theme_color_bg: 'i',
  sim_theme_color_panel: 'i',
  sim_theme_color_accent: 'i',
  sim_theme_color_alert: 'i',
  sim_theme_color_text: 'i',
  sim_theme_color_text_dim: 'i',
  sim_theme_anim_speed: 'i',
  sim_theme_anim_curve: 'i',
  sim_page_count: 'i',
  sim_page_at: 'i',
};

function toBytes(value, what = 'bytes') {
  if (value instanceof Uint8Array) return value;
  if (ArrayBuffer.isView(value)) {
    return new Uint8Array(value.buffer, value.byteOffset, value.byteLength);
  }
  if (value instanceof ArrayBuffer) return new Uint8Array(value);
  if (Array.isArray(value)) return Uint8Array.from(value);
  throw new TypeError(`rv32sim: ${what} must be an ArrayBuffer, typed array, or byte array`);
}

function isUrlLike(value) {
  return typeof value === 'string' || (typeof URL !== 'undefined' && value instanceof URL);
}

/**
 * Interactive driver for prebuilt/ui-interactive.elf.
 *
 * `rv_step(deadline_ms)` in the guest wraps sim_run() in setjmp()/longjmp(); the
 * firmware's vTaskDelay -> js_yield longjmps back to rv_step, which returns to
 * the interpreter like the wasm host's thrown Budget, but with a fresh CPU
 * stack per JS call. All UI/host state persists in guest RAM across calls.
 */
export class Rv32Simulator {
  constructor(elfBytes, options = {}) {
    this.stepBudget = Number.isFinite(options.stepBudget) ? options.stepBudget : DEFAULT_STEP_BUDGET;
    this.hostBudget = Number.isFinite(options.hostBudget) ? options.hostBudget : DEFAULT_HOST_BUDGET;
    this.ramSize = Number.isFinite(options.ramSize) ? options.ramSize : 8 * 1024 * 1024;
    // Own a copy so reset() is deterministic even if the caller mutates its buffer.
    this._elfBytes = toBytes(elfBytes, 'ELF image').slice();
    this.ex = this._buildExports();
    this._init();
  }

  /**
   * Fetch and load an ELF. Accepts a URL/string (fetch), a Response-like object
   * with arrayBuffer(), or raw bytes (ArrayBuffer / typed array / byte array).
   */
  static async load(source, options = {}) {
    if (isUrlLike(source)) {
      const response = await fetch(source);
      if (!response.ok) {
        throw new Error(`ui-interactive.elf: HTTP ${response.status}`);
      }
      const bytes = new Uint8Array(await response.arrayBuffer());
      return new Rv32Simulator(bytes, options);
    }
    if (source instanceof ArrayBuffer || ArrayBuffer.isView(source) || Array.isArray(source)) {
      return new Rv32Simulator(source, options);
    }
    if (source && typeof source.arrayBuffer === 'function') {
      const bytes = new Uint8Array(await source.arrayBuffer());
      return new Rv32Simulator(bytes, options);
    }
    throw new TypeError('rv32sim: load() expects a URL, Response-like, or ELF bytes');
  }

  /** Synchronous convenience for Node/tests that already hold the ELF bytes. */
  static fromBytes(bytes, options = {}) {
    return new Rv32Simulator(bytes, options);
  }

  _init() {
    this.sim = new RV32({ ramSize: this.ramSize });
    this.elf = this.sim.loadElf(this._elfBytes);
    this._symbols = this.elf.symbols;
    this._requireSymbols();
    this.now = 0;
    this.ready = false;
    this.lastError = null;
    this.lastStepInstructions = 0;
    this.lastCallInstructions = 0;
    this.totalInstructions = 0;

    // Run _start once: clear BSS/init data and park at the startup ebreak
    // (interactive main() returns without booting the UI). The interpreter then
    // calls exported functions directly via callFunction().
    const n = this.sim.run(STARTUP_BUDGET);
    const page = this.sim.pc >>> 0;
    if (this.sim.haltReason !== 'ebreak' || n >= STARTUP_BUDGET) {
      throw new Error(
        `rv32sim: interactive ELF startup did not reach main()'s ebreak ` +
        `(reason=${this.sim.haltReason}, pc=0x${page.toString(16)}, steps=${n})`);
    }
  }

  _requireSymbols() {
    const required = ['rv_step', 'sim_run', ...Object.keys(HOST_METHODS)];
    const missing = required.filter((name) => !this._symbols.has(name));
    if (missing.length) {
      throw new Error(`rv32sim: ELF is missing required symbols: ${missing.join(', ')}`);
    }
  }

  /** Reload the ELF from scratch: fresh RAM, BSS, heap, host state and virtual clock. */
  reset() {
    this._init();
    return this;
  }

  /** Guest RAM view/compatibility shim. `buffer` starts at address `base` (0x80000000). */
  get memory() {
    return {
      buffer: this.sim.ram.buffer,
      base: this.sim.ramBase,
      byteLength: this.sim.ramSize,
      readBytes: (addr, length) => this.readMemory(addr, length),
      writeBytes: (addr, bytes) => this.writeMemory(addr, bytes),
    };
  }

  readMemory(addr, length) {
    return this.sim.readBytes(addr >>> 0, length >>> 0);
  }

  writeMemory(addr, bytes) {
    this.sim.writeBytes(addr >>> 0, toBytes(bytes));
  }

  _addr(name) {
    const addr = this._symbols.get(name);
    if (addr === undefined) throw new Error(`rv32sim: missing ELF symbol "${name}"`);
    return addr;
  }

  _describeHalt(res) {
    if (res.haltReason && res.haltInfo) {
      const info = res.haltInfo;
      return `${res.haltReason} at pc=0x${Number(info.pc).toString(16)} ` +
        `(mcause=${info.cause}, mtval=0x${Number(info.tval).toString(16)})`;
    }
    return res.haltReason || 'instruction budget exhausted before returning';
  }

  _invoke(name, args, kind, budget) {
    const before = this.sim.instructions >>> 0;
    let res;
    try {
      res = this.sim.callFunction(this._addr(name), args, { maxSteps: budget });
    } catch (error) {
      this.lastError = error;
      throw error;
    }
    const delta = ((this.sim.instructions >>> 0) - before) >>> 0;
    this.lastCallInstructions = delta;
    this.totalInstructions += delta;
    if (res.haltReason !== 'returned') {
      const error = new Error(
        `rv32sim: ${name}(${args.join(', ')}) did not return: ${this._describeHalt(res)} ` +
        `after ${res.steps} instructions`);
      error.haltReason = res.haltReason;
      error.haltInfo = res.haltInfo;
      error.steps = res.steps;
      this.lastError = error;
      throw error;
    }
    const value = res.value >>> 0;
    if (kind === 'i') return value | 0;
    if (kind === 'v') return undefined;
    return value; // 'u': uint32 (pointer, timestamp) or void caller ignores it
  }

  _hostCall(name, args, kind) {
    return this._invoke(name, args, kind, this.hostBudget);
  }

  _stepHost(targetMs) {
    if (typeof targetMs !== 'number' || !Number.isFinite(targetMs) || targetMs < 0) {
      const error = new RangeError(`rv32sim: step() target must be a finite non-negative number (got ${targetMs})`);
      this.lastError = error;
      throw error;
    }
    const deadline = Math.trunc(targetMs) >>> 0;
    const before = this.sim.instructions >>> 0;
    let res;
    try {
      res = this.sim.callFunction(this._addr('rv_step'), [deadline], { maxSteps: this.stepBudget });
    } catch (error) {
      this.lastError = error;
      throw error;
    }
    const delta = ((this.sim.instructions >>> 0) - before) >>> 0;
    this.lastStepInstructions = delta;
    this.lastCallInstructions = delta;
    this.totalInstructions += delta;

    if (res.haltReason !== 'returned') {
      const error = new Error(
        `rv32sim: rv_step(${targetMs}) did not return within ` +
        `${this.stepBudget.toLocaleString()} instructions: ${this._describeHalt(res)}`);
      error.haltReason = res.haltReason;
      error.haltInfo = res.haltInfo;
      error.steps = res.steps;
      this.lastError = error;
      throw error;
    }
    if (res.value !== 1) {
      const error = new Error(
        `rv32sim: rv_step(${targetMs}) returned ${res.value} instead of yielding at the deadline`);
      this.lastError = error;
      throw error;
    }
    // Like the wasm Simulator, `now` is the requested virtual deadline; the
    // firmware's 5 ms tick may overshoot it by a few ms (ex.sim_now() shows that).
    this.now = targetMs;
  }

  /**
   * Advance the firmware virtual clock to targetMs. Calls rv_step(targetMs) in
   * the guest; js_yield() unwinds from vTaskDelay via longjmp back to rv_step,
   * exactly mirroring the wasm throw/resume step while keeping state in RAM.
   */
  step(targetMs) {
    this._stepHost(targetMs);
  }

  /* Boot with a container from the editor, or the built-in defaults. */
  boot(containerBytes) {
    let container = null;
    if (containerBytes !== undefined && containerBytes !== null) {
      container = toBytes(containerBytes, 'container');
    }
    this.ex.sim_boot();
    this.ex.sim_clear_script();
    this.now = 0;

    // Same sequence as tools/simulator/js/simulator.js: inject the parameter
    // fixture through the real CRSF parser; a fixture failure must not prevent
    // the UI from booting.
    try {
      this.ex.sim_load_params();
    } catch (error) {
      console.warn('simulator: parameter fixture failed', error);
    }

    if (container && container.length) {
      this.loadContainer(container);
    }
    this.ready = true;
  }

  /**
   * Hand the firmware an assets container exactly as the editor packs it.
   * Allocates through the guest's newlib malloc, writes into guest RAM with the
   * interpreter, calls sim_load_assets(), and always frees the temporary block.
   */
  loadContainer(bytes) {
    const data = toBytes(bytes, 'container');
    const ptr = this.ex.malloc(data.length) >>> 0;
    if (!ptr) {
      const error = new Error('simulator: out of memory loading the container');
      this.lastError = error;
      throw error;
    }
    try {
      this.sim.writeBytes(ptr, data);
      const accepted = this.ex.sim_load_assets(ptr, data.length);
      if (!accepted) {
        const error = new Error('simulator: the firmware rejected the theme container');
        this.lastError = error;
        throw error;
      }
      return true;
    } finally {
      this.ex.free(ptr);
    }
  }

  _adcFor(key) {
    const adc = KEY_ADC[key];
    if (adc === undefined) throw new Error(`simulator: unknown key "${key}"`);
    return adc;
  }

  /* Queue a key tap at a virtual time; the ADC shim reads it while stepping. */
  press(key, atMs = this.now, holdMs = TAP_MS) {
    this.ex.sim_add_press(atMs, holdMs, this._adcFor(key));
  }

  /* Long-press: hold past the firmware's 800 ms threshold. */
  longPress(key, atMs = this.now) {
    this.press(key, atMs, 900);
  }

  /* Interactive hold: level stays until keyUp(); debounce/repeat run in firmware. */
  keyDown(key) {
    this.ex.sim_key_down(this._adcFor(key));
  }

  keyUp() {
    this.ex.sim_key_up();
  }

  /* The 240x135 panel as RGB565, a fresh copy each call. */
  readPanel() {
    const ptr = this.ex.panel_fb() >>> 0;
    const out = new Uint16Array(PANEL_W * PANEL_H);
    for (let i = 0, addr = ptr; i < out.length; i++, addr = (addr + 2) >>> 0) {
      out[i] = this.sim.readU16(addr);
    }
    return out;
  }

  /* The firmware framebuffer (sim_fb) as RGB565, a fresh copy each call.
   * Unlike the panel it never contains slide-frontier or particle overlays. */
  readFramebuffer() {
    const ptr = this.ex.sim_fb() >>> 0;
    const out = new Uint16Array(PANEL_W * PANEL_H);
    for (let i = 0, addr = ptr; i < out.length; i++, addr = (addr + 2) >>> 0) {
      out[i] = this.sim.readU16(addr);
    }
    return out;
  }

  get pageCount() {
    return this.ex.sim_page_count();
  }

  _buildExports() {
    const ex = {};
    for (const [name, kind] of Object.entries(HOST_METHODS)) {
      ex[name] = (...args) => this._hostCall(name, args, kind);
    }
    // Compatibility: wasm-style callers invoke ex.sim_run(ms) to advance; route
    // it through rv_step so js_yield is armed and this.now stays in sync.
    ex.sim_run = (ms) => { this._stepHost(ms); };
    Object.defineProperty(ex, 'memory', {
      enumerable: true,
      get: () => this.memory,
    });
    return ex;
  }
}

/* -------------------------------------------------------------------------
 * paintPanel: identical contract to tools/simulator/js/simulator.js.
 * Kept here so this module can be used as a single-file replacement for the
 * wasm simulator module without touching the editor's import of paintPanel.
 * ------------------------------------------------------------------------- */
const panelImages = new WeakMap();

export function paintPanel(canvas, pixels) {
  const ctx = canvas.getContext('2d');
  let state = panelImages.get(canvas);
  if (!state) {
    state = {
      image: ctx.createImageData(PANEL_W, PANEL_H),
      last: new Uint16Array(PANEL_W * PANEL_H),
    };
    panelImages.set(canvas, state);
  }
  const out = state.image.data;
  const last = state.last;
  let changed = false;
  for (let i = 0; i < pixels.length; i++) {
    const v = pixels[i];
    if (v !== last[i]) {
      changed = true;
      last[i] = v;
    }
    const r = (v >> 11) & 0x1f;
    const g = (v >> 5) & 0x3f;
    const b = v & 0x1f;
    const o = i * 4;
    out[o] = (r << 3) | (r >> 2);
    out[o + 1] = (g << 2) | (g >> 4);
    out[o + 2] = (b << 3) | (b >> 2);
    out[o + 3] = 255;
  }
  if (changed) ctx.putImageData(state.image, 0, 0);
}

export default Rv32Simulator;
