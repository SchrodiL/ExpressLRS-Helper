import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { Rv32Simulator } from '../js/rv32-simulator.js';
import { createThemeModel, QUICK_PAGE_COUNT } from '../js/theme.js';
import {
  enterSettingsMode,
  firmwareSceneId,
  pressAndSettlePage,
} from '../js/page-capture.js';

const elf = new Uint8Array(readFileSync(fileURLToPath(
  new URL('../vendor/ui.rv32.elf', import.meta.url),
)));

function hashPixels(pixels) {
  let h = 2166136261;
  for (const v of pixels) {
    h ^= v;
    h = Math.imul(h, 16777619);
  }
  return h >>> 0;
}

test('page capture waits for every dissolve and matches the clean framebuffer', () => {
  const sim = Rv32Simulator.fromBytes(elf);
  sim.boot(createThemeModel().buildContainer());
  sim.step(1400);
  assert.equal(enterSettingsMode(sim), true);
  assert.equal(firmwareSceneId(sim, QUICK_PAGE_COUNT), 'device');
  assert.deepEqual(sim.readPanel(), sim.readFramebuffer());

  const captured = new Map([['device', sim.readPanel()]]);
  for (let i = 0; i < QUICK_PAGE_COUNT; i++) {
    assert.equal(pressAndSettlePage(sim, 'right'), true,
      `transition ${i} did not settle`);
    assert.equal(sim.ex.sim_slide_active(), 0);
    const scene = firmwareSceneId(sim, QUICK_PAGE_COUNT);
    assert.match(scene ?? '', /^quick[0-5]$/);
    assert.equal(captured.has(scene), false, `duplicate capture of ${scene}`);
    // The panel is only equal to the firmware framebuffer once the dissolve has
    // pushed the complete target page, not the old page plus orange edge specks.
    const panel = sim.readPanel();
    assert.deepEqual(panel, sim.readFramebuffer(), `${scene} captured mid-transition`);
    captured.set(scene, panel);
  }

  const expected = ['device', ...Array.from({ length: QUICK_PAGE_COUNT }, (_, i) => `quick${i}`)];
  assert.deepEqual([...captured.keys()].sort(), [...expected].sort());
  const hashes = new Set([...captured.values()].map(hashPixels));
  assert.equal(hashes.size, expected.length, 'captured pages are not all distinct');
});
