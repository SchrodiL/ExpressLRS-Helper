/*
 * Offline installability test, driven over the Chrome DevTools Protocol.
 *
 * The claim under test is "the installed editor works with no network". A DOM
 * dump cannot prove that: it can load from Chrome's ordinary HTTP cache, and a
 * failed navigation yields an empty document that naive assertions pass on.
 *
 * So this test asks the browser directly:
 *   1. load the page, wait for `navigator.serviceWorker.ready`, assert the
 *      worker is activated;
 *   2. read `caches.keys()` and count the precached entries, asserting every
 *      shell file is really in the cache;
 *   3. stop the server and confirm the port is closed;
 *   4. clear the HTTP cache so the worker's copy is the only one left;
 *   5. navigate again and assert the editor rendered from the cache.
 *
 * Usage: node pwa-offline.mjs <path-to-chrome> <path-to-simulator> <port>
 */

import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync, existsSync, readFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import net from 'node:net';

const [chromePath, simDir, portArg, basePathArg] = process.argv.slice(2);
if (!chromePath || !simDir) {
    console.error('usage: node pwa-offline.mjs <chrome> <simulator dir> [port] [base path]');
    process.exit(2);
}

const port = Number(portArg || 8797);
const origin = `http://127.0.0.1:${port}`;
// GitHub Pages serves a project site from /<repo>/, not from the origin root, so
// every URL below is built from this prefix. Testing only the root would miss
// broken relative paths and a service worker scoped to the wrong directory.
const basePath = (basePathArg || '/').replace(/\/*$/, '/');
const appUrl = `${origin}${basePath}`;
const profile = mkdtempSync(join(tmpdir(), 'elrs-pwa-'));

const fail = (message) => {
    console.error(`pwa: FAIL ${message}`);
    cleanup();
    process.exit(1);
};
const pass = (message) => console.log(`pwa: ${message}`);

/* ------------------------------------------------------------------ CDP */

class Cdp {
    constructor(url) {
        this.url = url;
        this.nextId = 1;
        this.pending = new Map();
        this.listeners = [];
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
                if (message.error) reject(new Error(`${message.error.message} (${message.error.code})`));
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

    on(fn) {
        this.listeners.push(fn);
    }

    close() {
        try { this.ws.close(); } catch { /* already gone */ }
    }
}

/* ------------------------------------------------------------- lifecycle */

let server = null;
let chrome = null;
let cdp = null;

function cleanup() {
    if (chrome && !chrome.killed) {
        try { chrome.kill(); } catch { /* already dead */ }
    }
    if (server && !server.killed) {
        try { server.kill(); } catch { /* already dead */ }
    }
    try { cdp?.close(); } catch { /* already gone */ }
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

/* ---------------------------------------------------------------- helpers */

async function evaluate(sessionId, expression, { awaitPromise = true } = {}) {
    const result = await cdp.send('Runtime.evaluate', {
        expression,
        awaitPromise,
        returnByValue: true,
        allowUnsafeEvalBlockedByCSP: true,
    }, sessionId);
    if (result.exceptionDetails) {
        const text = result.exceptionDetails.exception?.description
            || result.exceptionDetails.text
            || 'evaluation threw';
        throw new Error(text);
    }
    return result.result.value;
}

/** Navigate and wait for the document to finish loading. */
async function navigate(sessionId, url) {
    const loaded = new Promise((resolve) => {
        const timer = setTimeout(() => resolve('timeout'), 15000);
        const listener = (message) => {
            if (message.sessionId !== sessionId) return;
            if (message.method === 'Page.loadEventFired') {
                clearTimeout(timer);
                resolve('load');
            }
        };
        cdp.on(listener);
    });
    await cdp.send('Page.navigate', { url }, sessionId);
    await loaded;
}

const PROBE = `({
  cards: document.querySelectorAll('.mission-card').length,
  ready: window.__themeEditorReady === true,
  budget: !!document.querySelector('.budget-track'),
  fallbackHidden: document.getElementById('bootFallback')?.hidden === true,
  title: document.title,
})`;

/* ------------------------------------------------------------------- main */

try {
    // A private profile, so a leftover registration cannot make this pass.
    // GitHub Pages sends Cache-Control: max-age=600; python -m http.server sends
    // none. Serving the same headers here keeps the offline result honest.
    const serverScript = join(dirname(fileURLToPath(import.meta.url)), 'cache-server.mjs');
    server = spawn(process.execPath, [serverScript, simDir, String(port), '600'], {
        stdio: 'ignore',
        windowsHide: true,
    });
    if (!(await waitForPort(port, true))) fail(`the test server never opened port ${port}`);
    pass(`serving ${simDir} at ${appUrl}`);

    chrome = spawn(chromePath, [
        '--headless=new',
        '--disable-gpu',
        '--no-sandbox',
        '--no-first-run',
        '--disable-extensions',
        '--remote-debugging-port=0',
        `--user-data-dir=${profile}`,
        'about:blank',
    ], { stdio: 'ignore', windowsHide: true });

    // With --remote-debugging-port=0 Chrome writes the chosen port here.
    const portFile = join(profile, 'DevToolsActivePort');
    const deadline = Date.now() + 20000;
    while (!existsSync(portFile) && Date.now() < deadline) await sleep(150);
    if (!existsSync(portFile)) fail('Chrome never published a debugging port');
    const [devtoolsPort, browserPath] = readFileSync(portFile, 'utf8').split('\n');
    if (!browserPath) fail('Chrome published no browser websocket path');

    cdp = new Cdp(`ws://127.0.0.1:${devtoolsPort.trim()}${browserPath.trim()}`);
    await cdp.open();
    pass('devtools attached');

    const { targetId } = await cdp.send('Target.createTarget', { url: 'about:blank' });
    const { sessionId } = await cdp.send('Target.attachToTarget', { targetId, flatten: true });
    await cdp.send('Page.enable', {}, sessionId);
    await cdp.send('Runtime.enable', {}, sessionId);
    await cdp.send('Log.enable', {}, sessionId);

    // Collect page errors so a broken module shows up instead of silently
    // producing an empty document.
    const errors = [];
    cdp.on((message) => {
        if (message.sessionId !== sessionId) return;
        if (message.method === 'Log.entryAdded' && message.params.entry.level === 'error') {
            errors.push(message.params.entry.text);
        }
        if (message.method === 'Runtime.exceptionThrown') {
            errors.push(message.params.exceptionDetails.exception?.description
                || message.params.exceptionDetails.text || 'exception');
        }
    });

    /* --- 1. first visit: register and precache ------------------------- */
    await navigate(sessionId, `${appUrl}index.html`);
    const online = await evaluate(sessionId, PROBE);
    if (!online.ready || online.cards === 0) {
        fail(`the editor did not render online (ready=${online.ready}, cards=${online.cards})`);
    }
    pass(`online render: ${online.cards} page thumbnails`);

    const registration = await evaluate(sessionId, `(async () => {
      const reg = await Promise.race([
        navigator.serviceWorker.ready,
        new Promise((_, reject) => setTimeout(() => reject(new Error('service worker never became ready')), 20000)),
      ]);
      // ready resolves as soon as there is an active worker, but it can still be
      // mid-activation; wait for the state to settle before trusting the cache.
      const worker = reg.active;
      const deadline = Date.now() + 20000;
      while (worker && worker.state !== 'activated' && Date.now() < deadline) {
        await new Promise((resolve) => setTimeout(resolve, 100));
      }
      return { state: worker?.state ?? null, scope: reg.scope };
    })()`);
    if (registration.state !== 'activated') {
        fail(`the service worker is ${registration.state}, not activated`);
    }
    pass(`service worker activated (scope ${registration.scope})`);

    /* --- 1b. the manifest is valid and installable ---------------------- */
    const manifest = await evaluate(sessionId, `(async () => {
      const link = document.querySelector('link[rel="manifest"]');
      if (!link) return { error: 'no manifest link' };
      const response = await fetch(link.href);
      if (!response.ok) return { error: 'manifest fetch ' + response.status };
      const data = await response.json();
      return {
        name: data.name || null,
        display: data.display || null,
        icons: Array.isArray(data.icons) ? data.icons.length : 0,
        startUrl: data.start_url || null,
        scope: data.scope || null,
      };
    })()`);
    if (manifest.error) fail(`manifest: ${manifest.error}`);
    if (!manifest.name || manifest.display !== 'standalone') {
        fail(`manifest is not installable (name=${manifest.name}, display=${manifest.display})`);
    }
    if (manifest.icons < 2) fail(`manifest declares ${manifest.icons} icons; install needs at least 192 and 512`);
    pass(`manifest installable: "${manifest.name}", ${manifest.icons} icons`);

    /* --- 1c. every icon really decodes at its declared size -------------- */
    const icons = await evaluate(sessionId, `(async () => {
      const data = await fetch('manifest.webmanifest').then((r) => r.json());
      const bad = [];
      for (const icon of data.icons) {
        const response = await fetch(icon.src);
        if (!response.ok) { bad.push(icon.src + ': HTTP ' + response.status); continue; }
        const blob = await response.blob();
        const bitmap = await createImageBitmap(blob);
        const [w, h] = icon.sizes.split('x').map(Number);
        if (bitmap.width !== w || bitmap.height !== h) {
          bad.push(icon.src + ': ' + bitmap.width + 'x' + bitmap.height + ' != ' + icon.sizes);
        }
        bitmap.close();
      }
      return bad;
    })()`);
    if (icons.length) fail(`icon problems: ${icons.join(', ')}`);
    pass('all manifest icons decode at their declared sizes');

    /* --- 2. the cache really holds the shell --------------------------- */    const cacheReport = await evaluate(sessionId, `(async () => {
      const names = await caches.keys();
      const report = {};
      for (const name of names) {
        const cache = await caches.open(name);
        report[name] = (await cache.keys()).length;
      }
      return report;
    })()`);
    const cacheNames = Object.keys(cacheReport);
    if (cacheNames.length === 0) fail('no cache was created, so nothing would work offline');
    const total = cacheNames.reduce((sum, name) => sum + cacheReport[name], 0);
    pass(`cache ${cacheNames.join(', ')} holds ${total} entries`);
    if (total < 20) fail(`only ${total} cached entries; the shell was not fully precached`);

    // Every shell file must be individually retrievable from the cache.
    const missing = await evaluate(sessionId, `(async () => {
      const needed = ['index.html','style.css','js/app.js','js/flash.js','js/theme.js',
                      'vendor/esptool-js-0.7.1.js','vendor/opentype.min.js',
                      'manifest.webmanifest','icons/icon-192.png'];
      const cache = await caches.open((await caches.keys())[0]);
      const absent = [];
      for (const path of needed) {
        const hit = await cache.match(path) || await cache.match('./' + path) || await cache.match('/' + path);
        if (!hit) absent.push(path);
      }
      return absent;
    })()`);
    if (missing.length) fail(`not in the cache: ${missing.join(', ')}`);
    pass('every critical shell file is in the cache');

    /* --- 3. cut the network -------------------------------------------- */
    server.kill();
    server = null;
    if (!(await waitForPort(port, false))) fail('the server is still listening');
    pass('server stopped');

    /* --- 4. drop the ordinary HTTP cache -------------------------------- */
    // Otherwise the reload could be served from disk cache and prove nothing.
    await cdp.send('Network.enable', {}, sessionId);
    await cdp.send('Network.clearBrowserCache', {}, sessionId);
    pass('http cache cleared; only the service worker copy remains');

    /* --- 5. reload with the origin unreachable -------------------------- */
    await navigate(sessionId, `${appUrl}index.html`);
    const offline = await evaluate(sessionId, PROBE);
    if (!offline.ready) fail('the editor module did not boot offline');
    if (offline.cards === 0) fail('the editor rendered no page thumbnails offline');
    if (!offline.fallbackHidden) fail('the boot fallback was shown offline, so the modules failed');
    pass(`offline render: ${offline.cards} page thumbnails, fallback hidden`);

    /* --- 5a. the installed app's real start_url works offline ----------- */
    // An installed app opens start_url ("."), i.e. the directory URL, not
    // /index.html. That is a different navigation and a different cache lookup,
    // so it has to be tested on its own.
    const startUrl = await evaluate(sessionId, `new URL('${appUrl}').href`);
    await navigate(sessionId, startUrl);
    const fromRoot = await evaluate(sessionId, PROBE);
    if (!fromRoot.ready) fail('the editor did not boot offline from the installed start_url (directory URL)');
    if (fromRoot.cards === 0) fail('the installed start_url rendered no page thumbnails offline');
    if (!fromRoot.fallbackHidden) fail('the boot fallback was shown when launching from start_url offline');
    pass(`offline launch from start_url: ${fromRoot.cards} page thumbnails`);

    /* --- 5b. the two vendored libraries load offline -------------------- */
    // The whole point of vendoring them was offline flashing and TTF baking, so
    // check the modules actually import with the network gone, not just that
    // they are sitting in the cache.
    const vendored = await evaluate(sessionId, `(async () => {
      const out = {};
      try {
        const esptool = await import('./vendor/esptool-js-0.7.1.js');
        out.esptool = !!(esptool.ESPLoader && esptool.Transport);
      } catch (error) {
        out.esptool = 'import failed: ' + error.message;
      }
      out.opentype = typeof window.opentype !== 'undefined' && typeof window.opentype.parse === 'function';
      return out;
    })()`);
    if (vendored.esptool !== true) fail(`esptool-js unavailable offline: ${vendored.esptool}`);
    if (vendored.opentype !== true) fail('opentype.js unavailable offline');
    pass('flashing and font baking libraries load with no network');

    if (errors.length) {
        // Warnings are expected (no serial port in headless); only real errors fail.
        const fatal = errors.filter((line) => /ERR_CONNECTION|Failed to fetch|SyntaxError|TypeError/.test(line));
        if (fatal.length) fail(`page errors offline: ${fatal.slice(0, 3).join(' | ')}`);
    }

    pass('PASS - the installed shell works with no network');
    cleanup();
    process.exit(0);
} catch (error) {
    console.error(`pwa: FAIL ${error.message}`);
    cleanup();
    process.exit(1);
} finally {
    try { rmSync(profile, { recursive: true, force: true }); } catch { /* locked, leave it */ }
}
