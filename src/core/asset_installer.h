// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>

namespace hotd3 {

class AssetInstaller {
public:
    // Search standard locations relative to executable, CWD, and AppData
    // for an existing HOTD3 game_data directory (containing fs/*.AFS).
    static std::filesystem::path find_existing_game_data(
        const std::filesystem::path& exe_dir);

    // Check if a directory looks like a valid HOTD3 game_data folder.
    static bool is_valid_game_data(const std::filesystem::path& dir);

    // Prompt the user to select a HOTD3 PC .iso image (to mount & install)
    // or an existing game_data folder. Returns true if out_game_data_path is set.
    static bool prompt_and_install(
        const std::filesystem::path& exe_dir,
        const std::filesystem::path& default_install_root,
        std::filesystem::path& out_game_data_path);

    // Ensure fs/*.AFS archives are unpacked into <game_data_parent>/extracted.
    static void ensure_afs_extracted(const std::filesystem::path& game_data_path);
};

} // namespace hotd3
