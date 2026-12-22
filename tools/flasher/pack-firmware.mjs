#!/usr/bin/env node
/*
 * Stage the ESP-IDF build output as the browser flasher's firmware payload.
 *
 * Input (after `idf.py build`):
 *   build/flash_args                      offsets + flash options written by IDF
 *   build/bootloader/bootloader.bin
 *   build/partition_table/partition-table.bin
 *   build/ota_data_initial.bin
 *   build/elrshelper.bin
 *
 * Output (default tools/simulator/firmware/, gitignored, rebuilt in CI):
 *   bootloader.bin, partition-table.bin, ota_data_initial.bin, elrshelper.bin
 *   manifest.json  name, version, chip, flash settings, parts with sha256
 *
 * The browser flasher reads the manifest and writes the parts at their
 * offsets. The staged folder is deliberately not committed: CI builds the
 * firmware from the same commit that publishes the page, so the binaries and
 * the editor can never drift apart.
 *
 * Usage:
 *   node tools/flasher/pack-firmware.mjs [--build build] [--out tools/simulator/firmware]
 *                                        [--version <text>] [--built <date>]
 */
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { basename, dirname, isAbsolute, join, relative, resolve, sep } from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { FIRMWARE_LAYOUT } from '../simulator/js/firmware.js';

const here = dirname(fileURLToPath(import.meta.url));
const root = resolve(here, '..', '..');

/** Offsets every staged image must cover, from partitions.csv / flash_args. */
export const EXPECTED_OFFSETS = Object.freeze(FIRMWARE_LAYOUT.map((part) => part.offset));

// ESP-IDF 5.x writes --flash_mode; IDF 6.0 writes --flash-mode. Accept both
// and reject missing/unknown flags instead of silently falling back to defaults.
const FLASH_ARG_KEYS = new Map([
    ['--flash_mode', 'mode'],
    ['--flash-mode', 'mode'],
    ['--flash_freq', 'freq'],
    ['--flash-freq', 'freq'],
    ['--flash_size', 'size'],
    ['--flash-size', 'size'],
]);

function parseFlashArgs(text) {
    const flash = {};
    const seen = new Set();
    const entries = [];
    for (const rawLine of text.split(/\r?\n/)) {
        const line = rawLine.trim();
        if (!line || line.startsWith('#')) continue;
        if (line.startsWith('--')) {
            const tokens = line.split(/\s+/);
            for (let i = 0; i < tokens.length;) {
                const token = tokens[i];
                if (!token.startsWith('--')) {
                    throw new Error(`invalid flash_args option line: ${line}`);
                }
                const eq = token.indexOf('=');
                let flag = token;
                let value;
                if (eq >= 0) {
                    flag = token.slice(0, eq);
                    value = token.slice(eq + 1);
                    i += 1;
                } else {
                    value = tokens[i + 1];
                    i += 2;
                }
                if (!value || value.startsWith('--')) {
                    throw new Error(`missing value for ${flag} in flash_args`);
                }
                const key = FLASH_ARG_KEYS.get(flag);
                if (!key) throw new Error(`unknown flash_args option: ${flag}`);
                flash[key] = value;
                seen.add(key);
            }
            continue;
        }
        const match = /^(0x[0-9a-f]+|\d+)\s+(.+)$/i.exec(line);
        if (!match) continue;
        entries.push({ offset: Number(match[1]), source: match[2].trim() });
    }
    if (!seen.has('mode')) throw new Error('flash_args is missing flash mode');
    if (!seen.has('freq')) throw new Error('flash_args is missing flash frequency');
    if (!seen.has('size')) throw new Error('flash_args is missing flash size');
    return { flash: { mode: flash.mode, freq: flash.freq, size: flash.size }, entries };
}

/**
 * Read the four build images described by build/flash_args.
 * Throws when the build output is incomplete or the layout is not the one the
 * flasher page and partition table expect.
 */
export function readBuildImages(buildDir = join(root, 'build')) {
    const flashArgsPath = join(buildDir, 'flash_args');
    if (!existsSync(flashArgsPath)) {
        throw new Error(`missing ${flashArgsPath}; run "idf.py build" first`);
    }
    const { flash, entries } = parseFlashArgs(readFileSync(flashArgsPath, 'utf8'));
    const layout = [...FIRMWARE_LAYOUT].sort((a, b) => a.offset - b.offset);
    const sortedEntries = [...entries].sort((a, b) => a.offset - b.offset);
    const sameLayout = sortedEntries.length === layout.length
        && sortedEntries.every((entry, i) => (
            entry.offset === layout[i].offset && basename(entry.source) === layout[i].path
        ));
    if (!sameLayout) {
        const got = sortedEntries
            .map((entry) => `${basename(entry.source)} @ 0x${entry.offset.toString(16)}`)
            .join(', ');
        const want = layout
            .map((part) => `${part.path} @ 0x${part.offset.toString(16)}`)
            .join(', ');
        throw new Error(`unexpected flash layout (${got}); expected ${want}`);
    }
    const resolvedBuild = resolve(buildDir);
    const parts = sortedEntries.map((entry) => {
        const full = resolve(resolvedBuild, entry.source);
        const rel = relative(resolvedBuild, full);
        if (!rel || rel === '..' || rel.startsWith(`..${sep}`) || isAbsolute(rel)) {
            throw new Error(`flash_args path escapes build dir: ${entry.source}`);
        }
        if (!existsSync(full)) {
            throw new Error(`missing build output: ${full}`);
        }
        const buffer = readFileSync(full);
        return {
            path: basename(entry.source),
            offset: entry.offset,
            size: buffer.length,
            sha256: createHash('sha256').update(buffer).digest('hex'),
            buffer,
        };
    });
    parts.sort((a, b) => a.offset - b.offset);
    const names = new Set(parts.map((part) => part.path));
    if (names.size !== parts.length) {
        throw new Error('flash_args lists two outputs with the same filename');
    }
    return { flash, parts };
}

function git(args) {
    const result = spawnSync('git', args, { cwd: root, encoding: 'utf8' });
    return result.status === 0 ? result.stdout.trim() : '';
}

export function defaultVersion() {
    return (process.env.GITHUB_SHA || '').slice(0, 7) || git(['rev-parse', '--short', 'HEAD']) || 'dev';
}

export function defaultBuilt() {
    return git(['log', '-1', '--format=%cs']) || new Date().toISOString().slice(0, 10);
}

/**
 * Copy the build images and write firmware/manifest.json into outDir.
 * Returns the manifest object that was written.
 */
export function packFirmware({
    buildDir = join(root, 'build'),
    outDir = join(root, 'tools', 'simulator', 'firmware'),
    version = defaultVersion(),
    built = defaultBuilt(),
} = {}) {
    const images = readBuildImages(buildDir);
    rmSync(outDir, { recursive: true, force: true });
    mkdirSync(outDir, { recursive: true });

    const parts = images.parts.map((part) => {
        writeFileSync(join(outDir, part.path), part.buffer);
        return { path: part.path, offset: part.offset, size: part.size, sha256: part.sha256 };
    });
    const manifest = {
        name: 'ELRS Helper',
        version: String(version),
        built: String(built),
        chip: 'ESP32-C3',
        flash: images.flash,
        parts,
    };
    writeFileSync(join(outDir, 'manifest.json'), JSON.stringify(manifest, null, 2) + '\n');
    return manifest;
}

function parseCli(argv) {
    const options = {};
    for (let i = 0; i < argv.length; i++) {
        const arg = argv[i];
        if (arg === '--build' || arg === '--out' || arg === '--version' || arg === '--built') {
            const value = argv[++i];
            if (value === undefined) throw new Error(`missing value for ${arg}`);
            if (arg === '--build') options.buildDir = resolve(value);
            else if (arg === '--out') options.outDir = resolve(value);
            else if (arg === '--version') options.version = value;
            else options.built = value;
        } else {
            throw new Error(`unknown argument: ${arg}`);
        }
    }
    return options;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
    try {
        const options = parseCli(process.argv.slice(2));
        const manifest = packFirmware(options);
        const outDir = options.outDir || join(root, 'tools', 'simulator', 'firmware');
        console.log(`staged firmware ${manifest.version} (${manifest.built}) -> ${outDir}`);
        for (const part of manifest.parts) {
            console.log(
                `  0x${part.offset.toString(16).padStart(5, '0')}  ${part.path.padEnd(22)} ` +
                `${String(part.size).padStart(8)} B  sha256:${part.sha256.slice(0, 12)}`,
            );
        }
    } catch (error) {
        console.error(`pack-firmware: ${error.message}`);
        process.exit(1);
    }
}
