// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/asset_installer.h"
#include "formats/afs_archive.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <commdlg.h>
#include <ShlObj.h>
#endif

namespace hotd3 {

namespace fs = std::filesystem;

namespace {

bool has_afs_files(const fs::path& fs_dir) {
    std::error_code ec;
    if (!fs::is_directory(fs_dir, ec)) return false;
    for (const auto& entry : fs::directory_iterator(fs_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".afs") return true;
    }
    return false;
}

#ifdef _WIN32
std::string run_cmd_capture(const std::string& cmd, int& out_exit_code) {
    out_exit_code = -1;
    std::string full_cmd = cmd + " 2>&1";
    FILE* pipe = _popen(full_cmd.c_str(), "r");
    if (!pipe) return {};

    std::string output;
    char buf[512];
    while (std::fgets(buf, sizeof(buf), pipe)) {
        output += buf;
    }
    out_exit_code = _pclose(pipe);
    return output;
}

std::string trim_whitespace(std::string s) {
    auto not_space = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    return s;
}

std::string escape_ps_single_quoted(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\'') out += "''";
        else out += c;
    }
    return out;
}

bool pick_iso_file(std::string& out_path) {
    char filename[MAX_PATH] = {};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = "Disc Images (*.iso)\0*.iso\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile   = filename;
    ofn.nMaxFile    = MAX_PATH;
    ofn.lpstrTitle  = "Select The House of the Dead III PC ISO";
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

    if (GetOpenFileNameA(&ofn)) {
        out_path = filename;
        return true;
    }
    return false;
}

bool pick_folder(std::string& out_path) {
    BROWSEINFOA bi{};
    bi.lpszTitle = "Select your HOTD3 'game_data' folder (containing 'fs'/*.AFS):";
    bi.ulFlags   = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;

    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderA(&bi);
    if (!pidl) return false;

    char path[MAX_PATH] = {};
    bool ok = (SHGetPathFromIDListA(pidl, path) == TRUE);
    CoTaskMemFree(pidl);
    if (ok) {
        out_path = path;
    }
    return ok;
}

fs::path find_unshield_exe(const fs::path& exe_dir) {
    std::error_code ec;
    const std::vector<fs::path> candidates = {
        exe_dir / "unshield.exe",
        exe_dir / "tools" / "unshield" / "unshield.exe",
        fs::current_path(ec) / "tools" / "unshield" / "unshield.exe",
        fs::current_path(ec).parent_path() / "tools" / "unshield" / "unshield.exe",
        exe_dir.parent_path().parent_path() / "tools" / "unshield" / "unshield.exe",
    };
    for (const auto& c : candidates) {
        if (!c.empty() && fs::exists(c, ec) && fs::is_regular_file(c, ec)) {
            return c;
        }
    }
    return {};
}

bool find_file_recursive(const fs::path& root, const std::string& target_lower, fs::path& out_file) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string name = it->path().filename().string();
        std::transform(name.begin(), name.end(), name.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (name == target_lower) {
            out_file = it->path();
            return true;
        }
    }
    return false;
}

bool install_from_iso(
    const fs::path& iso_path,
    const fs::path& exe_dir,
    const fs::path& install_root,
    fs::path& out_game_data_path) {
    const std::string escaped_iso = escape_ps_single_quoted(iso_path.string());

    std::printf("[Installer] Mounting ISO: %s\n", iso_path.string().c_str());
    int rc = 0;
    std::string drive = trim_whitespace(run_cmd_capture(
        "powershell -NoProfile -Command \"(Mount-DiskImage -ImagePath '" + escaped_iso +
        "' -PassThru | Get-Volume | Select-Object -First 1 -ExpandProperty DriveLetter)\"",
        rc));

    if (rc != 0 || drive.empty()) {
        MessageBoxA(nullptr,
                    "Failed to mount the selected ISO image using Windows Disk Image.",
                    "HOTD3-RE Installer", MB_ICONERROR | MB_OK);
        return false;
    }

    const fs::path mount_root(drive + ":\\");
    std::printf("[Installer] ISO mounted at %s\n", mount_root.string().c_str());

    bool ok = false;
    std::error_code ec;
    const fs::path target_game_data = install_root / "game_data";
    fs::create_directories(target_game_data, ec);

    // 1. Check if the ISO directly contains a game_data / fs directory
    const std::vector<fs::path> loose_candidates = {
        mount_root,
        mount_root / "game_data",
        mount_root / "hod3pc",
    };
    for (const auto& src : loose_candidates) {
        if (AssetInstaller::is_valid_game_data(src)) {
            std::printf("[Installer] Copying game_data from %s...\n", src.string().c_str());
            fs::copy(src, target_game_data,
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            ok = !ec && AssetInstaller::is_valid_game_data(target_game_data);
            break;
        }
    }

    // 2. Otherwise look for InstallShield data1.cab and extract via unshield
    if (!ok) {
        fs::path cab_path;
        if (find_file_recursive(mount_root, "data1.cab", cab_path)) {
            fs::path unshield = find_unshield_exe(exe_dir);
            if (!unshield.empty()) {
                const fs::path unpack_tmp = install_root / "_cab_extract";
                fs::create_directories(unpack_tmp, ec);
                std::printf("[Installer] Extracting InstallShield cabinet %s...\n",
                            cab_path.string().c_str());

                int u_rc = 0;
                std::string cmd = "\"" + unshield.string() + "\" x \"" +
                                  cab_path.string() + "\" -d \"" + unpack_tmp.string() + "\"";
                run_cmd_capture(cmd, u_rc);

                // Locate extracted fs/ folder inside _cab_extract
                fs::path found_fs;
                for (fs::recursive_directory_iterator it(unpack_tmp, ec), end;
                     it != end; it.increment(ec)) {
                    if (it->is_directory(ec) && it->path().filename() == "fs" &&
                        has_afs_files(it->path())) {
                        found_fs = it->path().parent_path();
                        break;
                    }
                }
                if (!found_fs.empty()) {
                    fs::copy(found_fs, target_game_data,
                             fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
                    ok = !ec && AssetInstaller::is_valid_game_data(target_game_data);
                }
                fs::remove_all(unpack_tmp, ec);
            } else {
                MessageBoxA(nullptr,
                            "Found InstallShield data1.cab on the ISO, but unshield.exe was not found.\n"
                            "Place unshield.exe next to hotd3-re.exe (or in tools/unshield/), or select "
                            "an already-extracted game_data folder.",
                            "HOTD3-RE Installer", MB_ICONWARNING | MB_OK);
            }
        } else {
            MessageBoxA(nullptr,
                        "Could not find HOTD3 game_data (fs/*.AFS) or data1.cab inside the selected ISO.",
                        "HOTD3-RE Installer", MB_ICONERROR | MB_OK);
        }
    }

    // Always dismount the ISO
    int dm_rc = 0;
    run_cmd_capture(
        "powershell -NoProfile -Command \"Dismount-DiskImage -ImagePath '" + escaped_iso + "'\"",
        dm_rc);

    if (ok) {
        out_game_data_path = target_game_data;
        std::printf("[Installer] Installed game_data to %s\n", target_game_data.string().c_str());
    }
    return ok;
}
#endif // _WIN32

} // namespace

bool AssetInstaller::is_valid_game_data(const fs::path& dir) {
    if (dir.empty()) return false;
    return has_afs_files(dir / "fs");
}

fs::path AssetInstaller::find_existing_game_data(const fs::path& exe_dir) {
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);

    std::vector<fs::path> candidates = {
        exe_dir / "assets" / "game_data",
        exe_dir / "game_data",
        cwd / "assets" / "game_data",
        cwd / "game_data",
        exe_dir.parent_path().parent_path() / "assets" / "game_data",
        cwd.parent_path().parent_path() / "assets" / "game_data",
    };

#ifdef _WIN32
    char appdata[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_APPDATA, nullptr, 0, appdata))) {
        candidates.push_back(fs::path(appdata) / "hotd3-re" / "game_data");
    }
#endif

    for (const auto& c : candidates) {
        if (is_valid_game_data(c)) {
            return fs::weakly_canonical(c, ec);
        }
    }
    return {};
}

bool AssetInstaller::prompt_and_install(
    const fs::path& exe_dir,
    const fs::path& default_install_root,
    fs::path& out_game_data_path) {
#ifdef _WIN32
    const int choice = MessageBoxA(
        nullptr,
        "The House of the Dead III game data was not found.\n\n"
        "Click YES to install from a HOTD3 PC .iso disc image.\n"
        "Click NO to select an existing 'game_data' folder.\n"
        "Click CANCEL to launch without game assets (fallback mode).",
        "HOTD3-RE First-Time Setup",
        MB_YESNOCANCEL | MB_ICONQUESTION);

    if (choice == IDYES) {
        std::string iso_str;
        if (pick_iso_file(iso_str)) {
            return install_from_iso(fs::path(iso_str), exe_dir, default_install_root, out_game_data_path);
        }
    } else if (choice == IDNO) {
        std::string dir_str;
        if (pick_folder(dir_str)) {
            fs::path picked(dir_str);
            if (is_valid_game_data(picked)) {
                out_game_data_path = picked;
                return true;
            }
            if (is_valid_game_data(picked / "game_data")) {
                out_game_data_path = picked / "game_data";
                return true;
            }
            MessageBoxA(nullptr,
                        "The selected folder does not contain 'fs/*.AFS'.",
                        "HOTD3-RE Setup", MB_ICONERROR | MB_OK);
        }
    }
#else
    (void)exe_dir;
    (void)default_install_root;
    (void)out_game_data_path;
#endif
    return false;
}

void AssetInstaller::ensure_afs_extracted(const fs::path& game_data_path) {
    if (game_data_path.empty()) return;

    std::error_code ec;
    const fs::path fs_dir = game_data_path / "fs";
    const fs::path extracted_dir = game_data_path.parent_path() / "extracted";
    if (!fs::is_directory(fs_dir, ec)) return;

    // Skip if extracted/ already has unpacked subdirectories
    if (fs::is_directory(extracted_dir, ec) && !fs::is_empty(extracted_dir, ec)) {
        return;
    }

    std::printf("[Installer] Extracting AFS archives to %s...\n", extracted_dir.string().c_str());
    fs::create_directories(extracted_dir, ec);

    for (const auto& entry : fs::directory_iterator(fs_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext != ".afs") continue;

        formats::AfsArchive afs;
        if (!afs.open(entry.path())) continue;

        const fs::path dest_subdir = extracted_dir / entry.path().stem();
        fs::create_directories(dest_subdir, ec);

        for (u32 i = 0; i < afs.entry_count(); ++i) {
            const auto* info = afs.get_entry(i);
            if (!info || info->length == 0) continue;

            std::string name = info->name.empty() ? ("entry_" + std::to_string(i)) : info->name;
            const fs::path out_file = dest_subdir / name;
            fs::create_directories(out_file.parent_path(), ec);

            auto bytes = afs.read_entry(i);
            std::ofstream ofs(out_file, std::ios::binary);
            if (ofs.is_open() && !bytes.empty()) {
                ofs.write(reinterpret_cast<const char*>(bytes.data()),
                          static_cast<std::streamsize>(bytes.size()));
            }
        }
        std::printf("[Installer] Extracted %s (%u entries)\n",
                    entry.path().filename().string().c_str(), afs.entry_count());
    }
}

} // namespace hotd3
