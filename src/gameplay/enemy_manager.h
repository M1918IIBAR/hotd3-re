// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// EnemyManager — owns active enemies, wave spawning, hit routing, and rendering.

#pragma once

#include "core/types.h"
#include "formats/mot_loader.h"
#include "gameplay/enemy.h"
#include "scene/scene_manager.h"
#include <filesystem>
#include <unordered_map>
#include <vector>

namespace hotd3 {

class IRenderer;

class EnemyManager {
public:
    EnemyManager() = default;
    ~EnemyManager() = default;

    bool init(IRenderer* renderer);
    void load_models(IRenderer* renderer, const std::filesystem::path& extracted_path);
    void shutdown(IRenderer* renderer);

    u32  spawn_enemy(EnemyType type, const Vec3& position);
    void spawn_chapter_wave(ChapterId chapter, u32 wave_index = 0, bool use_path_b = false);
    void spawn_chapter_boss(ChapterId chapter);
    static const char* boss_name_for_chapter(ChapterId chapter);
    void clear();

    void update(f64 dt, const Vec3& player_pos, u32& out_player_hits);
    void render(IRenderer* renderer);

    // Gather all active enemy hit spheres for shotgun raycasting.
    std::vector<SphereCollider> collect_colliders() const;

    // Route shotgun pellet hits to target enemies. Returns total score gained.
    u32 process_shotgun_hits(const std::vector<HitResult>& hits);

    void set_green_blood(bool green) { green_blood_ = green; }
    f32  boss_health_fraction() const;

    u32 alive_count() const;
    const std::vector<Enemy>& enemies() const { return enemies_; }

private:
    struct EnemyBatch {
        MeshHandle mesh;
        TextureHandle texture;
    };
    struct EnemyModel {
        std::vector<EnemyBatch> batches;
        bool has_xmx = false;
    };
    struct HitBurst {
        Vec3 pos;
        f32 timer = 0.0f;
        Color color;
    };

    std::vector<Enemy> enemies_;
    std::vector<HitBurst> hit_bursts_;
    u32 next_id_ = 1;
    bool green_blood_ = false;
    MeshHandle fallback_cube_mesh_;
    MeshHandle burst_cube_mesh_;
    std::unordered_map<u32, EnemyModel> models_;
    std::vector<TextureHandle> loaded_textures_;
    formats::MotArchiveEntry walk_mot_;
    formats::MotArchiveEntry boss_mot_;
};

} // namespace hotd3
