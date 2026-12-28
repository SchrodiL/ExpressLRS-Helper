/*
 * Offline shell for the theme editor.
 *
 * The editor is installed as an app, so every byte it needs at runtime has to
 * survive with the network gone: the modules, the stylesheet, the two vendored
 * libraries (opentype for TTF baking, esptool-js for flashing) and the icons.
 *
 * Strategy: stale-while-revalidate for the shell, network-first for the
 * firmware payload (firmware/manifest.json and the images it names).
 *   - shell files answer from cache immediately, so a launch never waits on the
 *     network and works with no network at all; a fresh copy is fetched in the
 *     background and stored for the next launch;
 *   - firmware files go to the network first and refresh the cache, falling
 *     back to the cached copy only when offline. Firmware is rebuilt and
 *     replaced independently of sw.js, so serving it stale-while-revalidate
 *     would flash the previous release on the first visit after a deploy (or
 *     pair a fresh manifest with stale images).
 *
 * Shell navigation deliberately uses the same policy as the modules. If the
 * HTML were network-first while modules were cache-first, a deploy could pair a
 * new module with an old index.html (GitHub Pages sends max-age=600), which is
 * a worse failure than one launch of lag.
 *
 * Three rules keep the cache trustworthy:
 *   - only a successful, same-origin, basic response is stored. Caching a 5xx or
 *     a captive-portal page would overwrite a good offline copy with garbage and
 *     leave an installed user with no way back;
 *   - the background refresh is started synchronously and handed to
 *     event.waitUntil before respondWith, so the worker is not killed before the
 *     write lands. Calling waitUntil later throws InvalidStateError once
 *     respondWith has settled, which silently drops the write;
 *   - a failed request is reported as what it was. A same-origin 404 is passed
 *     through, not rewritten as "offline"; only a real network failure falls
 *     back to the cached shell.
 *
 * Bump CACHE_NAME when the precache *list* changes (files added or removed).
 * Changed file contents need no bump: the background refresh replaces them on
 * the following launch.
 */

const CACHE_NAME = 'elrs-theme-v8';
// CacheStorage is shared by every app on the origin (schrodil.github.io hosts
// all of the owner's Pages sites), so cleanup must only ever touch our own
// caches. Deleting everything else would silently wipe a sibling app's data.
// Constraint on future names: no sibling app may use a cache named
// `elrs-theme-*`, or its cache would be collected here.
const CACHE_PREFIX = 'elrs-theme-';

// Absolute, so it resolves correctly when the app is served from a subpath
// (GitHub Pages serves this at /ExpressLRS-Helper/).
const SCOPE_URL = new URL('./', self.location).href;
const FIRMWARE_PREFIX = new URL('firmware/', SCOPE_URL).pathname;
const FIRMWARE_MANIFEST_PATH = new URL('firmware/manifest.json', SCOPE_URL).pathname;
const FIRMWARE_PART_PATH_RE = /^[A-Za-z0-9][A-Za-z0-9._-]*(?:\/[A-Za-z0-9._-]+)*$/;

const SHELL = [
  './',
  './index.html',
  './flash.html',
  './style.css',
  './manifest.webmanifest',
  './update.json',
  './js/app.js',
  './js/anim-import.js',
  './js/bytes.js',
  './js/color.js',
  './js/firmware.js',
  './js/flash.js',
  './js/flasher.js',
  './js/fontbake.js',
  './js/format.js',
  './js/i18n.js',
  './js/page-capture.js',
  './js/palette.js',
  './js/quantize.js',
  './js/raster.js',
  './js/rle.js',
  './js/rv32.js',
  './js/rv32-simulator.js',
  './js/scenes.js',
  './js/script-runner.js',
  './js/simulator.js',
  './js/theme-format.js',
  './js/theme.js',
  './vendor/esptool-js-0.7.1.js',
  './vendor/opentype.min.js',
  './vendor/ui.rv32.elf',
  './vendor/ui.wasm',
  './icons/icon-192.png',
  './icons/icon-512.png',
  './icons/icon-maskable-512.png',
  './previews/device.png',
  './previews/quick0.png',
  './previews/quick1.png',
  './previews/quick2.png',
  './previews/quick3.png',
  './previews/quick4.png',
  './previews/quick5.png',
];

/** Only a real, same-origin, fully successful response may enter the cache. */
function isCacheable(response) {
  return !!response && response.status === 200 && response.type === 'basic';
}

/**
 * The firmware payload (flasher images + manifest.json) is built in CI and is
 * not part of the static shell list because local checkouts do not have it.
 * When a manifest is published, cache it and every image it names so the
 * flasher also works offline; when there is no manifest (plain local server),
 * skip it without breaking the editor's offline install.
 */
async function fetchFirmwareParts(manifest) {
  if (!manifest || !Array.isArray(manifest.parts) || manifest.parts.length === 0) {
    throw new Error('firmware manifest has no parts');
  }
  const parts = [];
  for (const part of manifest.parts) {
    const path = part && typeof part.path === 'string' ? part.path : '';
    if (!FIRMWARE_PART_PATH_RE.test(path) || path.split('/').includes('..')) {
      throw new Error(`invalid firmware part path in manifest: ${path || '(missing)'}`);
    }
    const url = new URL(`firmware/${path}`, SCOPE_URL).href;
    const partResponse = await fetch(url, { cache: 'reload' });
    if (!isCacheable(partResponse)) {
      throw new Error(`firmware part unavailable: ${url}`);
    }
    parts.push([url, partResponse]);
  }
  return parts;
}

async function precacheFirmware(cache) {
  const manifestUrl = new URL('firmware/manifest.json', SCOPE_URL).href;
  let response;
  try {
    response = await fetch(manifestUrl, { cache: 'reload' });
  } catch {
    return; // no network during install; the shell addAll above already ran
  }
  if (!response.ok) return; // 404 locally: no firmware staged
  if (!isCacheable(response)) return;
  // Clone before parsing: the original response body is stored in the cache.
  let manifest;
  try {
    manifest = await response.clone().json();
  } catch {
    throw new Error('firmware/manifest.json is not valid JSON');
  }
  const parts = await fetchFirmwareParts(manifest);
  // Store only after every part arrived, so a failed download never leaves a
  // half-cached payload behind.
  await cache.put(manifestUrl, response);
  for (const [url, partResponse] of parts) {
    await cache.put(url, partResponse);
  }
}

async function cacheFirmwareResponse(cache, request, response) {
  // Only the manifest can announce a new build. When its bytes changed,
  // fetch every image it names before replacing the cached manifest, so the
  // cache never holds a fresh manifest paired with stale images.
  if (new URL(request.url).pathname === FIRMWARE_MANIFEST_PATH) {
    const cached = await cache.match(request);
    const cachedText = cached ? await cached.text() : null;
    const freshText = await response.clone().text();
    if (cachedText !== freshText) {
      const manifest = JSON.parse(freshText);
      const parts = await fetchFirmwareParts(manifest);
      await cache.put(request, response.clone());
      for (const [url, partResponse] of parts) {
        await cache.put(url, partResponse);
      }
      return;
    }
  }
  await cache.put(request, response.clone());
}

async function handleFirmwareRequest(request) {
  let response;
  try {
    // bypass the browser HTTP cache (GitHub Pages sends max-age=600)
    response = await fetch(request, { cache: 'reload' });
  } catch {
    const hit = await caches.match(request);
    return hit || offlineResponse();
  }
  if (isCacheable(response)) {
    try {
      const cache = await caches.open(CACHE_NAME);
      await cacheFirmwareResponse(cache, request, response);
    } catch (error) {
      // A failed cache refresh must not hide a valid network response; the
      // old cache copy stays intact for offline use.
      console.warn('firmware cache update skipped:', error.message || error);
    }
  }
  return response;
}

self.addEventListener('install', (event) => {
  event.waitUntil(
    caches
      .open(CACHE_NAME)
      // addAll rejects the whole install if one file is missing, which is what
      // we want: a half-cached shell would fail offline in confusing ways.
      .then((cache) => cache.addAll(SHELL).then(() =>
        // Firmware is optional for the editor: a missing part or transient
        // network failure must not abort the offline shell installation.
        precacheFirmware(cache).catch((error) => {
          console.warn('firmware precache skipped:', error.message || error);
        }),
      ))
      .then(() => self.skipWaiting()),
  );
});

self.addEventListener('activate', (event) => {
  event.waitUntil(
    caches
      .keys()
      .then((keys) => keys.filter((key) => key.startsWith(CACHE_PREFIX) && key !== CACHE_NAME))
      .then((stale) => Promise.all(stale.map((key) => caches.delete(key))))
      .then(() => self.clients.claim()),
  );
});

/** The cached document, by absolute URL so a subpath deployment resolves it. */
function matchShell() {
  return caches.match(new URL('index.html', SCOPE_URL).href, { ignoreSearch: true });
}

/**
 * Is this navigation one the shell can actually serve?
 *
 * index.html uses relative URLs (js/, style.css), so serving it for a deep path
 * would resolve those one level too deep and produce a blank page. Only the app
 * root and index.html itself get the shell; anything else is a genuine 404 and
 * must stay one.
 */
function shellCanAnswer(request) {
  const path = new URL(request.url).pathname;
  const scopePath = new URL(SCOPE_URL).pathname;
  return path === scopePath || path === `${scopePath}index.html`;
}

self.addEventListener('fetch', (event) => {
  const { request } = event;

  if (request.method !== 'GET') return;

  const url = new URL(request.url);
  // Only the editor's own origin is ours to handle.
  if (url.origin !== self.location.origin) return;

  // Firmware is deployed independently of sw.js: always try the network first
  // so an installed client gets the current release, with the cache as the
  // offline fallback.
  if (url.pathname.startsWith(FIRMWARE_PREFIX)) {
    event.respondWith(handleFirmwareRequest(request));
    return;
  }

  // cache: 'reload' bypasses Chrome's HTTP cache. Without it the refresh is
  // answered from the disk cache and re-stores the *old* bytes, so a deploy
  // would never reach an installed client (GitHub Pages sends max-age=600).
  const refresh = fetch(request, { cache: 'reload' })
    .then((response) => {
      if (!isCacheable(response)) return response;
      const copy = response.clone();
      return caches
        .open(CACHE_NAME)
        .then((cache) => cache.put(request, copy))
        .then(() => response);
    })
    // A network failure is not an error here: the cached copy answers.
    .catch(() => null);

  // Started synchronously above and extended here, while the event is still
  // being dispatched. waitUntil after respondWith settles throws
  // InvalidStateError, which is why the write used to be silently dropped.
  event.waitUntil(
    refresh.then(
      () => {},
      () => {},
    ),
  );

  event.respondWith(
    caches.match(request).then((hit) => {
      if (hit) return hit;

      return refresh.then((response) => {
        // Pass a real response through untouched, including 404 and 500: the
        // caller asked for it and a truthful status beats a fabricated one.
        if (response) return response;

        // The network is gone. Serve the shell only where it can actually work.
        if (request.mode === 'navigate' && shellCanAnswer(request)) {
          return matchShell().then((shell) => shell || offlineResponse());
        }
        return offlineResponse();
      });
    }),
  );
});

function offlineResponse() {
  return new Response('', { status: 504, statusText: 'Offline' });
}
