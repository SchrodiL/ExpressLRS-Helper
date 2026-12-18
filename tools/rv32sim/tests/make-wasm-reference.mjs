#!/usr/bin/env node
/*
 * Regenerate tests/reference-panel-200ms.bin from the committed wasm simulator
 * (tools/simulator/vendor/ui.wasm).  The bare-metal RV32IMC build running in
 * rv32.js must reproduce these exact 64,800 RGB565 bytes after sim_boot() and
 * sim_run(200).
 *
 *   node tools/rv32sim/tests/make-wasm-reference.mjs
 */
import { readFileSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const root = resolve(here, '..', '..', '..');
const wasmPath = join(root, 'tools', 'simulator', 'vendor', 'ui.wasm');

class Budget extends Error {}
const imports = {
  env: {
    js_yield() { throw new Budget('yield'); },
  },
  wasi_snapshot_preview1: new Proxy({}, {
    get(_t, name) {
      if (name === 'proc_exit') return () => { throw new Budget('exit'); };
      return () => 0;
    },
  }),
};

const { instance } = await WebAssembly.instantiate(readFileSync(wasmPath), imports);
const ex = instance.exports;
ex.sim_boot();
const sp = ex.__stack_pointer.value;
try {
  ex.sim_run(200);
} catch (e) {
  if (!(e instanceof Budget)) throw e;
} finally {
  ex.__stack_pointer.value = sp; // the wasm host's throw unwinds without restoring SP
}

const W = 240, H = 135, BYTES = W * H * 2;
const panel = Buffer.from(new Uint8Array(ex.memory.buffer, ex.panel_fb(), BYTES));
const fb = Buffer.from(new Uint8Array(ex.memory.buffer, ex.sim_fb(), BYTES));
if (!panel.equals(fb)) throw new Error('wasm panel_fb() != sim_fb()');
const out = join(here, 'reference-panel-200ms.bin');
writeFileSync(out, panel);
const sha256 = createHash('sha256').update(panel).digest('hex');
console.log(JSON.stringify({
  wasm: 'tools/simulator/vendor/ui.wasm',
  wasmSha256: createHash('sha256').update(readFileSync(wasmPath)).digest('hex').slice(0, 16),
  now: ex.sim_now(), pushes: ex.panel_pushes(), scene: ex.sim_scene(),
  monitor: ex.sim_monitor_mode(), bytes: BYTES, sha256,
}, null, 2));
console.log(`wrote ${out}`);
