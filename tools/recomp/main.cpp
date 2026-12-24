// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// hod3-recomp: Static PE control-flow analyzer & x86-to-C++20 lifter for hod3pc.exe

#include <Zydis/Zydis.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

namespace {

using u8  = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using s32 = int32_t;

struct PeSection {
    std::string name;
    u32 virtual_addr = 0;
    u32 virtual_size = 0;
    u32 raw_offset   = 0;
    u32 raw_size     = 0;
    u32 characteristics = 0;
};

struct PeImage {
    u32 image_base = 0;
    u32 entry_va   = 0;
    std::vector<u8> file_bytes;
    std::vector<PeSection> sections;
    PeSection text_sec;

    const u8* va_ptr(u32 va, size_t min_bytes = 1) const {
        for (const auto& s : sections) {
            if (va >= s.virtual_addr && va < s.virtual_addr + s.raw_size) {
                const u32 off = (va - s.virtual_addr) + s.raw_offset;
                if (off + min_bytes <= file_bytes.size()) {
                    return file_bytes.data() + off;
                }
            }
        }
        return nullptr;
    }

    bool read_u32(u32 va, u32& out) const {
        const u8* p = va_ptr(va, 4);
        if (!p) return false;
        std::memcpy(&out, p, 4);
        return true;
    }

    bool is_in_text(u32 va) const {
        return va >= text_sec.virtual_addr &&
               va < text_sec.virtual_addr + text_sec.raw_size;
    }
};

bool load_pe32(const fs::path& path, PeImage& out) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return false;
    const size_t sz = static_cast<size_t>(ifs.tellg());
    ifs.seekg(0, std::ios::beg);
    out.file_bytes.resize(sz);
    ifs.read(reinterpret_cast<char*>(out.file_bytes.data()), static_cast<std::streamsize>(sz));
    if (sz < 0x100 || out.file_bytes[0] != 'M' || out.file_bytes[1] != 'Z') return false;

    u32 pe_off = 0;
    std::memcpy(&pe_off, out.file_bytes.data() + 0x3C, 4);
    if (pe_off + 24 > sz || std::memcmp(out.file_bytes.data() + pe_off, "PE\0\0", 4) != 0) return false;

    u16 machine = 0, num_sec = 0, opt_size = 0;
    std::memcpy(&machine, out.file_bytes.data() + pe_off + 4, 2);
    std::memcpy(&num_sec, out.file_bytes.data() + pe_off + 6, 2);
    std::memcpy(&opt_size, out.file_bytes.data() + pe_off + 20, 2);
    if (machine != 0x014C) return false;

    const u32 opt_off = pe_off + 24;
    u32 entry_rva = 0;
    std::memcpy(&entry_rva, out.file_bytes.data() + opt_off + 16, 4);
    std::memcpy(&out.image_base, out.file_bytes.data() + opt_off + 28, 4);
    out.entry_va = out.image_base + entry_rva;

    const u32 sec_off = opt_off + opt_size;
    for (u16 i = 0; i < num_sec; ++i) {
        const u8* sh = out.file_bytes.data() + sec_off + i * 40;
        PeSection s;
        char nb[9] = {};
        std::memcpy(nb, sh, 8);
        s.name = nb;
        std::memcpy(&s.virtual_size, sh + 8, 4);
        u32 rva = 0;
        std::memcpy(&rva, sh + 12, 4);
        s.virtual_addr = out.image_base + rva;
        std::memcpy(&s.raw_size, sh + 16, 4);
        std::memcpy(&s.raw_offset, sh + 20, 4);
        std::memcpy(&s.characteristics, sh + 36, 4);
        if (s.name == ".text") out.text_sec = s;
        out.sections.push_back(std::move(s));
    }
    return out.text_sec.raw_size > 0;
}

bool looks_like_prologue(const PeImage& pe, u32 va) {
    const u8* p = pe.va_ptr(va, 4);
    if (!p) return false;
    if (p[0] == 0x55 && p[1] == 0x8B && p[2] == 0xEC) return true;
    if (p[0] == 0x83 && p[1] == 0xEC) return true;
    if (p[0] == 0x81 && p[1] == 0xEC) return true;
    if (p[0] == 0x53 || p[0] == 0x56 || p[0] == 0x57) return true;
    if (p[0] == 0xA1 || p[0] == 0xB8 || p[0] == 0x33 || p[0] == 0xC3) return true;
    return false;
}

// ── Register / Operand stringification ───────────────────────────────────────

std::string gpr32_name(ZydisRegister reg) {
    switch (reg) {
        case ZYDIS_REGISTER_EAX: case ZYDIS_REGISTER_AX: case ZYDIS_REGISTER_AL: case ZYDIS_REGISTER_AH: return "e.eax";
        case ZYDIS_REGISTER_ECX: case ZYDIS_REGISTER_CX: case ZYDIS_REGISTER_CL: case ZYDIS_REGISTER_CH: return "e.ecx";
        case ZYDIS_REGISTER_EDX: case ZYDIS_REGISTER_DX: case ZYDIS_REGISTER_DL: case ZYDIS_REGISTER_DH: return "e.edx";
        case ZYDIS_REGISTER_EBX: case ZYDIS_REGISTER_BX: case ZYDIS_REGISTER_BL: case ZYDIS_REGISTER_BH: return "e.ebx";
        case ZYDIS_REGISTER_ESP: case ZYDIS_REGISTER_SP: return "e.esp";
        case ZYDIS_REGISTER_EBP: case ZYDIS_REGISTER_BP: return "e.ebp";
        case ZYDIS_REGISTER_ESI: case ZYDIS_REGISTER_SI: return "e.esi";
        case ZYDIS_REGISTER_EDI: case ZYDIS_REGISTER_DI: return "e.edi";
        default: return "0u";
    }
}

bool is_hi8(ZydisRegister reg) {
    return reg == ZYDIS_REGISTER_AH || reg == ZYDIS_REGISTER_CH ||
           reg == ZYDIS_REGISTER_DH || reg == ZYDIS_REGISTER_BH;
}

int fpu_reg_idx(ZydisRegister reg) {
    if (reg >= ZYDIS_REGISTER_ST0 && reg <= ZYDIS_REGISTER_ST7) {
        return static_cast<int>(reg - ZYDIS_REGISTER_ST0);
    }
    return 0;
}

int mmx_reg_idx(ZydisRegister reg) {
    if (reg >= ZYDIS_REGISTER_MM0 && reg <= ZYDIS_REGISTER_MM7) {
        return static_cast<int>(reg - ZYDIS_REGISTER_MM0);
    }
    return 0;
}

int xmm_reg_idx(ZydisRegister reg) {
    if (reg >= ZYDIS_REGISTER_XMM0 && reg <= ZYDIS_REGISTER_XMM7) {
        return static_cast<int>(reg - ZYDIS_REGISTER_XMM0);
    }
    return 0;
}

std::string hex32(u32 v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08Xu", v);
    return buf;
}

std::string ea_expr(const ZydisDecodedOperand& op) {
    std::string expr;
    auto add_term = [&](const std::string& term) {
        if (!expr.empty()) expr += " + ";
        expr += term;
    };
    if (op.mem.segment == ZYDIS_REGISTER_FS) {
        add_term("kGuestTebVa");
    }
    if (op.mem.base != ZYDIS_REGISTER_NONE) {
        add_term(gpr32_name(op.mem.base));
    }
    if (op.mem.index != ZYDIS_REGISTER_NONE) {
        std::string idx = gpr32_name(op.mem.index);
        if (op.mem.scale > 1) idx = "(" + idx + " * " + std::to_string(op.mem.scale) + "u)";
        add_term(idx);
    }
    if (op.mem.disp.has_displacement && op.mem.disp.value != 0) {
        add_term(hex32(static_cast<u32>(op.mem.disp.value)));
    }
    if (expr.empty()) return "0u";
    return "(" + expr + ")";
}

u32 imm_val(const ZydisDecodedOperand& op, int width_bits) {
    if (width_bits == 8) return static_cast<u32>(static_cast<u8>(op.imm.value.u));
    if (width_bits == 16) return static_cast<u32>(static_cast<u16>(op.imm.value.u));
    if (op.imm.is_signed) return static_cast<u32>(static_cast<s32>(op.imm.value.s));
    return static_cast<u32>(op.imm.value.u);
}

std::string read_op(const ZydisDecodedOperand& op, int width_bits, const std::string& ea_var = "") {
    if (op.type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
        return hex32(imm_val(op, width_bits));
    }
    if (op.type == ZYDIS_OPERAND_TYPE_REGISTER) {
        const std::string r = gpr32_name(op.reg.value);
        if (width_bits == 32) return r;
        if (width_bits == 16) return "static_cast<u16>(" + r + ")";
        if (is_hi8(op.reg.value)) return "static_cast<u8>(" + r + " >> 8)";
        return "static_cast<u8>(" + r + ")";
    }
    if (op.type == ZYDIS_OPERAND_TYPE_MEMORY) {
        const std::string ea = ea_var.empty() ? ea_expr(op) : ea_var;
        if (width_bits == 8)  return "e.read8(" + ea + ")";
        if (width_bits == 16) return "e.read16(" + ea + ")";
        if (width_bits == 64) return "e.read64(" + ea + ")";
        return "e.read32(" + ea + ")";
    }
    return "0u";
}

std::string write_op(const ZydisDecodedOperand& op, int width_bits, const std::string& val_expr, const std::string& ea_var = "") {
    if (op.type == ZYDIS_OPERAND_TYPE_REGISTER) {
        const std::string r = gpr32_name(op.reg.value);
        if (r == "0u") return "(void)(" + val_expr + ");";
        if (width_bits == 32) return r + " = (" + val_expr + ");";
        if (width_bits == 16) return "e.reg16(" + r + ") = static_cast<u16>(" + val_expr + ");";
        if (is_hi8(op.reg.value)) return "e.reg8_hi(" + r + ") = static_cast<u8>(" + val_expr + ");";
        return "e.reg8_lo(" + r + ") = static_cast<u8>(" + val_expr + ");";
    }
    if (op.type == ZYDIS_OPERAND_TYPE_MEMORY) {
        const std::string ea = ea_var.empty() ? ea_expr(op) : ea_var;
        if (width_bits == 8)  return "e.write8(" + ea + ", static_cast<u8>(" + val_expr + "));";
        if (width_bits == 16) return "e.write16(" + ea + ", static_cast<u16>(" + val_expr + "));";
        if (width_bits == 64) return "e.write64(" + ea + ", static_cast<u64>(" + val_expr + "));";
        return "e.write32(" + ea + ", static_cast<u32>(" + val_expr + "));";
    }
    return ";";
}

std::string cond_fn(ZydisMnemonic m) {
    switch (m) {
        case ZYDIS_MNEMONIC_JO:     case ZYDIS_MNEMONIC_SETO:     return "cond_o";
        case ZYDIS_MNEMONIC_JNO:    case ZYDIS_MNEMONIC_SETNO:    return "cond_no";
        case ZYDIS_MNEMONIC_JB:     case ZYDIS_MNEMONIC_SETB:     return "cond_b";
        case ZYDIS_MNEMONIC_JNB:    case ZYDIS_MNEMONIC_SETNB:    return "cond_nb";
        case ZYDIS_MNEMONIC_JZ:     case ZYDIS_MNEMONIC_SETZ:     return "cond_z";
        case ZYDIS_MNEMONIC_JNZ:    case ZYDIS_MNEMONIC_SETNZ:    return "cond_nz";
        case ZYDIS_MNEMONIC_JBE:    case ZYDIS_MNEMONIC_SETBE:    return "cond_be";
        case ZYDIS_MNEMONIC_JNBE:   case ZYDIS_MNEMONIC_SETNBE:   return "cond_nbe";
        case ZYDIS_MNEMONIC_JS:     case ZYDIS_MNEMONIC_SETS:     return "cond_s";
        case ZYDIS_MNEMONIC_JNS:    case ZYDIS_MNEMONIC_SETNS:    return "cond_ns";
        case ZYDIS_MNEMONIC_JP:     case ZYDIS_MNEMONIC_SETP:     return "cond_p";
        case ZYDIS_MNEMONIC_JNP:    case ZYDIS_MNEMONIC_SETNP:    return "cond_np";
        case ZYDIS_MNEMONIC_JL:     case ZYDIS_MNEMONIC_SETL:     return "cond_l";
        case ZYDIS_MNEMONIC_JNL:    case ZYDIS_MNEMONIC_SETNL:    return "cond_nl";
        case ZYDIS_MNEMONIC_JLE:    case ZYDIS_MNEMONIC_SETLE:    return "cond_le";
        case ZYDIS_MNEMONIC_JNLE:   case ZYDIS_MNEMONIC_SETNLE:   return "cond_nle";
        default: return "cond_z";
    }
}

std::string uint_type(int bits) {
    if (bits == 8) return "u8";
    if (bits == 16) return "u16";
    return "u32";
}

std::string sint_type(int bits) {
    if (bits == 8) return "s8";
    if (bits == 16) return "s16";
    return "s32";
}

std::string read_fpu_src(const ZydisDecodedOperand& op) {
    if (op.type == ZYDIS_OPERAND_TYPE_REGISTER) {
        return "e.fpu_st(" + std::to_string(fpu_reg_idx(op.reg.value)) + ")";
    }
    const std::string ea = ea_expr(op);
    if (op.size == 64) return "e.read_f64(" + ea + ")";
    return "static_cast<double>(e.read_f32(" + ea + "))";
}

std::string read_fint_src(const ZydisDecodedOperand& op) {
    const std::string ea = ea_expr(op);
    if (op.size == 16) return "static_cast<double>(static_cast<s16>(e.read16(" + ea + ")))";
    if (op.size == 64) return "static_cast<double>(static_cast<s64>(e.read64(" + ea + ")))";
    return "static_cast<double>(static_cast<s32>(e.read32(" + ea + ")))";
}

std::string read_mmx(const ZydisDecodedOperand& op) {
    if (op.type == ZYDIS_OPERAND_TYPE_REGISTER) {
        return "e.mm[" + std::to_string(mmx_reg_idx(op.reg.value)) + "]";
    }
    return "MmxReg{ e.read64(" + ea_expr(op) + ") }";
}

std::string read_xmm(const ZydisDecodedOperand& op) {
    if (op.type == ZYDIS_OPERAND_TYPE_REGISTER) {
        return "e.xmm[" + std::to_string(xmm_reg_idx(op.reg.value)) + "]";
    }
    const std::string ea = ea_expr(op);
    if (op.size == 32) {
        return "XmmReg{ { static_cast<u64>(e.read32(" + ea + ")), 0ull } }";
    }
    if (op.size == 64) {
        return "XmmReg{ { e.read64(" + ea + "), 0ull } }";
    }
    return "XmmReg{ { e.read64(" + ea + "), e.read64(" + ea + " + 8u) } }";
}

struct RecoveredInsn {
    u32 va = 0;
    ZydisDecodedInstruction insn{};
    ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT]{};
    std::vector<u32> switch_targets;
};

struct RecoveredFunc {
    u32 entry_va = 0;
    std::map<u32, RecoveredInsn> insns; // sorted by VA
    std::unordered_set<u32> local_labels;
};

RecoveredFunc trace_function(
    const PeImage& pe,
    ZydisDecoder& decoder,
    u32 entry_va,
    const std::unordered_set<u32>& all_func_entries) {
    RecoveredFunc fn;
    fn.entry_va = entry_va;

    const u32 text_end = pe.text_sec.virtual_addr + pe.text_sec.raw_size;
    std::queue<u32> q;
    q.push(entry_va);

    auto queue_local = [&](u32 target) {
        if (!pe.is_in_text(target)) return;
        if (target != entry_va && all_func_entries.count(target)) return; // tail call to other fn
        fn.local_labels.insert(target);
        if (fn.insns.find(target) == fn.insns.end()) q.push(target);
    };

    while (!q.empty()) {
        u32 va = q.front();
        q.pop();

        while (pe.is_in_text(va)) {
            if (fn.insns.find(va) != fn.insns.end()) break;
            const u32 rem = text_end - va;
            const u8* p = pe.va_ptr(va, 1);
            if (!p) break;

            RecoveredInsn ri;
            ri.va = va;
            if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, p, rem, &ri.insn, ri.ops))) {
                break;
            }

            const u32 next_va = va + ri.insn.length;
            const auto mn = ri.insn.mnemonic;

            if (mn == ZYDIS_MNEMONIC_RET || mn == ZYDIS_MNEMONIC_INT3) {
                fn.insns[va] = ri;
                break;
            }

            if (mn == ZYDIS_MNEMONIC_JMP) {
                if (ri.ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    ZyanU64 t64 = 0;
                    ZydisCalcAbsoluteAddress(&ri.insn, &ri.ops[0], va, &t64);
                    queue_local(static_cast<u32>(t64));
                } else if (ri.ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY &&
                           ri.ops[0].mem.scale == 4 && ri.ops[0].mem.disp.has_displacement) {
                    const u32 tbl_va = static_cast<u32>(ri.ops[0].mem.disp.value);
                    for (u32 idx = 0; idx < 256; ++idx) {
                        u32 jt = 0;
                        if (!pe.read_u32(tbl_va + idx * 4, jt) || !pe.is_in_text(jt)) break;
                        ri.switch_targets.push_back(jt);
                        queue_local(jt);
                    }
                }
                fn.insns[va] = ri;
                break;
            }

            if (ri.insn.meta.category == ZYDIS_CATEGORY_COND_BR ||
                mn == ZYDIS_MNEMONIC_JECXZ || mn == ZYDIS_MNEMONIC_LOOPNE) {
                if (ri.ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    ZyanU64 t64 = 0;
                    ZydisCalcAbsoluteAddress(&ri.insn, &ri.ops[0], va, &t64);
                    queue_local(static_cast<u32>(t64));
                }
            }

            fn.insns[va] = ri;
            va = next_va;
        }
    }

    return fn;
}

std::string branch_to(u32 target, const RecoveredFunc& fn, const std::unordered_set<u32>& all_func_entries) {
    if (target == fn.entry_va) {
        return "goto L_entry;";
    }
    if (fn.insns.count(target) && fn.local_labels.count(target)) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "goto L_%08X;", target);
        return buf;
    }
    if (all_func_entries.count(target)) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "fn_%08X(e); return;", target);
        return buf;
    }
    return "e.tail_jmp(" + hex32(target) + "); return;";
}

void emit_insn(
    std::ostringstream& out,
    const RecoveredInsn& ri,
    const RecoveredFunc& fn,
    const std::unordered_set<u32>& all_func_entries,
    std::set<std::string>& unhandled_mnemonics) {
    const u32 va = ri.va;
    const auto& insn = ri.insn;
    const auto* ops = ri.ops;
    const u32 next_va = va + insn.length;
    const auto mn = insn.mnemonic;
    const int w = insn.operand_width;

    // Emit label if branched to
    if (va == fn.entry_va) {
        out << "L_entry:\n";
    } else if (fn.local_labels.count(va)) {
        char lbl[32];
        std::snprintf(lbl, sizeof(lbl), "L_%08X:\n", va);
        out << lbl;
    }

    const bool op0_mem = (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY);
    const std::string ut = uint_type(w);
    const std::string st = sint_type(w);
    const bool has_rep   = (insn.attributes & ZYDIS_ATTRIB_HAS_REP) != 0;
    const bool has_repz  = (insn.attributes & ZYDIS_ATTRIB_HAS_REPZ) != 0;
    const bool has_repnz = (insn.attributes & ZYDIS_ATTRIB_HAS_REPNZ) != 0;

    out << "    ";
    switch (mn) {
        case ZYDIS_MNEMONIC_NOP:
        case ZYDIS_MNEMONIC_FWAIT:
        case ZYDIS_MNEMONIC_PREFETCHT0:
        case ZYDIS_MNEMONIC_PREFETCHNTA:
            out << "// nop\n";
            break;

        case ZYDIS_MNEMONIC_INT3:
            out << "return;\n";
            break;

        case ZYDIS_MNEMONIC_CLD: out << "e.df = false;\n"; break;
        case ZYDIS_MNEMONIC_STD: out << "e.df = true;\n"; break;
        case ZYDIS_MNEMONIC_CLC: out << "e.cf = false;\n"; break;
        case ZYDIS_MNEMONIC_STC: out << "e.cf = true;\n"; break;
        case ZYDIS_MNEMONIC_SAHF: out << "e.load_sahf(static_cast<u8>(e.eax >> 8));\n"; break;
        case ZYDIS_MNEMONIC_LAHF: out << "e.reg8_hi(e.eax) = e.store_lahf();\n"; break;
        case ZYDIS_MNEMONIC_CDQ: out << "e.edx = (static_cast<s32>(e.eax) < 0) ? 0xFFFFFFFFu : 0u;\n"; break;

        case ZYDIS_MNEMONIC_MOV:
            out << write_op(ops[0], ops[0].size, read_op(ops[1], ops[0].size)) << "\n";
            break;

        case ZYDIS_MNEMONIC_MOVSX:
            out << write_op(ops[0], ops[0].size,
                "static_cast<" + uint_type(ops[0].size) + ">(static_cast<" +
                sint_type(ops[0].size) + ">(static_cast<" + sint_type(ops[1].size) + ">(" +
                read_op(ops[1], ops[1].size) + ")))") << "\n";
            break;

        case ZYDIS_MNEMONIC_MOVZX:
            out << write_op(ops[0], ops[0].size,
                "static_cast<" + uint_type(ops[0].size) + ">(" + read_op(ops[1], ops[1].size) + ")") << "\n";
            break;

        case ZYDIS_MNEMONIC_LEA:
            out << write_op(ops[0], ops[0].size, ea_expr(ops[1])) << "\n";
            break;

        case ZYDIS_MNEMONIC_XCHG: {
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _t = " << read_op(ops[0], w, "_ea") << "; "
                << write_op(ops[0], w, read_op(ops[1], w), "_ea") << " "
                << write_op(ops[1], w, "_t") << " }\n";
            break;
        }

        case ZYDIS_MNEMONIC_BSWAP:
            out << "{ u32 _v = " << read_op(ops[0], 32) << "; "
                << write_op(ops[0], 32, "((_v>>24)|((_v>>8)&0xFF00)|((_v<<8)&0xFF0000)|(_v<<24))") << " }\n";
            break;

        case ZYDIS_MNEMONIC_PUSH:
            out << "e.push32(" << read_op(ops[0], 32) << ");\n";
            break;
        case ZYDIS_MNEMONIC_POP:
            out << write_op(ops[0], 32, "e.pop32()") << "\n";
            break;
        case ZYDIS_MNEMONIC_PUSHFD:
            out << "e.push32(e.pack_eflags());\n";
            break;
        case ZYDIS_MNEMONIC_POPFD:
            out << "e.unpack_eflags(e.pop32());\n";
            break;
        case ZYDIS_MNEMONIC_PUSHAD:
            out << "{ u32 _sp = e.esp; e.push32(e.eax); e.push32(e.ecx); e.push32(e.edx); e.push32(e.ebx); "
                << "e.push32(_sp); e.push32(e.ebp); e.push32(e.esi); e.push32(e.edi); }\n";
            break;

        case ZYDIS_MNEMONIC_LEAVE:
            out << "e.esp = e.ebp; e.ebp = e.pop32();\n";
            break;

        case ZYDIS_MNEMONIC_ENTER:
            out << "e.push32(e.ebp); e.ebp = e.esp; e.esp -= " << hex32(imm_val(ops[0], 16)) << ";\n";
            break;

        case ZYDIS_MNEMONIC_CALL:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                ZyanU64 t64 = 0;
                ZydisCalcAbsoluteAddress(&insn, &ops[0], va, &t64);
                const u32 target = static_cast<u32>(t64);
                if (target == next_va) {
                    out << "e.push32(" << hex32(next_va) << ");\n";
                } else if (target == 0x0053500Cu) {
                    out << "e.push32(" << hex32(next_va) << "); guest_longjmp(e);\n";
                } else if (target == 0x00535088u && all_func_entries.count(target)) {
                    char buf[220];
                    std::snprintf(buf, sizeof(buf),
                                  "_sj_buf_%08X = e.read32(e.esp); _sj_esp_%08X = e.esp - 4u; "
                                  "e.push32(0x%08Xu); fn_%08X(e);\nL_sj_%08X:;\n",
                                  next_va, next_va, next_va, target, next_va);
                    out << buf;
                } else if (all_func_entries.count(target)) {
                    char buf[96];
                    std::snprintf(buf, sizeof(buf), "e.push32(0x%08Xu); fn_%08X(e);\n", next_va, target);
                    out << buf;
                } else {
                    out << "e.push32(" << hex32(next_va) << "); e.call(" << hex32(target) << ");\n";
                }
            } else {
                out << "{ u32 _t = " << read_op(ops[0], 32) << "; e.push32(" << hex32(next_va) << "); e.call(_t); }\n";
            }
            break;

        case ZYDIS_MNEMONIC_RET:
            if (insn.operand_count_visible >= 1 && ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                out << "e.esp += " << hex32(4u + imm_val(ops[0], 16)) << "; return;\n";
            } else {
                out << "e.esp += 4u; return;\n";
            }
            break;

        case ZYDIS_MNEMONIC_JMP:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                ZyanU64 t64 = 0;
                ZydisCalcAbsoluteAddress(&insn, &ops[0], va, &t64);
                out << branch_to(static_cast<u32>(t64), fn, all_func_entries) << "\n";
            } else if (!ri.switch_targets.empty()) {
                out << "{ u32 _jt = " << read_op(ops[0], 32) << "; switch (_jt) {\n";
                std::set<u32> uniq(ri.switch_targets.begin(), ri.switch_targets.end());
                for (u32 st_va : uniq) {
                    out << "        case " << hex32(st_va) << ": " << branch_to(st_va, fn, all_func_entries) << "\n";
                }
                out << "        default: e.tail_jmp(_jt); return; } }\n";
            } else {
                out << "e.tail_jmp(" << read_op(ops[0], 32) << "); return;\n";
            }
            break;

        case ZYDIS_MNEMONIC_JO: case ZYDIS_MNEMONIC_JNO: case ZYDIS_MNEMONIC_JB: case ZYDIS_MNEMONIC_JNB:
        case ZYDIS_MNEMONIC_JZ: case ZYDIS_MNEMONIC_JNZ: case ZYDIS_MNEMONIC_JBE: case ZYDIS_MNEMONIC_JNBE:
        case ZYDIS_MNEMONIC_JS: case ZYDIS_MNEMONIC_JNS: case ZYDIS_MNEMONIC_JP: case ZYDIS_MNEMONIC_JNP:
        case ZYDIS_MNEMONIC_JL: case ZYDIS_MNEMONIC_JNL: case ZYDIS_MNEMONIC_JLE: case ZYDIS_MNEMONIC_JNLE: {
            ZyanU64 t64 = 0;
            ZydisCalcAbsoluteAddress(&insn, &ops[0], va, &t64);
            out << "if (" << cond_fn(mn) << "(e)) { " << branch_to(static_cast<u32>(t64), fn, all_func_entries) << " }\n";
            break;
        }

        case ZYDIS_MNEMONIC_JECXZ: {
            ZyanU64 t64 = 0;
            ZydisCalcAbsoluteAddress(&insn, &ops[0], va, &t64);
            out << "if (e.ecx == 0) { " << branch_to(static_cast<u32>(t64), fn, all_func_entries) << " }\n";
            break;
        }

        case ZYDIS_MNEMONIC_LOOPNE: {
            ZyanU64 t64 = 0;
            ZydisCalcAbsoluteAddress(&insn, &ops[0], va, &t64);
            out << "if (--e.ecx != 0 && !e.zf) { " << branch_to(static_cast<u32>(t64), fn, all_func_entries) << " }\n";
            break;
        }

        case ZYDIS_MNEMONIC_SETO: case ZYDIS_MNEMONIC_SETNO: case ZYDIS_MNEMONIC_SETB: case ZYDIS_MNEMONIC_SETNB:
        case ZYDIS_MNEMONIC_SETZ: case ZYDIS_MNEMONIC_SETNZ: case ZYDIS_MNEMONIC_SETBE: case ZYDIS_MNEMONIC_SETNBE:
        case ZYDIS_MNEMONIC_SETS: case ZYDIS_MNEMONIC_SETNS: case ZYDIS_MNEMONIC_SETP: case ZYDIS_MNEMONIC_SETNP:
        case ZYDIS_MNEMONIC_SETL: case ZYDIS_MNEMONIC_SETNL: case ZYDIS_MNEMONIC_SETLE: case ZYDIS_MNEMONIC_SETNLE:
            out << write_op(ops[0], 8, "(" + cond_fn(mn) + "(e) ? 1u : 0u)") << "\n";
            break;

        // ALU
        case ZYDIS_MNEMONIC_ADD:
        case ZYDIS_MNEMONIC_ADC: {
            const std::string c = (mn == ZYDIS_MNEMONIC_ADC) ? "(e.cf ? 1u : 0u)" : "0u";
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _r = set_flags_add<" << ut << ">(e, " << read_op(ops[0], w, "_ea") << ", " << read_op(ops[1], w) << ", " << c << "); "
                << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;
        }
        case ZYDIS_MNEMONIC_SUB:
        case ZYDIS_MNEMONIC_SBB: {
            const std::string b = (mn == ZYDIS_MNEMONIC_SBB) ? "(e.cf ? 1u : 0u)" : "0u";
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _r = set_flags_sub<" << ut << ">(e, " << read_op(ops[0], w, "_ea") << ", " << read_op(ops[1], w) << ", " << b << "); "
                << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;
        }
        case ZYDIS_MNEMONIC_CMP:
            out << "set_flags_sub<" << ut << ">(e, " << read_op(ops[0], w) << ", " << read_op(ops[1], w) << ");\n";
            break;
        case ZYDIS_MNEMONIC_TEST:
            out << "set_flags_logic<" << ut << ">(e, static_cast<" << ut << ">(" << read_op(ops[0], w) << " & " << read_op(ops[1], w) << "));\n";
            break;
        case ZYDIS_MNEMONIC_AND:
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _r = static_cast<" << ut << ">(" << read_op(ops[0], w, "_ea") << " & " << read_op(ops[1], w) << "); "
                << "set_flags_logic<" << ut << ">(e, _r); " << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;
        case ZYDIS_MNEMONIC_OR:
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _r = static_cast<" << ut << ">(" << read_op(ops[0], w, "_ea") << " | " << read_op(ops[1], w) << "); "
                << "set_flags_logic<" << ut << ">(e, _r); " << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;
        case ZYDIS_MNEMONIC_XOR:
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _r = static_cast<" << ut << ">(" << read_op(ops[0], w, "_ea") << " ^ " << read_op(ops[1], w) << "); "
                << "set_flags_logic<" << ut << ">(e, _r); " << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;
        case ZYDIS_MNEMONIC_NOT:
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << write_op(ops[0], w, "~" + read_op(ops[0], w, "_ea"), "_ea") << " }\n";
            break;
        case ZYDIS_MNEMONIC_NEG:
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _v = " << read_op(ops[0], w, "_ea") << "; "
                << ut << " _r = set_flags_sub<" << ut << ">(e, 0, _v); e.cf = (_v != 0); "
                << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;
        case ZYDIS_MNEMONIC_INC:
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _r = set_flags_inc<" << ut << ">(e, " << read_op(ops[0], w, "_ea") << "); "
                << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;
        case ZYDIS_MNEMONIC_DEC:
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _r = set_flags_dec<" << ut << ">(e, " << read_op(ops[0], w, "_ea") << "); "
                << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;

        case ZYDIS_MNEMONIC_IMUL:
            if (insn.operand_count_visible == 1) {
                if (w == 32) {
                    out << "{ s64 _p = static_cast<s64>(static_cast<s32>(e.eax)) * static_cast<s32>(" << read_op(ops[0], 32) << "); "
                        << "e.eax = static_cast<u32>(_p); e.edx = static_cast<u32>(_p >> 32); "
                        << "e.cf = e.of = (_p != static_cast<s64>(static_cast<s32>(e.eax))); }\n";
                } else {
                    out << "{ s32 _p = static_cast<s32>(static_cast<" << st << ">(" << read_op(ops[0], w) << ")) * static_cast<s16>(e.eax); "
                        << "e.reg16(e.eax) = static_cast<u16>(_p); }\n";
                }
            } else if (insn.operand_count_visible == 2) {
                out << "{ s64 _p = static_cast<s64>(static_cast<" << st << ">(" << read_op(ops[0], w) << ")) * static_cast<" << st << ">(" << read_op(ops[1], w) << "); "
                    << write_op(ops[0], w, "static_cast<" + ut + ">(_p)") << " "
                    << "e.cf = e.of = (_p != static_cast<s64>(static_cast<" << st << ">(_p))); }\n";
            } else {
                out << "{ s64 _p = static_cast<s64>(static_cast<" << st << ">(" << read_op(ops[1], w) << ")) * static_cast<" << st << ">(" << read_op(ops[2], w) << "); "
                    << write_op(ops[0], w, "static_cast<" + ut + ">(_p)") << " "
                    << "e.cf = e.of = (_p != static_cast<s64>(static_cast<" << st << ">(_p))); }\n";
            }
            break;

        case ZYDIS_MNEMONIC_MUL:
            if (w == 32) {
                out << "{ u64 _p = static_cast<u64>(e.eax) * " << read_op(ops[0], 32) << "; "
                    << "e.eax = static_cast<u32>(_p); e.edx = static_cast<u32>(_p >> 32); "
                    << "e.cf = e.of = (e.edx != 0); }\n";
            } else {
                out << "{ u32 _p = static_cast<u16>(e.eax) * " << read_op(ops[0], 16) << "; e.reg16(e.eax) = static_cast<u16>(_p); }\n";
            }
            break;

        case ZYDIS_MNEMONIC_IDIV:
            if (w == 32) {
                out << "{ s32 _d = static_cast<s32>(" << read_op(ops[0], 32) << "); if (_d != 0) { "
                    << "s64 _num = (static_cast<s64>(static_cast<s32>(e.edx)) << 32) | e.eax; "
                    << "e.eax = static_cast<u32>(_num / _d); e.edx = static_cast<u32>(_num % _d); } }\n";
            } else if (w == 8) {
                out << "{ s8 _d = static_cast<s8>(" << read_op(ops[0], 8) << "); if (_d != 0) { "
                    << "s16 _num = static_cast<s16>(e.eax); e.reg8_lo(e.eax) = static_cast<u8>(_num / _d); e.reg8_hi(e.eax) = static_cast<u8>(_num % _d); } }\n";
            } else {
                out << "{ s16 _d = static_cast<s16>(" << read_op(ops[0], 16) << "); if (_d != 0) { "
                    << "s32 _num = (static_cast<s32>(static_cast<s16>(e.edx)) << 16) | static_cast<u16>(e.eax); "
                    << "e.reg16(e.eax) = static_cast<u16>(_num / _d); e.reg16(e.edx) = static_cast<u16>(_num % _d); } }\n";
            }
            break;

        case ZYDIS_MNEMONIC_DIV:
            if (w == 32) {
                out << "{ u32 _d = " << read_op(ops[0], 32) << "; if (_d != 0) { "
                    << "u64 _num = (static_cast<u64>(e.edx) << 32) | e.eax; "
                    << "e.eax = static_cast<u32>(_num / _d); e.edx = static_cast<u32>(_num % _d); } }\n";
            } else if (w == 8) {
                out << "{ u8 _d = " << read_op(ops[0], 8) << "; if (_d != 0) { "
                    << "u16 _num = static_cast<u16>(e.eax); e.reg8_lo(e.eax) = static_cast<u8>(_num / _d); e.reg8_hi(e.eax) = static_cast<u8>(_num % _d); } }\n";
            } else {
                out << "{ u16 _d = " << read_op(ops[0], 16) << "; if (_d != 0) { "
                    << "u32 _num = (static_cast<u32>(static_cast<u16>(e.edx)) << 16) | static_cast<u16>(e.eax); "
                    << "e.reg16(e.eax) = static_cast<u16>(_num / _d); e.reg16(e.edx) = static_cast<u16>(_num % _d); } }\n";
            }
            break;

        case ZYDIS_MNEMONIC_SHL:
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _r = op_shl<" << ut << ">(e, " << read_op(ops[0], w, "_ea") << ", " << read_op(ops[1], 8) << "); "
                << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;
        case ZYDIS_MNEMONIC_SHR:
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _r = op_shr<" << ut << ">(e, " << read_op(ops[0], w, "_ea") << ", " << read_op(ops[1], 8) << "); "
                << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;
        case ZYDIS_MNEMONIC_SAR:
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _r = op_sar<" << ut << ", " << st << ">(e, " << read_op(ops[0], w, "_ea") << ", " << read_op(ops[1], 8) << "); "
                << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;
        case ZYDIS_MNEMONIC_ROL:
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _r = op_rol<" << ut << ">(e, " << read_op(ops[0], w, "_ea") << ", " << read_op(ops[1], 8) << "); "
                << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;
        case ZYDIS_MNEMONIC_ROR:
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _r = op_ror<" << ut << ">(e, " << read_op(ops[0], w, "_ea") << ", " << read_op(ops[1], 8) << "); "
                << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;
        case ZYDIS_MNEMONIC_RCR:
            out << "{ " << (op0_mem ? ("u32 _ea = " + ea_expr(ops[0]) + "; ") : "")
                << ut << " _r = op_rcr<" << ut << ">(e, " << read_op(ops[0], w, "_ea") << ", " << read_op(ops[1], 8) << "); "
                << write_op(ops[0], w, "_r", "_ea") << " }\n";
            break;
        case ZYDIS_MNEMONIC_SHLD:
            out << write_op(ops[0], 32, "op_shld32(e, " + read_op(ops[0], 32) + ", " + read_op(ops[1], 32) + ", " + read_op(ops[2], 8) + ")") << "\n";
            break;
        case ZYDIS_MNEMONIC_SHRD:
            out << write_op(ops[0], 32, "op_shrd32(e, " + read_op(ops[0], 32) + ", " + read_op(ops[1], 32) + ", " + read_op(ops[2], 8) + ")") << "\n";
            break;

        case ZYDIS_MNEMONIC_CPUID:
            out << "if (e.eax == 0u) { e.eax = 1u; e.ebx = 0x756E6547u; e.edx = 0x49656E69u; e.ecx = 0x6C65746Eu; } "
                << "else { e.eax = 0x00000F24u; e.ebx = 0x01010800u; e.ecx = 0u; e.edx = 0x07808101u; }\n";
            break;

        // String / SSE2 MOVSD disambiguation
        case ZYDIS_MNEMONIC_MOVSD:
            if (insn.meta.category == ZYDIS_CATEGORY_STRINGOP) {
                out << "op_movs(e, 4, " << (has_rep ? "true" : "false") << ");\n";
            } else {
                // SSE2 scalar movsd
                if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[0] = e.xmm[" << xmm_reg_idx(ops[1].reg.value) << "].q[0];\n";
                } else if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[0] = e.read64(" << ea_expr(ops[1]) << "); "
                        << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[1] = 0;\n";
                } else {
                    out << "e.write64(" << ea_expr(ops[0]) << ", e.xmm[" << xmm_reg_idx(ops[1].reg.value) << "].q[0]);\n";
                }
            }
            break;
        case ZYDIS_MNEMONIC_MOVSB: out << "op_movs(e, 1, " << (has_rep ? "true" : "false") << ");\n"; break;
        case ZYDIS_MNEMONIC_MOVSW: out << "op_movs(e, 2, " << (has_rep ? "true" : "false") << ");\n"; break;
        case ZYDIS_MNEMONIC_STOSB: out << "op_stos(e, 1, " << (has_rep ? "true" : "false") << ");\n"; break;
        case ZYDIS_MNEMONIC_STOSW: out << "op_stos(e, 2, " << (has_rep ? "true" : "false") << ");\n"; break;
        case ZYDIS_MNEMONIC_STOSD: out << "op_stos(e, 4, " << (has_rep ? "true" : "false") << ");\n"; break;
        case ZYDIS_MNEMONIC_SCASB: out << "op_scasb(e, " << (has_repz ? "true" : "false") << ", " << (has_repnz ? "true" : "false") << ");\n"; break;
        case ZYDIS_MNEMONIC_CMPSB: out << "op_cmps(e, 1, " << (has_repz ? "true" : "false") << ", " << (has_repnz ? "true" : "false") << ");\n"; break;
        case ZYDIS_MNEMONIC_CMPSW: out << "op_cmps(e, 2, " << (has_repz ? "true" : "false") << ", " << (has_repnz ? "true" : "false") << ");\n"; break;
        case ZYDIS_MNEMONIC_CMPSD:
            if (insn.meta.category == ZYDIS_CATEGORY_STRINGOP) {
                out << "op_cmps(e, 4, " << (has_repz ? "true" : "false") << ", " << (has_repnz ? "true" : "false") << ");\n";
            } else {
                out << "// cmpsd sse2\n";
            }
            break;

        // x87 FPU
        case ZYDIS_MNEMONIC_FLD:   out << "e.fpu_push(" << read_fpu_src(ops[0]) << ");\n"; break;
        case ZYDIS_MNEMONIC_FLDZ:  out << "e.fpu_push(0.0);\n"; break;
        case ZYDIS_MNEMONIC_FLD1:  out << "e.fpu_push(1.0);\n"; break;
        case ZYDIS_MNEMONIC_FLDPI: out << "e.fpu_push(3.14159265358979323846);\n"; break;
        case ZYDIS_MNEMONIC_FILD:  out << "e.fpu_push(" << read_fint_src(ops[0]) << ");\n"; break;
        case ZYDIS_MNEMONIC_FST:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                out << "e.fpu_st(" << fpu_reg_idx(ops[0].reg.value) << ") = e.fpu_st(0);\n";
            } else if (ops[0].size == 64) {
                out << "e.write_f64(" << ea_expr(ops[0]) << ", e.fpu_st(0));\n";
            } else {
                out << "e.write_f32(" << ea_expr(ops[0]) << ", static_cast<float>(e.fpu_st(0)));\n";
            }
            break;
        case ZYDIS_MNEMONIC_FSTP:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                out << "{ double _v = e.fpu_pop(); e.fpu_st(" << std::max(0, fpu_reg_idx(ops[0].reg.value) - 1) << ") = _v; }\n";
            } else if (ops[0].size == 64) {
                out << "e.write_f64(" << ea_expr(ops[0]) << ", e.fpu_pop());\n";
            } else {
                out << "e.write_f32(" << ea_expr(ops[0]) << ", static_cast<float>(e.fpu_pop()));\n";
            }
            break;
        case ZYDIS_MNEMONIC_FISTP:
            if (ops[0].size == 64) out << "e.write64(" << ea_expr(ops[0]) << ", static_cast<u64>(e.fpu_round_to_int(e.fpu_pop())));\n";
            else if (ops[0].size == 16) out << "e.write16(" << ea_expr(ops[0]) << ", static_cast<u16>(e.fpu_round_to_int(e.fpu_pop())));\n";
            else out << "e.write32(" << ea_expr(ops[0]) << ", static_cast<u32>(static_cast<s32>(e.fpu_round_to_int(e.fpu_pop()))));\n";
            break;
        case ZYDIS_MNEMONIC_FXCH: {
            const int idx = (insn.operand_count_visible >= 1) ? fpu_reg_idx(ops[0].reg.value) : 1;
            out << "std::swap(e.fpu_st(0), e.fpu_st(" << idx << "));\n";
            break;
        }
        case ZYDIS_MNEMONIC_FADD:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                out << "e.fpu_st(" << fpu_reg_idx(ops[0].reg.value) << ") += e.fpu_st(" << fpu_reg_idx(ops[1].reg.value) << ");\n";
            } else {
                out << "e.fpu_st(0) += " << read_fpu_src(ops[0]) << ";\n";
            }
            break;
        case ZYDIS_MNEMONIC_FADDP: {
            const int idx = (insn.operand_count_visible >= 1) ? fpu_reg_idx(ops[0].reg.value) : 1;
            out << "{ double _v = e.fpu_pop(); e.fpu_st(" << std::max(0, idx - 1) << ") += _v; }\n";
            break;
        }
        case ZYDIS_MNEMONIC_FIADD: out << "e.fpu_st(0) += " << read_fint_src(ops[0]) << ";\n"; break;
        case ZYDIS_MNEMONIC_FSUB:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                out << "e.fpu_st(" << fpu_reg_idx(ops[0].reg.value) << ") -= e.fpu_st(" << fpu_reg_idx(ops[1].reg.value) << ");\n";
            } else {
                out << "e.fpu_st(0) -= " << read_fpu_src(ops[0]) << ";\n";
            }
            break;
        case ZYDIS_MNEMONIC_FSUBP: {
            const int idx = (insn.operand_count_visible >= 1) ? fpu_reg_idx(ops[0].reg.value) : 1;
            out << "{ double _v = e.fpu_pop(); e.fpu_st(" << std::max(0, idx - 1) << ") -= _v; }\n";
            break;
        }
        case ZYDIS_MNEMONIC_FISUB: out << "e.fpu_st(0) -= " << read_fint_src(ops[0]) << ";\n"; break;
        case ZYDIS_MNEMONIC_FSUBR:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                const int d = fpu_reg_idx(ops[0].reg.value), s = fpu_reg_idx(ops[1].reg.value);
                out << "e.fpu_st(" << d << ") = e.fpu_st(" << s << ") - e.fpu_st(" << d << ");\n";
            } else {
                out << "e.fpu_st(0) = " << read_fpu_src(ops[0]) << " - e.fpu_st(0);\n";
            }
            break;
        case ZYDIS_MNEMONIC_FSUBRP: {
            const int idx = (insn.operand_count_visible >= 1) ? fpu_reg_idx(ops[0].reg.value) : 1;
            out << "{ double _v = e.fpu_pop(); e.fpu_st(" << std::max(0, idx - 1) << ") = _v - e.fpu_st(" << std::max(0, idx - 1) << "); }\n";
            break;
        }
        case ZYDIS_MNEMONIC_FMUL:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                out << "e.fpu_st(" << fpu_reg_idx(ops[0].reg.value) << ") *= e.fpu_st(" << fpu_reg_idx(ops[1].reg.value) << ");\n";
            } else {
                out << "e.fpu_st(0) *= " << read_fpu_src(ops[0]) << ";\n";
            }
            break;
        case ZYDIS_MNEMONIC_FMULP: {
            const int idx = (insn.operand_count_visible >= 1) ? fpu_reg_idx(ops[0].reg.value) : 1;
            out << "{ double _v = e.fpu_pop(); e.fpu_st(" << std::max(0, idx - 1) << ") *= _v; }\n";
            break;
        }
        case ZYDIS_MNEMONIC_FIMUL: out << "e.fpu_st(0) *= " << read_fint_src(ops[0]) << ";\n"; break;
        case ZYDIS_MNEMONIC_FDIV:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                out << "e.fpu_st(" << fpu_reg_idx(ops[0].reg.value) << ") /= e.fpu_st(" << fpu_reg_idx(ops[1].reg.value) << ");\n";
            } else {
                out << "e.fpu_st(0) /= " << read_fpu_src(ops[0]) << ";\n";
            }
            break;
        case ZYDIS_MNEMONIC_FDIVP: {
            const int idx = (insn.operand_count_visible >= 1) ? fpu_reg_idx(ops[0].reg.value) : 1;
            out << "{ double _v = e.fpu_pop(); e.fpu_st(" << std::max(0, idx - 1) << ") /= _v; }\n";
            break;
        }
        case ZYDIS_MNEMONIC_FIDIV: out << "e.fpu_st(0) /= " << read_fint_src(ops[0]) << ";\n"; break;
        case ZYDIS_MNEMONIC_FDIVR:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                const int d = fpu_reg_idx(ops[0].reg.value), s = fpu_reg_idx(ops[1].reg.value);
                out << "e.fpu_st(" << d << ") = e.fpu_st(" << s << ") / e.fpu_st(" << d << ");\n";
            } else {
                out << "e.fpu_st(0) = " << read_fpu_src(ops[0]) << " / e.fpu_st(0);\n";
            }
            break;
        case ZYDIS_MNEMONIC_FDIVRP: {
            const int idx = (insn.operand_count_visible >= 1) ? fpu_reg_idx(ops[0].reg.value) : 1;
            out << "{ double _v = e.fpu_pop(); e.fpu_st(" << std::max(0, idx - 1) << ") = _v / e.fpu_st(" << std::max(0, idx - 1) << "); }\n";
            break;
        }
        case ZYDIS_MNEMONIC_FCHS:    out << "e.fpu_st(0) = -e.fpu_st(0);\n"; break;
        case ZYDIS_MNEMONIC_FABS:    out << "e.fpu_st(0) = std::fabs(e.fpu_st(0));\n"; break;
        case ZYDIS_MNEMONIC_FSQRT:   out << "e.fpu_st(0) = std::sqrt(e.fpu_st(0));\n"; break;
        case ZYDIS_MNEMONIC_FSIN:    out << "e.fpu_st(0) = std::sin(e.fpu_st(0));\n"; break;
        case ZYDIS_MNEMONIC_FCOS:    out << "e.fpu_st(0) = std::cos(e.fpu_st(0));\n"; break;
        case ZYDIS_MNEMONIC_FSINCOS: out << "{ double _a = e.fpu_st(0); e.fpu_st(0) = std::sin(_a); e.fpu_push(std::cos(_a)); }\n"; break;
        case ZYDIS_MNEMONIC_FPATAN:  out << "{ double _x = e.fpu_pop(); e.fpu_st(0) = std::atan2(e.fpu_st(0), _x); }\n"; break;
        case ZYDIS_MNEMONIC_FRNDINT: out << "e.fpu_st(0) = static_cast<double>(e.fpu_round_to_int(e.fpu_st(0)));\n"; break;
        case ZYDIS_MNEMONIC_FPREM:
        case ZYDIS_MNEMONIC_FPREM1:  out << "e.fpu_st(0) = std::fmod(e.fpu_st(0), e.fpu_st(1));\n"; break;
        case ZYDIS_MNEMONIC_FSCALE:  out << "e.fpu_st(0) = std::ldexp(e.fpu_st(0), static_cast<int>(std::trunc(e.fpu_st(1))));\n"; break;
        case ZYDIS_MNEMONIC_F2XM1:   out << "e.fpu_st(0) = std::exp2(e.fpu_st(0)) - 1.0;\n"; break;
        case ZYDIS_MNEMONIC_FYL2X:   out << "{ double _y = e.fpu_st(1), _x = e.fpu_pop(); e.fpu_st(0) = _y * std::log2(_x); }\n"; break;
        case ZYDIS_MNEMONIC_FCOM:
            out << "e.fpu_cmp(e.fpu_st(0), " << (insn.operand_count_visible >= 1 ? read_fpu_src(ops[0]) : "e.fpu_st(1)") << ");\n";
            break;
        case ZYDIS_MNEMONIC_FCOMP:
            out << "e.fpu_cmp(e.fpu_st(0), " << (insn.operand_count_visible >= 1 ? read_fpu_src(ops[0]) : "e.fpu_st(1)") << "); e.fpu_pop();\n";
            break;
        case ZYDIS_MNEMONIC_FCOMPP:
            out << "e.fpu_cmp(e.fpu_st(0), e.fpu_st(1)); e.fpu_pop(); e.fpu_pop();\n";
            break;
        case ZYDIS_MNEMONIC_FTST:    out << "e.fpu_cmp(e.fpu_st(0), 0.0);\n"; break;
        case ZYDIS_MNEMONIC_FNSTSW:  out << write_op(ops[0], 16, "e.fpu_sw") << "\n"; break;
        case ZYDIS_MNEMONIC_FNSTCW:  out << write_op(ops[0], 16, "e.fpu_cw") << "\n"; break;
        case ZYDIS_MNEMONIC_FLDCW:   out << "e.fpu_cw = " << read_op(ops[0], 16) << ";\n"; break;
        case ZYDIS_MNEMONIC_FNCLEX:  out << "e.fpu_sw &= 0x7F00u;\n"; break;
        case ZYDIS_MNEMONIC_FLDLN2: out << "e.fpu_push(0.69314718055994530942);\n"; break;
        case ZYDIS_MNEMONIC_FFREE:  out << "// ffree\n"; break;
        case ZYDIS_MNEMONIC_FNSTENV:
        case ZYDIS_MNEMONIC_FLDENV:
        case ZYDIS_MNEMONIC_FNSAVE:
        case ZYDIS_MNEMONIC_FRSTOR:  out << "// fpu env\n"; break;

        // MMX / SSE2
        case ZYDIS_MNEMONIC_EMMS: out << "// emms\n"; break;
        case ZYDIS_MNEMONIC_STMXCSR: out << "e.write32(" << ea_expr(ops[0]) << ", e.mxcsr);\n"; break;
        case ZYDIS_MNEMONIC_MOVD:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[0].reg.value >= ZYDIS_REGISTER_MM0 && ops[0].reg.value <= ZYDIS_REGISTER_MM7) {
                out << "e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].q = static_cast<u64>(" << read_op(ops[1], 32) << ");\n";
            } else if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[0].reg.value >= ZYDIS_REGISTER_XMM0 && ops[0].reg.value <= ZYDIS_REGISTER_XMM7) {
                out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[0] = " << read_op(ops[1], 32) << "; e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[1] = 0;\n";
            } else if (ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].reg.value >= ZYDIS_REGISTER_MM0 && ops[1].reg.value <= ZYDIS_REGISTER_MM7) {
                out << write_op(ops[0], 32, "e.mm[" + std::to_string(mmx_reg_idx(ops[1].reg.value)) + "].d[0]") << "\n";
            } else {
                out << write_op(ops[0], 32, "e.xmm[" + std::to_string(xmm_reg_idx(ops[1].reg.value)) + "].d[0]") << "\n";
            }
            break;
        case ZYDIS_MNEMONIC_MOVQ:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[0].reg.value >= ZYDIS_REGISTER_MM0 && ops[0].reg.value <= ZYDIS_REGISTER_MM7) {
                out << "e.mm[" << mmx_reg_idx(ops[0].reg.value) << "] = " << read_mmx(ops[1]) << ";\n";
            } else if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[0].reg.value >= ZYDIS_REGISTER_XMM0 && ops[0].reg.value <= ZYDIS_REGISTER_XMM7) {
                out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "] = " << read_xmm(ops[1]) << ";\n";
            } else if (ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].reg.value >= ZYDIS_REGISTER_MM0 && ops[1].reg.value <= ZYDIS_REGISTER_MM7) {
                out << "e.write64(" << ea_expr(ops[0]) << ", e.mm[" << mmx_reg_idx(ops[1].reg.value) << "].q);\n";
            } else {
                out << "e.write64(" << ea_expr(ops[0]) << ", e.xmm[" << xmm_reg_idx(ops[1].reg.value) << "].q[0]);\n";
            }
            break;
        case ZYDIS_MNEMONIC_MOVLPD:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[0] = e.read64(" << ea_expr(ops[1]) << ");\n";
            } else {
                out << "e.write64(" << ea_expr(ops[0]) << ", e.xmm[" << xmm_reg_idx(ops[1].reg.value) << "].q[0]);\n";
            }
            break;
        case ZYDIS_MNEMONIC_MOVAPD:
        case ZYDIS_MNEMONIC_MOVAPS:
        case ZYDIS_MNEMONIC_MOVUPS:
        case ZYDIS_MNEMONIC_MOVNTPS:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "] = " << read_xmm(ops[1]) << ";\n";
            } else {
                out << "{ u32 _ea = " << ea_expr(ops[0]) << "; e.write64(_ea, e.xmm[" << xmm_reg_idx(ops[1].reg.value)
                    << "].q[0]); e.write64(_ea + 8u, e.xmm[" << xmm_reg_idx(ops[1].reg.value) << "].q[1]); }\n";
            }
            break;
        case ZYDIS_MNEMONIC_MOVSS:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].d[0] = e.xmm[" << xmm_reg_idx(ops[1].reg.value) << "].d[0];\n";
            } else if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[0] = static_cast<u64>(e.read32(" << ea_expr(ops[1]) << ")); "
                    << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[1] = 0;\n";
            } else {
                out << "e.write32(" << ea_expr(ops[0]) << ", e.xmm[" << xmm_reg_idx(ops[1].reg.value) << "].d[0]);\n";
            }
            break;
        case ZYDIS_MNEMONIC_MOVLPS:
            if (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[0] = e.read64(" << ea_expr(ops[1]) << ");\n";
            } else {
                out << "e.write64(" << ea_expr(ops[0]) << ", e.xmm[" << xmm_reg_idx(ops[1].reg.value) << "].q[0]);\n";
            }
            break;
        case ZYDIS_MNEMONIC_MOVLHPS:
            out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[1] = e.xmm[" << xmm_reg_idx(ops[1].reg.value) << "].q[0];\n";
            break;
        case ZYDIS_MNEMONIC_MOVHLPS:
            out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[0] = e.xmm[" << xmm_reg_idx(ops[1].reg.value) << "].q[1];\n";
            break;
        case ZYDIS_MNEMONIC_ADDSS: out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].f[0] += " << read_xmm(ops[1]) << ".f[0];\n"; break;
        case ZYDIS_MNEMONIC_SUBSS: out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].f[0] -= " << read_xmm(ops[1]) << ".f[0];\n"; break;
        case ZYDIS_MNEMONIC_MULSS: out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].f[0] *= " << read_xmm(ops[1]) << ".f[0];\n"; break;
        case ZYDIS_MNEMONIC_MAXSS: {
            const int d = xmm_reg_idx(ops[0].reg.value);
            out << "e.xmm[" << d << "].f[0] = (std::max)(e.xmm[" << d << "].f[0], " << read_xmm(ops[1]) << ".f[0]);\n";
            break;
        }
        case ZYDIS_MNEMONIC_RCPSS:
            out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].f[0] = 1.0f / " << read_xmm(ops[1]) << ".f[0];\n";
            break;
        case ZYDIS_MNEMONIC_RSQRTSS:
            out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].f[0] = 1.0f / std::sqrt(" << read_xmm(ops[1]) << ".f[0]);\n";
            break;
        case ZYDIS_MNEMONIC_ADDPS: {
            const int d = xmm_reg_idx(ops[0].reg.value);
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; for (int _k=0;_k<4;++_k) e.xmm[" << d << "].f[_k] += _s.f[_k]; }\n";
            break;
        }
        case ZYDIS_MNEMONIC_SUBPS: {
            const int d = xmm_reg_idx(ops[0].reg.value);
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; for (int _k=0;_k<4;++_k) e.xmm[" << d << "].f[_k] -= _s.f[_k]; }\n";
            break;
        }
        case ZYDIS_MNEMONIC_MULPS: {
            const int d = xmm_reg_idx(ops[0].reg.value);
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; for (int _k=0;_k<4;++_k) e.xmm[" << d << "].f[_k] *= _s.f[_k]; }\n";
            break;
        }
        case ZYDIS_MNEMONIC_MAXPS: {
            const int d = xmm_reg_idx(ops[0].reg.value);
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; for (int _k=0;_k<4;++_k) e.xmm[" << d << "].f[_k] = (std::max)(e.xmm[" << d << "].f[_k], _s.f[_k]); }\n";
            break;
        }
        case ZYDIS_MNEMONIC_RSQRTPS: {
            const int d = xmm_reg_idx(ops[0].reg.value);
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; for (int _k=0;_k<4;++_k) e.xmm[" << d << "].f[_k] = 1.0f / std::sqrt(_s.f[_k]); }\n";
            break;
        }
        case ZYDIS_MNEMONIC_ANDPS:
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; e.xmm[" << xmm_reg_idx(ops[0].reg.value)
                << "].q[0] &= _s.q[0]; e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[1] &= _s.q[1]; }\n";
            break;
        case ZYDIS_MNEMONIC_SHUFPS: {
            const u32 imm = imm_val(ops[2], 8);
            const int d = xmm_reg_idx(ops[0].reg.value);
            out << "{ XmmReg _a = e.xmm[" << d << "], _s = " << read_xmm(ops[1]) << "; "
                << "e.xmm[" << d << "].d[0] = _a.d[" << (imm & 3) << "]; "
                << "e.xmm[" << d << "].d[1] = _a.d[" << ((imm >> 2) & 3) << "]; "
                << "e.xmm[" << d << "].d[2] = _s.d[" << ((imm >> 4) & 3) << "]; "
                << "e.xmm[" << d << "].d[3] = _s.d[" << ((imm >> 6) & 3) << "]; }\n";
            break;
        }
        case ZYDIS_MNEMONIC_UNPCKLPS: {
            const int d = xmm_reg_idx(ops[0].reg.value);
            out << "{ XmmReg _a = e.xmm[" << d << "], _s = " << read_xmm(ops[1]) << "; "
                << "e.xmm[" << d << "].d[0] = _a.d[0]; e.xmm[" << d << "].d[1] = _s.d[0]; "
                << "e.xmm[" << d << "].d[2] = _a.d[1]; e.xmm[" << d << "].d[3] = _s.d[1]; }\n";
            break;
        }
        case ZYDIS_MNEMONIC_UNPCKHPS: {
            const int d = xmm_reg_idx(ops[0].reg.value);
            out << "{ XmmReg _a = e.xmm[" << d << "], _s = " << read_xmm(ops[1]) << "; "
                << "e.xmm[" << d << "].d[0] = _a.d[2]; e.xmm[" << d << "].d[1] = _s.d[2]; "
                << "e.xmm[" << d << "].d[2] = _a.d[3]; e.xmm[" << d << "].d[3] = _s.d[3]; }\n";
            break;
        }
        case ZYDIS_MNEMONIC_ADDSD: out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].df[0] += " << read_xmm(ops[1]) << ".df[0];\n"; break;
        case ZYDIS_MNEMONIC_SUBSD: out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].df[0] -= " << read_xmm(ops[1]) << ".df[0];\n"; break;
        case ZYDIS_MNEMONIC_MULSD: out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].df[0] *= " << read_xmm(ops[1]) << ".df[0];\n"; break;
        case ZYDIS_MNEMONIC_DIVSD: out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].df[0] /= " << read_xmm(ops[1]) << ".df[0];\n"; break;
        case ZYDIS_MNEMONIC_UCOMISD:
            out << "{ double _a = e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].df[0], _b = " << read_xmm(ops[1])
                << ".df[0]; e.zf = (_a == _b); e.cf = (_a < _b); e.pf = std::isnan(_a) || std::isnan(_b); e.of = e.sf = false; }\n";
            break;
        case ZYDIS_MNEMONIC_CVTSD2SI:
            out << write_op(ops[0], 32, "static_cast<u32>(static_cast<s32>(std::nearbyint(" + read_xmm(ops[1]) + ".df[0])))") << "\n";
            break;
        case ZYDIS_MNEMONIC_CVTDQ2PD:
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; e.xmm[" << xmm_reg_idx(ops[0].reg.value)
                << "].df[0] = static_cast<double>(_s.sd[0]); e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].df[1] = static_cast<double>(_s.sd[1]); }\n";
            break;
        case ZYDIS_MNEMONIC_ADDPD:
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; e.xmm[" << xmm_reg_idx(ops[0].reg.value)
                << "].df[0] += _s.df[0]; e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].df[1] += _s.df[1]; }\n";
            break;
        case ZYDIS_MNEMONIC_MULPD:
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; e.xmm[" << xmm_reg_idx(ops[0].reg.value)
                << "].df[0] *= _s.df[0]; e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].df[1] *= _s.df[1]; }\n";
            break;
        case ZYDIS_MNEMONIC_ANDPD:
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; e.xmm[" << xmm_reg_idx(ops[0].reg.value)
                << "].q[0] &= _s.q[0]; e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[1] &= _s.q[1]; }\n";
            break;
        case ZYDIS_MNEMONIC_ORPD:
        case ZYDIS_MNEMONIC_ORPS:
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; e.xmm[" << xmm_reg_idx(ops[0].reg.value)
                << "].q[0] |= _s.q[0]; e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[1] |= _s.q[1]; }\n";
            break;
        case ZYDIS_MNEMONIC_XORPD:
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; e.xmm[" << xmm_reg_idx(ops[0].reg.value)
                << "].q[0] ^= _s.q[0]; e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[1] ^= _s.q[1]; }\n";
            break;
        case ZYDIS_MNEMONIC_UNPCKLPD:
            out << "e.xmm[" << xmm_reg_idx(ops[0].reg.value) << "].q[1] = " << read_xmm(ops[1]) << ".q[0];\n";
            break;
        case ZYDIS_MNEMONIC_CMPPD: {
            const u32 imm = imm_val(ops[2], 8);
            const int d = xmm_reg_idx(ops[0].reg.value);
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; for (int _k=0;_k<2;++_k) { bool _c = (" << imm
                << "==1) ? (e.xmm[" << d << "].df[_k] < _s.df[_k]) : (" << imm << "==2) ? (e.xmm[" << d
                << "].df[_k] <= _s.df[_k]) : (e.xmm[" << d << "].df[_k] == _s.df[_k]); e.xmm[" << d
                << "].q[_k] = _c ? ~0ull : 0ull; } }\n";
            break;
        }
        case ZYDIS_MNEMONIC_PSHUFD: {
            const u32 imm = imm_val(ops[2], 8);
            const int d = xmm_reg_idx(ops[0].reg.value);
            out << "{ XmmReg _s = " << read_xmm(ops[1]) << "; for (int _k=0;_k<4;++_k) e.xmm[" << d
                << "].d[_k] = _s.d[(" << imm << " >> (_k*2)) & 3]; }\n";
            break;
        }

        // MMX packed ALU
        case ZYDIS_MNEMONIC_PADDW:     out << "mmx_paddw(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PADDUSW:   out << "mmx_paddusw(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PADDD:     out << "mmx_paddd(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PSUBW:     out << "mmx_psubw(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PSUBD:     out << "mmx_psubd(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PSUBSW:    out << "mmx_psubsw(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PSUBQ:     out << "e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].q -= " << read_mmx(ops[1]) << ".q;\n"; break;
        case ZYDIS_MNEMONIC_PMULLW:    out << "mmx_pmullw(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PMULHW:    out << "{ MmxReg _s = " << read_mmx(ops[1]) << "; for (int _k=0;_k<4;++_k) e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].w[_k] = static_cast<u16>((static_cast<s32>(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].sw[_k]) * _s.sw[_k]) >> 16); }\n"; break;
        case ZYDIS_MNEMONIC_PMADDWD:   out << "mmx_pmaddwd(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PACKUSWB:  out << "mmx_packuswb(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PACKSSDW:  out << "mmx_packssdw(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PUNPCKLBW: out << "mmx_punpcklbw(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PUNPCKHBW: out << "mmx_punpckhbw(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PUNPCKLWD: out << "mmx_punpcklwd(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PUNPCKHWD: out << "mmx_punpckhwd(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PUNPCKLDQ: out << "mmx_punpckldq(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PUNPCKHDQ: out << "mmx_punpckhdq(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_POR:       out << "e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].q |= " << read_mmx(ops[1]) << ".q;\n"; break;
        case ZYDIS_MNEMONIC_PXOR:      out << "e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].q ^= " << read_mmx(ops[1]) << ".q;\n"; break;
        case ZYDIS_MNEMONIC_PAND:      out << "e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].q &= " << read_mmx(ops[1]) << ".q;\n"; break;
        case ZYDIS_MNEMONIC_PSRLQ:     out << "{ u32 _c = static_cast<u32>(" << (ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE ? hex32(imm_val(ops[1], 8)) : (read_mmx(ops[1]) + ".q")) << "); e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].q = (_c < 64) ? (e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].q >> _c) : 0ull; }\n"; break;
        case ZYDIS_MNEMONIC_PSLLQ:     out << "{ u32 _c = static_cast<u32>(" << (ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE ? hex32(imm_val(ops[1], 8)) : (read_mmx(ops[1]) + ".q")) << "); e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].q = (_c < 64) ? (e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].q << _c) : 0ull; }\n"; break;
        case ZYDIS_MNEMONIC_PSRLW:     out << "mmx_psrlw(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << hex32(imm_val(ops[1], 8)) << ");\n"; break;
        case ZYDIS_MNEMONIC_PSRAW:     out << "mmx_psraw(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << hex32(imm_val(ops[1], 8)) << ");\n"; break;
        case ZYDIS_MNEMONIC_PSLLW:     out << "mmx_psllw(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << hex32(imm_val(ops[1], 8)) << ");\n"; break;
        case ZYDIS_MNEMONIC_PSRAD:     out << "mmx_psrad(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << hex32(imm_val(ops[1], 8)) << ");\n"; break;
        case ZYDIS_MNEMONIC_PSLLD:     out << "mmx_pslld(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << hex32(imm_val(ops[1], 8)) << ");\n"; break;
        case ZYDIS_MNEMONIC_PAVGB:     out << "mmx_pavgb(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PAVGW:     out << "mmx_pavgw(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PMAXSW:    out << "mmx_pmaxsw(e.mm[" << mmx_reg_idx(ops[0].reg.value) << "], " << read_mmx(ops[1]) << ");\n"; break;
        case ZYDIS_MNEMONIC_PEXTRW:    out << write_op(ops[0], 32, "e.mm[" + std::to_string(mmx_reg_idx(ops[1].reg.value)) + "].w[" + std::to_string(imm_val(ops[2], 8) & 3) + "]") << "\n"; break;
        case ZYDIS_MNEMONIC_PINSRW:    out << "e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].w[" << (imm_val(ops[2], 8) & 3) << "] = static_cast<u16>(" << read_op(ops[1], 16) << ");\n"; break;
        case ZYDIS_MNEMONIC_PMOVMSKB:  out << write_op(ops[0], 32, "mmx_pmovmskb(e.mm[" + std::to_string(mmx_reg_idx(ops[1].reg.value)) + "])") << "\n"; break;
        case ZYDIS_MNEMONIC_PCMPEQD:   out << "{ MmxReg _s = " << read_mmx(ops[1]) << "; for (int _k=0;_k<2;++_k) e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].d[_k] = (e.mm[" << mmx_reg_idx(ops[0].reg.value) << "].d[_k] == _s.d[_k]) ? ~0u : 0u; }\n"; break;

        default: {
            const char* mname = ZydisMnemonicGetString(mn);
            unhandled_mnemonics.insert(mname ? mname : "?");
            out << "/* unhandled " << (mname ? mname : "?") << " @ " << hex32(va) << " */\n";
            break;
        }
    }
}

} // namespace

int main(int argc, char* argv[]) {
    if (argc < 3) {
        std::printf("Usage:\n  hod3-recomp --analyze <hod3pc.exe>\n  hod3-recomp --emit <hod3pc.exe> <out_dir> [shards=16]\n");
        return 1;
    }

    const std::string mode = argv[1];
    const fs::path pe_path = argv[2];
    const fs::path out_dir = (argc >= 4) ? fs::path(argv[3]) : fs::path{};
    const int shard_count  = (argc >= 5) ? std::max(1, std::atoi(argv[4])) : 16;

    if (mode != "--analyze" && mode != "--emit") {
        std::fprintf(stderr, "Unknown mode: %s\n", mode.c_str());
        return 1;
    }
    if (mode == "--emit" && out_dir.empty()) {
        std::fprintf(stderr, "--emit requires <out_dir>\n");
        return 1;
    }

    PeImage pe;
    if (!load_pe32(pe_path, pe)) {
        std::fprintf(stderr, "Failed to load PE32 x86 image: %s\n", pe_path.string().c_str());
        return 1;
    }

    ZydisDecoder decoder;
    ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LEGACY_32, ZYDIS_STACK_WIDTH_32);

    std::set<u32> func_entries_sorted;
    func_entries_sorted.insert(pe.entry_va);

    const u32 text_start = pe.text_sec.virtual_addr;
    const u32 text_end   = text_start + pe.text_sec.raw_size;
    const u8* text_bytes = pe.va_ptr(text_start, pe.text_sec.raw_size);

    for (u32 i = 0; i + 5 <= pe.text_sec.raw_size; ++i) {
        if (text_bytes[i] == 0xE8) {
            s32 rel = 0;
            std::memcpy(&rel, text_bytes + i + 1, 4);
            const u32 target = text_start + i + 5 + static_cast<u32>(rel);
            if (pe.is_in_text(target)) {
                func_entries_sorted.insert(target);
            }
        }
    }

    auto is_after_func_boundary = [&](u32 va) -> bool {
        if (va == text_start) return true;
        const u32 off = va - text_start;
        const u8 prev = text_bytes[off - 1];
        if (prev == 0xCC || prev == 0xC3 || prev == 0x90) return true;
        if (off >= 3 && text_bytes[off - 3] == 0xC2 && text_bytes[off - 1] == 0x00) return true;
        return false;
    };

    auto looks_like_func_ptr = [&](u32 va) -> bool {
        const u8* p = pe.va_ptr(va, 1);
        if (!p || p[0] == 0xCC || p[0] == 0x90 || p[0] == 0x00) return false;
        if (!looks_like_prologue(pe, va) && !is_after_func_boundary(va)) return false;
        ZydisDecodedInstruction probe{};
        ZydisDecodedOperand pops[ZYDIS_MAX_OPERAND_COUNT]{};
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, p, text_end - va, &probe, pops))) {
            return false;
        }
        if (probe.mnemonic == ZYDIS_MNEMONIC_INT3 ||
            probe.mnemonic == ZYDIS_MNEMONIC_NOP ||
            probe.mnemonic == ZYDIS_MNEMONIC_HLT ||
            probe.mnemonic == ZYDIS_MNEMONIC_INVALID) {
            return false;
        }
        return true;
    };

    u32 rdata_ptrs = 0;
    for (const auto& s : pe.sections) {
        if (s.name != ".rdata" && s.name != ".data") continue;
        const u8* sb = pe.va_ptr(s.virtual_addr, s.raw_size);
        if (!sb) continue;
        for (u32 off = 0; off + 4 <= s.raw_size; off += 4) {
            u32 val = 0;
            std::memcpy(&val, sb + off, 4);
            if (pe.is_in_text(val) && looks_like_func_ptr(val)) {
                if (func_entries_sorted.insert(val).second) {
                    rdata_ptrs++;
                }
            }
        }
    }

    // Iteratively discover any CALL targets inside newly traced functions
    std::unordered_set<u32> all_funcs(func_entries_sorted.begin(), func_entries_sorted.end());
    std::queue<u32> discover_q;
    for (u32 f : func_entries_sorted) discover_q.push(f);
    std::unordered_set<u32> visited_insns;
    std::map<std::string, u64> mnemonic_counts;
    u64 total_insns = 0, decode_errors = 0, indirect_calls = 0, indirect_jmps = 0, switch_targets = 0;

    while (!discover_q.empty()) {
        u32 va = discover_q.front();
        discover_q.pop();
        while (pe.is_in_text(va)) {
            if (!visited_insns.insert(va).second) break;
            const u8* p = pe.va_ptr(va, 1);
            if (!p) break;
            ZydisDecodedInstruction insn{};
            ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT]{};
            if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, p, text_end - va, &insn, ops))) {
                decode_errors++;
                break;
            }
            total_insns++;
            const char* mname = ZydisMnemonicGetString(insn.mnemonic);
            mnemonic_counts[mname ? mname : "?"]++;
            const u32 next_va = va + insn.length;

            if (insn.mnemonic == ZYDIS_MNEMONIC_CALL) {
                if (ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    ZyanU64 t64 = 0;
                    ZydisCalcAbsoluteAddress(&insn, &ops[0], va, &t64);
                    const u32 t = static_cast<u32>(t64);
                    if (pe.is_in_text(t) && all_funcs.insert(t).second) {
                        func_entries_sorted.insert(t);
                        discover_q.push(t);
                    }
                } else {
                    indirect_calls++;
                }
                va = next_va;
                continue;
            }
            if (insn.mnemonic == ZYDIS_MNEMONIC_RET || insn.mnemonic == ZYDIS_MNEMONIC_INT3) break;
            if (insn.mnemonic == ZYDIS_MNEMONIC_JMP) {
                if (ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    ZyanU64 t64 = 0;
                    ZydisCalcAbsoluteAddress(&insn, &ops[0], va, &t64);
                    if (pe.is_in_text(static_cast<u32>(t64))) discover_q.push(static_cast<u32>(t64));
                } else {
                    indirect_jmps++;
                    if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[0].mem.scale == 4 && ops[0].mem.disp.has_displacement) {
                        const u32 tbl = static_cast<u32>(ops[0].mem.disp.value);
                        for (u32 idx = 0; idx < 256; ++idx) {
                            u32 jt = 0;
                            if (!pe.read_u32(tbl + idx * 4, jt) || !pe.is_in_text(jt)) break;
                            discover_q.push(jt);
                            switch_targets++;
                        }
                    }
                }
                break;
            }
            if (insn.meta.category == ZYDIS_CATEGORY_COND_BR ||
                insn.mnemonic == ZYDIS_MNEMONIC_JECXZ || insn.mnemonic == ZYDIS_MNEMONIC_LOOPNE) {
                if (ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    ZyanU64 t64 = 0;
                    ZydisCalcAbsoluteAddress(&insn, &ops[0], va, &t64);
                    if (pe.is_in_text(static_cast<u32>(t64))) discover_q.push(static_cast<u32>(t64));
                }
            }
            // Recover callback / function pointers loaded via MOV/PUSH imm32
            if (insn.mnemonic == ZYDIS_MNEMONIC_MOV || insn.mnemonic == ZYDIS_MNEMONIC_PUSH) {
                for (u8 oi = 0; oi < insn.operand_count_visible; ++oi) {
                    if (ops[oi].type == ZYDIS_OPERAND_TYPE_IMMEDIATE && ops[oi].size == 32) {
                        const u32 imm = static_cast<u32>(ops[oi].imm.value.u);
                        if (pe.is_in_text(imm)) {
                            ZydisDecodedInstruction probe{};
                            ZydisDecodedOperand pops[ZYDIS_MAX_OPERAND_COUNT]{};
                            if (ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, pe.va_ptr(imm, 1), text_end - imm, &probe, pops)) &&
                                (looks_like_prologue(pe, imm) ||
                                 probe.mnemonic == ZYDIS_MNEMONIC_PUSH ||
                                 probe.mnemonic == ZYDIS_MNEMONIC_MOV ||
                                 probe.mnemonic == ZYDIS_MNEMONIC_XOR ||
                                 probe.mnemonic == ZYDIS_MNEMONIC_CALL ||
                                 probe.mnemonic == ZYDIS_MNEMONIC_LEA)) {
                                if (all_funcs.insert(imm).second) {
                                    func_entries_sorted.insert(imm);
                                    discover_q.push(imm);
                                }
                            }
                        }
                    }
                }
            }
            va = next_va;
        }
    }

    if (mode == "--analyze") {
        std::printf("=== hod3-recomp PE Analysis ===\n");
        std::printf("ImageBase: 0x%08X  Entry: 0x%08X  .text: 0x%08X..0x%08X (%u bytes)\n",
                    pe.image_base, pe.entry_va, text_start, text_end, pe.text_sec.raw_size);
        std::printf("Functions discovered: %zu (%u from .rdata/.data pointers)\n",
                    func_entries_sorted.size(), rdata_ptrs);
        std::printf("Decoded instructions: %llu  Unique mnemonics: %zu  Decode errors: %llu\n",
                    static_cast<unsigned long long>(total_insns),
                    mnemonic_counts.size(),
                    static_cast<unsigned long long>(decode_errors));
        std::printf("Indirect CALLs: %llu  Indirect JMPs: %llu  Switch targets recovered: %llu\n",
                    static_cast<unsigned long long>(indirect_calls),
                    static_cast<unsigned long long>(indirect_jmps),
                    static_cast<unsigned long long>(switch_targets));
        return 0;
    }

    // ── Emit C++20 Recompiled Code ───────────────────────────────────────────
    std::error_code ec;
    fs::create_directories(out_dir, ec);

    // Emit header
    {
        std::ofstream hdr(out_dir / "recomp_funcs.h", std::ios::trunc);
        hdr << "#pragma once\n#include \"recomp/recomp_cpu.h\"\nnamespace hotd3::recomp {\n"
            << "void register_all_recomp_functions(RecompEnv& env);\n"
            << "static constexpr u32 kRecompEntryVa = " << hex32(pe.entry_va) << ";\n"
            << "static constexpr u32 kRecompTextStart = " << hex32(text_start) << ";\n"
            << "static constexpr u32 kRecompTextEnd = " << hex32(text_end) << ";\n";
        for (u32 fva : func_entries_sorted) {
            char line[64];
            std::snprintf(line, sizeof(line), "void fn_%08X(RecompEnv& e);\n", fva);
            hdr << line;
        }
        hdr << "} // namespace hotd3::recomp\n";
    }

    // Partition functions across N shards
    auto write_if_changed = [](const fs::path& path, const std::string& content) {
        if (fs::exists(path)) {
            std::ifstream cur(path, std::ios::binary);
            std::string existing((std::istreambuf_iterator<char>(cur)), std::istreambuf_iterator<char>());
            if (existing == content) return;
        }
        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    };

    std::vector<u32> func_vec(func_entries_sorted.begin(), func_entries_sorted.end());
    std::set<std::string> unhandled_mnemonics;
    const size_t per_shard = (func_vec.size() + shard_count - 1) / shard_count;

    for (int s = 0; s < shard_count; ++s) {
        const size_t begin_idx = static_cast<size_t>(s) * per_shard;
        const size_t end_idx = (std::min)(begin_idx + per_shard, func_vec.size());
        char fname[64];
        std::snprintf(fname, sizeof(fname), "recomp_part_%02d.cpp", s);

        std::ostringstream ss;
        ss << "#include \"recomp_funcs.h\"\n#include \"recomp/recomp_ops.h\"\n#include <utility>\n\n"
           << "namespace hotd3::recomp {\n\n";
        for (size_t i = begin_idx; i < end_idx; ++i) {
            const u32 fva = func_vec[i];
            RecoveredFunc rfn = trace_function(pe, decoder, fva, all_funcs);

            // Collect direct _setjmp3 (0x00535088) return sites inside this function
            std::vector<u32> sj_sites;
            for (const auto& [iva, ri] : rfn.insns) {
                if (ri.insn.mnemonic == ZYDIS_MNEMONIC_CALL &&
                    ri.ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    ZyanU64 t64 = 0;
                    ZydisCalcAbsoluteAddress(&ri.insn, &ri.ops[0], iva, &t64);
                    if (static_cast<u32>(t64) == 0x00535088u) {
                        sj_sites.push_back(iva + ri.insn.length);
                    }
                }
            }

            char fhdr[160];
            std::snprintf(fhdr, sizeof(fhdr),
                          "void fn_%08X(RecompEnv& e) {\n    RecompCallGuard _rg(e, 0x%08Xu);\n    if (!_rg.ok) return;\n",
                          fva, fva);
            ss << fhdr;
            if (!sj_sites.empty()) {
                ss << "    u32 _sj_target = 0;\n";
                for (u32 rva : sj_sites) {
                    char line[96];
                    std::snprintf(line, sizeof(line), "    u32 _sj_buf_%08X = 0, _sj_esp_%08X = 0;\n", rva, rva);
                    ss << line;
                }
                ss << "    for (;;) { try {\n    switch (_sj_target) {\n";
                for (u32 rva : sj_sites) {
                    char line[80];
                    std::snprintf(line, sizeof(line), "        case 0x%08Xu: goto L_sj_%08X;\n", rva, rva);
                    ss << line;
                }
                ss << "        default: break;\n    }\n";
            }
            if (!rfn.insns.empty() && rfn.insns.begin()->first != fva && rfn.insns.count(fva)) {
                ss << "    goto L_entry;\n";
            }
            for (const auto& [iva, ri] : rfn.insns) {
                emit_insn(ss, ri, rfn, all_funcs, unhandled_mnemonics);
            }
            if (!sj_sites.empty()) {
                ss << "    return;\n    } catch (const GuestLongjmp& _lj) {\n";
                for (u32 rva : sj_sites) {
                    char line[160];
                    std::snprintf(line, sizeof(line),
                                  "        if (_lj.jmp_buf_va == _sj_buf_%08X && _lj.saved_esp == _sj_esp_%08X) { _sj_target = 0x%08Xu; continue; }\n",
                                  rva, rva, rva);
                    ss << line;
                }
                ss << "        throw;\n    } }\n";
            }
            ss << "}\n\n";
        }
        ss << "} // namespace hotd3::recomp\n";
        write_if_changed(out_dir / fname, ss.str());
    }

    // Emit dispatch table registration
    {
        std::ofstream disp(out_dir / "recomp_dispatch.cpp", std::ios::trunc);
        disp << "#include \"recomp_funcs.h\"\n\nnamespace hotd3::recomp {\n\n"
             << "void register_all_recomp_functions(RecompEnv& env) {\n"
             << "    env.register_text_range(" << hex32(text_start) << ", " << hex32(text_end) << ");\n";
        for (u32 fva : func_vec) {
            char line[96];
            std::snprintf(line, sizeof(line), "    env.register_function(0x%08Xu, fn_%08X);\n", fva, fva);
            disp << line;
        }
        disp << "}\n\n} // namespace hotd3::recomp\n";
    }

    std::printf("[hod3-recomp] Emitted %zu functions across %d shards into %s\n",
                func_vec.size(), shard_count, out_dir.string().c_str());
    if (!unhandled_mnemonics.empty()) {
        std::printf("[hod3-recomp] Unhandled mnemonics (%zu):", unhandled_mnemonics.size());
        for (const auto& m : unhandled_mnemonics) std::printf(" %s", m.c_str());
        std::printf("\n");
    } else {
        std::printf("[hod3-recomp] 100%% of discovered instructions lowered with 0 unhandled mnemonics!\n");
    }
    return 0;
}
