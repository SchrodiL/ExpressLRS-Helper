/*
 * Browser shell for the theme editor.
 *
 * This module is the only DOM-aware file. Node tests import theme.js, not this
 * file, so all scene/raster imports stay browser-safe. Task 14 replaces the
 * Connect/Flash stubs with the WebSerial path.
 */

import { SCENES, drawScene } from './scenes.js';
import { createRaster } from './raster.js';
import {
  FIT_MODES,
  NO_BG,
  PANEL_H,
  PANEL_W,
  QUICK_PAGE_COUNT,
  createThemeModel,
  sceneIndexOf,
} from './theme.js';
import { getLang, setLang, t } from './i18n.js';

const byId = (id) => document.getElementById(id);

const elements = {
  canvas: byId('preview'),
  sceneList: byId('sceneList'),
  sceneSelect: byId('sceneSelect'),
  playToggle: byId('playToggle'),
  playStatus: byId('playStatus'),
  dropZone: byId('dropZone'),
  pickBtn: byId('pickBtn'),
  fileInput: byId('fileInput'),
  assetList: byId('assetList'),
  assetCount: byId('assetCount'),
  emptyAssets: byId('emptyAssets'),
  bgSelect: byId('bgSelect'),
  fitSelect: byId('fitSelect'),
  dimRange: byId('dimRange'),
  dimValue: byId('dimValue'),
  sceneHint: byId('sceneHint'),
  pageOrderList: byId('pageOrderList'),
  budgetText: byId('budgetText'),
  budgetFill: byId('budgetFill'),
  budgetTrack: document.querySelector('.budget-track'),
  budgetWarn: byId('budgetWarn'),
  connectBtn: byId('connectBtn'),
  flashBtn: byId('flashBtn'),
  toast: byId('toast'),
};

const FIT_LABEL = {
  cover: 'fitCover',
  contain: 'fitContain',
  stretch: 'fitStretch',
};

const model = createThemeModel();
const raster = createRaster(PANEL_W, PANEL_H);
const ctx = elements.canvas.getContext('2d', { alpha: false });
const SCENE_BY_ID = new Map(SCENES.map((scene) => [scene.id, scene]));

// The firmware has one QUICK scene; the six pages are carousel positions.
const QUICK_IDS = Array.from({ length: QUICK_PAGE_COUNT }, (_, i) => `quick${i}`);

let activeSceneId = 'device';
let playing = false;
let playPage = 0;
let lastTick = 0;
let rafId = 0;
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

function renderPreview() {
  const background = model.imageForBackground(model.sceneBgFor(activeSceneId));
  const dim = model.sceneDimFor(activeSceneId);

  raster.clear(0);
  if (background) {
    // theme.js already applied the fit, so the packed image is 240x135 and
    // stretch is an exact copy. Dim runs here, not on the canvas below the
    // raster, because flush() is opaque.
    raster.blitRGBA(background.fitted, { fit: 'stretch', dim });
  }
  drawScene(activeSceneId, raster, background ? { paintedBackground: true } : {});
  ctx.putImageData(raster.flush(), 0, 0);
}

function renderSceneList() {
  elements.sceneList.replaceChildren();
  for (const scene of SCENES) {
    const li = document.createElement('li');
    const button = document.createElement('button');
    button.type = 'button';
    button.dataset.scene = scene.id;
    button.textContent = sceneLabel(scene.id);
    button.classList.toggle('active', scene.id === activeSceneId);
    button.addEventListener('click', () => {
      if (playing) setPlaying(false);
      setActiveScene(scene.id);
    });
    li.append(button);
    elements.sceneList.append(li);
  }
}

function renderSceneSelect() {
  elements.sceneSelect.replaceChildren();
  for (const scene of SCENES) {
    elements.sceneSelect.add(new Option(sceneLabel(scene.id), scene.id));
  }
  elements.sceneSelect.value = activeSceneId;
}

function renderAssetList() {
  elements.assetList.replaceChildren();
  elements.emptyAssets.hidden = model.assets.length > 0;
  elements.assetCount.textContent = model.assets.length
    ? t('assetCount', { n: model.assets.length })
    : '';

  model.assets.forEach((asset, index) => {
    const li = document.createElement('li');

    const thumb = document.createElement('img');
    thumb.className = 'thumb';
    thumb.alt = '';
    if (!asset.thumb) asset.thumb = imageDataToDataURL(asset.fitted);
    thumb.src = asset.thumb;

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

  elements.bgSelect.replaceChildren();
  elements.bgSelect.add(new Option(t('none'), String(NO_BG)));
  model.assets.forEach((asset, i) => {
    elements.bgSelect.add(new Option(asset.displayName ?? asset.name, String(i)));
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
  updateSceneHint();
}

function renderPageOrder() {
  elements.pageOrderList.replaceChildren();

  const order = model.pageOrder.slice(0, QUICK_PAGE_COUNT);
  order.forEach((page, position) => {
    const li = document.createElement('li');
    li.draggable = true;
    li.dataset.position = String(position);

    const pos = document.createElement('span');
    pos.className = 'pos';
    pos.textContent = String(position + 1);
    pos.title = t('pageRow', { n: position + 1 });

    const label = document.createElement('span');
    label.className = 'label';
    label.textContent = sceneLabel(`quick${page}`);

    const buttons = document.createElement('span');
    buttons.className = 'reorder';
    const up = document.createElement('button');
    up.type = 'button';
    up.textContent = '\u25B2';
    up.title = t('moveUp');
    up.setAttribute('aria-label', `${t('moveUp')} ${label.textContent}`);
    up.disabled = position === 0;
    up.addEventListener('click', () => {
      model.movePage(position, position - 1);
      renderPageOrder();
      renderPreview();
    });

    const down = document.createElement('button');
    down.type = 'button';
    down.textContent = '\u25BC';
    down.title = t('moveDown');
    down.setAttribute('aria-label', `${t('moveDown')} ${label.textContent}`);
    down.disabled = position === QUICK_PAGE_COUNT - 1;
    down.addEventListener('click', () => {
      model.movePage(position, position + 1);
      renderPageOrder();
      renderPreview();
    });
    buttons.append(up, down);

    li.addEventListener('dragstart', (event) => {
      event.dataTransfer.effectAllowed = 'move';
      event.dataTransfer.setData('text/plain', String(position));
      li.classList.add('dragging');
    });
    li.addEventListener('dragend', () => li.classList.remove('dragging'));
    li.addEventListener('dragover', (event) => {
      event.preventDefault();
      li.classList.add('drop-target');
    });
    li.addEventListener('dragleave', () => li.classList.remove('drop-target'));
    li.addEventListener('drop', (event) => {
      event.preventDefault();
      li.classList.remove('drop-target');
      const from = Number(event.dataTransfer.getData('text/plain'));
      if (Number.isInteger(from)) {
        model.movePage(from, position);
        renderPageOrder();
        renderPreview();
      }
    });

    li.append(pos, label, buttons);
    elements.pageOrderList.append(li);
  });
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

function updatePlayLabel() {
  elements.playToggle.textContent = t(playing ? 'pause' : 'play');
  elements.playToggle.classList.toggle('active', playing);
  elements.playToggle.setAttribute('aria-pressed', String(playing));
  elements.playStatus.textContent = playing ? t('playing') : '';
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
  renderSceneList();
  renderSceneSelect();
  renderAssetList();
  renderRightPanel();
  renderPageOrder();
  updateBudget();
  renderPreview();
  updatePlayLabel();
}

/* ---------------------------------------------------------------- scene state */

function setActiveScene(sceneId) {
  if (!SCENE_BY_ID.has(sceneId)) return;
  activeSceneId = sceneId;
  elements.sceneSelect.value = sceneId;
  elements.sceneList.querySelectorAll('button').forEach((button) => {
    button.classList.toggle('active', button.dataset.scene === sceneId);
  });
  renderRightPanel();
  renderPreview();
}

function setPlaying(next) {
  playing = Boolean(next);
  if (playing) {
    const order = model.pageOrder.slice(0, QUICK_PAGE_COUNT);
    const currentPage = activeSceneId.startsWith('quick')
      ? Number(activeSceneId.slice('quick'.length))
      : -1;
    const at = order.indexOf(currentPage);
    playPage = at >= 0 ? at + 1 : 0;
    lastTick = performance.now();
    rafId = requestAnimationFrame(playStep);
  } else if (rafId) {
    cancelAnimationFrame(rafId);
    rafId = 0;
  }
  updatePlayLabel();
}

/*
 * Task 13 has no animation assets yet, so Play previews the quick carousel in
 * the configured page order. Task 13b can add per-asset frame playback here.
 */
function playStep(now) {
  rafId = 0;
  if (!playing) return;
  if (now - lastTick >= 1200) {
    lastTick = now;
    const page = model.pageOrder[playPage % QUICK_PAGE_COUNT];
    playPage += 1;
    setActiveScene(`quick${page}`);
  }
  rafId = requestAnimationFrame(playStep);
}

/* ---------------------------------------------------------------- import */

function isImageFile(file) {
  return /^image\/(png|jpeg)$/i.test(file.type) || /\.(png|jpe?g)$/i.test(file.name);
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
      reject(new Error('image decode failed'));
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
    if (!isImageFile(file)) {
      showToast(t('importType'), 'error');
      continue;
    }
    try {
      const source = typeof createImageBitmap === 'function'
        ? await createImageBitmap(file)
        : await loadImageElement(file);
      const imageData = drawSourceToImageData(source);
      source.close?.();
      const name = file.name.replace(/\.[^.]+$/, '');
      model.addImage(imageData, name);
      imported += 1;
      lastName = name;
    } catch (error) {
      console.error('image import failed', error);
      showToast(t('importFailed'), 'error');
    }
  }

  if (imported > 0) {
    refreshAll();
    showToast(t('imported', { name: lastName }));
  }
}

/* ---------------------------------------------------------------- wiring */

elements.sceneSelect.addEventListener('change', () => {
  if (playing) setPlaying(false);
  setActiveScene(elements.sceneSelect.value);
});

elements.bgSelect.addEventListener('change', () => {
  const value = Number(elements.bgSelect.value);
  model.assign(activeSceneId, value === NO_BG ? null : value);
  updateSceneHint();
  renderPreview();
});

elements.fitSelect.addEventListener('change', () => {
  model.setFit(elements.fitSelect.value);
  refreshAll();
});

elements.dimRange.addEventListener('input', () => {
  const value = Number(elements.dimRange.value);
  model.setSceneDim(activeSceneId, value);
  elements.dimValue.textContent = String(value);
  renderPreview();
});

elements.playToggle.addEventListener('click', () => setPlaying(!playing));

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

// Task 14 replaces these two stubs with the WebSerial implementation.
elements.connectBtn.addEventListener('click', () => showToast(t('notImplemented')));
elements.flashBtn.addEventListener('click', () => showToast(t('notImplemented')));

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
