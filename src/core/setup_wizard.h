// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/config.h"
#include <filesystem>

namespace hotd3 {

class SetupWizard {
public:
    // Opens the interactive Setup & Verification GUI window.
    // Returns true if game_data_path is ready and user chose to launch/save.
    static bool run_modal(
        const std::filesystem::path& exe_dir,
        const std::filesystem::path& default_install_root,
        ConfigManager& config_mgr,
        std::filesystem::path& out_game_data_path,
        bool& out_launch_game,
        bool standalone_mode);
};

} // namespace hotd3
