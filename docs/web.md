# Web (WebAssembly / PWA)

## Build and run

```bash
source ~/emsdk/emsdk_env.sh        # Emscripten SDK (tested with 7.0.5)
rustup component add rust-src      # for the X68000 core (tested with Rust 1.93.1)
./scripts/build-web.sh             # output: dist-web/
python3 -m http.server -d dist-web 8000
```

Open `http://localhost:8000/`. HTTPS or localhost is required. To publish, set **Settings → Pages → Source** to *GitHub Actions* and run the *Deploy web build to GitHub Pages* workflow manually.

## Use

- **Import files** (or drag and drop) adds ROMs, matched by SHA-1, and media. While a machine is running, a file with one of its ROM names (see that machine's page) is accepted even if its SHA-1 is unknown, and media types shared by several machines (such as `.d88`) go to it. Files and saves stay in this browser (IndexedDB) and are never uploaded. A file can be up to 64 MB.
- The first visit downloads only the launcher and the built-in cores (about 1.6 MB). Each other machine (2–5 MB) is downloaded, with a progress bar, the first time it is launched; after that it also works offline.
- **Update** appears when a new version has been downloaded. It is also applied when you switch machines or close every czx tab.
- Keyboard shortcuts are the same as on the device (`Alt + 4…8`). Gamepads work too.
- `?core=<id>` starts a target or core directly (e.g. `fm7`, `efm77av`); `?lcd` uses the 320×170 Cardputer Zero display modes.

- Disk writes are saved about a second after the disk goes idle; wait that long before closing the tab.
- C64 **Accuracy: CycleAccurate** (x64sc) needs much more CPU than **Fast** (x64); prefer Fast on slower machines.
- Apple II: floppies are write-protected (AppleWin's default; there is no way to edit `applewin.cfg` here). Writes to `.hdv` images are saved. To boot one, also import `HDC-SmartPort.bin`.
- IBM PC / DOS: there is no recompiler for WebAssembly, so the CPU is interpreted and demanding games run slower than on native builds. SoundFonts (`.sf2`) cannot be imported.
- X68000: SRAM and SCSI disk writes are saved; floppy writes are not, as on the device.

## How it differs from the device build

| Topic | Web build |
| :--- | :--- |
| Cores | No `dlopen()`. Each libretro core is linked into its own `czx-<core>.wasm`; `czx-base.wasm` has the built-in cores. Picking a core from another module saves state and reloads the page with that module (`src/core/static_cores.cpp`). |
| Core restart | The device build gets fresh core globals from `dlclose()`/`dlopen()`. Here the core's `.data`/`.bss` are bracketed at link time and restored on every open (`src/platform/web/linked_core.cpp`). |
| Main loop | `EmulatorApp::run()` runs unchanged on a worker (`PROXY_TO_PTHREAD`). |
| Video | The worker publishes frames to shared memory; the page draws them with `Gles2Presenter` from `requestAnimationFrame`. |
| Audio | Shared ring buffer read by an AudioWorklet. |
| Storage | IDBFS saves a file only when it is closed, but cores keep disk images open, so `web/app.js` also saves after writes. The CSCP cores write images only on eject; `cmake/cscp_web/disk_flush.h` does it whenever the drives go idle. |
| Downloads | `web/sw.js` precaches everything except the per-core files. `web/app.js` fetches those on launch, checks them against the hashes in the generated `modules.js`, and refetches only changed files after an update. |
| Headers | `web/sw.js` adds the COOP/COEP headers needed for shared memory, which GitHub Pages cannot send. The first visit therefore reloads once. |

## Adding a libretro core

1. Add a `build_core` (or, for the CSCP emulators, `build_cscp_core`) call in `scripts/build-web.sh`, with LTO off (it would mix the core's data with everything else).
   WebAssembly traps on calls with mismatched arguments: fix any `function signature mismatch` linker warning with `cmake/web-patches/<id>.patch`, which is applied to the build copy only.
   A closed tab is a power cut: check that disk writes survive a reload.
2. Add a `czx_add_web_executable()` call in `cmake/web.cmake`.
3. Add it to `kStaticCores` in `src/core/static_cores.cpp`.
