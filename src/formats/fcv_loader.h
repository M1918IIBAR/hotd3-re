// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// FCV Camera & Transform Curve loader (derived from hod3pc.exe / FCV.AFS)

#pragma once

#include "core/types.h"
#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace hotd3::formats {

struct FcvKeyframe {
    f32 frame       = 0.0f;
    f32 time_sec    = 0.0f;
    f32 tangent_in  = 0.0f;
    f32 tangent_out = 0.0f;
    f32 value       = 0.0f;
};

struct FcvCurve {
    static constexpr u32 kChannelCount = 9;
    std::array<std::vector<FcvKeyframe>, kChannelCount> channels;

    f32 start_time() const;
    f32 end_time() const;
    f32 evaluate_channel(u32 channel_idx, f32 time_sec) const;
    bool sample_position(f32 time_sec, Vec3& out_pos) const;
    bool sample_secondary(f32 time_sec, Vec3& out_vec) const;
};

struct FcvArchiveEntry {
    std::vector<FcvCurve> curves;
    bool is_valid = false;
};

class FcvLoader {
public:
    static FcvArchiveEntry load_from_memory(const u8* data, size_t size);
    static FcvArchiveEntry load_from_file(const std::filesystem::path& path);
};

} // namespace hotd3::formats
