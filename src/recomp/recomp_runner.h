// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Entry runner launching statically recompiled hod3pc.exe inside the host shims.

#pragma once

#include "core/types.h"
#include <filesystem>

struct SDL_Window;

namespace hotd3 {
class IRenderer;
class InputManager;
class AudioManager;
class ConfigManager;
class VideoPlayer;
}

namespace hotd3::recomp {

struct RecompRunConfig {
    std::filesystem::path game_data_dir;
    SDL_Window*    window   = nullptr;
    IRenderer*     renderer = nullptr;
    InputManager*  input    = nullptr;
    AudioManager*  audio    = nullptr;
    ConfigManager* config   = nullptr;
    VideoPlayer*   video    = nullptr;
    u64            max_calls = 0; // 0 = unlimited; >0 stops cleanly for smoke tests
};

bool is_recomp_available();
int run_recompiled_hod3(const RecompRunConfig& cfg);

} // namespace hotd3::recomp
