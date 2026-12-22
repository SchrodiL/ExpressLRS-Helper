import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, mkdirSync, readFileSync, rmSync, writeFileSync, existsSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { packFirmware, readBuildImages } from '../../flasher/pack-firmware.mjs';
import { FIRMWARE_LAYOUT, parseFirmwareManifest, verifyFirmwareParts } from '../js/firmware.js';

function makeBuild(root, { omit, flashLine = '--flash-mode dio --flash-freq 80m --flash-size 4MB' } = {}) {
    const files = {
        'bootloader/bootloader.bin': Uint8Array.from([0xe9, 0, 2, 0]),
        'partition_table/partition-table.bin': Uint8Array.from([0xaa, 0x50, 0, 0]),
        'ota_data_initial.bin': Uint8Array.from([0, 0, 0, 0]),
        'elrshelper.bin': Uint8Array.from([0xe9, 1, 2, 3, 4, 5, 6, 7]),
    };
    for (const [rel, bytes] of Object.entries(files)) {
        if (rel === omit) continue;
        const full = join(root, rel);
        mkdirSync(join(full, '..'), { recursive: true });
        writeFileSync(full, bytes);
    }
    writeFileSync(join(root, 'flash_args'), [
        flashLine,
        '0x0 bootloader/bootloader.bin',
        '0x20000 elrshelper.bin',
        '0x8000 partition_table/partition-table.bin',
        '0xf000 ota_data_initial.bin',
        '',
    ].join('\n'));
}

test('packFirmware copies the IDF outputs and writes a verifiable manifest', async () => {
    const work = mkdtempSync(join(tmpdir(), 'elrs-pack-'));
    try {
        const buildDir = join(work, 'build');
        const outDir = join(work, 'firmware');
        mkdirSync(buildDir);
        makeBuild(buildDir);

        const manifest = packFirmware({
            buildDir,
            outDir,
            version: 'abc1234',
            built: '2026-12-22',
        });
        assert.equal(manifest.chip, 'ESP32-C3');
        assert.equal(manifest.version, 'abc1234');
        assert.equal(manifest.built, '2026-12-22');
        assert.deepEqual(manifest.flash, { mode: 'dio', freq: '80m', size: '4MB' });
        assert.deepEqual(manifest.parts.map((p) => p.offset), [0x0, 0x8000, 0xf000, 0x20000]);
        assert.deepEqual(manifest.parts.map((p) => p.size), [4, 4, 4, 8]);

        const onDisk = parseFirmwareManifest(readFileSync(join(outDir, 'manifest.json'), 'utf8'));
        assert.deepEqual(onDisk, parseFirmwareManifest(manifest));
        for (const part of manifest.parts) {
            assert.ok(existsSync(join(outDir, part.path)), part.path);
        }
        assert.equal(manifest.parts[3].path, 'elrshelper.bin');
        assert.equal(manifest.parts[3].offset, 0x20000);

        const files = {};
        for (const part of manifest.parts) {
            files[part.path] = new Uint8Array(readFileSync(join(outDir, part.path)));
        }
        assert.equal(await verifyFirmwareParts(manifest, files), true);
    } finally {
        rmSync(work, { recursive: true, force: true });
    }
});

test('readBuildImages parses both IDF 6 hyphen and IDF 5 underscore flash flags', () => {
    const work = mkdtempSync(join(tmpdir(), 'elrs-pack-flags-'));
    try {
        const hyphen = join(work, 'hyphen');
        mkdirSync(hyphen);
        makeBuild(hyphen, {
            flashLine: '--flash-mode qio --flash-size 8MB --flash-freq 40m',
        });
        assert.deepEqual(readBuildImages(hyphen).flash, { mode: 'qio', freq: '40m', size: '8MB' });

        const underscore = join(work, 'underscore');
        mkdirSync(underscore);
        makeBuild(underscore, {
            flashLine: '--flash_mode qio --flash_freq 40m --flash_size 8MB',
        });
        assert.deepEqual(readBuildImages(underscore).flash, { mode: 'qio', freq: '40m', size: '8MB' });

        const equals = join(work, 'equals');
        mkdirSync(equals);
        makeBuild(equals, {
            flashLine: '--flash-mode=dout --flash-freq=20m --flash-size=2MB',
        });
        assert.deepEqual(readBuildImages(equals).flash, { mode: 'dout', freq: '20m', size: '2MB' });
    } finally {
        rmSync(work, { recursive: true, force: true });
    }
});

test('readBuildImages rejects unknown or malformed flash flags', () => {
    const work = mkdtempSync(join(tmpdir(), 'elrs-pack-bad-flags-'));
    try {
        const unknown = join(work, 'unknown');
        mkdirSync(unknown);
        makeBuild(unknown, { flashLine: '--flash-mode dio --flash-speed 40m' });
        assert.throws(() => readBuildImages(unknown), /unknown flash_args option: --flash-speed/);

        const missing = join(work, 'missing');
        mkdirSync(missing);
        makeBuild(missing, { flashLine: '--flash-mode' });
        assert.throws(() => readBuildImages(missing), /missing value for --flash-mode/);

        const dangling = join(work, 'dangling');
        mkdirSync(dangling);
        makeBuild(dangling, { flashLine: '--flash-mode --flash-freq 80m' });
        assert.throws(() => readBuildImages(dangling), /missing value for --flash-mode/);

        const malformed = join(work, 'malformed');
        mkdirSync(malformed);
        makeBuild(malformed, { flashLine: '--flash-mode dio stray' });
        assert.throws(() => readBuildImages(malformed), /invalid flash_args option line/);

        const noFlags = join(work, 'no-flags');
        mkdirSync(noFlags);
        writeFileSync(join(noFlags, 'flash_args'), '0x0 bootloader/bootloader.bin\n');
        assert.throws(() => readBuildImages(noFlags), /missing flash mode/);
    } finally {
        rmSync(work, { recursive: true, force: true });
    }
});

test('readBuildImages refuses an incomplete build or unexpected layout', () => {
    const work = mkdtempSync(join(tmpdir(), 'elrs-pack-bad-'));
    try {
        const missing = join(work, 'missing');
        mkdirSync(missing);
        makeBuild(missing, { omit: 'elrshelper.bin' });
        assert.throws(() => readBuildImages(missing), /missing build output/);

        const layout = join(work, 'layout');
        mkdirSync(layout);
        makeBuild(layout);
        writeFileSync(join(layout, 'flash_args'), [
            '--flash-mode dio --flash-freq 80m --flash-size 4MB',
            '0x0 bootloader/bootloader.bin',
            '0x20000 elrshelper.bin',
            '',
        ].join('\n'));
        assert.throws(() => readBuildImages(layout), /unexpected flash layout/);

        // Correct offsets with swapped filenames are not the expected layout.
        const swapped = join(work, 'swapped');
        mkdirSync(swapped);
        makeBuild(swapped);
        const swappedArgs = readFileSync(join(swapped, 'flash_args'), 'utf8')
            .replace('0x0 bootloader/bootloader.bin', '0x0 elrshelper.bin')
            .replace('0x20000 elrshelper.bin', '0x20000 bootloader/bootloader.bin');
        writeFileSync(join(swapped, 'flash_args'), swappedArgs);
        assert.throws(() => readBuildImages(swapped), /unexpected flash layout/);

        const empty = join(work, 'empty');
        mkdirSync(empty);
        assert.throws(() => readBuildImages(empty), /missing .*flash_args/);

        // A sibling directory that merely shares a path prefix with buildDir
        // used to pass a raw startsWith() check.
        const escape = join(work, 'build');
        const sibling = join(work, 'build-other');
        mkdirSync(escape);
        mkdirSync(sibling);
        makeBuild(escape);
        writeFileSync(join(sibling, 'bootloader.bin'), Uint8Array.from([1, 2, 3, 4]));
        const args = readFileSync(join(escape, 'flash_args'), 'utf8');
        writeFileSync(join(escape, 'flash_args'),
            args.replace('0x0 bootloader/bootloader.bin', '0x0 ../build-other/bootloader.bin'));
        assert.throws(() => readBuildImages(escape), /escapes build dir/);
    } finally {
        rmSync(work, { recursive: true, force: true });
    }
});

test('FIRMWARE_LAYOUT boundaries match partitions.csv', () => {
    const csv = readFileSync(new URL('../../../partitions.csv', import.meta.url), 'utf8');
    const partitions = new Map();
    for (const raw of csv.split(/\r?\n/)) {
        const line = raw.trim();
        if (!line || line.startsWith('#')) continue;
        const [name, , , offset, size] = line.split(',').map((field) => field.trim());
        partitions.set(name, { offset: Number(offset), size: Number(size) });
    }
    for (const name of ['nvs', 'otadata', 'phy_init', 'ota_0', 'ota_1', 'assets']) {
        assert.ok(partitions.has(name), `partitions.csv missing ${name}`);
    }
    const [boot, table, ota, app] = FIRMWARE_LAYOUT;
    const nvs = partitions.get('nvs');
    const otadata = partitions.get('otadata');
    const phyInit = partitions.get('phy_init');
    const ota0 = partitions.get('ota_0');
    const ota1 = partitions.get('ota_1');
    const assets = partitions.get('assets');
    assert.equal(boot.offset, 0);
    assert.equal(boot.end, table.offset);
    assert.equal(table.end, nvs.offset);
    assert.equal(ota.offset, otadata.offset);
    assert.equal(ota.end, otadata.offset + otadata.size);
    assert.equal(ota.end, phyInit.offset);
    assert.equal(app.offset, ota0.offset);
    assert.equal(app.end, ota0.offset + ota0.size);
    assert.equal(app.end, ota1.offset);
    assert.ok(app.end <= assets.offset);
});
