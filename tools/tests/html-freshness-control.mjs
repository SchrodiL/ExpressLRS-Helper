/*
 * Does a deploy reach index.html, with and without a service worker?
 *
 * A previous commit removed cache: 'reload' from the navigation path on the
 * claim that "Chrome revalidates a navigation on its own". The claim has to be
 * measured, not argued, and the measurement has to be trustworthy: an earlier
 * attempt at this test reported "stale" while the page had actually failed to
 * load (chrome-error://chromewebdata/), which proves nothing.
 *
 * So this script runs two passes and cross-checks them:
 *   pass A  no service worker: what does Chrome's HTTP cache do on its own?
 *   pass B  with the real sw.js: does the app's policy do better?
 *
 * It also serves its own files, so there is no external script to misplace, and
 * it asserts the document really loaded before judging staleness.
 *
 * Usage: node html-freshness-control.mjs <chrome> <simulator dir> [port]
 */

import { spawn } from 'node:child_process';
import { createServer } from 'node:http';
import { mkdtempSync, rmSync, existsSync, readFileSync, writeFileSync, cpSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname, extname } from 'node:path';
import { fileURLToPath } from 'node:url';
import { readFile, stat } from 'node:fs/promises';

const [chromePath, sourceDir, portArg] = process.argv.slice(2);
if (!chromePath || !sourceDir) {
    console.error('usage: node html-freshness-control.mjs <chrome> <simulator dir> [port]');
    process.exit(2);
}

const port = Number(portArg || 8881);
const origin = `http://127.0.0.1:${port}`;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let cdp = null;

const TYPES = {
    '.html': 'text/html; charset=utf-8',
    '.js': 'text/javascript; charset=utf-8',
    '.mjs': 'text/javascript; charset=utf-8',
    '.css': 'text/css; charset=utf-8',
    '.json': 'application/json; charset=utf-8',
    '.webmanifest': 'application/manifest+json; charset=utf-8',
    '.png': 'image/png',
    '.svg': 'image/svg+xml',
};

/** Serve a folder with GitHub Pages' cache headers. */
function serve(root, p) {
    const server = createServer(async (request, response) => {
        let path = decodeURIComponent(new URL(request.url, 'http://x').pathname);
        if (path.endsWith('/')) path += 'index.html';
        const full = join(root, path.replace(/^([/\\])+/, ''));
        try {
            const info = await stat(full);
            if (!info.isFile()) throw new Error('dir');
            const body = await readFile(full);
            response.writeHead(200, {
                'Content-Type': TYPES[extname(full)] || 'application/octet-stream',
                'Content-Length': body.length,
                // The header that makes this test meaningful.
                'Cache-Control': 'max-age=600',
                'Last-Modified': info.mtime.toUTCString(),
                ETag: `"${info.size.toString(16)}-${info.mtimeMs.toString(16)}"`,
                'Service-Worker-Allowed': '/',
            });
            response.end(body);
        } catch {
            response.writeHead(404, { 'Content-Type': 'text/plain' }).end('not found');
        }
    });
    return new Promise((resolve) => server.listen(p, '127.0.0.1', () => resolve(server)));
}

class Cdp {
    constructor(url) { this.url = url; this.id = 1; this.pending = new Map(); this.listeners = []; }
    async open() {
        this.ws = new WebSocket(this.url);
        await new Promise((res, rej) => {
            this.ws.addEventListener('open', res, { once: true });
            this.ws.addEventListener('error', () => rej(new Error('devtools socket failed')), { once: true });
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

async function evaluate(sessionId, expression) {
    const r = await cdp.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true }, sessionId);
    if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
    return r.result.value;
}

async function navigate(sessionId, url) {
    const loaded = new Promise((res) => {
        const t = setTimeout(() => res('timeout'), 15000);
        cdp.on((m) => { if (m.sessionId === sessionId && m.method === 'Page.loadEventFired') { clearTimeout(t); res('load'); } });
    });
    await cdp.send('Page.navigate', { url }, sessionId);
    return loaded;
}

/**
 * One pass. Returns { first, afterDeploy } where each is the marker the browser
 * actually parsed, or a reason it could not be read.
 */
async function runPass({ withServiceWorker }) {
    const work = mkdtempSync(join(tmpdir(), 'elrs-fresh-'));
    const app = join(work, 'app');
    cpSync(sourceDir, app, { recursive: true, filter: (src) => !/[\\/]test[\\/]/.test(src) });

    const htmlPath = join(app, 'index.html');
    let html = readFileSync(htmlPath, 'utf8');
    html = html.replace(/<html lang="en"[^>]*>/, '<html lang="en" data-build="one">');
    writeFileSync(htmlPath, html);

    if (!withServiceWorker) {
        // Disable registration only; the file stays so app.js still parses.
        const appJs = join(app, 'js', 'app.js');
        writeFileSync(appJs, readFileSync(appJs, 'utf8')
            .replace("navigator.serviceWorker.register('sw.js')", 'Promise.resolve()'));
    }

    const server = await serve(app, port);
    const profile = mkdtempSync(join(tmpdir(), 'elrs-fresh-profile-'));
    const chrome = spawn(chromePath, ['--headless=new', '--disable-gpu', '--no-sandbox', '--no-first-run',
        '--remote-debugging-port=0', `--user-data-dir=${profile}`, 'about:blank'],
        { stdio: 'ignore', windowsHide: true });

    try {
        const portFile = join(profile, 'DevToolsActivePort');
        for (let i = 0; i < 130 && !existsSync(portFile); i++) await sleep(150);
        if (!existsSync(portFile)) throw new Error('Chrome never published a debugging port');
        const [dp, bp] = readFileSync(portFile, 'utf8').split('\n');

        cdp = new Cdp(`ws://127.0.0.1:${dp.trim()}${bp.trim()}`);
        await cdp.open();
        const { targetId } = await cdp.send('Target.createTarget', { url: 'about:blank' });
        const { sessionId } = await cdp.send('Target.attachToTarget', { targetId, flatten: true });
        await cdp.send('Page.enable', {}, sessionId);
        await cdp.send('Runtime.enable', {}, sessionId);

        await navigate(sessionId, `${origin}/index.html`);
        // Prove the document really loaded; a failed navigation has no marker
        // and must never be reported as "stale".
        const state = await evaluate(sessionId, `({
          url: location.href,
          marker: document.documentElement.getAttribute('data-build'),
          failed: location.href.startsWith('chrome-error'),
        })`);
        if (state.failed) throw new Error('the page did not load (chrome-error), so freshness cannot be judged');
        const first = state.marker;

        // Deploy.
        html = readFileSync(htmlPath, 'utf8').replace('data-build="one"', 'data-build="two"');
        writeFileSync(htmlPath, html);

        let afterDeploy = first;
        for (let attempt = 0; attempt < 15; attempt++) {
            await sleep(400);
            await navigate(sessionId, `${origin}/index.html`);
            const probe = await evaluate(sessionId, `({
              marker: document.documentElement.getAttribute('data-build'),
              failed: location.href.startsWith('chrome-error'),
            })`);
            if (probe.failed) throw new Error('the page failed to load while checking freshness');
            afterDeploy = probe.marker;
            if (afterDeploy === 'two') break;
        }

        return { first, afterDeploy };
    } finally {
        try { chrome.kill(); } catch { /* gone */ }
        try { cdp?.close(); } catch { /* gone */ }
        server.close();
        try { rmSync(work, { recursive: true, force: true }); } catch { /* locked */ }
        try { rmSync(profile, { recursive: true, force: true }); } catch { /* locked */ }
    }
}

try {
    const noWorker = await runPass({ withServiceWorker: false });
    console.log(`no service worker: first=${noWorker.first} after deploy=${noWorker.afterDeploy}`);

    const withWorker = await runPass({ withServiceWorker: true });
    console.log(`with service worker: first=${withWorker.first} after deploy=${withWorker.afterDeploy}`);

    console.log('');
    if (noWorker.first !== 'one' || withWorker.first !== 'one') {
        console.error('CONTROL INVALID: the first document did not carry the marker');
        process.exit(1);
    }
    if (withWorker.afterDeploy !== 'two') {
        console.error('FAIL: a deploy does not reach index.html; the installed client keeps the old document');
        process.exit(1);
    }
    const browserAlone = noWorker.afterDeploy === 'two' ? 'fresh on its own' : 'stale on its own';
    console.log(`Chrome without a worker: ${browserAlone}`);
    console.log('PASS: the app updates index.html on a deploy');
    process.exit(0);
} catch (error) {
    console.error(`FAIL ${error.message}`);
    process.exit(1);
}
