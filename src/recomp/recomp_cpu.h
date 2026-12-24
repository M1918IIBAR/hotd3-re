// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Guest 32-bit x86 execution environment & deterministic memory arena.

#pragma once

#include "core/types.h"
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace hotd3::recomp {

struct RecompEnv;
using RecompFn = void (*)(RecompEnv&);
using ThunkFn  = void (*)(RecompEnv&);

struct GuestLongjmp {
    u32 jmp_buf_va = 0;
    u32 saved_esp  = 0;
    u32 val        = 1;
};

void guest_longjmp(RecompEnv& env);

union MmxReg {
    u64 q;
    u32 d[2];
    u16 w[4];
    s16 sw[4];
    s32 sd[2];
    u8  b[8];
    s8  sb[8];
};

union XmmReg {
    u64    q[2];
    u32    d[4];
    s32    sd[4];
    u16    w[8];
    s16    sw[8];
    u8     b[16];
    float  f[4];
    double df[2];
};

// Base guest arena covers 0x00000000 .. 0x08000000 (128 MB) contiguously.
// Addresses >= 0x7E000000 belong to synthetic COM objects/vtables and import thunks.
static constexpr u32 kGuestArenaSize   = 0x08000000u; // 128 MB
static constexpr u32 kGuestStackBase   = 0x01000000u;
static constexpr u32 kGuestStackTop    = 0x01200000u; // 2 MB stack
static constexpr u32 kGuestHeapBase    = 0x02000000u;
static constexpr u32 kGuestTebVa       = 0x003F0000u;
static constexpr u32 kComArenaBase     = 0x7E000000u;
static constexpr u32 kComArenaSize     = 0x00800000u; // 8 MB COM objects & vtables
static constexpr u32 kThunkBaseVa      = 0x7F000000u; // Synthetic IAT/COM call targets

struct RecompEnv {
    // General-purpose 32-bit registers
    u32 eax = 0, ecx = 0, edx = 0, ebx = 0;
    u32 esp = 0, ebp = 0, esi = 0, edi = 0;

    // EFLAGS booleans for fast inline branches
    bool cf = false;
    bool pf = false;
    bool af = false;
    bool zf = false;
    bool sf = false;
    bool of = false;
    bool df = false;

    // x87 FPU stack
    double st[8]{};
    int    fpu_top = 0;
    u16    fpu_cw  = 0x027F; // Standard MSVC7 default 53-bit round-nearest
    u16    fpu_sw  = 0;
    u16    fpu_tw  = 0xFFFF;

    // MMX / SSE registers & MXCSR
    MmxReg mm[8]{};
    XmmReg xmm[8]{};
    u32    mxcsr = 0x1F80;

    // Guest memory arenas
    std::vector<u8> mem;      // [0x00000000 .. 0x08000000)
    std::vector<u8> com_mem;  // [0x7E000000 .. 0x7E800000)
    u32 heap_cursor = kGuestHeapBase;
    u32 com_cursor  = kComArenaBase;

    // Code & thunk dispatch
    u32 text_start = 0;
    u32 text_end   = 0;
    std::vector<RecompFn> fn_table; // O(1) lookup for [text_start .. text_end)
    std::vector<ThunkFn>  thunks;   // thunks[va - kThunkBaseVa]
    std::vector<std::string> thunk_names;

    // Execution control
    bool exit_requested = false;
    u32  exit_code      = 0;
    u64  call_count     = 0;
    u64  max_calls      = 0;
    u32  call_depth     = 0;
    u32  last_va        = 0;
    std::array<u32, 16> recent_vas{};
    u32  recent_idx     = 0;
    void* host_state    = nullptr; // Opaque Win32/D3D8 shim context

    void init_arenas();
    void register_text_range(u32 start_va, u32 end_va);
    void register_function(u32 va, RecompFn fn);
    u32  register_thunk(const std::string& name, ThunkFn fn);

    // Guest memory accessors
    u8* ptr(u32 va);
    const u8* ptr(u32 va) const;

    u8  read8(u32 va) const;
    u16 read16(u32 va) const;
    u32 read32(u32 va) const;
    u64 read64(u32 va) const;
    float  read_f32(u32 va) const;
    double read_f64(u32 va) const;

    void write8(u32 va, u8 v);
    void write16(u32 va, u16 v);
    void write32(u32 va, u32 v);
    void write64(u32 va, u64 v);
    void write_f32(u32 va, float v);
    void write_f64(u32 va, double v);

    std::string read_cstr(u32 va, size_t max_len = 4096) const;
    void write_cstr(u32 va, const std::string& s, u32 max_bytes);

    void push32(u32 v) {
        esp -= 4;
        write32(esp, v);
    }
    u32 pop32() {
        const u32 v = read32(esp);
        esp += 4;
        return v;
    }

    // Sub-register accessors
    u16& reg16(u32& r) { return *reinterpret_cast<u16*>(&r); }
    u8&  reg8_lo(u32& r) { return *reinterpret_cast<u8*>(&r); }
    u8&  reg8_hi(u32& r) { return *(reinterpret_cast<u8*>(&r) + 1); }

    // Dispatch call to VA (either lifted guest function or synthetic Win32/COM thunk)
    void call(u32 va);
    void tail_jmp(u32 va);

    // Invoke guest callback from host shim (e.g. WNDPROC / timer / thread proc)
    u32 invoke_guest_stdcall(u32 va, std::initializer_list<u32> args);
    u32 invoke_guest_cdecl(u32 va, std::initializer_list<u32> args);

    // Allocators
    u32 guest_alloc(u32 bytes, u32 align = 16);
    u32 com_alloc(u32 bytes, u32 align = 16);

    // x87 FPU stack helpers
    double& fpu_st(int idx) { return st[(fpu_top + idx) & 7]; }
    double  fpu_st(int idx) const { return st[(fpu_top + idx) & 7]; }
    void fpu_push(double v) {
        fpu_top = (fpu_top - 1) & 7;
        st[fpu_top] = v;
    }
    double fpu_pop() {
        const double v = st[fpu_top];
        fpu_top = (fpu_top + 1) & 7;
        return v;
    }
    void fpu_cmp(double a, double b) {
        fpu_sw &= ~0x4500u; // Clear C0(8), C2(10), C3(14)
        if (std::isnan(a) || std::isnan(b)) {
            fpu_sw |= 0x4500u;
        } else if (a < b) {
            fpu_sw |= 0x0100u; // C0 = 1
        } else if (a == b) {
            fpu_sw |= 0x4000u; // C3 = 1
        }
    }
    s64 fpu_round_to_int(double v) const {
        const u16 rc = (fpu_cw >> 10) & 3;
        switch (rc) {
            case 0: return static_cast<s64>(std::nearbyint(v));
            case 1: return static_cast<s64>(std::floor(v));
            case 2: return static_cast<s64>(std::ceil(v));
            case 3:
            default: return static_cast<s64>(std::trunc(v));
        }
    }
    u16 pack_eflags() const {
        return static_cast<u16>(
            (cf ? 0x001u : 0u) |
            0x002u |
            (pf ? 0x004u : 0u) |
            (af ? 0x010u : 0u) |
            (zf ? 0x040u : 0u) |
            (sf ? 0x080u : 0u) |
            (df ? 0x400u : 0u) |
            (of ? 0x800u : 0u));
    }
    void unpack_eflags(u32 f) {
        cf = (f & 0x001u) != 0;
        pf = (f & 0x004u) != 0;
        af = (f & 0x010u) != 0;
        zf = (f & 0x040u) != 0;
        sf = (f & 0x080u) != 0;
        df = (f & 0x400u) != 0;
        of = (f & 0x800u) != 0;
    }
    void load_sahf(u8 ah) {
        cf = (ah & 0x01u) != 0;
        pf = (ah & 0x04u) != 0;
        af = (ah & 0x10u) != 0;
        zf = (ah & 0x40u) != 0;
        sf = (ah & 0x80u) != 0;
    }
    u8 store_lahf() const {
        return static_cast<u8>(
            (cf ? 0x01u : 0u) | 0x02u |
            (pf ? 0x04u : 0u) |
            (af ? 0x10u : 0u) |
            (zf ? 0x40u : 0u) |
            (sf ? 0x80u : 0u));
    }
};

struct RecompCallGuard {
    RecompEnv& env;
    bool ok = false;
    inline RecompCallGuard(RecompEnv& e, u32 va) : env(e) {
        if (env.exit_requested) return;
        if (env.max_calls > 0 && env.call_count >= env.max_calls) {
            env.exit_requested = true;
            env.last_va = va;
            return;
        }
        if (env.call_depth >= 1024) {
            env.exit_requested = true;
            env.exit_code = 1;
            env.last_va = va;
            return;
        }
        ++env.call_depth;
        ++env.call_count;
        env.recent_vas[env.recent_idx & 15u] = va;
        ++env.recent_idx;
        env.last_va = va;
        ok = true;
    }
    inline ~RecompCallGuard() {
        if (ok) --env.call_depth;
    }
};

// ── Compact x86 flag computation helpers ──────────────────────────────────────

inline bool calc_parity8(u8 v) {
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return (v & 1u) == 0;
}

template <typename UInt>
inline void set_flags_logic(RecompEnv& env, UInt res) {
    constexpr int bits = sizeof(UInt) * 8;
    env.cf = false;
    env.of = false;
    env.af = false;
    env.zf = (res == 0);
    env.sf = ((res >> (bits - 1)) & 1u) != 0;
    env.pf = calc_parity8(static_cast<u8>(res));
}

template <typename UInt>
inline UInt set_flags_add(RecompEnv& env, UInt a, UInt b, u32 carry_in = 0) {
    constexpr int bits = sizeof(UInt) * 8;
    const u64 sum = static_cast<u64>(a) + static_cast<u64>(b) + carry_in;
    const UInt res = static_cast<UInt>(sum);
    env.cf = (sum >> bits) != 0;
    env.zf = (res == 0);
    env.sf = ((res >> (bits - 1)) & 1u) != 0;
    env.of = (((a ^ res) & (b ^ res)) >> (bits - 1)) != 0;
    env.af = ((a ^ b ^ res) & 0x10u) != 0;
    env.pf = calc_parity8(static_cast<u8>(res));
    return res;
}

template <typename UInt>
inline UInt set_flags_sub(RecompEnv& env, UInt a, UInt b, u32 borrow_in = 0) {
    constexpr int bits = sizeof(UInt) * 8;
    const u64 diff = static_cast<u64>(a) - static_cast<u64>(b) - borrow_in;
    const UInt res = static_cast<UInt>(diff);
    env.cf = (static_cast<u64>(a) < static_cast<u64>(b) + borrow_in);
    env.zf = (res == 0);
    env.sf = ((res >> (bits - 1)) & 1u) != 0;
    env.of = (((a ^ b) & (a ^ res)) >> (bits - 1)) != 0;
    env.af = ((a ^ b ^ res) & 0x10u) != 0;
    env.pf = calc_parity8(static_cast<u8>(res));
    return res;
}

template <typename UInt>
inline UInt set_flags_inc(RecompEnv& env, UInt a) {
    constexpr int bits = sizeof(UInt) * 8;
    const UInt res = static_cast<UInt>(a + 1);
    env.zf = (res == 0);
    env.sf = ((res >> (bits - 1)) & 1u) != 0;
    env.of = (a == static_cast<UInt>((UInt(1) << (bits - 1)) - 1));
    env.af = ((a ^ 1u ^ res) & 0x10u) != 0;
    env.pf = calc_parity8(static_cast<u8>(res));
    return res;
}

template <typename UInt>
inline UInt set_flags_dec(RecompEnv& env, UInt a) {
    constexpr int bits = sizeof(UInt) * 8;
    const UInt res = static_cast<UInt>(a - 1);
    env.zf = (res == 0);
    env.sf = ((res >> (bits - 1)) & 1u) != 0;
    env.of = (a == static_cast<UInt>(UInt(1) << (bits - 1)));
    env.af = ((a ^ 1u ^ res) & 0x10u) != 0;
    env.pf = calc_parity8(static_cast<u8>(res));
    return res;
}

} // namespace hotd3::recomp
