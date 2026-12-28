#!/usr/bin/env node
/*
 * Write tools/simulator/update.json from the current project metadata.
 *
 * Inputs:
 *   android/app/build.gradle.kts          app versionName / versionCode
 *   main/ble_app.c                        BLE_HELPER_FW_MAJOR/MINOR/PATCH
 *   tools/simulator/firmware/manifest.json (staged by pack-firmware.mjs)
 *
 * The generated file is consumed by the Android app to discover APP and module
 * firmware updates. It is checked in as a local preview and regenerated in CI
 * before GitHub Pages deployment so the published metadata matches the build.
 *
 * Usage:
 *   node tools/flasher/write-update-manifest.mjs [--out tools/simulator/update.json]
 *                                                [--firmware-dir tools/simulator/firmware]
 */
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const root = resolve(here, '..', '..');

export const PAGES_BASE_URL = 'https://schrodil.github.io/ExpressLRS-Helper';
export const APP_URL = 'https://github.com/SchrodiL/ExpressLRS-Helper';
export const FIRMWARE_PART = 'elrshelper.bin';

const VERSION_RE = /^\d+(?:\.\d+){0,3}$/;
const SHA256_RE = /^[0-9a-f]{64}$/;

export function parseAppVersion(gradleText) {
    const nameMatch = /\bversionName\s*=\s*"([^"]+)"/.exec(gradleText);
    const codeMatch = /\bversionCode\s*=\s*(\d+)/.exec(gradleText);
    if (!nameMatch) throw new Error('versionName not found in build.gradle.kts');
    if (!codeMatch) throw new Error('versionCode not found in build.gradle.kts');
    const versionName = nameMatch[1].trim();
    const versionCode = Number(codeMatch[1]);
    if (!VERSION_RE.test(versionName)) {
        throw new Error(`invalid APP versionName: ${versionName}`);
    }
    if (!Number.isSafeInteger(versionCode) || versionCode < 0) {
        throw new Error(`invalid APP versionCode: ${codeMatch[1]}`);
    }
    return { versionName, versionCode };
}

export function parseFirmwareVersion(bleAppText) {
    const read = (name) => {
        const match = new RegExp(`#define\\s+${name}\\s+(\\d+)\\b`).exec(bleAppText);
        if (!match) throw new Error(`${name} not found in main/ble_app.c`);
        return Number(match[1]);
    };
    const major = read('BLE_HELPER_FW_MAJOR');
    const minor = read('BLE_HELPER_FW_MINOR');
    const patch = read('BLE_HELPER_FW_PATCH');
    const version = `${major}.${minor}.${patch}`;
    if (!VERSION_RE.test(version)) throw new Error(`invalid firmware version: ${version}`);
    return version;
}

export function buildUpdateManifest({
    appVersionName,
    appVersionCode,
    firmwareVersion,
    firmwarePart,
    appUrl = APP_URL,
    pagesBaseUrl = PAGES_BASE_URL,
}) {
    if (!VERSION_RE.test(String(appVersionName || ''))) {
        throw new Error(`invalid APP versionName: ${appVersionName}`);
    }
    if (!Number.isSafeInteger(appVersionCode) || appVersionCode < 0) {
        throw new Error(`invalid APP versionCode: ${appVersionCode}`);
    }
    if (!VERSION_RE.test(String(firmwareVersion || ''))) {
        throw new Error(`invalid firmware version: ${firmwareVersion}`);
    }
    if (!firmwarePart || typeof firmwarePart !== 'object') {
        throw new Error('firmware manifest is missing the app image part');
    }
    const sha256 = String(firmwarePart.sha256 || '').toLowerCase();
    const size = Number(firmwarePart.size);
    if (!SHA256_RE.test(sha256)) {
        throw new Error(`invalid SHA-256 for ${FIRMWARE_PART}`);
    }
    if (!Number.isSafeInteger(size) || size <= 0) {
        throw new Error(`invalid size for ${FIRMWARE_PART}: ${firmwarePart.size}`);
    }
    const base = String(pagesBaseUrl).replace(/\/+$/, '');
    return {
        schema: 1,
        app: {
            versionName: String(appVersionName),
            versionCode: appVersionCode,
            url: String(appUrl),
        },
        module: {
            version: String(firmwareVersion),
            url: `${base}/firmware/${FIRMWARE_PART}`,
            sha256,
            size,
        },
    };
}

export function writeUpdateManifest({
    outPath = join(root, 'tools', 'simulator', 'update.json'),
    firmwareDir = join(root, 'tools', 'simulator', 'firmware'),
} = {}) {
    const gradlePath = join(root, 'android', 'app', 'build.gradle.kts');
    const bleAppPath = join(root, 'main', 'ble_app.c');
    const manifestPath = join(firmwareDir, 'manifest.json');
    if (!existsSync(manifestPath)) {
        throw new Error(`missing ${manifestPath}; run pack-firmware.mjs first`);
    }
    const app = parseAppVersion(readFileSync(gradlePath, 'utf8'));
    const firmwareVersion = parseFirmwareVersion(readFileSync(bleAppPath, 'utf8'));
    const staged = JSON.parse(readFileSync(manifestPath, 'utf8'));
    const parts = Array.isArray(staged.parts) ? staged.parts : [];
    const firmwarePart = parts.find((part) => part && part.path === FIRMWARE_PART);
    if (!firmwarePart) {
        throw new Error(`firmware manifest has no ${FIRMWARE_PART} part`);
    }
    const update = buildUpdateManifest({
        appVersionName: app.versionName,
        appVersionCode: app.versionCode,
        firmwareVersion,
        firmwarePart,
    });
    writeFileSync(outPath, JSON.stringify(update, null, 2) + '\n');
    return update;
}

function parseCli(argv) {
    const options = {};
    for (let i = 0; i < argv.length; i++) {
        const arg = argv[i];
        if (arg === '--out' || arg === '--firmware-dir') {
            const value = argv[++i];
            if (value === undefined) throw new Error(`missing value for ${arg}`);
            if (arg === '--out') options.outPath = resolve(value);
            else options.firmwareDir = resolve(value);
        } else {
            throw new Error(`unknown argument: ${arg}`);
        }
    }
    return options;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
    try {
        const options = parseCli(process.argv.slice(2));
        const update = writeUpdateManifest(options);
        console.log(
            `update manifest: app ${update.app.versionName} (${update.app.versionCode}), ` +
            `module ${update.module.version}, ${update.module.size} B, ` +
            `sha256:${update.module.sha256.slice(0, 12)}`,
        );
    } catch (error) {
        console.error(`write-update-manifest: ${error.message}`);
        process.exit(1);
    }
}
