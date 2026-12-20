/*
 * Static file server with GitHub Pages' cache headers.
 *
 * The offline tests used python -m http.server, which sends no Cache-Control at
 * all: Chrome then revalidates on Last-Modified and a just-edited file always
 * comes back fresh. GitHub Pages sends `Cache-Control: max-age=600`, so a plain
 * fetch() inside a service worker is answered from the HTTP cache for ten
 * minutes and re-stores the old bytes. A test on the wrong server cannot see
 * that, which is exactly how a broken update path passed review.
 *
 * Usage: node cache-server.mjs <root> <port> [max-age-seconds]
 */

import { createServer } from 'node:http';
import { readFile, stat } from 'node:fs/promises';
import { join, extname, normalize } from 'node:path';

const [root, portArg, maxAgeArg] = process.argv.slice(2);
const port = Number(portArg || 8830);
const maxAge = Number(maxAgeArg ?? 600);

const TYPES = {
    '.html': 'text/html; charset=utf-8',
    '.js': 'text/javascript; charset=utf-8',
    '.mjs': 'text/javascript; charset=utf-8',
    '.css': 'text/css; charset=utf-8',
    '.json': 'application/json; charset=utf-8',
    '.webmanifest': 'application/manifest+json; charset=utf-8',
    '.png': 'image/png',
    '.svg': 'image/svg+xml',
    '.txt': 'text/plain; charset=utf-8',
};

const server = createServer(async (request, response) => {
    let path = decodeURIComponent(new URL(request.url, 'http://localhost').pathname);
    if (path.endsWith('/')) path += 'index.html';

    // Keep the server inside root.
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
            // This is the line that makes the test realistic.
            'Cache-Control': `max-age=${maxAge}`,
            'Last-Modified': info.mtime.toUTCString(),
            ETag: `"${info.size.toString(16)}-${info.mtimeMs.toString(16)}"`,
            'Service-Worker-Allowed': '/',
        });
        response.end(body);
    } catch {
        response.writeHead(404, { 'Content-Type': 'text/plain' }).end('not found');
    }
});

server.listen(port, '127.0.0.1', () => {
    console.log(`cache-server: ${root} on http://127.0.0.1:${port}/ (max-age=${maxAge})`);
});
