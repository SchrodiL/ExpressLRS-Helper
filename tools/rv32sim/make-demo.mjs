#!/usr/bin/env node
/*
 * Build demo.html: a single-file, zero-dependency offline page that runs the
 * prebuilt RV32IMC firmware ELF in the browser and paints its real panel.
 *
 *   node tools/rv32sim/make-demo.mjs
 *
 * The ES module core is inlined (exports stripped) so the page works when
 * opened directly from disk (file://), where module imports are CORS-blocked.
 * For integration into the editor preview, import rv32.js as a normal ES module
 * instead of copying this generated file.
 */
import { readFileSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const root = resolve(here, '..', '..');
const corePath = join(here, 'rv32.js');
const elfPath = join(here, 'prebuilt', 'ui-monitor-200ms.elf');
const outPath = join(here, 'demo.html');

let core = readFileSync(corePath, 'utf8');
core = core.replace(/^export default RV32;\s*$/m, '');
core = core.replace(/^export /gm, '');
if (/^\s*(import|export)\s/m.test(core)) throw new Error('unexpected module syntax left in core');
if (core.includes('</script')) throw new Error('core contains </script>');

const elf = readFileSync(elfPath);
const elfB64 = elf.toString('base64');
const sha = createHash('sha256').update(elf).digest('hex').slice(0, 16);

const page = `<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>RV32IMC firmware UI - offline CPU prototype</title>
<style>
  :root { color-scheme: dark; }
  * { box-sizing: border-box; }
  body { margin: 0; min-height: 100vh; display: grid; place-items: center;
         background: #0b0d10; color: #e8eaf0;
         font: 15px/1.5 ui-monospace, SFMono-Regular, Menlo, Consolas, monospace; }
  main { width: min(760px, 94vw); padding: 28px 0; }
  h1 { margin: 0 0 6px; font-size: 20px; letter-spacing: .01em; }
  p { margin: 0 0 18px; color: #98a2b3; max-width: 68ch; }
  .frame { background: #171a20; border: 1px solid #2b313c; border-radius: 10px;
           padding: 14px; display: grid; place-items: center; }
  canvas { width: 100%; max-width: 480px; aspect-ratio: 240 / 135; height: auto;
           image-rendering: pixelated; border-radius: 4px; background: #000; }
  .bar { display: flex; flex-wrap: wrap; align-items: center; gap: 12px;
         margin-top: 14px; color: #b7c0cf; font-size: 13px; }
  #stats { flex: 1 1 320px; }
  button { font: inherit; color: #0b0d10; background: #fb7a36; border: 0;
           border-radius: 6px; padding: 7px 13px; cursor: pointer; font-weight: 600; }
  button:hover { filter: brightness(1.08); }
  .note { margin-top: 18px; padding-top: 14px; border-top: 1px solid #222832;
          color: #7f8a9b; font-size: 12px; }
  code { color: #c9d2e1; }
</style>
</head>
<body>
<main>
  <h1>Real firmware UI, executed instruction by instruction</h1>
  <p>This page runs a bare-metal RV32IMC ELF built from the real firmware UI
     sources (14 translation units plus the wasm simulator host stubs) in a
     small JavaScript CPU interpreter. No WebAssembly, network, or dependencies.</p>
  <div class="frame"><canvas id="screen" width="240" height="135"></canvas></div>
  <div class="bar">
    <div id="stats">running...</div>
    <button id="rerun" type="button">Run again</button>
  </div>
  <div class="note">Artifact: <code>prebuilt/ui-monitor-200ms.elf</code>
    (<code>sha256:${sha}...</code>). Virtual time 200 ms, passive bridge monitor
    mode, 240x135 RGB565 panel read back from the firmware's
    <code>esp_lcd_panel_draw_bitmap</code> stub.</div>
</main>
<script type="module">
/* ===== rv32.js core (inlined; exports stripped) ===== */
${core}
/* ===== offline demo driver ===== */
const ELF_BASE64 = "${elfB64}";
const ELF_BYTES = Uint8Array.from(atob(ELF_BASE64), (c) => c.charCodeAt(0));
const W = 240, H = 135, FRAME_BYTES = W * H * 2;
const canvas = document.getElementById('screen');
const stats = document.getElementById('stats');
const ctx = canvas.getContext('2d');

function runDemo() {
  try {
    const sim = new RV32();
    const elf = sim.loadElf(ELF_BYTES);
    const t0 = performance.now();
    let total = 0;
    while (!sim.halted && total < 20000000) {
      const n = sim.run(250000);
      total += n;
      if (n === 0) break;
    }
    const ms = performance.now() - t0;
    if (sim.haltReason !== 'ebreak') throw new Error('unexpected halt: ' + sim.haltReason);

    const call = (name) => {
      const r = sim.callFunction(elf.symbols.get(name), [], { maxSteps: 100000 });
      if (r.haltReason !== 'returned') throw new Error(name + ' did not return: ' + r.haltReason);
      return r.value >>> 0;
    };
    const now = call('sim_now');
    const pushes = call('panel_pushes');
    const scene = call('sim_scene');
    const monitor = call('sim_monitor_mode');
    const panelPtr = call('panel_fb');
    const bytes = sim.readBytes(panelPtr, FRAME_BYTES);
    const img = ctx.createImageData(W, H);
    for (let i = 0, j = 0; i < bytes.length; i += 2, j += 4) {
      const c = bytes[i] | (bytes[i + 1] << 8);
      img.data[j] = (c >>> 11) << 3;
      img.data[j + 1] = ((c >>> 5) & 0x3f) << 2;
      img.data[j + 2] = (c & 0x1f) << 3;
      img.data[j + 3] = 255;
    }
    ctx.putImageData(img, 0, 0);
    stats.textContent =
      'halt=ebreak | scene=' + scene + ' | monitor=' + monitor + ' | t=' + now +
      ' ms | panel pushes=' + pushes + ' | ' + total.toLocaleString() +
      ' instructions in ' + ms.toFixed(1) + ' ms (' + (total / ms / 1000).toFixed(1) +
      ' M instr/s)';
  } catch (err) {
    stats.textContent = 'Error: ' + (err && err.message ? err.message : String(err));
    console.error(err);
  }
}
document.getElementById('rerun').addEventListener('click', runDemo);
runDemo();
</script>
</body>
</html>
`;

writeFileSync(outPath, page);
console.log(`wrote ${outPath} (${Buffer.byteLength(page)} bytes, embedded ELF sha256:${sha}...)`);
