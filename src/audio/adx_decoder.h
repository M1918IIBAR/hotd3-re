// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// CRI ADX audio decoder — decodes ADX compressed streams to 16-bit PCM

#pragma once

#include "core/types.h"
#include <vector>
#include <string>
#include <filesystem>

namespace hotd3::audio {

struct AdxAudioData {
    u32 sample_rate = 48000;
    u16 channels = 2;
    u32 total_samples = 0;
    bool has_loop = false;
    u32 loop_start_sample = 0;
    u32 loop_end_sample = 0;
    std::vector<s16> pcm_samples; // Interleaved 16-bit signed PCM
    bool is_valid = false;
};

class AdxStreamDecoder {
public:
    void reset();
    // Feeds compressed ADX bytes (starting with 0x80 0x00 header) and appends decoded
    // interleaved s16 PCM samples into out_pcm. Returns true once header is parsed.
    bool feed(const u8* data, size_t size, std::vector<s16>& out_pcm);

    bool header_ready() const { return header_parsed_; }
    u32  sample_rate() const { return sample_rate_; }
    u16  channels() const { return channels_; }

private:
    bool header_parsed_ = false;
    bool failed_ = false;
    u32  sample_rate_ = 48000;
    u16  channels_ = 2;
    u8   block_size_ = 18;
    u32  total_samples_ = 0;
    u32  samples_decoded_ = 0;
    f64  coef1_ = 0.0;
    f64  coef2_ = 0.0;
    f64  hist1_[2] = { 0.0, 0.0 };
    f64  hist2_[2] = { 0.0, 0.0 };
    std::vector<u8> buffer_;
    size_t consumed_ = 0;
};

class AdxDecoder {
public:
    static AdxAudioData decode_from_memory(const u8* data, size_t size);
    static AdxAudioData decode_from_file(const std::filesystem::path& path);
};

} // namespace hotd3::audio
