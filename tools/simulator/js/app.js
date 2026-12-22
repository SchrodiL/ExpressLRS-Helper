/*
 * Browser shell for the theme editor.
 *
 * This module is the only DOM-aware file. Node tests import theme.js, not this
 * file, so all scene/raster imports stay browser-safe. Task 14 replaces the
 * Connect/Flash stubs with the WebSerial path.
 */

import { SCENES, drawScene } from './scenes.js';
import { createRaster } from './raster.js';
import { Simulator, paintPanel } from './simulator.js';
import {
  enterSettingsMode,
  firmwareSceneId,
  pressAndSettlePage,
} from './page-capture.js';
import {
  FIT_MODES,
  NO_BG,
  PANEL_H,
  PANEL_W,
  MAX_QUICK_ROWS,
  QUICK_PAGE_COUNT,
  QUICK_ROW_COUNTS,
  THEME_PRESETS,
  createThemeModel,
  presetForModel,
  sceneIndexOf,
} from './theme.js';
import { getLang, setLang, t } from './i18n.js';
import { framesToAnimEntry, animFrameRgb565 } from './anim-import.js';
import { bakeFont, rasteriseFont, validateAtlas } from './fontbake.js';
import { flashAssets } from './flash.js';
import { rleDecode } from './rle.js';
import { rgb565, rgb565ToRgb } from './color.js';

// ThemeEditorActivity in the Android app injects this bridge before the page
// loads. It provides exportAssets(base64, filename) and has no WebSerial, so
// the embedded editor hides Flash and routes Export through Android's document
// picker. Browsers leave it undefined and keep the PWA/WebSerial behavior.
const androidHost =
  (typeof window !== 'undefined' && window.AndroidThemeEditor) || null;

const byId = (id) => document.getElementById(id);

let animStartMs = performance.now();
/*
 * Autosave must stay off until the stored project has been restored, or the
 * first refreshAll() overwrites it with an empty model on every load.
 */
let projectReady = false;
// Set when a stored document exists but could not be applied, so the boot path
// must not enable autosave over the user's intact copy.
let restoreFailed = false;

const elements = {
  canvas: byId('preview'),
  pageGrid: byId('pageGrid'),
  presetGrid: byId('presetGrid'),
  playStatus: byId('playStatus'),
  dropZone: byId('dropZone'),
  pickBtn: byId('pickBtn'),
  fileInput: byId('fileInput'),
  assetList: byId('assetList'),
  assetCount: byId('assetCount'),
  emptyAssets: byId('emptyAssets'),
  bgSelect: byId('bgSelect'),
  styleSelect: byId('styleSelect'),
  fitSelect: byId('fitSelect'),
  dimRange: byId('dimRange'),
  dimValue: byId('dimValue'),
  speedRange: byId('speedRange'),
  speedValue: byId('speedValue'),
  curveSelect: byId('curveSelect'),
  sceneHint: byId('sceneHint'),
  budgetText: byId('budgetText'),
  budgetFill: byId('budgetFill'),
  budgetTrack: document.querySelector('.budget-track'),
  budgetWarn: byId('budgetWarn'),
  exportBtn: byId('exportBtn'),
  flashBtn: byId('flashBtn'),
  toast: byId('toast'),
};

if (androidHost) {
  if (elements.flashBtn) elements.flashBtn.hidden = true;
  const flasherLink = byId('flasherLink');
  if (flasherLink) flasherLink.hidden = true;
  if (elements.exportBtn) {
    elements.exportBtn.classList.remove('secondary');
    elements.exportBtn.classList.add('primary');
  }
  const dropHint = document.querySelector('[data-i18n="dropHint"]');
  if (dropHint) dropHint.dataset.i18n = 'pickHint';
  if (elements.budgetWarn) elements.budgetWarn.dataset.i18n = 'overBudgetExport';
  document.body.dataset.host = 'android';
}

const FIT_LABEL = {
  cover: 'fitCover',
  contain: 'fitContain',
  stretch: 'fitStretch',
};

const colorInputs = Array.from(document.querySelectorAll('input[data-color]'));

function rgb565ToHex(value) {
  const [r, g, b] = rgb565ToRgb(value);
  return '#' + [r, g, b].map((n) => n.toString(16).padStart(2, '0')).join('');
}

function hexToRgb565(hex) {
  const n = Number.parseInt(String(hex).slice(1), 16);
  if (!Number.isFinite(n)) return 0;
  return rgb565((n >> 16) & 0xff, (n >> 8) & 0xff, n & 0xff);
}

const model = createThemeModel();
const raster = createRaster(PANEL_W, PANEL_H);

/*
 * The device simulator runs the real firmware UI as a bare-metal RV32IMC ELF
 * for both the main preview and the Mission Control page cards. The page cards
 * used to be approximate JS drawings, which made them disagree with the live
 * module on the right; capturing them from the same firmware instance keeps the
 * two in sync.
 *
 * If the RV32 ELF cannot load, both the preview and the cards fall back to the
 * old static renderer rather than going blank. The fallback is visible in the
 * status line and in body[data-thumbnails="static"].
 */
let simulator = null;
let simulatorState = 'loading';   // loading | ready | failed
let simulatorError = null;
let simulatorElf = null;
let simulatorElfPromise = null;
// Boot is expensive and the firmware cannot be reset, so a fresh instance is
// created when the theme changes rather than once per preview.
let simulatorBooted = false;
let simRebootTimer = 0;
let simRebootSeq = 0;

/*
 * Real-firmware page captures, keyed by page id ('device', 'quick0'..'quick5').
 * While the ELF loads or a theme capture is pending, cards and the main preview
 * show clean screenshots (or a neutral loading placeholder), never the
 * approximate scenes.js drawings. scenes.js is only the simulator-unavailable
 * fallback.
 */
let thumbnailPixels = new Map();
let thumbnailSignature = null;
let thumbnailPending = true;
let thumbnailStaticFallback = false;
const assetEntryIds = new WeakMap();
let nextAssetEntryId = 1;

/*
 * Clean screenshots of the built-in ELRS theme, rendered by the real firmware
 * with tools/tests/render-default-previews.mjs. They fill the preview and page
 * cards immediately on a fresh default project while the RV32 ELF is loading,
 * so the first paint agrees with the firmware pages.
 */
const DEFAULT_PREVIEW_FILES = Object.freeze({
  device: 'previews/device.png',
  quick0: 'previews/quick0.png',
  quick1: 'previews/quick1.png',
  quick2: 'previews/quick2.png',
  quick3: 'previews/quick3.png',
  quick4: 'previews/quick4.png',
  quick5: 'previews/quick5.png',
});
const defaultPreviewImages = new Map();

async function loadSimulatorElf() {
  if (simulatorElf) return simulatorElf;
  if (!simulatorElfPromise) {
    // Resolve against the page, not this module: app.js lives in js/, so a bare
    // 'vendor/ui.rv32.elf' would resolve to js/vendor/ui.rv32.elf and 404.
    const simUrl = new URL('vendor/ui.rv32.elf', document.baseURI).href;
    simulatorElfPromise = fetch(simUrl)
      .then((response) => {
        if (!response.ok) throw new Error(`ui.rv32.elf: HTTP ${response.status}`);
        return response.arrayBuffer();
      })
      .then((buffer) => {
        simulatorElf = new Uint8Array(buffer);
        return simulatorElf;
      })
      .catch((error) => {
        simulatorElfPromise = null;
        throw error;
      });
  }
  return simulatorElfPromise;
}

function setThumbnailState(state) {
  document.body.dataset.thumbnails = state;
}

function assetEntryId(entry) {
  let id = assetEntryIds.get(entry);
  if (!id) {
    id = nextAssetEntryId++;
    assetEntryIds.set(entry, id);
  }
  return id;
}

/*
 * Signature of everything that changes the pixels of a page card. pageOrder is
 * deliberately excluded: reordering cards moves them, not the firmware page
 * they show. Motion timing is excluded too because the cards are stills
 * captured after each page transition has settled.
 */
function thumbnailSignatureForModel() {
  const parts = [
    model.uiStyle,
    model.fit,
    model.fontIndex,
    model.quickRows,
    model.quickRowOrder.join(','),
    model.sceneBg.join(','),
    model.sceneDim.join(','),
    Object.values(model.colors).join(','),
  ];
  for (const asset of model.assets) parts.push(assetEntryId(asset.entry));
  return parts.join('|');
}

const defaultThumbnailSignature = thumbnailSignatureForModel();

function syncThumbnailSignature() {
  const signature = thumbnailSignatureForModel();
  if (signature === thumbnailSignature) return false;
  thumbnailSignature = signature;
  thumbnailPixels = new Map();
  thumbnailPending = true;
  thumbnailStaticFallback = false;
  setThumbnailState(simulatorState === 'failed'
    ? 'static'
    : (simulatorState === 'ready' && simulator ? 'pending' : 'loading'));
  return true;
}

/*
 * Stop using the simulator after a fatal interpreter error. The live preview
 * and the cards both fall back to the static renderer and the body state says
 * so; clearing the old captures keeps a stale firmware thumbnail from winning
 * over the fallback.
 */
function fallbackToStatic(error) {
  simulatorState = 'failed';
  simulatorError = error;
  thumbnailPixels = new Map();
  thumbnailPending = false;
  thumbnailStaticFallback = false;
  setThumbnailState('static');
  repaintMissionThumbnails();
}

function simStatus(text, state = 'ready') {
  if (!elements.playStatus) return;
  elements.playStatus.textContent = text;
  elements.playStatus.dataset.state = state;
}

/*
 * The scene the firmware is showing: 'device', 'quickN' where N is the page id
 * (not the carousel position), or null when the firmware is on a settings page
 * the editor's list does not include.
 *
 * Reading this from the firmware is the point: a page change the host did not
 * initiate - the carousel wrapping after LEFT, a long-press returning home -
 * still produces the right scene id, instead of the host trying to reconstruct
 * the arithmetic (which got the wrap wrong).
 */
function simSceneOnScreen() {
  return firmwareSceneId(simulator, QUICK_PAGE_COUNT);
}

async function initSimulator() {
  try {
    simulator = Simulator.fromBytes(await loadSimulatorElf());
    simulatorState = 'ready';
    simStatus(t('simulatorReady'), 'ready');
    if (thumbnailPending) setThumbnailState('pending');
    // Booting is deferred to the first render so it happens once, with the
    // theme the editor actually has.
    renderPreview();
  } catch (error) {
    fallbackToStatic(error);
    console.error('simulator unavailable, falling back to the static preview', error);
    simStatus(t('simulatorUnavailable'), 'failed');
    renderPreview();
  }
}
const ctx = elements.canvas.getContext('2d', { alpha: false });
const SCENE_BY_ID = new Map(SCENES.map((scene) => [scene.id, scene]));

// The firmware has one QUICK scene; the six pages are carousel positions.
const QUICK_IDS = Array.from({ length: QUICK_PAGE_COUNT }, (_, i) => `quick${i}`);

let activeSceneId = 'device';
let toastTimer = 0;

/* ---------------------------------------------------------------- helpers */

function sceneLabel(id) {
  const key = `scene_${id}`;
  const translated = t(key);
  return translated === key ? (SCENE_BY_ID.get(id)?.name ?? id) : translated;
}

function formatKB(bytes) {
  const kb = bytes / 1024;
  return kb >= 100 ? `${Math.round(kb)} KB` : `${kb.toFixed(1)} KB`;
}

function showToast(message, kind = 'info') {
  elements.toast.textContent = message;
  elements.toast.classList.toggle('error', kind === 'error');
  elements.toast.classList.add('show');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => elements.toast.classList.remove('show'), 2800);
}

function imageDataToDataURL(image) {
  const canvas = document.createElement('canvas');
  canvas.width = image.width;
  canvas.height = image.height;
  canvas.getContext('2d').putImageData(image, 0, 0);
  return canvas.toDataURL('image/png');
}

/* ---------------------------------------------------------------- rendering */

function currentAnimFrame(entry) {
  // The firmware advances the frame from wall-clock time, so the preview does
  // the same: 10 fps is fpsX10 100.
  const fps = Math.max(1, (entry.fpsX10 || 100) / 10);
  const elapsed = (performance.now() - animStartMs) / 1000;
  return Math.floor(elapsed * fps) % Math.max(1, entry.frameCount);
}

function renderPreview() {
  if (simulatorState === 'ready' && simulator) {
    renderSimulator();
    return;
  }
  if (simulatorState === 'failed') {
    renderStaticPreview();
    return;
  }
  if (drawDefaultPreviewImage(elements.canvas, activeSceneId)) return;
  drawLoadingPlaceholder(elements.canvas);
}

/*
 * Drive the real firmware to the page the editor has selected, then paint the
 * panel. Page selection is a scene id; the firmware's own scene/pages decide
 * whether the screen already matches, and keys are pressed to walk there.
 */
function renderSimulator() {
  try {
    if (!simulatorBooted) {
      simulator.boot(model.buildContainer());
      // The firmware boots into forwarding/monitor mode; the editor's pages
      // are the settings-mode pages, so step through the real confirmation
      // dialog to enter settings mode before painting the first frame.
      simulator.step(1400);
      if (!enterSettingsMode(simulator)) {
        scheduleSimulatorReboot();
        return;
      }
      if (thumbnailPending) setThumbnailState('pending');
      captureThumbnailsIfNeeded(simulator, sceneIdToSimScene(activeSceneId));
      simulatorBooted = true;
    }
    const want = sceneIdToSimScene(activeSceneId);
    if (simSceneOnScreen() !== want) {
      if (!navigateToScene(want)) {
        // Walking with keys did not reach the page (for example the firmware
        // is on a settings page whose keys do not lead home). A fresh instance
        // always boots to the device page, so ask for one and stop here.
        scheduleSimulatorReboot();
        return;
      }
    }
    // Advance a frame so time-driven animation moves between calls.
    simulator.step(simulator.now + 16);
    paintPanel(elements.canvas, simulator.readPanel());
  } catch (error) {
    fallbackToStatic(error);
    console.error('simulator step failed, falling back to the static preview', error);
    simStatus(t('simulatorUnavailable'), 'failed');
    renderPreview();
  }
}

/* Scene ids the editor exposes map one to one onto firmware scenes; anything
 * else (only reachable via a key press) falls back to the device page. */
function sceneIdToSimScene(sceneId) {
  if (sceneId === 'device') return 'device';
  if (sceneId.startsWith('quick')) {
    const id = Number(sceneId.slice('quick'.length));
    if (Number.isInteger(id) && id >= 0 && id < QUICK_PAGE_COUNT) return sceneId;
  }
  return 'device';
}

/*
 * Walk to a scene with LEFT/RIGHT. Returns true when the firmware actually shows
 * the target afterwards; the caller treats false as "needs a fresh boot".
 *
 * From any quick page LEFT steps back through the carousel and returns home from
 * the first one; from the device page LEFT wraps to the last page, so the
 * "go home" loop still converges. RIGHT from the device page enters the first
 * carousel position and RIGHT then cycles through the configured order.
 */
function navigateToScene(target) {
  let guard = 0;

  if (!enterSettingsMode(simulator)) return false;

  while (simSceneOnScreen() !== 'device' && guard++ < 12) {
    if (!pressAndSettlePage(simulator, 'left')) return false;
  }
  if (simSceneOnScreen() !== 'device') return false;
  if (target === 'device') return true;

  guard = 0;
  while (simSceneOnScreen() !== target && guard++ < 12) {
    if (!pressAndSettlePage(simulator, 'right')) return false;
  }
  return simSceneOnScreen() === target;
}

/*
 * After capturing the carousel the simulator sits on the last quick page.
 * LEFT/RIGHT form a cycle over [device, quick pages in pageOrder], so take the
 * shorter direction back to the page the editor has selected.
 */
function moveSimToScene(sim, target) {
  if (!target) return false;
  const order = model.pageOrder.slice(0, QUICK_PAGE_COUNT).map((page) => `quick${page}`);
  const cycle = ['device', ...order];
  const current = simSceneOnScreen();
  const from = cycle.indexOf(current);
  const to = cycle.indexOf(target);
  if (from < 0 || to < 0) return false;
  if (from === to) return true;
  const rightSteps = (to - from + cycle.length) % cycle.length;
  const leftSteps = (from - to + cycle.length) % cycle.length;
  const key = rightSteps <= leftSteps ? 'right' : 'left';
  const steps = Math.min(rightSteps, leftSteps);
  for (let i = 0; i < steps; i++) {
    if (!pressAndSettlePage(sim, key)) return false;
  }
  return simSceneOnScreen() === target;
}

function missionSceneIds() {
  const order = model.pageOrder.slice(0, QUICK_PAGE_COUNT);
  return [...new Set(['device', ...order.map((page) => `quick${page}`)])];
}

function repaintMissionThumbnails() {
  if (!elements.pageGrid) return;
  elements.pageGrid.querySelectorAll('.mission-card').forEach((card) => {
    const canvas = card.querySelector('canvas');
    if (canvas) drawThumbnail(canvas, card.dataset.scene);
  });
}

function refreshThumbnailCanvases() {
  syncThumbnailSignature();
  repaintMissionThumbnails();
}

/*
 * Capture every page card from the freshly booted firmware instance. This runs
 * once per theme change, before the first main paint: the cards and the large
 * preview then come from the same container and renderer. The sweep walks the
 * configured carousel with real RIGHT presses, waits for each dissolve to
 * settle, and returns to the active page.
 */
function captureThumbnailsIfNeeded(sim, targetScene) {
  if (!thumbnailPending) return true;
  try {
    if (simSceneOnScreen() !== 'device' || sim.ex.sim_slide_active()) {
      throw new Error('firmware was not settled on the device page before capture');
    }
    const captured = new Map();
    captured.set('device', sim.readPanel());
    for (let i = 0; i < QUICK_PAGE_COUNT; i++) {
      // pressAndSettlePage waits for the key release debounce and the full
      // dissolve, so the panel never contains a half-pushed page or orange
      // frontier specks here.
      if (!pressAndSettlePage(sim, 'right')) break;
      const scene = simSceneOnScreen();
      if (!scene || scene === 'device') break;
      if (captured.has(scene)) {
        throw new Error(`thumbnail capture reached ${scene} twice`);
      }
      captured.set(scene, sim.readPanel());
    }
    const expected = missionSceneIds();
    if (captured.size !== expected.length ||
        !expected.every((id) => captured.has(id))) {
      throw new Error(
        `thumbnail capture got ${[...captured.keys()].join(',')}; ` +
        `expected ${expected.join(',')}`,
      );
    }
    thumbnailPixels = captured;
    thumbnailPending = false;
    thumbnailStaticFallback = false;
    setThumbnailState('firmware');
    repaintMissionThumbnails();
    moveSimToScene(sim, targetScene);
    return true;
  } catch (error) {
    console.warn('thumbnail capture failed; using static previews', error);
    thumbnailPending = false;
    thumbnailStaticFallback = true;
    setThumbnailState('static');
    repaintMissionThumbnails();
    return false;
  }
}

/* The pre-simulator renderer, kept as the fallback for the preview and cards. */
function renderStaticPreview() {
  const resolved = model.assetForBackground(model.sceneBgFor(activeSceneId));
  const dim = model.sceneDimFor(activeSceneId);

  raster.clear(0);
  let painted = false;
  if (resolved && resolved.isAnim) {
    const frame = animFrameRgb565(resolved.asset.entry, currentAnimFrame(resolved.asset.entry));
    raster.blit565(frame, PANEL_W, PANEL_H, { fit: 'stretch', dim });
    painted = true;
  } else if (resolved) {
    // theme.js already applied the fit, so the packed image is 240x135 and
    // stretch is an exact copy. Dim runs here, not on the canvas below the
    // raster, because flush() is opaque.
    raster.blitRGBA(resolved.asset.fitted, { fit: 'stretch', dim });
    painted = true;
  }
  const sceneState = { palette: model.colors, uiStyle: model.uiStyle };
  drawScene(activeSceneId, raster, painted ? { ...sceneState, paintedBackground: true } : sceneState);
  ctx.putImageData(raster.flush(), 0, 0);
}

function drawStaticThumbnail(canvas, sceneId) {
  const thumb = createRaster(PANEL_W, PANEL_H);
  const resolved = model.assetForBackground(model.sceneBgFor(sceneId));
  const dim = model.sceneDimFor(sceneId);
  thumb.clear(0);
  let painted = false;
  if (resolved && resolved.isAnim) {
    thumb.blit565(animFrameRgb565(resolved.asset.entry, 0), PANEL_W, PANEL_H,
                  { fit: 'stretch', dim });
    painted = true;
  } else if (resolved) {
    thumb.blitRGBA(resolved.asset.fitted, { fit: 'stretch', dim });
    painted = true;
  }
  const sceneState = { palette: model.colors, uiStyle: model.uiStyle };
  drawScene(sceneId, thumb, painted ? { ...sceneState, paintedBackground: true } : sceneState);
  canvas.getContext('2d').putImageData(thumb.flush(), 0, 0);
}

function canUseDefaultPreview() {
  return simulatorState !== 'failed'
    && thumbnailSignature !== null
    && thumbnailSignature === defaultThumbnailSignature;
}

function drawDefaultPreviewImage(canvas, sceneId) {
  if (!canUseDefaultPreview()) return false;
  const image = defaultPreviewImages.get(sceneId);
  if (!image || !image.complete || image.naturalWidth === 0) return false;
  const context = canvas.getContext('2d');
  context.imageSmoothingEnabled = false;
  context.drawImage(image, 0, 0, PANEL_W, PANEL_H);
  return true;
}

function drawLoadingPlaceholder(canvas) {
  const context = canvas.getContext('2d');
  context.fillStyle = rgb565ToHex(model.colors.bg);
  context.fillRect(0, 0, PANEL_W, PANEL_H);
  context.fillStyle = rgb565ToHex(model.colors.textDim);
  context.font = 'bold 12px system-ui, sans-serif';
  context.textAlign = 'center';
  context.textBaseline = 'middle';
  context.fillText(t('previewLoading'), PANEL_W / 2, PANEL_H / 2);
}

function preloadDefaultPreviews() {
  for (const [sceneId, file] of Object.entries(DEFAULT_PREVIEW_FILES)) {
    const image = new Image();
    image.decoding = 'async';
    image.onload = () => {
      repaintMissionThumbnails();
      if (simulatorState === 'loading') renderPreview();
    };
    image.onerror = () => {
      // Leave the neutral loading placeholder; the firmware capture replaces it.
    };
    image.src = new URL(file, document.baseURI).href;
    defaultPreviewImages.set(sceneId, image);
  }
}
preloadDefaultPreviews();

/*
 * Pages are presented as live thumbnails, not as tabs: clicking a thumbnail
 * previews that page, dragging a quick page onto another reorders the carousel.
 * The device page is the home screen and is not part of the carousel, so it is
 * pinned and not draggable. Each card uses the firmware capture as soon as it
 * is ready; while loading or re-capturing, a default-theme screenshot or a
 * neutral placeholder stands in so approximate scenes.js drawings never show.
 */
function drawThumbnail(canvas, sceneId) {
  const pixels = thumbnailPixels.get(sceneId);
  if (pixels) {
    paintPanel(canvas, pixels);
    return;
  }
  if (simulatorState === 'failed' || thumbnailStaticFallback) {
    drawStaticThumbnail(canvas, sceneId);
    return;
  }
  if (drawDefaultPreviewImage(canvas, sceneId)) return;
  drawLoadingPlaceholder(canvas);
}

function renderPresetPicker() {
  const grid = elements.presetGrid;
  if (!grid) return;
  grid.replaceChildren();
  const activePreset = presetForModel(model);
  for (const preset of THEME_PRESETS) {
    const button = document.createElement('button');
    button.type = 'button';
    button.className = 'preset-card';
    button.dataset.preset = preset.id;
    button.classList.toggle('active', preset.id === activePreset);
    button.setAttribute('aria-pressed', String(preset.id === activePreset));
    const label = t(preset.nameKey);
    button.title = label;

    const swatch = document.createElement('span');
    swatch.className = 'preset-swatch';
    swatch.setAttribute('aria-hidden', 'true');
    const bg = rgb565ToHex(preset.colors.bg);
    const panel = rgb565ToHex(preset.colors.panel);
    const accent = rgb565ToHex(preset.colors.accent);
    swatch.style.background =
      `linear-gradient(135deg, ${bg} 0 40%, ${panel} 40% 70%, ${accent} 70%)`;

    const name = document.createElement('span');
    name.className = 'preset-name';
    name.textContent = label;
    button.append(swatch, name);
    button.addEventListener('click', () => {
      model.applyPreset(preset.id);
      refreshAll();
    });
    grid.append(button);
  }
}

function missionPages() {
  const order = model.pageOrder.slice(0, QUICK_PAGE_COUNT);
  return [{ id: 'device', locked: true }, ...order.map((page) => ({ id: `quick${page}`, page }))];
}

function renderMission() {
  const grid = elements.pageGrid;
  if (!grid) return;
  syncThumbnailSignature();
  grid.replaceChildren();

  const pages = missionPages();
  pages.forEach((entry, position) => {
    const card = document.createElement('div');
    card.className = 'mission-card';
    card.classList.toggle('active', entry.id === activeSceneId);
    card.dataset.scene = entry.id;
    if (entry.locked) card.classList.add('locked');

    const canvas = document.createElement('canvas');
    canvas.width = PANEL_W;
    canvas.height = PANEL_H;
    drawThumbnail(canvas, entry.id);

    const label = document.createElement('div');
    label.className = 'mission-label';
    const name = document.createElement('span');
    name.textContent = sceneLabel(entry.id);
    label.append(name);
    if (entry.locked) {
      const badge = document.createElement('span');
      badge.className = 'mission-badge';
      badge.textContent = t('homeBadge');
      label.append(badge);
    } else {
      const quickPos = position - 1;
      const actions = document.createElement('div');
      actions.className = 'mission-actions';

      const makeMove = (delta, glyph, labelKey, disabled) => {
        const button = document.createElement('button');
        button.type = 'button';
        button.className = 'mission-move';
        button.textContent = glyph;
        button.disabled = disabled;
        button.title = t(labelKey);
        button.setAttribute('aria-label', `${t(labelKey)} ${sceneLabel(entry.id)}`);
        button.addEventListener('click', (event) => {
          event.stopPropagation();
          model.movePage(quickPos, quickPos + delta);
          refreshAll();
        });
        return button;
      };

      actions.append(
        makeMove(-1, '▲', 'moveUp', quickPos <= 0),
        makeMove(1, '▼', 'moveDown', quickPos >= QUICK_PAGE_COUNT - 1),
      );
      label.append(actions);
    }

    card.append(canvas, label);

    card.addEventListener('click', () => setActiveScene(entry.id));

    if (!entry.locked) {
      card.draggable = true;
      card.addEventListener('dragstart', (event) => {
        event.dataTransfer.effectAllowed = 'move';
        event.dataTransfer.setData('text/plain', String(entry.page));
        card.classList.add('dragging');
      });
      card.addEventListener('dragend', () => card.classList.remove('dragging'));
      card.addEventListener('dragover', (event) => {
        event.preventDefault();
        card.classList.add('drop-target');
      });
      card.addEventListener('dragleave', () => card.classList.remove('drop-target'));
      card.addEventListener('drop', (event) => {
        event.preventDefault();
        card.classList.remove('drop-target');
        const from = Number(event.dataTransfer.getData('text/plain'));
        if (!Number.isInteger(from) || from === entry.page) return;
        const order = model.pageOrder.slice(0, QUICK_PAGE_COUNT);
        const fromPos = order.indexOf(from);
        const toPos = order.indexOf(entry.page);
        if (fromPos < 0 || toPos < 0) return;
        model.movePage(fromPos, toPos);
        refreshAll();
      });
    }

    grid.append(card);
  });
}
function renderAssetList() {
  elements.assetList.replaceChildren();
  elements.emptyAssets.hidden = model.assets.length > 0;
  elements.assetCount.textContent = model.assets.length
    ? t('assetCount', { n: model.assets.length })
    : '';

  model.assets.forEach((asset, index) => {
    const li = document.createElement('li');

    let thumb;
    if (asset.fitted) {
      const img = document.createElement('img');
      img.className = 'thumb';
      img.alt = '';
      if (!asset.thumb) asset.thumb = imageDataToDataURL(asset.fitted);
      img.src = asset.thumb;
      thumb = img;
    } else {
      // Packed assets (animations, fonts) have no fitted bitmap to preview.
      const badge = document.createElement('span');
      badge.className = 'thumb badge';
      badge.textContent = asset.kind === 'anim' ? t('kindAnim') : t('kindFont');
      thumb = badge;
    }

    const meta = document.createElement('div');
    meta.className = 'meta';
    const name = document.createElement('span');
    name.className = 'name';
    name.textContent = asset.displayName ?? asset.name;
    name.title = asset.displayName ?? asset.name;
    const size = document.createElement('span');
    size.className = 'muted';
    size.textContent = formatKB(asset.entry.data.length);
    meta.append(name, size);

    const remove = document.createElement('button');
    remove.type = 'button';
    remove.className = 'delete';
    remove.textContent = t('delete');
    remove.title = `${t('delete')} ${name.textContent}`;
    remove.setAttribute('aria-label', `${t('delete')} ${name.textContent}`);
    remove.addEventListener('click', () => {
      const removed = name.textContent;
      model.removeImage(index);
      refreshAll();
      showToast(t('removed', { name: removed }));
    });

    li.append(thumb, meta, remove);
    elements.assetList.append(li);
  });
}

function updateSceneHint() {
  const value = model.sceneBgFor(activeSceneId);
  const image = model.imageForBackground(value);

  if (activeSceneId.startsWith('quick')) {
    elements.sceneHint.textContent = t('quickShared');
  } else if ((value & 0x80) !== 0 && value !== NO_BG) {
    elements.sceneHint.textContent = t('animationAssigned');
  } else {
    elements.sceneHint.textContent = image ? (image.displayName ?? image.name) : t('noBackground');
  }
}

function renderRightPanel() {
  const index = sceneIndexOf(activeSceneId);

  if (elements.styleSelect) {
    elements.styleSelect.value = String(model.uiStyle);
  }

  elements.bgSelect.replaceChildren();
  elements.bgSelect.add(new Option(t('none'), String(NO_BG)));
  model.assets.forEach((asset, i) => {
    // Fonts are not backgrounds; the firmware counts images and animations
    // separately and has no namespace for font entries.
    if (asset.entry.type !== 2 && asset.entry.type !== 3) return;
    const value = model.backgroundValueFor(i);
    const mark = asset.entry.type === 3 ? '\u25b6 ' : '';
    elements.bgSelect.add(
      new Option(mark + (asset.displayName ?? asset.name), String(value)));
  });
  elements.bgSelect.value = String(model.sceneBg[index]);
  if (elements.bgSelect.value === '') elements.bgSelect.value = String(NO_BG);

  elements.fitSelect.replaceChildren();
  for (const fit of FIT_MODES) {
    elements.fitSelect.add(new Option(t(FIT_LABEL[fit]), fit));
  }
  elements.fitSelect.value = model.fit;

  const dim = model.sceneDim[index];
  elements.dimRange.value = String(dim);
  elements.dimValue.textContent = String(dim);
  if (elements.speedRange) elements.speedRange.value = String(model.animSpeed);
  if (elements.speedValue) elements.speedValue.textContent = `${model.animSpeed}%`;
  if (elements.curveSelect) elements.curveSelect.value = String(model.animCurve);
  for (const input of colorInputs) {
    const key = input.dataset.color;
    if (Object.prototype.hasOwnProperty.call(model.colors, key)) {
      input.value = rgb565ToHex(model.colors[key]);
    }
  }
  updateSceneHint();
}

function updateBudget() {
  const { used, capacity } = model.budget();
  const over = used > capacity;
  const percent = Math.min(100, (used / capacity) * 100);

  elements.budgetFill.style.width = `${percent}%`;
  elements.budgetFill.classList.toggle('over', over);
  elements.budgetText.textContent = `${formatKB(used)} / ${Math.round(capacity / 1024)} KB`;
  elements.budgetWarn.hidden = !over;
  elements.budgetTrack.setAttribute('aria-valuemax', String(capacity));
  elements.budgetTrack.setAttribute('aria-valuenow', String(used));
}

function applyStaticLabels() {
  document.querySelectorAll('[data-i18n]').forEach((node) => {
    node.textContent = t(node.dataset.i18n);
  });
  document.querySelectorAll('[data-i18n-aria]').forEach((node) => {
    node.setAttribute('aria-label', t(node.dataset.i18nAria));
  });
  document.documentElement.lang = getLang();
  document.title = t('appTitle');

  document.querySelectorAll('.lang-btn').forEach((button) => {
    const active = button.dataset.lang === getLang();
    button.classList.toggle('active', active);
    button.setAttribute('aria-pressed', String(active));
  });
}

function refreshAll() {
  applyStaticLabels();
  renderPresetPicker();
  renderMission();
  renderAssetList();
  renderRightPanel();
  updateBudget();
  document.body.dataset.assets = String(model.assets.length);
  document.body.dataset.deviceBg = String(model.sceneBgFor('device'));
  saveProject();
  // This runs after every model change (fit, import, reorder, language).
  // Re-booting the simulator is cheap and guarantees the live preview matches
  // the current container; the current page is preserved.
  scheduleSimulatorReboot();
}

/* ---------------------------------------------------------------- scene state */

function setActiveScene(sceneId) {
  if (!SCENE_BY_ID.has(sceneId)) return;
  activeSceneId = sceneId;
  document.querySelectorAll('.mission-card').forEach((card) => {
    card.classList.toggle('active', card.dataset.scene === sceneId);
  });
  renderRightPanel();
  renderPreview();
}

/*
 * Press a five-way key. The firmware debounces, auto-repeats and long-presses
 * on its own clock, so this only queues the press; then it steps the simulation
 * and paints the result.
 */
function pressKey(key, holdMs) {
  if (simulatorState !== 'ready' || !simulator) return;
  try {
    const hold = holdMs || 0;
    if (hold) simulator.press(key, simulator.now, hold);
    else simulator.press(key, simulator.now);
    /*
     * Step past the press, past the hold if there is one (a long press keeps
     * the key down until holdMs has elapsed; stopping short left it stuck down
     * for the next interaction), and past the 200 ms dissolve: advancing only
     * the press left the panel frozen mid-transition.
     */
    simulator.step(simulator.now + Math.max(300, hold + 200));
    paintPanel(elements.canvas, simulator.readPanel());
    syncActiveSceneFromSimulator();
  } catch (error) {
    fallbackToStatic(error);
    console.error('key press failed', error);
    simStatus(t('simulatorUnavailable'), 'failed');
    renderPreview();
  }
}

/* ------------------------------------------------------- live module clock */

/*
 * The firmware animates on its own clock: the antenna sweep, the signal bars,
 * the edit hatches and the page dissolve all advance with time, not with input.
 * A preview that only steps when something is clicked is therefore frozen in a
 * way the real module never is. This loop advances the virtual clock by the
 * wall-clock delta and repaints, so the module on screen behaves like the one
 * on the desk.
 *
 * The delta is clamped: after a background tab or a long task the device should
 * resume, not fast-forward through half a minute of animation in one frame.
 */
let simFrame = 0;
let simFrameTs = 0;
let simFrameScene = null;
const SIM_MAX_FRAME_MS = 50;

function simFrameTick(ts) {
  if (simFrame === 0) return;
  simFrame = requestAnimationFrame(simFrameTick);
  if (simulatorState === 'failed') {
    cancelAnimationFrame(simFrame);
    simFrame = 0;
    return;
  }
  if (simulatorState !== 'ready' || !simulator || !simulatorBooted) {
    simFrameTs = ts;
    return;
  }
  if (simFrameTs === 0) {
    simFrameTs = ts;
    return;
  }
  const advance = Math.min(ts - simFrameTs, SIM_MAX_FRAME_MS);
  simFrameTs = ts;
  if (advance <= 0) return;
  try {
    simulator.step(simulator.now + advance);
    paintPanel(elements.canvas, simulator.readPanel());
    // The firmware can move to another page on its own or from a key press;
    // the page list has to follow the screen, not only after a scripted edit.
    const scene = simSceneOnScreen();
    if (scene !== simFrameScene) {
      simFrameScene = scene;
      syncActiveSceneFromSimulator();
    }
  } catch (error) {
    fallbackToStatic(error);
    console.error('simulator clock failed, falling back to the static preview', error);
    simStatus(t('simulatorUnavailable'), 'failed');
    cancelAnimationFrame(simFrame);
    simFrame = 0;
    renderPreview();
  }
}

/* ------------------------------------------------------- five-way buttons */

/*
 * The screen is the source of truth for which page is showing: after a key
 * press the firmware may have moved, and the left-hand order list must follow
 * it rather than the other way round.
 */
function syncActiveSceneFromSimulator() {
  if (!simulator) return;
  const scene = simSceneOnScreen();
  // A settings page (model, profile, ...) has no card in the list; clear the
  // highlight instead of leaving an unrelated page marked as current.
  document.querySelectorAll('.mission-card').forEach((card) => {
    card.classList.toggle('active', card.dataset.scene === scene);
  });
  if (scene && scene !== activeSceneId) {
    activeSceneId = scene;
    renderRightPanel();
  }
}

/* ---------------------------------------------------------------- import */

function isImageFile(file) {
  return /^image\/(png|jpeg)$/i.test(file.type) || /\.(png|jpe?g)$/i.test(file.name);
}

function isGifFile(file) {
  return file.type === 'image/gif' || /\.gif$/i.test(file.name);
}

function isFontFile(file) {
  return /\.(ttf|otf)$/i.test(file.name) || /font\/(ttf|otf|sfnt)/i.test(file.type);
}

/* Draw any drawable source into an exact 240x135 RGBA frame. */
function drawToPanel(source) {
  const canvas = document.createElement('canvas');
  canvas.width = PANEL_W;
  canvas.height = PANEL_H;
  const context = canvas.getContext('2d', { willReadFrequently: true });
  const sw = source.displayWidth || source.width || source.naturalWidth;
  const sh = source.displayHeight || source.height || source.naturalHeight;
  // cover: fill the panel, centre-crop the overflow
  const scale = Math.max(PANEL_W / sw, PANEL_H / sh);
  const w = Math.round(sw * scale);
  const h = Math.round(sh * scale);
  context.imageSmoothingEnabled = true;
  context.imageSmoothingQuality = 'high';
  context.drawImage(source, Math.round((PANEL_W - w) / 2), Math.round((PANEL_H - h) / 2), w, h);
  return context.getImageData(0, 0, PANEL_W, PANEL_H);
}

/* Decode a GIF into at most 64 panel-sized frames. ImageDecoder is the only
 * dependency-free path that supports animated GIFs in a browser. */
async function decodeGifFrames(file) {
  if (typeof ImageDecoder === 'undefined') {
    throw new Error(t('gifUnsupported'));
  }
  const decoder = new ImageDecoder({ data: await file.arrayBuffer(), type: 'image/gif' });
  await decoder.tracks.ready;
  const track = decoder.tracks.selectedTrack;
  const total = Math.max(1, track?.frameCount ?? 1);
  const count = Math.min(total, 64);
  const frames = [];
  for (let i = 0; i < count; i++) {
    const { image } = await decoder.decode({ frameIndex: i });
    frames.push(drawToPanel(image));
    image.close?.();
  }
  decoder.close?.();
  return { frames, fpsX10: 100 };
}

/* Bake a TTF/OTF into the firmware's 7 px atlas using opentype.js. */
async function bakeFontFromFile(file) {
  if (typeof opentype === 'undefined') {
    throw new Error(t('fontToolMissing'));
  }
  let font;
  try {
    font = opentype.parse(await file.arrayBuffer());
  } catch (error) {
    throw new Error(t('fontRejected', { reason: error.message }));
  }
  const glyphs = rasteriseFont(font, { pxWidth: 6 });
  const bytes = bakeFont(glyphs);
  const check = validateAtlas(bytes);
  if (!check.ok) throw new Error(t('fontRejected', { reason: check.reason }));
  return bytes;
}

function drawSourceToImageData(source) {
  const width = source.width || source.naturalWidth;
  const height = source.height || source.naturalHeight;
  // Keep a bounded master copy so the fit mode can be changed later without
  // re-reading the file; theme.js reduces it to 240x135 for every fit.
  const scale = Math.min(1, 960 / Math.max(width, height));
  const w = Math.max(1, Math.round(width * scale));
  const h = Math.max(1, Math.round(height * scale));

  const canvas = document.createElement('canvas');
  canvas.width = w;
  canvas.height = h;
  const context = canvas.getContext('2d', { willReadFrequently: true });
  context.imageSmoothingEnabled = true;
  context.imageSmoothingQuality = 'high';
  context.drawImage(source, 0, 0, w, h);
  return context.getImageData(0, 0, w, h);
}

function loadImageElement(file) {
  return new Promise((resolve, reject) => {
    const url = URL.createObjectURL(file);
    const image = new Image();
    image.onload = () => {
      URL.revokeObjectURL(url);
      resolve(image);
    };
    image.onerror = () => {
      URL.revokeObjectURL(url);
      reject(new Error(t('imageDecodeFailed')));
    };
    image.src = url;
  });
}

async function importFiles(fileList) {
  const files = Array.from(fileList ?? []);
  if (files.length === 0) return;
  let imported = 0;
  let lastName = '';

  for (const file of files) {
    const name = file.name.replace(/\.[^.]+$/, '').slice(0, 16) || 'asset';
    try {
      if (isGifFile(file)) {
        const { frames, fpsX10 } = await decodeGifFrames(file);
        model.addPackedAsset(framesToAnimEntry(frames, fpsX10, name), name);
        imported += 1;
        lastName = name;
      } else if (isFontFile(file)) {
        const bytes = await bakeFontFromFile(file);
        const assetIndex = model.addPackedAsset({
          type: 1, format: 0, flags: 0, width: 0, height: 0,
          frameCount: 0, fpsX10: 0, name, data: bytes,
        }, name);
        model.setFontIndex(model.fontOrdinalOf(assetIndex));
        imported += 1;
        lastName = name;
      } else if (isImageFile(file)) {
        const source = typeof createImageBitmap === 'function'
          ? await createImageBitmap(file)
          : await loadImageElement(file);
        const imageData = drawSourceToImageData(source);
        source.close?.();
        model.addImage(imageData, name);
        imported += 1;
        lastName = name;
      } else {
        showToast(t('importType'), 'error');
      }
    } catch (error) {
      console.error('import failed', file.name, error);
      showToast(t('importFailed') + ' ' + error.message, 'error');
    }
  }

  if (imported > 0) {
    refreshAll();
    showToast(t('imported', { name: lastName }));
  }
}

/* ---------------------------------------------------------------- wiring */


elements.bgSelect.addEventListener('change', () => {
  const value = Number(elements.bgSelect.value);
  model.assign(activeSceneId, value === NO_BG ? null : value);
  updateSceneHint();
  saveProject();
  refreshThumbnailCanvases();
  // The firmware parses the container at boot; a background change needs a new
  // instance or the live preview keeps showing the old theme.
  scheduleSimulatorReboot();
});

elements.styleSelect?.addEventListener('change', () => {
  // Layout and palette go together: the ELRS layout is unreadable with the
  // classic black/orange colours.
  model.setUiStyle(Number(elements.styleSelect.value));
  refreshAll();
});

elements.fitSelect.addEventListener('change', () => {
  model.setFit(elements.fitSelect.value);
  refreshAll();
});

elements.dimRange.addEventListener('input', () => {
  const value = Number(elements.dimRange.value);
  model.setSceneDim(activeSceneId, value);
  elements.dimValue.textContent = String(value);
  saveProject();
  refreshThumbnailCanvases();
  // Longer debounce: the slider fires many input events while dragging.
  scheduleSimulatorReboot(160);
});

elements.speedRange?.addEventListener('input', () => {
  const value = model.setAnimSpeed(Number(elements.speedRange.value));
  elements.speedValue.textContent = `${value}%`;
  saveProject();
  scheduleSimulatorReboot(160);
});

elements.curveSelect?.addEventListener('change', () => {
  model.setAnimCurve(Number(elements.curveSelect.value));
  saveProject();
  scheduleSimulatorReboot();
});

for (const input of colorInputs) {
  input.addEventListener('input', () => {
    const key = input.dataset.color;
    try {
      model.setColor(key, hexToRgb565(input.value));
    } catch (error) {
      console.warn('colour change ignored', error);
      return;
    }
    saveProject();
    renderPresetPicker();
    renderMission();
    scheduleSimulatorReboot(120);
  });
}

/*
 * Replace the emulated CPU instance with a fresh one carrying the current theme, after
 * a short debounce so dragging the dim slider does not reload on every event.
 * The firmware reads the theme once at boot and cannot be reset in place
 * (v2_ui_start's memset runs once, and the background failure latch is
 * permanent), so any edit that changes the container needs a new instance.
 *
 * The current page is preserved: the fresh boot lands on the device page and
 * renderPreview() then walks to activeSceneId.
 */
function scheduleSimulatorReboot(delayMs = 70) {
  if (simulatorState !== 'ready' || !simulator) {
    renderPreview();
    return;
  }
  clearTimeout(simRebootTimer);
  const seq = ++simRebootSeq;
  simRebootTimer = setTimeout(async () => {
    try {
      const fresh = Simulator.fromBytes(await loadSimulatorElf());
      if (seq !== simRebootSeq) return;   // a newer edit superseded this one
      simulator = fresh;
      simulatorBooted = false;
      renderPreview();
    } catch (error) {
      fallbackToStatic(error);
      console.error('simulator reboot failed', error);
      simStatus(t('simulatorUnavailable'), 'failed');
      renderPreview();
    }
  }, delayMs);
}

/*
 * Each five-way button is a normal tap/click and queues one key press. There
 * is no drag or pointer-capture mapping; keyboard activation and the global
 * arrow-key handler remain as alternative input paths.
 */
document.querySelectorAll('.dpad').forEach((button) => {
  button.addEventListener('click', (event) => {
    pressKey(button.dataset.key);
    // Pointer taps should not leave the button focused: otherwise a later
    // Enter would re-activate that button instead of the global Select key.
    if (event.detail !== 0) button.blur();
  });
});

// Keyboard access: arrows and Enter drive the same five-way, so the preview is
// usable without a mouse. Long-press with Shift for the firmware's long-press.
document.addEventListener('keydown', (event) => {
  const map = {
    ArrowUp: 'up', ArrowDown: 'down', ArrowLeft: 'left',
    ArrowRight: 'right', Enter: 'center', ' ': 'center',
  };
  const key = map[event.key];
  if (!key) return;
  // Do not steal keys from form controls.
  const tag = document.activeElement?.tagName;
  if (tag === 'INPUT' || tag === 'SELECT' || tag === 'TEXTAREA') return;
  // Let a focused button or link handle its own Enter/Space activation (a
  // dpad button's click already presses its own key); arrow keys still drive
  // the global five-way.
  if ((event.key === 'Enter' || event.key === ' ') &&
      (tag === 'BUTTON' || tag === 'A')) return;
  event.preventDefault();
  pressKey(key, event.shiftKey ? 900 : 0);
});

// A hidden tab stops rAF; reset the delta so the first frame after returning
// does not look like a long stall (it is clamped anyway).
document.addEventListener('visibilitychange', () => {
  simFrameTs = 0;
});

simFrame = requestAnimationFrame(simFrameTick);

elements.pickBtn.addEventListener('click', () => elements.fileInput.click());

elements.fileInput.addEventListener('change', () => {
  const files = Array.from(elements.fileInput.files ?? []);
  elements.fileInput.value = '';
  importFiles(files);
});

elements.dropZone.addEventListener('dragover', (event) => {
  event.preventDefault();
  elements.dropZone.classList.add('over');
});
elements.dropZone.addEventListener('dragleave', () => elements.dropZone.classList.remove('over'));
elements.dropZone.addEventListener('drop', (event) => {
  event.preventDefault();
  elements.dropZone.classList.remove('over');
  importFiles(event.dataTransfer.files);
});

window.addEventListener('dragover', (event) => event.preventDefault());
window.addEventListener('drop', (event) => event.preventDefault());

// Export the packed container. In a browser this downloads assets.bin; in the
// Android app the native bridge opens the system document picker instead.
elements.exportBtn.addEventListener('click', () => {
  try {
    const bytes = model.buildContainer();
    const budget = model.budget();
    if (budget.used > budget.capacity) {
      showToast(t(androidHost ? 'overBudgetExport' : 'overBudget'), 'error');
      return;
    }
    if (androidHost && typeof androidHost.exportAssets === 'function') {
      if (androidHost.exportAssets(toBase64(bytes), 'assets.bin')) {
        showToast(t('exportPickLocation'));
      } else {
        showToast(t('exportFailed'), 'error');
      }
      return;
    }
    const blob = new Blob([bytes], { type: 'application/octet-stream' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = 'assets.bin';
    a.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
    showToast(t('exported'));
  } catch (error) {
    showToast(t('exportFailed') + ': ' + error.message, 'error');
  }
});

elements.flashBtn.addEventListener('click', async () => {
  let bytes;
  try {
    bytes = model.buildContainer();
  } catch (error) {
    showToast(t('flashFailed') + ' ' + error.message, 'error');
    return;
  }

  const budget = model.budget();
  if (budget.used > budget.capacity) {
    showToast(t('overBudget'), 'error');
    return;
  }

  elements.flashBtn.disabled = true;
  elements.flashBtn.textContent = '0%';
  try {
    await flashAssets(bytes, {
      onProgress: (frac) => {
        elements.flashBtn.textContent = Math.round(frac * 100) + '%';
      },
      onLog: (line) => {
        if (line) console.debug('[esptool]', line);
      },
    });
    showToast(t('flashDone'));
  } catch (error) {
    console.error('flash failed', error);
    showToast(t('flashFailed') + ' ' + error.message, 'error');
  } finally {
    elements.flashBtn.disabled = false;
    elements.flashBtn.textContent = t('flash');
  }
});

document.querySelectorAll('.lang-btn').forEach((button) => {
  button.addEventListener('click', () => {
    if (button.dataset.lang === getLang()) return;
    setLang(button.dataset.lang);
    refreshAll();
  });
});

refreshAll();
// Signals the classic file:// fallback in index.html that modules did load.
window.__themeEditorReady = true;

// The simulator loads asynchronously and takes over the preview when ready; the
// static renderer covers the gap, so the editor is never blank.
initSimulator();


/* ------------------------------------------------------------ persistence */
/*
 * The composer holds master bitmaps that cannot be rebuilt from the packed
 * container, so an accidental reload would destroy the project. Autosave the
 * packed entries plus every assignment; on load, packed images are decoded
 * back to 240x135 so the preview and the fit control keep working.
 */
const STORAGE_KEY = 'elrs-helper-theme-v1';

function toBase64(bytes) {
  let s = '';
  for (let i = 0; i < bytes.length; i++) s += String.fromCharCode(bytes[i]);
  return btoa(s);
}

function fromBase64(text) {
  const s = atob(text);
  const out = new Uint8Array(s.length);
  for (let i = 0; i < s.length; i++) out[i] = s.charCodeAt(i);
  return out;
}

/* Decode the first frame of a packed PAL8_RLE image entry to RGBA. */
function entryToImageData(entry) {
  const count = entry.flags === 0 ? 256 : entry.flags;
  const paletteBytes = count * 2;
  const palette = new Uint16Array(count);
  for (let i = 0; i < count; i++) {
    palette[i] = entry.data[i * 2] | (entry.data[i * 2 + 1] << 8);
  }
  const len = entry.data[paletteBytes] | (entry.data[paletteBytes + 1] << 8) |
              (entry.data[paletteBytes + 2] << 16) | (entry.data[paletteBytes + 3] << 24);
  const indices = rleDecode(entry.data.subarray(paletteBytes + 4, paletteBytes + 4 + len),
                            entry.width * entry.height);

  const out = new Uint8ClampedArray(entry.width * entry.height * 4);
  for (let i = 0; i < indices.length; i++) {
    const v = palette[indices[i]] ?? 0;
    const r = ((v >> 11) & 0x1f) * 255 / 31;
    const g = ((v >> 5) & 0x3f) * 255 / 63;
    const b = (v & 0x1f) * 255 / 31;
    out[i * 4] = r; out[i * 4 + 1] = g; out[i * 4 + 2] = b; out[i * 4 + 3] = 255;
  }
  return { width: entry.width, height: entry.height, data: out };
}

function saveProject() {
  if (!projectReady) return;
  // The headless self test must never touch the user's saved project.
  if (new URLSearchParams(window.location.search).has('selftest')) return;
  try {
    const doc = {
      v: 1,
      fit: model.fit,
      fontIndex: model.fontIndex,
      pageOrder: model.pageOrder.slice(0, QUICK_PAGE_COUNT),
      quickRowOrder: model.quickRowOrder.slice(),
      quickRows: model.quickRows,
      sceneBg: model.sceneBg.slice(),
      sceneDim: model.sceneDim.slice(),
      uiStyle: model.uiStyle,
      animSpeed: model.animSpeed,
      animCurve: model.animCurve,
      colors: { ...model.colors },
      activeScene: activeSceneId,
      assets: model.assets.map((asset) => ({
        type: asset.entry.type,
        format: asset.entry.format,
        flags: asset.entry.flags ?? 0,
        width: asset.entry.width ?? 0,
        height: asset.entry.height ?? 0,
        frameCount: asset.entry.frameCount ?? 0,
        fpsX10: asset.entry.fpsX10 ?? 0,
        name: asset.entry.name,
        display: asset.displayName,
        data: toBase64(asset.entry.data),
      })),
    };
    localStorage.setItem(STORAGE_KEY, JSON.stringify(doc));
  } catch (error) {
    console.warn('autosave failed', error);
  }
}

function loadProject() {
  let doc;
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    if (!raw) return false;
    doc = JSON.parse(raw);
  } catch (error) {
    console.warn('restore failed', error);
    return false;
  }
  if (!doc || doc.v !== 1) return false;

  try {
    for (const saved of doc.assets ?? []) {
      const data = fromBase64(saved.data);
      const entry = {
        type: saved.type, format: saved.format, flags: saved.flags,
        width: saved.width, height: saved.height, frameCount: saved.frameCount,
        fpsX10: saved.fpsX10, name: saved.name, data,
      };
      if (saved.type === 2) {
        const image = entryToImageData(entry);
        const index = model.addImage(image, saved.display ?? saved.name);
        model.assets[index].entry = entry;
        model.assets[index].name = saved.name;
        model.assets[index].displayName = saved.display ?? saved.name;
      } else {
        model.addPackedAsset(entry, saved.display ?? saved.name);
      }
    }
    model.setFit(doc.fit);
    model.setFontIndex(doc.fontIndex === 0xff ? null : doc.fontIndex);
    model.setPageOrder(doc.pageOrder);
    model.setRowOrder(doc.quickRowOrder, doc.quickRows || MAX_QUICK_ROWS);
    doc.sceneBg?.forEach((value, i) => { model.sceneBg[i] = value; });
    doc.sceneDim?.forEach((value, i) => { model.sceneDim[i] = value; });
    /*
     * Saved layout. A project saved before the layout existed has no uiStyle:
     * it was authored with the classic look, so keep that rather than silently
     * switching it to the new layout. (New projects default to ELRS.)
     */
    const style = (doc.uiStyle === 0 || doc.uiStyle === 1) ? doc.uiStyle : 0;
    model.setUiStyle(style);
    if (Number.isFinite(doc.animSpeed)) model.setAnimSpeed(doc.animSpeed);
    if (Number.isInteger(doc.animCurve) && doc.animCurve >= 0 && doc.animCurve <= 4) {
      model.setAnimCurve(doc.animCurve);
    }
    if (doc.colors && typeof doc.colors === 'object') {
      for (const key of Object.keys(model.colors)) {
        if (Number.isInteger(doc.colors[key])) model.colors[key] = doc.colors[key];
      }
    }
    if (doc.activeScene && SCENE_BY_ID.has(doc.activeScene)) {
      activeSceneId = doc.activeScene;
    }
    document.body.dataset.restored = 'ok';
    return true;
  } catch (error) {
    console.warn('restore failed', error);
    restoreFailed = true;
    return false;
  }
}
/* ------------------------------------------------------------ self test */
/*
 * Headless smoke test hook: tools/tests/browser-smoke.ps1 opens
 * index.html?selftest=1 and asserts body[data-selftest] starts with "ok".
 * It exercises the whole path a player uses: synthesise a frame, import it,
 * assign it to a scene, re-render, and read the canvas back.
 */
async function runSelfTest() {
  try {
    const image = ctx.createImageData(PANEL_W, PANEL_H);
    for (let i = 0; i < PANEL_W * PANEL_H; i++) {
      image.data[i * 4] = 255;
      image.data[i * 4 + 1] = 0;
      image.data[i * 4 + 2] = 0;
      image.data[i * 4 + 3] = 255;
    }
    const before = model.budget().used;
    const index = model.addImage(image, 'selftest');
    const value = model.backgroundValueFor(index);
    model.assign('device', value);
    setActiveScene('device');
    refreshAll();

    const after = model.budget().used;
    const resolved = model.assetForBackground(model.sceneBgFor('device'));
    if (!resolved) throw new Error('assignment did not resolve');
    if (!(after > before)) throw new Error('budget did not grow');

    const shot = ctx.getImageData(120, 67, 1, 1).data;
    document.body.dataset.selftest = `ok:${value}:${shot[0]},${shot[1]},${shot[2]}`;
  } catch (error) {
    document.body.dataset.selftest = `error:${error.message}`;
  }
}

const params = new URLSearchParams(window.location.search);
if (params.has('selftest')) {
  window.addEventListener('load', () => { runSelfTest(); });
}

/* Persistence probe for tools/tests/browser-smoke.ps1: build one asset, allow
 * autosave, then the next plain load must restore it. */
if (params.has('seed')) {
  window.addEventListener('load', () => {
    try {
      loadProject();
      const image = ctx.createImageData(PANEL_W, PANEL_H);
      for (let i = 0; i < PANEL_W * PANEL_H; i++) {
        image.data[i * 4] = 0; image.data[i * 4 + 1] = 255;
        image.data[i * 4 + 2] = 0; image.data[i * 4 + 3] = 255;
      }
      const index = model.addImage(image, 'seeded');
      model.assign('device', model.backgroundValueFor(index));
      projectReady = true;
      refreshAll();
      document.body.dataset.seed = 'ok';
    } catch (error) {
      document.body.dataset.seed = 'error:' + error.message;
    }
  });
}
/* Restore the last project before the first paint, then enable autosave. The
 * self test starts from an empty model and must never touch the user's data. */
if (!params.has('selftest') && !params.has('seed')) {
  window.addEventListener('load', () => {
    loadProject();
    // Never autosave over a project that failed to restore: the user's copy is
    // still good and a save would overwrite it with a half-applied model.
    if (!restoreFailed) projectReady = true;
    refreshAll();
  });
}

/* ------------------------------------------------------------ offline shell */
/*
 * The editor is meant to be installed and then used with no network, so the
 * service worker caches every module and both vendored libraries on first run.
 * Registration is skipped for the self test and seed probes: those run in a
 * throwaway profile and must not leave a cache behind.
 */
if (!androidHost && 'serviceWorker' in navigator && !params.has('selftest') && !params.has('seed')) {
  window.addEventListener('load', () => {
    navigator.serviceWorker.register('sw.js').catch((error) => {
      console.warn('offline cache unavailable', error);
    });
  });
}

/*
 * Install prompt. Chrome fires beforeinstallprompt only when the app is
 * installable and not already installed, so the button stays hidden in the
 * browser-tab case and in a standalone window.
 */
let installEvent = null;
const installBtn = byId('installBtn');
if (androidHost && installBtn) installBtn.hidden = true;

if (!androidHost) {
  window.addEventListener('beforeinstallprompt', (event) => {
    event.preventDefault();
    installEvent = event;
    if (installBtn) installBtn.hidden = false;
  });
}

if (installBtn && !androidHost) {
  installBtn.addEventListener('click', async () => {
    if (!installEvent) return;
    installEvent.prompt();
    const choice = await installEvent.userChoice;
    installEvent = null;
    installBtn.hidden = true;
    if (choice.outcome === 'accepted') showToast(t('installed'));
  });
}

window.addEventListener('appinstalled', () => {
  installEvent = null;
  if (installBtn) installBtn.hidden = true;
  showToast(t('installed'));
});