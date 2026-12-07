// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/asset_installer.h"
#include "core/setup_wizard.h"
#include "formats/afs_archive.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <ShlObj.h>
#endif

namespace hotd3 {

namespace fs = std::filesystem;

namespace {

std::string to_lower_str(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool has_afs_files(const fs::path& fs_dir) {
    std::error_code ec;
    if (!fs::is_directory(fs_dir, ec)) return false;
    for (const auto& entry : fs::directory_iterator(fs_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (to_lower_str(entry.path().extension().string()) == ".afs") {
            return true;
        }
    }
    return false;
}

u32 count_files_with_ext(const fs::path& dir, const std::string& ext_lower) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return 0;
    u32 count = 0;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (to_lower_str(entry.path().extension().string()) == ext_lower) {
            ++count;
        }
    }
    return count;
}

bool verify_hod3pc_pe(const fs::path& exe_path, u64& out_size) {
    out_size = 0;
    std::error_code ec;
    if (!fs::is_regular_file(exe_path, ec)) return false;
    out_size = static_cast<u64>(fs::file_size(exe_path, ec));
    if (out_size < 0x200) return false;

    std::ifstream ifs(exe_path, std::ios::binary);
    if (!ifs.is_open()) return false;

    std::array<u8, 64> dos{};
    ifs.read(reinterpret_cast<char*>(dos.data()), static_cast<std::streamsize>(dos.size()));
    if (!ifs || dos[0] != 'M' || dos[1] != 'Z') return false;

    u32 pe_off = 0;
    std::memcpy(&pe_off, dos.data() + 0x3C, sizeof(u32));
    if (pe_off + 24 > out_size) return false;

    ifs.seekg(static_cast<std::streamoff>(pe_off), std::ios::beg);
    std::array<u8, 6> pe{};
    ifs.read(reinterpret_cast<char*>(pe.data()), static_cast<std::streamsize>(pe.size()));
    if (!ifs || pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) return false;

    u16 machine = 0;
    std::memcpy(&machine, pe.data() + 4, sizeof(u16));
    return machine == 0x014C; // x86 PE32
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
        if (to_lower_str(it->path().filename().string()) == target_lower) {
            out_file = it->path();
            return true;
        }
    }
    return false;
}

fs::path resolve_game_data_root(const fs::path& dir) {
    if (dir.empty()) return {};
    if (AssetInstaller::is_valid_game_data(dir)) return dir;
    if (AssetInstaller::is_valid_game_data(dir / "game_data")) return dir / "game_data";
    if (AssetInstaller::is_valid_game_data(dir / "assets" / "game_data")) return dir / "assets" / "game_data";
    if (AssetInstaller::is_valid_game_data(dir / "hod3pc")) return dir / "hod3pc";
    return dir;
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

void copy_supplementary_from_root(const fs::path& search_root, const fs::path& target_game_data) {
    std::error_code ec;
    // Copy hod3pc.exe if present in CAB/ISO alongside or elsewhere in tree
    if (!fs::exists(target_game_data / "hod3pc.exe", ec)) {
        fs::path found_exe;
        if (find_file_recursive(search_root, "hod3pc.exe", found_exe)) {
            fs::copy_file(found_exe, target_game_data / "hod3pc.exe",
                          fs::copy_options::overwrite_existing, ec);
        }
    }
    // Copy mvi/ and media/ if stored in separate InstallShield file groups
    for (const char* sub : { "mvi", "media" }) {
        const fs::path dst = target_game_data / sub;
        if (fs::is_directory(dst, ec) && !fs::is_empty(dst, ec)) continue;
        for (fs::recursive_directory_iterator it(search_root, fs::directory_options::skip_permission_denied, ec), end;
             it != end; it.increment(ec)) {
            if (it->is_directory(ec) && to_lower_str(it->path().filename().string()) == sub) {
                fs::create_directories(dst, ec);
                fs::copy(it->path(), dst,
                         fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
                break;
            }
        }
    }
}
#endif

} // namespace

bool AssetInstaller::is_valid_game_data(const fs::path& dir) {
    if (dir.empty()) return false;
    return has_afs_files(dir / "fs");
}

bool AssetInstaller::has_unshield(const fs::path& exe_dir) {
    return !find_unshield_exe(exe_dir).empty();
}

AssetCheckReport AssetInstaller::verify_directory(
    const fs::path& dir,
    const fs::path& exe_dir) {
    AssetCheckReport r{};
    std::error_code ec;
    const fs::path resolved = resolve_game_data_root(dir);
    r.root_path = resolved;

    // 1. Original hod3pc.exe (check inside game_data and parent dir)
    fs::path exe_candidate = resolved.empty() ? fs::path{} : (resolved / "hod3pc.exe");
    if ((exe_candidate.empty() || !fs::exists(exe_candidate, ec)) && !resolved.empty()) {
        const fs::path parent_exe = resolved.parent_path() / "hod3pc.exe";
        if (fs::exists(parent_exe, ec)) {
            exe_candidate = parent_exe;
        }
    }
    u64 exe_bytes = 0;
    const bool pe_ok = !exe_candidate.empty() && verify_hod3pc_pe(exe_candidate, exe_bytes);
    r.has_hod3pc_exe = pe_ok;
    {
        char det[128];
        if (pe_ok) {
            std::snprintf(det, sizeof(det), "Verified x86 PE (%llu KB) at %s",
                          static_cast<unsigned long long>(exe_bytes / 1024),
                          exe_candidate.filename().string().c_str());
        } else {
            std::snprintf(det, sizeof(det), "hod3pc.exe not found (needed for Phase 2 static recompilation)");
        }
        r.items.push_back({
            "hod3pc.exe (PC Binary)",
            false, // current prototype runs without it; Phase 2 recomp requires it
            pe_ok,
            pe_ok ? "OK" : "MISSING",
            det
        });
    }

    // 2. Core fs/ archives
    static constexpr const char* kRequiredFs[] = {
        "EVTBL.BIN", "MDL.AFS", "MOT.AFS", "FCV.AFS", "SPR.AFS",
        "SPRTBL.AFS", "BGM.AFS", "VOICE_US.AFS", "COLLI.AFS", "X3D.AFS"
    };
    u32 fs_found = 0;
    std::string missing_fs;
    if (!resolved.empty()) {
        for (const char* f : kRequiredFs) {
            if (fs::is_regular_file(resolved / "fs" / f, ec)) {
                ++fs_found;
            } else {
                if (!missing_fs.empty()) missing_fs += ", ";
                missing_fs += f;
            }
        }
    }
    r.has_core_fs = (fs_found == 10);
    const bool any_afs = !resolved.empty() && has_afs_files(resolved / "fs");
    {
        char det[192];
        if (r.has_core_fs) {
            std::snprintf(det, sizeof(det), "All 10 core fs/ archives present (AFS + EVTBL.BIN)");
        } else if (any_afs) {
            std::snprintf(det, sizeof(det), "%u/10 found (missing: %s)", fs_found, missing_fs.c_str());
        } else {
            std::snprintf(det, sizeof(det), "Select game_data folder containing fs/*.AFS archives");
        }
        r.items.push_back({
            "fs/ Core Archives",
            true,
            r.has_core_fs,
            r.has_core_fs ? "OK" : (any_afs ? "PARTIAL" : "MISSING"),
            det
        });
    }

    // 3. mvi/ SFD cutscenes
    const u32 sfd_count = resolved.empty() ? 0 : count_files_with_ext(resolved / "mvi", ".sfd");
    r.has_mvi_sfd = (sfd_count >= 7);
    {
        char det[128];
        if (sfd_count > 0) {
            std::snprintf(det, sizeof(det), "%u .SFD FMV file(s) found in mvi/", sfd_count);
        } else {
            std::snprintf(det, sizeof(det), "No .SFD files found in mvi/ (TITLE_US_CS.SFD, CHAPTER0..5_US.SFD)");
        }
        r.items.push_back({
            "mvi/ Movies (.SFD)",
            false,
            sfd_count > 0,
            (sfd_count >= 7) ? "OK" : (sfd_count > 0 ? "PARTIAL" : "MISSING"),
            det
        });
    }

    // 4. media/ Sound effects
    const u32 aif_count = resolved.empty() ? 0 : count_files_with_ext(resolved / "media", ".aif");
    r.has_media_aif = (aif_count > 0);
    {
        char det[128];
        if (aif_count > 0) {
            std::snprintf(det, sizeof(det), "%u .aif sound effect file(s) found in media/", aif_count);
        } else {
            std::snprintf(det, sizeof(det), "No .aif files found in media/");
        }
        r.items.push_back({
            "media/ Sound Effects",
            false,
            aif_count > 0,
            aif_count > 0 ? "OK" : "MISSING",
            det
        });
    }

    // 5. extracted/ unpacked AFS cache
    const fs::path extracted_dir = resolved.empty() ? fs::path{} : (resolved.parent_path() / "extracted");
    const bool ext_ready = !extracted_dir.empty() &&
                           fs::is_directory(extracted_dir / "SPR", ec) &&
                           fs::is_directory(extracted_dir / "MDL", ec) &&
                           fs::is_directory(extracted_dir / "BGM", ec);
    r.has_extracted = ext_ready;
    r.items.push_back({
        "extracted/ AFS Cache",
        false,
        ext_ready,
        ext_ready ? "READY" : "NEEDS UNPACK",
        ext_ready
            ? "AFS archives unpacked in " + extracted_dir.string()
            : "Will unpack automatically when launching or clicking Extract / Verify"
    });

    // 6. InstallShield unshield tool
    const bool unshield_ok = has_unshield(exe_dir);
    r.items.push_back({
        "unshield.exe (ISO CAB Tool)",
        false,
        unshield_ok,
        unshield_ok ? "READY" : "MISSING",
        unshield_ok
            ? "Available for extracting InstallShield data1.cab from .iso images"
            : "Place unshield.exe in tools/unshield/ if installing from original .iso"
    });

    r.core_ready = any_afs;
    return r;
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
    candidates.push_back("C:\\Program Files (x86)\\SEGA\\THE HOUSE OF THE DEAD3");
    candidates.push_back("C:\\Program Files\\SEGA\\THE HOUSE OF THE DEAD3");
    candidates.push_back("C:\\Program Files (x86)\\SEGA\\The House of the Dead 3");
    candidates.push_back("C:\\SEGA\\THE HOUSE OF THE DEAD3");
#endif

    for (const auto& c : candidates) {
        if (is_valid_game_data(c)) {
            return fs::weakly_canonical(c, ec);
        }
        if (is_valid_game_data(c / "game_data")) {
            return fs::weakly_canonical(c / "game_data", ec);
        }
    }
    return {};
}

bool AssetInstaller::install_from_iso_file(
    const fs::path& iso_path,
    const fs::path& exe_dir,
    const fs::path& default_install_root,
    fs::path& out_game_data_path,
    std::string& out_error,
    const ProgressCallback& progress_cb) {
#ifdef _WIN32
    auto notify = [&](const std::string& msg, int pct) {
        std::printf("[Installer] %s\n", msg.c_str());
        if (progress_cb) progress_cb(msg, pct);
    };

    const std::string escaped_iso = escape_ps_single_quoted(iso_path.string());
    notify("Mounting ISO image: " + iso_path.filename().string() + "...", 10);

    int rc = 0;
    std::string drive = trim_whitespace(run_cmd_capture(
        "powershell -NoProfile -Command \"(Mount-DiskImage -ImagePath '" + escaped_iso +
        "' -PassThru | Get-Volume | Select-Object -First 1 -ExpandProperty DriveLetter)\"",
        rc));

    if (rc != 0 || drive.empty()) {
        out_error = "Failed to mount the selected ISO image using Windows Disk Image.";
        notify(out_error, 0);
        return false;
    }

    const fs::path mount_root(drive + ":\\");
    notify("ISO mounted on drive " + mount_root.string(), 20);

    bool ok = false;
    std::error_code ec;
    const fs::path target_game_data = default_install_root / "game_data";
    fs::create_directories(target_game_data, ec);

    // 1. Check if ISO has loose game_data/fs directly
    const std::vector<fs::path> loose_candidates = {
        mount_root,
        mount_root / "game_data",
        mount_root / "hod3pc",
    };
    for (const auto& src : loose_candidates) {
        if (is_valid_game_data(src)) {
            notify("Copying game files from " + src.string() + "...", 45);
            fs::copy(src, target_game_data,
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            ok = !ec && is_valid_game_data(target_game_data);
            if (ok) {
                copy_supplementary_from_root(mount_root, target_game_data);
            }
            break;
        }
    }

    // 2. Otherwise extract InstallShield data1.cab via unshield
    if (!ok) {
        fs::path cab_path;
        if (find_file_recursive(mount_root, "data1.cab", cab_path)) {
            const fs::path unshield = find_unshield_exe(exe_dir);
            if (!unshield.empty()) {
                const fs::path unpack_tmp = default_install_root / "_cab_extract";
                fs::create_directories(unpack_tmp, ec);
                notify("Extracting InstallShield cabinet (" + cab_path.filename().string() + ")...", 35);

                int u_rc = 0;
                const std::string cmd = "\"" + unshield.string() + "\" x \"" +
                                        cab_path.string() + "\" -d \"" + unpack_tmp.string() + "\"";
                run_cmd_capture(cmd, u_rc);

                notify("Organizing extracted HOTD3 files...", 75);
                fs::path found_fs_parent;
                for (fs::recursive_directory_iterator it(unpack_tmp, ec), end;
                     it != end; it.increment(ec)) {
                    if (it->is_directory(ec) && to_lower_str(it->path().filename().string()) == "fs" &&
                        has_afs_files(it->path())) {
                        found_fs_parent = it->path().parent_path();
                        break;
                    }
                }
                if (!found_fs_parent.empty()) {
                    fs::copy(found_fs_parent, target_game_data,
                             fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
                    copy_supplementary_from_root(unpack_tmp, target_game_data);
                    copy_supplementary_from_root(mount_root, target_game_data);
                    ok = !ec && is_valid_game_data(target_game_data);
                } else {
                    out_error = "Extracted data1.cab, but could not locate fs/*.AFS archives inside it.";
                }
                fs::remove_all(unpack_tmp, ec);
            } else {
                out_error = "Found data1.cab on the ISO, but unshield.exe was not found in tools/unshield/.";
            }
        } else {
            out_error = "Could not find HOTD3 game_data (fs/*.AFS) or data1.cab inside the selected ISO.";
        }
    }

    notify("Dismounting ISO image...", 92);
    int dm_rc = 0;
    run_cmd_capture(
        "powershell -NoProfile -Command \"Dismount-DiskImage -ImagePath '" + escaped_iso + "'\"",
        dm_rc);

    if (ok) {
        out_game_data_path = target_game_data;
        notify("Installed game_data to " + target_game_data.string(), 100);
    } else if (!out_error.empty()) {
        notify(out_error, 0);
    }
    return ok;
#else
    (void)iso_path;
    (void)exe_dir;
    (void)default_install_root;
    (void)out_game_data_path;
    (void)progress_cb;
    out_error = "Automatic ISO extraction is currently supported on Windows only.";
    return false;
#endif
}

bool AssetInstaller::prompt_and_install(
    const fs::path& exe_dir,
    const fs::path& default_install_root,
    fs::path& out_game_data_path) {
    ConfigManager dummy_cfg;
    dummy_cfg.config().game_data_path = out_game_data_path;
    bool dummy_launch = false;
    return SetupWizard::run_modal(
        exe_dir, default_install_root, dummy_cfg,
        out_game_data_path, dummy_launch, /*standalone_mode=*/false);
}

bool AssetInstaller::ensure_afs_extracted(
    const fs::path& game_data_path,
    const ProgressCallback& progress_cb) {
    if (game_data_path.empty()) return false;

    std::error_code ec;
    const fs::path fs_dir = game_data_path / "fs";
    const fs::path extracted_dir = game_data_path.parent_path() / "extracted";
    if (!fs::is_directory(fs_dir, ec)) return false;

    if (fs::is_directory(extracted_dir / "SPR", ec) &&
        fs::is_directory(extracted_dir / "MDL", ec) &&
        fs::is_directory(extracted_dir / "BGM", ec)) {
        if (progress_cb) progress_cb("AFS cache already unpacked.", 100);
        return true;
    }

    std::vector<fs::path> afs_files;
    for (const auto& entry : fs::directory_iterator(fs_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (to_lower_str(entry.path().extension().string()) == ".afs") {
            afs_files.push_back(entry.path());
        }
    }
    if (afs_files.empty()) return false;

    std::printf("[Installer] Extracting %zu AFS archives to %s...\n",
                afs_files.size(), extracted_dir.string().c_str());
    fs::create_directories(extracted_dir, ec);

    for (size_t idx = 0; idx < afs_files.size(); ++idx) {
        const auto& afs_path = afs_files[idx];
        formats::AfsArchive afs;
        if (!afs.open(afs_path)) continue;

        const fs::path dest_subdir = extracted_dir / afs_path.stem();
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

        const int pct = static_cast<int>(((idx + 1) * 100) / afs_files.size());
        const std::string msg = "Extracted " + afs_path.filename().string() +
                                " (" + std::to_string(afs.entry_count()) + " entries)";
        std::printf("[Installer] %s\n", msg.c_str());
        if (progress_cb) progress_cb(msg, pct);
    }

    return true;
}

} // namespace hotd3
