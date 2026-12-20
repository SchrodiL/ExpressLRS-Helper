/*
 * Cache-poisoning test.
 *
 * The navigation branch used to store whatever came back, with no status check.
 * A single transient 5xx (a GitHub Pages deploy, a captive portal, a 404) was
 * written into the cache as index.html, and the installed user was left with an
 * error page offline and no way back: the good copy had been overwritten.
 *
 * This proves the guard: serve the app, let the worker install, make the server
 * return 500, navigate, stop the server, and require that the editor still
 * launches from the untouched good copy.
 *
 * Usage: node pwa-poison.mjs <chrome> <simulator dir> [port]
 */

import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync, existsSync, readFileSync, cpSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import net from 'node:net';

const [chromePath, simDirArg, portArg] = process.argv.slice(2);
if (!chromePath || !simDirArg) {
    console.error('usage: node pwa-poison.mjs <chrome> <simulator dir> [port]');
    process.exit(2);
}

const here = dirname(fileURLToPath(import.meta.url));
const port = Number(portArg || 8841);
const origin = `http://127.0.0.1:${port}`;

const work = mkdtempSync(join(tmpdir(), 'elrs-poison-'));
const simDir = join(work, 'app');
cpSync(simDirArg, simDir, { recursive: true, filter: (src) => !/[\\/]test[\\/]/.test(src) });
const profile = mkdtempSync(join(tmpdir(), 'elrs-poison-profile-'));

let server = null;
let chrome = null;
let cdp = null;

const fail = (message) => { console.error(`poison: FAIL ${message}`); cleanup(); process.exit(1); };
const pass = (message) => console.log(`poison: ${message}`);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function cleanup() {
    try { chrome?.kill(); } catch { /* gone */ }
    try { server?.kill(); } catch { /* gone */ }
    try { cdp?.close(); } catch { /* gone */ }
}

const portOpen = (p) => new Promise((resolve) => {
    const s = net.connect({ host: '127.0.0.1', port: p });
    s.setTimeout(700);
    s.on('connect', () => { s.destroy(); resolve(true); });
    s.on('timeout', () => { s.destroy(); resolve(false); });
    s.on('error', () => resolve(false));
});

async function waitForPort(p, want, timeoutMs = 15000) {
    const deadline = Date.now() + timeoutMs;
    while (Date.now() < deadline) {
        if ((await portOpen(p)) === want) return true;
        await sleep(150);
    }
    return false;
}

class Cdp {
    constructor(url) { this.url = url; this.id = 1; this.pending = new Map(); this.listeners = []; }
    async open() {
        this.ws = new WebSocket(this.url);
        await new Promise((res, rej) => {
            this.ws.addEventListener('open', res, { once: true });
            this.ws.addEventListener('error', () => rej(new Error('socket failed')), { once: true });
        });
        this.ws.addEventListener('message', (e) => {
            const m = JSON.parse(e.data);
            if (m.id && this.pending.has(m.id)) {
                const { res, rej } = this.pending.get(m.id);
                this.pending.delete(m.id);
                m.error ? rej(new Error(m.error.message)) : res(m.result);
                return;
            }
            for (const fn of this.listeners) fn(m);
        });
    }
    send(method, params = {}, sessionId) {
        const id = this.id++;
        const payload = { id, method, params };
        if (sessionId) payload.sessionId = sessionId;
        return new Promise((res, rej) => {
            this.pending.set(id, { res, rej });
            this.ws.send(JSON.stringify(payload));
        });
    }
    on(fn) { this.listeners.push(fn); }
    close() { try { this.ws.close(); } catch { /* gone */ } }
}

async function evaluate(sessionId, expression, timeoutMs = 20000) {
    const workPromise = cdp.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true }, sessionId);
    const timeout = new Promise((_, rej) => setTimeout(() => rej(new Error('evaluate timed out')), timeoutMs));
    const r = await Promise.race([workPromise, timeout]);
    if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
    return r.result.value;
}

async function navigate(sessionId, url) {
    const loaded = new Promise((res) => {
        const t = setTimeout(() => res('timeout'), 15000);
        cdp.on((m) => { if (m.sessionId === sessionId && m.method === 'Page.loadEventFired') { clearTimeout(t); res('load'); } });
    });
    await cdp.send('Page.navigate', { url }, sessionId);
    await loaded;
}

const PROBE = `({
  ready: window.__themeEditorReady === true,
  cards: document.querySelectorAll('.mission-card').length,
  body: (document.body.innerText || '').slice(0, 60),
})`;

/*
 * A server that can be switched to failing on demand, with GitHub Pages' cache
 * headers so the test runs under realistic conditions.
 *
 * Modes:
 *   ok        normal 200s
 *   fail      every request returns 500 with an HTML body
 *   redirect  the app root 302s to a cross-origin 200, like a captive portal.
 *             Only the `type === 'basic'` half of isCacheable rejects this: the
 *             status is 200, but the response is `cors`/`opaqueredirect`, and
 *             storing it would replace the shell with someone else's page.
 */
function startServer(mode) {
    const script = join(here, 'poison-server.mjs');
    return spawn(process.execPath, [script, simDir, String(port), mode], { stdio: 'ignore', windowsHide: true });
}

try {
    server = startServer('ok');
    if (!(await waitForPort(port, true))) fail(`server never opened port ${port}`);
    pass('serving the app');

    chrome = spawn(chromePath, ['--headless=new', '--disable-gpu', '--no-sandbox', '--no-first-run',
        '--remote-debugging-port=0', `--user-data-dir=${profile}`, 'about:blank'],
        { stdio: 'ignore', windowsHide: true });

    const portFile = join(profile, 'DevToolsActivePort');
    const deadline = Date.now() + 20000;
    while (!existsSync(portFile) && Date.now() < deadline) await sleep(150);
    if (!existsSync(portFile)) fail('Chrome never published a debugging port');
    const [dp, bp] = readFileSync(portFile, 'utf8').split('\n');

    cdp = new Cdp(`ws://127.0.0.1:${dp.trim()}${bp.trim()}`);
    await cdp.open();
    const { targetId } = await cdp.send('Target.createTarget', { url: 'about:blank' });
    const { sessionId } = await cdp.send('Target.attachToTarget', { targetId, flatten: true });
    await cdp.send('Page.enable', {}, sessionId);
    await cdp.send('Runtime.enable', {}, sessionId);
    await cdp.send('Network.enable', {}, sessionId);

    /* --- 1. install the worker --------------------------------------- */
    await navigate(sessionId, `${origin}/index.html`);
    const state = await evaluate(sessionId, `(async () => {
      const reg = await navigator.serviceWorker.ready;
      const w = reg.active;
      const until = Date.now() + 20000;
      while (w && w.state !== 'activated' && Date.now() < until) await new Promise(r => setTimeout(r, 100));
      const names = await caches.keys();
      const counts = {};
      for (const n of names) counts[n] = (await (await caches.open(n)).keys()).length;
      return { state: w.state, counts };
    })()`);
    if (state.state !== 'activated') fail(`worker is ${state.state}`);
    pass(`worker activated, caches: ${JSON.stringify(state.counts)}`);

    const before = await evaluate(sessionId, PROBE);
    if (!before.ready || before.cards === 0) fail('the app did not render before the failure');
    pass(`healthy render: ${before.cards} thumbnails`);

    /* --- 2. the server starts failing -------------------------------- */
    server.kill();
    server = null;
    await waitForPort(port, false);
    server = startServer('fail');
    if (!(await waitForPort(port, true))) fail('the failing server never started');
    pass('server now returns 500 for everything');

    // Navigate while the server is broken. The worker must not store this.
    await cdp.send('Network.clearBrowserCache', {}, sessionId);
    await navigate(sessionId, `${origin}/index.html`);
    await sleep(1500);

    const cachedAfter = await evaluate(sessionId, `(async () => {
      const names = await caches.keys();
      const out = [];
      for (const name of names) {
        const cache = await caches.open(name);
        const hit = await cache.match('./index.html') || await cache.match('index.html');
        if (hit) out.push({ name, status: hit.status, text: (await hit.text()).slice(0, 40) });
      }
      return out;
    })()`);
    const poisoned = cachedAfter.filter((entry) => entry.status !== 200);
    if (poisoned.length) {
        fail(`the failing response was cached: ${JSON.stringify(poisoned)}`);
    }
    pass('the 500 response was not stored');

    /* --- 3. offline: the good copy must still be there ---------------- */
    server.kill();
    server = null;
    if (!(await waitForPort(port, false))) fail('the server is still listening');
    await cdp.send('Network.clearBrowserCache', {}, sessionId);

    await navigate(sessionId, `${origin}/index.html`);
    const after = await evaluate(sessionId, PROBE);
    if (!after.ready) {
        fail(`the app no longer boots offline; body was: ${after.body}`);
    }
    if (after.cards === 0) fail('the app rendered no thumbnails offline after the 500');
    pass(`offline render after the 500: ${after.cards} thumbnails`);

    /* --- 4. a cross-origin portal page must not be cached ------------- */
    /*
     * Honest limit: with `cache: 'reload'`, a cross-origin redirect is rejected
     * by the browser before the worker can store it, so this exercises "the
     * portal never becomes the shell" rather than the `type === 'basic'` guard
     * specifically. The guard stays as defence in depth: it also rejects opaque
     * and CORS responses from other paths, and costs nothing.
     */
    server = startServer('redirect');
    if (!(await waitForPort(port, true))) fail('the redirect server never started');
    pass('server now redirects to a cross-origin captive-portal page');

    await cdp.send('Network.clearBrowserCache', {}, sessionId);
    await navigate(sessionId, `${origin}/index.html`);
    await sleep(1500);

    const portalCached = await evaluate(sessionId, `(async () => {
      const names = await caches.keys();
      const out = [];
      for (const name of names) {
        const cache = await caches.open(name);
        const hit = await cache.match('./index.html') || await cache.match('index.html');
        if (!hit) continue;
        const text = await hit.text();
        out.push({ name, status: hit.status, portal: /Sign in to the network/.test(text) });
      }
      return out;
    })()`);
    const swallowed = portalCached.filter((entry) => entry.portal);
    if (swallowed.length) {
        fail(`the captive-portal page was stored as the app shell: ${JSON.stringify(swallowed)}`);
    }
    pass('the captive-portal page was not stored');

    server.kill();
    server = null;
    if (!(await waitForPort(port, false))) fail('the server is still listening');
    await cdp.send('Network.clearBrowserCache', {}, sessionId);
    await navigate(sessionId, `${origin}/index.html`);
    const final = await evaluate(sessionId, PROBE);
    if (!final.ready || final.cards === 0) {
        fail('the app no longer boots offline after the captive portal');
    }
    pass(`still boots offline after the portal: ${final.cards} thumbnails`);

    pass('PASS - neither a server error nor a captive portal can poison the offline copy');
    cleanup();
    process.exit(0);
} catch (error) {
    fail(error.message);
} finally {
    try { rmSync(work, { recursive: true, force: true }); } catch { /* locked */ }
    try { rmSync(profile, { recursive: true, force: true }); } catch { /* locked */ }
}
