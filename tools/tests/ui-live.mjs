/*
 * Browser-level test for the virtual five-way buttons and the live module
 * clock, driven over the Chrome DevTools Protocol.
 *
 * What this has to prove, and why each check cannot pass vacuously:
 *   - the preview advances with no input at all, so the module animates the way
 *     the real one does (compare canvas hashes over time);
 *   - the control is five visible buttons, with no joystick or drag surface;
 *   - clicking each direction button reaches the firmware (Right/Left cycle
 *     pages, Up/Down open and close Profile), not just the CSS;
 *   - dragging empty space does not move the selection;
 *   - the keyboard still drives the same five-way;
 *   - the focused button paints its focus ring;
 *   - the page logs no errors.
 *
 * The wasm tests already prove the firmware's debounce, auto-repeat and
 * long-press timings. This file owns the browser half: button clicks and
 * the requestAnimationFrame clock.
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
    await waitFor('firmware-rendered page thumbnails',
        () => evaluate(`document.body.dataset.thumbnails === 'firmware'`), 60000);
    const thumbMatch = await evaluate(`(async () => {
        const hashCanvas = (c) => {
            const d = c.getContext('2d').getImageData(0, 0, 240, 135).data;
            let h = 2166136261;
            for (let i = 0; i < d.length; i += 4) {
                h ^= d[i] | (d[i + 1] << 8) | (d[i + 2] << 16);
                h = Math.imul(h, 16777619);
            }
            return h >>> 0;
        };
        const cards = [...document.querySelectorAll('.mission-card')];
        const thumb = document.querySelector('.mission-card[data-scene="device"] canvas');
        const main = document.getElementById('preview');
        const a = thumb?.getContext('2d').getImageData(0, 0, 240, 135).data;
        const b = main.getContext('2d').getImageData(0, 0, 240, 135).data;
        if (!a || !b) return { ok: false, state: document.body.dataset.thumbnails };
        let same = 0;
        for (let i = 0; i < a.length; i += 4) {
            if (a[i] === b[i] && a[i + 1] === b[i + 1] && a[i + 2] === b[i + 2]) same++;
        }
        const matches = {};
        for (const card of cards) {
            const scene = card.dataset.scene;
            const img = new Image();
            img.src = new URL('previews/' + scene + '.png', document.baseURI).href;
            try { await img.decode(); } catch { matches[scene] = -1; continue; }
            const tmp = document.createElement('canvas');
            tmp.width = 240; tmp.height = 135;
            tmp.getContext('2d').drawImage(img, 0, 0);
            const expected = tmp.getContext('2d').getImageData(0, 0, 240, 135).data;
            const got = card.querySelector('canvas').getContext('2d').getImageData(0, 0, 240, 135).data;
            let eq = 0;
            for (let i = 0; i < expected.length; i += 4) {
                if (expected[i] === got[i] && expected[i + 1] === got[i + 1]
                    && expected[i + 2] === got[i + 2]) eq++;
            }
            matches[scene] = eq / (240 * 135);
        }
        const unique = new Set(cards.map((card) => hashCanvas(card.querySelector('canvas')))).size;
        return {
            ok: true,
            state: document.body.dataset.thumbnails,
            cards: cards.length,
            same: same / (240 * 135),
            unique,
            pngMin: Math.min(...Object.values(matches)),
            matches,
        };
    })()`);
    check('page thumbnails are clean firmware captures matching their pages and the preview',
        thumbMatch.ok && thumbMatch.state === 'firmware' && thumbMatch.cards === 7
        && thumbMatch.same >= 0.8 && thumbMatch.unique === 7
        && thumbMatch.pngMin >= 0.99,
        JSON.stringify(thumbMatch));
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

    /* ----------------------------------------------------- five-way buttons */
    const fivewayInfo = await evaluate(`(() => {
        const fiveway = document.getElementById('fiveway');
        const rect = fiveway.getBoundingClientRect();
        const buttons = [...fiveway.querySelectorAll('button.dpad')];
        return {
            x: rect.left, y: rect.top, w: rect.width, h: rect.height,
            keys: buttons.map((b) => b.dataset.key),
            labels: buttons.map((b) => b.textContent.trim()),
            lang: document.documentElement.lang,
            sizes: buttons.map((b) => {
                const r = b.getBoundingClientRect();
                return [Math.round(r.width), Math.round(r.height)];
            }),
            visible: buttons.every((b) => {
                const r = b.getBoundingClientRect();
                const style = getComputedStyle(b);
                return r.width > 0 && r.height > 0
                    && style.visibility !== 'hidden' && style.display !== 'none';
            }),
            hasJoystick: !!document.getElementById('joystick'),
            hasKnob: document.querySelector('.joystick-knob, .joystick-base') !== null,
            role: fiveway.getAttribute('role'),
            radii: buttons.map((b) => parseFloat(getComputedStyle(b).borderTopLeftRadius)),
            bezelShadow: getComputedStyle(document.querySelector('.device-bezel')).boxShadow,
        };
    })()`);
    const labelSets = [
        ['上', '左', '确认', '右', '下'],
        ['Up', 'Left', 'Select', 'Right', 'Down'],
    ];
    check('the five-way control is five visible, labelled buttons, not a joystick',
        fivewayInfo.role === 'group' && fivewayInfo.visible
        && !fivewayInfo.hasJoystick && !fivewayInfo.hasKnob
        && JSON.stringify(fivewayInfo.keys) === JSON.stringify(['up', 'left', 'center', 'right', 'down'])
        && labelSets.some((set) => JSON.stringify(set) === JSON.stringify(fivewayInfo.labels))
        && fivewayInfo.sizes.every(([w, h]) => w >= 40 && h >= 40)
        && fivewayInfo.radii.every((r) => r >= 8),
        JSON.stringify(fivewayInfo));

    // The bezel used to cast a large black shadow over the top of the Up
    // button. Sample inside that button away from the glyph: the background
    // must be flat from top to bottom.
    const upRect = await evaluate(`(() => {
        const r = document.querySelector('#fiveway .dpad-up').getBoundingClientRect();
        return { x: r.left, y: r.top, w: r.width, h: r.height };
    })()`);
    const upShot = await cdp.send('Page.captureScreenshot', {
        format: 'png',
        clip: { x: upRect.x, y: upRect.y, width: upRect.w, height: upRect.h, scale: 1 },
    });
    const upSamples = await evaluate(`(async () => {
        const image = new Image();
        image.src = 'data:image/png;base64,${upShot.data}';
        await image.decode();
        const canvas = document.createElement('canvas');
        canvas.width = image.width;
        canvas.height = image.height;
        const context = canvas.getContext('2d');
        context.drawImage(image, 0, 0);
        const sample = (x, y) => [...context.getImageData(x, y, 1, 1).data].slice(0, 3);
        const x = 12;
        return {
            top: sample(x, 3),
            mid: sample(x, Math.floor(image.height / 2)),
            bottom: sample(x, image.height - 4),
            shadow: getComputedStyle(document.querySelector('.device-bezel')).boxShadow,
        };
    })()`);
    const upFlat = Math.max(
        ...upSamples.top.map((v, i) => Math.abs(v - upSamples.mid[i])),
        ...upSamples.bottom.map((v, i) => Math.abs(v - upSamples.mid[i])),
    ) <= 2;
    check('the Up button has a flat background with no bezel shadow gradient',
        upFlat && !/22px/.test(upSamples.shadow),
        JSON.stringify(upSamples));

    const buttonCenter = (key) => evaluate(`(() => {
        const r = document.querySelector('#fiveway .dpad[data-key="${key}"]').getBoundingClientRect();
        return { x: r.left + r.width / 2, y: r.top + r.height / 2 };
    })()`);
    const clickButton = async (key) => {
        const p = await buttonCenter(key);
        await mouse('mousePressed', p.x, p.y, 1);
        await mouse('mouseReleased', p.x, p.y, 0);
        await sleep(500);
    };
    const activeCard = () => evaluate(
        `document.querySelector('.mission-card.active')?.dataset.scene ?? null`);

    await clickButton('right');
    const afterRightClick = await activeCard();
    check('clicking the Right button moves to a quick page',
        /^quick\d+$/.test(afterRightClick ?? ''), `active card: ${afterRightClick}`);
    await pressKey('Enter', 'Enter', 13);
    await sleep(500);
    check('Enter after a pointer click acts as Select, not the clicked button',
        (await activeCard()) === afterRightClick,
        `active card: ${await activeCard()}`);
    await clickButton('center');
    check('clicking the Select button operates on the quick page',
        (await activeCard()) === afterRightClick);
    await clickButton('left');
    check('clicking the Left button returns to the device page',
        (await activeCard()) === 'device');

    await clickButton('up');
    const afterUpClick = await activeCard();
    check('clicking the Up button reaches the firmware (Profile page)',
        afterUpClick === null, `active card: ${afterUpClick}`);
    await clickButton('down');
    check('clicking the Down button returns to the device page',
        (await activeCard()) === 'device');

    // The empty corner of the 3x3 grid is just background now: dragging from
    // there must not behave like a joystick.
    const gapX = fivewayInfo.x + 10;
    const gapY = fivewayInfo.y + 10;
    await mouse('mousePressed', gapX, gapY, 1);
    await mouse('mouseMoved', gapX + fivewayInfo.w / 2, gapY + fivewayInfo.h / 2, 1);
    await mouse('mouseReleased', gapX + fivewayInfo.w / 2, gapY + fivewayInfo.h / 2, 0);
    await sleep(300);
    check('dragging empty space does not move the selection',
        (await activeCard()) === 'device');

    /* --------------------------------------------- keyboard focus ring */
    const ring = await evaluate(`(() => {
        const r = document.querySelector('#fiveway .dpad-center').getBoundingClientRect();
        return {
            x: Math.round(r.left - 8),
            y: Math.round(r.top - 8),
            width: Math.round(r.width + 16),
            height: Math.round(r.height + 16),
            scale: 1,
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
        const button = document.querySelector('#fiveway .dpad-center');
        button.focus();
        return {
            focused: document.activeElement === button,
            visible: button.matches(':focus-visible'),
        };
    })()`);
    await sleep(250);
    const ringAfter = await accentPixels();
    check('the focused Select button paints its focus ring',
        focusState.focused && focusState.visible && ringAfter > ringBefore + 150,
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
        const pendingState = document.body.dataset.thumbnails;
        const afterClassic = canvases().map(hashCanvas).join(',');
        const docClassic = JSON.parse(localStorage.getItem('elrs-helper-theme-v1') || '{}');
        topGunBtn.click();
        const afterTopGun = canvases().map(hashCanvas).join(',');
        const docTopGun = JSON.parse(localStorage.getItem('elrs-helper-theme-v1') || '{}');
        return {
            ok: true,
            classicChanged: before !== afterClassic,
            topGunChanged: afterClassic !== afterTopGun,
            pendingState,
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
        && presets.pendingState === 'pending'
        && presets.classicStyle === 0 && presets.topGunStyle === 1
        && presets.topGunSpeed === 120 && presets.topGunCurve === 3
        && presets.topGunAccent === 0xfd80 && presets.active === 'topgun',
        JSON.stringify(presets));
    await waitFor('firmware-rendered thumbnails after the theme change',
        () => evaluate(`document.body.dataset.thumbnails === 'firmware'`), 60000);
    const recaptured = await evaluate(`(() => {
        const cards = [...document.querySelectorAll('.mission-card')];
        const hashCanvas = (c) => {
            const d = c.getContext('2d').getImageData(0, 0, 240, 135).data;
            let h = 2166136261;
            for (let i = 0; i < d.length; i += 4) {
                h ^= d[i] | (d[i + 1] << 8) | (d[i + 2] << 16);
                h = Math.imul(h, 16777619);
            }
            return h >>> 0;
        };
        const thumb = document.querySelector('.mission-card[data-scene="device"] canvas');
        const main = document.getElementById('preview');
        const a = thumb?.getContext('2d').getImageData(0, 0, 240, 135).data;
        const b = main.getContext('2d').getImageData(0, 0, 240, 135).data;
        if (!a || !b) return { ok: false, state: document.body.dataset.thumbnails };
        let same = 0;
        for (let i = 0; i < a.length; i += 4) {
            if (a[i] === b[i] && a[i + 1] === b[i + 1] && a[i + 2] === b[i + 2]) same++;
        }
        return {
            ok: true,
            state: document.body.dataset.thumbnails,
            cards: cards.length,
            unique: new Set(cards.map((card) => hashCanvas(card.querySelector('canvas')))).size,
            same: same / (240 * 135),
        };
    })()`);
    check('theme changes are re-captured from the firmware and still match the preview',
        recaptured.ok && recaptured.state === 'firmware' && recaptured.cards === 7
        && recaptured.unique === 7 && recaptured.same >= 0.8,
        JSON.stringify(recaptured));

    /* ------------------------------------------------------------ errors */
    const errors = cdp.events
        .filter((event) => event.method === 'Runtime.exceptionThrown'
            || (event.method === 'Log.entryAdded' && event.params.entry.level === 'error'))
        .map((event) => event.method === 'Runtime.exceptionThrown'
            ? event.params.exceptionDetails.text
            : event.params.entry.text);
    check('the page logged no errors', errors.length === 0, errors.join(' | '));

    if (failures > 0) fail(`${failures} check(s) failed`);
    console.log('ui: PASS - the five-way buttons and the live module clock work in a real browser');
    cleanup();
    process.exit(0);
} catch (error) {
    fail(error.message);
}
