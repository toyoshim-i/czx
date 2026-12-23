// WebAssembly platform backend.
//
// EmulatorApp::run() blocks on a worker (PROXY_TO_PTHREAD). A blocked worker can never
// flush an OffscreenCanvas, so the worker only publishes frames into shared memory and the
// browser main thread draws the latest one from requestAnimationFrame. Audio goes through a
// ring buffer read by an AudioWorklet (web/audio-worklet.js), input through the exports below.

#include "core/rom_catalog.hpp"
#include "core/static_cores.hpp"
#include "platform/gles2_presenter.hpp"
#include "platform/platform.hpp"

#include <emscripten.h>
#include <emscripten/html5.h>
#include <emscripten/html5_webgl.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <strings.h>
#include <mutex>
#include <string>
#include <vector>

namespace czx::platform {

namespace {

constexpr uint32_t kAudioRingFrames = 4096;  // power of two; ~93 ms, held half full
constexpr size_t kLcdPixels = static_cast<size_t>(video::kLcdWidth) * video::kLcdHeight;

struct Frame {
    bool native = false;
    std::vector<uint16_t> lcd;
    std::vector<uint32_t> xrgb;
    std::vector<uint32_t> overlay;
    NativeFrameView view{};
};

struct WebState {
    // Triple buffer: `back` is worker-only, `front` main-thread-only, `ready` is shared.
    Frame back;
    Frame ready;
    Frame front;
    bool ready_fresh = false;
    std::mutex frame_mtx;

    std::mutex input_mtx;
    std::vector<czx::input::RawKeyEvent> keys;
    std::vector<czx_key_t> held;
    std::vector<RawMouseEvent> mouse;
    uint32_t pad_now[2] = {};
    uint32_t pad_latched[2] = {};

    std::atomic<bool> paused{false};

    int16_t ring[kAudioRingFrames * 2] = {};
    std::atomic<uint32_t> ring_read{0};
    std::atomic<uint32_t> ring_write{0};

    // Main thread only.
    Gles2Presenter presenter;
    bool presenter_ready = false;
    bool have_front = false;
    int drawn_w = 0;
    int drawn_h = 0;
};

WebState& state() {
    static WebState s;
    return s;
}

void publish_back() {
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.frame_mtx);
    std::swap(s.back, s.ready);
    s.ready_fresh = true;
}

class WebDisplay final : public PlatformDisplay {
public:
    explicit WebDisplay(bool native) : native_(native) {}

    bool init() override { return true; }

    void present(const uint16_t* rgb565) override {
        if (!rgb565) return;
        Frame& f = state().back;
        f.native = false;
        f.lcd.assign(rgb565, rgb565 + kLcdPixels);
        publish_back();
    }

    bool supports_native_present() const override { return native_; }

    void present_native(const NativeFrameView& view) override {
        Frame& f = state().back;
        f.native = true;
        f.view = view;
        if (view.xrgb && view.width > 0 && view.height > 0) {
            f.xrgb.assign(view.xrgb, view.xrgb + static_cast<size_t>(view.width) * static_cast<size_t>(view.height));
        } else {
            f.xrgb.clear();
        }
        if (view.overlay_argb) {
            f.overlay.assign(view.overlay_argb, view.overlay_argb + kLcdPixels);
        } else {
            f.overlay.clear();
        }
        publish_back();
    }

    bool should_close() const override { return czx::core::static_core_switch_requested(); }
    bool is_fullscreen() const override { return native_; }
    double physical_display_dar() const override { return 0.0; }
    bool is_paused() const override { return state().paused.load(std::memory_order_relaxed); }
    const char* backend_name() const override { return "web-webgl"; }

private:
    bool native_;
};

class WebInput final : public PlatformInput {
public:
    bool init() override { return true; }

    void poll(std::vector<czx::input::RawKeyEvent>& out) override {
        auto& s = state();
        std::lock_guard<std::mutex> lock(s.input_mtx);
        // Keep a press and its release in different frames, otherwise cores that sample
        // the keyboard once per frame miss short taps.
        std::vector<czx_key_t> pressed;
        std::vector<czx::input::RawKeyEvent> deferred;
        for (const auto& ev : s.keys) {
            const auto same = [&](const czx::input::RawKeyEvent& d) { return d.key == ev.key; };
            const bool wait = std::any_of(deferred.begin(), deferred.end(), same) ||
                              (!ev.pressed && std::find(pressed.begin(), pressed.end(), ev.key) != pressed.end());
            if (wait) {
                deferred.push_back(ev);
                continue;
            }
            if (ev.pressed) pressed.push_back(ev.key);
            out.push_back(ev);
        }
        s.keys = std::move(deferred);
    }

    void poll_mouse(std::vector<RawMouseEvent>& out) override {
        auto& s = state();
        std::lock_guard<std::mutex> lock(s.input_mtx);
        out.insert(out.end(), s.mouse.begin(), s.mouse.end());
        s.mouse.clear();
    }

    void poll_gamepads(std::vector<GamepadState>& out) override {
        auto& s = state();
        std::lock_guard<std::mutex> lock(s.input_mtx);
        for (uint32_t p = 0; p < 2u; ++p) {
            out.push_back(GamepadState{p, s.pad_now[p] | s.pad_latched[p]});
            s.pad_latched[p] = 0u;
        }
    }

    const char* backend_name() const override { return "web-dom"; }
};

class WebAudio final : public PlatformAudio {
public:
    bool init(uint32_t sample_rate) override {
        auto& s = state();
        MAIN_THREAD_ASYNC_EM_ASM({ Module["czxAudioInit"]($0, $1, $2, $3, $4); },
                                 sample_rate, s.ring, kAudioRingFrames, &s.ring_read, &s.ring_write);
        return true;
    }

    void write_samples(const int16_t* stereo_s16, size_t frame_count) override {
        if (!stereo_s16) return;
        auto& s = state();
        const uint32_t r = s.ring_read.load(std::memory_order_acquire);
        const uint32_t w = s.ring_write.load(std::memory_order_relaxed);
        const uint32_t space = kAudioRingFrames - std::min(w - r, kAudioRingFrames);
        const uint32_t n = static_cast<uint32_t>(std::min<size_t>(frame_count, space));
        const int gain = muted_ ? 0 : percent_;
        for (uint32_t i = 0; i < n; ++i) {
            const size_t idx = static_cast<size_t>((w + i) % kAudioRingFrames) * 2u;
            s.ring[idx] = static_cast<int16_t>(stereo_s16[i * 2u] * gain / 100);
            s.ring[idx + 1u] = static_cast<int16_t>(stereo_s16[i * 2u + 1u] * gain / 100);
        }
        s.ring_write.store(w + n, std::memory_order_release);
    }

    double get_buffer_fill_ratio() const override {
        const auto& s = state();
        const uint32_t used = s.ring_write.load(std::memory_order_acquire) - s.ring_read.load(std::memory_order_acquire);
        return static_cast<double>(used) / static_cast<double>(kAudioRingFrames);
    }

    bool get_system_volume(SystemVolumeState& out) override {
        out = {percent_, muted_};
        return true;
    }
    bool adjust_system_volume(int delta_percent, SystemVolumeState& out) override {
        percent_ = std::clamp(percent_ + delta_percent, 0, 100);
        muted_ = false;
        return get_system_volume(out);
    }
    bool toggle_system_mute(SystemVolumeState& out) override {
        muted_ = !muted_;
        return get_system_volume(out);
    }

    const char* backend_name() const override { return "web-audioworklet"; }

private:
    int percent_ = 100;
    bool muted_ = false;
};

// KeyboardEvent.code -> key. Physical US positions, plus the JIS-only keys.
czx_key_t dom_code_to_czx(const char* code) noexcept {
    const size_t len = std::strlen(code);
    if (len == 4 && std::strncmp(code, "Key", 3) == 0 && code[3] >= 'A' && code[3] <= 'Z') {
        return static_cast<czx_key_t>(CZX_KEY_A + (code[3] - 'A'));
    }
    if (len == 6 && std::strncmp(code, "Digit", 5) == 0 && code[5] >= '0' && code[5] <= '9') {
        return static_cast<czx_key_t>(CZX_KEY_0 + (code[5] - '0'));
    }
    if (len == 7 && std::strncmp(code, "Numpad", 6) == 0 && code[6] >= '0' && code[6] <= '9') {
        return static_cast<czx_key_t>(CZX_KEY_0 + (code[6] - '0'));
    }
    if (code[0] == 'F' && len >= 2 && len <= 3 && code[1] >= '1' && code[1] <= '9') {
        const int n = (len == 2) ? (code[1] - '0') : ((code[1] - '0') * 10 + (code[2] - '0'));
        if (n >= 1 && n <= 12) return static_cast<czx_key_t>(CZX_KEY_F1 + (n - 1));
    }
    static constexpr struct {
        const char* code;
        czx_key_t key;
    } kMap[] = {
        {"Enter", CZX_KEY_ENTER},           {"NumpadEnter", CZX_KEY_ENTER},
        {"Escape", CZX_KEY_ESC},            {"Backspace", CZX_KEY_BACKSPACE},
        {"Tab", CZX_KEY_TAB},               {"Space", CZX_KEY_SPACE},
        {"Minus", CZX_KEY_MINUS},           {"Equal", CZX_KEY_EQUAL},
        {"BracketLeft", CZX_KEY_LEFTBRACE}, {"BracketRight", CZX_KEY_RIGHTBRACE},
        {"Backslash", CZX_KEY_BACKSLASH},   {"IntlBackslash", CZX_KEY_BACKSLASH},
        {"IntlRo", CZX_KEY_BACKSLASH},      {"IntlYen", CZX_KEY_BACKSLASH},
        {"Semicolon", CZX_KEY_SEMICOLON},   {"Quote", CZX_KEY_APOSTROPHE},
        {"Backquote", CZX_KEY_GRAVE},       {"Comma", CZX_KEY_COMMA},
        {"Period", CZX_KEY_DOT},            {"Slash", CZX_KEY_SLASH},
        {"ArrowUp", CZX_KEY_UP},            {"ArrowDown", CZX_KEY_DOWN},
        {"ArrowLeft", CZX_KEY_LEFT},        {"ArrowRight", CZX_KEY_RIGHT},
        {"Home", CZX_KEY_HOME},             {"End", CZX_KEY_END},
        {"PageUp", CZX_KEY_PAGEUP},         {"PageDown", CZX_KEY_PAGEDOWN},
        {"Insert", CZX_KEY_INSERT},         {"Delete", CZX_KEY_DELETE},
        {"ShiftLeft", CZX_KEY_LSHIFT},      {"ShiftRight", CZX_KEY_RSHIFT},
        {"ControlLeft", CZX_KEY_LCTRL},     {"ControlRight", CZX_KEY_RCTRL},
        {"AltLeft", CZX_KEY_LALT},          {"AltRight", CZX_KEY_RALT},
        // Numpad symbols have no key of their own; the codepoint selects the character.
        {"NumpadAdd", CZX_KEY_EQUAL},       {"NumpadSubtract", CZX_KEY_MINUS},
        {"NumpadMultiply", CZX_KEY_8},      {"NumpadDivide", CZX_KEY_SLASH},
        {"NumpadDecimal", CZX_KEY_DOT},     {"NumpadComma", CZX_KEY_COMMA},
        {"AudioVolumeMute", CZX_KEY_MUTE},  {"AudioVolumeDown", CZX_KEY_VOLUMEDOWN},
        {"AudioVolumeUp", CZX_KEY_VOLUMEUP},
    };
    for (const auto& m : kMap) {
        if (std::strcmp(m.code, code) == 0) return m.key;
    }
    return CZX_KEY_NONE;
}

bool ensure_presenter() {
    auto& s = state();
    if (s.presenter_ready) return true;
    static EMSCRIPTEN_WEBGL_CONTEXT_HANDLE ctx = 0;
    if (ctx <= 0) {
        EmscriptenWebGLContextAttributes attrs;
        emscripten_webgl_init_context_attributes(&attrs);
        attrs.alpha = false;
        attrs.depth = false;
        attrs.antialias = false;
        attrs.majorVersion = 1;
        ctx = emscripten_webgl_create_context("#canvas", &attrs);
        if (ctx <= 0) return false;
    }
    if (emscripten_webgl_make_context_current(ctx) != EMSCRIPTEN_RESULT_SUCCESS) return false;
    s.presenter_ready = s.presenter.init(emscripten_webgl_get_proc_address, false);
    return s.presenter_ready;
}

}  // namespace

PlatformBundle create_platform_bundle(const PlatformOptions& opts) {
    PlatformBundle bundle;
    bundle.display = std::make_unique<WebDisplay>(opts.desktop_native);
    bundle.input = std::make_unique<WebInput>();
    bundle.audio = std::make_unique<WebAudio>();
    return bundle;
}

}  // namespace czx::platform

// ---- Exports called by web/app.js on the browser main thread ----

using czx::platform::state;

namespace {

// ROM slot of the running core's machine that takes `filename`, or nullptr.
const czx::core::RomSlotSpec* running_machine_slot(const char* filename) {
    const char* machine = czx::core::static_linked_machine();
    const czx::core::MachineDoc* doc = machine ? czx::core::find_machine_doc(machine) : nullptr;
    if (!doc) return nullptr;
    for (const auto& slot : doc->slots) {
        if (strcasecmp(slot.canonical, filename) == 0) return &slot;
        for (const char* alias : slot.aliases) {
            if (strcasecmp(alias, filename) == 0) return &slot;
        }
    }
    return nullptr;
}

}  // namespace

extern "C" {

// Draws the newest frame; called on every requestAnimationFrame. Returns 0 only when WebGL is unavailable.
EMSCRIPTEN_KEEPALIVE int czx_web_draw(int width, int height) {
    auto& s = state();
    bool fresh = false;
    {
        std::lock_guard<std::mutex> lock(s.frame_mtx);
        if (s.ready_fresh) {
            std::swap(s.ready, s.front);
            s.ready_fresh = false;
            fresh = true;
        }
    }
    s.have_front |= fresh;
    if (!czx::platform::ensure_presenter()) return 0;
    if (!s.have_front || width <= 0 || height <= 0) return 1;
    // Draw only when something changed. Updating the canvas every frame starves the main
    // thread, which also serves the worker's file system calls, and makes cores start slowly.
    if (!fresh && width == s.drawn_w && height == s.drawn_h) return 1;
    s.drawn_w = width;
    s.drawn_h = height;

    auto& f = s.front;
    if (f.native) {
        f.view.xrgb = f.xrgb.empty() ? nullptr : f.xrgb.data();
        f.view.overlay_argb = f.overlay.empty() ? nullptr : f.overlay.data();
        s.presenter.present_native(width, height, f.view);
    } else {
        s.presenter.present_lcd(width, height, f.lcd.data());
    }
    return 1;
}

EMSCRIPTEN_KEEPALIVE void czx_web_gl_restored() {
    auto& s = state();
    s.presenter.cleanup();
    s.presenter_ready = false;
    s.drawn_w = 0;
}

EMSCRIPTEN_KEEPALIVE int czx_web_key(const char* code, int pressed, uint32_t codepoint) {
    const czx_key_t key = czx::platform::dom_code_to_czx(code);
    if (key == CZX_KEY_NONE) return 0;
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.input_mtx);
    const auto it = std::find(s.held.begin(), s.held.end(), key);
    const bool was_held = it != s.held.end();
    if (pressed && !was_held) s.held.push_back(key);
    if (!pressed) {
        if (!was_held) return 1;
        s.held.erase(it);
    }
    s.keys.push_back({key, pressed != 0, pressed != 0 && was_held, codepoint, 0u});
    return 1;
}

EMSCRIPTEN_KEEPALIVE void czx_web_release_keys() {
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.input_mtx);
    for (const czx_key_t key : s.held) {
        s.keys.push_back({key, false, false, 0u, 0u});
    }
    s.held.clear();
}

EMSCRIPTEN_KEEPALIVE void czx_web_mouse(int dx, int dy, uint32_t buttons) {
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.input_mtx);
    s.mouse.push_back({dx, dy, buttons});
}

EMSCRIPTEN_KEEPALIVE void czx_web_gamepad(uint32_t port, uint32_t buttons) {
    if (port >= 2u) return;
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.input_mtx);
    s.pad_latched[port] |= buttons & ~s.pad_now[port];
    s.pad_now[port] = buttons;
}

EMSCRIPTEN_KEEPALIVE void czx_web_set_paused(int paused) {
    state().paused.store(paused != 0, std::memory_order_relaxed);
}

// Installs a ROM or a media file. ROMs are matched by SHA-1; an unlisted dump is accepted only
// under a ROM name of the running core's machine, like SETUP's per-slot upload. Returns a message, "!"-prefixed on failure.
EMSCRIPTEN_KEEPALIVE const char* czx_web_import(const char* data_dir, const char* filename,
                                                const uint8_t* data, size_t size) {
    static std::string msg;
    const auto report = czx::core::import_rom_upload(data_dir, "auto", filename, data, size);
    if (!report.placed.empty()) {
        msg = "ROM: " + report.placed.front();
        if (report.placed.size() > 1) msg += " (+" + std::to_string(report.placed.size() - 1) + ")";
        return msg.c_str();
    }
    std::string saved;
    std::string err;
    if (const auto* slot = running_machine_slot(filename)) {
        if (czx::core::install_single_rom(data_dir, czx::core::static_linked_machine(), slot->id, filename,
                                          data, size, saved, err)) {
            msg = "ROM: " + saved + " (unlisted dump)";
        } else {
            msg = std::string("!") + filename + ": " + err;
        }
        return msg.c_str();
    }
    // Optional ROM that SETUP does not list; ".bin" would make it Apple II media. Needed to boot .hdv.
    if (strcasecmp(filename, "HDC-SmartPort.bin") == 0) {
        const std::filesystem::path path = std::filesystem::path(data_dir) / "roms/apple2/HDC-SmartPort.bin";
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
        out.close();
        msg = out ? "ROM: HDC-SmartPort.bin" : std::string("!") + filename + ": write failed";
        return msg.c_str();
    }
    const char* machine = czx::core::static_machine_for_media(filename);
    if (!machine) {
        msg = std::string("!") + filename + ": not a known ROM or supported media";
        return msg.c_str();
    }
    if (czx::core::install_media_file(data_dir, machine, filename, data, size, saved, err)) {
        msg = std::string(machine) + ": " + saved;
    } else {
        msg = std::string("!") + filename + ": " + err;
    }
    return msg.c_str();
}

}  // extern "C"
