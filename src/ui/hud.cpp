// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui/hud.h"
#include "ui/game_font.h"
#include "ui/bitmap_font.h"
#include "formats/dds_loader.h"
#include <cstdio>
#include <algorithm>

namespace hotd3 {

Hud::Hud() {
    p1_.is_active = true;
    p1_.crosshair_color = Color::red();

    p2_.is_active = false;
    p2_.crosshair_color = Color::blue();
}

Hud::~Hud() {
    shutdown();
}

bool Hud::init() {
    std::printf("[HUD] Initializing HUD overlay...\n");
    initialized_ = true;
    return true;
}

void Hud::shutdown() {
    initialized_ = false;
}

void Hud::load_textures(IRenderer* renderer, const std::filesystem::path& extracted_path) {
    if (!renderer) return;

    auto load_sight = [&](const std::string& prefix, TiledSight& out) {
        out.tiles.clear();
        out.total_w = 0.0f;
        out.total_h = 0.0f;
        f32 cur_x = 0.0f, cur_y = 0.0f, row_h = 0.0f, row_w = 0.0f;
        for (int idx = 0; idx < 16; ++idx) {
            char suffix[16];
            std::snprintf(suffix, sizeof(suffix), "_%04d.dds", idx);
            auto path = extracted_path / "SPR" / "DAT_007" / (prefix + suffix);
            if (!std::filesystem::exists(path)) break;
            auto dds = formats::DdsLoader::load_from_file(path.string());
            if (!dds.is_valid || dds.pixel_data.empty()) break;
            TextureHandle tex = renderer->load_texture(dds.pixel_data.data(), dds.width, dds.height, dds.format);
            if (!tex.valid()) break;
            const f32 w = static_cast<f32>(dds.width);
            const f32 h = static_cast<f32>(dds.height);
            if (row_h == 0.0f) row_h = h;
            else if (h != row_h || (row_w > 0.0f && cur_x >= row_w)) {
                if (row_w == 0.0f) row_w = cur_x;
                cur_x = 0.0f;
                cur_y += row_h;
                row_h = h;
            }
            out.tiles.push_back({tex, cur_x, cur_y, w, h});
            cur_x += w;
            out.total_w = (std::max)(out.total_w, cur_x);
            out.total_h = (std::max)(out.total_h, cur_y + row_h);
        }
    };

    load_sight("scr_sight_a1", sight_p1_);
    load_sight("scr_sight_b1", sight_p2_);
}

void Hud::update(f64 dt) {
    if (!initialized_) return;

    reload_flash_timer_ += static_cast<f32>(dt);
    if (reload_flash_timer_ >= 0.25f) {
        reload_flash_timer_ = 0.0f;
        reload_flash_visible_ = !reload_flash_visible_;
    }

    p1_.show_reload_prompt = (p1_.ammo == 0);
    p2_.show_reload_prompt = (p2_.ammo == 0 && p2_.is_active);
}

void Hud::show_boss_health(const std::string& name, f32 health_fraction) {
    show_boss_bar_ = true;
    boss_name_ = name;
    boss_health_fraction_ = std::clamp(health_fraction, 0.0f, 1.0f);
}

void Hud::hide_boss_health() {
    show_boss_bar_ = false;
}

void Hud::render(IRenderer* renderer) {
    if (!renderer || !initialized_) return;

    if (p1_.is_active) {
        render_player(renderer, p1_, true);
        render_crosshair(renderer, p1_);
    }

    if (p2_.is_active) {
        render_player(renderer, p2_, false);
        render_crosshair(renderer, p2_);
    }

    if (show_boss_bar_) {
        render_boss_bar(renderer);
    }
}

void Hud::render_player(IRenderer* renderer, const PlayerHudState& player, bool is_p1) {
    f32 base_x = is_p1 ? 40.0f : 1000.0f;
    f32 base_y = 880.0f;

    char score_buf[32];
    std::snprintf(score_buf, sizeof(score_buf), "1P SCORE: %06u", player.score);
    if (font_ && font_->has_glyphs()) {
        font_->draw(renderer, base_x, base_y - 36.0f, 26.0f, score_buf, Color::white());
    } else {
        ui::draw_text(renderer, base_x, base_y - 32.0f, 3.0f, score_buf, Color::white());
    }

    // Draw life bar / indicators
    for (u32 i = 0; i < player.lives; ++i) {
        RectF life_rect{ base_x + i * 28.0f, base_y, 20.0f, 20.0f };
        renderer->draw_rect(life_rect, Color::green(), true);
    }

    // Draw ammo shotgun shells
    for (u32 i = 0; i < player.ammo; ++i) {
        RectF shell_rect{ base_x + i * 16.0f, base_y + 26.0f, 12.0f, 24.0f };
        renderer->draw_rect(shell_rect, Color::yellow(), true);
    }

    // Flash RELOAD prompt
    if (player.show_reload_prompt && reload_flash_visible_) {
        RectF reload_bg{ base_x, base_y - 76.0f, 176.0f, 34.0f };
        renderer->draw_rect(reload_bg, Color::red(), true);
        if (font_ && font_->has_glyphs()) {
            font_->draw(renderer, base_x + 12.0f, base_y - 72.0f, 26.0f, "RELOAD!", Color::white());
        } else {
            ui::draw_text(renderer, base_x + 14.0f, base_y - 69.0f, 3.0f, "RELOAD!", Color::white());
        }
    }
}

void Hud::render_crosshair(IRenderer* renderer, const PlayerHudState& player) {
    f32 cx = player.crosshair_pos.x;
    f32 cy = player.crosshair_pos.y;

    const TiledSight& sight = (&player == &p1_) ? sight_p1_ : sight_p2_;
    if (sight.valid()) {
        const f32 target_size = 48.0f;
        const f32 sx = target_size / sight.total_w;
        const f32 sy = target_size / sight.total_h;
        const f32 ox = cx - target_size * 0.5f;
        const f32 oy = cy - target_size * 0.5f;
        for (const auto& t : sight.tiles) {
            Sprite sprite{};
            sprite.texture = t.texture;
            sprite.size = { t.w * sx, t.h * sy };
            sprite.tint = Color::white();
            renderer->draw_sprite(sprite, { ox + t.x * sx, oy + t.y * sy });
        }
        return;
    }

    // Fallback geometric crosshair
    f32 size = 16.0f;
    f32 thickness = 2.0f;

    // Horizontal line
    renderer->draw_rect({ cx - size, cy - thickness * 0.5f, size * 2.0f, thickness }, player.crosshair_color, true);
    // Vertical line
    renderer->draw_rect({ cx - thickness * 0.5f, cy - size, thickness, size * 2.0f }, player.crosshair_color, true);
}

void Hud::render_boss_bar(IRenderer* renderer) {
    f32 bar_w = 600.0f;
    f32 bar_h = 24.0f;
    f32 bar_x = (1280.0f - bar_w) * 0.5f;
    f32 bar_y = 60.0f;

    // Background border
    renderer->draw_rect({ bar_x - 2, bar_y - 2, bar_w + 4, bar_h + 4 }, Color::white(), false);
    renderer->draw_rect({ bar_x, bar_y, bar_w, bar_h }, Color{ 0.2f, 0.2f, 0.2f, 0.8f }, true);

    // Current health fill
    f32 current_w = bar_w * boss_health_fraction_;
    if (current_w > 0.0f) {
        renderer->draw_rect({ bar_x, bar_y, current_w, bar_h }, Color::red(), true);
    }
}

} // namespace hotd3
