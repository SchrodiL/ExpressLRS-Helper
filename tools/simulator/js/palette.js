/*
 * Median-cut palette generation for the theme editor.
 *
 * Palette entries are RGB565 values and the histogram has at most 65536 bins.
 * The quantizer, RLE codec and RGB565 helpers live in sibling modules; they
 * are re-exported here so palette.js stays the single import surface.
 */

import { expand5, expand6, rgb565 } from './color.js';

export { rgb565, rgb565ToRgb } from './color.js';
export { quantize } from './quantize.js';
export { rleDecode, rleEncode } from './rle.js';

function channelRanges(colors) {
  const ranges = { rMin: 31, rMax: 0, gMin: 63, gMax: 0, bMin: 31, bMax: 0 };
  for (const color of colors) {
    const r = (color >>> 11) & 0x1f;
    const g = (color >>> 5) & 0x3f;
    const b = color & 0x1f;
    if (r < ranges.rMin) ranges.rMin = r;
    if (r > ranges.rMax) ranges.rMax = r;
    if (g < ranges.gMin) ranges.gMin = g;
    if (g > ranges.gMax) ranges.gMax = g;
    if (b < ranges.bMin) ranges.bMin = b;
    if (b > ranges.bMax) ranges.bMax = b;
  }
  return ranges;
}

function rangeCost(ranges) {
  // Scale the 5/6/5 channel ranges to comparable 8-bit spans.
  return Math.max(
    (ranges.rMax - ranges.rMin) * 8,
    (ranges.gMax - ranges.gMin) * 4,
    (ranges.bMax - ranges.bMin) * 8,
  );
}

function makeBox(colors, histogram) {
  let count = 0;
  for (const color of colors) count += histogram[color];
  const ranges = channelRanges(colors);
  return { colors, count, ranges, cost: rangeCost(ranges) };
}

function channelOf(ranges) {
  const rSpan = (ranges.rMax - ranges.rMin) * 8;
  const gSpan = (ranges.gMax - ranges.gMin) * 4;
  const bSpan = (ranges.bMax - ranges.bMin) * 8;
  if (rSpan >= gSpan && rSpan >= bSpan) return 'r';
  return gSpan >= bSpan ? 'g' : 'b';
}

function component(color, channel) {
  if (channel === 'r') return (color >>> 11) & 0x1f;
  if (channel === 'g') return (color >>> 5) & 0x3f;
  return color & 0x1f;
}

function splitBox(box, histogram) {
  const channel = channelOf(box.ranges);
  const sorted = box.colors
    .slice()
    .sort((a, b) => component(a, channel) - component(b, channel));

  // Split at the weighted median so each half carries a similar pixel count.
  const half = box.count / 2;
  let accumulated = 0;
  let cut = sorted.length - 1;
  for (let i = 0; i < sorted.length - 1; i++) {
    accumulated += histogram[sorted[i]];
    if (accumulated >= half) {
      cut = i + 1;
      break;
    }
  }

  return [
    makeBox(sorted.slice(0, cut), histogram),
    makeBox(sorted.slice(cut), histogram),
  ];
}

function boxColor(box, histogram) {
  let r = 0;
  let g = 0;
  let b = 0;
  for (const color of box.colors) {
    const weight = histogram[color];
    r += ((color >>> 11) & 0x1f) * weight;
    g += ((color >>> 5) & 0x3f) * weight;
    b += (color & 0x1f) * weight;
  }
  const r5 = Math.round(r / box.count);
  const g6 = Math.round(g / box.count);
  const b5 = Math.round(b / box.count);
  return rgb565(expand5(r5), expand6(g6), expand5(b5));
}

function histogramOf(imageData) {
  const width = Math.max(0, imageData.width | 0);
  const height = Math.max(0, imageData.height | 0);
  const data = imageData.data;
  const pixels = Math.min(width * height, Math.floor(data.length / 4));
  const histogram = new Uint32Array(65536);
  const used = [];
  for (let p = 0; p < pixels; p++) {
    const o = p * 4;
    const color = rgb565(data[o], data[o + 1], data[o + 2]);
    if (histogram[color] === 0) used.push(color);
    histogram[color]++;
  }
  return { histogram, used };
}

/**
 * Median-cut palette generation. Returns 1..maxColors RGB565 values as a
 * Uint16Array. At least one entry is always returned, even for empty input.
 */
export function medianCut(imageData, maxColors = 256) {
  if (!imageData || !imageData.data) throw new TypeError('imageData is required');
  const limit = Math.max(1, Math.min(256, Math.floor(maxColors) || 1));
  const { histogram, used } = histogramOf(imageData);

  if (used.length === 0) return Uint16Array.of(0);
  if (used.length <= limit) return Uint16Array.from(used);

  const boxes = [makeBox(used, histogram)];
  while (boxes.length < limit) {
    let pick = -1;
    let best = 0;
    for (let i = 0; i < boxes.length; i++) {
      const box = boxes[i];
      if (box.colors.length > 1 && box.cost > best) {
        best = box.cost;
        pick = i;
      }
    }
    if (pick < 0) break;
    const [left, right] = splitBox(boxes[pick], histogram);
    boxes[pick] = left;
    boxes.push(right);
  }

  const palette = [];
  const seen = new Set();
  for (const box of boxes) {
    const color = boxColor(box, histogram);
    if (!seen.has(color)) {
      seen.add(color);
      palette.push(color);
    }
  }
  return Uint16Array.from(palette);
}
