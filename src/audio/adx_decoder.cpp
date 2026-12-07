// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/adx_decoder.h"
#include <fstream>
#include <cmath>
#include <iostream>
#include <algorithm>

namespace hotd3::audio {

static inline u16 read_be16(const u8* p) {
    return static_cast<u16>((p[0] << 8) | p[1]);
}

static inline u32 read_be32(const u8* p) {
    return (static_cast<u32>(p[0]) << 24) |
           (static_cast<u32>(p[1]) << 16) |
           (static_cast<u32>(p[2]) << 8)  |
           (static_cast<u32>(p[3]));
}

void AdxStreamDecoder::reset() {
    header_parsed_ = false;
    failed_ = false;
    sample_rate_ = 48000;
    channels_ = 2;
    block_size_ = 18;
    total_samples_ = 0;
    samples_decoded_ = 0;
    coef1_ = 0.0;
    coef2_ = 0.0;
    hist1_[0] = hist1_[1] = 0.0;
    hist2_[0] = hist2_[1] = 0.0;
    buffer_.clear();
    consumed_ = 0;
}

bool AdxStreamDecoder::feed(const u8* data, size_t size, std::vector<s16>& out_pcm) {
    if (failed_) return false;
    if (data && size > 0) {
        buffer_.insert(buffer_.end(), data, data + size);
    }

    if (!header_parsed_) {
        if (buffer_.size() - consumed_ < 20) return false;
        const u8* hdr = buffer_.data() + consumed_;
        if (hdr[0] != 0x80 || hdr[1] != 0x00) {
            failed_ = true;
            return false;
        }
        const u16 copyright_offset = read_be16(hdr + 2);
        const u8 block_size = hdr[5];
        const u8 sample_bitdepth = hdr[6];
        const u8 channels = hdr[7];
        const u32 sample_rate = read_be32(hdr + 8);
        const u32 total_samples = read_be32(hdr + 12);
        const u16 highpass_freq = read_be16(hdr + 16);

        if (channels == 0 || channels > 2 || block_size != 18 || sample_bitdepth != 4 || sample_rate == 0) {
            failed_ = true;
            return false;
        }

        const size_t data_offset = static_cast<size_t>(copyright_offset) + 4;
        if (buffer_.size() - consumed_ < data_offset) return false;

        const f64 freq = (highpass_freq > 0) ? static_cast<f64>(highpass_freq) : 500.0;
        const f64 a = std::sqrt(2.0) - std::cos(2.0 * 3.14159265358979323846 * freq / sample_rate);
        const f64 b = std::sqrt(2.0) - 1.0;
        const f64 c = (a - std::sqrt((a + b) * (a - b))) / b;

        sample_rate_ = sample_rate;
        channels_ = channels;
        block_size_ = block_size;
        total_samples_ = total_samples;
        samples_decoded_ = 0;
        coef1_ = 2.0 * c;
        coef2_ = -(c * c);
        hist1_[0] = hist1_[1] = 0.0;
        hist2_[0] = hist2_[1] = 0.0;
        consumed_ += data_offset;
        header_parsed_ = true;
    }

    constexpr u32 SAMPLES_PER_BLOCK = 32;
    const size_t group_bytes = static_cast<size_t>(block_size_) * channels_;

    while ((buffer_.size() - consumed_) >= group_bytes &&
           (total_samples_ == 0 || samples_decoded_ < total_samples_)) {
        const u8* cur = buffer_.data() + consumed_;
        const u32 chunk_samples = (total_samples_ > 0)
            ? (std::min)(SAMPLES_PER_BLOCK, total_samples_ - samples_decoded_)
            : SAMPLES_PER_BLOCK;

        const size_t base_out = out_pcm.size();
        out_pcm.resize(base_out + static_cast<size_t>(chunk_samples) * channels_, 0);

        for (u8 ch = 0; ch < channels_; ++ch) {
            const u8* block = cur + (ch * block_size_);
            const s16 scale = static_cast<s16>(read_be16(block));

            for (u32 s = 0; s < chunk_samples; ++s) {
                const u8 byte_val = block[2 + (s / 2)];
                s8 nibble = (s % 2 == 0) ? static_cast<s8>((byte_val >> 4) & 0x0F)
                                         : static_cast<s8>(byte_val & 0x0F);
                if (nibble & 0x08) {
                    nibble |= static_cast<s8>(0xF0);
                }

                const f64 sample = (nibble * scale) + (coef1_ * hist1_[ch]) + (coef2_ * hist2_[ch]);
                hist2_[ch] = hist1_[ch];
                hist1_[ch] = sample;

                const s32 clamped = std::clamp(static_cast<s32>(std::round(sample)), -32768, 32767);
                out_pcm[base_out + static_cast<size_t>(s) * channels_ + ch] = static_cast<s16>(clamped);
            }
        }

        consumed_ += group_bytes;
        samples_decoded_ += chunk_samples;
    }

    // Periodically compact consumed buffer bytes
    if (consumed_ >= 16384) {
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<ptrdiff_t>(consumed_));
        consumed_ = 0;
    }

    return header_parsed_;
}

AdxAudioData AdxDecoder::decode_from_memory(const u8* data, size_t size) {
    AdxAudioData audio{};
    if (!data || size < 24) {
        std::cerr << "[AdxDecoder] Buffer too small for ADX header\n";
        return audio;
    }

    if (data[0] != 0x80 || data[1] != 0x00) {
        std::cerr << "[AdxDecoder] Invalid ADX signature\n";
        return audio;
    }

    const u16 copyright_offset = read_be16(data + 2);
    if (copyright_offset >= 32) {
        const u16 loop_flag = read_be16(data + 24);
        if (loop_flag == 1) {
            audio.has_loop = true;
            audio.loop_start_sample = read_be32(data + 28);
            audio.loop_end_sample = read_be32(data + 32);
        }
    }

    AdxStreamDecoder stream;
    if (!stream.feed(data, size, audio.pcm_samples)) {
        std::cerr << "[AdxDecoder] Failed to decode ADX stream\n";
        return audio;
    }

    audio.sample_rate = stream.sample_rate();
    audio.channels = stream.channels();
    audio.total_samples = read_be32(data + 12);
    audio.is_valid = !audio.pcm_samples.empty();
    return audio;
}

AdxAudioData AdxDecoder::decode_from_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        std::cerr << "[AdxDecoder] Failed to open: " << path << "\n";
        return {};
    }

    auto file_size = static_cast<size_t>(file.tellg());
    file.seekg(0, std::ios::beg);

    std::vector<u8> buffer(file_size);
    file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(file_size));

    return decode_from_memory(buffer.data(), file_size);
}

} // namespace hotd3::audio
