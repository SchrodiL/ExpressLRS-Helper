/*
 * Browser-level test for flash.html (the firmware web flasher), driven over
 * Chrome DevTools Protocol. No board is needed:
 *   - a staged copy of tools/simulator gets a synthetic firmware manifest and
 *     four small image files (sizes and SHA-256 computed here), so the same
 *     pages and service worker the deploy publishes are exercised;
 *   - the page must load and validate the manifest, list the four parts and
 *     enable Install firmware;
 *   - clicking Install with a stub serial port that rejects must reach the
 *     serial stage (parts fetched and SHA-256 verified) and show the error
 *     without leaving the button stuck;
 *   - switching language must retranslate the page and restore the button;
 *   - the service worker must precache flash.html and the firmware payload;
 *   - deploying a new firmware build without changing sw.js must reach the
 *     installed worker immediately (firmware is network-first, past max-age),
 *     and the new images must still verify;
 *   - after the server is stopped, reloading flash.html and clicking Install
 *     again must still get past fetch+verify to the stub serial stage;
 *   - a staging folder without firmware/manifest.json must show the unavailable
 *     state and keep the button disabled;
 *   - a broken firmware payload (missing image) must not block installing the
 *     offline shell.
 *
 * Usage: node flasher-live.mjs <chrome> <simulator dir> [port]
 */

import { spawn } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { tmpdir } from 'node:os';
import { join, dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import net from 'node:net';

const [chromePath, simDir, portArg] = process.argv.slice(2);
if (!chromePath || !simDir) {
    console.error('usage: node flasher-live.mjs <chrome> <simulator dir> [port]');
    process.exit(2);
}

const port = Number(portArg || 8895);
const port2 = port + 1;
const port3 = port + 2;
const simRoot = resolve(simDir);
const here = dirname(fileURLToPath(import.meta.url));
const serverScript = join(here, 'cache-server.mjs');
const work = mkdtempSync(join(tmpdir(), 'elrs-flasher-live-'));
const profile = mkdtempSync(join(tmpdir(), 'elrs-flasher-profile-'));

const servers = [];
let chrome = null;
let cdp = null;
let failures = 0;

const sleep = (ms) => new Promise((resolveObj) => setTimeout(resolveObj, ms));

function cleanup() {
    try { cdp?.close(); } catch { /* already gone */ }
    if (chrome && !chrome.killed) { try { chrome.kill(); } catch { /* already dead */ } }
    for (const server of servers) {
        if (server && !server.killed) { try { server.kill(); } catch { /* already dead */ } }
    }
    try { rmSync(work, { recursive: true, force: true }); } catch { /* locked */ }
    try { rmSync(profile, { recursive: true, force: true }); } catch { /* locked */ }
}

function fail(message) {
    console.error(`flasher: FAIL ${message}`);
    cleanup();
    process.exit(1);
}

function check(name, ok, detail) {
    if (!ok) failures++;
    console.log(`flasher: ${ok ? 'PASS' : 'FAIL'} ${name}${detail === undefined ? '' : ` (${detail})`}`);
}

function portOpen(p) {
    return new Promise((resolveObj) => {
        const socket = net.connect({ host: '127.0.0.1', port: p });
        socket.setTimeout(800);
        socket.on('connect', () => { socket.destroy(); resolveObj(true); });
        socket.on('timeout', () => { socket.destroy(); resolveObj(false); });
        socket.on('error', () => resolveObj(false));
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

class Cdp {
    constructor(url) {
        this.url = url;
        this.nextId = 1;
        this.pending = new Map();
        this.events = [];
    }

    async open() {
        this.ws = new WebSocket(this.url);
        await new Promise((resolveObj, reject) => {
            this.ws.addEventListener('open', resolveObj, { once: true });
            this.ws.addEventListener('error', () => reject(new Error('devtools socket failed')), { once: true });
        });
        this.ws.addEventListener('message', (event) => {
            const message = JSON.parse(event.data);
            if (message.id && this.pending.has(message.id)) {
                const { resolve: res, reject } = this.pending.get(message.id);
                this.pending.delete(message.id);
                if (message.error) reject(new Error(message.error.message));
                else res(message.result);
                return;
            }
            if (message.method) this.events.push(message);
        });
    }

    send(method, params = {}) {
        const id = this.nextId++;
        return new Promise((resolveObj, reject) => {
            this.pending.set(id, { resolve: resolveObj, reject });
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
        timeout: 15000,
    });
    if (result.exceptionDetails) {
        throw new Error(result.exceptionDetails.exception?.description
            || result.exceptionDetails.text || 'evaluation threw');
    }
    return result.result.value;
}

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

function sha256(bytes) {
    return createHash('sha256').update(bytes).digest('hex');
}

function writeFirmwarePayload(folder, { version, seed }) {
    const fwDir = join(folder, 'firmware');
    rmSync(fwDir, { recursive: true, force: true });
    mkdirSync(fwDir, { recursive: true });
    const defs = [
        ['bootloader.bin', 0x0, 512],
        ['partition-table.bin', 0x8000, 256],
        ['ota_data_initial.bin', 0xf000, 128],
        ['elrshelper.bin', 0x20000, 2048],
    ];
    const parts = [];
    defs.forEach(([path, offset, size], idx) => {
        const bytes = Buffer.alloc(size);
        for (let i = 0; i < size; i++) bytes[i] = (i * 31 + idx * 7 + seed) & 0xff;
        writeFileSync(join(fwDir, path), bytes);
        parts.push({ path, offset, size, sha256: sha256(bytes) });
    });
    writeFileSync(join(fwDir, 'manifest.json'), JSON.stringify({
        name: 'ELRS Helper',
        version,
        built: '2026-12-22',
        chip: 'ESP32-C3',
        flash: { mode: 'dio', freq: '80m', size: '4MB' },
        parts,
    }, null, 2) + '\n');
}

function makeStage(folder, withFirmware) {
    cpSync(simRoot, folder, { recursive: true });
    rmSync(join(folder, 'firmware'), { recursive: true, force: true });
    rmSync(join(folder, 'test'), { recursive: true, force: true });
    if (!withFirmware) return;
    writeFirmwarePayload(folder, { version: 'test-1234', seed: 3 });
}

async function openTab(url) {
    const deadline = Date.now() + 20000;
    while (Date.now() < deadline) {
        const response = await fetch(`http://127.0.0.1:${globalThis.devtoolsPort}/json/new?${encodeURIComponent(url)}`, { method: 'PUT' });
        if (response.ok) return response.json();
        await sleep(200);
    }
    fail('could not open a browser tab');
}

try {
    const stage = join(work, 'app');
    makeStage(stage, true);
    const stageNoFw = join(work, 'app-nofw');
    makeStage(stageNoFw, false);
    const stageBrokenFw = join(work, 'app-broken-fw');
    makeStage(stageBrokenFw, true);
    rmSync(join(stageBrokenFw, 'firmware', 'elrshelper.bin'), { force: true });

    if (!readFileSync(join(stage, 'index.html'), 'utf8').includes('href="flash.html"')) {
        fail('index.html does not link to flash.html');
    }

    const server = spawn(process.execPath, [serverScript, stage, String(port), '600'], {
        stdio: 'ignore', windowsHide: true,
    });
    servers.push(server);
    if (!(await waitForPort(port, true))) fail(`test server never opened port ${port}`);

    const server2 = spawn(process.execPath, [serverScript, stageNoFw, String(port2), '600'], {
        stdio: 'ignore', windowsHide: true,
    });
    servers.push(server2);
    if (!(await waitForPort(port2, true))) fail(`second test server never opened port ${port2}`);

    const server3 = spawn(process.execPath, [serverScript, stageBrokenFw, String(port3), '600'], {
        stdio: 'ignore', windowsHide: true,
    });
    servers.push(server3);
    if (!(await waitForPort(port3, true))) fail(`third test server never opened port ${port3}`);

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
    globalThis.devtoolsPort = readFileSync(portFile, 'utf8').split('\n')[0];

    const origin = `http://127.0.0.1:${port}`;
    const appUrl = `${origin}/flash.html`;
    const target = await openTab(appUrl);
    cdp = new Cdp(target.webSocketDebuggerUrl);
    await cdp.open();
    await cdp.send('Runtime.enable');
    await cdp.send('Page.enable');
    await cdp.send('Log.enable');

    await waitFor('the flasher page', () => evaluate('window.__flasherReady === true'));
    await waitFor('the staged firmware manifest', () => evaluate(`document.body.dataset.firmware === 'ready'`));
    await evaluate(`document.querySelector('.lang-btn[data-lang="en"]').click()`);

    const info = await evaluate(`(() => ({
        title: document.title,
        lang: document.documentElement.lang,
        status: document.getElementById('fwStatus').textContent,
        version: document.getElementById('fwVersion').textContent,
        chip: document.getElementById('fwChip').textContent,
        flash: document.getElementById('fwFlash').textContent,
        rows: [...document.querySelectorAll('#fwPartsBody tr')].map((tr) => [...tr.cells].map((td) => td.textContent)),
        factsHidden: document.getElementById('fwFacts').hidden,
        partsHidden: document.getElementById('fwParts').hidden,
        btnDisabled: document.getElementById('flashFirmwareBtn').disabled,
        back: document.querySelector('.topbar-nav a')?.getAttribute('href'),
    }))()`);
    check('the flasher shows the staged manifest and enables Install firmware',
        info.title === 'Firmware flasher' && info.lang === 'en'
        && info.status.includes('test-1234')
        && info.version === 'test-1234 (2026-12-22)'
        && info.chip === 'ESP32-C3'
        && info.flash === '4MB · dio · 80m'
        && !info.factsHidden && !info.partsHidden && info.btnDisabled === false
        && info.back === './'
        && JSON.stringify(info.rows) === JSON.stringify([
            ['bootloader.bin', '0x0', '512 B'],
            ['partition-table.bin', '0x8000', '256 B'],
            ['ota_data_initial.bin', '0xf000', '128 B'],
            ['elrshelper.bin', '0x20000', '2.0 KB'],
        ]),
        JSON.stringify(info));

    // Stub WebSerial so clicking Install reaches the serial stage and fails
    // there: this proves the part files were fetched and SHA-256 verified.
    const clickWithStubSerial = async (message) => {
        await evaluate(`(() => {
            Object.defineProperty(navigator, 'serial', {
                configurable: true,
                value: { requestPort: async () => { throw new Error(${JSON.stringify(message)}); } },
            });
            document.getElementById('flashFirmwareBtn').click();
            return true;
        })()`);
    };
    await clickWithStubSerial('stub cancel');
    await waitFor('the serial-stage error', () => evaluate(`
        document.getElementById('fwStatus').textContent.includes('Could not install the firmware.')
        && document.getElementById('fwStatus').textContent.includes('stub cancel')
    `));
    const afterError = await evaluate(`(() => ({
        btnDisabled: document.getElementById('flashFirmwareBtn').disabled,
        btnText: document.getElementById('flashFirmwareBtn').textContent,
        log: document.getElementById('flashLog').textContent,
        logHidden: document.getElementById('flashLog').hidden,
        statusClass: document.getElementById('fwStatus').className,
    }))()`);
    check('Install reaches WebSerial after verifying the images and reports errors cleanly',
        afterError.btnDisabled === false && afterError.btnText === 'Install firmware'
        && afterError.log.includes('parts verified (SHA-256)')
        && afterError.log.includes('stub cancel') && !afterError.logHidden
        && /error-text/.test(afterError.statusClass),
        JSON.stringify({ ...afterError, log: afterError.log.slice(0, 120) }));

    const langSwap = await evaluate(`(() => {
        document.querySelector('.lang-btn[data-lang="zh"]').click();
        const zh = { lang: document.documentElement.lang, title: document.title,
            btn: document.getElementById('flashFirmwareBtn').textContent };
        document.querySelector('.lang-btn[data-lang="en"]').click();
        const en = { lang: document.documentElement.lang, title: document.title,
            btn: document.getElementById('flashFirmwareBtn').textContent };
        return { zh, en };
    })()`);
    check('switching language retranslates the flasher and restores the button label',
        langSwap.zh.lang === 'zh' && langSwap.zh.title !== 'Firmware flasher'
        && langSwap.zh.btn !== 'Install firmware'
        && langSwap.en.lang === 'en' && langSwap.en.title === 'Firmware flasher'
        && langSwap.en.btn === 'Install firmware',
        JSON.stringify(langSwap));

    // Service worker caches the shell plus the firmware payload from manifest.
    const cached = await waitFor('the service worker cache', () => evaluate(`(async () => {
        if (!('serviceWorker' in navigator)) return null;
        const reg = await navigator.serviceWorker.ready;
        if (!reg.active) return null;
        const names = await caches.keys();
        const name = names.find((n) => n.startsWith('elrs-theme-'));
        if (!name) return null;
        const cache = await caches.open(name);
        const paths = (await cache.keys()).map((r) => new URL(r.url).pathname);
        const need = ['flash.html', 'js/flasher.js', 'js/firmware.js',
            'firmware/manifest.json', 'firmware/bootloader.bin', 'firmware/elrshelper.bin'];
        return need.every((p) => paths.some((path) => path.endsWith('/' + p)))
            ? { name, count: paths.length } : null;
    })()`));
    check('the worker precaches flash.html and every firmware part',
        !!cached && cached.count >= 38, JSON.stringify(cached));

    // Deploy a new firmware build without changing sw.js while the tab stays
    // open. Clicking Install must refresh the manifest before fetching images,
    // so a stale in-memory manifest cannot be paired with new bytes.
    writeFirmwarePayload(stage, { version: 'test-5678', seed: 91 });
    await clickWithStubSerial('stale tab stub cancel');
    await waitFor('the stale tab to refresh the manifest', () => evaluate(`
        document.getElementById('fwStatus').textContent.includes('stale tab stub cancel')
    `));
    const staleTabLog = await evaluate(`document.getElementById('flashLog').textContent`);
    check('an open tab refreshes the manifest before flashing a new deployment',
        staleTabLog.includes('firmware test-5678:') && staleTabLog.includes('parts verified (SHA-256)'),
        staleTabLog.slice(0, 160));

    // Deploy another build and reload, but do NOT click Install while online.
    // The installed worker must serve the fresh manifest on the very next load
    // (firmware requests are network-first and must bypass the max-age=600
    // HTTP cache). It must also refresh every image named by that manifest, or
    // the offline attempt below would pair the new manifest with stale images.
    writeFirmwarePayload(stage, { version: 'test-9012', seed: 155 });
    await evaluate(`(() => { window.__flasherReady = false; location.href = ${JSON.stringify(appUrl)}; return true; })()`);
    await waitFor('the deployed firmware manifest after reload', () => evaluate(
        `window.__flasherReady === true && document.body.dataset.firmware === 'ready'`
        + ` && document.getElementById('fwVersion').textContent.includes('test-9012')`,
    ));
    const reloadedVersion = await evaluate(`document.getElementById('fwVersion').textContent`);
    check('a new firmware deploy reaches an installed worker immediately',
        reloadedVersion.includes('test-9012'), reloadedVersion);

    // Cut the network and reload: the cached flasher must still load, and a
    // click with the stub serial port must get past fetch + SHA verify again
    // using the images the worker refreshed when it saw the new manifest.
    server.kill();
    if (!(await waitForPort(port, false))) fail('test server did not stop');
    await evaluate(`(() => { window.__flasherReady = false; location.href = ${JSON.stringify(appUrl)}; return true; })()`);
    await waitFor('the flasher offline', () => evaluate(
        `window.__flasherReady === true && document.body.dataset.firmware === 'ready'`
        + ` && document.getElementById('fwVersion').textContent.includes('test-9012')`,
    ));
    await clickWithStubSerial('offline stub cancel');
    await waitFor('the offline serial-stage error', () => evaluate(`
        document.getElementById('fwStatus').textContent.includes('offline stub cancel')
    `));
    const offlineLog = await evaluate(`document.getElementById('flashLog').textContent`);
    check('the offline flasher loads the cached images and verifies them before WebSerial',
        offlineLog.includes('firmware test-9012:') && offlineLog.includes('parts verified (SHA-256)')
        && offlineLog.includes('offline stub cancel'),
        offlineLog.slice(0, 160));

    // A staging folder without firmware/manifest.json must show the missing
    // state and keep Install disabled.
    const noFwTarget = await openTab(`http://127.0.0.1:${port2}/flash.html`);
    const cdp2 = new Cdp(noFwTarget.webSocketDebuggerUrl);
    await cdp2.open();
    await cdp2.send('Runtime.enable');
    await cdp2.send('Log.enable');
    const eval2 = async (expression) => {
        const result = await cdp2.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
        if (result.exceptionDetails) throw new Error('eval2 failed');
        return result.result.value;
    };
    const noFwDeadline = Date.now() + 20000;
    let noFw = null;
    while (Date.now() < noFwDeadline) {
        const value = await eval2(`(() => {
            if (window.__flasherReady !== true) return null;
            return {
                state: document.body.dataset.firmware,
                btnDisabled: document.getElementById('flashFirmwareBtn').disabled,
                factsHidden: document.getElementById('fwFacts').hidden,
                status: document.getElementById('fwStatus').textContent,
            };
        })()`);
        if (value) { noFw = value; break; }
        await sleep(150);
    }
    cdp2.close();
    check('a site without a staged firmware image explains it and disables Install',
        !!noFw && noFw.state === 'missing' && noFw.btnDisabled === true && noFw.factsHidden === true
        && (noFw.status.includes('No firmware image') || noFw.status.includes('固件')),
        JSON.stringify(noFw));

    // A manifest that references a missing image must not abort the editor's
    // service worker install; firmware precaching is best-effort.
    const brokenTarget = await openTab(`http://127.0.0.1:${port3}/flash.html`);
    const cdp3 = new Cdp(brokenTarget.webSocketDebuggerUrl);
    await cdp3.open();
    await cdp3.send('Runtime.enable');
    const eval3 = async (expression) => {
        const result = await cdp3.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
        if (result.exceptionDetails) throw new Error('eval3 failed');
        return result.result.value;
    };
    const brokenDeadline = Date.now() + 20000;
    let broken = null;
    while (Date.now() < brokenDeadline) {
        const value = await eval3(`(async () => {
            if (!('serviceWorker' in navigator)) return null;
            const reg = await navigator.serviceWorker.ready;
            if (!reg.active) return null;
            const names = await caches.keys();
            const name = names.find((n) => n.startsWith('elrs-theme-'));
            if (!name) return null;
            const cache = await caches.open(name);
            const paths = (await cache.keys()).map((r) => new URL(r.url).pathname);
            return {
                active: reg.active.state,
                shell: paths.some((p) => p.endsWith('/flash.html')),
                firmware: paths.some((p) => p.includes('/firmware/')),
            };
        })()`);
        if (value && value.active === 'activated' && value.shell) { broken = value; break; }
        await sleep(150);
    }
    cdp3.close();
    check('a broken firmware payload does not block the offline shell install',
        !!broken && broken.shell === true && broken.firmware === false,
        JSON.stringify(broken));

    await sleep(300);
    const errors = cdp.events
        .filter((event) => event.method === 'Runtime.exceptionThrown'
            || (event.method === 'Log.entryAdded' && event.params.entry.level === 'error'))
        .map((event) => event.method === 'Runtime.exceptionThrown'
            ? event.params.exceptionDetails.text
            : event.params.entry.text);
    check('the flasher pages logged no errors', errors.length === 0, errors.join(' | '));

    if (failures > 0) fail(`${failures} check(s) failed`);
    console.log('flasher: PASS - the firmware flasher page works online and offline with a staged image');
    cleanup();
    process.exit(0);
} catch (error) {
    fail(error.stack || error.message);
}
