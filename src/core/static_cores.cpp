#include "core/static_cores.hpp"

#include "core/core_registry.hpp"

#include <emscripten.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstring>
#include <filesystem>

namespace czx::core {

namespace {

constexpr const char* kC64Extensions =
    "d64|d71|d80|d81|d82|g64|g41|x64|t64|tap|prg|p00|crt|bin|zip|7z|gz|d6z|d7z|d8z|g6z|g4z|x6z|cmd|m3u|"
    "vfl|vsf|nib|nbz|d2m|d4m|/|tcrt";

// Libretro cores shipped by scripts/build-web.sh, in launcher order.
constexpr StaticCoreInfo kStaticCores[] = {
    {"quasi88", "PC-8801 (QUASI88)", "d88|m3u|t88|cmt", 2u, "quasi88"},
    {"bluemsx", "MSX (blueMSX)", "rom|ri|mx1|mx2|dsk|col|sg|sc|sf|cas|m3u", 1u, "bluemsx"},
    {"emuz700", "MZ-700 (EmuZ-700)", "mzt|mzf|m12|wav|cas|tap|t77|q20|d88|2d", 1u, "emuz700"},
    {"efm7", "FM-7 (eFM-7)", "d77|77d|d88|2d|t77|wav|m3u", 2u, "fm7"},
    {"efm77av", "FM77AV (eFM77AV)", "d77|77d|d88|2d|t77|wav|m3u", 2u, "fm7"},
    {"efm77av40", "FM77AV40 (eFM77AV40)", "d77|77d|d88|2d|t77|wav|m3u", 2u, "fm7"},
    {"vice_x64", "C64 (VICE x64)", kC64Extensions, 1u, "c64"},
    {"vice_x64sc", "C64 (VICE x64sc)", kC64Extensions, 1u, "c64"},
    {"np2kai", "PC-9801 (NP2kai)",
     "d88|88d|d98|98d|fdi|xdf|hdm|dup|2hd|tfd|nfd|hd4|hd5|hd9|fdd|h01|hdb|ddb|dd6|dcp|dcu|flp|img|ima|bin|fim|"
     "thd|nhd|hdi|vhd|slh|hdn|cmd",
     2u, "np2kai"},
    {"applewin", "Apple II (AppleWin)", "bin|do|dsk|nib|po|gz|woz|zip|2mg|2img|iie|apl|hdv|yaml|m3u", 2u, "apple2"},
    {"dosbox_pure", "IBM PC / DOS (DOSBox Pure)", "zip|dosz|exe|com|bat|iso|chd|cue|ins|img|ima|vhd|jrc|m3u|m3u8|conf", 1u,
     "dosbox_pure"},
    {"msx68k", "X68000 (msx68k)", "xdf|dim|2hd|2dd|hds|hdf|img|m3u", 2u, "msx68k"},
};
constexpr size_t kStaticCoreCount = std::size(kStaticCores);

std::atomic<bool> g_switch_requested{false};

const StaticCoreInfo& info_of(const czx_core_api_t* api) {
    return *static_cast<const StaticCoreInfo*>(api->api_data);
}

const czx_core_desc_t* stub_get_desc(const czx_core_api_t* api) {
    static std::array<czx_core_desc_t, kStaticCoreCount> descs{};
    const StaticCoreInfo& info = info_of(api);
    czx_core_desc_t& d = descs[static_cast<size_t>(&info - kStaticCores)];
    d = {CZX_CORE_API_VERSION, info.id, info.name, 60u, 1u, 44100u};
    return &d;
}

czx_core_instance_t* stub_create(const czx_core_api_t* api, const czx_host_t*) {
    // The app persists launcher state on its way out, so the next executable only
    // needs to know which core to launch.
    MAIN_THREAD_EM_ASM({ Module["czxNextCore"] = UTF8ToString($0); }, info_of(api).id);
    g_switch_requested.store(true, std::memory_order_release);
    return nullptr;
}

const char* stub_get_extensions(const czx_core_api_t* api) { return info_of(api).extensions; }
const char* stub_get_last_error(const czx_core_api_t*) { return "Loading core..."; }
uint32_t stub_get_drive_count(const czx_core_api_t* api) { return info_of(api).drive_count; }

const czx_core_api_t* stub_api(size_t index) {
    static std::array<czx_core_api_t, kStaticCoreCount> apis{};
    czx_core_api_t& api = apis[index];
    api.api_data = const_cast<StaticCoreInfo*>(&kStaticCores[index]);
    api.get_desc = stub_get_desc;
    api.create = stub_create;
    api.get_extensions = stub_get_extensions;
    api.get_last_error = stub_get_last_error;
    api.get_drive_count = stub_get_drive_count;
    return &api;
}

}  // namespace

void register_static_cores(CoreRegistry& registry) {
    const LinkedLibretroCore* linked = linked_libretro_core();
    for (size_t i = 0; i < kStaticCoreCount; ++i) {
        const char* id = kStaticCores[i].id;
        if (linked && std::strcmp(linked->id, id) == 0) {
            registry.load_libretro_core(std::string(id) + "_libretro.so");
        } else {
            registry.register_core(stub_api(i));
        }
    }
}

const char* static_machine_for_media(const std::string& filename) {
    const std::vector<std::string> ids = candidate_core_ids_for_media(filename);
    // The running core wins, also for formats too generic to identify on their own (zip).
    if (const LinkedLibretroCore* linked = linked_libretro_core()) {
        if (std::find(ids.begin(), ids.end(), linked->id) != ids.end()) return static_linked_machine();
        std::string ext = std::filesystem::path(filename).extension().string();
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (const StaticCoreInfo& info : kStaticCores) {
            if (ext.size() > 1 && std::strcmp(linked->id, info.id) == 0 &&
                ("|" + std::string(info.extensions) + "|").find("|" + ext.substr(1) + "|") != std::string::npos) {
                return info.machine_id;
            }
        }
    }
    for (const std::string& id : ids) {
        if (id == "g800") return "g800";
        for (const StaticCoreInfo& info : kStaticCores) {
            if (id == info.id) return info.machine_id;
        }
    }
    return nullptr;
}

const char* static_linked_machine() {
    const LinkedLibretroCore* linked = linked_libretro_core();
    for (const StaticCoreInfo& info : kStaticCores) {
        if (linked && std::strcmp(linked->id, info.id) == 0) return info.machine_id;
    }
    return nullptr;
}

bool static_core_switch_requested() noexcept {
    return g_switch_requested.load(std::memory_order_acquire);
}

}  // namespace czx::core
