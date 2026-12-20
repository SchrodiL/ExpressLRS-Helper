/*
 * Nearest-colour quantization with optional Floyd-Steinberg dithering.
 * Palette entries and lookups are RGB565; indices are one byte per pixel.
 */

import { rgb565, rgb565ToRgb } from './color.js';

function clampByte(value) {
  return Math.max(0, Math.min(255, Math.round(value)));
}

/**
 * Map every pixel to the nearest palette entry.
 *
 * `imageData` is an ImageData-like {width, height, data} with RGBA bytes.
 * Returns a Uint8Array of indices, each strictly below palette.length.
 */
export function quantize(imageData, palette, options = {}) {
  if (!imageData || !imageData.data) throw new TypeError('imageData is required');
  const pal =
    palette instanceof Uint16Array ? palette : Uint16Array.from(palette ?? []);
  if (pal.length === 0) throw new Error('palette must not be empty');
  if (pal.length > 256) throw new Error('palette cannot exceed 256 entries');

  const width = Math.max(0, imageData.width | 0);
  const height = Math.max(0, imageData.height | 0);
  const pixels = Math.min(width * height, Math.floor(imageData.data.length / 4));
  const data = imageData.data;
  const indices = new Uint8Array(width * height);
  if (pixels === 0) return indices;

  const palR = new Uint8Array(pal.length);
  const palG = new Uint8Array(pal.length);
  const palB = new Uint8Array(pal.length);
  for (let i = 0; i < pal.length; i++) {
    [palR[i], palG[i], palB[i]] = rgb565ToRgb(pal[i]);
  }

  // Cache nearest lookups by RGB565 key; the screen is naturally repetitive.
  const cache = new Int16Array(65536).fill(-1);
  function nearest(r, g, b) {
    const key = rgb565(r, g, b);
    const cached = cache[key];
    if (cached >= 0) return cached;
    let best = 0;
    let bestDistance = Infinity;
    for (let i = 0; i < pal.length; i++) {
      const dr = palR[i] - r;
      const dg = palG[i] - g;
      const db = palB[i] - b;
      const distance = dr * dr + dg * dg + db * db;
      if (distance < bestDistance) {
        bestDistance = distance;
        best = i;
      }
    }
    cache[key] = best;
    return best;
  }

  if (!options.dither) {
    for (let p = 0; p < pixels; p++) {
      const o = p * 4;
      indices[p] = nearest(data[o], data[o + 1], data[o + 2]);
    }
    return indices;
  }

  // Floyd-Steinberg error diffusion in 8-bit RGB.
  let currentR = new Float32Array(width + 2);
  let currentG = new Float32Array(width + 2);
  let currentB = new Float32Array(width + 2);
  let nextR = new Float32Array(width + 2);
  let nextG = new Float32Array(width + 2);
  let nextB = new Float32Array(width + 2);

  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const p = y * width + x;
      if (p >= pixels) break;
      const o = p * 4;
      const slot = x + 1;
      const r = clampByte(data[o] + currentR[slot]);
      const g = clampByte(data[o + 1] + currentG[slot]);
      const b = clampByte(data[o + 2] + currentB[slot]);

      const index = nearest(r, g, b);
      indices[p] = index;

      const errR = r - palR[index];
      const errG = g - palG[index];
      const errB = b - palB[index];
      currentR[slot + 1] += (errR * 7) / 16;
      currentG[slot + 1] += (errG * 7) / 16;
      currentB[slot + 1] += (errB * 7) / 16;
      nextR[slot - 1] += (errR * 3) / 16;
      nextG[slot - 1] += (errG * 3) / 16;
      nextB[slot - 1] += (errB * 3) / 16;
      nextR[slot] += (errR * 5) / 16;
      nextG[slot] += (errG * 5) / 16;
      nextB[slot] += (errB * 5) / 16;
      nextR[slot + 1] += errR / 16;
      nextG[slot + 1] += errG / 16;
      nextB[slot + 1] += errB / 16;
    }

    const swapR = currentR;
    const swapG = currentG;
    const swapB = currentB;
    currentR = nextR;
    currentG = nextG;
    currentB = nextB;
    nextR = swapR;
    nextG = swapG;
    nextB = swapB;
    nextR.fill(0);
    nextG.fill(0);
    nextB.fill(0);
  }

  return indices;
}
