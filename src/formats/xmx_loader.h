// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sega Chihiro / Xbox Model (.xmx) geometry parser

#pragma once

#include "core/types.h"
#include "render/renderer.h"
#include <filesystem>
#include <vector>
#include <string>

namespace hotd3::formats {

struct XmxSubmesh {
    std::string name;
    u32 vertex_offset = 0;
    u32 vertex_count = 0;
    u32 index_offset = 0;
    u32 index_count = 0;
    u32 material_id = 0;
    u32 texture_zip_offset = 0xFFFFFFFFu; // Offset of PK\x03\x04 local header inside paired MDL.AFS ZIP
    std::string texture_name;             // Resolved .dds filename (e.g. "h_st1_tesuri_M.dds")
};

struct XmxTextureGroup {
    std::string texture_name;
    MeshData mesh;
};

struct ParsedModel {
    MeshData mesh;
    std::vector<XmxSubmesh> submeshes;
    bool is_valid = false;
};

class XmxLoader {
public:
    static ParsedModel load_from_memory(const u8* data, size_t size);
    static ParsedModel load_from_file(const std::string& path);

    // Resolve MNXT ZIP offsets inside a paired MDL.AFS ZIP archive to actual .dds filenames.
    static void resolve_mdl_textures(const std::filesystem::path& mdl_afs_path,
                                     u32 texture_afs_entry_index,
                                     ParsedModel& model);

    // Group submeshes that share the same texture_name into compact draw batches.
    static std::vector<XmxTextureGroup> group_by_texture(const ParsedModel& model);
};

} // namespace hotd3::formats
