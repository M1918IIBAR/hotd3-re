// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "formats/xmx_loader.h"
#include "formats/afs_archive.h"
#include <fstream>
#include <cstring>
#include <cstdlib>
#include <iostream>
#include <algorithm>
#include <unordered_map>

namespace hotd3::formats {

namespace {

#pragma pack(push, 1)
struct XmxHeader {
    char magic[8];     // "LDMXXOBX" (XMDL XBOX)
    u32 version;
    u32 total_size;
    char submagic[4];  // "LEDM" (MDEL)
};
#pragma pack(pop)

// Direct3D 8 FVF flags used in Chihiro/Xbox XMX vertex streams
constexpr u32 kFvfXyz      = 0x002;
constexpr u32 kFvfNormal   = 0x010;
constexpr u32 kFvfDiffuse  = 0x040;
constexpr u32 kFvfSpecular = 0x080;
constexpr u32 kFvfTexMask  = 0xF00;

inline u32 read_u32(const u8* p) {
    u32 v = 0;
    std::memcpy(&v, p, sizeof(u32));
    return v;
}

inline u16 read_u16(const u8* p) {
    u16 v = 0;
    std::memcpy(&v, p, sizeof(u16));
    return v;
}

inline f32 read_f32(const u8* p) {
    f32 v = 0.0f;
    std::memcpy(&v, p, sizeof(f32));
    return v;
}

// Convert a D3D8 triangle strip index buffer into a triangle list,
// preserving winding order and discarding degenerate triangles.
void append_strip_as_triangles(const u16* strip, u32 index_count, u32 vertex_base,
                               std::vector<u32>& out_indices) {
    if (index_count < 3) return;

    for (u32 i = 0; i + 2 < index_count; ++i) {
        u16 i0 = strip[i];
        u16 i1 = strip[i + 1];
        u16 i2 = strip[i + 2];

        // Skip degenerate restart triangles
        if (i0 == i1 || i1 == i2 || i0 == i2) {
            continue;
        }

        // Alternate winding on odd triangles
        if ((i & 1) == 0) {
            out_indices.push_back(vertex_base + i0);
            out_indices.push_back(vertex_base + i1);
            out_indices.push_back(vertex_base + i2);
        } else {
            out_indices.push_back(vertex_base + i0);
            out_indices.push_back(vertex_base + i2);
            out_indices.push_back(vertex_base + i1);
        }
    }
}

} // namespace

ParsedModel XmxLoader::load_from_memory(const u8* data, size_t size) {
    ParsedModel model{};
    if (!data || size < sizeof(XmxHeader)) {
        std::cerr << "[XmxLoader] File too small for XMX header\n";
        return model;
    }

    const auto* header = reinterpret_cast<const XmxHeader*>(data);
    if (std::memcmp(header->magic, "LDMXXOBX", 8) != 0) {
        std::cerr << "[XmxLoader] Invalid XMX magic\n";
        return model;
    }

    // Scan RTAM material table (0xE8-byte records) + MNXT strings to map VPRG submesh
    // relative offsets -> paired MDL.AFS ZIP local header offsets.
    constexpr size_t kLedmBase = 0x10;
    constexpr size_t kRtamRecordSize = 0xE8;
    constexpr size_t kVprgRecordSize = 0x48;

    std::unordered_map<u32, u32> vprg_to_zip_offset;
    for (size_t rpos = kLedmBase; rpos + 4 + kRtamRecordSize <= size; rpos += 4) {
        if (std::memcmp(data + rpos, "RTAM", 4) != 0) continue;

        size_t mnxt_pos = size;
        for (size_t m = rpos + 4; m + 4 <= size; m += 4) {
            if (std::memcmp(data + m, "MNXT", 4) == 0 || std::memcmp(data + m, "VPRG", 4) == 0) {
                mnxt_pos = m;
                break;
            }
        }

        for (size_t rec = rpos + 4; rec + kRtamRecordSize <= mnxt_pos; rec += kRtamRecordSize) {
            const u32 vprg_rel = read_u32(data + rec + 0x7C);
            const u32 tx_rel   = read_u32(data + rec + 0x90);
            if (tx_rel == 0 || kLedmBase + tx_rel >= size) continue;

            const char* str = reinterpret_cast<const char*>(data + kLedmBase + tx_rel);
            const size_t max_len = size - (kLedmBase + tx_rel);
            size_t len = 0;
            while (len < max_len && str[len] != '\0') ++len;
            std::string tex_ref(str, len);

            // Format: d:\FS\<zip>.zip/:<hex_offset>,<hex_comp>.dds
            auto colon_pos = tex_ref.find("/:");
            if (colon_pos != std::string::npos) {
                const char* hex_start = tex_ref.c_str() + colon_pos + 2;
                char* end_ptr = nullptr;
                unsigned long raw_off = std::strtoul(hex_start, &end_ptr, 16);
                if (end_ptr != hex_start && raw_off >= 4) {
                    vprg_to_zip_offset[vprg_rel] = static_cast<u32>(raw_off - 4);
                }
            }
        }
        break;
    }

    for (size_t pos = kLedmBase; pos + 4 + kVprgRecordSize <= size; pos += 4) {
        if (std::memcmp(data + pos, "VPRG", 4) != 0) {
            continue;
        }

        const u32 first_xtrv_rel = read_u32(data + pos + 4 + 0x10);
        const size_t first_xtrv_abs = kLedmBase + first_xtrv_rel;
        if (first_xtrv_abs <= pos + 4 || first_xtrv_abs > size) {
            continue;
        }

        for (size_t rec = pos + 4; rec + kVprgRecordSize <= first_xtrv_abs; rec += kVprgRecordSize) {
            const u8* vp = data + rec;
            u32 vertex_count  = read_u32(vp + 0x08);
            u32 xtrv_rel      = read_u32(vp + 0x10);
            u32 fvf           = read_u32(vp + 0x28);
            u32 vertex_stride = read_u32(vp + 0x2C);
            u32 xdni_rel      = read_u32(vp + 0x40);
            u32 index_count   = read_u32(vp + 0x44);

            if (vertex_count == 0 || vertex_stride < 12 || vertex_stride > 128) {
                continue;
            }

            size_t vtx_offset = kLedmBase + xtrv_rel;
            size_t vtx_bytes  = static_cast<size_t>(vertex_count) * vertex_stride;
            if (vtx_offset + vtx_bytes > size) {
                std::cerr << "[XmxLoader] Vertex buffer extends past EOF\n";
                continue;
            }

            u32 vertex_base = static_cast<u32>(model.mesh.vertices.size());
            u32 index_base  = static_cast<u32>(model.mesh.indices.size());

            // Decode vertices according to D3D8 FVF and stride
            model.mesh.vertices.reserve(model.mesh.vertices.size() + vertex_count);
            for (u32 v = 0; v < vertex_count; ++v) {
                const u8* src = data + vtx_offset + static_cast<size_t>(v) * vertex_stride;
                Vertex vert{};
                vert.color = Color::white();
                size_t off = 0;

                if ((fvf == 0 || (fvf & kFvfXyz)) && off + 12 <= vertex_stride) {
                    vert.position.x = read_f32(src + off);
                    vert.position.y = read_f32(src + off + 4);
                    vert.position.z = read_f32(src + off + 8);
                    off += 12;
                }
                if ((fvf == 0 || (fvf & kFvfNormal)) && off + 12 <= vertex_stride) {
                    vert.normal.x = read_f32(src + off);
                    vert.normal.y = read_f32(src + off + 4);
                    vert.normal.z = read_f32(src + off + 8);
                    off += 12;
                } else {
                    vert.normal = { 0.0f, 1.0f, 0.0f };
                }
                if ((fvf & kFvfDiffuse) && off + 4 <= vertex_stride) {
                    // D3DCOLOR is BGRA in little-endian: B, G, R, A bytes
                    vert.color.b = src[off + 0] / 255.0f;
                    vert.color.g = src[off + 1] / 255.0f;
                    vert.color.r = src[off + 2] / 255.0f;
                    vert.color.a = src[off + 3] / 255.0f;
                    off += 4;
                }
                if ((fvf & kFvfSpecular) && off + 4 <= vertex_stride) {
                    off += 4;
                }
                if ((fvf == 0 || (fvf & kFvfTexMask) >= 0x100) && off + 8 <= vertex_stride) {
                    vert.texcoord.x = read_f32(src + off);
                    vert.texcoord.y = read_f32(src + off + 4);
                    off += 8;
                }

                model.mesh.vertices.push_back(vert);
            }

            // Decode XDNI index buffer (16-bit triangle strip)
            size_t idx_offset = kLedmBase + xdni_rel;
            size_t idx_bytes  = static_cast<size_t>(index_count) * sizeof(u16);
            if (index_count >= 3 && idx_offset + idx_bytes <= size) {
                std::vector<u16> strip(index_count);
                for (u32 i = 0; i < index_count; ++i) {
                    strip[i] = read_u16(data + idx_offset + static_cast<size_t>(i) * 2);
                }
                append_strip_as_triangles(strip.data(), index_count, vertex_base, model.mesh.indices);
            }

            XmxSubmesh sub{};
            sub.name          = "submesh_" + std::to_string(model.submeshes.size());
            sub.vertex_offset = vertex_base;
            sub.vertex_count  = vertex_count;
            sub.index_offset  = index_base;
            sub.index_count   = static_cast<u32>(model.mesh.indices.size()) - index_base;
            const u32 rec_rel = static_cast<u32>(rec - kLedmBase);
            auto zip_it = vprg_to_zip_offset.find(rec_rel);
            if (zip_it != vprg_to_zip_offset.end()) {
                sub.texture_zip_offset = zip_it->second;
            }
            model.submeshes.push_back(std::move(sub));
        }

        // Advance past this VPRG submesh header table
        pos = first_xtrv_abs - 4;
    }

    model.is_valid = !model.mesh.vertices.empty();
    return model;
}

ParsedModel XmxLoader::load_from_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        std::cerr << "[XmxLoader] Failed to open: " << path << "\n";
        return {};
    }

    auto size = static_cast<size_t>(file.tellg());
    file.seekg(0, std::ios::beg);

    std::vector<u8> buffer(size);
    file.read(reinterpret_cast<char*>(buffer.data()), size);

    return load_from_memory(buffer.data(), size);
}

void XmxLoader::resolve_mdl_textures(const std::filesystem::path& mdl_afs_path,
                                     u32 texture_afs_entry_index,
                                     ParsedModel& model) {
    if (!model.is_valid || model.submeshes.empty()) return;

    AfsArchive afs;
    if (!afs.open(mdl_afs_path)) return;
    auto zip = afs.read_entry(texture_afs_entry_index);
    if (zip.size() < 30) return;

    for (auto& sub : model.submeshes) {
        if (sub.texture_zip_offset == 0xFFFFFFFFu) continue;
        const size_t h = sub.texture_zip_offset;
        if (h + 30 > zip.size()) continue;
        // Verify PK\x03\x04 local file header signature
        if (zip[h] == 'P' && zip[h + 1] == 'K' && zip[h + 2] == 3 && zip[h + 3] == 4) {
            const u16 nlen = read_u16(zip.data() + h + 26);
            if (h + 30 + nlen <= zip.size() && nlen > 0) {
                std::string fname(reinterpret_cast<const char*>(zip.data() + h + 30), nlen);
                // Strip any path prefix inside ZIP
                auto slash = fname.find_last_of("/\\");
                if (slash != std::string::npos) {
                    fname = fname.substr(slash + 1);
                }
                sub.texture_name = std::move(fname);
            }
        }
    }
}

std::vector<XmxTextureGroup> XmxLoader::group_by_texture(const ParsedModel& model) {
    std::vector<XmxTextureGroup> groups;
    std::unordered_map<std::string, size_t> tex_to_group;

    if (!model.is_valid || model.submeshes.empty()) return groups;

    for (const auto& sub : model.submeshes) {
        if (sub.index_count == 0 || sub.vertex_count == 0) continue;

        auto git = tex_to_group.find(sub.texture_name);
        size_t g_idx = 0;
        if (git == tex_to_group.end()) {
            g_idx = groups.size();
            tex_to_group[sub.texture_name] = g_idx;
            groups.push_back({sub.texture_name, {}});
        } else {
            g_idx = git->second;
        }

        auto& out_mesh = groups[g_idx].mesh;
        const u32 v_base = static_cast<u32>(out_mesh.vertices.size());
        out_mesh.vertices.insert(
            out_mesh.vertices.end(),
            model.mesh.vertices.begin() + static_cast<ptrdiff_t>(sub.vertex_offset),
            model.mesh.vertices.begin() + static_cast<ptrdiff_t>(sub.vertex_offset + sub.vertex_count));

        out_mesh.indices.reserve(out_mesh.indices.size() + sub.index_count);
        for (u32 i = 0; i < sub.index_count; ++i) {
            const u32 orig_idx = model.mesh.indices[sub.index_offset + i];
            const u32 local_idx = (orig_idx >= sub.vertex_offset) ? (orig_idx - sub.vertex_offset) : 0;
            out_mesh.indices.push_back(v_base + local_idx);
        }
    }

    return groups;
}

} // namespace hotd3::formats
