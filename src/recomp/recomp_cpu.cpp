// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "recomp/recomp_cpu.h"
#include <cstdio>

namespace hotd3::recomp {

void RecompEnv::init_arenas() {
    mem.assign(kGuestArenaSize, 0);
    com_mem.assign(kComArenaSize, 0);
    heap_cursor = kGuestHeapBase;
    com_cursor  = kComArenaBase;
    esp         = kGuestStackTop - 64;
    ebp         = esp;
    exit_requested = false;
    exit_code      = 0;
    call_count     = 0;
    last_va        = 0;
    thunks.clear();
    thunk_names.clear();

    // Minimal Win32 TEB/SEH chain setup at kGuestTebVa (fs:[0] = -1)
    write32(kGuestTebVa + 0x00, 0xFFFFFFFFu); // NtTib.ExceptionList
    write32(kGuestTebVa + 0x04, kGuestStackTop);
    write32(kGuestTebVa + 0x08, kGuestStackBase);
    write32(kGuestTebVa + 0x18, kGuestTebVa); // Self pointer
    write32(kGuestTebVa + 0x20, 1);           // PID
    write32(kGuestTebVa + 0x24, 1);           // TID
}

void RecompEnv::register_text_range(u32 start_va, u32 end_va) {
    text_start = start_va;
    text_end   = end_va;
    if (end_va > start_va) {
        fn_table.assign(end_va - start_va, nullptr);
    } else {
        fn_table.clear();
    }
}

void RecompEnv::register_function(u32 va, RecompFn fn) {
    if (va >= text_start && va < text_end) {
        fn_table[va - text_start] = fn;
    }
}

u32 RecompEnv::register_thunk(const std::string& name, ThunkFn fn) {
    const u32 idx = static_cast<u32>(thunks.size());
    thunks.push_back(fn);
    thunk_names.push_back(name);
    return kThunkBaseVa + idx;
}

u8* RecompEnv::ptr(u32 va) {
    if (va < kGuestArenaSize) {
        return mem.data() + va;
    }
    if (va >= kComArenaBase && va < kComArenaBase + kComArenaSize) {
        return com_mem.data() + (va - kComArenaBase);
    }
    return nullptr;
}

const u8* RecompEnv::ptr(u32 va) const {
    if (va < kGuestArenaSize) {
        return mem.data() + va;
    }
    if (va >= kComArenaBase && va < kComArenaBase + kComArenaSize) {
        return com_mem.data() + (va - kComArenaBase);
    }
    return nullptr;
}

u8 RecompEnv::read8(u32 va) const {
    const u8* p = ptr(va);
    return p ? *p : 0;
}

u16 RecompEnv::read16(u32 va) const {
    const u8* p = ptr(va);
    if (!p) return 0;
    u16 v = 0;
    std::memcpy(&v, p, 2);
    return v;
}

u32 RecompEnv::read32(u32 va) const {
    const u8* p = ptr(va);
    if (!p) return 0;
    u32 v = 0;
    std::memcpy(&v, p, 4);
    return v;
}

u64 RecompEnv::read64(u32 va) const {
    const u8* p = ptr(va);
    if (!p) return 0;
    u64 v = 0;
    std::memcpy(&v, p, 8);
    return v;
}

float RecompEnv::read_f32(u32 va) const {
    const u8* p = ptr(va);
    if (!p) return 0.0f;
    float v = 0.0f;
    std::memcpy(&v, p, 4);
    return v;
}

double RecompEnv::read_f64(u32 va) const {
    const u8* p = ptr(va);
    if (!p) return 0.0;
    double v = 0.0;
    std::memcpy(&v, p, 8);
    return v;
}

void RecompEnv::write8(u32 va, u8 v) {
    u8* p = ptr(va);
    if (p) *p = v;
}

void RecompEnv::write16(u32 va, u16 v) {
    u8* p = ptr(va);
    if (p) std::memcpy(p, &v, 2);
}

void RecompEnv::write32(u32 va, u32 v) {
    u8* p = ptr(va);
    if (p) std::memcpy(p, &v, 4);
}

void RecompEnv::write64(u32 va, u64 v) {
    u8* p = ptr(va);
    if (p) std::memcpy(p, &v, 8);
}

void RecompEnv::write_f32(u32 va, float v) {
    u8* p = ptr(va);
    if (p) std::memcpy(p, &v, 4);
}

void RecompEnv::write_f64(u32 va, double v) {
    u8* p = ptr(va);
    if (p) std::memcpy(p, &v, 8);
}

std::string RecompEnv::read_cstr(u32 va, size_t max_len) const {
    if (va == 0) return {};
    std::string out;
    for (size_t i = 0; i < max_len; ++i) {
        const u8 c = read8(va + static_cast<u32>(i));
        if (c == 0) break;
        out.push_back(static_cast<char>(c));
    }
    return out;
}

void RecompEnv::write_cstr(u32 va, const std::string& s, u32 max_bytes) {
    if (va == 0 || max_bytes == 0) return;
    const u32 copy_len = static_cast<u32>((std::min)(s.size(), static_cast<size_t>(max_bytes - 1)));
    for (u32 i = 0; i < copy_len; ++i) {
        write8(va + i, static_cast<u8>(s[i]));
    }
    write8(va + copy_len, 0);
}

u32 RecompEnv::guest_alloc(u32 bytes, u32 align) {
    if (bytes == 0) bytes = 4;
    if (align < 4) align = 4;
    const u32 mask = align - 1;
    heap_cursor = (heap_cursor + mask) & ~mask;
    if (heap_cursor + bytes >= kGuestArenaSize) {
        std::fprintf(stderr, "[Recomp] Guest heap exhausted (req=%u / 0x%08X bytes, last_va=0x%08X)\n", bytes, bytes, last_va);
        for (u32 i = 0; i < 16; ++i) {
            const u32 rva = recent_vas[(recent_idx + i) & 15u];
            if (rva >= kThunkBaseVa && (rva - kThunkBaseVa) < thunk_names.size()) {
                std::fprintf(stderr, "  recent[%02u] = 0x%08X (%s)\n", i, rva, thunk_names[rva - kThunkBaseVa].c_str());
            } else {
                std::fprintf(stderr, "  recent[%02u] = 0x%08X\n", i, rva);
            }
        }
        return 0;
    }
    const u32 addr = heap_cursor;
    std::memset(mem.data() + addr, 0, bytes);
    heap_cursor += bytes;
    return addr;
}

u32 RecompEnv::com_alloc(u32 bytes, u32 align) {
    if (bytes == 0) bytes = 4;
    if (align < 4) align = 4;
    const u32 mask = align - 1;
    com_cursor = (com_cursor + mask) & ~mask;
    const u32 off = com_cursor - kComArenaBase;
    if (off + bytes >= kComArenaSize) {
        std::fprintf(stderr, "[Recomp] Guest COM arena exhausted (req=%u bytes)\n", bytes);
        return 0;
    }
    const u32 addr = com_cursor;
    std::memset(com_mem.data() + off, 0, bytes);
    com_cursor += bytes;
    return addr;
}

void RecompEnv::call(u32 va) {
    if (exit_requested) return;
    if (max_calls > 0 && call_count >= max_calls) {
        std::printf("[Recomp] Reached max_calls=%llu at va=0x%08X\n",
                    static_cast<unsigned long long>(max_calls), va);
        exit_requested = true;
        return;
    }
    if (call_depth >= 1024) {
        std::fprintf(stderr, "[Recomp] Call stack depth limit (1024) reached at va=0x%08X\n", va);
        for (u32 i = 0; i < 16; ++i) {
            std::fprintf(stderr, "  recent[%u] = 0x%08X\n", i, recent_vas[(recent_idx + i) & 15u]);
        }
        exit_requested = true;
        exit_code = 1;
        return;
    }
    struct DepthGuard {
        u32& d;
        explicit DepthGuard(u32& v) : d(v) { ++d; }
        ~DepthGuard() { --d; }
    } guard(call_depth);

    recent_vas[recent_idx & 15u] = va;
    ++recent_idx;
    last_va = va;
    ++call_count;

    if (va >= kThunkBaseVa) {
        const u32 idx = va - kThunkBaseVa;
        if (idx < thunks.size() && thunks[idx]) {
            thunks[idx](*this);
            return;
        }
        std::fprintf(stderr, "[Recomp] Unregistered thunk call 0x%08X\n", va);
        const u32 ret_addr = pop32();
        (void)ret_addr;
        eax = 0;
        return;
    }

    if (va >= text_start && va < text_end) {
        if (RecompFn fn = fn_table[va - text_start]) {
            fn(*this);
            return;
        }
        // Handle IAT jump stub if a lifted table points to `FF 25 <iat_va>`
        const u8* p = ptr(va);
        if (p && p[0] == 0xFF && p[1] == 0x25) {
            u32 iat_va = 0;
            std::memcpy(&iat_va, p + 2, 4);
            tail_jmp(read32(iat_va));
            return;
        }
    }

    std::fprintf(stderr, "[Recomp] Missing function target 0x%08X (esp=0x%08X)\n", va, esp);
    for (u32 i = 0; i < 16; ++i) {
        const u32 rva = recent_vas[(recent_idx + i) & 15u];
        if (rva >= kThunkBaseVa && (rva - kThunkBaseVa) < thunk_names.size()) {
            std::fprintf(stderr, "  recent[%02u] = 0x%08X (%s)\n", i, rva, thunk_names[rva - kThunkBaseVa].c_str());
        } else {
            std::fprintf(stderr, "  recent[%02u] = 0x%08X\n", i, rva);
        }
    }
    std::fprintf(stderr, "  ret_addr @ [esp] = 0x%08X\n", read32(esp));
    exit_requested = true;
    exit_code = 1;
}

void RecompEnv::tail_jmp(u32 va) {
    call(va);
}

u32 RecompEnv::invoke_guest_stdcall(u32 va, std::initializer_list<u32> args) {
    // Push right-to-left then sentinel return address
    std::vector<u32> vec(args);
    for (auto it = vec.rbegin(); it != vec.rend(); ++it) {
        push32(*it);
    }
    push32(0xDEAD0001u);
    call(va);
    return eax;
}

u32 RecompEnv::invoke_guest_cdecl(u32 va, std::initializer_list<u32> args) {
    const u32 saved_esp = esp;
    std::vector<u32> vec(args);
    for (auto it = vec.rbegin(); it != vec.rend(); ++it) {
        push32(*it);
    }
    push32(0xDEAD0002u);
    call(va);
    esp = saved_esp;
    return eax;
}

void guest_longjmp(RecompEnv& e) {
    const u32 buf = e.read32(e.esp + 4u);
    u32 val = e.read32(e.esp + 8u);
    if (val == 0) val = 1;
    const u32 saved_esp = e.read32(buf + 0x10u);
    e.ebp = e.read32(buf + 0x00u);
    e.ebx = e.read32(buf + 0x04u);
    e.edi = e.read32(buf + 0x08u);
    e.esi = e.read32(buf + 0x0Cu);
    e.esp = saved_esp + 4u;
    e.write32(kGuestTebVa, e.read32(buf + 0x18u));
    e.eax = val;
    throw GuestLongjmp{ buf, saved_esp, val };
}

} // namespace hotd3::recomp
