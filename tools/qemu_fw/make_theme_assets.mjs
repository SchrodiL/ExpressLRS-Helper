#!/usr/bin/env node
/*
 * Bake a real ELRA assets container with one v3 THEME entry for the QEMU
 * ESP32-C3 prototype, using the browser packer modules unchanged:
 *   tools/simulator/js/format.js        (packContainer / ASSET_TYPE)
 *   tools/simulator/js/theme-format.js  (packTheme)
 *   tools/simulator/js/theme.js         (ELRS_COLORS palette)
 *
 * The assets partition offset/size are read from tools/qemu_fw/partitions.csv.
 * The container is written to --out and, when --patch-flash is given, inserted
 * into the already-merged flash image at the assets partition offset (the rest
 * of the partition is filled with erased-flash 0xFF).
 *
 * Usage (from tools/qemu_fw/):
 *   node make_theme_assets.mjs --out artifacts/assets.bin \
 *        --patch-flash artifacts/qemu_flash.bin [--speed 100] [--curve 0]
 *        [--style elrs|classic] [--json]
 */
import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

import { packContainer, parseContainer, ASSET_TYPE } from '../simulator/js/format.js';
import {
    packTheme,
    parseTheme,
    THEME_BYTES_V3,
    UI_STYLE,
    ANIM_CURVE,
} from '../simulator/js/theme-format.js';
import { ELRS_COLORS, DEFAULT_COLORS } from '../simulator/js/theme.js';

const HERE = dirname(fileURLToPath(import.meta.url));

function parseArgs(argv) {
    const opts = {
        out: 'artifacts/assets.bin',
        patchFlash: null,
        speed: 100,
        curve: 0,
        style: 'elrs',
        json: false,
    };
    for (let i = 0; i < argv.length; i++) {
        const a = argv[i];
        const next = () => {
            if (i + 1 >= argv.length) throw new Error(`missing value for ${a}`);
            return argv[++i];
        };
        switch (a) {
        case '--out': opts.out = next(); break;
        case '--patch-flash': opts.patchFlash = next(); break;
        case '--speed': opts.speed = Number(next()); break;
        case '--curve': opts.curve = Number(next()); break;
        case '--style': opts.style = next(); break;
        case '--json': opts.json = true; break;
        case '-h': case '--help':
            console.log('usage: node make_theme_assets.mjs [--out FILE] [--patch-flash FILE] '
                + '[--speed 25..250] [--curve 0..4] [--style elrs|classic] [--json]');
            process.exit(0);
            break;
        default:
            throw new Error(`unknown argument: ${a}`);
        }
    }
    return opts;
}

/** Parse partitions.csv and return the named partition entry. */
function readPartition(csvPath, name) {
    const lines = readFileSync(csvPath, 'utf8').split(/\r?\n/);
    for (const raw of lines) {
        const line = raw.trim();
        if (!line || line.startsWith('#')) continue;
        const cols = line.split(',').map((s) => s.trim());
        if (cols[0] === name) {
            const offset = Number(cols[3]);
            const size = Number(cols[4]);
            if (!Number.isFinite(offset) || !Number.isFinite(size) || size <= 0) {
                throw new Error(`bad offset/size for partition '${name}' in ${csvPath}`);
            }
            return { name, type: cols[1], subtype: cols[2], offset, size };
        }
    }
    throw new Error(`partition '${name}' not found in ${csvPath}`);
}

const opts = parseArgs(process.argv.slice(2));
const part = readPartition(resolve(HERE, 'partitions.csv'), 'assets');

let uiStyle;
if (opts.style === 'elrs') uiStyle = UI_STYLE.elrs;
else if (opts.style === 'classic') uiStyle = UI_STYLE.classic;
else throw new Error(`--style must be elrs or classic (got ${opts.style})`);
const colors = uiStyle === UI_STYLE.elrs ? ELRS_COLORS : DEFAULT_COLORS;

// ELRS theme: six quick pages, three rows, identity order, v3 motion profile.
const cfg = {
    version: 3,
    pageCount: 6,
    quickRows: 3,
    fontIndex: 0xff,                 // built-in 5x7 font
    pageOrder: [0, 1, 2, 3, 4, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
    sceneBg: new Array(25).fill(0xff),   // V2_THEME_NO_BG
    sceneDim: new Array(25).fill(0),
    quickRowOrder: [0, 1, 2, 0xff, 0xff, 0xff, 0xff, 0xff],
    colors: { ...colors },
    uiStyle,
    animSpeed: opts.speed,
    animCurve: opts.curve,
};

const themePayload = packTheme(cfg);
if (themePayload.length !== THEME_BYTES_V3) {
    throw new Error(`expected ${THEME_BYTES_V3}-byte v3 payload, got ${themePayload.length}`);
}

const container = packContainer([
    {
        type: ASSET_TYPE.THEME,
        format: 0,
        flags: 0,
        width: 0,
        height: 0,
        frameCount: 0,
        fpsX10: 0,
        name: 'theme',
        data: themePayload,
    },
]);

// Self-check through the browser parser before writing anything.
const parsed = parseContainer(container);
if (parsed.entries.length !== 1 || parsed.entries[0].type !== ASSET_TYPE.THEME) {
    throw new Error('container self-check failed');
}
const parsedTheme = parseTheme(parsed.entries[0].data);
if (parsedTheme.version !== 3 || parsedTheme.uiStyle !== uiStyle ||
    parsedTheme.pageCount !== 6 || parsedTheme.quickRows !== 3 ||
    parsedTheme.animSpeed !== opts.speed || parsedTheme.animCurve !== opts.curve ||
    parsedTheme.fontIndex !== 0xff) {
    throw new Error('theme payload self-check failed');
}
if (container.length > part.size) {
    throw new Error(`assets container ${container.length} bytes exceeds partition size ${part.size}`);
}

const outPath = resolve(process.cwd(), opts.out);
writeFileSync(outPath, container);

let patched = false;
if (opts.patchFlash) {
    const flashPath = resolve(process.cwd(), opts.patchFlash);
    const flash = readFileSync(flashPath);
    if (flash.length < part.offset + part.size) {
        throw new Error(
            `flash image ${flashPath} is ${flash.length} bytes; assets partition ` +
            `[0x${part.offset.toString(16)}..0x${(part.offset + part.size).toString(16)}) ` +
            'does not fit');
    }
    flash.fill(0xff, part.offset, part.offset + part.size);
    flash.set(container, part.offset);
    writeFileSync(flashPath, flash);
    // Verify what was actually written back.
    const readBack = readFileSync(flashPath);
    for (let i = 0; i < container.length; i++) {
        if (readBack[part.offset + i] !== container[i]) {
            throw new Error(`flash verification failed at container byte ${i}`);
        }
    }
    if (readBack.subarray(part.offset + container.length, part.offset + part.size)
        .some((b) => b !== 0xff)) {
        throw new Error('flash verification failed: assets partition tail is not 0xFF');
    }
    patched = true;
}

const info = {
    out: outPath,
    containerBytes: container.length,
    payloadBytes: themePayload.length,
    partition: part,
    patched,
    flash: opts.patchFlash ? resolve(process.cwd(), opts.patchFlash) : null,
    theme: {
        version: parsedTheme.version,
        uiStyle: parsedTheme.uiStyle,
        pageCount: parsedTheme.pageCount,
        quickRows: parsedTheme.quickRows,
        fontIndex: parsedTheme.fontIndex,
        animSpeed: parsedTheme.animSpeed,
        animCurve: parsedTheme.animCurve,
        colors: parsedTheme.colors,
    },
};

if (opts.json) {
    console.log(JSON.stringify(info));
} else {
    console.log(`theme assets: container=${container.length} bytes payload=${themePayload.length} bytes ` +
        `partition=assets offset=0x${part.offset.toString(16)} size=0x${part.size.toString(16)}`);
    console.log(`theme: v${parsedTheme.version} uiStyle=${parsedTheme.uiStyle} pageCount=${parsedTheme.pageCount} ` +
        `quickRows=${parsedTheme.quickRows} fontIndex=0x${parsedTheme.fontIndex.toString(16)} ` +
        `animSpeed=${parsedTheme.animSpeed} animCurve=${parsedTheme.animCurve}`);
    console.log(`colors: bg=0x${parsedTheme.colors.bg.toString(16)} panel=0x${parsedTheme.colors.panel.toString(16)} ` +
        `accent=0x${parsedTheme.colors.accent.toString(16)} alert=0x${parsedTheme.colors.alert.toString(16)} ` +
        `text=0x${parsedTheme.colors.text.toString(16)} textDim=0x${parsedTheme.colors.textDim.toString(16)}`);
    console.log(`wrote ${outPath}${patched ? `; patched ${info.flash} at 0x${part.offset.toString(16)}` : ''}`);
}
