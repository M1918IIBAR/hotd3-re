// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Standalone Setup & Asset Verification utility (hotd3-setup.exe).

#include "core/asset_installer.h"
#include "core/config.h"
#include "core/setup_wizard.h"

#include <cstdio>
#include <filesystem>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

namespace {

int run_setup(int argc, char* argv[]) {
    namespace fs = std::filesystem;

    const fs::path exe_path = (argc > 0 && argv && argv[0])
        ? fs::path(argv[0])
        : fs::current_path() / "hotd3-setup.exe";
    const fs::path exe_dir = exe_path.parent_path();

    // Optional non-interactive verification mode for scripts / CI
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--check-assets" && i + 1 < argc) {
            const auto rep = hotd3::AssetInstaller::verify_directory(argv[i + 1], exe_dir);
            std::printf("[SetupCheck] root=%s core_ready=%s hod3pc=%s fs=%s mvi=%s media=%s extracted=%s\n",
                        rep.root_path.string().c_str(),
                        rep.core_ready ? "yes" : "no",
                        rep.has_hod3pc_exe ? "yes" : "no",
                        rep.has_core_fs ? "yes" : "no",
                        rep.has_mvi_sfd ? "yes" : "no",
                        rep.has_media_aif ? "yes" : "no",
                        rep.has_extracted ? "yes" : "no");
            for (const auto& item : rep.items) {
                std::printf("  - %-28s [%-12s] %s\n",
                            item.component.c_str(), item.status.c_str(), item.details.c_str());
            }
            return rep.core_ready ? 0 : 1;
        }
    }

    hotd3::ConfigManager cfg_mgr;
    const fs::path cfg_path = hotd3::ConfigManager::default_config_path();
    cfg_mgr.load(cfg_path);

    fs::path game_data = cfg_mgr.config().game_data_path;
    if (game_data.empty() || !hotd3::AssetInstaller::is_valid_game_data(game_data)) {
        const auto detected = hotd3::AssetInstaller::find_existing_game_data(exe_dir);
        if (!detected.empty()) {
            game_data = detected;
        }
    }

    const fs::path install_root = cfg_path.parent_path();
    bool launch_game = false;
    const bool accepted = hotd3::SetupWizard::run_modal(
        exe_dir, install_root, cfg_mgr, game_data, launch_game, /*standalone_mode=*/true);

    if (accepted && launch_game) {
#ifdef _WIN32
        const fs::path target_exe = exe_dir / "hotd3-re.exe";
        if (fs::exists(target_exe)) {
            STARTUPINFOA si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            std::string cmd = "\"" + target_exe.string() + "\"";
            if (CreateProcessA(target_exe.string().c_str(), cmd.data(),
                               nullptr, nullptr, FALSE, 0, nullptr,
                               exe_dir.string().c_str(), &si, &pi)) {
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
            }
        } else {
            MessageBoxA(nullptr,
                "Configuration saved! Place hotd3-setup.exe next to hotd3-re.exe to auto-launch.",
                "HOTD3-RE Setup", MB_ICONINFORMATION | MB_OK);
        }
#endif
    }

    return accepted ? 0 : 1;
}

} // namespace

#ifdef _WIN32
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    return run_setup(__argc, __argv);
}
#else
int main(int argc, char* argv[]) {
    return run_setup(argc, argv);
}
#endif
