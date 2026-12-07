// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gameplay/enemy_manager.h"
#include "formats/xmx_loader.h"
#include "render/renderer.h"
#include "render/common/vertex.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>

namespace hotd3 {

bool EnemyManager::init(IRenderer* renderer) {
    if (renderer) {
        MeshData cube = MeshBuilder::create_cube(1.0f);
        for (auto& v : cube.vertices) {
            v.color = (v.position.y > 0.0f)
                ? Color{ 0.45f, 0.68f, 0.38f, 1.0f }
                : Color{ 0.26f, 0.32f, 0.24f, 1.0f };
        }
        fallback_cube_mesh_ = renderer->upload_mesh(cube);

        MeshData burst = MeshBuilder::create_cube(0.18f);
        for (auto& v : burst.vertices) {
            v.color = Color{ 0.85f, 0.08f, 0.08f, 1.0f };
        }
        burst_cube_mesh_ = renderer->upload_mesh(burst);
    }
    std::printf("[Gameplay] EnemyManager initialized\n");
    return true;
}

void EnemyManager::load_models(IRenderer* renderer, const std::filesystem::path& extracted_path) {
    if (!renderer || extracted_path.empty()) return;

    namespace fs = std::filesystem;
    const fs::path mdl_afs = extracted_path.parent_path() / "game_data" / "fs" / "MDL.AFS";

    struct EnemyModelSpec {
        EnemyType type;
        fs::path xmx_path;
        u32 tex_afs_entry;
        fs::path tex_dir;
    };

    const EnemyModelSpec specs[] = {
        { EnemyType::ZombieNormal,   extracted_path / "MDL" / "entry_103" / "zm99_low_a.xmx",  102, extracted_path / "MDL" / "entry_102" },
        { EnemyType::ZombieSecurity, extracted_path / "MDL" / "entry_103" / "zm99_low_b.xmx",  102, extracted_path / "MDL" / "entry_102" },
        { EnemyType::ZombieFat,      extracted_path / "MDL" / "entry_105" / "kzm99_a.xmx",     104, extracted_path / "MDL" / "entry_104" },
        { EnemyType::Bat,            extracted_path / "MDL" / "entry_135" / "zc02_bat101.xmx", 134, extracted_path / "MDL" / "entry_134" },
        { EnemyType::BossDeath,      extracted_path / "MDL" / "entry_105" / "kzm99_b.xmx",     104, extracted_path / "MDL" / "entry_104" },
    };

    std::unordered_map<std::string, TextureHandle> tex_cache;

    for (const auto& spec : specs) {
        if (!fs::exists(spec.xmx_path)) continue;
        auto parsed = formats::XmxLoader::load_from_file(spec.xmx_path.string());
        if (!parsed.is_valid || parsed.mesh.vertices.empty() || parsed.mesh.indices.empty()) {
            continue;
        }

        if (fs::exists(mdl_afs)) {
            formats::XmxLoader::resolve_mdl_textures(mdl_afs, spec.tex_afs_entry, parsed);
        }

        // Normalize model bounding box to height 1.0 centered at origin, rotated 180 around X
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

        const f32 dx = bmax.x - bmin.x;
        const f32 dy = bmax.y - bmin.y;
        const f32 dz = bmax.z - bmin.z;
        const bool z_is_height = (dz > dy * 2.0f && dz > dx * 1.3f);
        const f32 h = z_is_height ? dz : dy;
        const f32 inv_h = (h > 1e-4f) ? (1.0f / h) : 1.0f;
        const f32 cx = (bmin.x + bmax.x) * 0.5f;
        const f32 cy = (bmin.y + bmax.y) * 0.5f;
        const f32 cz = (bmin.z + bmax.z) * 0.5f;

        const Color tint = (spec.type == EnemyType::BossDeath)
            ? Color{ 0.95f, 0.45f, 0.45f, 1.0f }
            : Color{ 0.85f, 0.90f, 0.85f, 1.0f };

        for (auto& v : parsed.mesh.vertices) {
            const f32 rx = v.position.x - cx;
            const f32 ry = v.position.y - cy;
            const f32 rz = v.position.z - cz;
            if (z_is_height) {
                // Z-up characters (kzm99_a/b): rotate +90 around X, +180 around Y (det = +1)
                v.position.x = -rx * inv_h;
                v.position.y = -rz * inv_h;
                v.position.z = -ry * inv_h;
                const f32 nx = v.normal.x, ny = v.normal.y, nz = v.normal.z;
                v.normal.x = -nx;
                v.normal.y = -nz;
                v.normal.z = -ny;
            } else {
                v.position.x =  rx * inv_h;
                v.position.y = -ry * inv_h;
                v.position.z = -rz * inv_h;
                v.normal.y   = -v.normal.y;
                v.normal.z   = -v.normal.z;
            }
            v.texcoord.y = 1.0f - v.texcoord.y;
            v.color      = tint;
        }

        EnemyModel em;
        auto groups = formats::XmxLoader::group_by_texture(parsed);
        u32 tex_hits = 0;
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
                        loaded_textures_.push_back(th);
                    }
                }
                if (th.valid()) tex_hits++;
            }
            em.batches.push_back({ mh, th });
        }

        if (!em.batches.empty()) {
            em.has_xmx = true;
            models_[static_cast<u32>(spec.type)] = std::move(em);
            std::printf("[Gameplay] Loaded %s (%s): %zu batches (%u textured)\n",
                        spec.xmx_path.filename().string().c_str(),
                        spec.type == EnemyType::BossDeath ? "BossDeath" : "Enemy",
                        models_[static_cast<u32>(spec.type)].batches.size(), tex_hits);
        }
    }

    // Load MOT motion capture animations (walk cycle & boss poses)
    const fs::path mot1 = extracted_path / "MOT" / "entry_1";
    if (fs::exists(mot1)) {
        walk_mot_ = formats::MotLoader::load_from_file(mot1);
        if (walk_mot_.is_valid) {
            std::printf("[Gameplay] Loaded MOT entry_1 (%zu clips, clip0=%zu frames @ %uB)\n",
                        walk_mot_.clips.size(),
                        walk_mot_.clips[0].frames.size(),
                        walk_mot_.clips[0].frame_stride);
        }
    }
    const fs::path mot_boss = extracted_path / "MOT" / "entry_10";
    if (fs::exists(mot_boss)) {
        boss_mot_ = formats::MotLoader::load_from_file(mot_boss);
    }
}

void EnemyManager::shutdown(IRenderer* renderer) {
    clear();
    if (renderer) {
        for (auto& [k, model] : models_) {
            for (const auto& b : model.batches) {
                if (b.mesh.valid()) renderer->destroy_mesh(b.mesh);
            }
        }
        for (auto th : loaded_textures_) {
            if (th.valid()) renderer->destroy_texture(th);
        }
        if (fallback_cube_mesh_.valid()) renderer->destroy_mesh(fallback_cube_mesh_);
        if (burst_cube_mesh_.valid()) renderer->destroy_mesh(burst_cube_mesh_);
    }
    models_.clear();
    loaded_textures_.clear();
    fallback_cube_mesh_ = {};
    burst_cube_mesh_ = {};
}

u32 EnemyManager::spawn_enemy(EnemyType type, const Vec3& position) {
    Enemy e;
    e.init(next_id_++, type, position);
    enemies_.push_back(std::move(e));
    return enemies_.back().id;
}

void EnemyManager::spawn_chapter_wave(ChapterId chapter, u32 wave_index, bool use_path_b) {
    clear();

    const f32 x_flip = use_path_b ? -1.0f : 1.0f;

    switch (chapter) {
        case ChapterId::Chapter0_Flashback:
        case ChapterId::Chapter1_Entrance:
            if (wave_index == 0) {
                spawn_enemy(EnemyType::ZombieNormal,   { -2.0f * x_flip, 0.0f, 14.5f });
                spawn_enemy(EnemyType::ZombieNormal,   {  1.8f * x_flip, 0.0f, 16.0f });
                spawn_enemy(EnemyType::ZombieSecurity, {  0.0f,          0.0f, 18.0f });
            } else if (wave_index == 1) {
                spawn_enemy(EnemyType::ZombieFat,      { -1.6f * x_flip, 0.0f, 21.5f });
                spawn_enemy(EnemyType::ZombieSecurity, {  1.9f * x_flip, 0.0f, 22.0f });
                spawn_enemy(EnemyType::Bat,            { -0.4f,          1.8f, 20.5f });
                spawn_enemy(EnemyType::ZombieNormal,   {  0.6f * x_flip, 0.0f, 24.0f });
            } else {
                spawn_enemy(EnemyType::ZombieFat,      {  0.0f,          0.0f, 26.5f });
                spawn_enemy(EnemyType::ZombieSecurity, { -2.2f * x_flip, 0.0f, 27.5f });
                spawn_enemy(EnemyType::ZombieSecurity, {  2.2f * x_flip, 0.0f, 27.5f });
                spawn_enemy(EnemyType::Bat,            {  1.0f * x_flip, 1.9f, 25.5f });
            }
            break;

        case ChapterId::Chapter2_InfoSystems:
            if (wave_index == 0) {
                spawn_enemy(EnemyType::ZombieSecurity, { -1.8f * x_flip, 0.0f, 14.0f });
                spawn_enemy(EnemyType::ZombieNormal,   {  1.5f * x_flip, 0.0f, 15.5f });
                spawn_enemy(EnemyType::Bat,            {  0.2f,          1.9f, 14.8f });
            } else if (wave_index == 1) {
                spawn_enemy(EnemyType::ZombieSecurity, { -2.1f * x_flip, 0.0f, 20.5f });
                spawn_enemy(EnemyType::ZombieSecurity, {  2.1f * x_flip, 0.0f, 21.5f });
                spawn_enemy(EnemyType::ZombieFat,      {  0.0f,          0.0f, 23.0f });
                spawn_enemy(EnemyType::Bat,            { -1.2f * x_flip, 2.0f, 20.0f });
            } else {
                spawn_enemy(EnemyType::ZombieFat,      { -1.4f * x_flip, 0.0f, 26.0f });
                spawn_enemy(EnemyType::ZombieFat,      {  1.4f * x_flip, 0.0f, 27.0f });
                spawn_enemy(EnemyType::ZombieSecurity, {  0.0f,          0.0f, 25.5f });
                spawn_enemy(EnemyType::Bat,            {  1.6f * x_flip, 2.1f, 24.5f });
            }
            break;

        case ChapterId::Chapter3_BioPlant:
            if (wave_index == 0) {
                spawn_enemy(EnemyType::ZombieFat,      { -1.5f * x_flip, 0.0f, 14.5f });
                spawn_enemy(EnemyType::Bat,            {  1.4f * x_flip, 1.8f, 15.0f });
                spawn_enemy(EnemyType::Bat,            { -0.2f,          2.1f, 16.0f });
                spawn_enemy(EnemyType::ZombieNormal,   {  2.0f * x_flip, 0.0f, 17.5f });
            } else if (wave_index == 1) {
                spawn_enemy(EnemyType::ZombieSecurity, { -2.2f * x_flip, 0.0f, 21.0f });
                spawn_enemy(EnemyType::ZombieFat,      {  0.2f,          0.0f, 22.0f });
                spawn_enemy(EnemyType::ZombieSecurity, {  2.2f * x_flip, 0.0f, 22.5f });
                spawn_enemy(EnemyType::Bat,            { -1.0f,          2.0f, 20.5f });
            } else {
                spawn_enemy(EnemyType::ZombieFat,      { -1.8f * x_flip, 0.0f, 26.0f });
                spawn_enemy(EnemyType::ZombieSecurity, {  0.0f,          0.0f, 26.5f });
                spawn_enemy(EnemyType::ZombieFat,      {  1.8f * x_flip, 0.0f, 27.5f });
                spawn_enemy(EnemyType::Bat,            {  0.8f * x_flip, 2.2f, 25.0f });
            }
            break;

        case ChapterId::Chapter4_Underground:
            if (wave_index == 0) {
                spawn_enemy(EnemyType::ZombieSecurity, { -1.9f * x_flip, 0.0f, 14.5f });
                spawn_enemy(EnemyType::ZombieSecurity, {  1.9f * x_flip, 0.0f, 15.5f });
                spawn_enemy(EnemyType::ZombieFat,      {  0.0f,          0.0f, 17.0f });
            } else if (wave_index == 1) {
                spawn_enemy(EnemyType::ZombieFat,      { -2.0f * x_flip, 0.0f, 21.0f });
                spawn_enemy(EnemyType::ZombieSecurity, {  0.0f,          0.0f, 21.5f });
                spawn_enemy(EnemyType::ZombieFat,      {  2.0f * x_flip, 0.0f, 22.5f });
                spawn_enemy(EnemyType::Bat,            { -1.1f * x_flip, 1.9f, 20.0f });
                spawn_enemy(EnemyType::Bat,            {  1.1f * x_flip, 1.9f, 20.5f });
            } else {
                spawn_enemy(EnemyType::ZombieSecurity, { -2.4f * x_flip, 0.0f, 26.0f });
                spawn_enemy(EnemyType::ZombieFat,      { -0.7f * x_flip, 0.0f, 27.0f });
                spawn_enemy(EnemyType::ZombieFat,      {  0.9f * x_flip, 0.0f, 27.5f });
                spawn_enemy(EnemyType::ZombieSecurity, {  2.4f * x_flip, 0.0f, 26.5f });
            }
            break;

        case ChapterId::Chapter5_WheelOfFate:
        default:
            if (wave_index == 0) {
                spawn_enemy(EnemyType::ZombieSecurity, { -2.0f, 0.0f, 15.0f });
                spawn_enemy(EnemyType::ZombieFat,      {  0.0f, 0.0f, 16.5f });
                spawn_enemy(EnemyType::ZombieSecurity, {  2.0f, 0.0f, 15.5f });
                spawn_enemy(EnemyType::Bat,            {  0.8f, 2.0f, 14.5f });
            } else if (wave_index == 1) {
                spawn_enemy(EnemyType::ZombieFat,      { -2.1f, 0.0f, 21.0f });
                spawn_enemy(EnemyType::ZombieSecurity, { -0.6f, 0.0f, 22.0f });
                spawn_enemy(EnemyType::ZombieSecurity, {  0.6f, 0.0f, 22.0f });
                spawn_enemy(EnemyType::ZombieFat,      {  2.1f, 0.0f, 21.5f });
            } else {
                spawn_enemy(EnemyType::ZombieFat,      { -1.8f, 0.0f, 26.5f });
                spawn_enemy(EnemyType::ZombieFat,      {  1.8f, 0.0f, 26.5f });
                spawn_enemy(EnemyType::ZombieSecurity, {  0.0f, 0.0f, 27.5f });
                spawn_enemy(EnemyType::Bat,            { -1.2f, 2.0f, 25.0f });
                spawn_enemy(EnemyType::Bat,            {  1.2f, 2.0f, 25.0f });
            }
            break;
    }

    std::printf("[Gameplay] Spawned %zu enemies (chapter=%u path=%c wave=%u)\n",
                enemies_.size(), static_cast<u32>(chapter), use_path_b ? 'B' : 'A', wave_index);
}

void EnemyManager::spawn_chapter_boss(ChapterId chapter) {
    clear();
    const u32 eid = spawn_enemy(EnemyType::BossDeath, { 0.0f, 0.0f, 27.5f });
    if (!enemies_.empty()) {
        auto& boss = enemies_.back();
        switch (chapter) {
            case ChapterId::Chapter2_InfoSystems:
                boss.max_health = 1250.0f;
                boss.move_speed = 2.6f;
                break;
            case ChapterId::Chapter3_BioPlant:
                boss.max_health = 1500.0f;
                boss.move_speed = 2.1f;
                spawn_enemy(EnemyType::Bat, { -1.8f, 1.9f, 25.5f });
                spawn_enemy(EnemyType::Bat, {  1.8f, 1.9f, 25.5f });
                break;
            case ChapterId::Chapter4_Underground:
                boss.max_health = 1750.0f;
                boss.move_speed = 2.8f;
                break;
            case ChapterId::Chapter5_WheelOfFate:
                boss.max_health = 2200.0f;
                boss.move_speed = 3.0f;
                spawn_enemy(EnemyType::ZombieSecurity, { -2.2f, 0.0f, 25.0f });
                spawn_enemy(EnemyType::ZombieSecurity, {  2.2f, 0.0f, 25.0f });
                break;
            default:
                boss.max_health = 1000.0f;
                boss.move_speed = 2.2f;
                break;
        }
        boss.health = boss.max_health;
    }
    std::printf("[Gameplay] Spawned boss '%s' (id=%u, chapter=%u)\n",
                boss_name_for_chapter(chapter), eid, static_cast<u32>(chapter));
}

const char* EnemyManager::boss_name_for_chapter(ChapterId chapter) {
    switch (chapter) {
        case ChapterId::Chapter0_Flashback:
        case ChapterId::Chapter1_Entrance:    return "DEATH";
        case ChapterId::Chapter2_InfoSystems: return "THE FOOL";
        case ChapterId::Chapter3_BioPlant:    return "THE SUN";
        case ChapterId::Chapter4_Underground: return "THE CHARIOT";
        case ChapterId::Chapter5_WheelOfFate: return "WHEEL OF FATE";
        default:                              return "BOSS";
    }
}

void EnemyManager::clear() {
    enemies_.clear();
    hit_bursts_.clear();
}

void EnemyManager::update(f64 dt, const Vec3& player_pos, u32& out_player_hits) {
    out_player_hits = 0;

    for (auto& enemy : enemies_) {
        bool did_attack = false;
        enemy.update(dt, player_pos, did_attack);
        if (did_attack) {
            out_player_hits++;
        }
    }

    for (auto& burst : hit_bursts_) {
        burst.timer -= static_cast<f32>(dt);
    }
    hit_bursts_.erase(
        std::remove_if(hit_bursts_.begin(), hit_bursts_.end(),
                       [](const HitBurst& b) { return b.timer <= 0.0f; }),
        hit_bursts_.end());

    // Remove fully faded dead enemies
    enemies_.erase(
        std::remove_if(enemies_.begin(), enemies_.end(),
                       [](const Enemy& e) { return !e.active; }),
        enemies_.end());
}

void EnemyManager::render(IRenderer* renderer) {
    if (!renderer) return;

    for (const auto& enemy : enemies_) {
        if (!enemy.active) continue;

        auto mit = models_.find(static_cast<u32>(enemy.type));
        if (mit == models_.end()) {
            mit = models_.find(static_cast<u32>(EnemyType::ZombieNormal));
        }

        const bool has_xmx = (mit != models_.end() && mit->second.has_xmx);
        f32 scale_y = 1.7f;
        if (enemy.state == EnemyAIState::Dead) {
            scale_y = 0.35f;
        } else if (enemy.type == EnemyType::Bat) {
            scale_y = 0.75f;
        } else if (enemy.is_boss) {
            scale_y = 2.65f;
        } else if (has_xmx) {
            scale_y = 2.05f;
        }

        f32 scale_xz = scale_y;
        if (!has_xmx) {
            scale_xz = (enemy.type == EnemyType::ZombieFat || enemy.is_boss) ? 0.9f : 0.65f;
        } else if (enemy.type == EnemyType::ZombieFat || enemy.is_boss) {
            scale_xz *= 1.15f;
        }

        Mat4 transform = Mat4::identity();
        f32 mot_bob = 0.0f;
        f32 mot_sway = 0.0f;
        f32 mot_pitch = 0.0f;
        if (enemy.state != EnemyAIState::Dead) {
            const auto& mot = (enemy.is_boss && boss_mot_.is_valid) ? boss_mot_ : walk_mot_;
            if (mot.is_valid && !mot.clips.empty()) {
                const auto& clip = mot.clips[0];
                const auto pose = clip.sample(enemy.anim_time, true, 24.0f);
                const f32 base_y = clip.frames.empty() ? 0.0f : clip.frames[0].root_translation.y;
                mot_bob  = std::clamp((pose.root_translation.y - base_y) * 0.05f, -0.18f, 0.18f);
                mot_sway = std::clamp(pose.root_translation.x * 0.03f, -0.15f, 0.15f);
                if (!pose.bone_euler_rad.empty()) {
                    mot_pitch = std::clamp(pose.bone_euler_rad[0].x * 0.18f, -0.25f, 0.25f);
                }
            }
        }
        if (enemy.state == EnemyAIState::Stagger) {
            mot_pitch -= 0.28f;
        } else if (enemy.state == EnemyAIState::Attack) {
            mot_pitch += 0.22f;
        }

        const f32 face_yaw = enemy.yaw + 3.14159265358979323846f;
        const f32 cy = std::cos(face_yaw);
        const f32 sy = std::sin(face_yaw);
        const f32 cp = std::cos(mot_pitch);
        const f32 sp = std::sin(mot_pitch);

        // Rotate around X (lean) then Y (face player), then scale
        transform.m[0][0] = cy * scale_xz;
        transform.m[0][2] = -sy * scale_xz;
        transform.m[1][0] = sy * sp * scale_y;
        transform.m[1][1] = cp * scale_y;
        transform.m[1][2] = cy * sp * scale_y;
        transform.m[2][0] = sy * cp * scale_xz;
        transform.m[2][1] = -sp * scale_xz;
        transform.m[2][2] = cy * cp * scale_xz;
        transform.m[3][0] = enemy.position.x + mot_sway;
        transform.m[3][1] = enemy.position.y + scale_y * 0.5f + mot_bob;
        transform.m[3][2] = enemy.position.z;

        if (has_xmx) {
            for (const auto& batch : mit->second.batches) {
                renderer->draw_mesh(batch.mesh, transform, batch.texture);
            }
        } else if (fallback_cube_mesh_.valid()) {
            renderer->draw_mesh(fallback_cube_mesh_, transform);
        }
    }

    if (burst_cube_mesh_.valid()) {
        for (const auto& burst : hit_bursts_) {
            const f32 s = 0.8f + (0.25f - burst.timer) * 4.0f;
            Mat4 t = Mat4::identity();
            t.m[0][0] = s; t.m[1][1] = s; t.m[2][2] = s;
            t.m[3][0] = burst.pos.x;
            t.m[3][1] = burst.pos.y;
            t.m[3][2] = burst.pos.z;
            renderer->draw_mesh(burst_cube_mesh_, t);
        }
    }
}

std::vector<SphereCollider> EnemyManager::collect_colliders() const {
    std::vector<SphereCollider> colliders;
    for (const auto& enemy : enemies_) {
        if (!enemy.is_alive()) continue;
        colliders.insert(colliders.end(),
                         enemy.hit_volumes.begin(),
                         enemy.hit_volumes.end());
    }
    return colliders;
}

u32 EnemyManager::process_shotgun_hits(const std::vector<HitResult>& hits) {
    u32 total_score = 0;

    for (const auto& hit : hits) {
        if (!hit.hit) continue;
        for (auto& enemy : enemies_) {
            if (enemy.id == hit.target_id && enemy.is_alive()) {
                total_score += enemy.apply_hit(hit);
                const Color col = green_blood_ ? Color::green() : Color::red();
                hit_bursts_.push_back({ hit.hit_point, 0.22f, col });
                break;
            }
        }
    }

    return total_score;
}

f32 EnemyManager::boss_health_fraction() const {
    for (const auto& e : enemies_) {
        if (e.is_boss && e.max_health > 0.0f) {
            return (std::max)(0.0f, e.health / e.max_health);
        }
    }
    return 0.0f;
}

u32 EnemyManager::alive_count() const {
    u32 count = 0;
    for (const auto& enemy : enemies_) {
        if (enemy.is_alive()) ++count;
    }
    return count;
}

} // namespace hotd3
