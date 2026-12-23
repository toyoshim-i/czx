#pragma once

// Statically linked libretro cores, used by builds that cannot dlopen() (WebAssembly).
// Each executable links at most one libretro core; every other core shipped with the
// build is registered as a stub that asks the host to restart with the right executable.

#include <string>

namespace czx::core {

class CoreRegistry;

struct StaticCoreInfo {
    const char* id;          // core id, e.g. "bluemsx"
    const char* name;        // menu display name
    const char* extensions;  // libretro-style "rom|dsk|..."
    unsigned drive_count;
    const char* machine_id;  // rom_catalog MachineDoc id
};

struct LinkedLibretroCore {
    const char* id;
    void* (*find_symbol)(const char* name);
    // Puts the core's globals back to their program-start values, as dlclose() followed by
    // dlopen() would. Cores rely on this: retro_deinit() leaves stale state behind.
    void (*reload)();
};

// Defined once per executable. Returns nullptr when no libretro core is linked in.
const LinkedLibretroCore* linked_libretro_core() noexcept;

void register_static_cores(CoreRegistry& registry);

// Machine id owning `filename` among the cores available in this build, or nullptr.
// The linked core comes first: several machines share extensions such as .d88.
const char* static_machine_for_media(const std::string& filename);

// Machine id of the libretro core linked into this executable, or nullptr.
const char* static_linked_machine();

// True once a stub core was launched and the process should exit so the host can switch.
bool static_core_switch_requested() noexcept;

}  // namespace czx::core
