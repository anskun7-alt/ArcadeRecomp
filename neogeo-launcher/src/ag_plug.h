// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// An engine as ag_core.cpp plays it. It is the plug of a libretro library; the Nintendo 64's engine has another one, and
// ag_n64.cpp gives it this one.
#include "libretro.h"
#include <cstddef>

namespace ag {
struct Plug {
    void (*init)(), (*deinit)(), (*run)(), (*reset)(), (*unload)();
    void (*info)(retro_system_info *), (*av)(retro_system_av_info *);
    void (*port)(unsigned, unsigned);
    void (*environment)(retro_environment_t); void (*video)(retro_video_refresh_t); void (*audio)(retro_audio_sample_t);
    void (*audio_batch)(retro_audio_sample_batch_t); void (*poll)(retro_input_poll_t); void (*state)(retro_input_state_t);
    bool (*load)(const retro_game_info *), (*save)(void *, size_t), (*restore)(const void *, size_t);
    size_t (*save_size)(), (*memory_size)(unsigned);
    void *(*memory)(unsigned);
};
}
