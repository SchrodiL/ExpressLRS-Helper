/*
 * Static checks for the installable shell.
 *
 * These run in CI before deploy and in run_all.ps1 locally, because every
 * failure mode here is silent: the app still works online, and only a user with
 * no network finds out.
 *
 *   1. every file in the service worker's precache list exists;
 *   2. every shipped file that the app can load is in that list -- a module or
 *      stylesheet that nothing caches works online and breaks offline;
 *   3. nothing loads from a remote origin, in any of the ways a browser can:
 *      src/href, ES imports, fetch(), XHR, CSS url() and @import, srcset, and a
 *      URL built into a variable and then fetched;
 *   4. the manifest is installable and its icons exist.
 *
 * An earlier version of this file only walked .js files outside vendor/ and
 * only matched src=/href=, so it passed while a dropped stylesheet, a dropped
 * icon, an uncached vendor module and five kinds of remote load all shipped.
 *
 * Usage: node check-shell.mjs <simulator dir>
 */

import { readFileSync, existsSync, readdirSync, statSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { join, relative, sep } from 'node:path';
import { FIRMWARE_LAYOUT, parseFirmwareManifest } from '../simulator/js/firmware.js';

const dir = process.argv[2] || '.';
const problems = [];
const note = (message) => console.log(`check-shell: ${message}`);
const fail = (message) => problems.push(message);

/* ------------------------------------------------------------ file walking */

const SKIP_DIRS = new Set(['node_modules', 'test', '.git']);

/** Every shipped file, relative to dir, posix separators. */
function walk(folder, out = []) {
    for (const name of readdirSync(folder)) {
        const full = join(folder, name);
        const rel = relative(dir, full).split(sep).join('/');
        if (statSync(full).isDirectory()) {
            if (SKIP_DIRS.has(name)) continue;
            walk(full, out);
            continue;
        }
        out.push(rel);
    }
    return out;
}

const allFiles = walk(dir);

/* ------------------------------------------------ 1. precache list is real */

const swPath = join(dir, 'sw.js');
let listed = [];
let swSource = '';

if (!existsSync(swPath)) {
    fail('sw.js is missing');
} else {
    swSource = readFileSync(swPath, 'utf8');
    const start = swSource.indexOf('const SHELL = [');
    const end = swSource.indexOf('];', start);
    if (start < 0 || end < 0) {
        fail('sw.js has no SHELL array to check');
    } else {
        const block = swSource.slice(start, end);
        listed = [...block.matchAll(/'([^']+)'/g)]
            .map((match) => match[1])
            .filter((entry) => entry !== '');
        if (listed.length === 0) fail('the SHELL array is empty, so nothing would be cached');

        const missing = listed.filter((entry) => {
            const clean = entry.replace(/^\.\//, '');
            if (clean === '') return !existsSync(dir); // './' means the folder itself
            return !existsSync(join(dir, clean));
        });
        if (missing.length) fail(`precached but missing on disk: ${missing.join(', ')}`);
        note(`precache list has ${listed.length} entries, all present`);
    }
}

/* --------------------------- 2. everything loadable is actually precached */

// Test-only and tooling files that the app never loads at runtime. Licenses are
// documentation: they must ship in the repo, but nothing fetches them.
const NOT_SHIPPED = new Set(['package.json', 'README.md']);
const isDocumentation = (file) => /(^|\/)LICENSE[^/]*$/i.test(file) || /\.md$/i.test(file);

// Anything a browser can be told to load at runtime. An allowlist is a trap: it
// silently ignores every new type, so the rule is inverted below -- anything that
// is not clearly source/tooling must be precached or explicitly exempted.
const LOADABLE = /\.(?:js|mjs|cjs|css|html?|webmanifest|json|txt|wasm|map|xml|csv|png|jpe?g|gif|svg|webp|avif|bmp|apng|ico|woff2?|ttf|otf|mp[34]|m4a|ogg|wav|webm|mp4|bin|dat|glb|glsl|frag)$/i;

// Source and tooling that a browser never loads as an asset.
const NOT_AN_ASSET = /\.(?:md|map\.json)$/i;

const cachedSet = new Set(
    listed.map((entry) => entry.replace(/^\.\//, '')).filter((entry) => entry !== ''),
);
// './' covers the folder itself, i.e. index.html served for the directory URL.
if (listed.includes('./')) cachedSet.add('index.html');

const loadable = allFiles.filter((file) => {
    if (NOT_SHIPPED.has(file)) return false;
    if (isDocumentation(file)) return false;
    if (NOT_AN_ASSET.test(file)) return false;
    // firmware/ is a release payload staged in CI, not a static shell asset.
    // The worker adds firmware/manifest.json and every image it names during
    // install; the manifest is validated separately below.
    if (file.startsWith('firmware/')) return false;
    if (file === 'sw.js') return false; // the worker is fetched by the browser, not precached
    return LOADABLE.test(file);
});

const uncached = loadable.filter((file) => !cachedSet.has(file));
if (uncached.length) {
    fail(
        `shipped but not precached, so they would be missing offline: ${uncached.join(', ')}`,
    );
} else {
    note(`all ${loadable.length} shipped assets are precached`);
}

/* ------------------------------------------------ 3. no remote dependencies */

// Ways a browser can pull something from another origin. Applied line by line so
// comments can be excluded without losing the rest of the file. Protocol-
// relative URLs ("//cdn.example.com/x.js") are remote too and are easy to miss.
const REMOTE_PATTERNS = [
    /\b(?:src|href|srcset|poster|data|action|formaction)\s*=\s*["'][^"']*(?:https?:)?\/\//i,
    /\bimport\s+[^;]*?from\s*["'](?:https?:)?\/\//i,
    /\bimport\s*\(\s*["'`](?:https?:)?\/\//i,
    /\bimportScripts\s*\(\s*["'`](?:https?:)?\/\//i,
    /\bfetch\s*\(\s*["'`](?:https?:)?\/\//i,
    /\bnew\s+(?:Worker|SharedWorker|EventSource|WebSocket|Audio|Image)\s*\(\s*["'`](?:https?:)?\/\//i,
    /\bnavigator\s*\.\s*(?:sendBeacon|serviceWorker\s*\.\s*register)\s*\(\s*["'`](?:https?:)?\/\//i,
    /\bnew\s+XMLHttpRequest\b[\s\S]{0,200}?\.open\s*\([^)]*(?:https?:)?\/\//i,
    /url\(\s*["']?(?:https?:)?\/\//i,
    /\bimage-set\s*\([^)]*(?:https?:)?\/\//i,
    /@import\s+(?:url\()?\s*["']?(?:https?:)?\/\//i,
    /^\s*["'](?:https?:)?\/\/[^"']*["']\s*,?\s*$/m, // a bare URL in a list, e.g. SHELL
];

const isComment = (line) => /^\s*(\/\/|\*|\/\*)/.test(line);

const remoteLoads = [];
for (const file of allFiles) {
    if (!/\.(js|mjs|css|html|webmanifest)$/i.test(file)) continue;
    // Vendored third-party code is checked separately below: it legitimately
    // contains URLs in comments and in license strings.
    const isVendor = file.startsWith('vendor/');
    const text = readFileSync(join(dir, file), 'utf8');
    text.split(/\r?\n/).forEach((line, index) => {
        if (isComment(line)) return;
        const hit = REMOTE_PATTERNS.some((pattern) => pattern.test(line));
        if (!hit) return;
        if (isVendor && /^\s*(?:\/\/|\*)/.test(line)) return;
        remoteLoads.push(`${file}:${index + 1}: ${line.trim().slice(0, 120)}`);
    });
}

// A URL assembled from a variable still means a remote load. This is the one
// case a per-line scan cannot see, so look for the shape explicitly.
for (const file of allFiles) {
    if (!/\.(js|mjs)$/i.test(file) || file.startsWith('vendor/')) continue;
    const text = readFileSync(join(dir, file), 'utf8');
    const declared = [...text.matchAll(/(?:const|let|var)\s+(\w+)\s*=\s*["'`](?:https?:)?\/\//g)].map((m) => m[1]);
    for (const name of declared) {
        // Any use of the variable as a load target, not just fetch/import.
        const used = new RegExp(`(?:fetch|importScripts|import|Worker|SharedWorker|EventSource|WebSocket|Audio|Image|sendBeacon|register)\\s*\\(\\s*${name}\\b`);
        if (used.test(text)) {
            remoteLoads.push(`${file}: builds a remote URL in "${name}" and loads it`);
        }
        // A remote base interpolated into a template literal is the same thing.
        const interpolated = new RegExp(`\\$\\{\\s*${name}\\s*\\}`);
        if (interpolated.test(text)) {
            remoteLoads.push(`${file}: interpolates the remote base "${name}" into a URL`);
        }
    }
}

if (remoteLoads.length) {
    fail(`remote loads break offline use:\n    ${remoteLoads.join('\n    ')}`);
} else {
    note('no remote shell dependencies');
}

/* ------------------------------------------------------------ 4. manifest */

const manifestPath = join(dir, 'manifest.webmanifest');
if (!existsSync(manifestPath)) {
    fail('manifest.webmanifest is missing');
} else {
    let manifest = null;
    try {
        manifest = JSON.parse(readFileSync(manifestPath, 'utf8'));
    } catch (error) {
        fail(`manifest is not valid JSON: ${error.message}`);
    }
    if (manifest) {
        if (!manifest.name) fail('manifest has no name');
        if (manifest.display !== 'standalone') {
            fail(`manifest display is "${manifest.display}", so the app is not installable`);
        }
        if (manifest.start_url === undefined) fail('manifest has no start_url');

        // start_url must resolve inside scope, or an installed launch escapes the
        // worker's control and loses the offline shell. Compare resolved URLs:
        // string prefixing let '../', './other/' and absolute foreign URLs pass.
        //
        // A manifest may legally omit scope, in which case the implicit scope is
        // the manifest's own directory. Skipping the check in that case would
        // let an absolute start_url escape unnoticed.
        if (manifest.start_url !== undefined) {
            const base = 'https://app.invalid/ExpressLRS-Helper/';
            let start = null;
            let scope = null;
            try {
                scope = new URL(manifest.scope ?? './', base).href;
                start = new URL(manifest.start_url, base).href;
            } catch {
                fail(`manifest start_url/scope are not valid URLs (${manifest.start_url} / ${manifest.scope})`);
            }
            if (start && scope) {
                // A foreign origin is always an escape, even if the path matches.
                const sameOrigin = new URL(start).origin === new URL(scope).origin;
                // Compare on a path boundary: with scope "/app", a raw prefix test
                // would accept "/appEvil/".
                const scopeWithSlash = scope.endsWith('/') ? scope : `${scope}/`;
                const insideScope = start === scope || start.startsWith(scopeWithSlash);
                if (!sameOrigin || !insideScope) {
                    fail(`start_url "${manifest.start_url}" resolves outside scope "${manifest.scope ?? '(implicit)'}"`);
                }
            }
        }

        const icons = manifest.icons || [];
        const sizes = icons.map((icon) => icon.sizes);
        if (!sizes.includes('192x192')) fail('manifest has no 192x192 icon');
        if (!sizes.includes('512x512')) fail('manifest has no 512x512 icon');
        if (icons.length === 0) fail('manifest declares no icons');
        for (const icon of icons) {
            if (!icon.src) {
                fail('manifest has an icon with no src');
                continue;
            }
            if (/^https?:\/\//i.test(icon.src)) {
                fail(`manifest icon is remote, so it would not load offline: ${icon.src}`);
                continue;
            }
            if (!existsSync(join(dir, icon.src))) fail(`manifest icon missing: ${icon.src}`);
        }
        note(`manifest ok ("${manifest.name}", ${icons.length} icons)`);
    }
}

/* --------------------------------------------------- 5. firmware payload */

// CI stages firmware/ (manifest.json + part images) before deploy. Local
// checkouts have no firmware folder; the editor still installs offline.
const firmwareManifestPath = join(dir, 'firmware', 'manifest.json');
if (!existsSync(firmwareManifestPath)) {
    note('no firmware image staged (CI builds it before deploy)');
} else {
    try {
        const manifest = parseFirmwareManifest(readFileSync(firmwareManifestPath, 'utf8'));
        for (const part of manifest.parts) {
            const partPath = join(dir, 'firmware', part.path);
            if (!existsSync(partPath)) {
                fail(`firmware manifest references missing file: firmware/${part.path}`);
                continue;
            }
            const bytes = readFileSync(partPath);
            if (bytes.length !== part.size) {
                fail(`firmware/${part.path} is ${bytes.length} bytes, manifest says ${part.size}`);
                continue;
            }
            const digest = createHash('sha256').update(bytes).digest('hex');
            if (digest !== part.sha256) {
                fail(`firmware/${part.path} sha256 does not match the manifest`);
            }
        }
        note(`firmware manifest ok (${manifest.parts.length} parts, version ${manifest.version})`);
    } catch (error) {
        fail(`firmware manifest invalid: ${error.message}`);
    }
}

/* --------------------------------------------- 6. partition layout parity */

// FIRMWARE_LAYOUT is hard-coded in browser JS (partitions.csv is not shipped
// to Pages), so verify its offsets and end boundaries still match the repo's
// partition table. Mutation copies of the shell have no partitions.csv nearby
// and skip this check; CI and local repo runs enforce it.
const partitionsPath = join(dir, '..', '..', 'partitions.csv');
if (!existsSync(partitionsPath)) {
    note('partitions.csv not reachable from the staging directory; layout parity skipped');
} else {
    const partitions = new Map();
    for (const raw of readFileSync(partitionsPath, 'utf8').split(/\r?\n/)) {
        const line = raw.trim();
        if (!line || line.startsWith('#')) continue;
        const fields = line.split(',').map((field) => field.trim());
        const [name, , , offset, size] = fields;
        if (!name || !offset || !size) {
            fail(`partitions.csv has a malformed row: ${line}`);
            continue;
        }
        partitions.set(name, { offset: Number(offset), size: Number(size) });
    }
    const required = ['nvs', 'otadata', 'phy_init', 'ota_0', 'ota_1', 'assets'];
    const missing = required.filter((name) => !partitions.has(name));
    if (missing.length) {
        fail(`partitions.csv is missing partitions: ${missing.join(', ')}`);
    } else {
        const before = problems.length;
        const [boot, table, ota, app] = FIRMWARE_LAYOUT;
        const nvs = partitions.get('nvs');
        const otadata = partitions.get('otadata');
        const phyInit = partitions.get('phy_init');
        const ota0 = partitions.get('ota_0');
        const ota1 = partitions.get('ota_1');
        const assets = partitions.get('assets');
        const expect = (label, actual, wanted) => {
            if (actual !== wanted) {
                fail(`FIRMWARE_LAYOUT disagrees with partitions.csv (${label}: ` +
                    `0x${actual.toString(16)} != 0x${wanted.toString(16)})`);
            }
        };
        expect('bootloader start', boot.offset, 0);
        expect('bootloader/partition-table boundary', boot.end, table.offset);
        expect('partition-table/NVS boundary', table.end, nvs.offset);
        expect('otadata offset', ota.offset, otadata.offset);
        expect('otadata end', ota.end, otadata.offset + otadata.size);
        expect('otadata/phy_init boundary', ota.end, phyInit.offset);
        expect('application offset', app.offset, ota0.offset);
        expect('application partition end', app.end, ota0.offset + ota0.size);
        expect('application/ota_1 boundary', app.end, ota1.offset);
        if (app.end > assets.offset) {
            fail(`FIRMWARE_LAYOUT application end 0x${app.end.toString(16)} overlaps assets partition`);
        }
        if (problems.length === before) note('FIRMWARE_LAYOUT matches partitions.csv boundaries');
    }
}

/* ------------------------------------------------------------------ result */

if (problems.length) {
    for (const problem of problems) console.error(`check-shell: FAIL ${problem}`);
    process.exit(1);
}
note('PASS');
