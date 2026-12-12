import test from 'node:test';
import assert from 'node:assert/strict';

import {
    ASSETS_ADDRESS,
    ASSETS_CAPACITY,
    assertFits,
    buildFlashRequest,
} from '../js/flash.js';

test('assets partition constants match the firmware layout', () => {
    assert.equal(ASSETS_ADDRESS, 0x360000);
    assert.equal(ASSETS_CAPACITY, 0xa0000);
    // ota_1 ends where assets begins, and assets ends at the 4 MB top.
    assert.equal(0x1c0000 + 0x1a0000, ASSETS_ADDRESS);
    assert.equal(ASSETS_ADDRESS + ASSETS_CAPACITY, 0x400000);
});

test('the request writes exactly one image at the assets offset', () => {
    const bytes = new Uint8Array(1024);
    const files = buildFlashRequest(bytes);
    assert.equal(files.length, 1);
    assert.equal(files[0].address, ASSETS_ADDRESS);
    assert.equal(files[0].data, bytes);
});

test('an oversized container is rejected with the overflow in KB', () => {
    const big = new Uint8Array(ASSETS_CAPACITY + 2048);
    assert.throws(() => assertFits(big), /2 KB over/);
});

test('an empty container is rejected', () => {
    assert.throws(() => assertFits(new Uint8Array(0)), /empty/);
    assert.throws(() => assertFits(null), /empty/);
});

test('exactly full capacity is allowed', () => {
    const full = new Uint8Array(ASSETS_CAPACITY);
    assert.equal(assertFits(full), ASSETS_CAPACITY);
});
