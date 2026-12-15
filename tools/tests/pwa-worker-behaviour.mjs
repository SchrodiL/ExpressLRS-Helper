/*
 * Worker-internal behaviour that the page-level tests cannot see.
 *
 * Two things were wrong and both were invisible from outside:
 *
 *   1. event.waitUntil was called after respondWith had settled on every cache
 *      hit, which throws InvalidStateError; a .catch swallowed it, so the write
 *      was never lifetime-extended. This drives the real worker and records any
 *      InvalidStateError it logs.
 *   2. A same-origin 404 was rewritten as "504 Offline". A truthful status
 *      matters to any caller that checks it.
 *
 * Usage: node pwa-worker-behaviour.mjs <chrome> <simulator dir> [port]
 */

import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync, existsSync, readFileSync, cpSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import net from 'node:net';

const [chromePath, simDirArg, portArg] = process.argv.slice(2);
if (!chromePath || !simDirArg) {
    console.error('usage: node pwa-worker-behaviour.mjs <chrome> <simulator dir> [port]');
    process.exit(2);
}

const here = dirname(fileURLToPath(import.meta.url));
const port = Number(portArg || 8901);
const origin = `http://127.0.0.1:${port}`;

const work = mkdtempSync(join(tmpdir(), 'elrs-worker-'));
const simDir = join(work, 'app');
cpSync(simDirArg, simDir, { recursive: true, filter: (src) => !/[\\/]test[\\/]/.test(src) });
const profile = mkdtempSync(join(tmpdir(), 'elrs-worker-profile-'));

let server = null;
let chrome = null;
let cdp = null;

const fail = (message) => { console.error(`worker: FAIL ${message}`); cleanup(); process.exit(1); };
const pass = (message) => console.log(`worker: ${message}`);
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

async function evaluate(sessionId, expression, timeoutMs = 25000) {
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

try {
    const serverScript = join(here, 'cache-server.mjs');
    server = spawn(process.execPath, [serverScript, simDir, String(port), '600'], { stdio: 'ignore', windowsHide: true });
    if (!(await waitForPort(port, true))) fail(`server never opened port ${port}`);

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
    await cdp.send('Log.enable', {}, sessionId);

    // Capture every console/error line so a swallowed InvalidStateError is seen.
    const workerLogs = [];
    cdp.on((m) => {
        if (m.sessionId !== sessionId) return;
        if (m.method === 'Log.entryAdded') workerLogs.push(`${m.params.entry.level}: ${m.params.entry.text}`);
        if (m.method === 'Runtime.exceptionThrown') {
            workerLogs.push(`exception: ${m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text}`);
        }
    });

    await navigate(sessionId, `${origin}/index.html`);

    /*
     * Attach to the service worker target itself. A worker exception is not
     * reported on the page session, so a swallowed InvalidStateError inside the
     * worker is invisible unless we listen on the worker's own session.
     */
    let swSession = null;
    {
        const { targetInfos } = await cdp.send('Target.getTargets');
        const swTarget = targetInfos.find((t) => t.type === 'service_worker');
        if (swTarget) {
            const attached = await cdp.send('Target.attachToTarget', { targetId: swTarget.targetId, flatten: true });
            swSession = attached.sessionId;
            await cdp.send('Runtime.enable', {}, swSession);
            await cdp.send('Log.enable', {}, swSession);
            cdp.on((m) => {
                if (m.sessionId !== swSession) return;
                if (m.method === 'Log.entryAdded') workerLogs.push(`sw ${m.params.entry.level}: ${m.params.entry.text}`);
                if (m.method === 'Runtime.exceptionThrown') {
                    workerLogs.push(`sw exception: ${m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text}`);
                }
            });
        }
    }
    if (!swSession) fail('could not attach to the service worker target');
    pass('attached to the service worker to observe its own errors');

    const state = await evaluate(sessionId, `(async () => {
      const reg = await navigator.serviceWorker.ready;
      const w = reg.active;
      const until = Date.now() + 20000;
      while (w && w.state !== 'activated' && Date.now() < until) await new Promise(r => setTimeout(r, 100));
      return { state: w.state, controlled: !!navigator.serviceWorker.controller };
    })()`);
    if (state.state !== 'activated') fail(`worker is ${state.state}`);
    pass(`worker activated, page controlled: ${state.controlled}`);

    /* --- 1. hit the cache repeatedly, then look for InvalidStateError --- */
    // Every one of these is a cache hit after install.
    const hits = await evaluate(sessionId, `(async () => {
      const results = [];
      for (const path of ['./js/rle.js', './js/theme.js', './style.css', './vendor/opentype.min.js']) {
        const r = await fetch(path);
        results.push({ path, status: r.status });
      }
      return results;
    })()`);
    const badHit = hits.find((h) => h.status !== 200);
    if (badHit) fail(`a cached asset did not serve: ${JSON.stringify(badHit)}`);
    pass(`four cached assets served: ${hits.map((h) => h.status).join(',')}`);

    /*
     * The write must actually land. Use a URL that install did NOT precache, or
     * this assertion is vacuous: matching a precached file would pass even for a
     * worker that never writes the cache at all.
     *
     * Be honest about the limit: on localhost the write finishes so fast that it
     * would land even without waitUntil, so this cannot prove the extension is
     * doing the work. It catches the opposite failure -- a write that never
     * happens -- and the code keeps waitUntil for slow networks where the worker
     * really can be killed mid-write.
     *
     * The browser rule, measured directly: waitUntil is legal while the event is
     * being dispatched, including synchronously inside the respondWith handler,
     * and throws InvalidStateError once a turn of the event loop has passed. The
     * worker calls it before respondWith, so it is always in time.
     */
    const uncachedUrl = './style.css?refresh-probe=1';
    const stored = await evaluate(sessionId, `(async () => {
      const url = '${uncachedUrl}';
      const first = await fetch(url);
      await new Promise((r) => setTimeout(r, 400));
      // Search every cache the worker owns instead of naming one: the cache
      // version is bumped whenever the precache list changes, and a hardcoded
      // name turns that legitimate bump into a false failure.
      const names = await caches.keys();
      let hit = null;
      for (const name of names) {
        const cache = await caches.open(name);
        const h = await cache.match(url);
        if (h) { hit = h; break; }
      }
      return { status: first.status, cached: !!hit, bytes: hit ? (await hit.text()).length : 0,
               caches: names };
    })()`);
    if (stored.status !== 200) fail(`the probe request failed: ${stored.status}`);
    if (!stored.cached || stored.bytes === 0) {
        fail(`the refresh did not store a non-precached URL, so the write never happened: ${JSON.stringify(stored)}`);
    }
    pass(`the refresh write landed (${uncachedUrl} cached, ${stored.bytes} bytes)`);

    await sleep(1200);
    const stateErrors = workerLogs.filter((line) => /InvalidStateError|already finished|no extend lifetime/i.test(line));
    if (stateErrors.length) {
        fail(`the worker threw while refreshing a cached asset: ${stateErrors[0]}`);
    }
    pass('no InvalidStateError in the worker');

    /* --- 2. a same-origin 404 keeps its status ------------------------- */
    const missing = await evaluate(sessionId, `(async () => {
      const r = await fetch('./definitely-not-here.json');
      return { status: r.status, statusText: r.statusText };
    })()`);
    if (missing.status === 504) {
        fail('a same-origin 404 was rewritten as 504 Offline');
    }
    if (missing.status !== 404) {
        fail(`expected 404 for a missing file, got ${missing.status}`);
    }
    pass('a missing file is still 404, not rewritten as offline');

    /* --- 3. a 404 is not answered with the shell ----------------------- */
    // Note the limit: with the server up, a deep path returns 404 and is passed
    // through untouched, so this exercises the pass-through, not the offline
    // fallback. The fallback's own guard (shellCanAnswer) is covered by reading
    // the code; reproducing it needs the network down, which the offline test
    // does for the root path only.
    await navigate(sessionId, `${origin}/deep/nested/missing`);
    const deep = await evaluate(sessionId, `({
      cards: document.querySelectorAll('.mission-card').length,
      path: location.pathname,
    })`);
    if (deep.cards > 0) {
        fail('a deep 404 was answered with the shell; its relative URLs resolve wrong there and the page would render blank');
    }
    pass(`a deep 404 passes through, not answered with the shell (path ${deep.path})`);

    pass('PASS - worker internals behave');
    cleanup();
    process.exit(0);
} catch (error) {
    fail(error.message);
} finally {
    try { rmSync(work, { recursive: true, force: true }); } catch { /* locked */ }
    try { rmSync(profile, { recursive: true, force: true }); } catch { /* locked */ }
}
