// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "recomp/recomp_cpu.h"
#include "recomp/recomp_runner.h"
#include "recomp/win32_shims.h"

#include <cstdio>
#include <filesystem>

#ifdef HOTD3_HAS_RECOMP
#include "recomp_funcs.h"
#endif

namespace hotd3::recomp {

bool is_recomp_available() {
#ifdef HOTD3_HAS_RECOMP
    return true;
#else
    return false;
#endif
}

int run_recompiled_hod3(const RecompRunConfig& cfg) {
#ifndef HOTD3_HAS_RECOMP
    (void)cfg;
    std::fprintf(stderr, "[Recomp] Recompiled guest shards were not linked into this build.\n");
    return 1;
#else
    namespace fs = std::filesystem;
    fs::path exe_path = cfg.game_data_dir / "hod3pc.exe";
    if (!fs::exists(exe_path)) {
        exe_path = cfg.game_data_dir.parent_path() / "hod3pc.exe";
    }
    if (!fs::exists(exe_path)) {
        std::fprintf(stderr, "[Recomp] Missing hod3pc.exe in %s\n", cfg.game_data_dir.string().c_str());
        return 1;
    }

    RecompEnv env;
    env.init_arenas();
    env.max_calls = cfg.max_calls;

    ShimHostContext host;
    host.game_data_dir = cfg.game_data_dir;
    host.current_dir   = cfg.game_data_dir;
    host.window        = cfg.window;
    host.renderer      = cfg.renderer;
    host.input         = cfg.input;
    host.audio         = cfg.audio;
    host.config        = cfg.config;
    host.video         = cfg.video;

    init_win32_shims(env, host);

    u32 entry_va = 0, text_start = 0, text_end = 0;
    if (!load_pe32_into_guest(env, exe_path, entry_va, text_start, text_end)) {
        std::fprintf(stderr, "[Recomp] Failed to map PE32 image: %s\n", exe_path.string().c_str());
        return 1;
    }

    register_all_recomp_functions(env);
    env.register_function(0x0053500Cu, guest_longjmp);
    std::printf("[Recomp] Starting statically recompiled hod3pc.exe at entry 0x%08X...\n", entry_va);
    std::fflush(stdout);

    env.push32(0xDEAD0000u);
    try {
        env.call(entry_va);
    } catch (const GuestLongjmp& lj) {
        std::fprintf(stderr, "[Recomp] Uncaught longjmp buf=0x%08X esp=0x%08X val=%u\n",
                     lj.jmp_buf_va, lj.saved_esp, lj.val);
        env.exit_code = 1;
    }

    std::printf("[Recomp] Execution ended: exit_code=%u calls=%llu last_va=0x%08X missing_imports=%zu\n",
                env.exit_code,
                static_cast<unsigned long long>(env.call_count),
                env.last_va,
                host.missing_imports.size());
    std::fflush(stdout);
    return static_cast<int>(env.exit_code);
#endif
}

} // namespace hotd3::recomp
