// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// MOT Skeletal Motion Archive loader (derived from MOT.AFS)

#pragma once

#include "core/types.h"
#include <filesystem>
#include <vector>

namespace hotd3::formats {

struct MotFramePose {
    Vec3 root_translation;
    std::vector<Vec3> bone_euler_rad; // Signed 16-bit rotations converted to radians
};

struct MotClip {
    u32 frame_stride = 0;
    std::vector<MotFramePose> frames;

    f32 duration_sec(f32 fps = 30.0f) const {
        return (fps > 0.0f && !frames.empty()) ? (static_cast<f32>(frames.size()) / fps) : 0.0f;
    }
    MotFramePose sample(f32 time_sec, bool loop = true, f32 fps = 30.0f) const;
};

struct MotArchiveEntry {
    std::vector<MotClip> clips;
    bool is_valid = false;
};

class MotLoader {
public:
    static MotArchiveEntry load_from_memory(const u8* data, size_t size);
    static MotArchiveEntry load_from_file(const std::filesystem::path& path);
};

} // namespace hotd3::formats
