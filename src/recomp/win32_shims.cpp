// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "recomp/win32_shims.h"
#include "recomp/d3d8_shim.h"
#include "core/config.h"
#include "render/renderer.h"

#include <SDL.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace hotd3::recomp {

namespace fs = std::filesystem;

namespace {

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string normalize_guest_path_rel(std::string p) {
    std::replace(p.begin(), p.end(), '/', '\\');
    // Strip .\ prefix if any
    while (p.rfind(".\\", 0) == 0) p = p.substr(2);
    return p;
}

fs::path resolve_vfs_path(const ShimHostContext& ctx, const std::string& raw) {
    if (raw.empty()) return {};
    std::string p = normalize_guest_path_rel(raw);
    fs::path candidate(p);
    std::error_code ec;
    if (candidate.is_absolute()) {
        if (fs::exists(candidate, ec)) return candidate;
        // Remap hardcoded drive paths (e.g. C:\...\fs\...) to game_data_dir
        const std::string low = to_lower(p);
        for (const char* marker : { "\\fs\\", "\\media\\", "\\mvi\\", "\\exe\\", "fs\\", "media\\", "mvi\\" }) {
            const auto pos = low.find(marker);
            if (pos != std::string::npos) {
                const char* sub = (marker[0] == '\\') ? (p.c_str() + pos + 1) : (p.c_str() + pos);
                fs::path mapped = ctx.game_data_dir / sub;
                if (fs::exists(mapped, ec)) return mapped;
            }
        }
        if (!ctx.game_data_dir.empty() && candidate.has_filename()) {
            fs::path flat = ctx.game_data_dir / candidate.filename();
            if (fs::exists(flat, ec)) return flat;
        }
        return candidate;
    }
    if (!ctx.game_data_dir.empty()) {
        fs::path gd = ctx.game_data_dir / candidate;
        if (fs::exists(gd, ec)) return gd;
        // Handle case where current_dir was set inside a subdir
        if (!ctx.current_dir.empty()) {
            fs::path cd = ctx.current_dir / candidate;
            if (fs::exists(cd, ec)) return cd;
        }
        return gd;
    }
    return candidate;
}

// ── Unimplemented fallback stub ──────────────────────────────────────────────
void thunk_unimplemented(RecompEnv& env) {
    const u32 idx = env.last_va - kThunkBaseVa;
    const std::string name = (idx < env.thunk_names.size()) ? env.thunk_names[idx] : "?";
    auto& ctx = host_ctx(env);
    if (ctx.missing_imports[name]++ == 0) {
        std::fprintf(stderr, "[Win32Shim] Unimplemented import called: %s\n", name.c_str());
    }
    ret_stdcall<0>(env, 0);
}

// ── KERNEL32 Shims ───────────────────────────────────────────────────────────
void k32_get_last_error(RecompEnv& env) { ret_stdcall<0>(env, host_ctx(env).last_error); }
void k32_set_last_error(RecompEnv& env) { host_ctx(env).last_error = arg_u32(env, 0); ret_stdcall<1>(env, 0); }

void k32_get_module_handle_a(RecompEnv& env) {
    const u32 name_va = arg_u32(env, 0);
    if (name_va == 0) {
        ret_stdcall<1>(env, 0x00400000u);
        return;
    }
    const std::string n = to_lower(env.read_cstr(name_va));
    if (n.find("hod3pc") != std::string::npos) { ret_stdcall<1>(env, 0x00400000u); return; }
    ret_stdcall<1>(env, 0x10000000u);
}

void k32_get_module_filename_a(RecompEnv& env) {
    const u32 buf = arg_u32(env, 1);
    const u32 sz  = arg_u32(env, 2);
    const std::string path = (host_ctx(env).game_data_dir / "hod3pc.exe").string();
    env.write_cstr(buf, path, sz);
    ret_stdcall<3>(env, static_cast<u32>((std::min)(path.size(), static_cast<size_t>(sz > 0 ? sz - 1 : 0))));
}

void k32_get_command_line_a(RecompEnv& env) {
    static u32 s_cmdline_va = 0;
    if (s_cmdline_va == 0) {
        const std::string cmd = "\"" + (host_ctx(env).game_data_dir / "hod3pc.exe").string() + "\"";
        s_cmdline_va = env.guest_alloc(static_cast<u32>(cmd.size() + 16));
        env.write_cstr(s_cmdline_va, cmd, static_cast<u32>(cmd.size() + 1));
    }
    ret_stdcall<0>(env, s_cmdline_va);
}

void k32_get_startup_info_a(RecompEnv& env) {
    const u32 si_va = arg_u32(env, 0);
    if (si_va) {
        std::memset(env.ptr(si_va), 0, 68);
        env.write32(si_va + 0, 68); // cb
    }
    ret_stdcall<1>(env, 0);
}

void k32_get_version_ex_a(RecompEnv& env) {
    const u32 vi_va = arg_u32(env, 0);
    if (vi_va) {
        env.write32(vi_va + 4, 5);  // dwMajorVersion = 5 (XP)
        env.write32(vi_va + 8, 1);  // dwMinorVersion = 1
        env.write32(vi_va + 12, 2600);
        env.write32(vi_va + 16, 2); // VER_PLATFORM_WIN32_NT
    }
    ret_stdcall<1>(env, 1);
}

void k32_get_system_info(RecompEnv& env) {
    const u32 si_va = arg_u32(env, 0);
    if (si_va) {
        std::memset(env.ptr(si_va), 0, 36);
        env.write16(si_va + 0, 0);            // PROCESSOR_ARCHITECTURE_INTEL
        env.write32(si_va + 4, 4096);         // dwPageSize
        env.write32(si_va + 8, 0x00010000u);  // lpMinimumApplicationAddress
        env.write32(si_va + 12, 0x7FFEFFFFu); // lpMaximumApplicationAddress
        env.write32(si_va + 20, 1);           // dwNumberOfProcessors
    }
    ret_stdcall<1>(env, 0);
}

void k32_heap_create(RecompEnv& env) { ret_stdcall<3>(env, 0x00020001u); }
void k32_heap_destroy(RecompEnv& env) { ret_stdcall<1>(env, 1); }

void k32_heap_alloc(RecompEnv& env) {
    const u32 flags = arg_u32(env, 1);
    const u32 bytes = (std::max)(arg_u32(env, 2), 4u);
    auto& ctx = host_ctx(env);

    // Search free list first-fit
    u32 addr = 0;
    for (auto it = ctx.free_list.begin(); it != ctx.free_list.end(); ++it) {
        if (it->second >= bytes) {
            addr = it->first;
            if (it->second > bytes + 16) {
                it->first += bytes;
                it->second -= bytes;
            } else {
                ctx.free_list.erase(it);
            }
            if (flags & 0x08u) { // HEAP_ZERO_MEMORY
                if (u8* p = env.ptr(addr)) std::memset(p, 0, bytes);
            }
            break;
        }
    }
    if (addr == 0) {
        addr = env.guest_alloc(bytes, 16);
    }
    if (addr != 0) {
        ctx.heap_blocks[addr] = { bytes, true };
    }
    ret_stdcall<3>(env, addr);
}

void k32_heap_free(RecompEnv& env) {
    const u32 addr = arg_u32(env, 2);
    auto& ctx = host_ctx(env);
    auto it = ctx.heap_blocks.find(addr);
    if (it != ctx.heap_blocks.end() && it->second.in_use) {
        it->second.in_use = false;
        ctx.free_list.emplace_back(addr, it->second.size);
        ctx.heap_blocks.erase(it);
    }
    ret_stdcall<3>(env, 1);
}

void k32_heap_realloc(RecompEnv& env) {
    const u32 flags = arg_u32(env, 1);
    const u32 old_addr = arg_u32(env, 2);
    const u32 new_bytes = (std::max)(arg_u32(env, 3), 4u);
    auto& ctx = host_ctx(env);

    u32 old_bytes = 0;
    if (old_addr != 0) {
        auto it = ctx.heap_blocks.find(old_addr);
        if (it != ctx.heap_blocks.end()) {
            old_bytes = it->second.size;
            if (new_bytes <= old_bytes) {
                ret_stdcall<4>(env, old_addr);
                return;
            }
        }
    }
    const u32 new_addr = env.guest_alloc(new_bytes, 16);
    if (new_addr != 0) {
        if (flags & 0x08u) {
            if (u8* p = env.ptr(new_addr)) std::memset(p, 0, new_bytes);
        }
        if (old_addr != 0 && old_bytes > 0) {
            std::memcpy(env.ptr(new_addr), env.ptr(old_addr), (std::min)(old_bytes, new_bytes));
            ctx.heap_blocks.erase(old_addr);
            ctx.free_list.emplace_back(old_addr, old_bytes);
        }
        ctx.heap_blocks[new_addr] = { new_bytes, true };
    }
    ret_stdcall<4>(env, new_addr);
}

void k32_heap_size(RecompEnv& env) {
    const u32 addr = arg_u32(env, 2);
    auto it = host_ctx(env).heap_blocks.find(addr);
    ret_stdcall<3>(env, (it != host_ctx(env).heap_blocks.end()) ? it->second.size : 0u);
}

void k32_virtual_alloc(RecompEnv& env) {
    const u32 req_addr = arg_u32(env, 0);
    const u32 size     = (std::max)(arg_u32(env, 1), 4096u);
    if (req_addr != 0 && req_addr < kGuestArenaSize) {
        ret_stdcall<4>(env, req_addr);
        return;
    }
    const u32 addr = env.guest_alloc(size, 4096);
    if (addr) host_ctx(env).heap_blocks[addr] = { size, true };
    ret_stdcall<4>(env, addr);
}

void k32_virtual_free(RecompEnv& env) { ret_stdcall<3>(env, 1); }

void k32_virtual_query(RecompEnv& env) {
    const u32 addr = arg_u32(env, 0);
    const u32 mbi  = arg_u32(env, 1);
    if (mbi) {
        env.write32(mbi + 0, addr & ~0xFFFu);
        env.write32(mbi + 4, 0x00400000u);
        env.write32(mbi + 8, 0x04u); // PAGE_READWRITE
        env.write32(mbi + 12, 0x00010000u);
        env.write32(mbi + 16, 0x00001000u); // MEM_COMMIT
        env.write32(mbi + 20, 0x04u);
        env.write32(mbi + 24, 0x00020000u); // MEM_PRIVATE
    }
    ret_stdcall<3>(env, 28);
}

void k32_virtual_protect(RecompEnv& env) {
    const u32 old_p = arg_u32(env, 3);
    if (old_p) env.write32(old_p, 0x40u);
    ret_stdcall<4>(env, 1);
}

void k32_tls_alloc(RecompEnv& env) {
    auto& ctx = host_ctx(env);
    for (u32 i = 0; i < ctx.tls_used.size(); ++i) {
        if (!ctx.tls_used[i]) {
            ctx.tls_used[i] = true;
            ctx.tls_values[i] = 0;
            ret_stdcall<0>(env, i);
            return;
        }
    }
    const u32 idx = static_cast<u32>(ctx.tls_values.size());
    ctx.tls_values.push_back(0);
    ctx.tls_used.push_back(true);
    ret_stdcall<0>(env, idx);
}

void k32_tls_free(RecompEnv& env) {
    const u32 idx = arg_u32(env, 0);
    auto& ctx = host_ctx(env);
    if (idx < ctx.tls_used.size()) ctx.tls_used[idx] = false;
    ret_stdcall<1>(env, 1);
}

void k32_tls_get_value(RecompEnv& env) {
    const u32 idx = arg_u32(env, 0);
    auto& ctx = host_ctx(env);
    ctx.last_error = 0;
    ret_stdcall<1>(env, (idx < ctx.tls_values.size()) ? ctx.tls_values[idx] : 0u);
}

void k32_tls_set_value(RecompEnv& env) {
    const u32 idx = arg_u32(env, 0);
    const u32 val = arg_u32(env, 1);
    auto& ctx = host_ctx(env);
    if (idx < ctx.tls_values.size()) {
        ctx.tls_values[idx] = val;
        ret_stdcall<2>(env, 1);
        return;
    }
    ret_stdcall<2>(env, 0);
}

void k32_get_env_strings_w(RecompEnv& env) {
    static u32 s_env_w = 0;
    if (s_env_w == 0) {
        s_env_w = env.guest_alloc(64);
        // Double null-terminated UTF-16 "HOTD3=1\0\0"
        const char* kv = "HOTD3=1";
        for (u32 i = 0; kv[i]; ++i) env.write16(s_env_w + i * 2, static_cast<u16>(kv[i]));
    }
    ret_stdcall<0>(env, s_env_w);
}

void k32_get_env_strings_a(RecompEnv& env) {
    static u32 s_env_a = 0;
    if (s_env_a == 0) {
        s_env_a = env.guest_alloc(64);
        env.write_cstr(s_env_a, "HOTD3=1", 32);
    }
    ret_stdcall<0>(env, s_env_a);
}

void k32_get_std_handle(RecompEnv& env) {
    const u32 which = arg_u32(env, 0);
    if (which == 0xFFFFFFF6u) ret_stdcall<1>(env, 0x10u);
    else if (which == 0xFFFFFFF5u) ret_stdcall<1>(env, 0x11u);
    else ret_stdcall<1>(env, 0x12u);
}
void k32_get_file_type(RecompEnv& env) { ret_stdcall<1>(env, 2); } // FILE_TYPE_CHAR
void k32_get_acp(RecompEnv& env) { ret_stdcall<0>(env, 1252); }
void k32_get_oemcp(RecompEnv& env) { ret_stdcall<0>(env, 437); }
void k32_get_cp_info(RecompEnv& env) {
    const u32 cpi = arg_u32(env, 1);
    if (cpi) {
        std::memset(env.ptr(cpi), 0, 20);
        env.write32(cpi + 0, 1);
        env.write8(cpi + 4, '?');
    }
    ret_stdcall<2>(env, 1);
}

void k32_mb_to_wc(RecompEnv& env) {
    const u32 src = arg_u32(env, 2);
    const s32 src_len = static_cast<s32>(arg_u32(env, 3));
    const u32 dst = arg_u32(env, 4);
    const s32 dst_len = static_cast<s32>(arg_u32(env, 5));
    const std::string s = env.read_cstr(src, (src_len > 0) ? static_cast<size_t>(src_len) : 4096);
    const u32 needed = static_cast<u32>(s.size() + (src_len < 0 ? 1 : 0));
    if (dst && dst_len > 0) {
        const u32 n = (std::min)(needed, static_cast<u32>(dst_len));
        for (u32 i = 0; i < n; ++i) {
            env.write16(dst + i * 2, (i < s.size()) ? static_cast<u8>(s[i]) : 0u);
        }
        ret_stdcall<6>(env, n);
        return;
    }
    ret_stdcall<6>(env, needed);
}

void k32_wc_to_mb(RecompEnv& env) {
    const u32 src = arg_u32(env, 2);
    const s32 src_len = static_cast<s32>(arg_u32(env, 3));
    const u32 dst = arg_u32(env, 4);
    const s32 dst_len = static_cast<s32>(arg_u32(env, 5));
    std::string s;
    for (int i = 0; src_len < 0 || i < src_len; ++i) {
        const u16 wc = env.read16(src + static_cast<u32>(i) * 2);
        if (wc == 0 && src_len < 0) {
            s.push_back('\0');
            break;
        }
        s.push_back(static_cast<char>(wc & 0xFF));
    }
    if (dst && dst_len > 0) {
        const u32 n = (std::min)(static_cast<u32>(s.size()), static_cast<u32>(dst_len));
        for (u32 i = 0; i < n; ++i) env.write8(dst + i, static_cast<u8>(s[i]));
        ret_stdcall<8>(env, n);
        return;
    }
    ret_stdcall<8>(env, static_cast<u32>(s.size()));
}

void k32_get_string_type_w(RecompEnv& env) {
    const s32 cnt = static_cast<s32>(arg_u32(env, 2));
    const u32 out = arg_u32(env, 3);
    if (out && cnt > 0) {
        for (int i = 0; i < cnt; ++i) env.write16(out + static_cast<u32>(i) * 2, 0x0100u);
    }
    ret_stdcall<4>(env, 1);
}

void k32_get_string_type_a(RecompEnv& env) {
    const s32 cnt = static_cast<s32>(arg_u32(env, 3));
    const u32 out = arg_u32(env, 4);
    if (out && cnt > 0) {
        for (int i = 0; i < cnt; ++i) env.write16(out + static_cast<u32>(i) * 2, 0x0100u);
    }
    ret_stdcall<5>(env, 1);
}

void k32_lcmap_w(RecompEnv& env) {
    const s32 cch = static_cast<s32>(arg_u32(env, 3));
    const u32 dst = arg_u32(env, 4);
    const s32 dsz = static_cast<s32>(arg_u32(env, 5));
    const u32 src = arg_u32(env, 2);
    const s32 len = (cch < 0) ? 1 : cch;
    if (dst && dsz > 0) {
        for (int i = 0; i < (std::min)(len, dsz); ++i) {
            env.write16(dst + static_cast<u32>(i) * 2, env.read16(src + static_cast<u32>(i) * 2));
        }
    }
    ret_stdcall<6>(env, static_cast<u32>(len));
}

void k32_lcmap_a(RecompEnv& env) {
    const s32 cb = static_cast<s32>(arg_u32(env, 3));
    const u32 src = arg_u32(env, 2);
    const u32 dst = arg_u32(env, 4);
    const s32 dsz = static_cast<s32>(arg_u32(env, 5));
    const std::string s = env.read_cstr(src, cb > 0 ? static_cast<size_t>(cb) : 512);
    const u32 len = static_cast<u32>(s.size() + 1);
    if (dst && dsz > 0) env.write_cstr(dst, s, static_cast<u32>(dsz));
    ret_stdcall<6>(env, len);
}

void k32_get_locale_info_a(RecompEnv& env) {
    const u32 dst = arg_u32(env, 2);
    const u32 cch = arg_u32(env, 3);
    if (dst && cch > 0) env.write_cstr(dst, "0409", cch);
    ret_stdcall<4>(env, 5);
}

void k32_exit_process(RecompEnv& env) {
    env.exit_code = arg_u32(env, 0);
    env.exit_requested = true;
    std::printf("[Win32Shim] ExitProcess(%u)\n", env.exit_code);
    if (env.exit_code != 0) {
        std::printf("[GuestTrace] recent VAs:\n");
        for (u32 i = 0; i < 16; ++i) {
            const u32 va = env.recent_vas[(env.recent_idx + i) & 15u];
            if (va >= kThunkBaseVa && (va - kThunkBaseVa) < env.thunk_names.size()) {
                std::printf("  [%02u] 0x%08X (%s)\n", i, va, env.thunk_names[va - kThunkBaseVa].c_str());
            } else {
                std::printf("  [%02u] 0x%08X\n", i, va);
            }
        }
    }
    ret_stdcall<1>(env, 0);
}

void k32_terminate_process(RecompEnv& env) {
    env.exit_code = arg_u32(env, 1);
    env.exit_requested = true;
    ret_stdcall<2>(env, 1);
}

void k32_interlocked_inc(RecompEnv& env) {
    const u32 p = arg_u32(env, 0);
    const u32 v = env.read32(p) + 1;
    env.write32(p, v);
    ret_stdcall<1>(env, v);
}

void k32_interlocked_xchg(RecompEnv& env) {
    const u32 p = arg_u32(env, 0);
    const u32 val = arg_u32(env, 1);
    const u32 old = env.read32(p);
    env.write32(p, val);
    ret_stdcall<2>(env, old);
}

void k32_get_tick_count(RecompEnv& env) {
    ret_stdcall<0>(env, static_cast<u32>(SDL_GetTicks()));
}

void k32_qpc(RecompEnv& env) {
    const u32 ptr = arg_u32(env, 0);
    if (ptr) env.write64(ptr, SDL_GetPerformanceCounter());
    ret_stdcall<1>(env, 1);
}

void k32_qpf(RecompEnv& env) {
    const u32 ptr = arg_u32(env, 0);
    if (ptr) env.write64(ptr, SDL_GetPerformanceFrequency());
    ret_stdcall<1>(env, 1);
}

void k32_get_system_time_filetime(RecompEnv& env) {
    const u32 ptr = arg_u32(env, 0);
    if (ptr) env.write64(ptr, 133800000000000000ull);
    ret_stdcall<1>(env, 0);
}

void k32_get_local_time(RecompEnv& env) {
    const u32 ptr = arg_u32(env, 0);
    if (ptr) std::memset(env.ptr(ptr), 0, 16);
    ret_stdcall<1>(env, 0);
}

void k32_sleep(RecompEnv& env) {
    const u32 ms = arg_u32(env, 0);
    if (ms > 0) SDL_Delay((std::min)(ms, 50u));
    ret_stdcall<1>(env, 0);
}

void k32_create_file_a(RecompEnv& env) {
    const std::string raw = env.read_cstr(arg_u32(env, 0));
    const u32 access = arg_u32(env, 1);
    const u32 disp   = arg_u32(env, 4);
    auto& ctx = host_ctx(env);

    const fs::path p = resolve_vfs_path(ctx, raw);
    const char* mode = "rb";
    if (access & 0x40000000u) { // GENERIC_WRITE
        mode = (disp == 2 /*CREATE_ALWAYS*/ || disp == 5 /*TRUNCATE_EXISTING*/) ? "w+b" : "r+b";
    }

    std::FILE* fp = nullptr;
    fopen_s(&fp, p.string().c_str(), mode);
    if (!fp && (access & 0x40000000u)) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        fopen_s(&fp, p.string().c_str(), "w+b");
    }
    if (!fp) {
        ctx.last_error = 2; // ERROR_FILE_NOT_FOUND
        ret_stdcall<7>(env, 0xFFFFFFFFu);
        return;
    }

    std::fseek(fp, 0, SEEK_END);
    const u64 sz = static_cast<u64>(std::ftell(fp));
    std::fseek(fp, 0, SEEK_SET);

    const u32 h = ctx.next_handle++;
    ctx.open_files[h] = { fp, p.string(), sz };
    ctx.last_error = 0;
    ret_stdcall<7>(env, h);
}

void k32_close_handle(RecompEnv& env) {
    const u32 h = arg_u32(env, 0);
    auto& ctx = host_ctx(env);
    auto it = ctx.open_files.find(h);
    if (it != ctx.open_files.end()) {
        if (it->second.fp) std::fclose(it->second.fp);
        ctx.open_files.erase(it);
    }
    ret_stdcall<1>(env, 1);
}

void k32_get_file_size(RecompEnv& env) {
    const u32 h = arg_u32(env, 0);
    const u32 high_va = arg_u32(env, 1);
    auto it = host_ctx(env).open_files.find(h);
    if (it == host_ctx(env).open_files.end()) {
        ret_stdcall<2>(env, 0xFFFFFFFFu);
        return;
    }
    if (high_va) env.write32(high_va, static_cast<u32>(it->second.size >> 32));
    ret_stdcall<2>(env, static_cast<u32>(it->second.size & 0xFFFFFFFFu));
}

void k32_set_file_pointer(RecompEnv& env) {
    const u32 h = arg_u32(env, 0);
    const s32 dist = static_cast<s32>(arg_u32(env, 1));
    const u32 high_va = arg_u32(env, 2);
    const u32 method = arg_u32(env, 3);
    auto it = host_ctx(env).open_files.find(h);
    if (it == host_ctx(env).open_files.end() || !it->second.fp) {
        ret_stdcall<4>(env, 0xFFFFFFFFu);
        return;
    }
    const int whence = (method == 1) ? SEEK_CUR : (method == 2 ? SEEK_END : SEEK_SET);
    std::fseek(it->second.fp, dist, whence);
    const long pos = std::ftell(it->second.fp);
    if (high_va) env.write32(high_va, 0);
    ret_stdcall<4>(env, static_cast<u32>(pos));
}

void k32_read_file(RecompEnv& env) {
    const u32 h = arg_u32(env, 0);
    const u32 buf = arg_u32(env, 1);
    const u32 bytes_to_read = arg_u32(env, 2);
    const u32 bytes_read_va = arg_u32(env, 3);
    auto it = host_ctx(env).open_files.find(h);
    if (it == host_ctx(env).open_files.end() || !it->second.fp || !env.ptr(buf)) {
        ret_stdcall<5>(env, 0);
        return;
    }
    const size_t got = std::fread(env.ptr(buf), 1, bytes_to_read, it->second.fp);
    if (bytes_read_va) env.write32(bytes_read_va, static_cast<u32>(got));
    ret_stdcall<5>(env, 1);
}

void k32_write_file(RecompEnv& env) {
    const u32 h = arg_u32(env, 0);
    const u32 buf = arg_u32(env, 1);
    const u32 bytes_to_write = arg_u32(env, 2);
    const u32 written_va = arg_u32(env, 3);
    auto& ctx = host_ctx(env);
    if (h == 0x11u || h == 0x12u) {
        if (written_va) env.write32(written_va, bytes_to_write);
        ret_stdcall<5>(env, 1);
        return;
    }
    auto it = ctx.open_files.find(h);
    if (it == ctx.open_files.end() || !it->second.fp || !env.ptr(buf)) {
        ret_stdcall<5>(env, 0);
        return;
    }
    const size_t wr = std::fwrite(env.ptr(buf), 1, bytes_to_write, it->second.fp);
    if (written_va) env.write32(written_va, static_cast<u32>(wr));
    ret_stdcall<5>(env, 1);
}

void k32_get_current_dir_a(RecompEnv& env) {
    const u32 sz = arg_u32(env, 0);
    const u32 buf = arg_u32(env, 1);
    const std::string s = host_ctx(env).game_data_dir.string();
    env.write_cstr(buf, s, sz);
    ret_stdcall<2>(env, static_cast<u32>(s.size()));
}

void k32_set_current_dir_a(RecompEnv& env) {
    const std::string s = env.read_cstr(arg_u32(env, 0));
    host_ctx(env).current_dir = resolve_vfs_path(host_ctx(env), s);
    ret_stdcall<1>(env, 1);
}

void k32_get_windows_dir_a(RecompEnv& env) {
    const u32 buf = arg_u32(env, 0);
    const u32 sz  = arg_u32(env, 1);
    const std::string s = "C:\\Windows";
    if (buf && sz > 0) env.write_cstr(buf, s, sz);
    ret_stdcall<2>(env, static_cast<u32>(s.size()));
}

void k32_get_full_path_name_a(RecompEnv& env) {
    const std::string raw = env.read_cstr(arg_u32(env, 0));
    const u32 sz = arg_u32(env, 1);
    const u32 buf = arg_u32(env, 2);
    const u32 file_part_va = arg_u32(env, 3);
    const fs::path resolved = resolve_vfs_path(host_ctx(env), raw);
    const std::string s = resolved.empty() ? raw : resolved.string();
    if (buf && sz > 0) {
        env.write_cstr(buf, s, sz);
        if (file_part_va) {
            const auto slash = s.find_last_of("\\/");
            const u32 off = (slash == std::string::npos) ? 0u : static_cast<u32>(slash + 1);
            env.write32(file_part_va, buf + off);
        }
    }
    ret_stdcall<4>(env, static_cast<u32>(s.size()));
}

void k32_get_disk_free_space_ex_a(RecompEnv& env) {
    const u64 k10gb = 10ull * 1024ull * 1024ull * 1024ull;
    if (u32 p = arg_u32(env, 1)) env.write64(p, k10gb);
    if (u32 p = arg_u32(env, 2)) env.write64(p, k10gb * 4ull);
    if (u32 p = arg_u32(env, 3)) env.write64(p, k10gb);
    ret_stdcall<4>(env, 1);
}

static bool wildcard_match(const std::string& pattern, const std::string& text) {
    size_t pi = 0, ti = 0, star = std::string::npos, match = 0;
    while (ti < text.size()) {
        if (pi < pattern.size() && (pattern[pi] == '?' || pattern[pi] == text[ti])) {
            ++pi; ++ti;
        } else if (pi < pattern.size() && pattern[pi] == '*') {
            star = pi++;
            match = ti;
        } else if (star != std::string::npos) {
            pi = star + 1;
            ti = ++match;
        } else {
            return false;
        }
    }
    while (pi < pattern.size() && pattern[pi] == '*') ++pi;
    return pi == pattern.size();
}

static void fill_find_data(RecompEnv& env, u32 fd_va, const fs::path& p) {
    if (!fd_va || !env.ptr(fd_va)) return;
    std::memset(env.ptr(fd_va), 0, 320);
    std::error_code ec;
    const bool is_dir = fs::is_directory(p, ec);
    const u64 sz = is_dir ? 0u : fs::file_size(p, ec);
    env.write32(fd_va + 0, is_dir ? 0x10u : 0x80u); // FILE_ATTRIBUTE_DIRECTORY / NORMAL
    env.write32(fd_va + 28, static_cast<u32>(sz >> 32));
    env.write32(fd_va + 32, static_cast<u32>(sz & 0xFFFFFFFFu));
    env.write_cstr(fd_va + 44, p.filename().string(), 260);
}

void k32_find_first_file_a(RecompEnv& env) {
    const std::string raw = env.read_cstr(arg_u32(env, 0));
    const u32 fd_va = arg_u32(env, 1);
    auto& ctx = host_ctx(env);
    fs::path p = resolve_vfs_path(ctx, raw);
    fs::path dir = p.parent_path();
    const std::string pat = to_lower(p.filename().string());
    if (dir.empty()) dir = ctx.game_data_dir;

    ShimHostContext::FindState fs_state;
    std::error_code ec;
    if (fs::exists(dir, ec) && fs::is_directory(dir, ec)) {
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (wildcard_match(pat, to_lower(entry.path().filename().string()))) {
                fs_state.matches.push_back(entry.path());
            }
        }
    }
    if (fs_state.matches.empty()) {
        ctx.last_error = 2; // ERROR_FILE_NOT_FOUND
        ret_stdcall<2>(env, 0xFFFFFFFFu);
        return;
    }
    fill_find_data(env, fd_va, fs_state.matches[0]);
    fs_state.index = 1;
    const u32 h = ctx.next_handle++;
    ctx.find_handles[h] = std::move(fs_state);
    ret_stdcall<2>(env, h);
}

void k32_find_next_file_a(RecompEnv& env) {
    const u32 h = arg_u32(env, 0);
    const u32 fd_va = arg_u32(env, 1);
    auto& ctx = host_ctx(env);
    auto it = ctx.find_handles.find(h);
    if (it == ctx.find_handles.end() || it->second.index >= it->second.matches.size()) {
        ctx.last_error = 18; // ERROR_NO_MORE_FILES
        ret_stdcall<2>(env, 0);
        return;
    }
    fill_find_data(env, fd_va, it->second.matches[it->second.index++]);
    ret_stdcall<2>(env, 1);
}

void k32_find_close(RecompEnv& env) {
    host_ctx(env).find_handles.erase(arg_u32(env, 0));
    ret_stdcall<1>(env, 1);
}

void k32_create_thread(RecompEnv& env) {
    const u32 start_va = arg_u32(env, 2);
    const u32 tid_va   = arg_u32(env, 5);
    const u32 h = host_ctx(env).next_handle++;
    if (tid_va) env.write32(tid_va, h);
    std::printf("[Win32Shim] CreateThread(start=0x%08X) -> stub handle 0x%X\n", start_va, h);
    ret_stdcall<6>(env, h);
}

void mmio_open_stub(RecompEnv& env) {
    const std::string path = env.read_cstr(arg_u32(env, 0));
    std::printf("[Win32Shim] mmioOpenA(%s) -> stub NULL\n", path.c_str());
    ret_stdcall<3>(env, 0);
}

void k32_lstrcpy_a(RecompEnv& env) {
    const u32 dst = arg_u32(env, 0);
    const std::string s = env.read_cstr(arg_u32(env, 1));
    env.write_cstr(dst, s, static_cast<u32>(s.size() + 1));
    ret_stdcall<2>(env, dst);
}

void k32_lstrcat_a(RecompEnv& env) {
    const u32 dst = arg_u32(env, 0);
    const std::string a = env.read_cstr(dst);
    const std::string b = env.read_cstr(arg_u32(env, 1));
    const std::string c = a + b;
    env.write_cstr(dst, c, static_cast<u32>(c.size() + 1));
    ret_stdcall<2>(env, dst);
}

void k32_lstrlen_a(RecompEnv& env) {
    const std::string s = env.read_cstr(arg_u32(env, 0));
    ret_stdcall<1>(env, static_cast<u32>(s.size()));
}

void k32_output_debug_string_a(RecompEnv& env) {
    const std::string s = env.read_cstr(arg_u32(env, 0));
    std::printf("[GuestDebug] %s", s.c_str());
    if (s.empty() || s.back() != '\n') std::printf("\n");
    ret_stdcall<1>(env, 0);
}

void k32_create_mutex_a(RecompEnv& env) { ret_stdcall<3>(env, 0x3001u); }
void k32_open_mutex_a(RecompEnv& env)   { host_ctx(env).last_error = 2; ret_stdcall<3>(env, 0); }
void k32_get_logical_drives(RecompEnv& env) { ret_stdcall<0>(env, 0x0Cu); } // C:, D:
void k32_get_drive_type_a(RecompEnv& env) {
    const std::string root = to_lower(env.read_cstr(arg_u32(env, 0)));
    // Report D:\ and other secondary drives as DRIVE_CDROM (5) for original disc check
    const u32 dtype = (!root.empty() && root[0] == 'c') ? 3u : 5u;
    ret_stdcall<1>(env, dtype);
}
void k32_get_volume_info_a(RecompEnv& env) {
    const u32 label_va = arg_u32(env, 1);
    const u32 label_sz = arg_u32(env, 2);
    if (label_va && label_sz > 0) env.write_cstr(label_va, "HOD3", label_sz);
    ret_stdcall<8>(env, 1);
}

// ── USER32 / GDI32 / ADVAPI32 Shims ──────────────────────────────────────────
void u32_register_class_a(RecompEnv& env) {
    const u32 wc_va = arg_u32(env, 0);
    if (wc_va) {
        host_ctx(env).guest_wndproc_va = env.read32(wc_va + 4);
    }
    ret_stdcall<1>(env, 0x1001u);
}

void u32_create_window_ex_a(RecompEnv& env) {
    const u32 hwnd = host_ctx(env).guest_hwnd;
    if (host_ctx(env).guest_wndproc_va != 0) {
        env.invoke_guest_stdcall(host_ctx(env).guest_wndproc_va, { hwnd, 1u /*WM_CREATE*/, 0, 0 });
    }
    ret_stdcall<12>(env, hwnd);
}

void u32_get_client_rect(RecompEnv& env) {
    const u32 r = arg_u32(env, 1);
    if (r) {
        u32 w = 640, h = 480;
        if (host_ctx(env).renderer) host_ctx(env).renderer->get_resolution(w, h);
        env.write32(r + 0, 0);
        env.write32(r + 4, 0);
        env.write32(r + 8, w);
        env.write32(r + 12, h);
    }
    ret_stdcall<2>(env, 1);
}

void u32_peek_message_a(RecompEnv& env) {
    const u32 msg_va = arg_u32(env, 0);
    const u32 remove = arg_u32(env, 4);
    SDL_Event ev;
    if (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) {
            host_ctx(env).quit_posted = true;
            if (msg_va) {
                env.write32(msg_va + 0, host_ctx(env).guest_hwnd);
                env.write32(msg_va + 4, 0x0012u); // WM_QUIT
            }
            ret_stdcall<5>(env, 1);
            return;
        }
        if (remove && msg_va) {
            std::memset(env.ptr(msg_va), 0, 28);
            env.write32(msg_va + 0, host_ctx(env).guest_hwnd);
            env.write32(msg_va + 4, 0u);
        }
        ret_stdcall<5>(env, 1);
        return;
    }
    ret_stdcall<5>(env, 0);
}

void u32_get_message_a(RecompEnv& env) {
    const u32 msg_va = arg_u32(env, 0);
    if (host_ctx(env).quit_posted) {
        ret_stdcall<4>(env, 0);
        return;
    }
    if (msg_va) {
        std::memset(env.ptr(msg_va), 0, 28);
        env.write32(msg_va + 0, host_ctx(env).guest_hwnd);
        env.write32(msg_va + 4, 0x0113u); // WM_TIMER tick
    }
    ret_stdcall<4>(env, 1);
}

void u32_dispatch_message_a(RecompEnv& env) {
    const u32 msg_va = arg_u32(env, 0);
    if (msg_va && host_ctx(env).guest_wndproc_va != 0) {
        const u32 hwnd = env.read32(msg_va + 0);
        const u32 msg  = env.read32(msg_va + 4);
        const u32 wp   = env.read32(msg_va + 8);
        const u32 lp   = env.read32(msg_va + 12);
        if (msg != 0) {
            const u32 res = env.invoke_guest_stdcall(host_ctx(env).guest_wndproc_va, { hwnd, msg, wp, lp });
            ret_stdcall<1>(env, res);
            return;
        }
    }
    ret_stdcall<1>(env, 0);
}

void u32_post_quit_message(RecompEnv& env) {
    host_ctx(env).quit_posted = true;
    ret_stdcall<1>(env, 0);
}

void u32_get_cursor_pos(RecompEnv& env) {
    const u32 pt = arg_u32(env, 0);
    int x = 0, y = 0;
    SDL_GetMouseState(&x, &y);
    if (pt) {
        env.write32(pt + 0, static_cast<u32>(x));
        env.write32(pt + 4, static_cast<u32>(y));
    }
    ret_stdcall<1>(env, 1);
}

void u32_message_box_a(RecompEnv& env) {
    const std::string text  = env.read_cstr(arg_u32(env, 1));
    const std::string title = env.read_cstr(arg_u32(env, 2));
    std::printf("[GuestMsgBox] %s: %s\n", title.c_str(), text.c_str());
    std::printf("[GuestTrace] recent VAs:");
    for (u32 i = 0; i < 16; ++i) {
        std::printf(" 0x%08X", env.recent_vas[(env.recent_idx + i) & 15u]);
    }
    std::printf("\n");
    ret_stdcall<4>(env, 1); // IDOK
}

void adv_reg_open_a(RecompEnv& env) {
    const std::string sub = env.read_cstr(arg_u32(env, 1));
    const u32 out_va = arg_u32(env, 4);
    auto& ctx = host_ctx(env);
    const u32 h = ctx.next_handle++;
    ctx.reg_keys[h] = sub;
    if (out_va) env.write32(out_va, h);
    ret_stdcall<5>(env, 0); // ERROR_SUCCESS
}

void adv_reg_query_a(RecompEnv& env) {
    const std::string val_name = to_lower(env.read_cstr(arg_u32(env, 1)));
    const u32 type_va = arg_u32(env, 3);
    const u32 data_va = arg_u32(env, 4);
    const u32 size_va = arg_u32(env, 5);
    const auto* cfg = host_ctx(env).config;

    u32 dword_val = 0;
    bool is_dword = false;
    bool is_str = false;
    std::string str_val;
    if (val_name == "played")           { is_dword = true; dword_val = 1; }
    else if (val_name == "path")        { is_str = true; str_val = host_ctx(env).game_data_dir.string(); }
    else if (val_name == "screenmode")  { is_dword = true; dword_val = 0; }
    else if (val_name == "screenwidth") { is_dword = true; dword_val = cfg ? cfg->config().screen_width : 1280; }
    else if (val_name == "screenheight"){ is_dword = true; dword_val = cfg ? cfg->config().screen_height : 960; }
    else if (val_name == "soundvolume") { is_dword = true; dword_val = 100; }
    else if (val_name == "bloodcolor")  { is_dword = true; dword_val = cfg ? cfg->config().blood_color : 0; }
    else if (val_name == "life")        { is_dword = true; dword_val = cfg ? cfg->config().lives : 3; }
    else if (val_name == "credit")      { is_dword = true; dword_val = cfg ? cfg->config().credits : 9; }
    else if (val_name == "language")    { is_dword = true; dword_val = 0; }
    else if (val_name == "inputdevice") { is_dword = true; dword_val = 0; }
    else if (val_name == "ctrltype1p")  { is_dword = true; dword_val = 0; }
    else if (val_name == "ctrltype2p")  { is_dword = true; dword_val = 1; }
    else {
        ret_stdcall<6>(env, 2); // ERROR_FILE_NOT_FOUND
        return;
    }

    if (is_dword) {
        if (type_va) env.write32(type_va, 4); // REG_DWORD
        if (data_va && size_va && env.read32(size_va) >= 4) env.write32(data_va, dword_val);
        if (size_va) env.write32(size_va, 4);
    } else if (is_str) {
        const u32 needed = static_cast<u32>(str_val.size() + 1);
        if (type_va) env.write32(type_va, 1); // REG_SZ
        if (data_va && size_va) {
            const u32 cap = env.read32(size_va);
            if (cap < needed) {
                env.write32(size_va, needed);
                ret_stdcall<6>(env, 234); // ERROR_MORE_DATA
                return;
            }
            env.write_cstr(data_va, str_val, cap);
        }
        if (size_va) env.write32(size_va, needed);
    }
    ret_stdcall<6>(env, 0);
}

void adv_reg_set_a(RecompEnv& env) { ret_stdcall<6>(env, 0); }

void adv_get_user_name_a(RecompEnv& env) {
    const u32 buf = arg_u32(env, 0);
    const u32 sz_va = arg_u32(env, 1);
    if (buf && sz_va) {
        env.write_cstr(buf, "AGENT", env.read32(sz_va));
        env.write32(sz_va, 6);
    }
    ret_stdcall<2>(env, 1);
}

void k32_get_proc_address(RecompEnv& env) {
    const std::string proc = env.read_cstr(arg_u32(env, 1));
    std::printf("[Win32Shim] GetProcAddress(%s)\n", proc.c_str());
    if (proc == "MessageBoxA") {
        static u32 s_mb_thunk = 0;
        if (s_mb_thunk == 0) s_mb_thunk = env.register_thunk("dyn!MessageBoxA", u32_message_box_a);
        ret_stdcall<2>(env, s_mb_thunk);
        return;
    }
    if (proc == "GetActiveWindow" || proc == "GetLastActivePopup") {
        static u32 s_hwnd_thunk = 0;
        if (s_hwnd_thunk == 0) {
            s_hwnd_thunk = env.register_thunk("dyn!GetActiveHwnd", [](RecompEnv& e) {
                ret_stdcall<1>(e, host_ctx(e).guest_hwnd);
            });
        }
        ret_stdcall<2>(env, s_hwnd_thunk);
        return;
    }
    ret_stdcall<2>(env, 0);
}

// ── DINPUT8 / DSOUND Shims ───────────────────────────────────────────────────
u32 g_di8_vtbl_va  = 0;
u32 g_did_vtbl_va  = 0;
u32 g_ds8_vtbl_va  = 0;
u32 g_dsb_vtbl_va  = 0;

void di8_create_device(RecompEnv& env) {
    const u32 guid_va = arg_u32(env, 1);
    const u32 out_va  = arg_u32(env, 2);
    auto& ctx = host_ctx(env);
    const u32 g0 = guid_va ? env.read32(guid_va) : 0;
    // GUID_SysMouse = 6F1D2B60-..., GUID_SysKeyboard = 6F1D2B61-...
    u32 dev_va = 0;
    if (g0 == 0x6F1D2B60u) {
        if (ctx.di_mouse_va == 0) {
            ctx.di_mouse_va = env.com_alloc(8);
            env.write32(ctx.di_mouse_va, g_did_vtbl_va);
            env.write32(ctx.di_mouse_va + 4, 1); // Mouse
        }
        dev_va = ctx.di_mouse_va;
    } else {
        if (ctx.di_kbd_va == 0) {
            ctx.di_kbd_va = env.com_alloc(8);
            env.write32(ctx.di_kbd_va, g_did_vtbl_va);
            env.write32(ctx.di_kbd_va + 4, 2); // Keyboard
        }
        dev_va = ctx.di_kbd_va;
    }
    if (out_va) env.write32(out_va, dev_va);
    ret_stdcall<4>(env, 0);
}

void did_get_device_state(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    const u32 sz   = arg_u32(env, 1);
    const u32 data = arg_u32(env, 2);
    if (data && sz > 0) std::memset(env.ptr(data), 0, sz);

    const u32 kind = env.read32(self + 4);
    if (kind == 1 && data && sz >= 16) {
        int rx = 0, ry = 0;
        const u32 buttons = SDL_GetRelativeMouseState(&rx, &ry);
        env.write32(data + 0, static_cast<u32>(rx));
        env.write32(data + 4, static_cast<u32>(ry));
        env.write8(data + 12, (buttons & SDL_BUTTON(SDL_BUTTON_LEFT))   ? 0x80 : 0);
        env.write8(data + 13, (buttons & SDL_BUTTON(SDL_BUTTON_RIGHT))  ? 0x80 : 0);
        env.write8(data + 14, (buttons & SDL_BUTTON(SDL_BUTTON_MIDDLE)) ? 0x80 : 0);
    }
    ret_stdcall<3>(env, 0);
}

void ds8_create_sound_buffer(RecompEnv& env) {
    const u32 out_va = arg_u32(env, 2);
    const u32 buf_va = env.com_alloc(8);
    env.write32(buf_va, g_dsb_vtbl_va);
    if (out_va) env.write32(out_va, buf_va);
    ret_stdcall<4>(env, 0);
}

template <u32 Args>
void stub_ok(RecompEnv& env) { ret_stdcall<Args>(env, 0); }
template <u32 Args>
void stub_one(RecompEnv& env) { ret_stdcall<Args>(env, 1); }

void stub_com_qi_self(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    const u32 out_va = arg_u32(env, 2);
    if (out_va) env.write32(out_va, self);
    ret_stdcall<3>(env, 0);
}

void ds8_duplicate_sound_buffer(RecompEnv& env) {
    const u32 src = arg_u32(env, 1);
    const u32 out_va = arg_u32(env, 2);
    if (out_va) env.write32(out_va, src);
    ret_stdcall<3>(env, 0);
}

void dsb_lock(RecompEnv& env) {
    const u32 bytes = arg_u32(env, 2);
    const u32 p1_va = arg_u32(env, 3);
    const u32 b1_va = arg_u32(env, 4);
    const u32 p2_va = arg_u32(env, 5);
    const u32 b2_va = arg_u32(env, 6);
    static u32 s_scratch = 0;
    static u32 s_scratch_sz = 0;
    const u32 need = (bytes > 0) ? bytes : 4096u;
    if (need > s_scratch_sz) {
        s_scratch = env.guest_alloc((std::max)(need, 65536u));
        s_scratch_sz = (std::max)(need, 65536u);
    }
    if (p1_va) env.write32(p1_va, s_scratch);
    if (b1_va) env.write32(b1_va, bytes);
    if (p2_va) env.write32(p2_va, 0);
    if (b2_va) env.write32(b2_va, 0);
    ret_stdcall<8>(env, 0);
}

u32 alloc_vt(RecompEnv& env, const std::vector<std::pair<const char*, ThunkFn>>& slots) {
    const u32 va = env.com_alloc(static_cast<u32>(slots.size() * 4));
    for (u32 i = 0; i < slots.size(); ++i) {
        env.write32(va + i * 4, env.register_thunk(slots[i].first, slots[i].second));
    }
    return va;
}

void thunk_dinput8_create(RecompEnv& env) {
    const u32 out_va = arg_u32(env, 3);
    auto& ctx = host_ctx(env);
    if (ctx.dinput8_obj_va == 0) {
        g_di8_vtbl_va = alloc_vt(env, {
            { "IDirectInput8::QueryInterface", stub_com_qi_self },
            { "IDirectInput8::AddRef",         stub_one<1> },
            { "IDirectInput8::Release",        stub_one<1> },
            { "IDirectInput8::CreateDevice",   di8_create_device },
            { "IDirectInput8::EnumDevices",    stub_ok<5> },
            { "IDirectInput8::GetDeviceStatus",stub_ok<2> },
            { "IDirectInput8::RunControlPanel",stub_ok<3> },
            { "IDirectInput8::Initialize",     stub_ok<3> },
        });
        g_did_vtbl_va = alloc_vt(env, {
            { "IDirectInputDevice8::QueryInterface",        stub_com_qi_self },
            { "IDirectInputDevice8::AddRef",                stub_one<1> },
            { "IDirectInputDevice8::Release",               stub_one<1> },
            { "IDirectInputDevice8::GetCapabilities",       stub_ok<2> },
            { "IDirectInputDevice8::EnumObjects",           stub_ok<4> },
            { "IDirectInputDevice8::GetProperty",           stub_ok<3> },
            { "IDirectInputDevice8::SetProperty",           stub_ok<3> },
            { "IDirectInputDevice8::Acquire",               stub_ok<1> },
            { "IDirectInputDevice8::Unacquire",             stub_ok<1> },
            { "IDirectInputDevice8::GetDeviceState",        did_get_device_state },
            { "IDirectInputDevice8::GetDeviceData",         stub_ok<5> },
            { "IDirectInputDevice8::SetDataFormat",         stub_ok<2> },
            { "IDirectInputDevice8::SetEventNotification",  stub_ok<2> },
            { "IDirectInputDevice8::SetCooperativeLevel",   stub_ok<3> },
            { "IDirectInputDevice8::GetObjectInfo",         stub_ok<4> },
            { "IDirectInputDevice8::GetDeviceInfo",         stub_ok<2> },
            { "IDirectInputDevice8::RunControlPanel",       stub_ok<3> },
            { "IDirectInputDevice8::Initialize",            stub_ok<4> },
            { "IDirectInputDevice8::CreateEffect",          stub_ok<5> },
            { "IDirectInputDevice8::EnumEffects",           stub_ok<4> },
            { "IDirectInputDevice8::GetEffectInfo",         stub_ok<3> },
            { "IDirectInputDevice8::GetForceFeedbackState", stub_ok<2> },
            { "IDirectInputDevice8::SendForceFeedbackCmd",  stub_ok<2> },
            { "IDirectInputDevice8::EnumCreatedEffectObjs", stub_ok<4> },
            { "IDirectInputDevice8::Escape",                stub_ok<2> },
            { "IDirectInputDevice8::Poll",                  stub_ok<1> },
        });
        ctx.dinput8_obj_va = env.com_alloc(8);
        env.write32(ctx.dinput8_obj_va, g_di8_vtbl_va);
    }
    if (out_va) env.write32(out_va, ctx.dinput8_obj_va);
    ret_stdcall<5>(env, 0);
}

void thunk_dsound_create8(RecompEnv& env) {
    const u32 out_va = arg_u32(env, 1);
    auto& ctx = host_ctx(env);
    if (ctx.dsound_obj_va == 0) {
        g_ds8_vtbl_va = alloc_vt(env, {
            { "IDirectSound8::QueryInterface",       stub_com_qi_self },
            { "IDirectSound8::AddRef",               stub_one<1> },
            { "IDirectSound8::Release",              stub_one<1> },
            { "IDirectSound8::CreateSoundBuffer",    ds8_create_sound_buffer },
            { "IDirectSound8::GetCaps",              stub_ok<2> },
            { "IDirectSound8::DuplicateSoundBuffer", ds8_duplicate_sound_buffer },
            { "IDirectSound8::SetCooperativeLevel",  stub_ok<3> },
            { "IDirectSound8::Compact",              stub_ok<1> },
            { "IDirectSound8::GetSpeakerConfig",     stub_ok<2> },
            { "IDirectSound8::SetSpeakerConfig",     stub_ok<2> },
            { "IDirectSound8::Initialize",           stub_ok<2> },
        });
        g_dsb_vtbl_va = alloc_vt(env, {
            { "IDirectSoundBuffer::QueryInterface",     stub_com_qi_self },
            { "IDirectSoundBuffer::AddRef",             stub_one<1> },
            { "IDirectSoundBuffer::Release",            stub_one<1> },
            { "IDirectSoundBuffer::GetCaps",            stub_ok<2> },
            { "IDirectSoundBuffer::GetCurrentPosition", stub_ok<3> },
            { "IDirectSoundBuffer::GetFormat",          stub_ok<4> },
            { "IDirectSoundBuffer::GetVolume",          stub_ok<2> },
            { "IDirectSoundBuffer::GetPan",             stub_ok<2> },
            { "IDirectSoundBuffer::GetFrequency",       stub_ok<2> },
            { "IDirectSoundBuffer::GetStatus",          stub_ok<2> },
            { "IDirectSoundBuffer::Initialize",         stub_ok<3> },
            { "IDirectSoundBuffer::Lock",               dsb_lock },
            { "IDirectSoundBuffer::Play",               stub_ok<4> },
            { "IDirectSoundBuffer::SetCurrentPosition", stub_ok<2> },
            { "IDirectSoundBuffer::SetFormat",          stub_ok<2> },
            { "IDirectSoundBuffer::SetVolume",          stub_ok<2> },
            { "IDirectSoundBuffer::SetPan",             stub_ok<2> },
            { "IDirectSoundBuffer::SetFrequency",       stub_ok<2> },
            { "IDirectSoundBuffer::Stop",               stub_ok<1> },
            { "IDirectSoundBuffer::Unlock",             stub_ok<5> },
            { "IDirectSoundBuffer::Restore",            stub_ok<1> },
        });
        ctx.dsound_obj_va = env.com_alloc(8);
        env.write32(ctx.dsound_obj_va, g_ds8_vtbl_va);
    }
    if (out_va) env.write32(out_va, ctx.dsound_obj_va);
    ret_stdcall<3>(env, 0);
}

const std::unordered_map<std::string, ThunkFn>& import_registry() {
    static const std::unordered_map<std::string, ThunkFn> reg = {
        // d3d8 / dinput8 / dsound
        { "d3d8.dll!Direct3DCreate8",           thunk_Direct3DCreate8 },
        { "dinput8.dll!DirectInput8Create",     thunk_dinput8_create },
        { "dsound.dll!Ord#11",                  thunk_dsound_create8 },
        { "dsound.dll!DirectSoundCreate8",      thunk_dsound_create8 },

        // KERNEL32
        { "kernel32.dll!GetLastError",              k32_get_last_error },
        { "kernel32.dll!SetLastError",              k32_set_last_error },
        { "kernel32.dll!GetModuleHandleA",          k32_get_module_handle_a },
        { "kernel32.dll!GetModuleFileNameA",        k32_get_module_filename_a },
        { "kernel32.dll!GetCommandLineA",           k32_get_command_line_a },
        { "kernel32.dll!GetStartupInfoA",           k32_get_startup_info_a },
        { "kernel32.dll!GetVersionExA",             k32_get_version_ex_a },
        { "kernel32.dll!GetSystemInfo",             k32_get_system_info },
        { "kernel32.dll!HeapCreate",                k32_heap_create },
        { "kernel32.dll!HeapDestroy",               k32_heap_destroy },
        { "kernel32.dll!HeapAlloc",                 k32_heap_alloc },
        { "kernel32.dll!HeapFree",                  k32_heap_free },
        { "kernel32.dll!HeapReAlloc",               k32_heap_realloc },
        { "kernel32.dll!HeapSize",                  k32_heap_size },
        { "kernel32.dll!VirtualAlloc",              k32_virtual_alloc },
        { "kernel32.dll!VirtualFree",               k32_virtual_free },
        { "kernel32.dll!VirtualQuery",              k32_virtual_query },
        { "kernel32.dll!VirtualProtect",            k32_virtual_protect },
        { "kernel32.dll!TlsAlloc",                  k32_tls_alloc },
        { "kernel32.dll!TlsFree",                   k32_tls_free },
        { "kernel32.dll!TlsGetValue",               k32_tls_get_value },
        { "kernel32.dll!TlsSetValue",               k32_tls_set_value },
        { "kernel32.dll!GetEnvironmentStringsW",    k32_get_env_strings_w },
        { "kernel32.dll!FreeEnvironmentStringsW",   stub_one<1> },
        { "kernel32.dll!GetEnvironmentStrings",     k32_get_env_strings_a },
        { "kernel32.dll!FreeEnvironmentStringsA",   stub_one<1> },
        { "kernel32.dll!GetStdHandle",              k32_get_std_handle },
        { "kernel32.dll!SetStdHandle",              stub_one<2> },
        { "kernel32.dll!GetFileType",               k32_get_file_type },
        { "kernel32.dll!SetHandleCount",            stub_one<1> },
        { "kernel32.dll!GetACP",                    k32_get_acp },
        { "kernel32.dll!GetOEMCP",                  k32_get_oemcp },
        { "kernel32.dll!GetCPInfo",                 k32_get_cp_info },
        { "kernel32.dll!MultiByteToWideChar",       k32_mb_to_wc },
        { "kernel32.dll!WideCharToMultiByte",       k32_wc_to_mb },
        { "kernel32.dll!GetStringTypeW",            k32_get_string_type_w },
        { "kernel32.dll!GetStringTypeA",            k32_get_string_type_a },
        { "kernel32.dll!LCMapStringW",              k32_lcmap_w },
        { "kernel32.dll!LCMapStringA",              k32_lcmap_a },
        { "kernel32.dll!GetLocaleInfoA",            k32_get_locale_info_a },
        { "kernel32.dll!ExitProcess",               k32_exit_process },
        { "kernel32.dll!TerminateProcess",          k32_terminate_process },
        { "kernel32.dll!GetCurrentProcess",         stub_one<0> },
        { "kernel32.dll!GetCurrentProcessId",       stub_one<0> },
        { "kernel32.dll!GetCurrentThread",          stub_one<0> },
        { "kernel32.dll!GetCurrentThreadId",        stub_one<0> },
        { "kernel32.dll!GetThreadPriority",         stub_ok<1> },
        { "kernel32.dll!SetThreadPriority",         stub_one<2> },
        { "kernel32.dll!SetThreadPriorityBoost",    stub_one<2> },
        { "kernel32.dll!SetThreadAffinityMask",     stub_one<2> },
        { "kernel32.dll!InitializeCriticalSection", stub_ok<1> },
        { "kernel32.dll!EnterCriticalSection",      stub_ok<1> },
        { "kernel32.dll!LeaveCriticalSection",      stub_ok<1> },
        { "kernel32.dll!DeleteCriticalSection",     stub_ok<1> },
        { "kernel32.dll!InterlockedIncrement",      k32_interlocked_inc },
        { "kernel32.dll!InterlockedExchange",       k32_interlocked_xchg },
        { "kernel32.dll!GetTickCount",              k32_get_tick_count },
        { "kernel32.dll!QueryPerformanceCounter",   k32_qpc },
        { "kernel32.dll!QueryPerformanceFrequency", k32_qpf },
        { "kernel32.dll!GetSystemTimeAsFileTime",   k32_get_system_time_filetime },
        { "kernel32.dll!GetLocalTime",              k32_get_local_time },
        { "kernel32.dll!Sleep",                     k32_sleep },
        { "kernel32.dll!CreateFileA",               k32_create_file_a },
        { "kernel32.dll!CloseHandle",               k32_close_handle },
        { "kernel32.dll!GetFileSize",               k32_get_file_size },
        { "kernel32.dll!SetFilePointer",            k32_set_file_pointer },
        { "kernel32.dll!ReadFile",                  k32_read_file },
        { "kernel32.dll!WriteFile",                 k32_write_file },
        { "kernel32.dll!SetEndOfFile",              stub_one<1> },
        { "kernel32.dll!FlushFileBuffers",          stub_one<1> },
        { "kernel32.dll!GetCurrentDirectoryA",      k32_get_current_dir_a },
        { "kernel32.dll!SetCurrentDirectoryA",      k32_set_current_dir_a },
        { "kernel32.dll!GetWindowsDirectoryA",      k32_get_windows_dir_a },
        { "kernel32.dll!GetFullPathNameA",          k32_get_full_path_name_a },
        { "kernel32.dll!GetDiskFreeSpaceExA",       k32_get_disk_free_space_ex_a },
        { "kernel32.dll!GetOverlappedResult",       stub_one<4> },
        { "kernel32.dll!FindFirstFileA",            k32_find_first_file_a },
        { "kernel32.dll!FindNextFileA",             k32_find_next_file_a },
        { "kernel32.dll!FindClose",                 k32_find_close },
        { "kernel32.dll!CreateThread",              k32_create_thread },
        { "kernel32.dll!ExitThread",                stub_ok<1> },
        { "kernel32.dll!SuspendThread",             stub_ok<1> },
        { "kernel32.dll!ResumeThread",              stub_one<1> },
        { "kernel32.dll!CreateDirectoryA",          stub_one<2> },
        { "kernel32.dll!lstrcpyA",                  k32_lstrcpy_a },
        { "kernel32.dll!lstrcatA",                  k32_lstrcat_a },
        { "kernel32.dll!lstrlenA",                  k32_lstrlen_a },
        { "kernel32.dll!OutputDebugStringA",        k32_output_debug_string_a },
        { "kernel32.dll!CreateMutexA",              k32_create_mutex_a },
        { "kernel32.dll!OpenMutexA",                k32_open_mutex_a },
        { "kernel32.dll!ReleaseMutex",              stub_one<1> },
        { "kernel32.dll!CreateEventA",              stub_one<4> },
        { "kernel32.dll!SetEvent",                  stub_one<1> },
        { "kernel32.dll!ResetEvent",                stub_one<1> },
        { "kernel32.dll!PulseEvent",                stub_one<1> },
        { "kernel32.dll!WaitForSingleObject",       stub_ok<2> },
        { "kernel32.dll!GetLogicalDrives",          k32_get_logical_drives },
        { "kernel32.dll!GetDriveTypeA",             k32_get_drive_type_a },
        { "kernel32.dll!GetVolumeInformationA",     k32_get_volume_info_a },
        { "kernel32.dll!IsBadReadPtr",              stub_ok<2> },
        { "kernel32.dll!IsBadWritePtr",             stub_ok<2> },
        { "kernel32.dll!IsBadCodePtr",              stub_ok<1> },
        { "kernel32.dll!SetUnhandledExceptionFilter", stub_ok<1> },
        { "kernel32.dll!UnhandledExceptionFilter",  stub_ok<1> },
        { "kernel32.dll!RtlUnwind",                 stub_ok<4> },
        { "kernel32.dll!RaiseException",            stub_ok<4> },
        { "kernel32.dll!LoadLibraryA",              stub_one<1> },
        { "kernel32.dll!GetProcAddress",            k32_get_proc_address },

        // USER32
        { "user32.dll!RegisterClassA",              u32_register_class_a },
        { "user32.dll!CreateWindowExA",             u32_create_window_ex_a },
        { "user32.dll!ShowWindow",                  stub_one<2> },
        { "user32.dll!MoveWindow",                  stub_one<6> },
        { "user32.dll!SetWindowPos",                stub_one<7> },
        { "user32.dll!GetClientRect",               u32_get_client_rect },
        { "user32.dll!GetWindowRect",               u32_get_client_rect },
        { "user32.dll!AdjustWindowRect",            stub_one<3> },
        { "user32.dll!SetRect",                     stub_one<5> },
        { "user32.dll!PeekMessageA",                u32_peek_message_a },
        { "user32.dll!GetMessageA",                 u32_get_message_a },
        { "user32.dll!TranslateMessage",            stub_ok<1> },
        { "user32.dll!DispatchMessageA",            u32_dispatch_message_a },
        { "user32.dll!DefWindowProcA",              stub_ok<4> },
        { "user32.dll!PostQuitMessage",             u32_post_quit_message },
        { "user32.dll!PostMessageA",                stub_one<4> },
        { "user32.dll!GetCursorPos",                u32_get_cursor_pos },
        { "user32.dll!ScreenToClient",              stub_one<2> },
        { "user32.dll!ShowCursor",                  stub_ok<1> },
        { "user32.dll!GetDC",                       stub_one<1> },
        { "user32.dll!ReleaseDC",                   stub_one<2> },
        { "user32.dll!SetTimer",                    stub_one<4> },
        { "user32.dll!KillTimer",                   stub_one<2> },
        { "user32.dll!ChangeDisplaySettingsA",      stub_ok<2> },
        { "user32.dll!MessageBoxA",                 u32_message_box_a },
        { "user32.dll!LoadCursorA",                 stub_one<2> },
        { "user32.dll!LoadIconA",                   stub_one<2> },
        { "user32.dll!LoadMenuA",                   stub_ok<2> },
        { "user32.dll!LoadAcceleratorsA",           stub_ok<2> },
        { "user32.dll!TranslateAcceleratorA",       stub_ok<3> },
        { "user32.dll!GetWindowLongA",              stub_ok<2> },
        { "user32.dll!SetWindowLongA",              stub_ok<3> },
        { "user32.dll!GetClassLongA",               stub_ok<2> },

        // GDI32 / ADVAPI32 / WINMM
        { "gdi32.dll!GetStockObject",               stub_one<1> },
        { "gdi32.dll!GetDeviceCaps",                stub_ok<2> },
        { "advapi32.dll!RegOpenKeyExA",             adv_reg_open_a },
        { "advapi32.dll!RegQueryValueExA",          adv_reg_query_a },
        { "advapi32.dll!RegSetValueExA",            adv_reg_set_a },
        { "advapi32.dll!GetUserNameA",              adv_get_user_name_a },
        { "winmm.dll!timeBeginPeriod",              stub_ok<1> },
        { "winmm.dll!timeEndPeriod",                stub_ok<1> },
        { "winmm.dll!timeSetEvent",                 stub_one<5> },
        { "winmm.dll!timeKillEvent",                stub_ok<1> },
        { "winmm.dll!mmioOpenA",                    mmio_open_stub },
        { "winmm.dll!mmioClose",                    stub_ok<2> },
        { "winmm.dll!mmioRead",                     stub_ok<3> },
        { "winmm.dll!mmioSeek",                     [](RecompEnv& e) { ret_stdcall<3>(e, 0xFFFFFFFFu); } },
        { "winmm.dll!mmioDescend",                  stub_one<4> },
        { "winmm.dll!mmioAscend",                   stub_ok<3> },
        { "winmm.dll!mmioCreateChunk",              stub_ok<3> },
        { "winmm.dll!mmioGetInfo",                  stub_ok<3> },
        { "winmm.dll!mmioSetInfo",                  stub_ok<3> },
        { "winmm.dll!mmioAdvance",                  stub_ok<4> },
    };
    return reg;
}

} // namespace

bool load_pe32_into_guest(
    RecompEnv& env,
    const fs::path& pe_path,
    u32& out_entry_va,
    u32& out_text_start,
    u32& out_text_end) {
    std::ifstream ifs(pe_path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return false;
    const size_t sz = static_cast<size_t>(ifs.tellg());
    ifs.seekg(0, std::ios::beg);
    std::vector<u8> bytes(sz);
    ifs.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz));
    if (sz < 0x100 || bytes[0] != 'M' || bytes[1] != 'Z') return false;

    u32 pe_off = 0;
    std::memcpy(&pe_off, bytes.data() + 0x3C, 4);
    if (pe_off + 24 > sz || std::memcmp(bytes.data() + pe_off, "PE\0\0", 4) != 0) return false;

    u16 machine = 0, num_sec = 0, opt_size = 0;
    std::memcpy(&machine, bytes.data() + pe_off + 4, 2);
    std::memcpy(&num_sec, bytes.data() + pe_off + 6, 2);
    std::memcpy(&opt_size, bytes.data() + pe_off + 20, 2);
    if (machine != 0x014C) return false;

    const u32 opt_off = pe_off + 24;
    u32 entry_rva = 0, image_base = 0, hdr_size = 0, imp_rva = 0;
    std::memcpy(&entry_rva, bytes.data() + opt_off + 16, 4);
    std::memcpy(&image_base, bytes.data() + opt_off + 28, 4);
    std::memcpy(&hdr_size, bytes.data() + opt_off + 60, 4);
    std::memcpy(&imp_rva, bytes.data() + opt_off + 104, 4);

    if (image_base + hdr_size < kGuestArenaSize) {
        std::memcpy(env.mem.data() + image_base, bytes.data(), (std::min)(static_cast<size_t>(hdr_size), sz));
    }

    out_entry_va = image_base + entry_rva;
    out_text_start = 0;
    out_text_end = 0;

    const u32 sec_off = opt_off + opt_size;
    for (u16 i = 0; i < num_sec; ++i) {
        const u8* sh = bytes.data() + sec_off + i * 40;
        char nb[9] = {};
        std::memcpy(nb, sh, 8);
        u32 vsz = 0, vrva = 0, rsz = 0, roff = 0;
        std::memcpy(&vsz, sh + 8, 4);
        std::memcpy(&vrva, sh + 12, 4);
        std::memcpy(&rsz, sh + 16, 4);
        std::memcpy(&roff, sh + 20, 4);

        const u32 va = image_base + vrva;
        const u32 copy_len = (std::min)(rsz, static_cast<u32>(sz - (std::min)(static_cast<size_t>(roff), sz)));
        if (va + (std::max)(vsz, copy_len) < kGuestArenaSize && copy_len > 0) {
            std::memcpy(env.mem.data() + va, bytes.data() + roff, copy_len);
        }
        if (std::string(nb) == ".text") {
            out_text_start = va;
            out_text_end   = va + rsz;
        }
    }

    // Patch Import Address Table slots with synthetic thunk VAs
    if (imp_rva != 0) {
        const auto& reg = import_registry();
        auto& ctx = host_ctx(env);
        u32 desc_va = image_base + imp_rva;
        u32 patched = 0;
        while (true) {
            const u32 orig_ft = env.read32(desc_va + 0);
            const u32 name_rva = env.read32(desc_va + 12);
            const u32 ft_rva = env.read32(desc_va + 16);
            if (name_rva == 0 || ft_rva == 0) break;

            const std::string dll = to_lower(env.read_cstr(image_base + name_rva));
            u32 lookup_va = image_base + (orig_ft ? orig_ft : ft_rva);
            u32 iat_va    = image_base + ft_rva;

            while (true) {
                const u32 entry = env.read32(lookup_va);
                if (entry == 0) break;

                std::string fname;
                if (entry & 0x80000000u) {
                    fname = "Ord#" + std::to_string(entry & 0xFFFFu);
                } else {
                    fname = env.read_cstr(image_base + entry + 2);
                }

                const std::string key = dll + "!" + fname;
                auto it = reg.find(key);
                ThunkFn handler = (it != reg.end()) ? it->second : thunk_unimplemented;
                const u32 thunk_va = env.register_thunk(key, handler);
                env.write32(iat_va, thunk_va);
                ctx.iat_slot_names[iat_va] = key;
                patched++;

                lookup_va += 4;
                iat_va    += 4;
            }
            desc_va += 20;
        }
        std::printf("[Win32Shim] Loaded PE %s (entry=0x%08X, patched %u IAT imports)\n",
                    pe_path.filename().string().c_str(), out_entry_va, patched);
    }

    return out_text_end > out_text_start;
}

void init_win32_shims(RecompEnv& env, ShimHostContext& host) {
    env.host_state = &host;
    if (!host.d3d8) {
        host.d3d8 = std::make_unique<D3D8ShimContext>();
    }
    host.d3d8->init_vtable_factories(env);
}

ShimHostContext::ShimHostContext() = default;
ShimHostContext::~ShimHostContext() {
    for (auto& [h, f] : open_files) {
        if (f.fp) std::fclose(f.fp);
    }
    open_files.clear();
}

} // namespace hotd3::recomp
