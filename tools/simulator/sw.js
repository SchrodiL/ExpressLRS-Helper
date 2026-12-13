/*
 * Offline shell for the theme editor.
 *
 * The editor is installed as an app, so every byte it needs at runtime has to
 * survive with the network gone: the modules, the stylesheet, the two vendored
 * libraries (opentype for TTF baking, esptool-js for flashing) and the icons.
 *
 * Strategy:
 *   - precache the whole shell on install, so the first run after install is
 *     already offline-capable;
 *   - serve cache-first for shell assets (they are versioned by CACHE_NAME);
 *   - network-first only for navigation, falling back to the cached index so a
 *     launch with no network still opens the editor.
 *
 * Bump CACHE_NAME whenever a shell file changes. The old cache is dropped on
 * activate, so users get the new build on their next launch.
 */

const CACHE_NAME = 'elrs-theme-v1';

const SHELL = [
  './',
  './index.html',
  './style.css',
  './manifest.webmanifest',
  './js/app.js',
  './js/anim-import.js',
  './js/bytes.js',
  './js/color.js',
  './js/flash.js',
  './js/fontbake.js',
  './js/format.js',
  './js/i18n.js',
  './js/palette.js',
  './js/quantize.js',
  './js/raster.js',
  './js/rle.js',
  './js/scenes.js',
  './js/script-runner.js',
  './js/theme-format.js',
  './js/theme.js',
  './vendor/esptool-js-0.7.1.js',
  './vendor/opentype.min.js',
  './icons/icon-192.png',
  './icons/icon-512.png',
  './icons/icon-maskable-512.png',
];

self.addEventListener('install', (event) => {
  event.waitUntil(
    caches
      .open(CACHE_NAME)
      // addAll rejects the whole install if one file is missing, which is what
      // we want: a half-cached shell would fail offline in confusing ways.
      .then((cache) => cache.addAll(SHELL))
      .then(() => self.skipWaiting()),
  );
});

self.addEventListener('activate', (event) => {
  event.waitUntil(
    caches
      .keys()
      .then((keys) => Promise.all(keys.filter((key) => key !== CACHE_NAME).map((key) => caches.delete(key))))
      .then(() => self.clients.claim()),
  );
});

self.addEventListener('fetch', (event) => {
  const { request } = event;

  if (request.method !== 'GET') return;

  const url = new URL(request.url);
  // Only the editor's own origin is ours to cache; never intercept anything
  // else, and never try to cache a serial-port or blob: request.
  if (url.origin !== self.location.origin) return;

  if (request.mode === 'navigate') {
    event.respondWith(
      fetch(request)
        .then((response) => {
          const copy = response.clone();
          caches.open(CACHE_NAME).then((cache) => cache.put(request, copy));
          return response;
        })
        .catch(() => caches.match(request).then((hit) => hit || caches.match('./index.html'))),
    );
    return;
  }

  event.respondWith(
    caches.match(request).then((hit) => {
      if (hit) return hit;
      return fetch(request).then((response) => {
        if (!response || response.status !== 200 || response.type !== 'basic') return response;
        const copy = response.clone();
        caches.open(CACHE_NAME).then((cache) => cache.put(request, copy));
        return response;
      });
    }),
  );
});
