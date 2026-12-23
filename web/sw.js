// Two jobs: make the app work offline, and add the COOP/COEP headers that
// SharedArrayBuffer requires but GitHub Pages cannot send.
const VERSION = '@CZX_WEB_VERSION@';  // replaced by scripts/build-web.sh
const ASSETS = ['./', @CZX_WEB_ASSETS@];
const CACHE = `czx-${VERSION}`;
const MODULE_CACHE = 'czx-modules';  // filled by app.js, which also removes old entries

self.addEventListener('install', (e) => {
  e.waitUntil(caches.open(CACHE).then((c) =>
    c.addAll(ASSETS.map((url) => new Request(url, { cache: 'reload' })))));
});

self.addEventListener('activate', (e) => {
  e.waitUntil((async () => {
    for (const key of await caches.keys()) {
      if (key.startsWith('czx-') && key !== CACHE && key !== MODULE_CACHE) await caches.delete(key);
    }
    await self.clients.claim();
  })());
});

self.addEventListener('message', (e) => {
  if (e.data === 'activate') self.skipWaiting();
});

function isolated(res) {
  if (res.type === 'opaque' || res.status === 0) return res;
  const headers = new Headers(res.headers);
  headers.set('Cross-Origin-Opener-Policy', 'same-origin');
  headers.set('Cross-Origin-Embedder-Policy', 'require-corp');
  headers.set('Cross-Origin-Resource-Policy', 'same-origin');
  return new Response(res.body, { status: res.status, statusText: res.statusText, headers });
}

self.addEventListener('fetch', (e) => {
  if (e.request.method !== 'GET' || new URL(e.request.url).origin !== location.origin) return;
  e.respondWith((async () => {
    const cache = await caches.open(CACHE);
    const hit = await cache.match(e.request, { ignoreSearch: true }) ||
      await (await caches.open(MODULE_CACHE)).match(e.request);
    return isolated(hit || await fetch(e.request));
  })());
});
