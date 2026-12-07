// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/types.h"
#include "render/renderer.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hotd3::ui {

class GameFont {
public:
    GameFont() = default;
    ~GameFont() = default;

    bool init(IRenderer* renderer, const std::filesystem::path& extracted_path);
    void shutdown(IRenderer* renderer);

    bool has_glyphs() const { return !glyphs_.empty(); }

    f32 measure_width(std::string_view text, f32 target_height) const;
    void draw(IRenderer* renderer, f32 x, f32 y, f32 target_height,
              std::string_view text, const Color& tint = Color::white()) const;

private:
    struct Tile {
        TextureHandle texture;
        f32 x = 0.0f;
        f32 y = 0.0f;
        f32 w = 0.0f;
        f32 h = 0.0f;
    };

    struct Glyph {
        std::vector<Tile> tiles;
        f32 width = 0.0f;
        f32 height = 24.0f;
    };

    std::unordered_map<char, Glyph> glyphs_;

    void load_glyph(IRenderer* renderer, const std::filesystem::path& dir,
                    char ch, const std::string& prefix);
};

} // namespace hotd3::ui
