// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/audio_manager.h"
#include "audio/aiff_loader.h"
#include <SDL.h>
#include <cstdio>
#include <cstring>
#include <algorithm>

namespace hotd3 {

AudioManager::AudioManager() = default;

AudioManager::~AudioManager() {
    shutdown();
}

bool AudioManager::init() {
    std::printf("[Audio] Initializing audio subsystem...\n");

    if (SDL_WasInit(SDL_INIT_AUDIO) == 0) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
            std::fprintf(stderr, "[Audio] SDL_InitSubSystem(AUDIO) failed: %s\n", SDL_GetError());
        }
    }

    if (SDL_WasInit(SDL_INIT_AUDIO) != 0) {
        SDL_AudioSpec desired{};
        desired.freq     = 44100;
        desired.format   = AUDIO_S16SYS;
        desired.channels = 2;
        desired.samples  = 1024;
        desired.callback = &AudioManager::sdl_audio_callback;
        desired.userdata = this;

        SDL_AudioSpec obtained{};
        audio_device_id_ = SDL_OpenAudioDevice(nullptr, 0, &desired, &obtained, 0);
        if (audio_device_id_ != 0) {
            output_sample_rate_ = static_cast<u32>(obtained.freq);
            SDL_PauseAudioDevice(audio_device_id_, 0);
            std::printf("[Audio] Opened SDL audio device (%u Hz, %u ch)\n",
                        output_sample_rate_, obtained.channels);
        } else {
            std::fprintf(stderr, "[Audio] SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
        }
    }

    initialized_ = true;
    return true;
}

void AudioManager::shutdown() {
    if (!initialized_) return;
    stop_bgm();
    stop_stream();
    if (audio_device_id_ != 0) {
        SDL_LockAudioDevice(audio_device_id_);
        active_sfx_.clear();
        active_voices_.clear();
        SDL_UnlockAudioDevice(audio_device_id_);
        SDL_CloseAudioDevice(audio_device_id_);
        audio_device_id_ = 0;
    }
    std::printf("[Audio] Audio subsystem shutdown complete\n");
    initialized_ = false;
}

void AudioManager::update(f64 /*dt*/) {
    if (!initialized_) return;
}

void AudioManager::set_paths(const std::filesystem::path& game_data, const std::filesystem::path& extracted) {
    game_data_path_ = game_data;
    extracted_path_ = extracted;
}

void AudioManager::play_bgm(const std::string& track_name, bool loop) {
    if (!initialized_) return;

    // Check cache or load ADX stream
    if (bgm_cache_.find(track_name) == bgm_cache_.end()) {
        auto bgm_file = extracted_path_ / "BGM" / (track_name + ".adx");
        if (std::filesystem::exists(bgm_file)) {
            auto decoded = audio::AdxDecoder::decode_from_file(bgm_file);
            if (decoded.is_valid) {
                std::printf("[Audio] Loaded BGM: %s (%u Hz, %u ch, %u samples)\n",
                            track_name.c_str(), decoded.sample_rate, decoded.channels, decoded.total_samples);
                if (audio_device_id_ != 0) SDL_LockAudioDevice(audio_device_id_);
                bgm_cache_[track_name] = std::move(decoded);
                if (audio_device_id_ != 0) SDL_UnlockAudioDevice(audio_device_id_);
            }
        }
    }

    if (audio_device_id_ != 0) SDL_LockAudioDevice(audio_device_id_);
    current_bgm_track_ = track_name;
    bgm_loop_          = loop;
    bgm_frame_pos_     = 0.0;
    bgm_playing_       = true;
    if (audio_device_id_ != 0) SDL_UnlockAudioDevice(audio_device_id_);

    std::printf("[Audio] Playing BGM: %s (loop=%s)\n", track_name.c_str(), loop ? "true" : "false");
}

void AudioManager::pause_bgm() {
    if (!initialized_) return;
    if (audio_device_id_ != 0) SDL_LockAudioDevice(audio_device_id_);
    bgm_playing_ = false;
    if (audio_device_id_ != 0) SDL_UnlockAudioDevice(audio_device_id_);
    std::printf("[Audio] Paused BGM\n");
}

void AudioManager::resume_bgm() {
    if (!initialized_) return;
    if (audio_device_id_ != 0) SDL_LockAudioDevice(audio_device_id_);
    bgm_playing_ = true;
    if (audio_device_id_ != 0) SDL_UnlockAudioDevice(audio_device_id_);
    std::printf("[Audio] Resumed BGM\n");
}

void AudioManager::stop_bgm() {
    if (!initialized_) return;
    if (audio_device_id_ != 0) SDL_LockAudioDevice(audio_device_id_);
    bgm_playing_ = false;
    bgm_frame_pos_ = 0.0;
    current_bgm_track_.clear();
    if (audio_device_id_ != 0) SDL_UnlockAudioDevice(audio_device_id_);
    std::printf("[Audio] Stopped BGM\n");
}

void AudioManager::play_sfx(const std::string& sound_name, f32 volume) {
    if (!initialized_) return;

    if (sfx_cache_.find(sound_name) == sfx_cache_.end()) {
        // SFX are stored as Apple AIFF files in game_data/media/
        auto sfx_path = game_data_path_ / "media" / (sound_name + ".aif");
        if (std::filesystem::exists(sfx_path)) {
            auto aiff = audio::AiffLoader::load_from_file(sfx_path);
            if (aiff.is_valid) {
                std::printf("[Audio] Loaded SFX: %s (%u Hz, %u ch, %u bit, %zu bytes)\n",
                            sound_name.c_str(), aiff.sample_rate, aiff.channels,
                            aiff.bits_per_sample,
                            aiff.pcm_data.size());
                if (audio_device_id_ != 0) SDL_LockAudioDevice(audio_device_id_);
                sfx_cache_[sound_name] = std::move(aiff);
                if (audio_device_id_ != 0) SDL_UnlockAudioDevice(audio_device_id_);
            } else {
                std::fprintf(stderr, "[Audio] Failed to load SFX: %s\n", sfx_path.string().c_str());
            }
        } else {
            std::fprintf(stderr, "[Audio] SFX file not found: %s\n", sfx_path.string().c_str());
        }
    }

    auto it = sfx_cache_.find(sound_name);
    if (it != sfx_cache_.end() && it->second.is_valid && !it->second.pcm_data.empty()) {
        if (audio_device_id_ != 0) SDL_LockAudioDevice(audio_device_id_);
        active_sfx_.push_back({ &it->second, 0.0, volume });
        if (audio_device_id_ != 0) SDL_UnlockAudioDevice(audio_device_id_);
    }

    std::printf("[Audio] Play SFX: %s (vol=%.2f)\n", sound_name.c_str(), volume * sfx_volume_ * master_volume_);
}

void AudioManager::play_voice(const std::string& voice_name, f32 volume) {
    if (!initialized_ || voice_name.empty()) return;

    if (voice_cache_.find(voice_name) == voice_cache_.end()) {
        auto voice_file = extracted_path_ / "VOICE_US" / (voice_name + ".adx");
        if (std::filesystem::exists(voice_file)) {
            auto decoded = audio::AdxDecoder::decode_from_file(voice_file);
            if (decoded.is_valid) {
                if (audio_device_id_ != 0) SDL_LockAudioDevice(audio_device_id_);
                voice_cache_[voice_name] = std::move(decoded);
                if (audio_device_id_ != 0) SDL_UnlockAudioDevice(audio_device_id_);
            }
        }
    }

    auto it = voice_cache_.find(voice_name);
    if (it != voice_cache_.end() && it->second.is_valid && !it->second.pcm_samples.empty()) {
        if (audio_device_id_ != 0) SDL_LockAudioDevice(audio_device_id_);
        active_voices_.push_back({ &it->second, 0.0, volume });
        if (audio_device_id_ != 0) SDL_UnlockAudioDevice(audio_device_id_);
        std::printf("[Audio] Play Voice: %s (vol=%.2f)\n", voice_name.c_str(), volume * voice_volume_ * master_volume_);
    }
}

void AudioManager::start_stream(u32 sample_rate, u32 channels) {
    if (!initialized_) return;
    if (audio_device_id_ != 0) SDL_LockAudioDevice(audio_device_id_);
    stream_sample_rate_ = (sample_rate > 0) ? sample_rate : 48000;
    stream_channels_    = (channels == 1 || channels == 2) ? channels : 2;
    stream_pcm_.clear();
    stream_frame_pos_   = 0.0;
    stream_active_      = true;
    if (audio_device_id_ != 0) SDL_UnlockAudioDevice(audio_device_id_);
}

void AudioManager::push_stream_pcm(const s16* interleaved_samples, size_t frame_count) {
    if (!initialized_ || !interleaved_samples || frame_count == 0) return;
    if (audio_device_id_ != 0) SDL_LockAudioDevice(audio_device_id_);
    if (!stream_active_) {
        if (audio_device_id_ != 0) SDL_UnlockAudioDevice(audio_device_id_);
        return;
    }

    const size_t ch = (stream_channels_ > 0) ? stream_channels_ : 2;
    // Cap queued stream audio at ~2 seconds to bound latency/memory
    const size_t max_frames = static_cast<size_t>(stream_sample_rate_) * 2;
    const size_t consumed = static_cast<size_t>(stream_frame_pos_);
    if (consumed >= 4096) {
        const size_t drop = consumed;
        if (drop * ch < stream_pcm_.size()) {
            stream_pcm_.erase(stream_pcm_.begin(), stream_pcm_.begin() + static_cast<ptrdiff_t>(drop * ch));
            stream_frame_pos_ -= static_cast<f64>(drop);
        } else {
            stream_pcm_.clear();
            stream_frame_pos_ = 0.0;
        }
    }
    const size_t current_frames = stream_pcm_.size() / ch;
    if (current_frames + frame_count <= max_frames) {
        stream_pcm_.insert(stream_pcm_.end(), interleaved_samples, interleaved_samples + frame_count * ch);
    }
    if (audio_device_id_ != 0) SDL_UnlockAudioDevice(audio_device_id_);
}

void AudioManager::stop_stream() {
    if (!initialized_) return;
    if (audio_device_id_ != 0) SDL_LockAudioDevice(audio_device_id_);
    stream_active_ = false;
    stream_pcm_.clear();
    stream_frame_pos_ = 0.0;
    if (audio_device_id_ != 0) SDL_UnlockAudioDevice(audio_device_id_);
}

void AudioManager::set_master_volume(f32 volume) {
    master_volume_ = std::clamp(volume, 0.0f, 1.0f);
}

void AudioManager::set_bgm_volume(f32 volume) {
    bgm_volume_ = std::clamp(volume, 0.0f, 1.0f);
}

void AudioManager::set_sfx_volume(f32 volume) {
    sfx_volume_ = std::clamp(volume, 0.0f, 1.0f);
}

void AudioManager::set_voice_volume(f32 volume) {
    voice_volume_ = std::clamp(volume, 0.0f, 1.0f);
}

void AudioManager::sdl_audio_callback(void* userdata, u8* stream, int len) {
    if (!userdata || !stream || len <= 0) return;
    auto* self = static_cast<AudioManager*>(userdata);
    std::memset(stream, 0, static_cast<size_t>(len));
    const size_t frame_count = static_cast<size_t>(len) / (sizeof(s16) * 2);
    self->mix_audio(reinterpret_cast<s16*>(stream), frame_count);
}

void AudioManager::mix_audio(s16* out_samples, size_t frame_count) {
    if (!out_samples || frame_count == 0 || output_sample_rate_ == 0) return;

    std::vector<s32> accum(frame_count * 2, 0);

    // 1. Mix active BGM
    if (bgm_playing_ && !current_bgm_track_.empty()) {
        auto bit = bgm_cache_.find(current_bgm_track_);
        if (bit != bgm_cache_.end() && bit->second.is_valid && !bit->second.pcm_samples.empty()) {
            const auto& bgm = bit->second;
            const u32 ch = (bgm.channels > 0) ? bgm.channels : 1;
            const size_t total_frames = bgm.pcm_samples.size() / ch;
            const f64 step = static_cast<f64>(bgm.sample_rate) / static_cast<f64>(output_sample_rate_);
            const f32 gain = bgm_volume_ * master_volume_;

            for (size_t i = 0; i < frame_count && total_frames > 0; ++i) {
                size_t idx = static_cast<size_t>(bgm_frame_pos_);
                if (idx >= total_frames) {
                    if (bgm_loop_) {
                        const size_t loop_start = (bgm.has_loop && bgm.loop_start_sample < total_frames)
                            ? bgm.loop_start_sample : 0;
                        bgm_frame_pos_ = static_cast<f64>(loop_start);
                        idx = loop_start;
                    } else {
                        bgm_playing_ = false;
                        break;
                    }
                }

                const s32 l = bgm.pcm_samples[idx * ch];
                const s32 r = (ch > 1) ? bgm.pcm_samples[idx * ch + 1] : l;
                accum[i * 2]     += static_cast<s32>(l * gain);
                accum[i * 2 + 1] += static_cast<s32>(r * gain);
                bgm_frame_pos_ += step;
            }
        }
    }

    // 2. Mix streaming PCM (FMV / Sofdec audio)
    if (stream_active_ && !stream_pcm_.empty() && stream_sample_rate_ > 0) {
        const size_t ch = (stream_channels_ > 0) ? stream_channels_ : 2;
        const size_t total_frames = stream_pcm_.size() / ch;
        const f64 step = static_cast<f64>(stream_sample_rate_) / static_cast<f64>(output_sample_rate_);
        const f32 gain = bgm_volume_ * master_volume_;

        for (size_t i = 0; i < frame_count; ++i) {
            const size_t idx = static_cast<size_t>(stream_frame_pos_);
            if (idx >= total_frames) break;
            const s32 l = stream_pcm_[idx * ch];
            const s32 r = (ch > 1) ? stream_pcm_[idx * ch + 1] : l;
            accum[i * 2]     += static_cast<s32>(l * gain);
            accum[i * 2 + 1] += static_cast<s32>(r * gain);
            stream_frame_pos_ += step;
        }
    }

    // 3. Mix active one-shot SFX
    for (size_t v = 0; v < active_sfx_.size();) {
        auto& voice = active_sfx_[v];
        const auto* aiff = voice.data;
        if (!aiff || aiff->channels == 0 || aiff->bits_per_sample != 16) {
            active_sfx_.erase(active_sfx_.begin() + static_cast<ptrdiff_t>(v));
            continue;
        }

        const size_t ch = aiff->channels;
        const size_t total_frames = aiff->pcm_data.size() / (sizeof(s16) * ch);
        const s16* pcm = reinterpret_cast<const s16*>(aiff->pcm_data.data());
        const f64 step = static_cast<f64>(aiff->sample_rate) / static_cast<f64>(output_sample_rate_);
        const f32 gain = voice.volume * sfx_volume_ * master_volume_;

        bool finished = false;
        for (size_t i = 0; i < frame_count; ++i) {
            const size_t idx = static_cast<size_t>(voice.frame_pos);
            if (idx >= total_frames) {
                finished = true;
                break;
            }
            const s32 l = pcm[idx * ch];
            const s32 r = (ch > 1) ? pcm[idx * ch + 1] : l;
            accum[i * 2]     += static_cast<s32>(l * gain);
            accum[i * 2 + 1] += static_cast<s32>(r * gain);
            voice.frame_pos += step;
        }

        if (finished) {
            active_sfx_.erase(active_sfx_.begin() + static_cast<ptrdiff_t>(v));
        } else {
            ++v;
        }
    }

    // 4. Mix active one-shot VOICE_US lines
    for (size_t v = 0; v < active_voices_.size();) {
        auto& voice = active_voices_[v];
        const auto* adx = voice.data;
        if (!adx || adx->channels == 0 || adx->sample_rate == 0 || adx->pcm_samples.empty()) {
            active_voices_.erase(active_voices_.begin() + static_cast<ptrdiff_t>(v));
            continue;
        }

        const size_t ch = adx->channels;
        const size_t total_frames = adx->pcm_samples.size() / ch;
        const f64 step = static_cast<f64>(adx->sample_rate) / static_cast<f64>(output_sample_rate_);
        const f32 gain = voice.volume * voice_volume_ * master_volume_;

        bool finished = false;
        for (size_t i = 0; i < frame_count; ++i) {
            const size_t idx = static_cast<size_t>(voice.frame_pos);
            if (idx >= total_frames) {
                finished = true;
                break;
            }
            const s32 l = adx->pcm_samples[idx * ch];
            const s32 r = (ch > 1) ? adx->pcm_samples[idx * ch + 1] : l;
            accum[i * 2]     += static_cast<s32>(l * gain);
            accum[i * 2 + 1] += static_cast<s32>(r * gain);
            voice.frame_pos += step;
        }

        if (finished) {
            active_voices_.erase(active_voices_.begin() + static_cast<ptrdiff_t>(v));
        } else {
            ++v;
        }
    }

    // 5. Clamp to 16-bit signed PCM
    for (size_t i = 0; i < frame_count * 2; ++i) {
        accum[i] = std::clamp(accum[i], -32768, 32767);
        out_samples[i] = static_cast<s16>(accum[i]);
    }
}

} // namespace hotd3
