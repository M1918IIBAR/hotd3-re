// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// CRI Sofdec (.SFD) demuxer: MPEG-1 video (via pl_mpeg) + streaming CRI ADX / MP2 audio

#pragma once

#include "core/types.h"
#include "audio/adx_decoder.h"

#include <functional>
#include <string>
#include <vector>

struct plm_buffer_t;
struct plm_demux_t;
struct plm_video_t;
struct plm_audio_t;

namespace hotd3 {

class SfdDemuxer {
public:
    using AudioInitCallback = std::function<void(u32 sample_rate, u32 channels)>;
    using AudioPcmCallback  = std::function<void(const s16* interleaved_samples, size_t frame_count)>;

    SfdDemuxer();
    ~SfdDemuxer();

    bool open(const std::string& path);
    void close();

    // Decodes one MPEG-1 video frame into the internal RGBA8 buffer.
    // Audio packets encountered while demuxing are decoded and dispatched to callbacks.
    bool decode_next_frame();

    void set_audio_callbacks(AudioInitCallback on_init, AudioPcmCallback on_pcm) {
        on_audio_init_ = std::move(on_init);
        on_audio_pcm_  = std::move(on_pcm);
    }

    bool is_open() const { return is_open_; }
    bool has_ended() const { return has_ended_; }
    u32  width() const { return width_; }
    u32  height() const { return height_; }
    f64  framerate() const { return framerate_; }
    f64  duration() const { return duration_; }
    f64  video_time() const { return video_time_; }
    const u8* rgba_data() const { return rgba_buffer_.empty() ? nullptr : rgba_buffer_.data(); }

    void pump_packets(int target_type);

private:
    enum class AudioCodec { Unknown, Adx, Mp2 };

    void handle_audio_packet(const u8* data, size_t length);

    plm_buffer_t* file_buf_  = nullptr;
    plm_demux_t*  demux_     = nullptr;
    plm_buffer_t* video_buf_ = nullptr;
    plm_video_t*  video_dec_ = nullptr;
    plm_buffer_t* mp2_buf_   = nullptr;
    plm_audio_t*  mp2_dec_   = nullptr;

    bool is_open_ = false;
    bool has_ended_ = false;
    u32  width_ = 0;
    u32  height_ = 0;
    f64  framerate_ = 29.97;
    f64  duration_ = 0.0;
    f64  video_time_ = 0.0;

    std::vector<u8> rgba_buffer_;

    AudioCodec              audio_codec_ = AudioCodec::Unknown;
    bool                    audio_initialized_ = false;
    audio::AdxStreamDecoder adx_stream_;
    std::vector<s16>        pcm_scratch_;

    AudioInitCallback on_audio_init_;
    AudioPcmCallback  on_audio_pcm_;
};

} // namespace hotd3
