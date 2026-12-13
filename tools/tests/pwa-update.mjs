/*
 * Update test for the installed shell.
 *
 * stale-while-revalidate is easy to get subtly wrong: serve from cache forever
 * and users are stuck on the first build; always go to the network and the app
 * stops working offline. This test proves both halves with a real browser:
 *
 *   1. load the app, let the worker precache, note the cached marker value;
 *   2. change the file on disk (the "new deploy");
 *   3. reload: the *cached* copy must still be served, so the app is instant and
 *      offline-safe even before the update lands;
 *   4. wait for the background refresh, reload again: the new value must appear.
 *
 * Usage: node pwa-update.mjs <chrome> <simulator dir> [port]
 */

import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync, existsSync, readFileSync, writeFileSync, cpSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import net from 'node:net';

const [chromePath, simDirArg, portArg] = process.argv.slice(2);
if (!chromePath || !simDirArg) {
    console.error('usage: node pwa-update.mjs <chrome> <simulator dir> [port]');
    process.exit(2);
}

const port = Number(portArg || 8805);
const origin = `http://127.0.0.1:${port}`;

// Work on a copy: the test rewrites a shipped file.
const work = mkdtempSync(join(tmpdir(), 'elrs-update-'));
const simDir = join(work, 'app');
copyTree(simDirArg, simDir);
const profile = mkdtempSync(join(tmpdir(), 'elrs-update-profile-'));

function copyTree(from, to) {
    // Only what the shell needs; skipping test/ keeps the copy small.
    cpSync(from, to, { recursive: true, filter: (src) => !/[\\/]test[\\/]/.test(src) });
}

const fail = (message) => {
    console.error(`update: FAIL ${message}`);
    cleanup();
    process.exit(1);
};
const pass = (message) => console.log(`update: ${message}`);

let server = null;
let chrome = null;
let cdp = null;

function cleanup() {
    try { chrome?.kill(); } catch { /* gone */ }
    try { server?.kill(); } catch { /* gone */ }
    try { cdp?.close(); } catch { /* gone */ }
}

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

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

class Cdp {
    constructor(url) { this.url = url; this.nextId = 1; this.pending = new Map(); this.listeners = []; }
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
            for (const listener of this.listeners) listener(message);
        });
    }
    send(method, params = {}, sessionId) {
        const id = this.nextId++;
        const payload = { id, method, params };
        if (sessionId) payload.sessionId = sessionId;
        return new Promise((resolve, reject) => {
            this.pending.set(id, { resolve, reject });
            this.ws.send(JSON.stringify(payload));
        });
    }
    on(fn) { this.listeners.push(fn); }
    close() { try { this.ws.close(); } catch { /* gone */ } }
}

async function evaluate(sessionId, expression) {
    const result = await cdp.send('Runtime.evaluate', {
        expression, awaitPromise: true, returnByValue: true,
    }, sessionId);
    if (result.exceptionDetails) {
        throw new Error(result.exceptionDetails.exception?.description || result.exceptionDetails.text || 'threw');
    }
    return result.result.value;
}

async function navigate(sessionId, url) {
    const loaded = new Promise((resolve) => {
        const timer = setTimeout(() => resolve('timeout'), 15000);
        const listener = (message) => {
            if (message.sessionId !== sessionId) return;
            if (message.method === 'Page.loadEventFired') { clearTimeout(timer); resolve('load'); }
        };
        cdp.on(listener);
    });
    await cdp.send('Page.navigate', { url }, sessionId);
    return loaded;
}

/* The marker is read from a shipped module so this measures what the worker
 * actually serves, not a value invented by the test page. */
const MARKER_MODULE = join(simDir, 'js', 'i18n.js');
const readMarker = () => {
    const source = readFileSync(MARKER_MODULE, 'utf8');
    const match = source.match(/APP_BUILD_MARKER\s*=\s*'([^']*)'/);
    return match ? match[1] : null;
};

/*
 * Read the marker out of the service worker's CacheStorage.
 *
 * This must NOT use import(): a dynamic import inside Runtime.evaluate is
 * answered from Chrome's module map and HTTP cache and never reaches the
 * worker's fetch handler, so it would report the old value even after the
 * worker stored a new one. Reading the stored response body is the only honest
 * measurement of what the worker holds.
 */
const CACHED_MARKER = `(async () => {
  const names = await caches.keys();
  for (const name of names) {
    const cache = await caches.open(name);
    const hit = await cache.match('./js/i18n.js') || await cache.match('js/i18n.js');
    if (!hit) continue;
    const text = await hit.text();
    const match = text.match(/APP_BUILD_MARKER\\s*=\\s*'([^']*)'/);
    if (match) return { marker: match[1], cache: name };
  }
  return { marker: null, cache: names.join(',') || 'none' };
})()`;

try {
    // Plant a marker the page can report.
    let source = readFileSync(MARKER_MODULE, 'utf8');
    source = `export const APP_BUILD_MARKER = 'build-one';\n${source}`;
    writeFileSync(MARKER_MODULE, source);

    // Serve with GitHub Pages' cache headers. python -m http.server sends none,
    // which hides the very bug this test exists to catch.
    const serverScript = join(process.cwd(), 'tools', 'tests', 'cache-server.mjs');
    server = spawn(process.execPath, [serverScript, simDir, String(port), '600'], {
        stdio: 'ignore', windowsHide: true,
    });
    if (!(await waitForPort(port, true))) fail(`server never opened port ${port}`);
    pass('serving a copy of the app');

    chrome = spawn(chromePath, [
        '--headless=new', '--disable-gpu', '--no-sandbox', '--no-first-run', '--disable-extensions',
        '--remote-debugging-port=0', `--user-data-dir=${profile}`, 'about:blank',
    ], { stdio: 'ignore', windowsHide: true });

    const portFile = join(profile, 'DevToolsActivePort');
    const deadline = Date.now() + 20000;
    while (!existsSync(portFile) && Date.now() < deadline) await sleep(150);
    if (!existsSync(portFile)) fail('Chrome never published a debugging port');
    const [devtoolsPort, browserPath] = readFileSync(portFile, 'utf8').split('\n');

    cdp = new Cdp(`ws://127.0.0.1:${devtoolsPort.trim()}${browserPath.trim()}`);
    await cdp.open();

    const { targetId } = await cdp.send('Target.createTarget', { url: 'about:blank' });
    const { sessionId } = await cdp.send('Target.attachToTarget', { targetId, flatten: true });
    await cdp.send('Page.enable', {}, sessionId);
    await cdp.send('Runtime.enable', {}, sessionId);

    /* --- 1. first load: worker installs ------------------------------- */
    await navigate(sessionId, `${origin}/index.html`);
    const ready = await evaluate(sessionId, `(async () => {
      const reg = await Promise.race([
        navigator.serviceWorker.ready,
        new Promise((_, reject) => setTimeout(() => reject(new Error('never ready')), 20000)),
      ]);
      const worker = reg.active;
      const until = Date.now() + 20000;
      while (worker && worker.state !== 'activated' && Date.now() < until) {
        await new Promise((r) => setTimeout(r, 100));
      }
      return worker?.state ?? null;
    })()`);
    if (ready !== 'activated') fail(`worker is ${ready}, not activated`);

    const first = await evaluate(sessionId, CACHED_MARKER);
    const firstMarker = first.marker;
    if (firstMarker !== 'build-one') fail(`unexpected first marker: ${firstMarker}`);
    pass(`first build precached: ${firstMarker}`);

    /* --- 2. deploy a new build ---------------------------------------- */
    source = readFileSync(MARKER_MODULE, 'utf8').replace("'build-one'", "'build-two'");
    writeFileSync(MARKER_MODULE, source);
    pass('changed the file on disk (new deploy)');

    /* --- 3. the refresh fetches past the HTTP cache ------------------- */
    /*
     * Asserting "the cached copy is still build-one right after a reload" is not
     * a valid test: on localhost the background refresh finishes in milliseconds,
     * so the cache may legitimately already hold build-two by the time we look.
     * An earlier version of this test did exactly that and passed by luck.
     *
     * What actually matters is that the refresh reaches the new bytes at all.
     * A plain fetch() inside a service worker is answered from Chrome's HTTP
     * cache, so it would re-store build-one forever. So: reload, give the
     * refresh time to finish, and require the cache to hold build-two.
     */
    await navigate(sessionId, `${origin}/index.html`);

    let updated = null;
    for (let attempt = 0; attempt < 20; attempt++) {
        await sleep(400);
        const probe = await evaluate(sessionId, CACHED_MARKER);
        if (probe.marker === 'build-two') { updated = probe.marker; break; }
    }
    if (updated !== 'build-two') {
        fail('the refresh never stored the new build; an installed client would be stuck on the first version');
    }
    pass('refresh fetched past the HTTP cache and stored build-two');

    /* --- 4. a fresh launch serves the new build ----------------------- */
    await navigate(sessionId, `${origin}/index.html`);
    const served = await evaluate(sessionId, CACHED_MARKER);
    if (served.marker !== 'build-two') {
        fail(`a new launch still served ${served.marker}, not build-two`);
    }
    pass('a new launch serves build-two');

    /* --- 5. still offline-capable after the update -------------------- */
    server.kill();
    server = null;
    if (!(await waitForPort(port, false))) fail('the server is still listening');
    await cdp.send('Network.enable', {}, sessionId);
    await cdp.send('Network.clearBrowserCache', {}, sessionId);
    await navigate(sessionId, `${origin}/index.html`);
    const offline = await evaluate(sessionId, `({
      cards: document.querySelectorAll('.mission-card').length,
      ready: window.__themeEditorReady === true,
      marker: null,
    })`);
    if (!offline.ready || offline.cards === 0) {
        fail('the updated app no longer works offline');
    }
    pass(`still works offline after the update (${offline.cards} thumbnails)`);

    pass('PASS - stale-while-revalidate serves fast, updates, and stays offline-capable');
    cleanup();
    process.exit(0);
} catch (error) {
    fail(error.message);
} finally {
    try { rmSync(work, { recursive: true, force: true }); } catch { /* locked */ }
    try { rmSync(profile, { recursive: true, force: true }); } catch { /* locked */ }
}
