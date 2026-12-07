// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// EVTBL.BIN parser (chapter tables, branching routes, timeline wave triggers)

#pragma once

#include "core/types.h"
#include <filesystem>
#include <vector>

namespace hotd3::formats {

struct EvtblWaveTrigger {
    u16 curve_id = 0;
    u32 frame    = 0;
    u32 event_op = 0;
};

struct EvtblChapterInfo {
    u32 chapter_index = 0;
    u32 table_offset  = 0;
    std::vector<u32> path_a_areas;
    std::vector<u32> path_b_areas;
    std::vector<EvtblWaveTrigger> triggers;
    std::vector<Vec3> spawn_offsets;
};

class EvtblData {
public:
    bool load_from_file(const std::filesystem::path& path);
    bool is_loaded() const { return !raw_.empty(); }

    u32 section_count() const { return static_cast<u32>(section_offsets_.size()); }
    EvtblChapterInfo parse_chapter(u32 chapter_idx) const;

private:
    std::vector<u8> raw_;
    std::vector<u32> section_offsets_;
};

} // namespace hotd3::formats
