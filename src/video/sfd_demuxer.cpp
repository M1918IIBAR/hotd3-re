// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdio>
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define PL_MPEG_IMPLEMENTATION
#include "pl_mpeg.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include "video/sfd_demuxer.h"

#include <algorithm>
#include <cstring>

namespace hotd3 {

namespace {

void video_load_callback(plm_buffer_t* /*buf*/, void* user) {
    auto* self = static_cast<SfdDemuxer*>(user);
    if (self) {
        self->pump_packets(PLM_DEMUX_PACKET_VIDEO_1);
    }
}

} // namespace

SfdDemuxer::SfdDemuxer() = default;

SfdDemuxer::~SfdDemuxer() {
    close();
}

bool SfdDemuxer::open(const std::string& path) {
    close();

    file_buf_ = plm_buffer_create_with_filename(path.c_str());
    if (!file_buf_) {
        std::fprintf(stderr, "[SfdDemuxer] Failed to open file: %s\n", path.c_str());
        return false;
    }

    demux_ = plm_demux_create(file_buf_, TRUE);
    if (!demux_ || !plm_demux_has_headers(demux_)) {
        std::fprintf(stderr, "[SfdDemuxer] Invalid MPEG/SFD stream headers: %s\n", path.c_str());
        close();
        return false;
    }

    // Read duration once upfront (returns 0 or valid seconds)
    const double dur = plm_demux_get_duration(demux_, PLM_DEMUX_PACKET_VIDEO_1);
    duration_ = (dur > 0.0) ? dur : 0.0;
    plm_demux_rewind(demux_);

    video_buf_ = plm_buffer_create_with_capacity(256 * 1024);
    if (!video_buf_) {
        close();
        return false;
    }
    plm_buffer_set_load_callback(video_buf_, video_load_callback, this);

    video_dec_ = plm_video_create_with_buffer(video_buf_, TRUE);
    if (!video_dec_) {
        close();
        return false;
    }

    // Prime initial packets so sequence header dimensions & framerate are available
    pump_packets(PLM_DEMUX_PACKET_VIDEO_1);
    if (!plm_video_has_header(video_dec_)) {
        std::fprintf(stderr, "[SfdDemuxer] No MPEG-1 video sequence header found: %s\n", path.c_str());
        close();
        return false;
    }

    width_  = static_cast<u32>(plm_video_get_width(video_dec_));
    height_ = static_cast<u32>(plm_video_get_height(video_dec_));
    const double fps = plm_video_get_framerate(video_dec_);
    framerate_ = (fps > 1.0 && fps <= 120.0) ? fps : 29.97;

    rgba_buffer_.assign(static_cast<size_t>(width_) * height_ * 4, 255);
    adx_stream_.reset();
    audio_codec_ = AudioCodec::Unknown;
    audio_initialized_ = false;
    has_ended_ = false;
    video_time_ = 0.0;
    is_open_ = true;

    std::printf("[SfdDemuxer] Opened %s (%ux%u @ %.2f fps, dur=%.1fs)\n",
                path.c_str(), width_, height_, framerate_, duration_);
    return true;
}

void SfdDemuxer::close() {
    if (mp2_dec_) {
        plm_audio_destroy(mp2_dec_);
        mp2_dec_ = nullptr;
        mp2_buf_ = nullptr; // owned/destroyed by mp2_dec_
    }
    if (video_dec_) {
        plm_video_destroy(video_dec_);
        video_dec_ = nullptr;
        video_buf_ = nullptr; // owned/destroyed by video_dec_
    }
    if (demux_) {
        plm_demux_destroy(demux_);
        demux_ = nullptr;
        file_buf_ = nullptr; // owned/destroyed by demux_
    }
    rgba_buffer_.clear();
    pcm_scratch_.clear();
    adx_stream_.reset();
    audio_codec_ = AudioCodec::Unknown;
    audio_initialized_ = false;
    is_open_ = false;
    has_ended_ = false;
    width_ = 0;
    height_ = 0;
    video_time_ = 0.0;
}

void SfdDemuxer::pump_packets(int target_type) {
    if (!demux_) return;

    plm_packet_t* pkt = nullptr;
    while ((pkt = plm_demux_decode(demux_)) != nullptr) {
        if (pkt->type == PLM_DEMUX_PACKET_VIDEO_1 && video_buf_) {
            // CRI Sofdec / TMPGEnc MPEG-1 extension: "IDCPREC\00000000800000003"
            if (video_dec_ && pkt->length >= 24) {
                static constexpr const char kIdcTag[] = "IDCPREC";
                for (size_t i = 0; i + 24 <= pkt->length; ++i) {
                    if (std::memcmp(pkt->data + i, kIdcTag, 8) == 0 && pkt->data[i + 23] >= '0' && pkt->data[i + 23] <= '3') {
                        plm_video_set_intra_dc_precision(video_dec_, pkt->data[i + 23] - '0');
                        break;
                    }
                }
            }
            plm_buffer_write(video_buf_, pkt->data, pkt->length);
        } else if (pkt->type == PLM_DEMUX_PACKET_AUDIO_1) {
            handle_audio_packet(pkt->data, pkt->length);
        }

        if (pkt->type == target_type) {
            return;
        }
    }

    if (plm_demux_has_ended(demux_)) {
        if (video_buf_) plm_buffer_signal_end(video_buf_);
        if (mp2_buf_)   plm_buffer_signal_end(mp2_buf_);
    }
}

void SfdDemuxer::handle_audio_packet(const u8* data, size_t length) {
    if (!data || length == 0) return;

    if (audio_codec_ == AudioCodec::Unknown && length >= 2) {
        if (data[0] == 0x80 && data[1] == 0x00) {
            audio_codec_ = AudioCodec::Adx;
        } else {
            audio_codec_ = AudioCodec::Mp2;
            mp2_buf_ = plm_buffer_create_with_capacity(64 * 1024);
            if (mp2_buf_) {
                mp2_dec_ = plm_audio_create_with_buffer(mp2_buf_, TRUE);
            }
        }
    }

    if (audio_codec_ == AudioCodec::Adx) {
        pcm_scratch_.clear();
        if (adx_stream_.feed(data, length, pcm_scratch_)) {
            if (!audio_initialized_) {
                audio_initialized_ = true;
                if (on_audio_init_) {
                    on_audio_init_(adx_stream_.sample_rate(), adx_stream_.channels());
                }
            }
            if (!pcm_scratch_.empty() && on_audio_pcm_) {
                const size_t ch = (adx_stream_.channels() > 0) ? adx_stream_.channels() : 2;
                on_audio_pcm_(pcm_scratch_.data(), pcm_scratch_.size() / ch);
            }
        }
    } else if (audio_codec_ == AudioCodec::Mp2 && mp2_buf_ && mp2_dec_) {
        plm_buffer_write(mp2_buf_, const_cast<u8*>(data), length);
        while (plm_samples_t* smp = plm_audio_decode(mp2_dec_)) {
            if (!audio_initialized_) {
                audio_initialized_ = true;
                const int sr = plm_audio_get_samplerate(mp2_dec_);
                if (on_audio_init_) {
                    on_audio_init_(sr > 0 ? static_cast<u32>(sr) : 44100u, 2u);
                }
            }
            if (smp->count > 0 && on_audio_pcm_) {
                pcm_scratch_.resize(static_cast<size_t>(smp->count) * 2);
                for (unsigned int i = 0; i < smp->count * 2; ++i) {
                    const float clamped = std::clamp(smp->interleaved[i], -1.0f, 1.0f);
                    pcm_scratch_[i] = static_cast<s16>(clamped * 32767.0f);
                }
                on_audio_pcm_(pcm_scratch_.data(), smp->count);
            }
        }
    }
}

bool SfdDemuxer::decode_next_frame() {
    if (!is_open_ || !video_dec_ || has_ended_) return false;

    plm_frame_t* frame = plm_video_decode(video_dec_);
    if (!frame) {
        if (plm_video_has_ended(video_dec_) || (demux_ && plm_demux_has_ended(demux_))) {
            has_ended_ = true;
        }
        return false;
    }

    if (rgba_buffer_.size() == static_cast<size_t>(width_) * height_ * 4) {
        plm_frame_to_rgba(frame, rgba_buffer_.data(), static_cast<int>(width_ * 4));
    }
    video_time_ = plm_video_get_time(video_dec_);
    return true;
}

} // namespace hotd3
