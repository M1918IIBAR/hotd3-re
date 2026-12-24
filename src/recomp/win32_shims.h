// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Win32 OS, CRT support, VFS, Registry, Input/Audio/D3D8 IAT shim layer.

#pragma once

#include "recomp/recomp_cpu.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct SDL_Window;

namespace hotd3 {
class IRenderer;
class InputManager;
class AudioManager;
class ConfigManager;
class VideoPlayer;
}

namespace hotd3::recomp {

struct D3D8ShimContext;

struct ShimHostContext {
    ShimHostContext();
    ~ShimHostContext();
    std::filesystem::path game_data_dir;
    std::filesystem::path current_dir;
    SDL_Window*    window   = nullptr;
    IRenderer*     renderer = nullptr;
    InputManager*  input    = nullptr;
    AudioManager*  audio    = nullptr;
    ConfigManager* config   = nullptr;
    VideoPlayer*   video    = nullptr;

    // Guest heap allocation map for HeapFree / HeapReAlloc / HeapSize
    struct HeapAllocInfo {
        u32 size = 0;
        bool in_use = false;
    };
    std::unordered_map<u32, HeapAllocInfo> heap_blocks;
    std::vector<std::pair<u32, u32>> free_list; // {addr, size}

    // Virtual handles (0x1000+)
    u32 next_handle = 0x1000u;
    struct OpenFile {
        std::FILE* fp = nullptr;
        std::string path;
        u64 size = 0;
    };
    struct FindState {
        std::vector<std::filesystem::path> matches;
        size_t index = 0;
    };
    struct MmioHandle {
        std::vector<u8> data;
        size_t pos = 0;
    };

    std::unordered_map<u32, OpenFile>   open_files;
    std::unordered_map<u32, FindState>  find_handles;
    std::unordered_map<u32, MmioHandle> mmio_handles;
    std::unordered_map<u32, std::string> reg_keys;

    // TLS slots
    std::vector<u32> tls_values;
    std::vector<bool> tls_used;

    // Guest window state
    u32 guest_wndproc_va = 0;
    u32 guest_hwnd       = 0x00010001u;
    u32 last_error       = 0;
    bool quit_posted     = false;

    // D3D8 / DInput8 / DSound subcontexts
    std::unique_ptr<D3D8ShimContext> d3d8;
    u32 dinput8_obj_va  = 0;
    u32 di_mouse_va     = 0;
    u32 di_kbd_va       = 0;
    u32 dsound_obj_va   = 0;

    // Unimplemented import log deduplication
    std::unordered_map<std::string, u64> missing_imports;
    std::unordered_map<u32, std::string> iat_slot_names;
};

// Load PE32 image sections into env.mem and patch IAT entries with shim thunks.
bool load_pe32_into_guest(
    RecompEnv& env,
    const std::filesystem::path& pe_path,
    u32& out_entry_va,
    u32& out_text_start,
    u32& out_text_end);

// Register all Win32/D3D8/DInput8/DSound/WINMM thunk handlers into env.
void init_win32_shims(RecompEnv& env, ShimHostContext& host);

// Helpers used by D3D8 / DInput / DSound shims
inline u32 arg_u32(const RecompEnv& env, u32 idx) {
    return env.read32(env.esp + 4u + idx * 4u);
}

inline float arg_f32(const RecompEnv& env, u32 idx) {
    return env.read_f32(env.esp + 4u + idx * 4u);
}

template <u32 NumArgs>
inline void ret_stdcall(RecompEnv& env, u32 retval = 0) {
    env.eax = retval;
    env.esp += 4u + NumArgs * 4u;
}

inline ShimHostContext& host_ctx(RecompEnv& env) {
    return *static_cast<ShimHostContext*>(env.host_state);
}

} // namespace hotd3::recomp
