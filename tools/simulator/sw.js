/*
 * Offline shell for the theme editor.
 *
 * The editor is installed as an app, so every byte it needs at runtime has to
 * survive with the network gone: the modules, the stylesheet, the two vendored
 * libraries (opentype for TTF baking, esptool-js for flashing) and the icons.
 *
 * Strategy: stale-while-revalidate for everything, navigation included.
 *   - the cached copy answers immediately, so a launch never waits on the
 *     network and works with no network at all;
 *   - a fresh copy is fetched in the background and stored for the next launch.
 *
 * Navigation deliberately uses the same policy as the modules. If the HTML were
 * network-first while modules were cache-first, a deploy could pair a new module
 * with an old index.html for ten minutes (GitHub Pages sends max-age=600), which
 * is a worse failure than one launch of lag.
 *
 * Two rules keep the cache trustworthy:
 *   - only a successful, same-origin, basic response is stored. Caching a 5xx or
 *     a captive-portal page would overwrite a good offline copy with garbage and
 *     leave an installed user with no way back;
 *   - every background refresh is tied to event.waitUntil, so the worker is not
 *     killed before the write lands.
 *
 * Bump CACHE_NAME when the precache *list* changes (files added or removed).
 * Changed file contents need no bump: the background refresh replaces them on
 * the following launch.
 */

const CACHE_NAME = 'elrs-theme-v1';
// CacheStorage is shared by every app on the origin (schrodil.github.io hosts
// all of the owner's Pages sites), so cleanup must only ever touch our own
// caches. Deleting everything else would silently wipe a sibling app's data.
const CACHE_PREFIX = 'elrs-theme-';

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

/** Only a real, same-origin, fully successful response may enter the cache. */
function isCacheable(response) {
  return !!response && response.status === 200 && response.type === 'basic';
}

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
      .then((keys) => keys.filter((key) => key.startsWith(CACHE_PREFIX) && key !== CACHE_NAME))
      .then((stale) => Promise.all(stale.map((key) => caches.delete(key))))
      .then(() => self.clients.claim()),
  );
});

self.addEventListener('fetch', (event) => {
  const { request } = event;

  if (request.method !== 'GET') return;

  const url = new URL(request.url);
  // Only the editor's own origin is ours to handle.
  if (url.origin !== self.location.origin) return;

  event.respondWith(
    caches.match(request).then((hit) => {
      // cache: 'reload' bypasses Chrome's HTTP cache. Without it the refresh can
      // be answered from the disk cache and re-store the *old* bytes, so a deploy
      // would never reach an installed client (GitHub Pages sends max-age=600).
      const refresh = fetch(request, { cache: 'reload' })
        .then((response) => {
          if (isCacheable(response)) {
            const copy = response.clone();
            // waitUntil keeps the worker alive until the write lands; without it
            // a slow write is silently dropped when the response settles.
            event.waitUntil(
              caches
                .open(CACHE_NAME)
                .then((cache) => cache.put(request, copy))
                // A quota error must not surface as an unhandled rejection.
                .catch(() => {}),
            );
          }
          return response;
        })
        .catch(() => null);

      if (hit) return hit;

      return refresh.then((response) => {
        if (response && response.ok) return response;
        // Nothing cached and the network is gone (or answered with an error).
        // For a navigation, fall back to the app shell so the editor still
        // opens; otherwise fail plainly instead of handing back an error page
        // that would be cached and shown as the app.
        if (request.mode === 'navigate') {
          return caches.match('./index.html').then((shell) => shell || offlineResponse());
        }
        return offlineResponse();
      });
    }),
  );
});

function offlineResponse() {
  return new Response('', { status: 504, statusText: 'Offline' });
}
