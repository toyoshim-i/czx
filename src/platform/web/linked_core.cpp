// Compiled once per web executable. CZX_LINKED_CORE_ID names the libretro core that is
// linked into that executable; it is undefined for the base (built-in cores only) one.

#include "core/static_cores.hpp"
#include "czx/libretro.h"

#include <cstring>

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

constexpr czx::core::LinkedLibretroCore kLinked{CZX_LINKED_CORE_ID, find_symbol};

}  // namespace

const czx::core::LinkedLibretroCore* czx::core::linked_libretro_core() noexcept { return &kLinked; }

#else

const czx::core::LinkedLibretroCore* czx::core::linked_libretro_core() noexcept { return nullptr; }

#endif
