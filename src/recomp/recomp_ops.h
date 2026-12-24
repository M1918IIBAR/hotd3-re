// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Inline x86 ALU, string, x87, and MMX/SSE2 helpers used by lifted code.

#pragma once

#include "recomp/recomp_cpu.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace hotd3::recomp {

// ── Condition code predicates ────────────────────────────────────────────────
inline bool cond_o(const RecompEnv& e)   { return e.of; }
inline bool cond_no(const RecompEnv& e)  { return !e.of; }
inline bool cond_b(const RecompEnv& e)   { return e.cf; }
inline bool cond_nb(const RecompEnv& e)  { return !e.cf; }
inline bool cond_z(const RecompEnv& e)   { return e.zf; }
inline bool cond_nz(const RecompEnv& e)  { return !e.zf; }
inline bool cond_be(const RecompEnv& e)  { return e.cf || e.zf; }
inline bool cond_nbe(const RecompEnv& e) { return !e.cf && !e.zf; }
inline bool cond_s(const RecompEnv& e)   { return e.sf; }
inline bool cond_ns(const RecompEnv& e)  { return !e.sf; }
inline bool cond_p(const RecompEnv& e)   { return e.pf; }
inline bool cond_np(const RecompEnv& e)  { return !e.pf; }
inline bool cond_l(const RecompEnv& e)   { return e.sf != e.of; }
inline bool cond_nl(const RecompEnv& e)  { return e.sf == e.of; }
inline bool cond_le(const RecompEnv& e)  { return e.zf || (e.sf != e.of); }
inline bool cond_nle(const RecompEnv& e) { return !e.zf && (e.sf == e.of); }

// ── Shifts & Rotates ─────────────────────────────────────────────────────────
template <typename UInt>
inline UInt op_shl(RecompEnv& e, UInt v, u32 cnt) {
    constexpr int bits = sizeof(UInt) * 8;
    cnt &= 0x1Fu;
    if (cnt == 0) return v;
    const UInt res = static_cast<UInt>(v << cnt);
    if (cnt <= bits) e.cf = ((v >> (bits - cnt)) & 1u) != 0;
    if (cnt == 1) e.of = (((res >> (bits - 1)) & 1u) != (e.cf ? 1u : 0u));
    e.zf = (res == 0);
    e.sf = ((res >> (bits - 1)) & 1u) != 0;
    e.pf = calc_parity8(static_cast<u8>(res));
    return res;
}

template <typename UInt>
inline UInt op_shr(RecompEnv& e, UInt v, u32 cnt) {
    constexpr int bits = sizeof(UInt) * 8;
    cnt &= 0x1Fu;
    if (cnt == 0) return v;
    const UInt res = static_cast<UInt>(v >> cnt);
    if (cnt <= bits) e.cf = ((v >> (cnt - 1)) & 1u) != 0;
    if (cnt == 1) e.of = ((v >> (bits - 1)) & 1u) != 0;
    e.zf = (res == 0);
    e.sf = ((res >> (bits - 1)) & 1u) != 0;
    e.pf = calc_parity8(static_cast<u8>(res));
    return res;
}

template <typename UInt, typename SInt>
inline UInt op_sar(RecompEnv& e, UInt v, u32 cnt) {
    constexpr int bits = sizeof(UInt) * 8;
    cnt &= 0x1Fu;
    if (cnt == 0) return v;
    const SInt sv = static_cast<SInt>(v);
    const UInt res = static_cast<UInt>((cnt >= bits) ? (sv < 0 ? -1 : 0) : (sv >> cnt));
    if (cnt <= bits) e.cf = ((sv >> (cnt - 1)) & 1) != 0;
    else e.cf = (sv < 0);
    if (cnt == 1) e.of = false;
    e.zf = (res == 0);
    e.sf = ((res >> (bits - 1)) & 1u) != 0;
    e.pf = calc_parity8(static_cast<u8>(res));
    return res;
}

template <typename UInt>
inline UInt op_rol(RecompEnv& e, UInt v, u32 cnt) {
    constexpr int bits = sizeof(UInt) * 8;
    cnt &= (bits - 1);
    if (cnt == 0) return v;
    const UInt res = static_cast<UInt>((v << cnt) | (v >> (bits - cnt)));
    e.cf = (res & 1u) != 0;
    if (cnt == 1) e.of = (((res >> (bits - 1)) & 1u) != (e.cf ? 1u : 0u));
    return res;
}

template <typename UInt>
inline UInt op_ror(RecompEnv& e, UInt v, u32 cnt) {
    constexpr int bits = sizeof(UInt) * 8;
    cnt &= (bits - 1);
    if (cnt == 0) return v;
    const UInt res = static_cast<UInt>((v >> cnt) | (v << (bits - cnt)));
    e.cf = ((res >> (bits - 1)) & 1u) != 0;
    if (cnt == 1) e.of = ((((res >> (bits - 1)) ^ (res >> (bits - 2))) & 1u) != 0);
    return res;
}

template <typename UInt>
inline UInt op_rcr(RecompEnv& e, UInt v, u32 cnt) {
    constexpr int bits = sizeof(UInt) * 8;
    cnt %= (bits + 1);
    UInt res = v;
    for (u32 i = 0; i < cnt; ++i) {
        const bool new_cf = (res & 1u) != 0;
        res = static_cast<UInt>((res >> 1) | (e.cf ? (UInt(1) << (bits - 1)) : 0));
        e.cf = new_cf;
    }
    if (cnt == 1) e.of = ((((res >> (bits - 1)) ^ (res >> (bits - 2))) & 1u) != 0);
    return res;
}

inline u32 op_shld32(RecompEnv& e, u32 dst, u32 src, u32 cnt) {
    cnt &= 0x1Fu;
    if (cnt == 0) return dst;
    e.cf = ((dst >> (32 - cnt)) & 1u) != 0;
    const u32 res = (dst << cnt) | (src >> (32 - cnt));
    e.zf = (res == 0);
    e.sf = (res >> 31) != 0;
    e.pf = calc_parity8(static_cast<u8>(res));
    return res;
}

inline u32 op_shrd32(RecompEnv& e, u32 dst, u32 src, u32 cnt) {
    cnt &= 0x1Fu;
    if (cnt == 0) return dst;
    e.cf = ((dst >> (cnt - 1)) & 1u) != 0;
    const u32 res = (dst >> cnt) | (src << (32 - cnt));
    e.zf = (res == 0);
    e.sf = (res >> 31) != 0;
    e.pf = calc_parity8(static_cast<u8>(res));
    return res;
}

// ── String operations ────────────────────────────────────────────────────────
inline void op_movs(RecompEnv& e, u32 width, bool rep) {
    const s32 step = e.df ? -static_cast<s32>(width) : static_cast<s32>(width);
    u32 cnt = rep ? e.ecx : 1u;
    while (cnt--) {
        if (width == 1)      e.write8(e.edi, e.read8(e.esi));
        else if (width == 2) e.write16(e.edi, e.read16(e.esi));
        else                 e.write32(e.edi, e.read32(e.esi));
        e.esi += static_cast<u32>(step);
        e.edi += static_cast<u32>(step);
    }
    if (rep) e.ecx = 0;
}

inline void op_stos(RecompEnv& e, u32 width, bool rep) {
    const s32 step = e.df ? -static_cast<s32>(width) : static_cast<s32>(width);
    u32 cnt = rep ? e.ecx : 1u;
    while (cnt--) {
        if (width == 1)      e.write8(e.edi, static_cast<u8>(e.eax));
        else if (width == 2) e.write16(e.edi, static_cast<u16>(e.eax));
        else                 e.write32(e.edi, e.eax);
        e.edi += static_cast<u32>(step);
    }
    if (rep) e.ecx = 0;
}

inline void op_scasb(RecompEnv& e, bool repz, bool repnz) {
    const s32 step = e.df ? -1 : 1;
    const u8 al = static_cast<u8>(e.eax);
    if (!repz && !repnz) {
        set_flags_sub<u8>(e, al, e.read8(e.edi));
        e.edi += static_cast<u32>(step);
        return;
    }
    while (e.ecx != 0) {
        const u8 b = e.read8(e.edi);
        set_flags_sub<u8>(e, al, b);
        e.edi += static_cast<u32>(step);
        e.ecx--;
        if (repz && !e.zf) break;
        if (repnz && e.zf) break;
    }
}

inline void op_cmps(RecompEnv& e, u32 width, bool repz, bool repnz) {
    const s32 step = e.df ? -static_cast<s32>(width) : static_cast<s32>(width);
    const bool has_rep = repz || repnz;
    if (!has_rep) {
        if (width == 1) set_flags_sub<u8>(e, e.read8(e.esi), e.read8(e.edi));
        else if (width == 2) set_flags_sub<u16>(e, e.read16(e.esi), e.read16(e.edi));
        else set_flags_sub<u32>(e, e.read32(e.esi), e.read32(e.edi));
        e.esi += static_cast<u32>(step);
        e.edi += static_cast<u32>(step);
        return;
    }
    while (e.ecx != 0) {
        if (width == 1) set_flags_sub<u8>(e, e.read8(e.esi), e.read8(e.edi));
        else if (width == 2) set_flags_sub<u16>(e, e.read16(e.esi), e.read16(e.edi));
        else set_flags_sub<u32>(e, e.read32(e.esi), e.read32(e.edi));
        e.esi += static_cast<u32>(step);
        e.edi += static_cast<u32>(step);
        e.ecx--;
        if (repz && !e.zf) break;
        if (repnz && e.zf) break;
    }
}

// ── MMX helpers ──────────────────────────────────────────────────────────────
inline void mmx_paddw(MmxReg& d, const MmxReg& s) {
    for (int i = 0; i < 4; ++i) d.w[i] = static_cast<u16>(d.w[i] + s.w[i]);
}
inline void mmx_paddusw(MmxReg& d, const MmxReg& s) {
    for (int i = 0; i < 4; ++i) {
        const u32 sum = static_cast<u32>(d.w[i]) + static_cast<u32>(s.w[i]);
        d.w[i] = static_cast<u16>(sum > 0xFFFFu ? 0xFFFFu : sum);
    }
}
inline void mmx_paddd(MmxReg& d, const MmxReg& s) {
    for (int i = 0; i < 2; ++i) d.d[i] += s.d[i];
}
inline void mmx_psubw(MmxReg& d, const MmxReg& s) {
    for (int i = 0; i < 4; ++i) d.w[i] = static_cast<u16>(d.w[i] - s.w[i]);
}
inline void mmx_psubd(MmxReg& d, const MmxReg& s) {
    for (int i = 0; i < 2; ++i) d.d[i] -= s.d[i];
}
inline void mmx_psubsw(MmxReg& d, const MmxReg& s) {
    for (int i = 0; i < 4; ++i) {
        const s32 v = static_cast<s32>(d.sw[i]) - static_cast<s32>(s.sw[i]);
        d.sw[i] = static_cast<s16>(std::clamp(v, -32768, 32767));
    }
}
inline void mmx_pmullw(MmxReg& d, const MmxReg& s) {
    for (int i = 0; i < 4; ++i) d.w[i] = static_cast<u16>(d.sw[i] * s.sw[i]);
}
inline void mmx_pmaddwd(MmxReg& d, const MmxReg& s) {
    const s32 r0 = static_cast<s32>(d.sw[0]) * s.sw[0] + static_cast<s32>(d.sw[1]) * s.sw[1];
    const s32 r1 = static_cast<s32>(d.sw[2]) * s.sw[2] + static_cast<s32>(d.sw[3]) * s.sw[3];
    d.sd[0] = r0;
    d.sd[1] = r1;
}
inline void mmx_packuswb(MmxReg& d, const MmxReg& s) {
    MmxReg r{};
    for (int i = 0; i < 4; ++i) r.b[i]     = static_cast<u8>(std::clamp<s32>(d.sw[i], 0, 255));
    for (int i = 0; i < 4; ++i) r.b[4 + i] = static_cast<u8>(std::clamp<s32>(s.sw[i], 0, 255));
    d = r;
}
inline void mmx_packssdw(MmxReg& d, const MmxReg& s) {
    MmxReg r{};
    for (int i = 0; i < 2; ++i) r.sw[i]     = static_cast<s16>(std::clamp<s32>(d.sd[i], -32768, 32767));
    for (int i = 0; i < 2; ++i) r.sw[2 + i] = static_cast<s16>(std::clamp<s32>(s.sd[i], -32768, 32767));
    d = r;
}
inline void mmx_punpcklbw(MmxReg& d, const MmxReg& s) {
    MmxReg r{};
    for (int i = 0; i < 4; ++i) { r.b[i * 2] = d.b[i]; r.b[i * 2 + 1] = s.b[i]; }
    d = r;
}
inline void mmx_punpckhbw(MmxReg& d, const MmxReg& s) {
    MmxReg r{};
    for (int i = 0; i < 4; ++i) { r.b[i * 2] = d.b[4 + i]; r.b[i * 2 + 1] = s.b[4 + i]; }
    d = r;
}
inline void mmx_punpcklwd(MmxReg& d, const MmxReg& s) {
    MmxReg r{};
    for (int i = 0; i < 2; ++i) { r.w[i * 2] = d.w[i]; r.w[i * 2 + 1] = s.w[i]; }
    d = r;
}
inline void mmx_punpckhwd(MmxReg& d, const MmxReg& s) {
    MmxReg r{};
    for (int i = 0; i < 2; ++i) { r.w[i * 2] = d.w[2 + i]; r.w[i * 2 + 1] = s.w[2 + i]; }
    d = r;
}
inline void mmx_punpckldq(MmxReg& d, const MmxReg& s) {
    d.d[1] = s.d[0];
}
inline void mmx_punpckhdq(MmxReg& d, const MmxReg& s) {
    d.d[0] = d.d[1];
    d.d[1] = s.d[1];
}
inline void mmx_psrlw(MmxReg& d, u32 cnt) {
    for (int i = 0; i < 4; ++i) d.w[i] = (cnt < 16) ? static_cast<u16>(d.w[i] >> cnt) : 0;
}
inline void mmx_psraw(MmxReg& d, u32 cnt) {
    const u32 c = (cnt < 16) ? cnt : 15;
    for (int i = 0; i < 4; ++i) d.sw[i] = static_cast<s16>(d.sw[i] >> c);
}
inline void mmx_psllw(MmxReg& d, u32 cnt) {
    for (int i = 0; i < 4; ++i) d.w[i] = (cnt < 16) ? static_cast<u16>(d.w[i] << cnt) : 0;
}
inline void mmx_psrad(MmxReg& d, u32 cnt) {
    const u32 c = (cnt < 32) ? cnt : 31;
    for (int i = 0; i < 2; ++i) d.sd[i] = d.sd[i] >> c;
}
inline void mmx_pslld(MmxReg& d, u32 cnt) {
    for (int i = 0; i < 2; ++i) d.d[i] = (cnt < 32) ? (d.d[i] << cnt) : 0;
}
inline void mmx_pavgb(MmxReg& d, const MmxReg& s) {
    for (int i = 0; i < 8; ++i) d.b[i] = static_cast<u8>((static_cast<u32>(d.b[i]) + s.b[i] + 1) >> 1);
}
inline void mmx_pavgw(MmxReg& d, const MmxReg& s) {
    for (int i = 0; i < 4; ++i) d.w[i] = static_cast<u16>((static_cast<u32>(d.w[i]) + s.w[i] + 1) >> 1);
}
inline void mmx_pmaxsw(MmxReg& d, const MmxReg& s) {
    for (int i = 0; i < 4; ++i) d.sw[i] = (std::max)(d.sw[i], s.sw[i]);
}
inline u32 mmx_pmovmskb(const MmxReg& s) {
    u32 mask = 0;
    for (int i = 0; i < 8; ++i) if (s.b[i] & 0x80u) mask |= (1u << i);
    return mask;
}

} // namespace hotd3::recomp
