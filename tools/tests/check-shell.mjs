/*
 * Static checks for the installable shell.
 *
 * These run in CI before deploy and in run_all.ps1 locally, because both
 * failure modes are silent otherwise:
 *
 *   1. a file listed in the service worker's precache list no longer exists,
 *      which produces an app that installs but has holes offline;
 *   2. a shell file loads something from a remote origin, which makes the
 *      "works offline" promise false the moment the network is gone.
 *
 * Usage: node check-shell.mjs <simulator dir>
 */

import { readFileSync, existsSync, readdirSync, statSync } from 'node:fs';
import { join, relative, sep } from 'node:path';

const dir = process.argv[2] || '.';

const problems = [];

/* ------------------------------------------------ 1. precache completeness */

const swPath = join(dir, 'sw.js');
if (!existsSync(swPath)) {
    problems.push('sw.js is missing');
} else {
    const source = readFileSync(swPath, 'utf8');
    const start = source.indexOf('const SHELL = [');
    const end = source.indexOf('];', start);
    if (start < 0 || end < 0) {
        problems.push('sw.js has no SHELL array to check');
    } else {
        const block = source.slice(start, end);
        const listed = [...block.matchAll(/'\.\/([^']*)'/g)].map((match) => match[1]);
        if (listed.length === 0) {
            problems.push('the SHELL array is empty, so nothing would be cached');
        }
        const missing = listed.filter((entry) => entry !== '' && !existsSync(join(dir, entry)));
        if (missing.length) {
            problems.push(`precached but missing on disk: ${missing.join(', ')}`);
        }
        // The reverse direction matters too: a new module that nothing caches
        // would work online and fail offline.
        const cached = new Set(listed.map((entry) => entry.replace(/\\/g, '/')));
        const uncached = [];
        const walk = (folder) => {
            for (const name of readdirSync(folder)) {
                const full = join(folder, name);
                const rel = relative(dir, full).split(sep).join('/');
                if (statSync(full).isDirectory()) {
                    if (name === 'test' || name === 'node_modules' || name === 'icons') continue;
                    walk(full);
                    continue;
                }
                if (!name.endsWith('.js')) continue;
                if (rel === 'sw.js') continue;
                if (rel.startsWith('vendor/')) continue;
                if (!cached.has(rel)) uncached.push(rel);
            }
        };
        walk(dir);
        if (uncached.length) {
            problems.push(`scripts missing from the precache list: ${uncached.join(', ')}`);
        }
        console.log(`check-shell: precache list has ${listed.length} entries, all present`);
    }
}

/* ------------------------------------------------- 2. no remote dependencies */

const scanExtensions = ['.html', '.js', '.webmanifest', '.css'];
const remotePattern = /(?:src|href)\s*=\s*["']https?:\/\/|from\s+["']https?:\/\/|import\s*\(\s*["']https?:\/\//;

const offenders = [];
const scan = (folder) => {
    for (const name of readdirSync(folder)) {
        const full = join(folder, name);
        const rel = relative(dir, full).split(sep).join('/');
        if (statSync(full).isDirectory()) {
            // vendor/ is the vendored copies themselves; test/ never ships.
            if (name === 'vendor' || name === 'test' || name === 'node_modules') continue;
            scan(full);
            continue;
        }
        if (!scanExtensions.some((ext) => name.endsWith(ext))) continue;
        if (rel === 'sw.js') continue;
        const text = readFileSync(full, 'utf8');
        const lines = text.split(/\r?\n/);
        lines.forEach((line, index) => {
            // A comment mentioning a URL is fine; a load is not.
            if (!remotePattern.test(line)) return;
            if (/^\s*(\/\/|\*|\/\*)/.test(line)) return;
            offenders.push(`${rel}:${index + 1}: ${line.trim()}`);
        });
    }
};
scan(dir);
if (offenders.length) {
    problems.push(`remote loads break offline use:\n    ${offenders.join('\n    ')}`);
} else {
    console.log('check-shell: no remote shell dependencies');
}

/* ------------------------------------------------------------ 3. manifest */

const manifestPath = join(dir, 'manifest.webmanifest');
if (!existsSync(manifestPath)) {
    problems.push('manifest.webmanifest is missing');
} else {
    let manifest;
    try {
        manifest = JSON.parse(readFileSync(manifestPath, 'utf8'));
    } catch (error) {
        problems.push(`manifest is not valid JSON: ${error.message}`);
    }
    if (manifest) {
        if (manifest.display !== 'standalone') {
            problems.push(`manifest display is "${manifest.display}", so the app is not installable`);
        }
        const sizes = (manifest.icons || []).map((icon) => icon.sizes);
        if (!sizes.includes('192x192')) problems.push('manifest has no 192x192 icon');
        if (!sizes.includes('512x512')) problems.push('manifest has no 512x512 icon');
        for (const icon of manifest.icons || []) {
            if (!existsSync(join(dir, icon.src))) problems.push(`manifest icon missing: ${icon.src}`);
        }
        if (manifest.start_url === undefined) problems.push('manifest has no start_url');
        console.log(`check-shell: manifest ok ("${manifest.name}", ${(manifest.icons || []).length} icons)`);
    }
}

/* ------------------------------------------------------------------ result */

if (problems.length) {
    for (const problem of problems) console.error(`check-shell: FAIL ${problem}`);
    process.exit(1);
}
console.log('check-shell: PASS');
