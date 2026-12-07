// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scene/scene_manager.h"
#include "render/renderer.h"
#include "render/common/vertex.h"
#include "formats/format_registry.h"
#include "formats/xmx_loader.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <unordered_map>

namespace hotd3 {

SceneManager::SceneManager() = default;

SceneManager::~SceneManager() {
    shutdown();
}

bool SceneManager::init() {
    std::printf("[Scene] Initializing scene manager...\n");
    initialized_ = true;
    return true;
}

void SceneManager::shutdown() {
    if (!initialized_) return;
    rail_waypoints_.clear();
    wave_stops_.clear();
    stage_batches_.clear();
    stage_textures_.clear();
    std::printf("[Scene] Scene manager shutdown complete\n");
    initialized_ = false;
}

void SceneManager::set_data_paths(const std::filesystem::path& game_data_path,
                                  const std::filesystem::path& extracted_path) {
    game_data_path_ = game_data_path;
    extracted_path_ = extracted_path;

    const auto evtbl_path = game_data_path_ / "fs" / "EVTBL.BIN";
    if (std::filesystem::exists(evtbl_path)) {
        evtbl_loaded_ = evtbl_.load_from_file(evtbl_path);
        if (evtbl_loaded_) {
            std::printf("[Scene] Loaded EVTBL.BIN (%u sections)\n", evtbl_.section_count());
        }
    }
}

void SceneManager::unload_stage_geometry(IRenderer* renderer) {
    if (renderer) {
        for (const auto& b : stage_batches_) {
            if (b.mesh.valid()) renderer->destroy_mesh(b.mesh);
        }
        for (auto th : stage_textures_) {
            if (th.valid()) renderer->destroy_texture(th);
        }
    }
    stage_batches_.clear();
    stage_textures_.clear();
    has_loaded_geometry_ = false;
}

void SceneManager::load_chapter(ChapterId chapter, bool use_path_b) {
    current_chapter_ = chapter;
    use_path_b_ = use_path_b;
    rail_progress_ = 0.0f;
    fcv_time_ = 0.0f;
    current_wave_ = 0;
    base_camera_pos_       = { 0.0f, 1.6f, 6.5f };
    base_camera_target_    = { 0.0f, 1.6f, 16.5f };
    current_camera_pos_    = base_camera_pos_;
    current_camera_target_ = base_camera_target_;

    // Query EVTBL.BIN chapter script metadata (section 0 maps Chapter 1, etc.)
    if (evtbl_loaded_) {
        const u32 ch_num = static_cast<u32>(chapter);
        const u32 ev_idx = (ch_num > 0) ? (ch_num - 1) : 0;
        evtbl_chapter_ = evtbl_.parse_chapter(ev_idx);
        std::printf("[Scene] EVTBL Ch%u (idx=%u): %zu PathA areas, %zu PathB areas, %zu triggers\n",
                    ch_num, ev_idx,
                    evtbl_chapter_.path_a_areas.size(),
                    evtbl_chapter_.path_b_areas.size(),
                    evtbl_chapter_.triggers.size());
    }

    // Load chapter FCV camera curve entry
    stage_fcv_ = {};
    if (!extracted_path_.empty()) {
        static constexpr u32 kChapterFcvEntry[] = { 10, 15, 1, 2, 12, 16 };
        const u32 idx = (std::min)(static_cast<u32>(chapter), 5u);
        const auto fcv_path = extracted_path_ / "FCV" / ("entry_" + std::to_string(kChapterFcvEntry[idx]));
        if (std::filesystem::exists(fcv_path)) {
            stage_fcv_ = formats::FcvLoader::load_from_file(fcv_path);
            if (stage_fcv_.is_valid) {
                std::printf("[Scene] Loaded %s (%zu FCV curves)\n",
                            fcv_path.filename().string().c_str(), stage_fcv_.curves.size());
            }
        }
    }

    std::printf("[Scene] Loaded Chapter %u (path=%c)\n",
                static_cast<u32>(chapter), use_path_b_ ? 'B' : 'A');

    wave_stops_ = { 9.0f, 14.5f, 19.5f };

    rail_waypoints_.clear();
    rail_waypoints_.push_back({ { 0.0f, 1.6f, 6.5f },  { 0.0f, 1.6f, 16.5f }, 60.0f, 1.0f });
    rail_waypoints_.push_back({ { 0.0f, 1.6f, 14.5f }, { 0.0f, 1.6f, 24.5f }, 60.0f, 1.2f });
    rail_waypoints_.push_back({ { 0.0f, 1.6f, 19.5f }, { 0.0f, 1.6f, 29.5f }, 65.0f, 1.5f });
}

void SceneManager::advance_camera_rail(f32 delta) {
    rail_progress_ += delta;
    fcv_time_ += delta;

    const f32 target_z = (current_wave_ < wave_stops_.size())
        ? wave_stops_[current_wave_]
        : 21.5f;

    if (base_camera_pos_.z < target_z) {
        f32 step = (std::min)(delta * 2.5f, target_z - base_camera_pos_.z);
        base_camera_pos_.z += step;
        base_camera_target_.z += step;
    }

    current_camera_pos_ = base_camera_pos_;
    current_camera_target_ = base_camera_target_;

    // Apply bounded FCV camera micro-motion & head-turn look-ahead from FCV.AFS
    if (stage_fcv_.is_valid && !stage_fcv_.curves.empty()) {
        const auto& curve = stage_fcv_.curves[0];
        const f32 dur = curve.end_time();
        if (dur > 0.05f) {
            const f32 t = std::fmod(fcv_time_, dur);
            Vec3 pos0{}, pos{};
            if (curve.sample_position(curve.start_time(), pos0) && curve.sample_position(t, pos)) {
                const f32 dx = std::clamp((pos.x - pos0.x) * 0.15f, -0.35f, 0.35f);
                const f32 dy = std::clamp((pos.y - pos0.y) * 0.08f, -0.18f, 0.18f);
                current_camera_pos_.x += dx;
                current_camera_pos_.y += dy;
                current_camera_target_.x += dx * 1.4f;
                current_camera_target_.y += dy * 0.8f;
            }
        }
    }
}

bool SceneManager::has_reached_wave_stop() const {
    if (current_wave_ >= wave_stops_.size()) return true;
    return current_camera_pos_.z >= wave_stops_[current_wave_] - 0.05f;
}

void SceneManager::advance_to_next_wave() {
    current_wave_++;
}

void SceneManager::update(f64 dt) {
    if (!initialized_) return;
    advance_camera_rail(static_cast<f32>(dt));
}

namespace {

void append_colored_box(MeshData& mesh, const Vec3& center, const Vec3& half_extents, const Color& col) {
    const u32 base = static_cast<u32>(mesh.vertices.size());
    const f32 x0 = center.x - half_extents.x, x1 = center.x + half_extents.x;
    const f32 y0 = center.y - half_extents.y, y1 = center.y + half_extents.y;
    const f32 z0 = center.z - half_extents.z, z1 = center.z + half_extents.z;

    const Color dark{col.r * 0.72f, col.g * 0.72f, col.b * 0.72f, col.a};
    const Color top{std::min(col.r * 1.15f, 1.0f), std::min(col.g * 1.15f, 1.0f), std::min(col.b * 1.15f, 1.0f), col.a};

    // 24 vertices (4 per face, outward normals)
    const Vertex verts[24] = {
        // Front (-Z)
        {{x0, y0, z0}, {0, 0, -1}, {0, 1}, col},  {{x0, y1, z0}, {0, 0, -1}, {0, 0}, top},
        {{x1, y1, z0}, {0, 0, -1}, {1, 0}, top},  {{x1, y0, z0}, {0, 0, -1}, {1, 1}, col},
        // Back (+Z)
        {{x1, y0, z1}, {0, 0,  1}, {0, 1}, dark}, {{x1, y1, z1}, {0, 0,  1}, {0, 0}, col},
        {{x0, y1, z1}, {0, 0,  1}, {1, 0}, col},  {{x0, y0, z1}, {0, 0,  1}, {1, 1}, dark},
        // Left (-X)
        {{x0, y0, z1}, {-1, 0, 0}, {0, 1}, dark}, {{x0, y1, z1}, {-1, 0, 0}, {0, 0}, col},
        {{x0, y1, z0}, {-1, 0, 0}, {1, 0}, col},  {{x0, y0, z0}, {-1, 0, 0}, {1, 1}, dark},
        // Right (+X)
        {{x1, y0, z0}, { 1, 0, 0}, {0, 1}, dark}, {{x1, y1, z0}, { 1, 0, 0}, {0, 0}, col},
        {{x1, y1, z1}, { 1, 0, 0}, {1, 0}, col},  {{x1, y0, z1}, { 1, 0, 0}, {1, 1}, dark},
        // Top (+Y)
        {{x0, y1, z0}, {0,  1, 0}, {0, 1}, top},  {{x0, y1, z1}, {0,  1, 0}, {0, 0}, top},
        {{x1, y1, z1}, {0,  1, 0}, {1, 0}, top},  {{x1, y1, z0}, {0,  1, 0}, {1, 1}, top},
        // Bottom (-Y)
        {{x0, y0, z1}, {0, -1, 0}, {0, 1}, dark}, {{x0, y0, z0}, {0, -1, 0}, {0, 0}, dark},
        {{x1, y0, z0}, {0, -1, 0}, {1, 0}, dark}, {{x1, y0, z1}, {0, -1, 0}, {1, 1}, dark},
    };
    for (const auto& v : verts) mesh.vertices.push_back(v);

    for (u32 f = 0; f < 6; ++f) {
        const u32 fb = base + f * 4;
        mesh.indices.push_back(fb + 0);
        mesh.indices.push_back(fb + 1);
        mesh.indices.push_back(fb + 2);
        mesh.indices.push_back(fb + 0);
        mesh.indices.push_back(fb + 2);
        mesh.indices.push_back(fb + 3);
    }
}

} // namespace

void SceneManager::load_stage_geometry(IRenderer* renderer, const std::filesystem::path& extracted_path) {
    if (!renderer) return;
    if (has_loaded_geometry_ && loaded_geometry_chapter_ == current_chapter_) {
        return;
    }
    unload_stage_geometry(renderer);

    bool loaded_xmx = false;
    if (!extracted_path.empty()) {
        namespace fs = std::filesystem;
        const fs::path mdl_afs = extracted_path.parent_path() / "game_data" / "fs" / "MDL.AFS";
        struct StageFileSpec {
            fs::path xmx_path;
            u32 tex_afs_entry;
            fs::path tex_dir;
        };

        std::vector<StageFileSpec> stage_files;
        switch (current_chapter_) {
            case ChapterId::Chapter0_Flashback:
            case ChapterId::Chapter1_Entrance:
                stage_files.push_back({ extracted_path / "MDL" / "entry_29" / "st1_h_buildhall.xmx",     28, extracted_path / "MDL" / "entry_28" });
                stage_files.push_back({ extracted_path / "MDL" / "entry_29" / "st1_h_buildhall_in.xmx",  28, extracted_path / "MDL" / "entry_28" });
                stage_files.push_back({ extracted_path / "MDL" / "entry_23" / "st1_h_buildhall_out.xmx", 22, extracted_path / "MDL" / "entry_22" });
                break;

            case ChapterId::Chapter2_InfoSystems:
                if (!use_path_b_) {
                    stage_files.push_back({ extracted_path / "MDL" / "entry_39" / "st2_o_a_roka_01.xmx", 38, extracted_path / "MDL" / "entry_38" });
                    stage_files.push_back({ extracted_path / "MDL" / "entry_39" / "st2_o_a_roka_02.xmx", 38, extracted_path / "MDL" / "entry_38" });
                    stage_files.push_back({ extracted_path / "MDL" / "entry_37" / "st2_h_rouka.xmx",     36, extracted_path / "MDL" / "entry_36" });
                } else {
                    stage_files.push_back({ extracted_path / "MDL" / "entry_39" / "st2_h_rouka_bossmae_2.xmx", 38, extracted_path / "MDL" / "entry_38" });
                    stage_files.push_back({ extracted_path / "MDL" / "entry_43" / "st2_h_boss_rouka.xmx",      42, extracted_path / "MDL" / "entry_42" });
                    stage_files.push_back({ extracted_path / "MDL" / "entry_39" / "st2_h_boss_part2.xmx",      38, extracted_path / "MDL" / "entry_38" });
                }
                break;

            case ChapterId::Chapter3_BioPlant:
                if (!use_path_b_) {
                    stage_files.push_back({ extracted_path / "MDL" / "entry_45" / "st3_y_a_room1.xmx",      44, extracted_path / "MDL" / "entry_44" });
                    stage_files.push_back({ extracted_path / "MDL" / "entry_45" / "st3_y_a_plantroom1.xmx", 44, extracted_path / "MDL" / "entry_44" });
                } else {
                    stage_files.push_back({ extracted_path / "MDL" / "entry_47" / "st3_y_b_room1.xmx",      46, extracted_path / "MDL" / "entry_46" });
                    stage_files.push_back({ extracted_path / "MDL" / "entry_47" / "st3_y_b_plantroom1.xmx", 46, extracted_path / "MDL" / "entry_46" });
                }
                stage_files.push_back({ extracted_path / "MDL" / "entry_49" / "st3_y_bossroom_battle.xmx", 48, extracted_path / "MDL" / "entry_48" });
                break;

            case ChapterId::Chapter4_Underground:
                if (!use_path_b_) {
                    stage_files.push_back({ extracted_path / "MDL" / "entry_51" / "st4_k_a.xmx",   50, extracted_path / "MDL" / "entry_50" });
                    stage_files.push_back({ extracted_path / "MDL" / "entry_55" / "st4_k_c_a.xmx", 54, extracted_path / "MDL" / "entry_54" });
                } else {
                    stage_files.push_back({ extracted_path / "MDL" / "entry_59" / "st4_k_e.xmx",   58, extracted_path / "MDL" / "entry_58" });
                    stage_files.push_back({ extracted_path / "MDL" / "entry_61" / "st4_k_f.xmx",   60, extracted_path / "MDL" / "entry_60" });
                }
                break;

            case ChapterId::Chapter5_WheelOfFate:
            default:
                stage_files.push_back({ extracted_path / "MDL" / "entry_65" / "st5_start.xmx",      64, extracted_path / "MDL" / "entry_64" });
                stage_files.push_back({ extracted_path / "MDL" / "entry_67" / "st5_hall.xmx",       66, extracted_path / "MDL" / "entry_66" });
                stage_files.push_back({ extracted_path / "MDL" / "entry_67" / "st5_hall_next.xmx",  66, extracted_path / "MDL" / "entry_66" });
                stage_files.push_back({ extracted_path / "MDL" / "entry_73" / "st5_h_bossroom.xmx", 72, extracted_path / "MDL" / "entry_72" });
                break;
        }

        const bool is_ch1 = (current_chapter_ == ChapterId::Chapter0_Flashback ||
                             current_chapter_ == ChapterId::Chapter1_Entrance);
        f32 scale   = 0.08f;
        f32 center_x = 0.0f;
        f32 floor_y  = -9.0f;
        f32 front_z  = -1490.0f;
        bool computed_bounds = is_ch1;

        std::unordered_map<std::string, TextureHandle> tex_cache;

        for (const auto& spec : stage_files) {
            if (!fs::exists(spec.xmx_path)) continue;
            auto parsed = formats::XmxLoader::load_from_file(spec.xmx_path.string());
            if (!parsed.is_valid || parsed.mesh.vertices.empty() || parsed.mesh.indices.empty()) {
                continue;
            }

            if (fs::exists(mdl_afs)) {
                formats::XmxLoader::resolve_mdl_textures(mdl_afs, spec.tex_afs_entry, parsed);
            }

            if (!computed_bounds) {
                Vec3 bmin{ FLT_MAX, FLT_MAX, FLT_MAX };
                Vec3 bmax{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
                for (const auto& v : parsed.mesh.vertices) {
                    bmin.x = (std::min)(bmin.x, v.position.x);
                    bmin.y = (std::min)(bmin.y, v.position.y);
                    bmin.z = (std::min)(bmin.z, v.position.z);
                    bmax.x = (std::max)(bmax.x, v.position.x);
                    bmax.y = (std::max)(bmax.y, v.position.y);
                    bmax.z = (std::max)(bmax.z, v.position.z);
                }
                const f32 span_z = bmax.z - bmin.z;
                scale = (span_z > 10.0f) ? std::clamp(32.0f / span_z, 0.03f, 0.25f) : 0.08f;
                center_x = (bmin.x + bmax.x) * 0.5f;
                floor_y  = bmin.y + 0.02f * (bmax.y - bmin.y);
                front_z  = bmax.z;
                computed_bounds = true;
            }

            for (auto& v : parsed.mesh.vertices) {
                v.position.x = -(v.position.x - center_x) * scale;
                v.position.y =  (v.position.y - floor_y) * scale;
                v.position.z = -(v.position.z - front_z) * scale;
                v.texcoord.y = 1.0f - v.texcoord.y;
                // Lift baked vertex color slightly so textured surfaces stay well-lit
                v.color.r = std::clamp(v.color.r * 1.15f + 0.14f, 0.0f, 1.0f);
                v.color.g = std::clamp(v.color.g * 1.15f + 0.14f, 0.0f, 1.0f);
                v.color.b = std::clamp(v.color.b * 1.15f + 0.14f, 0.0f, 1.0f);
                v.color.a = 1.0f;
            }

            auto groups = formats::XmxLoader::group_by_texture(parsed);
            u32 tex_count = 0;
            for (const auto& grp : groups) {
                if (grp.mesh.indices.empty()) continue;
                MeshHandle mh = renderer->upload_mesh(grp.mesh);
                if (!mh.valid()) continue;

                TextureHandle th{};
                if (!grp.texture_name.empty()) {
                    const fs::path dds_path = spec.tex_dir / grp.texture_name;
                    const std::string key = dds_path.string();
                    auto cit = tex_cache.find(key);
                    if (cit != tex_cache.end()) {
                        th = cit->second;
                    } else if (fs::exists(dds_path)) {
                        th = renderer->load_texture_from_file(key);
                        if (th.valid()) {
                            tex_cache[key] = th;
                            stage_textures_.push_back(th);
                        }
                    }
                    if (th.valid()) tex_count++;
                }

                stage_batches_.push_back({ mh, th });
                loaded_xmx = true;
            }

            std::printf("[Scene] Loaded Ch%u XMX: %s (%zu verts, %zu batches, %u textured)\n",
                        static_cast<u32>(current_chapter_),
                        spec.xmx_path.filename().string().c_str(),
                        parsed.mesh.vertices.size(), groups.size(), tex_count);
        }
    }

    // Only build procedural fallback corridor if no XMX stage assets loaded
    if (!loaded_xmx) {
        MeshData corridor;
        append_colored_box(corridor, {  0.0f, -0.1f, 20.0f }, { 5.0f, 0.1f, 22.0f }, Color{0.16f, 0.18f, 0.22f, 1.0f});
        append_colored_box(corridor, {  0.0f,  4.6f, 20.0f }, { 5.0f, 0.1f, 22.0f }, Color{0.10f, 0.11f, 0.14f, 1.0f});
        append_colored_box(corridor, { -5.1f,  2.2f, 20.0f }, { 0.1f, 2.3f, 22.0f }, Color{0.25f, 0.27f, 0.30f, 1.0f});
        append_colored_box(corridor, {  5.1f,  2.2f, 20.0f }, { 0.1f, 2.3f, 22.0f }, Color{0.25f, 0.27f, 0.30f, 1.0f});

        for (f32 pz : { 7.0f, 15.0f, 23.0f, 31.0f }) {
            append_colored_box(corridor, { -4.2f, 2.2f, pz }, { 0.35f, 2.2f, 0.35f }, Color{0.34f, 0.24f, 0.20f, 1.0f});
            append_colored_box(corridor, {  4.2f, 2.2f, pz }, { 0.35f, 2.2f, 0.35f }, Color{0.34f, 0.24f, 0.20f, 1.0f});
        }

        auto handle = renderer->upload_mesh(corridor);
        if (handle.valid()) {
            stage_batches_.push_back({ handle, {} });
        }
    }

    has_loaded_geometry_ = true;
    loaded_geometry_chapter_ = current_chapter_;
    std::printf("[Scene] Uploaded %zu stage batches (%zu textures) to GPU\n",
                stage_batches_.size(), stage_textures_.size());
}

void SceneManager::render(IRenderer* renderer) {
    if (!renderer || !initialized_) return;

    // Render active stage batches
    for (const auto& batch : stage_batches_) {
        renderer->draw_mesh(batch.mesh, Mat4::identity(), batch.texture);
    }
}

} // namespace hotd3
