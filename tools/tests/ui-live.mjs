/*
 * Browser-level test for the virtual five-way joystick and the live module
 * clock, driven over the Chrome DevTools Protocol.
 *
 * What this has to prove, and why each check cannot pass vacuously:
 *   - the preview advances with no input at all, so the module animates the way
 *     the real one does (compare canvas hashes over time);
 *   - a pointer drag deflects the stick and the contact is held down, not
 *     tapped (data-active and the knob transform while the button is down);
 *   - the held level reaches the firmware, not just the CSS (the device page
 *     leaves home, which only a real key event does);
 *   - releasing clears the contact (the panel must not stay stuck);
 *   - losing window focus mid-hold releases it too, because Alt-Tab never
 *     delivers a pointerup and the firmware would otherwise repeat forever;
 *   - the keyboard still drives the same five-way;
 *   - the page logs no errors.
 *
 * The wasm tests already prove the firmware's debounce, auto-repeat and
 * long-press timings. This file owns the browser half: pointer mapping,
 * hold/release, and the requestAnimationFrame clock.
 *
 * Usage: node ui-live.mjs <chrome> <simulator dir> [port] [base path]
 */

import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync, existsSync, readFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import net from 'node:net';

const [chromePath, simDir, portArg, basePathArg] = process.argv.slice(2);
if (!chromePath || !simDir) {
    console.error('usage: node ui-live.mjs <chrome> <simulator dir> [port] [base path]');
    process.exit(2);
}

const port = Number(portArg || 8871);
// cache-server.mjs keeps requests inside its root by string prefix, so it needs
// an absolute path: a relative "tools/simulator" arrives with forward slashes
// and every join produces backslashes, which fails the containment check.
const simRoot = resolve(simDir);
const basePath = (basePathArg || '/').replace(/\/*$/, '/');
const appUrl = `http://127.0.0.1:${port}${basePath}`;
const profile = mkdtempSync(join(tmpdir(), 'elrs-ui-live-'));

let server = null;
let chrome = null;
let cdp = null;
let failures = 0;

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

function cleanup() {
    try { cdp?.close(); } catch { /* already gone */ }
    if (chrome && !chrome.killed) { try { chrome.kill(); } catch { /* already dead */ } }
    if (server && !server.killed) { try { server.kill(); } catch { /* already dead */ } }
    try { rmSync(profile, { recursive: true, force: true }); } catch { /* locked */ }
}

function fail(message) {
    console.error(`ui: FAIL ${message}`);
    cleanup();
    process.exit(1);
}

function check(name, ok, detail) {
    if (!ok) failures++;
    console.log(`ui: ${ok ? 'PASS' : 'FAIL'} ${name}${detail === undefined ? '' : ` (${detail})`}`);
}

function portOpen(p) {
    return new Promise((resolve) => {
        const socket = net.connect({ host: '127.0.0.1', port: p });
        socket.setTimeout(800);
        socket.on('connect', () => { socket.destroy(); resolve(true); });
        socket.on('timeout', () => { socket.destroy(); resolve(false); });
        socket.on('error', () => resolve(false));
    });
}

async function waitForPort(p, want, timeoutMs = 15000) {
    const deadline = Date.now() + timeoutMs;
    while (Date.now() < deadline) {
        if ((await portOpen(p)) === want) return true;
        await sleep(150);
    }
    return false;
}

/* ------------------------------------------------------------------ CDP */

class Cdp {
    constructor(url) {
        this.url = url;
        this.nextId = 1;
        this.pending = new Map();
        this.events = [];
    }

    async open() {
        this.ws = new WebSocket(this.url);
        await new Promise((resolve, reject) => {
            this.ws.addEventListener('open', resolve, { once: true });
            this.ws.addEventListener('error', () => reject(new Error('devtools socket failed')), { once: true });
        });
        this.ws.addEventListener('message', (event) => {
            const message = JSON.parse(event.data);
            if (message.id && this.pending.has(message.id)) {
                const { resolve, reject } = this.pending.get(message.id);
                this.pending.delete(message.id);
                if (message.error) reject(new Error(message.error.message));
                else resolve(message.result);
                return;
            }
            if (message.method) this.events.push(message);
        });
    }

    send(method, params = {}) {
        const id = this.nextId++;
        return new Promise((resolve, reject) => {
            this.pending.set(id, { resolve, reject });
            this.ws.send(JSON.stringify({ id, method, params }));
        });
    }

    close() {
        try { this.ws.close(); } catch { /* already gone */ }
    }
}

async function evaluate(expression) {
    const result = await cdp.send('Runtime.evaluate', {
        expression,
        awaitPromise: true,
        returnByValue: true,
    });
    if (result.exceptionDetails) {
        throw new Error(result.exceptionDetails.exception?.description
            || result.exceptionDetails.text
            || 'evaluation threw');
    }
    return result.result.value;
}

/* FNV-1a over the canvas pixels: any repaint changes it. */
const HASH = `(() => {
    const c = document.getElementById('preview');
    const d = c.getContext('2d').getImageData(0, 0, 240, 135).data;
    let h = 2166136261;
    for (let i = 0; i < d.length; i += 4) {
        h ^= (d[i] << 16) | (d[i + 1] << 8) | d[i + 2];
        h = Math.imul(h, 16777619);
    }
    return h >>> 0;
})()`;

async function waitFor(what, fn, timeoutMs = 20000) {
    const deadline = Date.now() + timeoutMs;
    let last;
    while (Date.now() < deadline) {
        try {
            const value = await fn();
            if (value) return value;
            last = value;
        } catch (error) {
            last = error.message;
        }
        await sleep(100);
    }
    fail(`timed out waiting for ${what} (last: ${JSON.stringify(last)})`);
}

async function mouse(type, x, y, buttons) {
    await cdp.send('Input.dispatchMouseEvent', {
        type, x, y, button: 'left', buttons, clickCount: 1,
    });
}

async function pressKey(key, code, vk) {
    await cdp.send('Input.dispatchKeyEvent', { type: 'keyDown', key, code, windowsVirtualKeyCode: vk });
    await cdp.send('Input.dispatchKeyEvent', { type: 'keyUp', key, code, windowsVirtualKeyCode: vk });
}

/* ----------------------------------------------------------------- main */

try {
    const serverScript = join(dirname(fileURLToPath(import.meta.url)), 'cache-server.mjs');
    server = spawn(process.execPath, [serverScript, simRoot, String(port), '600'], {
        stdio: 'ignore',
        windowsHide: true,
    });
    if (!(await waitForPort(port, true))) fail(`the test server never opened port ${port}`);

    chrome = spawn(chromePath, [
        '--headless=new',
        '--disable-gpu',
        '--no-sandbox',
        '--no-first-run',
        '--disable-extensions',
        '--remote-debugging-port=0',
        `--user-data-dir=${profile}`,
        '--window-size=1440,900',
        'about:blank',
    ], { stdio: 'ignore', windowsHide: true });

    const portFile = join(profile, 'DevToolsActivePort');
    const deadline = Date.now() + 20000;
    while (!existsSync(portFile) && Date.now() < deadline) await sleep(150);
    if (!existsSync(portFile)) fail('Chrome never published a debugging port');
    const [devtoolsPort] = readFileSync(portFile, 'utf8').split('\n');

    const target = await waitFor('a page target', async () => {
        const response = await fetch(`http://127.0.0.1:${devtoolsPort}/json/new?${encodeURIComponent(appUrl)}`, { method: 'PUT' });
        return response.ok ? response.json() : null;
    }, 15000);

    cdp = new Cdp(target.webSocketDebuggerUrl);
    await cdp.open();
    await cdp.send('Runtime.enable');
    await cdp.send('Page.enable');
    await cdp.send('Log.enable');

    await waitFor('the editor', () => evaluate('window.__themeEditorReady === true'));
    const status = await waitFor('the simulator status',
        () => evaluate(`document.getElementById('playStatus')?.textContent ?? ''`));
    check('the simulator runs the real firmware',
        /Device simulation is on|设备模拟已开启/.test(status), status);
    await sleep(600);

    /* ------------------------------------------------------------ keyboard */
    const beforeKeyboard = await evaluate(`document.querySelector('.mission-card.active')?.dataset.scene ?? null`);
    await pressKey('ArrowRight', 'ArrowRight', 39);
    await sleep(500);
    const afterKeyboard = await evaluate(`document.querySelector('.mission-card.active')?.dataset.scene ?? null`);
    check('the keyboard drives the five-way',
        beforeKeyboard === 'device' && /^quick\d+$/.test(afterKeyboard ?? ''),
        `${beforeKeyboard} -> ${afterKeyboard}`);
    await pressKey('ArrowLeft', 'ArrowLeft', 37);
    await sleep(500);
    check('the keyboard returns to the device page',
        (await evaluate(`document.querySelector('.mission-card.active')?.dataset.scene ?? null`)) === 'device');

    /* ------------------------------------------------------- live clock */
    const frames = [];
    for (let i = 0; i < 6; i++) {
        frames.push(await evaluate(HASH));
        await sleep(180);
    }
    const distinct = new Set(frames).size;
    // The ELRS pages carry continuous motion (header highlight, breathing band,
    // pip and signal wave), so almost every sample has to be a new frame.
    check('the device page animates with no input at all', distinct >= 5,
        `${distinct} of 6 distinct frames`);

    await pressKey('ArrowRight', 'ArrowRight', 39);
    await sleep(450);
    const quickFrames = [];
    for (let i = 0; i < 4; i++) {
        quickFrames.push(await evaluate(HASH));
        await sleep(160);
    }
    const quickDistinct = new Set(quickFrames).size;
    check('a quick page animates too, not just the device page', quickDistinct >= 3,
        `${quickDistinct} of 4 distinct frames`);
    await pressKey('ArrowLeft', 'ArrowLeft', 37);
    await sleep(450);
    check('the keyboard is back on the device page',
        (await evaluate(`document.querySelector('.mission-card.active')?.dataset.scene ?? null`)) === 'device');

    /* ---------------------------------------------------------- joystick */
    const geom = await evaluate(`(() => {
        const joy = document.getElementById('joystick');
        const rect = joy.getBoundingClientRect();
        return {
            x: rect.left, y: rect.top, w: rect.width, h: rect.height,
            keys: [...joy.querySelectorAll('.dpad')].map((b) => b.dataset.key),
            knob: getComputedStyle(joy.querySelector('.joystick-knob')).transform,
        };
    })()`);
    check('the joystick is a round, visible control',
        geom.w > 0 && Math.round(geom.w) === Math.round(geom.h),
        `${geom.w}x${geom.h} at ${Math.round(geom.x)},${Math.round(geom.y)}`);
    check('all five contacts exist as real buttons',
        JSON.stringify(geom.keys) === JSON.stringify(['up', 'left', 'center', 'right', 'down']),
        geom.keys.join(','));
    check('the knob starts centred', geom.knob === 'matrix(1, 0, 0, 1, 0, 0)', geom.knob);

    const cx = geom.x + geom.w / 2;
    const cy = geom.y + geom.h / 2;
    await mouse('mousePressed', cx, cy, 1);
    await mouse('mouseMoved', cx, cy - 20, 1);
    await mouse('mouseMoved', cx, cy - 46, 1);
    await sleep(120);

    const held = await evaluate(`(() => {
        const joy = document.getElementById('joystick');
        return {
            active: joy.dataset.active ?? null,
            pressed: joy.matches('[data-active="up"]'),
            knob: getComputedStyle(joy.querySelector('.joystick-knob')).transform,
            x: joy.style.getPropertyValue('--knob-x'),
            y: joy.style.getPropertyValue('--knob-y'),
        };
    })()`);
    check('a pointer drag tilts the stick and holds the contact',
        held.active === 'up' && held.pressed && held.y === '-20px' && held.x === '0px'
        && held.knob === 'matrix(1, 0, 0, 1, 0, -20)',
        JSON.stringify(held));

    const holdStart = await evaluate(HASH);
    await sleep(900);
    const holdEnd = await evaluate(HASH);
    check('the panel keeps running while the stick is held', holdStart !== holdEnd,
        `${holdStart} -> ${holdEnd}`);

    // UP on the device page opens a settings page, so leaving the device card
    // proves the level reached the firmware rather than only the CSS.
    const afterHold = await evaluate(`document.querySelector('.mission-card.active')?.dataset.scene ?? null`);
    check('the held level reached the firmware', afterHold === null, `active card: ${afterHold}`);

    await mouse('mouseReleased', cx, cy - 46, 0);
    // The knob animates home over 90 ms; a fixed delay measured the transform
    // mid-transition and failed on a fast machine. Wait for the end state.
    const released = await waitFor('the knob to settle', async () => {
        const state = await evaluate(`(() => {
            const joy = document.getElementById('joystick');
            return {
                active: joy.dataset.active ?? null,
                knob: getComputedStyle(joy.querySelector('.joystick-knob')).transform,
            };
        })()`);
        return state.active === null && state.knob === 'matrix(1, 0, 0, 1, 0, 0)' ? state : null;
    }, 3000);
    check('releasing clears the contact and centres the knob',
        released.active === null && released.knob === 'matrix(1, 0, 0, 1, 0, 0)',
        JSON.stringify(released));

    /* ------------------------------------------------- a real focus change */
    /*
     * Alt-Tab while holding a direction never delivers a pointerup, and the
     * firmware would auto-repeat that level forever. The page releases the
     * contact on blur; this activates a second tab, which is a real focus loss
     * rather than a synthesized event, so the check fails if the guard is gone.
     *
     * The stick is grabbed at the top rather than at the centre: a press on the
     * centre is itself a key, and this test is about the hold.
     */
    await mouse('mousePressed', cx, cy - 46, 1);
    await sleep(150);
    check('a second hold is active before the focus change',
        (await evaluate(`document.getElementById('joystick').dataset.active ?? null`)) === 'up');

    const otherTab = await cdp.send('Target.createTarget', { url: 'about:blank' });
    await cdp.send('Target.activateTarget', { targetId: otherTab.targetId });
    // A hidden document does not advance CSS transitions, so the knob stays at
    // its last computed offset here; only the contact state can be asserted.
    const blurred = await waitFor('the stick to release on blur', async () => {
        const state = await evaluate(`(() => {
            const joy = document.getElementById('joystick');
            return {
                focused: document.hasFocus(),
                visible: document.visibilityState,
                active: joy.dataset.active ?? null,
            };
        })()`);
        return state.focused === false && state.active === null ? state : null;
    }, 5000);
    check('losing focus releases the held contact', blurred.focused === false && blurred.active === null,
        JSON.stringify(blurred));

    await cdp.send('Target.closeTarget', { targetId: otherTab.targetId });
    await cdp.send('Target.activateTarget', { targetId: target.id });
    await waitFor('the app to regain focus', async () => (await evaluate('document.hasFocus()')) === true);
    // The pointerup is delivered here, after the guard already fired: a second
    // release must be harmless.
    await mouse('mouseReleased', cx, cy - 46, 0);
    const settled = await waitFor('the knob to settle after focus returns', async () => {
        const knob = await evaluate(`getComputedStyle(document.getElementById('joystick').querySelector('.joystick-knob')).transform`);
        return knob === 'matrix(1, 0, 0, 1, 0, 0)' ? knob : null;
    }, 3000);
    check('the knob settles back once the tab is visible again', settled === 'matrix(1, 0, 0, 1, 0, 0)', settled);

    // Pointer input has to work again once the tab is back in front.
    await mouse('mousePressed', cx, cy, 1);
    await sleep(120);
    const recovered = await evaluate(`document.getElementById('joystick').dataset.active ?? null`);
    await mouse('mouseReleased', cx, cy, 0);
    check('the stick responds again after the tab regains focus', recovered === 'center',
        `active: ${recovered}`);

    /* --------------------------------------------- keyboard focus ring */
    /*
     * The five contacts are the keyboard and screen-reader path, and the knob
     * paints after the buttons: the centre contact's ring would be covered by
     * it. Count accent-coloured pixels around the centre, because the ring is a
     * painted pixel, not a property. Idle there are none.
     */
    const ring = await evaluate(`(() => {
        const joy = document.getElementById('joystick').getBoundingClientRect();
        return {
            x: Math.round(joy.left + joy.width / 2 - 24),
            y: Math.round(joy.top + joy.height / 2 - 24),
            width: 48, height: 48, scale: 1,
        };
    })()`);
    const accentPixels = async () => {
        const shot = await cdp.send('Page.captureScreenshot', { format: 'png', clip: ring });
        return evaluate(`(async () => {
            const image = new Image();
            image.src = 'data:image/png;base64,${shot.data}';
            await image.decode();
            const canvas = document.createElement('canvas');
            canvas.width = image.width;
            canvas.height = image.height;
            const context = canvas.getContext('2d');
            context.drawImage(image, 0, 0);
            const data = context.getImageData(0, 0, canvas.width, canvas.height).data;
            let count = 0;
            for (let i = 0; i < data.length; i += 4) {
                // The accent is #ff6a2c; allow for the ring's antialiased edge.
                if (data[i] > 190 && data[i + 1] > 60 && data[i + 1] < 165 && data[i + 2] < 110) count++;
            }
            return count;
        })()`);
    };

    // A pointer click was the last interaction, so Chrome would treat focus as
    // pointer-driven. A real Tab user has keyboard modality; restore it.
    await cdp.send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Shift', code: 'ShiftLeft', windowsVirtualKeyCode: 16, modifiers: 8 });
    await cdp.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Shift', code: 'ShiftLeft', windowsVirtualKeyCode: 16 });
    await evaluate(`document.activeElement?.blur()`);
    await sleep(200);
    const ringBefore = await accentPixels();
    const focusState = await evaluate(`(() => {
        const button = document.querySelector('#joystick .dpad-center');
        button.focus();
        return {
            focused: document.activeElement === button,
            visible: button.matches(':focus-visible'),
        };
    })()`);
    await sleep(250);
    const ringAfter = await accentPixels();
    check('the focused centre contact paints its ring over the knob',
        focusState.focused && focusState.visible && ringBefore < 20 && ringAfter > 100,
        `${JSON.stringify(focusState)} accent pixels ${ringBefore} -> ${ringAfter}`);
    await evaluate(`document.activeElement?.blur()`);

    /* ------------------------------------- motion and palette controls */
    const controls = await evaluate(`(() => {
        const speed = document.getElementById('speedRange');
        const curve = document.getElementById('curveSelect');
        const accent = document.getElementById('colorAccent');
        if (!speed || !curve || !accent) return { ok: false, reason: 'missing control' };
        speed.value = '175';
        speed.dispatchEvent(new Event('input', { bubbles: true }));
        curve.value = '3';
        curve.dispatchEvent(new Event('change', { bubbles: true }));
        accent.value = '#00ff00';
        accent.dispatchEvent(new Event('input', { bubbles: true }));
        const doc = JSON.parse(localStorage.getItem('elrs-helper-theme-v1') || '{}');
        return {
            ok: true,
            speedOut: document.getElementById('speedValue')?.textContent,
            speed: doc.animSpeed,
            curve: doc.animCurve,
            accent: doc.colors?.accent,
        };
    })()`);
    await sleep(500);
    check('motion and palette controls update the saved theme',
        controls.ok && controls.speedOut === '175%' && controls.speed === 175
        && controls.curve === 3 && controls.accent === 0x07e0,
        JSON.stringify(controls));

    /* ------------------------------------------- preset themes and pages */
    const presets = await evaluate(`(() => {
        const hashCanvas = (c) => {
            const d = c.getContext('2d').getImageData(0, 0, 240, 135).data;
            let h = 2166136261;
            for (let i = 0; i < d.length; i += 4) {
                h ^= d[i] | (d[i + 1] << 8) | (d[i + 2] << 16);
                h = Math.imul(h, 16777619);
            }
            return h >>> 0;
        };
        const canvases = () => [...document.querySelectorAll('.mission-card canvas')];
        const classicBtn = document.querySelector('#presetGrid .preset-card[data-preset="classic"]');
        const topGunBtn = document.querySelector('#presetGrid .preset-card[data-preset="topgun"]');
        if (!classicBtn || !topGunBtn) return { ok: false, reason: 'missing preset buttons' };
        const before = canvases().map(hashCanvas).join(',');
        classicBtn.click();
        const afterClassic = canvases().map(hashCanvas).join(',');
        const docClassic = JSON.parse(localStorage.getItem('elrs-helper-theme-v1') || '{}');
        topGunBtn.click();
        const afterTopGun = canvases().map(hashCanvas).join(',');
        const docTopGun = JSON.parse(localStorage.getItem('elrs-helper-theme-v1') || '{}');
        return {
            ok: true,
            classicChanged: before !== afterClassic,
            topGunChanged: afterClassic !== afterTopGun,
            classicStyle: docClassic.uiStyle,
            topGunStyle: docTopGun.uiStyle,
            topGunSpeed: docTopGun.animSpeed,
            topGunCurve: docTopGun.animCurve,
            topGunAccent: docTopGun.colors?.accent,
            active: document.querySelector('#presetGrid .preset-card.active')?.dataset.preset,
        };
    })()`);
    await sleep(500);
    check('preset themes update left page thumbnails and saved theme',
        presets.ok && presets.classicChanged && presets.topGunChanged
        && presets.classicStyle === 0 && presets.topGunStyle === 1
        && presets.topGunSpeed === 120 && presets.topGunCurve === 3
        && presets.topGunAccent === 0xfd80 && presets.active === 'topgun',
        JSON.stringify(presets));

    /* ------------------------------------------------------------ errors */
    const errors = cdp.events
        .filter((event) => event.method === 'Runtime.exceptionThrown'
            || (event.method === 'Log.entryAdded' && event.params.entry.level === 'error'))
        .map((event) => event.method === 'Runtime.exceptionThrown'
            ? event.params.exceptionDetails.text
            : event.params.entry.text);
    check('the page logged no errors', errors.length === 0, errors.join(' | '));

    if (failures > 0) fail(`${failures} check(s) failed`);
    console.log('ui: PASS - the joystick and the live module clock work in a real browser');
    cleanup();
    process.exit(0);
} catch (error) {
    fail(error.message);
}
