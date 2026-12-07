// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// FMV / .SFD Video player (Sofdec MPEG-1 + CRI ADX playback)

#pragma once

#include "core/types.h"
#include "render/renderer.h"

#include <memory>
#include <string>

namespace hotd3 {

class AudioManager;
class SfdDemuxer;

class VideoPlayer {
public:
    VideoPlayer();
    ~VideoPlayer();

    bool init();
    void shutdown();

    void set_audio_manager(AudioManager* audio) { audio_ = audio; }

    bool open_file(const std::string& path);
    void play();
    void pause();
    void stop();

    bool is_playing() const { return is_playing_; }
    bool has_finished() const { return has_finished_; }

    void update(f64 dt);
    void render(IRenderer* renderer);

private:
    bool initialized_ = false;
    bool is_playing_ = false;
    bool has_finished_ = false;

    std::string current_video_path_;
    f64 current_playback_time_ = 0.0;
    f64 frame_accum_ = 0.0;
    f64 video_duration_ = 0.0;
    f64 video_fps_ = 29.97;
    u32 video_width_ = 640;
    u32 video_height_ = 480;

    bool frame_dirty_ = false;

    std::unique_ptr<SfdDemuxer> demuxer_;
    AudioManager* audio_ = nullptr;
    IRenderer*    last_renderer_ = nullptr;
    TextureHandle video_texture_{};
    u32           tex_width_ = 0;
    u32           tex_height_ = 0;
};

} // namespace hotd3
