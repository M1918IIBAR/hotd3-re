// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Scene and Chapter Manager — manages on-rails stage progression, camera, and actors

#pragma once

#include "core/types.h"
#include "formats/evtbl_loader.h"
#include "formats/fcv_loader.h"
#include <string>
#include <vector>
#include <memory>
#include <filesystem>

namespace hotd3 {

class IRenderer;

enum class ChapterId : u32 {
    Chapter0_Flashback = 0,
    Chapter1_Entrance,
    Chapter2_InfoSystems,
    Chapter3_BioPlant,
    Chapter4_Underground,
    Chapter5_WheelOfFate
};

struct CameraRailWaypoint {
    Vec3 position;
    Vec3 target;
    f32 fov = 60.0f;
    f32 speed = 1.0f;
};

class SceneManager {
public:
    SceneManager();
    ~SceneManager();

    bool init();
    void shutdown();

    void set_data_paths(const std::filesystem::path& game_data_path,
                        const std::filesystem::path& extracted_path);

    void load_chapter(ChapterId chapter, bool use_path_b = false);
    void load_stage_geometry(IRenderer* renderer, const std::filesystem::path& extracted_path);
    void unload_stage_geometry(IRenderer* renderer);
    void update(f64 dt);
    void render(IRenderer* renderer);

    ChapterId current_chapter() const { return current_chapter_; }
    const formats::EvtblChapterInfo& evtbl_chapter() const { return evtbl_chapter_; }
    const Vec3& camera_position() const { return current_camera_pos_; }
    const Vec3& camera_target() const { return current_camera_target_; }

    void advance_camera_rail(f32 delta);
    u32  current_wave() const { return current_wave_; }
    u32  total_waves() const { return static_cast<u32>(wave_stops_.size()); }
    bool has_reached_wave_stop() const;
    void advance_to_next_wave();

private:
    struct StageBatch {
        MeshHandle mesh;
        TextureHandle texture;
    };

    bool initialized_ = false;
    ChapterId current_chapter_ = ChapterId::Chapter0_Flashback;

    std::filesystem::path game_data_path_;
    std::filesystem::path extracted_path_;
    formats::EvtblData evtbl_;
    formats::EvtblChapterInfo evtbl_chapter_{};
    formats::FcvArchiveEntry stage_fcv_{};
    bool evtbl_loaded_ = false;
    bool use_path_b_ = false;
    f32  fcv_time_ = 0.0f;

    Vec3 base_camera_pos_{ 0.0f, 1.6f, 6.5f };
    Vec3 base_camera_target_{ 0.0f, 1.6f, 16.5f };
    Vec3 current_camera_pos_{ 0.0f, 1.5f, 0.0f };
    Vec3 current_camera_target_{ 0.0f, 1.5f, 5.0f };
    f32 rail_progress_ = 0.0f;
    u32 current_wave_ = 0;
    ChapterId loaded_geometry_chapter_ = ChapterId::Chapter0_Flashback;
    bool has_loaded_geometry_ = false;

    std::vector<CameraRailWaypoint> rail_waypoints_;
    std::vector<f32> wave_stops_;
    std::vector<StageBatch> stage_batches_;
    std::vector<TextureHandle> stage_textures_;
};

} // namespace hotd3
