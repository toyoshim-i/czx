'use strict';

const DATA_DIR = '/home/web/czx';
const $ = (id) => document.getElementById(id);
const canvas = $('canvas');
let czx = null;       // Emscripten module once main() is running
let audio = null;     // { ctx, node, rate }

function say(text) { $('message').textContent = text; }
function overlay(text) {
  $('overlay-text').textContent = text;
  $('overlay').hidden = !text;
  $('progress').hidden = true;
  $('overlay-actions').hidden = true;
}

// ---- Cross-origin isolation / updates ----

const once = (target, type) => new Promise((r) => target.addEventListener(type, r, { once: true }));

// Returns false when the page is about to reload under the service worker.
async function prepareServiceWorker() {
  const sw = navigator.serviceWorker;
  if (!sw) {
    if (self.crossOriginIsolated) return true;
    throw new Error('This page needs HTTPS (or localhost) and service worker support.');
  }
  const reg = await sw.register('sw.js').catch((e) => {
    if (self.crossOriginIsolated) return null;  // offline, already installed
    throw e;
  });
  if (reg) watchForUpdate(reg);
  if (self.crossOriginIsolated) return true;
  overlay('Preparing for offline use…');
  if (!sw.controller) {
    const worker = reg.installing || reg.waiting || reg.active;
    await Promise.race([
      once(sw, 'controllerchange'),
      new Promise((_, fail) => worker.addEventListener('statechange', () => {
        if (worker.state === 'redundant') fail(new Error('Download failed. Reload to try again.'));
      })),
      // Hard reloads (Shift+Reload) are never controlled even though the worker is active.
      new Promise((r) => { if (reg.active) setTimeout(r, 500); }),
    ]);
  }
  if (sessionStorage.czxReloaded) {
    throw new Error('This browser does not allow shared memory (cross-origin isolation) here.');
  }
  sessionStorage.czxReloaded = '1';
  location.reload();
  return false;
}

// A new version is downloaded next to the running one and takes over when every czx tab is
// closed, on a core switch, or through the Update button. Do not switch during startup: Chrome
// holds the new worker back for 30 seconds when the page has just been loaded by the old one.
function watchForUpdate(reg) {
  const check = () => { $('update').hidden = !(reg.waiting && navigator.serviceWorker.controller); };
  reg.addEventListener('updatefound', () => reg.installing.addEventListener('statechange', check));
  check();
}

// Call right before navigating.
async function activateUpdate() {
  const sw = navigator.serviceWorker;
  const reg = await sw?.getRegistration();
  if (!reg || !reg.waiting) return;
  const changed = once(sw, 'controllerchange');
  reg.waiting.postMessage('activate');
  await Promise.race([changed, new Promise((r) => setTimeout(r, 2000))]);
}

// ---- Core modules ----
// The service worker precaches only the launcher and built-in cores. The other cores, listed
// with size and hash in modules.js (CORE_FILES), are downloaded when first launched.

const MODULE_CACHE = 'czx-modules';  // also in sw.js
const moduleUrl = (file) => `${file.name}?v=${file.hash}`;

class StaleError extends Error {}

async function fetchModuleFile(file, state) {
  const res = await fetch(moduleUrl(file), { cache: 'no-cache' });
  if (res.status === 404) throw new StaleError(`${file.name} is missing on the server.`);
  if (!res.ok) throw new Error(`The server answered ${res.status}.`);
  const data = new Uint8Array(file.size);
  const reader = res.body.getReader();
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    if (state.bytes + value.length > file.size) throw new StaleError(`${file.name} has changed.`);
    data.set(value, state.bytes);
    state.bytes += value.length;
  }
  // The server may already have a newer build that does not match this page.
  const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', data));
  const hash = Array.from(digest, (b) => b.toString(16).padStart(2, '0')).join('');
  if (!hash.startsWith(file.hash)) throw new StaleError(`${file.name} has changed.`);
  const cache = await caches.open(MODULE_CACHE);
  await cache.put(moduleUrl(file), new Response(data, { headers: { 'Content-Type': res.headers.get('Content-Type') || '' } }));
}

async function missingFiles(core) {
  const cache = await caches.open(MODULE_CACHE);
  const missing = [];
  for (const file of CORE_FILES[core] || []) {
    if (!await cache.match(moduleUrl(file))) missing.push(file);
  }
  return missing;
}

// Resolves once `core` can be started, showing a progress bar while it downloads. Resolves to
// false if the user prefers the launcher after a failure.
async function waitForCore(core) {
  for (;;) {
    const files = await missingFiles(core);
    if (!files.length) return true;
    const total = files.reduce((n, f) => n + f.size, 0);
    const mb = (n) => (n / 1048576).toFixed(1);
    const entries = files.map((file) => {
      const entry = { bytes: 0 };
      entry.promise = fetchModuleFile(file, entry);
      return entry;
    });
    const bar = $('progress');
    const show = () => {
      const bytes = entries.reduce((n, e) => n + e.bytes, 0);
      overlay(`Downloading ${core}…\n${mb(bytes)} / ${mb(total)} MB`);
      bar.max = total;
      bar.value = bytes;
      bar.hidden = false;
    };
    show();
    const timer = setInterval(show, 100);
    const results = await Promise.allSettled(entries.map((e) => e.promise));
    clearInterval(timer);
    const failure = results.find((r) => r.status === 'rejected');
    if (!failure) {
      overlay('Loading…');
      return true;
    }
    if (failure.reason instanceof StaleError && await updateReady()) {
      await activateUpdate();
      location.replace(`?core=${encodeURIComponent(core)}`);
      return new Promise(() => {});
    }
    overlay(`Could not download ${core}.\n${navigator.onLine ? failure.reason.message : 'You are offline.'}`);
    $('overlay-actions').hidden = false;
    const retry = await Promise.race([
      once($('retry'), 'click').then(() => true),
      once($('to-launcher'), 'click').then(() => false),
    ]);
    if (!retry) return false;
  }
}

// Looks for a newer published version; true once it is installed and waiting.
async function updateReady() {
  const reg = await navigator.serviceWorker?.getRegistration();
  if (!reg) return false;
  await reg.update().catch(() => {});
  const worker = reg.installing;
  if (worker) {
    overlay('Updating czx…');
    await new Promise((r) => worker.addEventListener('statechange', () => { if (worker.state !== 'installing') r(); }));
  }
  return !!reg.waiting;
}

// Drops files left over from older versions.
async function cleanModuleCache() {
  const cache = await caches.open(MODULE_CACHE);
  const current = new Set(Object.values(CORE_FILES).flat().map((f) => new URL(moduleUrl(f), location.href).href));
  for (const req of await cache.keys()) {
    if (!current.has(req.url)) await cache.delete(req);
  }
}

// ---- Storage ----

function syncfs(FS, populate) {
  return new Promise((ok, fail) => FS.syncfs(populate, (err) => (err ? fail(err) : ok())));
}

// autoPersist saves a file when it is closed, but cores keep disk images open for as long as
// they are inserted. Save shortly after a write too, and at once when the page is hidden.
function persistOpenFiles(IDBFS, root) {
  let timer = 0;
  const save = () => {
    clearTimeout(timer);
    timer = 0;
    IDBFS.queuePersist(root.mount);
  };
  const ops = root.node_ops;  // shared by every node of this mount
  const { mknod } = ops;
  ops.mknod = (...args) => {
    const node = mknod(...args);
    const { write } = node.stream_ops;
    if (write) {
      node.stream_ops.write = (...w) => {
        timer ||= setTimeout(save, 1000);
        return write(...w);
      };
    }
    return node;
  };
  document.addEventListener('visibilitychange', () => { if (document.hidden && timer) save(); });
}

function mountData(module) {
  const { FS, IDBFS } = module;
  // By default the database is closed as soon as main() returns, cutting off saves that are
  // still in flight. onExit() below does the final sync, so keep it open.
  IDBFS.quit = () => {};
  FS.mkdirTree(DATA_DIR);
  persistOpenFiles(IDBFS, FS.mount(IDBFS, { autoPersist: true }, DATA_DIR));
  module.addRunDependency('czx-data');
  syncfs(FS, true)
    .catch((e) => say(`Saved data could not be read: ${e.message || e}`))
    .finally(() => module.removeRunDependency('czx-data'));
}

// ---- Audio ----

function initAudio(module, rate, ring, frames, readPos, writePos) {
  if (audio && audio.rate === rate) return;
  if (audio) {
    if (audio.node) audio.node.port.postMessage('stop');
    audio.ctx.close();
  }
  const ctx = new AudioContext({ sampleRate: rate, latencyHint: 'interactive' });
  const current = audio = { ctx, rate, node: null };
  ctx.audioWorklet.addModule('audio-worklet.js').then(() => {
    if (audio !== current) return;
    current.node = new AudioWorkletNode(ctx, 'czx-audio', {
      numberOfInputs: 0,
      outputChannelCount: [2],
      processorOptions: { memory: module.HEAPU8.buffer, ring, frames, readPos, writePos },
    });
    current.node.connect(ctx.destination);
  }).catch((e) => { if (audio === current) say(`No sound: ${e.message}`); });
}

function resumeAudio() {
  if (audio && audio.ctx.state !== 'running' && !document.hidden) audio.ctx.resume();
}

// ---- Input ----

function sendKey(code, pressed, codepoint = 0) {
  return czx ? czx.ccall('czx_web_key', 'number', ['string', 'number', 'number'], [code, pressed ? 1 : 0, codepoint]) : 0;
}

function bindKeyboard() {
  const isUi = (e) => e.target instanceof HTMLButtonElement && ['Enter', 'Space', 'Tab'].includes(e.code);
  const onKey = (e) => {
    const pressed = e.type === 'keydown';
    if (pressed) resumeAudio();
    // Leave browser essentials alone: Cmd shortcuts, F11 full screen, F12 / Ctrl+Shift+I dev tools.
    if (isUi(e) || e.isComposing) return;
    if (pressed && (e.metaKey || e.code === 'F11' || e.code === 'F12' || (e.ctrlKey && e.shiftKey && e.code === 'KeyI'))) return;
    const printable = !e.ctrlKey && !e.altKey && e.key.length === 1 && e.key >= ' ' && e.key < '\x7f';
    if (sendKey(e.code, pressed, pressed && printable ? e.key.charCodeAt(0) : 0)) e.preventDefault();
  };
  addEventListener('keydown', onKey);
  addEventListener('keyup', onKey);
  addEventListener('blur', () => czx && czx._czx_web_release_keys());
}

function bindButtons() {
  for (const b of document.querySelectorAll('[data-combo]')) {
    b.addEventListener('click', () => {
      const codes = b.dataset.combo.split(' ');
      for (const c of codes) sendKey(c, true);
      for (const c of codes.reverse()) sendKey(c, false);
      canvas.focus();
    });
  }
  for (const b of document.querySelectorAll('[data-key]')) {
    const up = () => { b.classList.remove('down'); sendKey(b.dataset.key, false); };
    b.addEventListener('pointerdown', (e) => {
      e.preventDefault();
      b.setPointerCapture(e.pointerId);
      b.classList.add('down');
      sendKey(b.dataset.key, true);
    });
    b.addEventListener('pointerup', up);
    b.addEventListener('pointercancel', up);
  }
  $('fullscreen').hidden = !document.fullscreenEnabled;
  $('fullscreen').addEventListener('click', () => {
    document.documentElement.requestFullscreen();
    canvas.focus();
  });
}

function bindMouse() {
  // DOM: 1 left, 2 right, 4 middle. Same bit order as CZX_MOUSE_*.
  const send = (e) => {
    if (e.pointerType === 'mouse' && czx) czx._czx_web_mouse(Math.round(e.movementX), Math.round(e.movementY), e.buttons & 7);
  };
  for (const type of ['pointermove', 'pointerdown', 'pointerup']) canvas.addEventListener(type, send);
  canvas.addEventListener('pointerdown', () => canvas.focus());
  canvas.addEventListener('contextmenu', (e) => e.preventDefault());
}

// Standard Gamepad button index -> CZX_PAD_* bit.
const PAD_BITS = { 12: 0, 13: 1, 14: 2, 15: 3, 0: 4, 1: 5, 2: 6, 3: 7, 8: 8, 9: 9, 16: 10, 4: 11, 5: 12 };

function pollGamepads() {
  const pads = [...navigator.getGamepads()].filter(Boolean);
  for (let port = 0; port < 2; ++port) {
    let mask = 0;
    const pad = pads[port];
    if (pad) {
      for (const [btn, bit] of Object.entries(PAD_BITS)) {
        if (pad.buttons[btn] && pad.buttons[btn].pressed) mask |= 1 << bit;
      }
      const [x = 0, y = 0] = pad.axes;
      if (y < -0.5) mask |= 1;
      if (y > 0.5) mask |= 2;
      if (x < -0.5) mask |= 4;
      if (x > 0.5) mask |= 8;
    }
    czx._czx_web_gamepad(port, mask);
  }
}

// ---- File import ----

async function importFiles(files) {
  if (!czx) return;
  const results = [];
  for (const file of files) {
    const bytes = new Uint8Array(await file.arrayBuffer());
    const ptr = czx._malloc(bytes.length || 1);
    if (!ptr) { results.push(`${file.name}: file is too large`); continue; }
    new Uint8Array(czx.wasmMemory.buffer).set(bytes, ptr);  // HEAPU8 can be stale after memory growth
    const msg = czx.ccall('czx_web_import', 'string', ['string', 'string', 'number', 'number'],
      [DATA_DIR, file.name, ptr, bytes.length]);
    czx._free(ptr);
    results.push(msg.startsWith('!') ? `Not imported — ${msg.slice(1)}` : `Imported ${msg}`);
  }
  say(results.join(' / '));
  await syncfs(czx.FS, false).catch((e) => say(`Could not save files: ${e.message || e}`));
  if (navigator.storage && navigator.storage.persist) navigator.storage.persist();
}

function bindImport() {
  const input = $('files');
  $('import').addEventListener('click', () => input.click());
  input.addEventListener('change', async () => {
    await importFiles([...input.files]);
    input.value = '';
    canvas.focus();
  });
  addEventListener('dragover', (e) => e.preventDefault());
  addEventListener('drop', (e) => {
    e.preventDefault();
    importFiles([...e.dataTransfer.files]);
  });
}

// ---- Boot ----

function frame() {
  if (!czx) return;
  requestAnimationFrame(frame);
  const w = Math.round(canvas.clientWidth * devicePixelRatio);
  const h = Math.round(canvas.clientHeight * devicePixelRatio);
  if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; }
  pollGamepads();
  if (!czx._czx_web_draw(w, h)) {
    czx = null;
    overlay('WebGL is not available.');
  }
}

async function onExit(module) {
  czx = null;
  await syncfs(module.FS, false).catch((e) => console.error(e));
  if (module.czxNextCore) {
    await activateUpdate();
    location.replace(`?core=${encodeURIComponent(module.czxNextCore)}`);
  } else {
    overlay('czx has quit. Reload the page to start again.');
  }
}

async function boot() {
  if (!await prepareServiceWorker()) return;
  delete sessionStorage.czxReloaded;
  overlay('Loading…');

  const params = new URLSearchParams(location.search);
  const core = /^[a-z0-9_]+$/.test(params.get('core') || '') ? params.get('core') : '';
  const args = ['--data-dir', DATA_DIR];
  if (params.has('lcd')) args.push('--lcd');
  if (core) args.push('--launch', core);
  const isModule = Object.hasOwn(CORE_FILES, core);
  if (isModule && !await waitForCore(core)) return location.replace(location.pathname);
  // A manual reload should come back to the launcher.
  history.replaceState(null, '', location.pathname);

  const name = isModule ? `czx-${core}` : 'czx-base';
  const versions = new Map((CORE_FILES[isModule ? core : ''] || []).map((f) => [f.name, moduleUrl(f)]));
  const locate = (file) => versions.get(file) || file;
  await new Promise((ok, fail) => {
    const s = document.createElement('script');
    s.src = locate(`${name}.js`);
    s.onload = ok;
    s.onerror = () => fail(new Error(`Could not load ${name}.js`));
    document.head.append(s);
  });

  const module = {
    arguments: args,
    canvas,
    locateFile: locate,
    preRun: [mountData],
    czxAudioInit: (...a) => initAudio(module, ...a),
    onAbort: (why) => { czx = null; overlay(`czx stopped unexpectedly.\n${why}\nReload the page to restart.`); },
    onExit: () => onExit(module),
  };
  czx = await createCzx(module);
  overlay('');
  canvas.focus();
  const visibility = () => {
    if (!czx) return;
    czx._czx_web_set_paused(document.hidden ? 1 : 0);
    if (audio) document.hidden ? audio.ctx.suspend() : audio.ctx.resume();
  };
  document.addEventListener('visibilitychange', visibility);
  visibility();
  canvas.addEventListener('webglcontextlost', (e) => e.preventDefault());
  canvas.addEventListener('webglcontextrestored', () => czx && czx._czx_web_gl_restored());
  requestAnimationFrame(frame);
  cleanModuleCache().catch(() => {});
}

bindKeyboard();
bindButtons();
bindMouse();
bindImport();
$('update').addEventListener('click', async () => { await activateUpdate(); location.reload(); });
addEventListener('pointerdown', resumeAudio);
boot().catch((e) => { console.error(e); overlay(e.message || String(e)); });
