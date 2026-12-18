/*
 * Theme model for the browser editor.
 *
 * The model is deliberately DOM-free so Node tests can drive it: it stores
 * RGBA ImageData-like objects and RGB565 colours, and uses raster.js for the
 * nearest-neighbour fit. app.js owns the canvas and file input.
 *
 * Background encoding matches main/v2/v2_theme.h:
 *   0xFF        no background
 *   0x00..0x7F  static image index
 *   0x80 | n    animation index n (0..0x7F)
 */

import {
  ASSET_FORMAT,
  ASSET_TYPE,
  THEME_BYTES,
  UI_STYLE,
  packContainer,
  packTheme,
} from './format.js';
import { writeU16, writeU32 } from './bytes.js';
import { medianCut } from './palette.js';
import { quantize } from './quantize.js';
import { rleEncode } from './rle.js';
import { BG, G3, ORANGE, PANEL, RED, WHITE, createRaster } from './raster.js';
import { rgb565 } from './color.js';

export const CAPACITY = 0xa0000;
export const PANEL_W = 240;
export const PANEL_H = 135;
export const NO_BG = 0xff;
export const FIT_MODES = Object.freeze(['cover', 'contain', 'stretch']);

/** Built-in quick carousel order from v2_ui.c. */
export const DEFAULT_PAGE_ORDER = Object.freeze([2, 1, 0, 3, 4, 5]);
export const QUICK_PAGE_COUNT = DEFAULT_PAGE_ORDER.length;
export const MAX_PAGE_ORDER = 16;
export const MAX_QUICK_ROWS = 8;
/* Rows per quick page, from main/v2/v2_ui.c's s_qk_pageN tables. */
export const QUICK_ROW_COUNTS = Object.freeze([3, 3, 3, 4, 5, 8]);

/*
 * scene_bg/scene_dim are indexed by the firmware's scene_t. The editor only
 * exposes reachable pages; the six quick pages share SC_QUICK (2) because the
 * firmware has one QUICK scene and swaps its rows per carousel page. The
 * forwarding-mode telemetry pages and About complete the firmware's scene list.
 */
export const SCENE_INDEX = Object.freeze({
  device: 0,
  model: 1,
  quick0: 2,
  quick1: 2,
  quick2: 2,
  quick3: 2,
  quick4: 2,
  quick5: 2,
  binding: 3,
  profile: 12,
  tlmLink: 16,
  tlmBattery: 17,
  tlmChannels: 18,
  tlmGps: 19,
  tlmAttitude: 20,
  tlmMonitor: 21,
  about: 22,
});

export const DEFAULT_COLORS = Object.freeze({
  bg: BG,
  panel: PANEL,
  accent: ORANGE,
  alert: RED,
  text: WHITE,
  textDim: G3,
});

/*
 * Palette for the ELRS radio-tool layout, from the official screenshots: dark
 * blue header bar, light page, blue accent for values and chips, orange for
 * warnings, dark ink for page text.
 *
 * The ELRS style is unusable with the classic black/orange palette (dark text
 * on a dark header), so choosing the layout also chooses this palette. There is
 * no colour picker in the editor yet, which is why switching layout has to set
 * the colours itself.
 */
export const ELRS_COLORS = Object.freeze({
  bg: rgb565(240, 242, 246),
  panel: rgb565(24, 66, 108),
  accent: rgb565(0, 106, 186),
  alert: rgb565(214, 96, 16),
  text: rgb565(26, 30, 36),
  textDim: rgb565(128, 134, 144),
});

export function paletteForStyle(uiStyle) {
  return uiStyle === UI_STYLE.elrs ? ELRS_COLORS : DEFAULT_COLORS;
}

/*
 * Built-in theme presets: a style, its complete palette and a motion profile.
 * Selecting one resets style, colours and motion together so the live preview
 * and the left-hand page thumbnails always agree with the chosen theme.
 */
export const THEME_PRESETS = Object.freeze([
  Object.freeze({
    id: 'elrs',
    nameKey: 'presetElrs',
    uiStyle: UI_STYLE.elrs,
    colors: ELRS_COLORS,
    animSpeed: 100,
    animCurve: 0,
  }),
  Object.freeze({
    id: 'classic',
    nameKey: 'presetClassic',
    uiStyle: UI_STYLE.classic,
    colors: DEFAULT_COLORS,
    animSpeed: 100,
    animCurve: 0,
  }),
  Object.freeze({
    id: 'topgun',
    nameKey: 'presetTopGun',
    uiStyle: UI_STYLE.elrs,
    colors: Object.freeze({
      bg: rgb565(0, 0, 0),
      panel: rgb565(18, 18, 20),
      accent: rgb565(255, 176, 0),
      alert: rgb565(255, 60, 60),
      text: rgb565(245, 245, 245),
      textDim: rgb565(150, 150, 150),
    }),
    animSpeed: 120,
    animCurve: 3,
  }),
  Object.freeze({
    id: 'nightops',
    nameKey: 'presetNightOps',
    uiStyle: UI_STYLE.elrs,
    colors: Object.freeze({
      bg: rgb565(4, 10, 14),
      panel: rgb565(10, 28, 36),
      accent: rgb565(80, 220, 160),
      alert: rgb565(255, 80, 80),
      text: rgb565(220, 245, 240),
      textDim: rgb565(110, 145, 155),
    }),
    animSpeed: 125,
    animCurve: 3,
  }),
  Object.freeze({
    id: 'amber',
    nameKey: 'presetAmber',
    uiStyle: UI_STYLE.classic,
    colors: Object.freeze({
      bg: rgb565(12, 8, 2),
      panel: rgb565(40, 26, 6),
      accent: rgb565(255, 190, 60),
      alert: rgb565(255, 80, 40),
      text: rgb565(255, 228, 170),
      textDim: rgb565(170, 130, 70),
    }),
    animSpeed: 100,
    animCurve: 0,
  }),
  Object.freeze({
    id: 'mono',
    nameKey: 'presetMono',
    uiStyle: UI_STYLE.elrs,
    colors: Object.freeze({
      bg: rgb565(255, 255, 255),
      panel: rgb565(18, 18, 18),
      accent: rgb565(190, 30, 30),
      alert: rgb565(220, 110, 0),
      text: rgb565(10, 10, 10),
      textDim: rgb565(95, 95, 95),
    }),
    animSpeed: 100,
    animCurve: 0,
  }),
]);

/** Which preset matches the current style, palette and motion, or null. */
export function presetForModel(model) {
  for (const preset of THEME_PRESETS) {
    if (preset.uiStyle !== model.uiStyle) continue;
    if (preset.animSpeed !== model.animSpeed || preset.animCurve !== model.animCurve) continue;
    const keys = Object.keys(preset.colors);
    if (keys.every((key) => preset.colors[key] === model.colors[key])) return preset.id;
  }
  return null;
}

/** Resolve a scene id to its firmware scene_t index. */
export function sceneIndexOf(sceneId) {
  const index = SCENE_INDEX[sceneId];
  if (index === undefined) throw new Error(`unknown scene: ${sceneId}`);
  return index;
}

/** Normalise a fit mode to one of cover/contain/stretch (default cover). */
export function normalizeFit(fit) {
  return FIT_MODES.includes(fit) ? fit : 'cover';
}

function clampByte(value, fallback = 0) {
  const number = Number(value);
  if (!Number.isFinite(number)) return fallback;
  return Math.max(0, Math.min(255, Math.trunc(number)));
}

function sanitizeName(name, fallback) {
  const text = String(name ?? '').replace(/[^\x20-\x7e]/g, '_').trim();
  return text.slice(0, 16) || fallback;
}

function copyImageData(imageData) {
  const width = Math.max(0, imageData.width | 0);
  const height = Math.max(0, imageData.height | 0);
  if (width === 0 || height === 0) throw new Error('imageData has no pixels');
  const needed = width * height * 4;
  if (!imageData.data || imageData.data.length < needed) {
    throw new Error('imageData is shorter than its dimensions');
  }
  return {
    width,
    height,
    data: new Uint8ClampedArray(imageData.data.slice(0, needed)),
  };
}

/**
 * Fit an RGBA image into the 240x135 panel with the same nearest-neighbour
 * rules as raster.blitRGBA(). The result is RGB565-quantised because that is
 * what the firmware displays.
 */
export function fitImageData(imageData, fit = 'cover') {
  const source = copyImageData(imageData);
  const raster = createRaster(PANEL_W, PANEL_H);
  raster.clear(0);
  raster.blitRGBA(source, { fit: normalizeFit(fit) });
  return raster.flush();
}

/**
 * Pack one 240x135 image as a PAL8_RLE ASSET_IMAGE entry: a little-endian
 * RGB565 palette followed by one 4-byte length-prefixed RLE frame. Flags carry
 * the actual palette size, as the firmware requires.
 */
export function packImageEntry(imageData, name) {
  const width = imageData.width | 0;
  const height = imageData.height | 0;
  const palette = medianCut(imageData, 256);
  const indices = quantize(imageData, palette, { dither: false });
  const stream = rleEncode(indices);
  const paletteBytes = palette.length * 2;
  const data = new Uint8Array(paletteBytes + 4 + stream.length);

  for (let i = 0; i < palette.length; i++) writeU16(data, i * 2, palette[i]);
  writeU32(data, paletteBytes, stream.length);
  data.set(stream, paletteBytes + 4);

  return {
    type: ASSET_TYPE.IMAGE,
    format: ASSET_FORMAT.PAL8_RLE,
    flags: palette.length,
    width,
    height,
    frameCount: 1,
    fpsX10: 0,
    name,
    data,
  };
}

function resolveAssignment(value) {
  if (value === null || value === undefined || value === NO_BG || value === -1) {
    return NO_BG;
  }
  if (typeof value === 'object') {
    if (value.animation !== undefined || value.anim !== undefined) {
      const index = Number(value.animation ?? value.anim);
      if (!Number.isInteger(index) || index < 0 || index > 0x7f) {
        throw new RangeError('animation index must be 0..127');
      }
      return 0x80 | index;
    }
    if (value.image !== undefined) {
      const index = Number(value.image);
      if (!Number.isInteger(index) || index < 0 || index > 0x7f) {
        throw new RangeError('image index must be 0..127');
      }
      return index;
    }
    throw new TypeError('assignment needs an image or animation field');
  }
  const raw = Number(value);
  if (!Number.isInteger(raw) || raw < 0 || raw > 0xff) {
    throw new RangeError('background value must be an integer in 0..255');
  }
  return raw;
}

/**
 * Create a theme model. All mutations that affect packed bytes keep the asset
 * entries in sync so budget() and buildContainer() stay cheap.
 */
export function createThemeModel(overrides = {}) {
  /*
   * New projects default to the ELRS layout. That is deliberate: the layout is
   * not pinned to the firmware's absent-field default (which is classic, for
   * old payloads); the editor always writes a v2 payload carrying an explicit
   * style byte.
   */
  const style = (overrides.uiStyle === UI_STYLE.classic ||
                 overrides.uiStyle === UI_STYLE.elrs)
    ? overrides.uiStyle
    : UI_STYLE.elrs;
  const model = {
    fit: normalizeFit(overrides.fit),
    assets: [],
    sceneBg: Array(25).fill(NO_BG),
    sceneDim: Array(25).fill(0),
    pageOrder: [
      ...DEFAULT_PAGE_ORDER,
      ...Array(MAX_PAGE_ORDER - QUICK_PAGE_COUNT).fill(0),
    ],
    quickRowOrder: Array.from({ length: MAX_QUICK_ROWS }, (_, i) => i),
    quickRows: MAX_QUICK_ROWS,
    pageCount: QUICK_PAGE_COUNT,
    colors: { ...paletteForStyle(style), ...(overrides.colors ?? {}) },
    // 0xFF = built-in 5x7. Any other value is the V2_ASSET_FONT ordinal.
    fontIndex: Number.isInteger(overrides.fontIndex) ? overrides.fontIndex : 0xff,
    // 0 = classic dark/orange layout, 1 = ELRS radio-tool layout.
    uiStyle: style,
    // Motion profile written in the v3 payload. 100% keeps the original
    // timing; curve 0 keeps each animation's own easing.
    animSpeed: Number.isInteger(overrides.animSpeed) &&
      overrides.animSpeed >= 25 && overrides.animSpeed <= 250
      ? overrides.animSpeed
      : 100,
    animCurve: Number.isInteger(overrides.animCurve) &&
      overrides.animCurve >= 0 && overrides.animCurve <= 4
      ? overrides.animCurve
      : 0,
  };

  /*
   * Switch layout and its matching palette together. The two are not
   * independent in practice: the ELRS layout uses `panel` as a dark header and
   * `text`/`bg` for contrast, which only works with the ELRS palette.
   */
  function setUiStyle(styleValue) {
    if (styleValue !== UI_STYLE.classic && styleValue !== UI_STYLE.elrs) {
      throw new RangeError(`unknown ui style ${styleValue}`);
    }
    model.uiStyle = styleValue;
    model.colors = { ...paletteForStyle(styleValue) };
  }

  function setAnimSpeed(value) {
    const n = Number(value);
    if (!Number.isFinite(n)) {
      throw new RangeError(`animation speed must be a number (got ${value})`);
    }
    model.animSpeed = Math.max(25, Math.min(250, Math.round(n)));
    return model.animSpeed;
  }

  function setAnimCurve(value) {
    const n = Number(value);
    if (!Number.isInteger(n) || n < 0 || n > 4) {
      throw new RangeError(`animation curve must be 0..4 (got ${value})`);
    }
    model.animCurve = n;
    return n;
  }

  function setColor(key, value) {
    if (!Object.prototype.hasOwnProperty.call(model.colors, key)) {
      throw new RangeError(`unknown theme colour ${key}`);
    }
    if (!Number.isInteger(value) || value < 0 || value > 0xffff) {
      throw new RangeError(`colour must be an RGB565 value (got ${value})`);
    }
    model.colors[key] = value;
    return value;
  }

  function applyPreset(id) {
    const preset = THEME_PRESETS.find((item) => item.id === id);
    if (!preset) throw new RangeError(`unknown theme preset ${id}`);
    model.uiStyle = preset.uiStyle;
    model.colors = { ...preset.colors };
    model.animSpeed = preset.animSpeed;
    model.animCurve = preset.animCurve;
    return preset.id;
  }

  function themeConfig() {
    return {
      version: 3,
      pageCount: model.pageCount,
      quickRows: model.quickRows,
      pageOrder: model.pageOrder.slice(0, MAX_PAGE_ORDER),
      sceneBg: model.sceneBg.slice(),
      sceneDim: model.sceneDim.slice(),
      quickRowOrder: model.quickRowOrder.slice(0, MAX_QUICK_ROWS),
      fontIndex: model.fontIndex,
      colors: { ...model.colors },
      uiStyle: model.uiStyle,
      animSpeed: model.animSpeed,
      animCurve: model.animCurve,
    };
  }

  function themeBytes() {
    return packTheme(themeConfig());
  }

  function buildContainer() {
    const entries = [
      {
        type: ASSET_TYPE.THEME,
        format: 0,
        flags: 0,
        width: 0,
        height: 0,
        frameCount: 0,
        fpsX10: 0,
        name: 'theme',
        data: themeBytes(),
      },
      ...model.assets.map((asset) => asset.entry),
    ];
    return packContainer(entries);
  }

  function budget() {
    // The brief counts the container plus the standalone theme payload, which
    // keeps a small reserve for the theme entry's own header.
    const container = buildContainer();
    const items = [{ name: 'theme', bytes: THEME_BYTES }];
    for (const asset of model.assets) {
      items.push({ name: asset.name, bytes: asset.entry.data.length });
    }
    return {
      used: container.length + THEME_BYTES,
      capacity: CAPACITY,
      items,
    };
  }

  function repack(asset) {
    // Packed assets (animations, fonts) carry their payload already and have no
    // source bitmap, so re-fitting does not apply to them.
    if (!asset.source) return;
    asset.fitted = fitImageData(asset.source, model.fit);
    asset.entry = packImageEntry(asset.fitted, asset.name);
    asset.thumb = null;
  }

  function addImage(imageData, name) {
    const cleanName = sanitizeName(name, `img${model.assets.length}`);
    const sourceName = String(name ?? '').trim().slice(0, 48);
    const asset = {
      // `name` is the 16-byte ASCII field in the container; `displayName`
      // keeps the original file name (including CJK) for the UI.
      name: cleanName,
      displayName: sourceName || cleanName,
      source: copyImageData(imageData),
      fitted: null,
      entry: null,
      thumb: null,
    };
    repack(asset);
    model.assets.push(asset);
    return model.assets.length - 1;
  }

  function addPackedAsset(entry, displayName = '') {
    const asset = {
      name: entry.name,
      displayName: displayName || entry.name,
      source: null,
      fitted: null,
      entry,
      thumb: null,
      kind: entry.type === ASSET_TYPE.ANIM ? 'anim' : 'font',
    };
    model.assets.push(asset);
    return model.assets.length - 1;
  }

  function isAnimEntry(entry) {
    return entry.type === ASSET_TYPE.ANIM;
  }

  function isImageEntry(entry) {
    return entry.type === ASSET_TYPE.IMAGE;
  }

  /*
   * The wire value counts entries PER TYPE: 0x00..0x7f is the Nth image and
   * 0x80|n the Nth animation. The asset list mixes both, so map by ordinal
   * within the type rather than by list position.
   */
  function backgroundValueFor(assetIndex) {
    const asset = model.assets[assetIndex];
    if (!asset) return NO_BG;
    // Fonts occupy neither namespace; only images and animations are usable as
    // backgrounds, and the firmware counts each type independently.
    if (isAnimEntry(asset.entry)) {
      let ordinal = 0;
      for (let i = 0; i < assetIndex; i++) {
        if (isAnimEntry(model.assets[i].entry)) ordinal++;
      }
      return 0x80 | ordinal;
    }
    if (isImageEntry(asset.entry)) {
      let ordinal = 0;
      for (let i = 0; i < assetIndex; i++) {
        if (isImageEntry(model.assets[i].entry)) ordinal++;
      }
      return ordinal;
    }
    return NO_BG;
  }

  function assetForBackground(value) {
    if (value === NO_BG) return null;
    const isAnim = (value & 0x80) !== 0;
    const wanted = isAnim ? value & 0x7f : value;
    let ordinal = 0;
    for (const asset of model.assets) {
      const match = isAnim ? isAnimEntry(asset.entry) : isImageEntry(asset.entry);
      if (!match) continue;
      if (ordinal === wanted) return { asset, isAnim };
      ordinal++;
    }
    return null;
  }

  function removeImage(index) {
    if (!Number.isInteger(index) || index < 0 || index >= model.assets.length) {
      throw new RangeError('image index out of range');
    }
    const victim = model.assets[index];
    const victimAnim = isAnimEntry(victim.entry);
    const victimImage = isImageEntry(victim.entry);
    const inNamespace = victimAnim || victimImage;

    // Ordinal of the removed asset within its own type.
    let removedOrdinal = 0;
    for (let i = 0; i < index; i++) {
      const same = victimAnim ? isAnimEntry(model.assets[i].entry)
                              : isImageEntry(model.assets[i].entry);
      if (same) removedOrdinal++;
    }

    model.assets.splice(index, 1);

    if (!inNamespace) {
      // Removing a font shifts no background reference, but it does shift the
      // font ordinal the theme points at.
      let fontOrdinal = 0;
      for (let i = 0; i < index; i++) {
        if (model.assets[i].entry.type === ASSET_TYPE.FONT) fontOrdinal++;
      }
      if (model.fontIndex === fontOrdinal) model.fontIndex = 0xff;
      else if (model.fontIndex > fontOrdinal && model.fontIndex !== 0xff) {
        model.fontIndex -= 1;
      }
      return;
    }

    for (let s = 0; s < model.sceneBg.length; s++) {
      const value = model.sceneBg[s];
      if (value === NO_BG) continue;
      const anim = (value & 0x80) !== 0;
      if (anim !== victimAnim) continue;          // other namespace, untouched
      const ordinal = anim ? value & 0x7f : value;
      if (ordinal === removedOrdinal) {
        model.sceneBg[s] = NO_BG;
      } else if (ordinal > removedOrdinal) {
        model.sceneBg[s] = anim ? (0x80 | (ordinal - 1)) : (ordinal - 1);
      }
    }
  }

  function assign(sceneId, value) {
    const index = sceneIndexOf(sceneId);
    model.sceneBg[index] = resolveAssignment(value);
    return model.sceneBg[index];
  }

  function sceneBgFor(sceneId) {
    return model.sceneBg[sceneIndexOf(sceneId)];
  }

  function setSceneDim(sceneId, value) {
    const index = sceneIndexOf(sceneId);
    model.sceneDim[index] = clampByte(value);
    return model.sceneDim[index];
  }

  function sceneDimFor(sceneId) {
    return model.sceneDim[sceneIndexOf(sceneId)];
  }

  /* Ordinal of an asset among the FONT entries; that is what the theme's
   * font_index byte refers to. */
  function fontOrdinalOf(assetIndex) {
    const asset = model.assets[assetIndex];
    if (!asset || asset.entry.type !== ASSET_TYPE.FONT) return 0xff;
    let ordinal = 0;
    for (let i = 0; i < assetIndex; i++) {
      if (model.assets[i].entry.type === ASSET_TYPE.FONT) ordinal++;
    }
    return ordinal;
  }

  function setFontIndex(value) {
    if (value === null || value === undefined) {
      model.fontIndex = 0xff;
      return model.fontIndex;
    }
    const index = Number(value);
    if (!Number.isInteger(index) || index < 0 || index > 0xfe) {
      throw new RangeError('font index must be 0..254 (255 means built-in)');
    }
    model.fontIndex = index;
    return model.fontIndex;
  }

  function setRowOrder(order, rowCount) {
    if (!Array.isArray(order)) throw new RangeError('row order must be an array');
    if (!Number.isInteger(rowCount) || rowCount < 1 || rowCount > MAX_QUICK_ROWS) {
      throw new RangeError('row count out of range');
    }
    const next = model.quickRowOrder.slice();
    for (let i = 0; i < rowCount; i++) {
      const slot = Number(order[i] ?? i);
      if (!Number.isInteger(slot) || slot < 0 || slot >= rowCount) {
        throw new RangeError('row slot out of range');
      }
      next[i] = slot;
    }
    model.quickRowOrder = next;
    // quickRows must stay at the maximum: the firmware reads positions 0..
    // quickRows-1 for every page, and a smaller value would silently drop rows
    // on the pages that have more of them.
    model.quickRows = MAX_QUICK_ROWS;
    return model.quickRowOrder.slice(0, rowCount);
  }

  function moveRow(rowCount, from, to) {
    const order = model.quickRowOrder.slice(0, rowCount);
    if (!Number.isInteger(from) || from < 0 || from >= rowCount) {
      throw new RangeError('row is out of range');
    }
    const target = Math.max(0, Math.min(rowCount - 1, Math.trunc(to)));
    const [slot] = order.splice(from, 1);
    order.splice(target, 0, slot);
    return setRowOrder(order, rowCount);
  }

  function setFit(fit) {
    const next = normalizeFit(fit);
    if (next === model.fit) return model.fit;
    model.fit = next;
    for (const asset of model.assets) repack(asset);
    return model.fit;
  }

  function setPageOrder(order) {
    if (!Array.isArray(order) || order.length !== QUICK_PAGE_COUNT) {
      throw new RangeError(`page order needs ${QUICK_PAGE_COUNT} entries`);
    }
    const seen = new Set();
    for (const value of order) {
      if (!Number.isInteger(value) || value < 0 || value >= QUICK_PAGE_COUNT) {
        throw new RangeError('page order entries must be quick page indices 0..5');
      }
      if (seen.has(value)) throw new RangeError('page order must not repeat pages');
      seen.add(value);
    }
    model.pageOrder = [...order, ...Array(MAX_PAGE_ORDER - QUICK_PAGE_COUNT).fill(0)];
    return model.pageOrder.slice(0, QUICK_PAGE_COUNT);
  }

  function movePage(from, to) {
    const order = model.pageOrder.slice(0, QUICK_PAGE_COUNT);
    if (!Number.isInteger(from) || from < 0 || from >= QUICK_PAGE_COUNT) {
      throw new RangeError('source page is out of range');
    }
    const target = Math.max(0, Math.min(QUICK_PAGE_COUNT - 1, Math.trunc(to)));
    const [page] = order.splice(from, 1);
    order.splice(target, 0, page);
    return setPageOrder(order);
  }

  function imageForBackground(value) {
    const resolved = assetForBackground(value);
    return resolved && !resolved.isAnim ? resolved.asset : null;
  }

  Object.assign(model, {
    themeConfig,
    themeBytes,
    buildContainer,
    budget,
    addImage,
    addPackedAsset,
    assetForBackground,
    backgroundValueFor,
    removeImage,
    assign,
    sceneBgFor,
    setSceneDim,
    sceneDimFor,
    setFit,
    setRowOrder,
    moveRow,
    setFontIndex,
    fontOrdinalOf,
    setPageOrder,
    movePage,
    setUiStyle,
    setAnimSpeed,
    setAnimCurve,
    setColor,
    applyPreset,
    imageForBackground,
  });
  return model;
}
