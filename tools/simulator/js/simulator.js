/*
 * Device simulator: runs the REAL firmware UI (main/v2/v2_ui.c compiled to
 * wasm) and paints its panel to a canvas.
 *
 * Why this exists: the editor used to draw seven static pages with a JS
 * reimplementation. That cannot show key handling, page transitions or
 * animation without reimplementing 5600 lines of firmware state machine, and it
 * drifts on every firmware change. This runs the firmware itself.
 *
 * Two host-side responsibilities, both measured rather than assumed:
 *
 *  1. A step ends by throwing out of vTaskDelay. That aborts the wasm frames
 *     but does NOT restore __stack_pointer: measured 1359 bytes leaked per
 *     step, 4 MB over 3000 steps. Every step therefore saves and restores it.
 *
 *  2. The panel is what draw_bitmap pushed, not the framebuffer. Reading s_fb
 *     shows each page already complete with no transition at all, because the
 *     dissolve only exists in the push stream.
 */

const PANEL_W = 240;
const PANEL_H = 135;

// The five-way ladder values from main/v2/v2_key.c's calibration table. Using
// the firmware's own values means debounce, long-press and auto-repeat all run
// at their real timings.
export const KEY_ADC = Object.freeze({
    center: 1615,
    up: 2330,
    left: 2540,
    right: 3325,
    down: 3820,
    none: 4095,
});

// Hold long enough to pass the firmware's 3-sample debounce (it polls every
// 5 ms) but short enough not to trigger the 800 ms long-press.
const TAP_MS = 120;

class Budget extends Error {}

export class Simulator {
    constructor(exports, memory) {
        this.ex = exports;
        this.memory = memory;
        this.now = 0;
        this.ready = false;
        this.lastError = null;
    }

    static async load(url) {
        const response = await fetch(url);
        if (!response.ok) {
            throw new Error(`ui.wasm: HTTP ${response.status}`);
        }
        const bytes = await response.arrayBuffer();
        const imports = {
            env: {
                js_yield() { throw new Budget('budget'); },
            },
            wasi_snapshot_preview1: new Proxy({}, {
                get(_target, name) {
                    if (name === 'proc_exit') {
                        return () => { throw new Budget('exit'); };
                    }
                    return () => 0;
                },
            }),
        };
        const { instance } = await WebAssembly.instantiate(bytes, imports);
        return new Simulator(instance.exports, instance.exports.memory);
    }

    /*
     * Step the firmware until the virtual clock reaches `targetMs`.
     *
     * The throw unwinds to here; the firmware resumes on the next call because
     * all loop state is file-scope in v2_ui.c. The stack pointer must be put
     * back or the aborted frames leak.
     */
    step(targetMs) {
        const sp = this.ex.__stack_pointer.value;
        try {
            this.ex.sim_run(targetMs);
        } catch (error) {
            if (!(error instanceof Budget)) {
                this.lastError = error;
                throw error;
            }
        } finally {
            this.ex.__stack_pointer.value = sp;
        }
        this.now = targetMs;
    }

    /* Boot with a container from the editor, or the built-in defaults. */
    boot(containerBytes) {
        this.ex.sim_boot();
        this.ex.sim_clear_script();
        this.now = 0;

        // The parameter tree is injected through the real CRSF parser so the
        // quick pages resolve their name-matched rows.
        try {
            this.ex.sim_load_params();
        } catch (error) {
            // A fixture failure must not stop the UI from booting; the pages
            // simply show "--" for values, which is what a real module-less
            // boot looks like.
            console.warn('simulator: parameter fixture failed', error);
        }

        if (containerBytes && containerBytes.length) {
            this.loadContainer(containerBytes);
        }
        this.ready = true;
    }

    /*
     * Hand the firmware an assets container exactly as the editor packs it.
     * Returns true when the firmware accepted it, which also makes this a
     * contract test: a packer/parser drift shows up here instead of as a
     * preview that quietly disagrees with the device.
     */
    loadContainer(bytes) {
        const ptr = this.ex.malloc(bytes.length);
        if (!ptr) {
            throw new Error('simulator: out of memory loading the container');
        }
        try {
            new Uint8Array(this.memory.buffer, ptr, bytes.length).set(bytes);
            const accepted = this.ex.sim_load_assets(ptr, bytes.length);
            if (!accepted) {
                throw new Error('simulator: the firmware rejected the theme container');
            }
            return true;
        } finally {
            this.ex.free(ptr);
        }
    }

    /* Queue a key tap at a virtual time. The ADC shim reads it while stepping. */
    press(key, atMs = this.now, holdMs = TAP_MS) {
        const adc = KEY_ADC[key];
        if (adc === undefined) {
            throw new Error(`simulator: unknown key "${key}"`);
        }
        this.ex.sim_add_press(atMs, holdMs, adc);
    }

    /* Long-press: hold past the firmware's 800 ms threshold. */
    longPress(key, atMs = this.now) {
        this.press(key, atMs, 900);
    }

    /*
     * Interactive hold: the key stays down until keyUp(). Unlike press(), this
     * is not scheduled in the virtual timeline; the ADC shim reports the level
     * on every sample, so the firmware's own debounce (3 samples), auto-repeat
     * (500 ms then every 140 ms) and long-press (800 ms) all run at their real
     * timings while the caller steps the clock forward.
     */
    keyDown(key) {
        const adc = KEY_ADC[key];
        if (adc === undefined) {
            throw new Error(`simulator: unknown key "${key}"`);
        }
        this.ex.sim_key_down(adc);
    }

    keyUp() {
        this.ex.sim_key_up();
    }

    /* The 240x135 panel as RGB565, a copy so callers cannot alias wasm memory. */
    readPanel() {
        const ptr = this.ex.panel_fb();
        // The view is rebuilt every read: wasm memory growth detaches old views.
        return new Uint16Array(this.memory.buffer, ptr, PANEL_W * PANEL_H).slice();
    }

    get pageCount() {
        return this.ex.sim_page_count();
    }
}

/*
 * Paint RGB565 words into a canvas. Uses ImageData directly: a 240x135 blit at
 * 60 fps is small, and going through a second canvas would only add copies.
 *
 * The preview repaints from a requestAnimationFrame loop, but the firmware only
 * refreshes the panel every 33 ms and not at all on a static page. The ImageData
 * is therefore cached per canvas and put only when a word actually changed, so
 * a still screen costs a comparison instead of a full upload.
 */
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
        // Expand to 8 bits the way the panel's own bit depth implies.
        out[o] = (r << 3) | (r >> 2);
        out[o + 1] = (g << 2) | (g >> 4);
        out[o + 2] = (b << 3) | (b >> 2);
        out[o + 3] = 255;
    }
    if (changed) ctx.putImageData(state.image, 0, 0);
}
