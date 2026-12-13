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
 *   - stale-while-revalidate for shell assets: serve the cached copy
 *     immediately, fetch a fresh one in the background and store it. The user
 *     never waits on the network, and a new deploy lands on the next launch
 *     without anyone having to remember to bump a version by hand;
 *   - network-first for navigation, falling back to the cached index so a
 *     launch with no network still opens the editor.
 *
 * Bump CACHE_NAME when the precache *list* changes (files added or removed).
 * Changed file contents need no bump, because stale-while-revalidate replaces
 * them on the following launch.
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
      // Navigation stays network-first so a new index.html is picked up at once,
      // but it must NOT pass cache: 'reload'. Chrome revalidates a navigation on
      // its own, and forcing a reload would make every launch wait on the
      // network, which defeats the offline-first behaviour below.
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
      // Refresh in the background whether or not there was a hit: the cached
      // copy answers this request, and the next launch gets the new build.
      const refresh = fetch(request, { cache: 'reload' })
        .then((response) => {
          if (response && response.status === 200 && response.type === 'basic') {
            const copy = response.clone();
            caches.open(CACHE_NAME).then((cache) => cache.put(request, copy));
          }
          return response;
        })
        .catch(() => null);

      if (hit) return hit;
      return refresh.then((response) => {
        if (response) return response;
        // Nothing cached and the network is gone: a clear failure beats a
        // confusing half-rendered page.
        return new Response('offline and not cached', { status: 504, statusText: 'Offline' });
      });
    }),
  );
});
