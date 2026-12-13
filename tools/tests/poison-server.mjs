/*
 * Test server that can be switched into failure modes.
 *
 * Real GitHub Pages headers (max-age=600) so the tests run under the conditions
 * that actually broke them, plus modes that reproduce what a deploy or a captive
 * portal does to a client:
 *
 *   ok    normal 200s
 *   fail  every request returns 500 with an HTML body
 *
 * Usage: node poison-server.mjs <root> <port> <mode>
 */

import { createServer } from 'node:http';
import { readFile, stat } from 'node:fs/promises';
import { join, extname, normalize } from 'node:path';

const [root, portArg, mode = 'ok'] = process.argv.slice(2);
const port = Number(portArg || 8841);
// A different origin, so the redirect is cross-origin: that is the only way the
// `type === 'basic'` half of the cache guard can be exercised.
const PORTAL_ORIGIN = `http://localhost:${port}`;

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

createServer(async (request, response) => {
    if (mode === 'fail') {
        response.writeHead(500, {
            'Content-Type': 'text/html; charset=utf-8',
            'Cache-Control': 'max-age=600',
        });
        response.end('<h1>500 Internal Server Error</h1>');
        return;
    }

    if (mode === 'redirect') {
        /*
         * A captive portal, done the way one actually behaves: the response is
         * a cross-origin 200. A same-origin 302 is followed transparently and
         * arrives as `basic`, so it cannot exercise the type check at all --
         * that is why this redirects to a different origin.
         */
        const path = decodeURIComponent(new URL(request.url, 'http://localhost').pathname);
        // The portal page itself, reached on the foreign origin.
        if (path.endsWith('captive-login.html')) {
            response.writeHead(200, {
                'Content-Type': 'text/html; charset=utf-8',
                'Cache-Control': 'max-age=600',
            });
            response.end('<h1>Sign in to the network</h1>');
            return;
        }
        if (path.endsWith('/') || path.endsWith('index.html')) {
            response.writeHead(302, {
                Location: `${PORTAL_ORIGIN}/captive-login.html`,
                'Cache-Control': 'max-age=600',
            });
            response.end();
            return;
        }
    }

    let path = decodeURIComponent(new URL(request.url, 'http://localhost').pathname);
    if (path.endsWith('/')) path += 'index.html';

    const full = join(root, normalize(path).replace(/^([/\\])+/, ''));
    if (!full.startsWith(root)) {
        response.writeHead(403).end('forbidden');
        return;
    }

    try {
        const info = await stat(full);
        if (!info.isFile()) throw new Error('not a file');
        const body = await readFile(full);
        response.writeHead(200, {
            'Content-Type': TYPES[extname(full)] || 'application/octet-stream',
            'Content-Length': body.length,
            'Cache-Control': 'max-age=600',
            'Last-Modified': info.mtime.toUTCString(),
            ETag: `"${info.size.toString(16)}-${info.mtimeMs.toString(16)}"`,
            'Service-Worker-Allowed': '/',
        });
        response.end(body);
    } catch {
        response.writeHead(404, { 'Content-Type': 'text/plain' }).end('not found');
    }
}).listen(port, '127.0.0.1', () => {
    console.log(`poison-server: ${root} on http://127.0.0.1:${port}/ (mode=${mode})`);
});
