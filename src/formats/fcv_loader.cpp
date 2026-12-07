// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "formats/fcv_loader.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace hotd3::formats {

namespace {

inline u32 read_le32(const u8* p) {
    return static_cast<u32>(p[0]) |
           (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}

inline f32 read_f32(const u8* p) {
    f32 v = 0.0f;
    std::memcpy(&v, p, sizeof(f32));
    return v;
}

} // namespace

f32 FcvCurve::start_time() const {
    f32 t = 1e9f;
    for (const auto& ch : channels) {
        if (!ch.empty()) t = (std::min)(t, ch.front().time_sec);
    }
    return (t < 1e8f) ? t : 0.0f;
}

f32 FcvCurve::end_time() const {
    f32 t = 0.0f;
    for (const auto& ch : channels) {
        if (!ch.empty()) t = (std::max)(t, ch.back().time_sec);
    }
    return t;
}

f32 FcvCurve::evaluate_channel(u32 channel_idx, f32 time_sec) const {
    if (channel_idx >= kChannelCount) return 0.0f;
    const auto& keys = channels[channel_idx];
    if (keys.empty()) return 0.0f;
    if (keys.size() == 1 || time_sec <= keys.front().time_sec) {
        return keys.front().value;
    }
    if (time_sec >= keys.back().time_sec) {
        return keys.back().value;
    }

    // Find segment [k0, k1] bracketing time_sec
    for (size_t i = 0; i + 1 < keys.size(); ++i) {
        const auto& k0 = keys[i];
        const auto& k1 = keys[i + 1];
        if (time_sec <= k1.time_sec) {
            const f32 dt = k1.time_sec - k0.time_sec;
            if (dt <= 1e-6f) return k1.value;
            // Avoid interpolating out of parked (-1000) cut-in keys
            if (k0.value <= -999.0f && k1.value > -999.0f) return k1.value;

            const f32 s  = std::clamp((time_sec - k0.time_sec) / dt, 0.0f, 1.0f);
            const f32 s2 = s * s;
            const f32 s3 = s2 * s;
            const f32 h00 = 2.0f * s3 - 3.0f * s2 + 1.0f;
            const f32 h10 = s3 - 2.0f * s2 + s;
            const f32 h01 = -2.0f * s3 + 3.0f * s2;
            const f32 h11 = s3 - s2;
            return h00 * k0.value + h10 * (k0.tangent_out * dt) +
                   h01 * k1.value + h11 * (k1.tangent_in * dt);
        }
    }
    return keys.back().value;
}

bool FcvCurve::sample_position(f32 time_sec, Vec3& out_pos) const {
    if (channels[0].empty() && channels[1].empty() && channels[2].empty()) return false;
    out_pos.x = evaluate_channel(0, time_sec);
    out_pos.y = evaluate_channel(1, time_sec);
    out_pos.z = evaluate_channel(2, time_sec);
    return true;
}

bool FcvCurve::sample_secondary(f32 time_sec, Vec3& out_vec) const {
    if (channels[3].empty() && channels[4].empty() && channels[5].empty()) return false;
    out_vec.x = evaluate_channel(3, time_sec);
    out_vec.y = evaluate_channel(4, time_sec);
    out_vec.z = evaluate_channel(5, time_sec);
    return true;
}

FcvArchiveEntry FcvLoader::load_from_memory(const u8* data, size_t size) {
    FcvArchiveEntry entry{};
    if (!data || size < 44) return entry;

    // Header: offset table of ascending/non-zero file offsets up to min_offset
    size_t min_offset = size;
    std::vector<u32> offsets;
    for (size_t i = 0; i * 4 < min_offset && i < 1024; ++i) {
        const u32 off = read_le32(data + i * 4);
        if (off == 0 || off > size || (off % 4) != 0) break;
        if (off == size) break; // Sentinel end offset
        offsets.push_back(off);
        if (off < min_offset) min_offset = off;
    }

    if (offsets.empty()) return entry;

    entry.curves.reserve(offsets.size());
    for (u32 curve_off : offsets) {
        FcvCurve curve{};
        if (static_cast<size_t>(curve_off) + 36 > size) continue;

        u32 counts[FcvCurve::kChannelCount]{};
        for (u32 c = 0; c < FcvCurve::kChannelCount; ++c) {
            const f32 cf = read_f32(data + curve_off + c * 4);
            if (!std::isfinite(cf) || cf < 0.0f || cf > 100000.0f) {
                counts[c] = 0;
            } else {
                counts[c] = static_cast<u32>(cf + 0.5f);
            }
        }

        size_t pos = static_cast<size_t>(curve_off) + 36;
        for (u32 c = 0; c < FcvCurve::kChannelCount; ++c) {
            const u32 n = counts[c];
            if (n == 0 || pos + static_cast<size_t>(n) * 20 > size) {
                pos += static_cast<size_t>(n) * 20;
                continue;
            }
            curve.channels[c].reserve(n);
            for (u32 k = 0; k < n; ++k) {
                const u8* kp = data + pos + k * 20;
                FcvKeyframe kf{};
                kf.frame       = read_f32(kp + 0);
                kf.time_sec    = read_f32(kp + 4);
                kf.tangent_in  = read_f32(kp + 8);
                kf.tangent_out = read_f32(kp + 12);
                kf.value       = read_f32(kp + 16);
                curve.channels[c].push_back(kf);
            }
            pos += static_cast<size_t>(n) * 20;
        }
        entry.curves.push_back(std::move(curve));
    }

    entry.is_valid = !entry.curves.empty();
    return entry;
}

FcvArchiveEntry FcvLoader::load_from_file(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return {};
    const auto sz = static_cast<size_t>(ifs.tellg());
    ifs.seekg(0, std::ios::beg);
    std::vector<u8> buf(sz);
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
    return load_from_memory(buf.data(), buf.size());
}

} // namespace hotd3::formats
