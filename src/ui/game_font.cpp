// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui/game_font.h"
#include "ui/bitmap_font.h"
#include "formats/dds_loader.h"
#include <algorithm>
#include <cstdio>

namespace hotd3::ui {

bool GameFont::init(IRenderer* renderer, const std::filesystem::path& extracted_path) {
    if (!renderer || extracted_path.empty()) return false;

    const auto dir = extracted_path / "SPR" / "DAT_009";
    if (!std::filesystem::is_directory(dir)) return false;

    for (char c = 'A'; c <= 'Z'; ++c) {
        const char lower = static_cast<char>(c - 'A' + 'a');
        load_glyph(renderer, dir, c, std::string("fnt_l") + lower);
    }
    for (char c = 'a'; c <= 'z'; ++c) {
        load_glyph(renderer, dir, c, std::string("fnt_s") + c);
    }
    for (char c = '0'; c <= '9'; ++c) {
        load_glyph(renderer, dir, c, std::string("fnt_") + c);
    }
    load_glyph(renderer, dir, '-', "fnt_hyphen");
    load_glyph(renderer, dir, '.', "fnt_period");
    load_glyph(renderer, dir, ',', "fnt_comma");
    load_glyph(renderer, dir, '!', "fnt_excla");
    load_glyph(renderer, dir, '?', "fnt_ques");
    load_glyph(renderer, dir, '\'', "fnt_apos");
    load_glyph(renderer, dir, '"', "fnt_double");

    std::printf("[Font] Loaded %zu HOTD3 font glyphs from SPR/DAT_009\n", glyphs_.size());
    return !glyphs_.empty();
}

void GameFont::shutdown(IRenderer* renderer) {
    if (renderer) {
        for (auto& [ch, glyph] : glyphs_) {
            for (auto& t : glyph.tiles) {
                if (t.texture.valid()) {
                    renderer->destroy_texture(t.texture);
                }
            }
        }
    }
    glyphs_.clear();
}

void GameFont::load_glyph(IRenderer* renderer, const std::filesystem::path& dir,
                          char ch, const std::string& prefix) {
    Glyph g;
    f32 cur_x = 0.0f;
    f32 cur_y = 0.0f;
    f32 row_h = 0.0f;
    f32 row_w = 0.0f;

    for (int idx = 0; idx < 16; ++idx) {
        char suffix[16];
        std::snprintf(suffix, sizeof(suffix), "_%04d.dds", idx);
        const auto file_path = dir / (prefix + suffix);
        if (!std::filesystem::exists(file_path)) break;

        auto dds = formats::DdsLoader::load_from_file(file_path.string());
        if (!dds.is_valid || dds.pixel_data.empty()) break;

        TextureHandle tex = renderer->load_texture(
            dds.pixel_data.data(), dds.width, dds.height, dds.format);
        if (!tex.valid()) break;

        const f32 w = static_cast<f32>(dds.width);
        const f32 h = static_cast<f32>(dds.height);

        if (row_h == 0.0f) {
            row_h = h;
        } else if (h != row_h || (row_w > 0.0f && cur_x >= row_w)) {
            if (row_w == 0.0f) row_w = cur_x;
            cur_x = 0.0f;
            cur_y += row_h;
            row_h = h;
        }

        g.tiles.push_back({tex, cur_x, cur_y, w, h});
        cur_x += w;
        g.width  = (std::max)(g.width, cur_x);
        g.height = (std::max)(g.height, cur_y + row_h);
    }

    if (!g.tiles.empty()) {
        glyphs_[ch] = std::move(g);
    }
}

f32 GameFont::measure_width(std::string_view text, f32 target_height) const {
    if (text.empty() || target_height <= 0.0f) return 0.0f;
    const f32 scale = target_height / 24.0f;
    const f32 fallback_px = target_height / 7.0f;
    f32 total = 0.0f;
    for (char c : text) {
        if (c == ' ') {
            total += 10.0f * scale;
            continue;
        }
        auto it = glyphs_.find(c);
        if (it != glyphs_.end()) {
            total += it->second.width * 0.90f * scale;
        } else {
            total += 6.0f * fallback_px;
        }
    }
    return total;
}

void GameFont::draw(IRenderer* renderer, f32 x, f32 y, f32 target_height,
                    std::string_view text, const Color& tint) const {
    if (!renderer || text.empty() || target_height <= 0.0f) return;

    const f32 scale = target_height / 24.0f;
    const f32 fallback_px = target_height / 7.0f;
    f32 cx = x;

    for (char c : text) {
        if (c == ' ') {
            cx += 10.0f * scale;
            continue;
        }
        auto it = glyphs_.find(c);
        if (it != glyphs_.end()) {
            const auto& g = it->second;
            for (const auto& t : g.tiles) {
                Sprite s{};
                s.texture = t.texture;
                s.size    = {t.w * scale, t.h * scale};
                s.tint    = tint;
                renderer->draw_sprite(s, {cx + t.x * scale, y + t.y * scale});
            }
            cx += g.width * 0.90f * scale;
        } else {
            char one[2] = {c, '\0'};
            ui::draw_text(renderer, cx, y, fallback_px, one, tint);
            cx += 6.0f * fallback_px;
        }
    }
}

} // namespace hotd3::ui
