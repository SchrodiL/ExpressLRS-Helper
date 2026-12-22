import test from 'node:test';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';

import {
    assertSupportedChip,
    buildFirmwareFlashRequest,
    overallProgress,
    parseFirmwareManifest,
    parseFlashSize,
    sha256Hex,
    verifyFirmwareParts,
} from '../js/firmware.js';
import { flashFirmware } from '../js/flash.js';

const hex = (bytes) => createHash('sha256').update(bytes).digest('hex');
const bytesOf = (...values) => Uint8Array.from(values);

function makeManifest(parts, overrides = {}) {
    return {
        name: 'ELRS Helper',
        version: 'abc1234',
        built: '2026-12-22',
        chip: 'ESP32-C3',
        flash: { mode: 'dio', freq: '80m', size: '4MB' },
        parts,
        ...overrides,
    };
}

function sample() {
    const boot = bytesOf(0xe9, 1, 2, 3);
    const partition = bytesOf(0xaa, 0x50, 0, 0);
    const ota = bytesOf(0, 0, 0, 0);
    const app = bytesOf(0xe9, 9, 8, 7, 6, 5, 4, 3);
    const parts = [
        { path: 'elrshelper.bin', offset: 0x20000, size: app.length, sha256: hex(app) },
        { path: 'bootloader.bin', offset: 0x0, size: boot.length, sha256: hex(boot) },
        { path: 'ota_data_initial.bin', offset: 0xf000, size: ota.length, sha256: hex(ota) },
        { path: 'partition-table.bin', offset: 0x8000, size: partition.length, sha256: hex(partition) },
    ];
    const files = {
        'bootloader.bin': boot,
        'partition-table.bin': partition,
        'ota_data_initial.bin': ota,
        'elrshelper.bin': app,
    };
    return { manifest: parseFirmwareManifest(makeManifest(parts)), files };
}

test('parseFirmwareManifest accepts the staged layout and sorts parts by offset', () => {
    const { manifest } = sample();
    assert.equal(manifest.chip, 'ESP32-C3');
    assert.equal(manifest.version, 'abc1234');
    assert.equal(manifest.flash.size, '4MB');
    assert.equal(manifest.flash.bytes, 4 * 1024 * 1024);
    assert.deepEqual(manifest.parts.map((p) => p.offset), [0x0, 0x8000, 0xf000, 0x20000]);
    assert.deepEqual(manifest.parts.map((p) => p.path),
        ['bootloader.bin', 'partition-table.bin', 'ota_data_initial.bin', 'elrshelper.bin']);
    // JSON string input and a mixed-case sha256 are normalised.
    const upper = makeManifest(manifest.parts.map((p) => ({ ...p, sha256: p.sha256.toUpperCase() })));
    const parsed = parseFirmwareManifest(JSON.stringify(upper));
    assert.equal(parsed.parts[0].sha256, parsed.parts[0].sha256.toLowerCase());
});

test('parseFirmwareManifest rejects invalid or dangerous manifests', () => {
    const { manifest } = sample();
    const bad = (mutate, pattern) => {
        const copy = structuredClone(makeManifest(manifest.parts));
        mutate(copy);
        assert.throws(() => parseFirmwareManifest(copy), pattern);
    };
    assert.throws(() => parseFirmwareManifest('{nope'), /not valid JSON/);
    assert.throws(() => parseFirmwareManifest(null), /must be an object/);
    bad((m) => { m.chip = 'ESP32-S3'; }, /unsupported chip/);
    bad((m) => { m.version = '  '; }, /no version/);
    bad((m) => { m.flash.mode = 'spi'; }, /flash mode/);
    bad((m) => { m.flash.freq = '99m'; }, /flash frequency/);
    bad((m) => { m.flash.size = '4GB'; }, /flash size/);
    bad((m) => { m.parts = []; }, /no firmware parts/);
    bad((m) => { m.parts[0].path = '../evil.bin'; }, /invalid part path/);
    bad((m) => { m.parts[0].path = '/abs.bin'; }, /invalid part path/);
    bad((m) => { m.parts[0].sha256 = 'xyz'; }, /invalid sha256/);
    bad((m) => { m.parts[0].offset = -1; }, /invalid offset/);
    bad((m) => { m.parts[0].size = 0; }, /invalid size/);
    // Overlapping parts: partition table inside the bootloader.
    bad((m) => { m.parts[1].offset = 2; }, /overlaps/);
    bad((m) => { m.parts[3].offset = 0x3fffff; }, /past the 4MB flash/);
    bad((m) => {
        m.parts = m.parts.filter((p) => p.offset !== 0);
    }, /offset 0/);
    // The fixed four-part layout is a safety boundary: no part may move into
    // NVS, be renamed, be appended, or grow past its partition.
    bad((m) => { m.parts[1].offset = 0x9000; }, /unexpected firmware layout/);
    bad((m) => { m.parts[2].path = 'partition-table.bin'; }, /unexpected firmware layout/);
    bad((m) => {
        m.parts.push({ path: 'extra.bin', offset: 0x9000, size: 4, sha256: 'a'.repeat(64) });
    }, /expected 4 parts, got 5/);
    bad((m) => { m.parts[1].size = 0x1001; }, /past its partition end/);
    bad((m) => { m.parts[3].size = 0x1a0001; }, /past its partition end/);
});

test('parseFlashSize understands KB and MB strings only', () => {
    assert.equal(parseFlashSize('4MB'), 4 * 1024 * 1024);
    assert.equal(parseFlashSize('512KB'), 512 * 1024);
    assert.throws(() => parseFlashSize('4'), /invalid flash size/);
    assert.throws(() => parseFlashSize('zero'), /invalid flash size/);
});

test('verifyFirmwareParts checks presence, length and sha256', async () => {
    const { manifest, files } = sample();
    assert.equal(await verifyFirmwareParts(manifest, files), true);
    assert.equal(await verifyFirmwareParts(manifest, new Map(Object.entries(files))), true);
    assert.equal(await sha256Hex(files['bootloader.bin']), hex(files['bootloader.bin']));

    await assert.rejects(() => verifyFirmwareParts(manifest, { ...files, 'bootloader.bin': null }),
        /missing firmware file: bootloader/);
    const short = { ...files, 'bootloader.bin': files['bootloader.bin'].slice(0, 2) };
    await assert.rejects(() => verifyFirmwareParts(manifest, short), /expected 4 bytes, got 2/);
    const tampered = { ...files, 'bootloader.bin': bytesOf(0xe9, 1, 2, 4) };
    await assert.rejects(() => verifyFirmwareParts(manifest, tampered), /SHA-256 mismatch for bootloader/);
    await assert.rejects(() => verifyFirmwareParts(manifest, { ...files, 'bootloader.bin': 'nope' }),
        /not a byte array/);
});

test('buildFirmwareFlashRequest maps each verified part to its flash address', () => {
    const { manifest, files } = sample();
    const request = buildFirmwareFlashRequest(manifest, files);
    assert.deepEqual(request.map((entry) => entry.address), [0x0, 0x8000, 0xf000, 0x20000]);
    assert.equal(request[0].data, files['bootloader.bin']);
    assert.equal(request[3].data, files['elrshelper.bin']);
    assert.throws(() => buildFirmwareFlashRequest(manifest, { ...files, 'elrshelper.bin': undefined }),
        /missing firmware file/);
});

test('assertSupportedChip accepts ESP32-C3 descriptions and rejects others', () => {
    assert.equal(assertSupportedChip('ESP32-C3 (QFN32) (revision v0.4)'), 'ESP32-C3 (QFN32) (revision v0.4)');
    assert.equal(assertSupportedChip('ESP32-C3'), 'ESP32-C3');
    assert.equal(assertSupportedChip('ESP32-C3 AZ (QFN32) (revision v0.4)'), 'ESP32-C3 AZ (QFN32) (revision v0.4)');
    assert.equal(assertSupportedChip('ESP8685 (QFN28) (revision v0.4)'), 'ESP8685 (QFN28) (revision v0.4)');
    assert.equal(assertSupportedChip('ESP8686 (QFN24) (revision v0.3)'), 'ESP8686 (QFN24) (revision v0.3)');
    assert.equal(assertSupportedChip('esp32-c3 (qfn32)'), 'esp32-c3 (qfn32)');
    assert.throws(() => assertSupportedChip('ESP8685X'), /unsupported chip/);
    assert.throws(() => assertSupportedChip('ESP32-S3 (QFN56)'), /unsupported chip.*ESP32-S3/);
    assert.throws(() => assertSupportedChip('ESP32-C6'), /unsupported chip/);
    assert.throws(() => assertSupportedChip('ESP32'), /unsupported chip/);
    assert.throws(() => assertSupportedChip(undefined), /unsupported chip/);
});

test('overallProgress weights per-file progress by part size', () => {
    const parts = [{ size: 100 }, { size: 300 }];
    assert.equal(overallProgress(parts, 0, 0, 100), 0);
    assert.equal(overallProgress(parts, 0, 50, 100), 0.125);
    assert.equal(overallProgress(parts, 1, 150, 300), 0.625);
    assert.equal(overallProgress(parts, 1, 300, 300), 1);
    assert.equal(overallProgress(parts, 1, 999, 300), 1);
    assert.equal(overallProgress([], 0, 1, 2), 0);
});

test('flashFirmware writes all parts in order and resets the board', async () => {
    const { manifest, files } = sample();
    const calls = [];
    const stages = [];
    const progress = [];
    const logs = [];
    class FakeTransport {
        constructor(port, skip) { calls.push(['transport', port, skip]); }
        async disconnect() { calls.push(['disconnect']); }
    }
    class FakeLoader {
        constructor(options) {
            calls.push(['loader', options.baudrate]);
            this.options = options;
        }
        async main() { calls.push(['main']); return 'ESP32-C3 (QFN32) (revision v0.4)'; }
        async writeFlash(options) {
            calls.push(['writeFlash', options]);
            options.reportProgress(0, 5, 10);
            options.reportProgress(3, 8, 8);
        }
        async after(mode) { calls.push(['after', mode]); }
    }
    const chip = await flashFirmware(manifest, files, {
        requestPort: async () => 'fake-port',
        loadEsptool: async () => ({ ESPLoader: FakeLoader, Transport: FakeTransport }),
        onStage: (stage) => stages.push(stage),
        onProgress: (fraction) => progress.push(fraction),
        onLog: (line) => logs.push(line),
    });
    assert.match(chip, /ESP32-C3/);
    assert.deepEqual(stages, ['connecting', 'writing', 'resetting', 'done']);
    assert.deepEqual(calls.slice(0, 4).map((c) => c[0]), ['transport', 'loader', 'main', 'writeFlash']);
    const write = calls.find((c) => c[0] === 'writeFlash')[1];
    assert.equal(write.flashMode, 'dio');
    assert.equal(write.flashFreq, '80m');
    assert.equal(write.flashSize, '4MB');
    assert.equal(write.eraseAll, false);
    assert.equal(write.compress, true);
    assert.deepEqual(write.fileArray.map((f) => f.address), [0x0, 0x8000, 0xf000, 0x20000]);
    assert.equal(write.fileArray[3].data, files['elrshelper.bin']);
    assert.deepEqual(calls.slice(4).map((c) => c[0]), ['after', 'disconnect']);
    assert.equal(calls[4][1], 'hard_reset');
    // index 0 of 4 parts at 50% and the last part at 100%.
    assert.equal(progress[0] > 0 && progress[0] < 1, true);
    assert.equal(progress[progress.length - 1], 1);
    assert.ok(logs.some((line) => /connected: ESP32-C3/.test(line)));
});

test('flashFirmware refuses a non-ESP32-C3 chip before writing', async () => {
    const { manifest, files } = sample();
    const calls = [];
    class FakeTransport { async disconnect() { calls.push('disconnect'); } }
    class FakeLoader {
        async main() { calls.push('main'); return 'ESP32-S3 (QFN56)'; }
        async writeFlash() { calls.push('writeFlash'); }
        async after() { calls.push('after'); }
    }
    await assert.rejects(() => flashFirmware(manifest, files, {
        requestPort: async () => 'fake-port',
        loadEsptool: async () => ({ ESPLoader: FakeLoader, Transport: FakeTransport }),
    }), /unsupported chip/);
    assert.deepEqual(calls, ['main', 'disconnect']);
});

test('flashFirmware rejects a tampered image before opening the serial port', async () => {
    const { manifest, files } = sample();
    let opened = 0;
    const tampered = { ...files, 'bootloader.bin': bytesOf(0, 0, 0, 0) };
    await assert.rejects(() => flashFirmware(manifest, tampered, {
        requestPort: async () => { opened++; return 'port'; },
    }), /SHA-256 mismatch/);
    assert.equal(opened, 0);
});

test('flashFirmware rejects a manifest outside the fixed layout before touching serial', async () => {
    const { manifest, files } = sample();
    const widened = structuredClone(manifest);
    widened.parts.push({
        path: 'extra.bin', offset: 0x9000, size: 4, sha256: hex(bytesOf(1, 2, 3, 4)),
    });
    let opened = 0;
    await assert.rejects(() => flashFirmware(widened, files, {
        requestPort: async () => { opened++; return 'port'; },
    }), /unexpected firmware layout/);
    assert.equal(opened, 0);
});

test('flashFirmware reports missing WebSerial clearly', async () => {
    const { manifest, files } = sample();
    await assert.rejects(() => flashFirmware(manifest, files, {}), /WebSerial is unavailable/);
});
