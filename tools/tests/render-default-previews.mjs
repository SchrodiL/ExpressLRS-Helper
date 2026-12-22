/*
 * Render the built-in ELRS theme with the real firmware ELF and write the
 * clean page screenshots used by the theme editor before the simulator finishes
 * its first firmware capture (tools/simulator/previews/*.png).
 *
 * Usage:
 *   node tools/tests/render-default-previews.mjs
 *
 * The same page-capture helper as the editor waits for every page dissolve to
 * settle, so the PNGs contain no orange frontier particles. Re-run this after
 * changing the firmware UI or the default theme model.
 */

import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { deflateSync } from 'node:zlib';

const here = dirname(fileURLToPath(import.meta.url));
const repo = resolve(here, '..', '..');
const simRoot = join(repo, 'tools', 'simulator');
const outDir = join(simRoot, 'previews');

const { Rv32Simulator } = await import(pathToFileURL(join(simRoot, 'js', 'rv32-simulator.js')).href);
const { createThemeModel, QUICK_PAGE_COUNT, PANEL_W, PANEL_H } =
  await import(pathToFileURL(join(simRoot, 'js', 'theme.js')).href);
const { enterSettingsMode, firmwareSceneId, pressAndSettlePage } =
  await import(pathToFileURL(join(simRoot, 'js', 'page-capture.js')).href);

const elf = new Uint8Array(readFileSync(join(simRoot, 'vendor', 'ui.rv32.elf')));

function rgb565ToRgba(pixels) {
  const out = Buffer.alloc(pixels.length * 4);
  for (let i = 0; i < pixels.length; i++) {
    const v = pixels[i];
    const r = (v >> 11) & 0x1f;
    const g = (v >> 5) & 0x3f;
    const b = v & 0x1f;
    const o = i * 4;
    out[o] = (r << 3) | (r >> 2);
    out[o + 1] = (g << 2) | (g >> 4);
    out[o + 2] = (b << 3) | (b >> 2);
    out[o + 3] = 255;
  }
  return out;
}

const CRC_TABLE = new Uint32Array(256);
for (let n = 0; n < 256; n++) {
  let c = n;
  for (let k = 0; k < 8; k++) c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
  CRC_TABLE[n] = c >>> 0;
}
function crc32(bytes) {
  let c = 0xffffffff;
  for (const byte of bytes) c = CRC_TABLE[(c ^ byte) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}
function chunk(type, data) {
  const length = Buffer.alloc(4);
  length.writeUInt32BE(data.length, 0);
  const body = Buffer.concat([Buffer.from(type, 'ascii'), data]);
  const crc = Buffer.alloc(4);
  crc.writeUInt32BE(crc32(body), 0);
  return Buffer.concat([length, body, crc]);
}
function encodePng(pixels, width, height) {
  const rgba = rgb565ToRgba(pixels);
  const stride = width * 4;
  const raw = Buffer.alloc((stride + 1) * height);
  for (let y = 0; y < height; y++) {
    raw[y * (stride + 1)] = 0; // filter: none
    rgba.copy(raw, y * (stride + 1) + 1, y * stride, (y + 1) * stride);
  }
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(width, 0);
  ihdr.writeUInt32BE(height, 4);
  ihdr[8] = 8;   // bit depth
  ihdr[9] = 6;   // colour type: RGBA
  ihdr[10] = 0;  // deflate
  ihdr[11] = 0;  // adaptive filtering
  ihdr[12] = 0;  // no interlace
  return Buffer.concat([
    Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
    chunk('IHDR', ihdr),
    chunk('IDAT', deflateSync(raw, { level: 9 })),
    chunk('IEND', Buffer.alloc(0)),
  ]);
}

function hashPixels(pixels) {
  let h = 2166136261;
  for (const v of pixels) {
    h ^= v;
    h = Math.imul(h, 16777619);
  }
  return h >>> 0;
}

const model = createThemeModel();
const sim = Rv32Simulator.fromBytes(elf);
sim.boot(model.buildContainer());
sim.step(1400);
if (!enterSettingsMode(sim)) {
  throw new Error('firmware did not enter settings mode');
}
if (firmwareSceneId(sim, QUICK_PAGE_COUNT) !== 'device') {
  throw new Error('firmware did not settle on the device page');
}

const captures = new Map();
captures.set('device', sim.readPanel());
for (let i = 0; i < QUICK_PAGE_COUNT; i++) {
  if (!pressAndSettlePage(sim, 'right')) {
    throw new Error(`page transition ${i} did not settle`);
  }
  const scene = firmwareSceneId(sim, QUICK_PAGE_COUNT);
  if (!scene || scene === 'device') {
    throw new Error(`unexpected scene after transition ${i}: ${scene}`);
  }
  if (captures.has(scene)) throw new Error(`duplicate scene capture: ${scene}`);
  const panel = sim.readPanel();
  const framebuffer = sim.readFramebuffer();
  for (let p = 0; p < panel.length; p++) {
    if (panel[p] !== framebuffer[p]) {
      throw new Error(`unclean panel after settling ${scene}`);
    }
  }
  captures.set(scene, panel);
}

const expected = ['device', ...Array.from({ length: QUICK_PAGE_COUNT }, (_, i) => `quick${i}`)];
for (const scene of expected) {
  if (!captures.has(scene)) throw new Error(`missing page capture: ${scene}`);
}

mkdirSync(outDir, { recursive: true });
const hashes = new Set();
for (const scene of expected) {
  const file = join(outDir, `${scene}.png`);
  const png = encodePng(captures.get(scene), PANEL_W, PANEL_H);
  writeFileSync(file, png);
  hashes.add(hashPixels(captures.get(scene)));
  console.log(`${scene}.png ${png.length} bytes`);
}
if (hashes.size !== expected.length) {
  throw new Error('captured pages are not all distinct');
}
console.log(`wrote ${expected.length} clean default previews to ${outDir}`);
