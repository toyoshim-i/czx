// Compiled once per web executable. CZX_LINKED_CORE_ID names the libretro core that is
// linked into that executable; it is undefined for the base (built-in cores only) one.

#include <emscripten/threading.h>
#include "core/static_cores.hpp"
#include "czx/libretro.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#if defined(CZX_LINKED_CORE_ID)

extern "C" {
unsigned retro_api_version(void);
void retro_init(void);
void retro_deinit(void);
void retro_get_system_info(struct retro_system_info*);
void retro_get_system_av_info(struct retro_system_av_info*);
void retro_set_environment(retro_environment_t);
void retro_set_video_refresh(retro_video_refresh_t);
void retro_set_audio_sample(retro_audio_sample_t);
void retro_set_audio_sample_batch(retro_audio_sample_batch_t);
void retro_set_input_poll(retro_input_poll_t);
void retro_set_input_state(retro_input_state_t);
void retro_set_controller_port_device(unsigned, unsigned);
void retro_reset(void);
void retro_run(void);
bool retro_load_game(const struct retro_game_info*);
void retro_unload_game(void);

// core_data_mark.c
extern char czx_core_data_begin[], czx_core_data_end[];
extern char czx_core_bss_begin[], czx_core_bss_end[];
}

namespace {

void* find_symbol(const char* name) {
#define CZX_SYM(fn) \
    if (std::strcmp(name, #fn) == 0) return reinterpret_cast<void*>(&fn)
    CZX_SYM(retro_api_version);
    CZX_SYM(retro_init);
    CZX_SYM(retro_deinit);
    CZX_SYM(retro_get_system_info);
    CZX_SYM(retro_get_system_av_info);
    CZX_SYM(retro_set_environment);
    CZX_SYM(retro_set_video_refresh);
    CZX_SYM(retro_set_audio_sample);
    CZX_SYM(retro_set_audio_sample_batch);
    CZX_SYM(retro_set_input_poll);
    CZX_SYM(retro_set_input_state);
    CZX_SYM(retro_set_controller_port_device);
    CZX_SYM(retro_reset);
    CZX_SYM(retro_run);
    CZX_SYM(retro_load_game);
    CZX_SYM(retro_unload_game);
#undef CZX_SYM
    return nullptr;
}

struct DataRange {
    char* begin;
    size_t size;
    std::unique_ptr<char[]> initial;

    DataRange(char* first, char* last) : begin(first) {
        const auto lo = reinterpret_cast<uintptr_t>(first);
        const auto hi = reinterpret_cast<uintptr_t>(last);
        if (hi <= lo + 16) {  // the begin marker alone is 16 bytes
            std::fprintf(stderr, "czx: core data is not between its markers; check the link line and LTO\n");
            std::abort();
        }
        size = hi - lo;
        initial = std::make_unique<char[]>(size);
        std::memcpy(initial.get(), begin, size);
    }
    void restore() const { std::memcpy(begin, initial.get(), size); }
};

// The first call comes before any core code other than static constructors has run.
void reload_core() {
    static const DataRange data(czx_core_data_begin, czx_core_data_end);
    static const DataRange bss(czx_core_bss_begin, czx_core_bss_end);
    data.restore();
    bss.restore();
}

constexpr czx::core::LinkedLibretroCore kLinked{CZX_LINKED_CORE_ID, find_symbol, reload_core};

}  // namespace

const czx::core::LinkedLibretroCore* czx::core::linked_libretro_core() noexcept { return &kLinked; }

#else

const czx::core::LinkedLibretroCore* czx::core::linked_libretro_core() noexcept { return nullptr; }

#endif

// libretro-common expects the frontend to supply this on Emscripten.
extern "C" void retro_sleep(unsigned msec) { emscripten_thread_sleep(msec); }
