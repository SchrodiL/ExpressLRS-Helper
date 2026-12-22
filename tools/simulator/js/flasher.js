/*
 * Browser shell for flash.html: shows the published firmware manifest, fetches
 * and checks the image parts, then flashes them over WebSerial with flash.js.
 *
 * The page must keep working from the service worker cache with no network,
 * so firmware parts are requested from the same origin and the manifest is
 * checked with the same rules the pack script used to write it.
 */

import { getLang, setLang, t } from './i18n.js';
import { parseFirmwareManifest, verifyFirmwareParts } from './firmware.js';
import { flashFirmware } from './flash.js';

const byId = (id) => document.getElementById(id);

const elements = {
  status: byId('fwStatus'),
  facts: byId('fwFacts'),
  version: byId('fwVersion'),
  chip: byId('fwChip'),
  flash: byId('fwFlash'),
  parts: byId('fwParts'),
  partsBody: byId('fwPartsBody'),
  noSerial: byId('fwNoSerial'),
  flashBtn: byId('flashFirmwareBtn'),
  percent: byId('flashPercent'),
  progressTrack: byId('fwProgressTrack'),
  progressFill: byId('fwProgressFill'),
  log: byId('flashLog'),
  toast: byId('toast'),
};

let manifest = null;
let busy = false;
let statusState = null;
let logLines = [];
let toastTimer = 0;

function applyStaticLabels() {
  document.querySelectorAll('[data-i18n]').forEach((node) => {
    node.textContent = t(node.dataset.i18n);
  });
  document.querySelectorAll('[data-i18n-aria]').forEach((node) => {
    node.setAttribute('aria-label', t(node.dataset.i18nAria));
  });
  document.documentElement.lang = getLang();
  document.title = t('flashTitle');
  document.querySelectorAll('.lang-btn').forEach((button) => {
    const active = button.dataset.lang === getLang();
    button.classList.toggle('active', active);
    button.setAttribute('aria-pressed', String(active));
  });
}

function formatBytes(n) {
  if (n < 1024) return `${n} B`;
  if (n < 1024 * 1024) return `${(n / 1024).toFixed(1)} KB`;
  return `${(n / (1024 * 1024)).toFixed(2)} MB`;
}

function renderStatus() {
  const node = elements.status;
  if (!node) return;
  if (!statusState) {
    node.textContent = '';
    node.classList.remove('error-text');
    return;
  }
  if (statusState.type === 'error') {
    node.textContent = `${t(statusState.key)} ${statusState.message}`;
    node.classList.add('error-text');
  } else {
    node.textContent = t(statusState.key, statusState.vars);
    node.classList.remove('error-text');
  }
}

function setStatus(key, vars) {
  statusState = { type: 'key', key, vars };
  renderStatus();
}

function setError(key, message) {
  statusState = { type: 'error', key, message };
  renderStatus();
}

function showToast(message, kind = 'info') {
  if (!elements.toast) return;
  elements.toast.textContent = message;
  elements.toast.classList.toggle('error', kind === 'error');
  elements.toast.classList.add('show');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => elements.toast.classList.remove('show'), 2800);
}

function renderManifest() {
  if (!manifest) return;
  if (elements.version) {
    elements.version.textContent = manifest.built
      ? `${manifest.version} (${manifest.built})`
      : manifest.version;
  }
  if (elements.chip) elements.chip.textContent = manifest.chip;
  if (elements.flash) {
    elements.flash.textContent = `${manifest.flash.size} · ${manifest.flash.mode} · ${manifest.flash.freq}`;
  }
  if (elements.facts) elements.facts.hidden = false;
  if (elements.partsBody) {
    elements.partsBody.replaceChildren();
    for (const part of manifest.parts) {
      const row = document.createElement('tr');
      for (const text of [part.path, `0x${part.offset.toString(16)}`, formatBytes(part.size)]) {
        const cell = document.createElement('td');
        cell.textContent = text;
        row.append(cell);
      }
      elements.partsBody.append(row);
    }
  }
  if (elements.parts) elements.parts.hidden = false;
}

function appendLog(line) {
  const text = String(line ?? '').trim();
  if (!text) return;
  for (const part of text.split(/\r?\n/)) {
    if (part) logLines.push(part);
  }
  if (logLines.length > 300) logLines = logLines.slice(-300);
  if (elements.log) {
    elements.log.hidden = false;
    elements.log.textContent = logLines.join('\n');
    elements.log.scrollTop = elements.log.scrollHeight;
  }
}

function setProgress(fraction) {
  const pct = Math.min(100, Math.max(0, Math.round(fraction * 100)));
  if (elements.percent) {
    elements.percent.hidden = false;
    elements.percent.textContent = `${pct}%`;
  }
  if (elements.flashBtn && busy) elements.flashBtn.textContent = `${pct}%`;
  if (elements.progressTrack) {
    elements.progressTrack.hidden = false;
    elements.progressTrack.setAttribute('aria-valuenow', String(pct));
  }
  if (elements.progressFill) elements.progressFill.style.width = `${pct}%`;
}

async function fetchManifest() {
  const response = await fetch('firmware/manifest.json', { cache: 'no-store' });
  if (response.status === 404) return null;
  if (!response.ok) throw new Error(`HTTP ${response.status}`);
  return parseFirmwareManifest(await response.text());
}

async function loadManifest() {
  setStatus('firmwareLoading');
  try {
    const loaded = await fetchManifest();
    if (!loaded) {
      manifest = null;
      document.body.dataset.firmware = 'missing';
      setStatus('firmwareMissing');
      if (elements.flashBtn) elements.flashBtn.disabled = true;
      return;
    }
    manifest = loaded;
    document.body.dataset.firmware = 'ready';
    renderManifest();
    if (elements.flashBtn) elements.flashBtn.disabled = false;
    setStatus('firmwareReady', { version: manifest.version });
  } catch (error) {
    console.error('firmware manifest failed', error);
    manifest = null;
    document.body.dataset.firmware = 'error';
    setError('firmwareLoadFailed', error.message);
    if (elements.flashBtn) elements.flashBtn.disabled = true;
  }
}

async function fetchFirmwareFiles() {
  const files = {};
  for (const part of manifest.parts) {
    const url = new URL(`firmware/${part.path}`, document.baseURI).href;
    const response = await fetch(url, { cache: 'no-store' });
    if (!response.ok) {
      throw new Error(`${part.path}: HTTP ${response.status}`);
    }
    files[part.path] = new Uint8Array(await response.arrayBuffer());
  }
  return files;
}

if (elements.flashBtn) {
  elements.flashBtn.addEventListener('click', async () => {
    if (busy || !manifest) return;
    busy = true;
    elements.flashBtn.disabled = true;
    logLines = [];
    if (elements.log) {
      elements.log.textContent = '';
      elements.log.hidden = false;
    }
    setProgress(0);
    setStatus('flashLoadingImage');
    try {
      // The tab may have stayed open across a firmware deploy. Refresh the
      // manifest before fetching the images so both belong to the same build;
      // online the worker answers network-first, offline it uses its cache.
      const latest = await fetchManifest();
      if (!latest) {
        manifest = null;
        throw new Error('HTTP 404');
      }
      manifest = latest;
      renderManifest();
      const files = await fetchFirmwareFiles();
      await verifyFirmwareParts(manifest, files);
      appendLog(`firmware ${manifest.version}: ${manifest.parts.length} parts verified (SHA-256)`);
      await flashFirmware(manifest, files, {
        onLog: appendLog,
        onStage: (stage) => {
          const key = {
            connecting: 'flashStageConnecting',
            writing: 'flashStageWriting',
            resetting: 'flashStageResetting',
          }[stage];
          if (key) setStatus(key);
        },
        onProgress: setProgress,
      });
      setProgress(1);
      setStatus('flashFirmwareDone');
      showToast(t('flashFirmwareDone'));
    } catch (error) {
      console.warn('firmware flash failed', error);
      setError('flashFirmwareFailed', error.message || String(error));
      appendLog(`ERROR: ${error.message || String(error)}`);
      showToast(`${t('flashFirmwareFailed')} ${error.message || error}`, 'error');
    } finally {
      busy = false;
      elements.flashBtn.disabled = !manifest;
      elements.flashBtn.textContent = t('flashFirmware');
    }
  });
}

document.querySelectorAll('.lang-btn').forEach((button) => {
  button.addEventListener('click', () => {
    if (button.dataset.lang === getLang()) return;
    setLang(button.dataset.lang);
    applyStaticLabels();
    renderStatus();
  });
});

if (elements.noSerial && !('serial' in navigator)) {
  elements.noSerial.hidden = false;
}

applyStaticLabels();
loadManifest();

const params = new URLSearchParams(window.location.search);
if ('serviceWorker' in navigator && !params.has('selftest')) {
  window.addEventListener('load', () => {
    navigator.serviceWorker.register('sw.js').catch((error) => {
      console.warn('offline cache unavailable', error);
    });
  });
}

window.__flasherReady = true;
