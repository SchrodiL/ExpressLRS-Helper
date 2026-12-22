/*
 * Mutation test for check-shell.mjs.
 *
 * A static check is only worth what it rejects. The previous version passed
 * while a dropped stylesheet, a dropped icon, an uncached vendor module and five
 * kinds of remote load all shipped, so every one of those mutations is applied
 * here to a throwaway copy and the real script must fail on it.
 *
 * Usage: node check-shell.mutations.mjs
 */

import { cpSync, mkdtempSync, readFileSync, writeFileSync, rmSync, existsSync, mkdirSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { tmpdir } from 'node:os';
import { join, dirname } from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const repoRoot = join(here, '..', '..');
const source = join(repoRoot, 'tools', 'simulator');
const checker = join(here, 'check-shell.mjs');

const read = (root, file) => readFileSync(join(root, file), 'utf8');
const write = (root, file, text) => {
    const full = join(root, file);
    mkdirSync(dirname(full), { recursive: true });
    writeFileSync(full, text);
};

/** Remove one entry from the SHELL array in sw.js. */
function dropFromPrecache(root, entry) {
    const sw = read(root, 'sw.js');
    const line = `  './${entry}',\n`;
    const lineCrlf = `  './${entry}',\r\n`;
    const next = sw.includes(line) ? sw.replace(line, '') : sw.replace(lineCrlf, '');
    if (next === sw) throw new Error(`could not drop ${entry} from SHELL`);
    write(root, 'sw.js', next);
}

/** Append a line to a file. */
function append(root, file, text) {
    write(root, file, read(root, file) + text);
}

/** Build a complete four-part firmware payload matching the fixed layout. */
function firmwarePayload(mutate = () => {}) {
    const defs = [
        ['bootloader.bin', 0x0, [0xe9, 0, 0, 1]],
        ['partition-table.bin', 0x8000, [0xaa, 0x50, 0, 0]],
        ['ota_data_initial.bin', 0xf000, [0, 0, 0, 0]],
        ['elrshelper.bin', 0x20000, [0xe9, 1, 2, 3, 4, 5, 6, 7]],
    ];
    const files = {};
    const parts = defs.map(([path, offset, bytes]) => {
        const data = Buffer.from(bytes);
        files[path] = data;
        return {
            path,
            offset,
            size: data.length,
            sha256: createHash('sha256').update(data).digest('hex'),
        };
    });
    const manifest = {
        name: 'ELRS Helper',
        version: 'test',
        chip: 'ESP32-C3',
        flash: { mode: 'dio', freq: '80m', size: '4MB' },
        parts,
    };
    mutate(manifest);
    return { files, manifest };
}

function writeFirmwarePayload(root, payload) {
    for (const [path, data] of Object.entries(payload.files)) {
        write(root, `firmware/${path}`, data);
    }
    write(root, 'firmware/manifest.json', JSON.stringify(payload.manifest, null, 2));
}

const cases = [
    // --- precache list completeness ---------------------------------------
    {
        name: 'stylesheet dropped from the precache list',
        apply: (root) => dropFromPrecache(root, 'style.css'),
    },
    {
        name: 'manifest icon dropped from the precache list',
        apply: (root) => dropFromPrecache(root, 'icons/icon-512.png'),
    },
    {
        name: 'a shipped module dropped from the precache list',
        apply: (root) => dropFromPrecache(root, 'js/rle.js'),
    },
    {
        name: 'new .mjs module nothing precaches',
        apply: (root) => {
            write(root, 'js/extra.mjs', 'export const x = 1;\n');
        },
    },
    {
        name: 'new vendor module nothing precaches',
        apply: (root) => {
            write(root, 'vendor/extra.js', 'export const y = 1;\n');
        },
    },
    {
        name: 'new stylesheet nothing precaches',
        apply: (root) => {
            write(root, 'extra.css', '.x { color: red; }\n');
        },
    },
    {
        name: 'precached file that no longer exists',
        apply: (root) => {
            // Leave the list alone; delete the file it promises.
            const target = join(root, 'js', 'color.js');
            if (!existsSync(target)) throw new Error('color.js missing');
            rmSync(target);
        },
    },

    // --- remote loads -----------------------------------------------------
    {
        name: 'remote script tag',
        apply: (root) => {
            append(root, 'index.html', '<script src="https://cdn.example.com/x.js"></script>\n');
        },
    },
    {
        name: 'remote img srcset',
        apply: (root) => {
            append(root, 'index.html', '<img src="a.png" srcset="https://cdn.example.com/a.png 2x">\n');
        },
    },
    {
        name: 'fetch() to a remote origin',
        apply: (root) => {
            append(root, 'js/app.js', "\nfetch('https://api.example.com/data');\n");
        },
    },
    {
        name: 'CSS url() to a remote origin',
        apply: (root) => {
            append(root, 'style.css', '\nbody { background: url(https://cdn.example.com/bg.png); }\n');
        },
    },
    {
        name: 'CSS @import from a remote origin',
        apply: (root) => {
            append(root, 'style.css', '\n@import url("https://cdn.example.com/fonts.css");\n');
        },
    },
    {
        name: 'remote URL in a variable, then fetched',
        apply: (root) => {
            append(root, 'js/app.js', "\nconst REMOTE = 'https://cdn.example.com/lib.js';\nfetch(REMOTE);\n");
        },
    },
    {
        name: 'remote URL inside the SW precache list',
        apply: (root) => {
            const sw = read(root, 'sw.js');
            write(root, 'sw.js', sw.replace("  './style.css',", "  'https://cdn.example.com/style.css',\n  './style.css',"));
        },
    },
    {
        name: 'fetch() inside sw.js',
        apply: (root) => {
            append(root, 'sw.js', "\nfetch('https://cdn.example.com/ping');\n");
        },
    },
    {
        name: 'remote URL in a template literal',
        apply: (root) => {
            append(root, 'js/app.js', '\nconst u = `https://cdn.example.com/${1}`;\nfetch(u);\n');
        },
    },
    {
        name: 'protocol-relative script tag',
        apply: (root) => {
            append(root, 'index.html', '<script src="//cdn.example.com/x.js"></script>\n');
        },
    },
    {
        name: 'remote URL passed to new Worker()',
        apply: (root) => {
            append(root, 'js/app.js', "\nnew Worker('https://cdn.example.com/w.js');\n");
        },
    },
    {
        name: 'protocol-relative url() in CSS',
        apply: (root) => {
            append(root, 'style.css', '\nbody { background: url(//cdn.example.com/bg.png); }\n');
        },
    },
    {
        name: 'a fetched .json data file nothing precaches',
        apply: (root) => {
            write(root, 'data/strings.json', '{"hello":"world"}\n');
        },
    },
    {
        name: 'a wasm module nothing precaches',
        apply: (root) => {
            write(root, 'vendor/codec.wasm', '\0asm');
        },
    },
    {
        name: 'a .webm nothing precaches',
        apply: (root) => {
            write(root, 'media/clip.webm', 'fake');
        },
    },
    {
        name: 'a .csv nothing precaches',
        apply: (root) => {
            write(root, 'data/table.csv', 'a,b\n1,2\n');
        },
    },
    {
        name: 'a .glb nothing precaches',
        apply: (root) => {
            write(root, 'models/thing.glb', 'glTF');
        },
    },
    {
        name: 'new Worker() from a variable',
        apply: (root) => {
            append(root, 'js/app.js', "\nconst W = 'https://cdn.example.com/w.js';\nnew Worker(W);\n");
        },
    },
    {
        name: 'new Audio() to a remote origin',
        apply: (root) => {
            append(root, 'js/app.js', "\nnew Audio('https://cdn.example.com/a.mp3');\n");
        },
    },
    {
        name: 'navigator.sendBeacon to a remote origin',
        apply: (root) => {
            append(root, 'js/app.js', "\nnavigator.sendBeacon('https://cdn.example.com/beacon', 'x');\n");
        },
    },
    {
        name: 'remote base interpolated into a template literal',
        apply: (root) => {
            append(root, 'js/app.js', "\nconst H = 'https://cdn.example.com';\nfetch(`${H}/x.js`);\n");
        },
    },
    {
        name: 'CSS image-set() to a remote origin',
        apply: (root) => {
            append(root, 'style.css', '\nbody { background: image-set("https://cdn.example.com/bg.png" 1x); }\n');
        },
    },

    // --- manifest ---------------------------------------------------------
    {
        name: 'manifest without a name',
        apply: (root) => {
            const manifest = JSON.parse(read(root, 'manifest.webmanifest'));
            delete manifest.name;
            write(root, 'manifest.webmanifest', JSON.stringify(manifest, null, 2));
        },
    },
    {
        name: 'start_url outside scope',
        apply: (root) => {
            const manifest = JSON.parse(read(root, 'manifest.webmanifest'));
            manifest.start_url = '/other-app/';
            write(root, 'manifest.webmanifest', JSON.stringify(manifest, null, 2));
        },
    },
    {
        name: 'absolute start_url with no scope declared',
        apply: (root) => {
            const manifest = JSON.parse(read(root, 'manifest.webmanifest'));
            delete manifest.scope;
            manifest.start_url = '/other-app/';
            write(root, 'manifest.webmanifest', JSON.stringify(manifest, null, 2));
        },
    },
    {
        name: 'start_url that only shares a string prefix with scope',
        apply: (root) => {
            const manifest = JSON.parse(read(root, 'manifest.webmanifest'));
            manifest.scope = '/ExpressLRS-Helper';
            manifest.start_url = '../ExpressLRS-HelperEvil/';
            write(root, 'manifest.webmanifest', JSON.stringify(manifest, null, 2));
        },
    },
    {
        name: 'start_url escaping scope with ../',
        apply: (root) => {
            const manifest = JSON.parse(read(root, 'manifest.webmanifest'));
            manifest.start_url = '../';
            write(root, 'manifest.webmanifest', JSON.stringify(manifest, null, 2));
        },
    },
    {
        name: 'start_url on a foreign origin',
        apply: (root) => {
            const manifest = JSON.parse(read(root, 'manifest.webmanifest'));
            manifest.start_url = 'https://evil.example.com/';
            write(root, 'manifest.webmanifest', JSON.stringify(manifest, null, 2));
        },
    },
    {
        name: 'start_url two levels up',
        apply: (root) => {
            const manifest = JSON.parse(read(root, 'manifest.webmanifest'));
            manifest.start_url = '../../elsewhere/';
            write(root, 'manifest.webmanifest', JSON.stringify(manifest, null, 2));
        },
    },
    {
        name: 'remote manifest icon',
        apply: (root) => {
            const manifest = JSON.parse(read(root, 'manifest.webmanifest'));
            manifest.icons[0].src = 'https://cdn.example.com/icon.png';
            write(root, 'manifest.webmanifest', JSON.stringify(manifest, null, 2));
        },
    },
    {
        name: 'manifest not installable (display: browser)',
        apply: (root) => {
            const manifest = JSON.parse(read(root, 'manifest.webmanifest'));
            manifest.display = 'browser';
            write(root, 'manifest.webmanifest', JSON.stringify(manifest, null, 2));
        },
    },

    // --- staged firmware payload ------------------------------------------
    {
        name: 'firmware manifest references a missing image',
        apply: (root) => {
            const payload = firmwarePayload();
            delete payload.files['bootloader.bin'];
            writeFirmwarePayload(root, payload);
        },
    },
    {
        name: 'firmware image hash does not match the manifest',
        apply: (root) => {
            const payload = firmwarePayload();
            payload.files['bootloader.bin'] = Buffer.from([0xe9, 0, 0, 0]);
            writeFirmwarePayload(root, payload);
        },
    },
    {
        name: 'firmware manifest moves a part into the NVS area',
        apply: (root) => {
            const payload = firmwarePayload((manifest) => {
                manifest.parts[1].offset = 0x9000;
            });
            writeFirmwarePayload(root, payload);
        },
    },
    {
        name: 'firmware manifest appends an extra image',
        apply: (root) => {
            const payload = firmwarePayload((manifest) => {
                manifest.parts.push({
                    path: 'extra.bin', offset: 0x9000, size: 4, sha256: '0'.repeat(64),
                });
            });
            writeFirmwarePayload(root, payload);
        },
    },
];

let failed = 0;
for (const testCase of cases) {
    const work = mkdtempSync(join(tmpdir(), 'shell-mut-'));
    const app = join(work, 'app');
    cpSync(source, app, { recursive: true, filter: (src) => !/[\\/]test[\\/]/.test(src) });

    let applied = true;
    try {
        testCase.apply(app);
    } catch (error) {
        console.log(`MUTATION ERROR ${testCase.name}: ${error.message}`);
        applied = false;
        failed++;
    }

    if (applied) {
        const result = spawnSync(process.execPath, [checker, app], { encoding: 'utf8' });
        const rejected = result.status !== 0;
        if (rejected) {
            const reason = (result.stderr || '').split(/\r?\n/).find((line) => line.includes('FAIL')) || '';
            console.log(`caught   ${testCase.name}${reason ? ` -- ${reason.replace('check-shell: FAIL ', '')}` : ''}`);
        } else {
            console.log(`MISSED   ${testCase.name}`);
            failed++;
        }
    }

    rmSync(work, { recursive: true, force: true });
}

console.log('');
if (failed) {
    console.error(`check-shell mutations: ${failed} not caught`);
    process.exit(1);
}
console.log(`check-shell mutations: all ${cases.length} caught`);
