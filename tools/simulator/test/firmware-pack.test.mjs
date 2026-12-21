import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, mkdirSync, readFileSync, rmSync, writeFileSync, existsSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { packFirmware, readBuildImages } from '../../flasher/pack-firmware.mjs';
import { parseFirmwareManifest, verifyFirmwareParts } from '../js/firmware.js';

function makeBuild(root, { omit } = {}) {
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
        '--flash_mode dio --flash_freq 80m --flash_size 4MB',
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
        writeFileSync(join(layout, 'flash_args'), '0x0 bootloader/bootloader.bin\n0x20000 elrshelper.bin\n');
        assert.throws(() => readBuildImages(layout), /unexpected flash layout/);

        const empty = join(work, 'empty');
        mkdirSync(empty);
        assert.throws(() => readBuildImages(empty), /missing .*flash_args/);
    } finally {
        rmSync(work, { recursive: true, force: true });
    }
});
