/*
 * CacheStorage is per-origin, not per-path.
 *
 * schrodil.github.io hosts every one of the owner's Pages sites on one origin,
 * so a cleanup that deletes every cache except our own would silently destroy a
 * sibling app's offline data. This seeds a foreign cache, lets our worker
 * activate, and requires the foreign cache to survive.
 *
 * Usage: node pwa-cache-isolation.mjs <chrome> <simulator dir> [port]
 */

import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync, existsSync, readFileSync, cpSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import net from 'node:net';

const [chromePath, simDirArg, portArg] = process.argv.slice(2);
if (!chromePath || !simDirArg) {
    console.error('usage: node pwa-cache-isolation.mjs <chrome> <simulator dir> [port]');
    process.exit(2);
}

const here = dirname(fileURLToPath(import.meta.url));
const port = Number(portArg || 8851);
const origin = `http://127.0.0.1:${port}`;

const work = mkdtempSync(join(tmpdir(), 'elrs-isolation-'));
const simDir = join(work, 'app');
cpSync(simDirArg, simDir, { recursive: true, filter: (src) => !/[\\/]test[\\/]/.test(src) });
const profile = mkdtempSync(join(tmpdir(), 'elrs-isolation-profile-'));

let server = null;
let chrome = null;
let cdp = null;

const fail = (message) => { console.error(`isolation: FAIL ${message}`); cleanup(); process.exit(1); };
const pass = (message) => console.log(`isolation: ${message}`);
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
        if ((await portOpen(p, want)) === want) return true;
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

    await navigate(sessionId, `${origin}/index.html`);

    // Seed a sibling app's cache on the same origin, plus a stale cache of our
    // own that SHOULD be removed.
    const seeded = await evaluate(sessionId, `(async () => {
      const sibling = await caches.open('some-other-pages-app-v9');
      await sibling.put('/some-other-pages-app/data.json', new Response('{"keep":"me"}'));
      const stale = await caches.open('elrs-theme-v0');
      await stale.put('/old', new Response('old'));
      return { keys: await caches.keys() };
    })()`);
    pass(`seeded caches: ${JSON.stringify(seeded.keys)}`);

    // The worker may already have activated before the seed ran (install can
    // finish during the page load), and activation cleanup only runs once.
    // Unregister and reload so a fresh activate cycle sees the seeded caches.
    await evaluate(sessionId, `(async () => {
      for (const reg of await navigator.serviceWorker.getRegistrations()) await reg.unregister();
    })()`);
    await navigate(sessionId, `${origin}/index.html`);

    const result = await evaluate(sessionId, `(async () => {
      const reg = await navigator.serviceWorker.ready;
      const worker = reg.active;
      const until = Date.now() + 20000;
      while (worker && worker.state !== 'activated' && Date.now() < until) await new Promise(r => setTimeout(r, 100));
      return worker ? worker.state : 'none';
    })()`);
    if (result !== 'activated') fail(`worker is ${result}`);

    const after = await evaluate(sessionId, `(async () => {
      const keys = await caches.keys();
      const sibling = await caches.open('some-other-pages-app-v9');
      const kept = await sibling.match('/some-other-pages-app/data.json');
      return { keys, siblingSurvived: !!kept };
    })()`);
    pass(`caches after activation: ${JSON.stringify(after.keys)}`);

    if (!after.siblingSurvived) {
        fail('a sibling app\'s cache was deleted; CacheStorage is per-origin, so this wipes other installed apps');
    }
    pass('the sibling app\'s cache survived');

    if (after.keys.includes('elrs-theme-v0')) {
        fail('our own stale cache was not cleaned up');
    }
    pass('our own stale cache was cleaned up');

    pass('PASS - cache cleanup is scoped to this app');
    cleanup();
    process.exit(0);
} catch (error) {
    fail(error.message);
} finally {
    try { rmSync(work, { recursive: true, force: true }); } catch { /* locked */ }
    try { rmSync(profile, { recursive: true, force: true }); } catch { /* locked */ }
}
