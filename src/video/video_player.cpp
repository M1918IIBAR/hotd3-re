// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "video/video_player.h"
#include "video/sfd_demuxer.h"
#include "audio/audio_manager.h"
#include "render/renderer.h"

#include <cstdio>
#include <filesystem>

namespace hotd3 {

VideoPlayer::VideoPlayer() = default;

VideoPlayer::~VideoPlayer() {
    shutdown();
}

bool VideoPlayer::init() {
    std::printf("[Video] Initializing video player...\n");
    demuxer_ = std::make_unique<SfdDemuxer>();
    initialized_ = true;
    return true;
}

void VideoPlayer::shutdown() {
    stop();
    demuxer_.reset();
    if (last_renderer_ && video_texture_.valid()) {
        last_renderer_->destroy_texture(video_texture_);
    }
    video_texture_ = {};
    tex_width_ = 0;
    tex_height_ = 0;
    last_renderer_ = nullptr;
    initialized_ = false;
}

bool VideoPlayer::open_file(const std::string& path) {
    stop();

    if (!std::filesystem::exists(path)) {
        std::fprintf(stderr, "[Video] File not found: %s\n", path.c_str());
        return false;
    }

    if (!demuxer_) {
        demuxer_ = std::make_unique<SfdDemuxer>();
    }

    demuxer_->set_audio_callbacks(
        [this](u32 sr, u32 ch) {
            if (audio_) audio_->start_stream(sr, ch);
        },
        [this](const s16* pcm, size_t frames) {
            if (audio_) audio_->push_stream_pcm(pcm, frames);
        });

    if (!demuxer_->open(path)) {
        return false;
    }

    current_video_path_    = path;
    current_playback_time_ = 0.0;
    frame_accum_           = 0.0;
    video_width_           = demuxer_->width();
    video_height_          = demuxer_->height();
    video_fps_             = demuxer_->framerate();
    video_duration_        = demuxer_->duration();
    has_finished_          = false;
    frame_dirty_           = false;

    // Decode initial frame so first render already has valid pixels
    if (demuxer_->decode_next_frame()) {
        frame_dirty_ = true;
    }

    return true;
}

void VideoPlayer::play() {
    if (current_video_path_.empty() || !demuxer_ || !demuxer_->is_open()) return;
    is_playing_ = true;
    has_finished_ = false;
}

void VideoPlayer::pause() {
    is_playing_ = false;
}

void VideoPlayer::stop() {
    is_playing_ = false;
    current_playback_time_ = 0.0;
    frame_accum_ = 0.0;
    frame_dirty_ = false;
    current_video_path_.clear();

    if (audio_) {
        audio_->stop_stream();
    }
    if (demuxer_) {
        demuxer_->close();
    }
    if (last_renderer_ && video_texture_.valid()) {
        last_renderer_->destroy_texture(video_texture_);
        video_texture_ = {};
        tex_width_ = 0;
        tex_height_ = 0;
    }
}

void VideoPlayer::update(f64 dt) {
    if (!is_playing_ || !demuxer_ || !demuxer_->is_open()) return;

    current_playback_time_ += dt;
    frame_accum_ += dt;

    const f64 frame_period = (video_fps_ > 0.0) ? (1.0 / video_fps_) : (1.0 / 29.97);
    int max_catchup = 3;
    while (frame_accum_ >= frame_period && max_catchup-- > 0) {
        frame_accum_ -= frame_period;
        if (demuxer_->decode_next_frame()) {
            frame_dirty_ = true;
        } else if (demuxer_->has_ended()) {
            has_finished_ = true;
            is_playing_ = false;
            if (audio_) audio_->stop_stream();
            break;
        }
    }
}

void VideoPlayer::render(IRenderer* renderer) {
    if (!renderer || !is_playing_ || !demuxer_ || !demuxer_->is_open()) return;

    last_renderer_ = renderer;

    const u32 w = demuxer_->width();
    const u32 h = demuxer_->height();
    const u8* rgba = demuxer_->rgba_data();
    if (w == 0 || h == 0 || !rgba) return;

    if (!video_texture_.valid() || tex_width_ != w || tex_height_ != h) {
        if (video_texture_.valid()) {
            renderer->destroy_texture(video_texture_);
        }
        video_texture_ = renderer->create_dynamic_texture(w, h, TextureFormat::RGBA8);
        tex_width_ = w;
        tex_height_ = h;
        frame_dirty_ = true;
    }

    if (frame_dirty_ && video_texture_.valid()) {
        renderer->update_texture(video_texture_, rgba, w, h);
        frame_dirty_ = false;
    }

    if (!video_texture_.valid()) return;

    u32 rw = 0, rh = 0;
    renderer->get_resolution(rw, rh);
    const f32 fw = static_cast<f32>(rw > 0 ? rw : 1280);
    const f32 fh = static_cast<f32>(rh > 0 ? rh : 720);

    // Aspect-preserving fullscreen fit (4:3 arcade FMV inside 16:9 or 4:3 window)
    const f32 video_aspect  = static_cast<f32>(w) / static_cast<f32>(h);
    const f32 screen_aspect = fw / fh;
    f32 draw_w = fw;
    f32 draw_h = fh;
    f32 draw_x = 0.0f;
    f32 draw_y = 0.0f;

    if (screen_aspect > video_aspect) {
        draw_h = fh;
        draw_w = fh * video_aspect;
        draw_x = (fw - draw_w) * 0.5f;
    } else {
        draw_w = fw;
        draw_h = fw / video_aspect;
        draw_y = (fh - draw_h) * 0.5f;
    }

    Sprite s{};
    s.texture = video_texture_;
    s.size    = {draw_w, draw_h};
    s.tint    = Color::white();
    renderer->draw_sprite(s, {draw_x, draw_y});
}

} // namespace hotd3
