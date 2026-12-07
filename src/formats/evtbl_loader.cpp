// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "formats/evtbl_loader.h"
#include <cmath>
#include <cstring>
#include <fstream>

namespace hotd3::formats {

namespace {

inline u32 read_le32(const u8* p) {
    return static_cast<u32>(p[0]) |
           (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}

inline f32 read_f32(const u8* p) {
    f32 v = 0.0f;
    std::memcpy(&v, p, sizeof(f32));
    return v;
}

} // namespace

bool EvtblData::load_from_file(const std::filesystem::path& path) {
    raw_.clear();
    section_offsets_.clear();

    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return false;
    const auto sz = static_cast<size_t>(ifs.tellg());
    if (sz < 0x40) return false;
    ifs.seekg(0, std::ios::beg);
    raw_.resize(sz);
    ifs.read(reinterpret_cast<char*>(raw_.data()), static_cast<std::streamsize>(sz));

    // Top-level header holds 7 section offsets at 0x00..0x18
    for (u32 i = 0; i < 7; ++i) {
        const u32 off = read_le32(raw_.data() + i * 4);
        if (off >= sz) return false;
        section_offsets_.push_back(off);
    }
    return true;
}

EvtblChapterInfo EvtblData::parse_chapter(u32 chapter_idx) const {
    EvtblChapterInfo info{};
    info.chapter_index = chapter_idx;
    if (chapter_idx >= section_offsets_.size()) return info;

    const u32 sec_start = section_offsets_[chapter_idx];
    const u32 sec_end = (chapter_idx + 1 < section_offsets_.size())
        ? section_offsets_[chapter_idx + 1]
        : static_cast<u32>(raw_.size());
    if (sec_start >= sec_end || sec_end > raw_.size()) return info;

    info.table_offset = sec_start;

    // Parse Path A and optional Path B area pointer lists separated by 0xFFFFFFFF
    bool in_path_b = false;
    for (u32 p = sec_start; p + 4 <= sec_end && p < sec_start + 128; p += 4) {
        const u32 v = read_le32(raw_.data() + p);
        if (v == 0xFFFFFFFFu) {
            if (!in_path_b && !info.path_a_areas.empty()) {
                in_path_b = true;
                continue;
            }
            break;
        }
        if (v == 0xFFFFFFFEu) break;
        if (v > sec_start && v < sec_end) {
            if (!in_path_b) {
                info.path_a_areas.push_back(v);
            } else {
                info.path_b_areas.push_back(v);
            }
        } else {
            break;
        }
    }

    // Scan section for (curve_id, marker=3) timeline triggers and spatial float triples
    for (u32 p = sec_start; p + 12 <= sec_end; p += 4) {
        const u32 tag = read_le32(raw_.data() + p);
        const u16 lo = static_cast<u16>(tag & 0xFFFFu);
        const u16 hi = static_cast<u16>((tag >> 16) & 0xFFFFu);
        if (lo == 3 && hi > 0 && hi < 512) {
            const u32 frame = read_le32(raw_.data() + p + 4);
            const u32 op    = read_le32(raw_.data() + p + 8);
            if (frame <= 10000 && op <= 255) {
                info.triggers.push_back({hi, frame, op});
            }
        }
    }

    for (u32 p = sec_start; p + 12 <= sec_end; p += 4) {
        const f32 x = read_f32(raw_.data() + p);
        const f32 y = read_f32(raw_.data() + p + 4);
        const f32 z = read_f32(raw_.data() + p + 8);
        if (std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
            std::fabs(x) > 0.05f && std::fabs(x) < 300.0f &&
            std::fabs(y) < 100.0f &&
            std::fabs(z) > 0.05f && std::fabs(z) < 500.0f) {
            info.spawn_offsets.push_back({x, y, z});
            if (info.spawn_offsets.size() >= 64) break;
        }
    }

    return info;
}

} // namespace hotd3::formats
