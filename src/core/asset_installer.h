// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace hotd3 {

struct AssetCheckItem {
    std::string component;
    bool required = true;
    bool ok = false;
    std::string status;   // e.g. "OK", "READY", "PARTIAL", "MISSING"
    std::string details;
};

struct AssetCheckReport {
    std::filesystem::path root_path;
    bool has_hod3pc_exe = false;
    bool has_core_fs    = false;
    bool has_mvi_sfd    = false;
    bool has_media_aif  = false;
    bool has_extracted  = false;
    bool core_ready     = false; // True when enough files exist to launch hotd3-re
    std::vector<AssetCheckItem> items;
};

class AssetInstaller {
public:
    using ProgressCallback = std::function<void(const std::string& message, int percent)>;

    // Search standard locations relative to executable, CWD, Program Files,
    // AppData, and optical/mounted drives for an existing HOTD3 installation.
    static std::filesystem::path find_existing_game_data(
        const std::filesystem::path& exe_dir);

    // Check if a directory looks like a valid HOTD3 game_data folder (fs/*.AFS).
    static bool is_valid_game_data(const std::filesystem::path& dir);

    // Verify all components of a candidate HOTD3 PC / game_data folder.
    // Resolves `<dir>/game_data` automatically if selected as a repo/parent root.
    static AssetCheckReport verify_directory(
        const std::filesystem::path& dir,
        const std::filesystem::path& exe_dir = {});

    // Check whether unshield.exe is available for InstallShield .cab extraction.
    static bool has_unshield(const std::filesystem::path& exe_dir);

    // Install/extract HOTD3 files from a .iso disc image into <install_root>/game_data.
    static bool install_from_iso_file(
        const std::filesystem::path& iso_path,
        const std::filesystem::path& exe_dir,
        const std::filesystem::path& default_install_root,
        std::filesystem::path& out_game_data_path,
        std::string& out_error,
        const ProgressCallback& progress_cb = {});

    // Show interactive Setup GUI (or fallback prompt) to locate/install game files.
    static bool prompt_and_install(
        const std::filesystem::path& exe_dir,
        const std::filesystem::path& default_install_root,
        std::filesystem::path& out_game_data_path);

    // Ensure fs/*.AFS archives are unpacked into <game_data_parent>/extracted.
    static bool ensure_afs_extracted(
        const std::filesystem::path& game_data_path,
        const ProgressCallback& progress_cb = {});
};

} // namespace hotd3
