// Golden-image parity: the editor raster must reproduce the firmware's own
// drawing output byte for byte. expected/script.rgb565 is produced by
// tools/tests/golden/run_golden.ps1, which renders tools/tests/golden/script.txt
// through the real main/v2/v2_display.c on the host.
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, resolve } from 'node:path';

import { createRaster } from '../js/raster.js';
import { loadScript, runScript, toRgb565Bytes } from '../js/script-runner.js';

const here = dirname(fileURLToPath(import.meta.url));
const scriptPath = resolve(here, '../../tests/golden/script.txt');
const expectedPath = resolve(here, '../../tests/golden/expected/script.rgb565');

test('editor raster matches the firmware framebuffer byte for byte', () => {
    const expected = readFileSync(expectedPath);

    const raster = createRaster(240, 135);
    runScript(raster, loadScript(scriptPath));
    const actual = toRgb565Bytes(raster);

    assert.equal(actual.length, expected.length,
        `framebuffer size ${actual.length} != expected ${expected.length}`);

    for (let i = 0; i < actual.length; i++) {
        if (actual[i] !== expected[i]) {
            const pixel = Math.floor(i / 2);
            const x = pixel % 240;
            const y = Math.floor(pixel / 240);
            assert.fail(
                `pixel mismatch at (${x},${y}) byte ${i}: ` +
                `editor 0x${actual[i].toString(16)} vs firmware 0x${expected[i].toString(16)}`);
        }
    }
});
