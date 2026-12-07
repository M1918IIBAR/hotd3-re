// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "formats/mot_loader.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace hotd3::formats {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

inline u32 read_le32(const u8* p) {
    return static_cast<u32>(p[0]) |
           (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}

inline s16 read_s16(const u8* p) {
    return static_cast<s16>(static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8));
}

inline f32 read_f32(const u8* p) {
    f32 v = 0.0f;
    std::memcpy(&v, p, sizeof(f32));
    return v;
}

bool is_plausible_root(const u8* frame_ptr) {
    const f32 x = read_f32(frame_ptr + 0);
    const f32 y = read_f32(frame_ptr + 4);
    const f32 z = read_f32(frame_ptr + 8);
    const u32 w = read_le32(frame_ptr + 12);
    return w == 0 && std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
           std::fabs(x) < 100.0f && std::fabs(y) < 100.0f && std::fabs(z) < 100.0f;
}

u32 detect_frame_stride(const u8* clip_data, size_t clip_len) {
    static constexpr u32 kCandidateStrides[] = { 192, 180, 168, 160, 144, 132, 128, 96, 84, 80, 64 };
    for (u32 stride : kCandidateStrides) {
        if (clip_len >= static_cast<size_t>(stride) * 2 && (clip_len % stride) == 0) {
            if (is_plausible_root(clip_data) && is_plausible_root(clip_data + stride)) {
                return stride;
            }
        }
    }
    for (u32 stride : kCandidateStrides) {
        if (clip_len >= static_cast<size_t>(stride) * 2 &&
            is_plausible_root(clip_data) && is_plausible_root(clip_data + stride)) {
            return stride;
        }
    }
    return 192;
}

} // namespace

MotFramePose MotClip::sample(f32 time_sec, bool loop, f32 fps) const {
    if (frames.empty()) return {};
    if (frames.size() == 1 || fps <= 0.0f) return frames.front();

    f32 f_idx = time_sec * fps;
    const f32 count = static_cast<f32>(frames.size());
    if (loop) {
        f_idx = std::fmod(f_idx, count);
        if (f_idx < 0.0f) f_idx += count;
    } else {
        f_idx = std::clamp(f_idx, 0.0f, count - 1.0f);
    }

    const size_t i0 = static_cast<size_t>(f_idx) % frames.size();
    const size_t i1 = loop ? ((i0 + 1) % frames.size()) : (std::min)(i0 + 1, frames.size() - 1);
    const f32 alpha = f_idx - std::floor(f_idx);

    const auto& p0 = frames[i0];
    const auto& p1 = frames[i1];

    MotFramePose out{};
    out.root_translation = {
        p0.root_translation.x + (p1.root_translation.x - p0.root_translation.x) * alpha,
        p0.root_translation.y + (p1.root_translation.y - p0.root_translation.y) * alpha,
        p0.root_translation.z + (p1.root_translation.z - p0.root_translation.z) * alpha,
    };

    const size_t n_bones = (std::min)(p0.bone_euler_rad.size(), p1.bone_euler_rad.size());
    out.bone_euler_rad.resize(n_bones);
    for (size_t b = 0; b < n_bones; ++b) {
        out.bone_euler_rad[b] = {
            p0.bone_euler_rad[b].x + (p1.bone_euler_rad[b].x - p0.bone_euler_rad[b].x) * alpha,
            p0.bone_euler_rad[b].y + (p1.bone_euler_rad[b].y - p0.bone_euler_rad[b].y) * alpha,
            p0.bone_euler_rad[b].z + (p1.bone_euler_rad[b].z - p0.bone_euler_rad[b].z) * alpha,
        };
    }
    return out;
}

MotArchiveEntry MotLoader::load_from_memory(const u8* data, size_t size) {
    MotArchiveEntry entry{};
    if (!data || size < 16) return entry;

    std::vector<u32> offsets;
    size_t min_off = size;
    for (size_t i = 0; i * 4 < min_off && i < 256; ++i) {
        const u32 off = read_le32(data + i * 4);
        if (off == 0 || off > size || (off % 4) != 0) break;
        offsets.push_back(off);
        if (off == size) break;
        if (off < min_off) min_off = off;
    }
    if (offsets.size() < 2) return entry;

    constexpr f32 kShortToRad = kPi / 32768.0f;

    for (size_t c = 0; c + 1 < offsets.size(); ++c) {
        const u32 start = offsets[c];
        const u32 end   = offsets[c + 1];
        if (end <= start || end > size) continue;

        const size_t clip_len = end - start;
        const u8* clip_ptr = data + start;
        const u32 stride = detect_frame_stride(clip_ptr, clip_len);
        if (stride < 16 || clip_len < stride) continue;

        const size_t num_frames = clip_len / stride;
        const size_t bone_count = (stride - 16) / 6;

        MotClip clip{};
        clip.frame_stride = stride;
        clip.frames.reserve(num_frames);

        for (size_t f = 0; f < num_frames; ++f) {
            const u8* fp = clip_ptr + f * stride;
            MotFramePose pose{};
            pose.root_translation = {
                read_f32(fp + 0),
                read_f32(fp + 4),
                read_f32(fp + 8),
            };
            pose.bone_euler_rad.reserve(bone_count);
            for (size_t b = 0; b < bone_count; ++b) {
                const u8* bp = fp + 16 + b * 6;
                pose.bone_euler_rad.push_back({
                    static_cast<f32>(read_s16(bp + 0)) * kShortToRad,
                    static_cast<f32>(read_s16(bp + 2)) * kShortToRad,
                    static_cast<f32>(read_s16(bp + 4)) * kShortToRad,
                });
            }
            clip.frames.push_back(std::move(pose));
        }
        if (!clip.frames.empty()) {
            entry.clips.push_back(std::move(clip));
        }
    }

    entry.is_valid = !entry.clips.empty();
    return entry;
}

MotArchiveEntry MotLoader::load_from_file(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return {};
    const auto sz = static_cast<size_t>(ifs.tellg());
    ifs.seekg(0, std::ios::beg);
    std::vector<u8> buf(sz);
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
    return load_from_memory(buf.data(), buf.size());
}

} // namespace hotd3::formats
