// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/game.h"
#include "core/asset_installer.h"
#include "core/setup_wizard.h"
#include "recomp/recomp_runner.h"
#include "render/renderer.h"
#include "input/input_manager.h"
#include "audio/audio_manager.h"
#include "scene/scene_manager.h"
#include "ui/hud.h"
#include "ui/game_font.h"
#include "ui/bitmap_font.h"
#include "physics/hit_detection.h"
#include "formats/format_registry.h"
#include "formats/dds_loader.h"
#include "video/video_player.h"
#include "gameplay/enemy_manager.h"

#include <SDL.h>
#include <algorithm>
#include <cstdio>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace hotd3 {

namespace {

Vec3 normalize_vec3(const Vec3& v) {
    f32 len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len <= 1e-6f) return {0.0f, 0.0f, 1.0f};
    return {v.x / len, v.y / len, v.z / len};
}

Vec3 cross_vec3(const Vec3& a, const Vec3& b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

f32 dot_vec3(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Mat4 look_at_lh(const Vec3& eye, const Vec3& target, const Vec3& up) {
    Vec3 zaxis = normalize_vec3({target.x - eye.x, target.y - eye.y, target.z - eye.z});
    Vec3 xaxis = normalize_vec3(cross_vec3(up, zaxis));
    Vec3 yaxis = cross_vec3(zaxis, xaxis);

    Mat4 m = Mat4::identity();
    m.m[0][0] = xaxis.x; m.m[0][1] = yaxis.x; m.m[0][2] = zaxis.x;
    m.m[1][0] = xaxis.y; m.m[1][1] = yaxis.y; m.m[1][2] = zaxis.y;
    m.m[2][0] = xaxis.z; m.m[2][1] = yaxis.z; m.m[2][2] = zaxis.z;
    m.m[3][0] = -dot_vec3(xaxis, eye);
    m.m[3][1] = -dot_vec3(yaxis, eye);
    m.m[3][2] = -dot_vec3(zaxis, eye);
    return m;
}

Mat4 perspective_fov_lh(f32 fov_y_rad, f32 aspect, f32 near_z, f32 far_z) {
    f32 y_scale = 1.0f / std::tan(fov_y_rad * 0.5f);
    f32 x_scale = y_scale / (aspect > 0.0f ? aspect : 1.0f);

    Mat4 m{};
    m.m[0][0] = x_scale;
    m.m[1][1] = y_scale;
    m.m[2][2] = far_z / (far_z - near_z);
    m.m[2][3] = 1.0f;
    m.m[3][2] = (-near_z * far_z) / (far_z - near_z);
    return m;
}

} // namespace

Game* Game::s_instance_ = nullptr;

Game::Game() = default;

Game::~Game() {
    shutdown();
}

Game* Game::instance() {
    return s_instance_;
}

bool Game::init(int argc, char* argv[]) {
    s_instance_ = this;

    std::printf("=== HOTD3-RE v0.1.0 ===\n");
    std::printf("The House of the Dead III: Reverse Engineered\n\n");

    // Load config
    auto config_path = ConfigManager::default_config_path();
    if (!config_manager_.load(config_path)) {
        std::printf("[Game] Using default configuration\n");
    }

    // Parse command line args
    bool force_setup = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--game-data" && i + 1 < argc) {
            config_manager_.config().game_data_path = argv[++i];
        } else if (arg == "--setup") {
            force_setup = true;
        } else if (arg == "--fullscreen") {
            config_manager_.config().fullscreen = true;
        } else if (arg == "--windowed") {
            config_manager_.config().fullscreen = false;
        } else if (arg == "--vulkan") {
            config_manager_.config().renderer_backend = "vulkan";
        } else if (arg == "--dx11") {
            config_manager_.config().renderer_backend = "dx11";
        } else if (arg == "--debug") {
            config_manager_.config().debug_overlay = true;
        } else if (arg == "--run-recomp") {
            recomp_mode_ = true;
        } else if (arg == "--recomp-max-calls" && i + 1 < argc) {
            recomp_max_calls_ = static_cast<u64>(std::strtoull(argv[++i], nullptr, 10));
        } else if (arg == "--verify-frames" && i + 1 < argc) {
            verify_frames_dir_ = argv[++i];
            verify_mode_ = true;
            std::filesystem::create_directories(verify_frames_dir_);
#ifdef _WIN32
            FILE* dummy_f = nullptr;
            freopen_s(&dummy_f, (verify_frames_dir_ / "hotd3_verify.log").string().c_str(), "w", stdout);
            freopen_s(&dummy_f, (verify_frames_dir_ / "hotd3_verify_err.log").string().c_str(), "w", stderr);
#else
            std::freopen((verify_frames_dir_ / "hotd3_verify.log").string().c_str(), "w", stdout);
            std::freopen((verify_frames_dir_ / "hotd3_verify_err.log").string().c_str(), "w", stderr);
#endif
        }
    }

    const std::filesystem::path exe_dir =
        (argc > 0 && argv && argv[0])
            ? std::filesystem::path(argv[0]).parent_path()
            : std::filesystem::current_path();

    // Open Setup GUI explicitly if --setup passed, or automatically on first run
    if (force_setup && !verify_mode_) {
        std::filesystem::path chosen = config_manager_.config().game_data_path;
        bool launch_game = false;
        if (!SetupWizard::run_modal(exe_dir, config_path.parent_path(), config_manager_, chosen, launch_game, false) ||
            !launch_game) {
            return false;
        }
        config_manager_.config().game_data_path = chosen;
    } else if (config_manager_.config().game_data_path.empty() ||
               !AssetInstaller::is_valid_game_data(config_manager_.config().game_data_path)) {
        auto found = AssetInstaller::find_existing_game_data(exe_dir);
        if (!found.empty()) {
            config_manager_.config().game_data_path = found;
            std::printf("[Game] Auto-detected game data: %s\n", found.string().c_str());
        } else if (!verify_mode_) {
            std::filesystem::path installed;
            if (AssetInstaller::prompt_and_install(exe_dir, config_path.parent_path(), installed)) {
                config_manager_.config().game_data_path = installed;
                config_manager_.save(config_path);
            } else {
                return false;
            }
        }
    }

    if (!config_manager_.config().game_data_path.empty()) {
        AssetInstaller::ensure_afs_extracted(config_manager_.config().game_data_path);
        if (!config_manager_.validate_game_data(config_manager_.config().game_data_path)) {
            std::fprintf(stderr, "[Game] WARNING: Game data path may be invalid: %s\n",
                        config_manager_.config().game_data_path.string().c_str());
        }
    }

    // Initialize subsystems
    if (!init_sdl())      return false;
    if (!init_window())   return false;
    if (!init_renderer()) return false;
    if (!init_input())    return false;
    if (!init_audio())    return false;

    // Initialize scene manager
    scene_ = std::make_unique<SceneManager>();
    if (!scene_->init())  return false;

    // Initialize formats / asset registry
    formats::FormatRegistry::instance().init(config_manager_.config().game_data_path);

    // Initialize HOTD3 font (SPR/DAT_009)
    const auto extracted_root = config_manager_.config().game_data_path.parent_path() / "extracted";
    scene_->set_data_paths(config_manager_.config().game_data_path, extracted_root);
    game_font_ = std::make_unique<ui::GameFont>();
    game_font_->init(renderer_.get(), extracted_root);

    // Initialize HUD overlay
    hud_ = std::make_unique<Hud>();
    if (!hud_->init()) return false;
    hud_->load_textures(renderer_.get(), extracted_root);
    hud_->set_font(game_font_.get());

    // Initialize video player
    if (!init_video()) return false;

    // Initialize enemy manager
    enemies_ = std::make_unique<EnemyManager>();
    if (!enemies_->init(renderer_.get())) return false;
    enemies_->load_models(renderer_.get(), extracted_root);

    // Register game states
    load_high_scores();
    init_states();

    running_ = true;
    state_machine_.change_state(GameState::Init);

    std::printf("[Game] Initialization complete\n\n");
    return true;
}

void Game::run() {
    if (verify_mode_) {
        run_verify_sequence();
        return;
    }

    if (recomp_mode_) {
        recomp::RecompRunConfig rcfg;
        rcfg.game_data_dir = config_manager_.config().game_data_path;
        rcfg.window        = window_;
        rcfg.renderer      = renderer_.get();
        rcfg.input         = input_.get();
        rcfg.audio         = audio_.get();
        rcfg.config        = &config_manager_;
        rcfg.video         = video_.get();
        rcfg.max_calls     = recomp_max_calls_;
        recomp::run_recompiled_hod3(rcfg);
        return;
    }

    using Clock = std::chrono::high_resolution_clock;

    auto previous_time = Clock::now();

    while (running_) {
        auto current_time = Clock::now();
        delta_time_ = std::chrono::duration<f64>(current_time - previous_time).count();
        previous_time = current_time;

        // Cap delta time to prevent spiral of death
        if (delta_time_ > 0.25) {
            delta_time_ = 0.25;
        }

        total_time_ += delta_time_;
        frame_count_++;

        process_events();
        update(delta_time_);
        render();
    }
}

void Game::shutdown() {
    if (!s_instance_) return;
    s_instance_ = nullptr;
    std::printf("[Game] Shutting down...\n");

    // Shut down subsystems that hold GPU resource handles BEFORE destroying renderer_
    if (video_) {
        video_->shutdown();
        video_.reset();
    }

    if (hud_) {
        hud_.reset();
    }

    if (scene_) {
        scene_->unload_stage_geometry(renderer_.get());
        scene_.reset();
    }

    if (game_font_) {
        game_font_->shutdown(renderer_.get());
        game_font_.reset();
    }

    if (enemies_) {
        enemies_->shutdown(renderer_.get());
        enemies_.reset();
    }

    if (renderer_) {
        renderer_->shutdown();
        renderer_.reset();
    }

    input_.reset();
    if (audio_) {
        audio_->shutdown();
        audio_.reset();
    }

    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }

    SDL_Quit();

    // Save config on exit
    config_manager_.save();

    std::printf("[Game] Shutdown complete\n");
}

// ── SDL Init ─────────────────────────────────────────────────────────────────

bool Game::init_sdl() {
    std::printf("[Game] Initializing SDL2...\n");

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "[Game] SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    return true;
}

bool Game::init_window() {
    auto& cfg = config_manager_.config();

    std::printf("[Game] Creating window (%ux%u, %s)...\n",
                cfg.screen_width, cfg.screen_height,
                cfg.fullscreen ? "fullscreen" : "windowed");

    u32 flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;

    if (cfg.fullscreen) {
        flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    }

    // Add Vulkan flag if using Vulkan backend
    if (cfg.renderer_backend == "vulkan") {
        flags |= SDL_WINDOW_VULKAN;
    }

    window_ = SDL_CreateWindow(
        "The House of the Dead III — HOTD3-RE",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        static_cast<int>(cfg.screen_width),
        static_cast<int>(cfg.screen_height),
        flags
    );

    if (!window_) {
        std::fprintf(stderr, "[Game] SDL_CreateWindow failed: %s\n", SDL_GetError());
        return false;
    }

    return true;
}

bool Game::init_renderer() {
    auto& cfg = config_manager_.config();

    RendererBackend backend = RendererBackend::None;
    if (cfg.renderer_backend == "dx11") {
        backend = RendererBackend::DirectX11;
    } else if (cfg.renderer_backend == "vulkan") {
        backend = RendererBackend::Vulkan;
    }

    std::printf("[Game] Creating renderer (backend: %s)...\n",
                cfg.renderer_backend.c_str());

    renderer_ = create_renderer(backend);
    if (!renderer_) {
        std::fprintf(stderr, "[Game] Failed to create renderer backend '%s'\n",
                    cfg.renderer_backend.c_str());
        return false;
    }

    RenderSettings settings{};
    settings.width        = cfg.screen_width;
    settings.height       = cfg.screen_height;
    settings.fullscreen   = cfg.fullscreen;
    settings.vsync        = cfg.vsync;
    settings.msaa_samples = cfg.msaa_samples;
    settings.max_fps      = cfg.max_fps;

    if (!renderer_->init(window_, settings)) {
        std::fprintf(stderr, "[Game] Renderer initialization failed\n");
        return false;
    }

    std::printf("[Game] Renderer: %s\n", renderer_->backend_name().c_str());
    return true;
}

bool Game::init_input() {
    std::printf("[Game] Initializing input system...\n");
    input_ = std::make_unique<InputManager>();
    return input_->init(window_);
}

bool Game::init_audio() {
    std::printf("[Game] Initializing audio system...\n");
    audio_ = std::make_unique<AudioManager>();
    audio_->set_paths(config_manager_.config().game_data_path,
                      config_manager_.config().game_data_path.parent_path() / "extracted");
    return audio_->init();
}

bool Game::init_video() {
    std::printf("[Game] Initializing video player...\n");
    video_ = std::make_unique<VideoPlayer>();
    video_->set_audio_manager(audio_.get());
    return video_->init();
}

void Game::init_states() {
    std::printf("[Game] Registering game states...\n");

    state_machine_.register_state(GameState::Init, "Init",
        [this]() { state_init_enter(); },
        [this]() { state_init_update(); },
        nullptr, false);

    state_machine_.register_state(GameState::Logo, "Logo",
        [this]() { state_logo_enter(); },
        [this]() { state_logo_update(); },
        [this]() { state_logo_exit(); },
        false);

    state_machine_.register_state(GameState::TitleScreen, "TitleScreen",
        [this]() { state_title_enter(); },
        [this]() { state_title_update(); },
        [this]() { state_title_exit(); });

    state_machine_.register_state(GameState::ModeSelect, "ModeSelect",
        [this]() { state_mode_select_enter(); },
        [this]() { state_mode_select_update(); },
        [this]() { state_mode_select_exit(); });

    state_machine_.register_state(GameState::ChapterSelect, "ChapterSelect",
        [this]() { state_chapter_select_enter(); },
        [this]() { state_chapter_select_update(); },
        [this]() { state_chapter_select_exit(); });

    state_machine_.register_state(GameState::PathSelect, "PathSelect",
        [this]() { state_path_select_enter(); },
        [this]() { state_path_select_update(); },
        nullptr);

    state_machine_.register_state(GameState::AttractMode, "AttractMode",
        [this]() { state_attract_enter(); },
        [this]() { state_attract_update(); },
        [this]() { state_attract_exit(); });

    state_machine_.register_state(GameState::Cutscene, "Cutscene",
        [this]() { state_cutscene_enter(); },
        [this]() { state_cutscene_update(); },
        [this]() { state_cutscene_exit(); });

    state_machine_.register_state(GameState::Gameplay, "Gameplay",
        [this]() { state_gameplay_enter(); },
        [this]() { state_gameplay_update(); },
        [this]() { state_gameplay_exit(); });

    state_machine_.register_state(GameState::BossFight, "BossFight",
        [this]() { state_boss_enter(); },
        [this]() { state_boss_update(); },
        nullptr);

    state_machine_.register_state(GameState::Options, "Options",
        [this]() { state_options_enter(); },
        [this]() { state_options_update(); },
        [this]() { state_options_exit(); });

    state_machine_.register_state(GameState::Continue, "Continue",
        [this]() { state_continue_enter(); },
        [this]() { state_continue_update(); },
        nullptr);

    state_machine_.register_state(GameState::GameOver, "GameOver",
        [this]() { state_game_over_enter(); },
        [this]() { state_game_over_update(); },
        nullptr);

    state_machine_.register_state(GameState::ChapterClear, "ChapterClear",
        [this]() { state_chapter_clear_enter(); },
        [this]() { state_chapter_clear_update(); },
        nullptr);

    state_machine_.register_state(GameState::Ending, "Ending",
        [this]() { state_ending_enter(); },
        [this]() { state_ending_update(); },
        [this]() { state_ending_exit(); });

    state_machine_.register_state(GameState::Rankings, "Rankings",
        [this]() { state_rankings_enter(); },
        [this]() { state_rankings_update(); },
        [this]() { state_rankings_exit(); });
}

// ── Main loop ────────────────────────────────────────────────────────────────

void Game::process_events() {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        switch (event.type) {
            case SDL_QUIT:
                running_ = false;
                break;

            case SDL_WINDOWEVENT:
                if (event.window.event == SDL_WINDOWEVENT_RESIZED) {
                    if (renderer_) {
                        renderer_->resize(
                            static_cast<u32>(event.window.data1),
                            static_cast<u32>(event.window.data2));
                    }
                }
                break;

            case SDL_KEYDOWN:
                if (event.key.keysym.sym == SDLK_ESCAPE) {
                    const auto st = state_machine_.current_state();
                    if (st == GameState::Options || st == GameState::Gameplay ||
                        st == GameState::BossFight || st == GameState::Continue ||
                        st == GameState::GameOver || st == GameState::ChapterClear ||
                        st == GameState::ChapterSelect || st == GameState::PathSelect ||
                        st == GameState::Ending || st == GameState::Rankings) {
                        if (state_machine_.is_paused()) {
                            state_machine_.unpause();
                        }
                        if (hud_) hud_->hide_boss_health();
                        state_machine_.change_state(GameState::ModeSelect);
                    } else if (st == GameState::AttractMode) {
                        if (video_) video_->stop();
                        state_machine_.change_state(attract_from_menu_ ? GameState::ModeSelect : GameState::TitleScreen);
                    } else if (st == GameState::Cutscene) {
                        if (video_) video_->stop();
                        state_machine_.change_state(cutscene_next_state_);
                    }
                }
                if (event.key.keysym.sym == SDLK_F11) {
                    // Toggle fullscreen
                    bool is_fs = SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN_DESKTOP;
                    SDL_SetWindowFullscreen(window_, is_fs ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                }
                break;
        }

        // Forward to input manager
        if (input_) {
            input_->process_event(event);
        }
    }
}

void Game::update(f64 dt) {
    if (input_) {
        input_->update();

        if (hud_) {
            const auto& p1_input = input_->player(0);
            f32 screen_w = static_cast<f32>(config_manager_.config().screen_width);
            f32 screen_h = static_cast<f32>(config_manager_.config().screen_height);

            hud_->player1().crosshair_pos = {
                p1_input.cursor_pos.x * screen_w,
                p1_input.cursor_pos.y * screen_h
            };

            const auto st_input = state_machine_.current_state();
            if (st_input == GameState::Gameplay || st_input == GameState::BossFight) {
                // Player 1 Trigger / Shooting
                if (p1_input.is_pressed(Button::Trigger)) {
                    if (hud_->player1().ammo > 0) {
                        hud_->player1().ammo--;
                        shots_fired_++;
                        if (audio_) {
                            audio_->play_sfx("gun08"); // Shotgun blast sound
                        }

                        // Perform shotgun raycast against active enemy hit volumes
                        if (enemies_) {
                            Mat4 view = Mat4::identity();
                            Mat4 proj = Mat4::identity();
                            compute_camera_matrices(view, proj);
                            Ray ray = HitDetection::screen_to_ray(
                                hud_->player1().crosshair_pos,
                                { screen_w, screen_h },
                                view,
                                proj);
                            auto colliders = enemies_->collect_colliders();
                            auto hits = HitDetection::cast_shotgun_blast(ray, colliders);
                            if (!hits.empty()) {
                                shots_hit_++;
                                if (audio_) {
                                    audio_->play_sfx((last_hit_sfx_idx_++ & 1) ? "hit1" : "hit2", 0.85f);
                                }
                            }
                            u32 score_gained = enemies_->process_shotgun_hits(hits);
                            hud_->player1().score += score_gained;
                            total_score_ = hud_->player1().score;
                        }
                    } else {
                        if (audio_) {
                            audio_->play_sfx("cursor02"); // Empty click
                        }
                    }
                }

                // Player 1 Reload
                if (p1_input.is_pressed(Button::Reload) || (!p1_input.gun_on_screen && p1_input.is_pressed(Button::Trigger))) {
                    hud_->player1().ammo = hud_->player1().max_ammo;
                    if (audio_) {
                        audio_->play_sfx("gun_set"); // Shotgun pump reload sound
                    }
                }
            }

            // Coin insert
            if (p1_input.is_pressed(Button::Coin)) {
                hud_->set_credits(hud_->credits() + 1);
                if (audio_) {
                    audio_->play_sfx("cursor01");
                }
            }
        }
    }

    if (audio_) {
        audio_->update(dt);
    }
    const auto st = state_machine_.current_state();
    if (scene_ && (st == GameState::Gameplay || st == GameState::BossFight)) {
        scene_->update(dt);
    }
    if (hud_) {
        hud_->update(dt);
    }
    if (video_) {
        video_->update(dt);
    }

    state_machine_.update();
}

void Game::compute_camera_matrices(Mat4& out_view, Mat4& out_proj) const {
    Vec3 eye    = {0.0f, 1.6f, 0.0f};
    Vec3 target = {0.0f, 1.6f, 10.0f};
    f32  fov_deg = 60.0f;

    if (scene_) {
        eye    = scene_->camera_position();
        target = scene_->camera_target();
    }

    u32 w = config_manager_.config().screen_width;
    u32 h = config_manager_.config().screen_height;
    f32 aspect = (h > 0) ? (static_cast<f32>(w) / static_cast<f32>(h)) : (4.0f / 3.0f);
    constexpr f32 kDegToRad = 3.14159265358979323846f / 180.0f;

    out_view = look_at_lh(eye, target, {0.0f, 1.0f, 0.0f});
    out_proj = perspective_fov_lh(fov_deg * kDegToRad, aspect, 0.1f, 200.0f);
}

void Game::render() {
    render_frame();
}

void Game::render_frame(const std::filesystem::path& capture_path) {
    if (!renderer_) return;

    auto draw_ui_text = [&](f32 x, f32 y, f32 target_h, std::string_view txt, const Color& col) {
        if (game_font_ && game_font_->has_glyphs()) {
            game_font_->draw(renderer_.get(), x, y, target_h, txt, col);
        } else {
            ui::draw_text(renderer_.get(), x, y, target_h / 7.0f, txt, col);
        }
    };
    auto measure_ui_text = [&](std::string_view txt, f32 target_h) -> f32 {
        if (game_font_ && game_font_->has_glyphs()) {
            return game_font_->measure_width(txt, target_h);
        }
        return ui::measure_text_width(txt, target_h / 7.0f);
    };

    const auto state = state_machine_.current_state();
    const Color clear = (state == GameState::Gameplay || state == GameState::BossFight)
        ? Color{0.05f, 0.04f, 0.07f, 1.0f}
        : Color::black();

    renderer_->begin_frame(clear);

    // If a video is playing, it takes the whole screen
    if (video_ && video_->is_playing()) {
        video_->render(renderer_.get());
    } else if (state == GameState::Logo) {
        u32 w = 0, h = 0;
        renderer_->get_resolution(w, h);
        const f32 fw = static_cast<f32>(w > 0 ? w : config_manager_.config().screen_width);
        const f32 fh = static_cast<f32>(h > 0 ? h : config_manager_.config().screen_height);

        if (logo_sprite_.valid()) {
            const f32 scale = 2.0f;
            const f32 ox = (fw - logo_sprite_.total_w * scale) * 0.5f;
            const f32 oy = (fh - logo_sprite_.total_h * scale) * 0.5f;
            for (const auto& t : logo_sprite_.tiles) {
                Sprite s{};
                s.texture = t.texture;
                s.size    = {t.w * scale, t.h * scale};
                s.tint    = Color::white();
                renderer_->draw_sprite(s, {ox + t.x * scale, oy + t.y * scale});
            }
        } else {
            renderer_->draw_rect({fw * 0.25f, fh * 0.35f, fw * 0.5f, fh * 0.3f},
                                 Color{0.05f, 0.25f, 0.75f, 1.0f}, true);
        }
    } else if (state == GameState::TitleScreen) {
        u32 w = 0, h = 0;
        renderer_->get_resolution(w, h);
        const f32 fw = static_cast<f32>(w > 0 ? w : config_manager_.config().screen_width);
        const f32 fh = static_cast<f32>(h > 0 ? h : config_manager_.config().screen_height);

        if (title_sprite_.valid()) {
            const f32 sx = fw / title_sprite_.total_w;
            const f32 sy = fh / title_sprite_.total_h;
            for (const auto& t : title_sprite_.tiles) {
                Sprite s{};
                s.texture = t.texture;
                s.size    = {t.w * sx, t.h * sy};
                s.tint    = Color::white();
                renderer_->draw_sprite(s, {t.x * sx, t.y * sy});
            }
        } else {
            renderer_->draw_rect({0.0f, 0.0f, fw, fh}, Color{0.12f, 0.02f, 0.03f, 1.0f}, true);
        }

        // Centered HOTD3 Title Logo on Press-Any-Button screen
        if (title_logo_sprite_.valid()) {
            const f32 logo_scale = (fh * 0.68f) / title_logo_sprite_.total_h;
            const f32 ox = (fw - title_logo_sprite_.total_w * logo_scale) * 0.5f;
            const f32 oy = fh * 0.06f;
            for (const auto& t : title_logo_sprite_.tiles) {
                Sprite s{};
                s.texture = t.texture;
                s.size    = {t.w * logo_scale, t.h * logo_scale};
                s.tint    = Color::white();
                renderer_->draw_sprite(s, {ox + t.x * logo_scale, oy + t.y * logo_scale});
            }
        }

        // Flashing "PRESS ANY BUTTON" prompt
        if (static_cast<int>(title_idle_timer_ * 2.0) % 2 == 0) {
            const char* prompt = "PRESS ANY BUTTON OR CLICK";
            const f32 th = 28.0f;
            const f32 tw = measure_ui_text(prompt, th);
            const f32 bx = (fw - tw) * 0.5f - 24.0f;
            const f32 by = fh * 0.80f;
            renderer_->draw_rect({bx, by, tw + 48.0f, 52.0f}, Color{0.45f, 0.05f, 0.05f, 0.85f}, true);
            renderer_->draw_rect({bx, by, tw + 48.0f, 52.0f}, Color{1.0f, 0.80f, 0.15f, 1.0f}, false);
            draw_ui_text((fw - tw) * 0.5f, by + 12.0f, th, prompt, Color::white());
        }
        if (hud_) {
            hud_->render_crosshair_only(renderer_.get());
        }
    } else if (state == GameState::ModeSelect) {
        u32 w = 0, h = 0;
        renderer_->get_resolution(w, h);
        const f32 fw = static_cast<f32>(w > 0 ? w : config_manager_.config().screen_width);
        const f32 fh = static_cast<f32>(h > 0 ? h : config_manager_.config().screen_height);

        if (title_sprite_.valid()) {
            const f32 sx = fw / title_sprite_.total_w;
            const f32 sy = fh / title_sprite_.total_h;
            for (const auto& t : title_sprite_.tiles) {
                Sprite s{};
                s.texture = t.texture;
                s.size    = {t.w * sx, t.h * sy};
                s.tint    = Color::white();
                renderer_->draw_sprite(s, {t.x * sx, t.y * sy});
            }
        } else {
            renderer_->draw_rect({0.0f, 0.0f, fw, fh}, Color{0.12f, 0.02f, 0.03f, 1.0f}, true);
        }

        // HOTD3 Title Logo on left side
        if (title_logo_sprite_.valid()) {
            const f32 logo_scale = (fh * 0.80f) / title_logo_sprite_.total_h;
            const f32 ox = fw * 0.04f;
            const f32 oy = (fh - title_logo_sprite_.total_h * logo_scale) * 0.5f;
            for (const auto& t : title_logo_sprite_.tiles) {
                Sprite s{};
                s.texture = t.texture;
                s.size    = {t.w * logo_scale, t.h * logo_scale};
                s.tint    = Color::white();
                renderer_->draw_sprite(s, {ox + t.x * logo_scale, oy + t.y * logo_scale});
            }
        }

        // Main Menu header & 6 buttons on right side
        const f32 btn_x = fw * 0.52f;
        const f32 btn_w = fw * 0.42f;
        const f32 btn_h = 56.0f;
        const f32 btn_gap = 14.0f;
        const f32 start_y = fh * 0.22f;

        draw_ui_text(btn_x, start_y - 54.0f, 32.0f,
                     "MAIN MENU", Color{1.0f, 0.82f, 0.20f, 1.0f});

        const char* labels[6] = {
            "NEW GAME",
            "CHAPTER SELECT",
            "THE MOVIE",
            "OPTIONS",
            "RANKINGS",
            "QUIT"
        };

        for (int i = 0; i < 6; ++i) {
            const f32 by = start_y + i * (btn_h + btn_gap);
            const bool selected = (i == menu_selected_index_);
            const Color bg_col = selected
                ? Color{0.52f, 0.07f, 0.07f, 0.92f}
                : Color{0.08f, 0.08f, 0.11f, 0.82f};
            const Color border_col = selected
                ? Color{1.0f, 0.82f, 0.20f, 1.0f}
                : Color{0.45f, 0.45f, 0.50f, 0.85f};
            const Color text_col = selected
                ? Color::white()
                : Color{0.78f, 0.78f, 0.82f, 1.0f};

            renderer_->draw_rect({btn_x, by, btn_w, btn_h}, bg_col, true);
            renderer_->draw_rect({btn_x, by, btn_w, btn_h}, border_col, false);

            const f32 th = 24.0f;
            const f32 tw = measure_ui_text(labels[i], th);
            draw_ui_text(btn_x + (btn_w - tw) * 0.5f,
                         by + (btn_h - th) * 0.5f,
                         th, labels[i], text_col);
        }

        if (hud_) {
            hud_->render_crosshair_only(renderer_.get());
        }
    } else if (state == GameState::Options) {
        u32 w = 0, h = 0;
        renderer_->get_resolution(w, h);
        const f32 fw = static_cast<f32>(w > 0 ? w : config_manager_.config().screen_width);
        const f32 fh = static_cast<f32>(h > 0 ? h : config_manager_.config().screen_height);

        if (options_bg_sprite_.valid()) {
            const f32 sx = fw / options_bg_sprite_.total_w;
            const f32 sy = fh / options_bg_sprite_.total_h;
            for (const auto& t : options_bg_sprite_.tiles) {
                Sprite s{};
                s.texture = t.texture;
                s.size    = {t.w * sx, t.h * sy};
                s.tint    = Color::white();
                renderer_->draw_sprite(s, {t.x * sx, t.y * sy});
            }
        } else {
            renderer_->draw_rect({0.0f, 0.0f, fw, fh}, Color{0.05f, 0.07f, 0.12f, 1.0f}, true);
        }

        const auto& cfg = config_manager_.config();
        const f32 row_x = fw * 0.12f;
        const f32 row_w = fw * 0.76f;
        const f32 row_h = 68.0f;
        const f32 row_gap = 18.0f;
        const f32 start_y = fh * 0.18f;

        draw_ui_text(row_x, start_y - 68.0f, 36.0f,
                     "OPTIONS", Color{1.0f, 0.82f, 0.20f, 1.0f});

        const char* opt_names[6] = {
            "DIFFICULTY",
            "LIVES",
            "BGM VOLUME",
            "SFX VOLUME",
            "BLOOD COLOR",
            "BACK TO MAIN MENU"
        };
        const char* diff_names[4] = {"EASY", "NORMAL", "HARD", "VERY HARD"};

        for (int i = 0; i < 6; ++i) {
            const f32 ry = start_y + i * (row_h + row_gap);
            const bool selected = (i == options_selected_index_);
            renderer_->draw_rect({row_x, ry, row_w, row_h},
                                 selected ? Color{0.48f, 0.08f, 0.08f, 0.90f}
                                          : Color{0.08f, 0.09f, 0.12f, 0.82f}, true);
            renderer_->draw_rect({row_x, ry, row_w, row_h},
                                 selected ? Color{1.0f, 0.82f, 0.20f, 1.0f}
                                          : Color{0.40f, 0.45f, 0.55f, 0.80f}, false);

            const f32 th = 26.0f;
            draw_ui_text(row_x + 28.0f, ry + (row_h - th) * 0.5f, th,
                         opt_names[i], selected ? Color::white() : Color{0.78f, 0.80f, 0.85f, 1.0f});

            // Value text + bar on the right half of each option row
            const f32 val_x = row_x + row_w * 0.54f;
            if (i == 0) {
                const char* dname = diff_names[cfg.difficulty < 4 ? cfg.difficulty : 1];
                draw_ui_text(val_x, ry + (row_h - th) * 0.5f, th,
                             dname, Color{1.0f, 0.70f, 0.20f, 1.0f});
            } else if (i == 1) {
                char buf[16];
                std::snprintf(buf, sizeof(buf), "%u", cfg.lives);
                draw_ui_text(val_x, ry + (row_h - th) * 0.5f, th, buf, Color::green());
            } else if (i == 2 || i == 3) {
                const u32 vol = (i == 2) ? cfg.music_volume : cfg.sfx_volume;
                const f32 bar_w = row_w * 0.24f;
                const f32 frac = static_cast<f32>(vol) / 100.0f;
                renderer_->draw_rect({val_x, ry + 20.0f, bar_w, 28.0f}, Color{0.20f, 0.20f, 0.25f, 0.9f}, true);
                renderer_->draw_rect({val_x, ry + 20.0f, bar_w * frac, 28.0f}, Color{0.20f, 0.70f, 1.0f, 1.0f}, true);
                renderer_->draw_rect({val_x, ry + 20.0f, bar_w, 28.0f}, Color::white(), false);
                char buf[16];
                std::snprintf(buf, sizeof(buf), "%u%%", vol);
                draw_ui_text(val_x + bar_w + 18.0f, ry + (row_h - th) * 0.5f, th, buf, Color::white());
            } else if (i == 4) {
                const bool is_red = (cfg.blood_color == 0);
                draw_ui_text(val_x, ry + (row_h - th) * 0.5f, th,
                             is_red ? "RED" : "GREEN", is_red ? Color::red() : Color::green());
            }
        }

        if (hud_) {
            hud_->render_crosshair_only(renderer_.get());
        }
    } else if (state == GameState::ChapterSelect) {
        u32 w = 0, h = 0;
        renderer_->get_resolution(w, h);
        const f32 fw = static_cast<f32>(w > 0 ? w : config_manager_.config().screen_width);
        const f32 fh = static_cast<f32>(h > 0 ? h : config_manager_.config().screen_height);

        if (options_bg_sprite_.valid()) {
            const f32 sx = fw / options_bg_sprite_.total_w;
            const f32 sy = fh / options_bg_sprite_.total_h;
            for (const auto& t : options_bg_sprite_.tiles) {
                Sprite s{};
                s.texture = t.texture;
                s.size    = {t.w * sx, t.h * sy};
                s.tint    = Color::white();
                renderer_->draw_sprite(s, {t.x * sx, t.y * sy});
            }
        } else {
            renderer_->draw_rect({0.0f, 0.0f, fw, fh}, Color{0.05f, 0.06f, 0.11f, 1.0f}, true);
        }

        const f32 row_x = fw * 0.12f;
        const f32 row_w = fw * 0.76f;
        const f32 row_h = 64.0f;
        const f32 row_gap = 16.0f;
        const f32 start_y = fh * 0.19f;

        draw_ui_text(row_x, start_y - 62.0f, 34.0f,
                     "SELECT CHAPTER", Color{1.0f, 0.82f, 0.20f, 1.0f});

        const char* ch_labels[6] = {
            "CHAPTER 1 - EFI ENTRANCE HALL (DEATH)",
            "CHAPTER 2 - INFO SYSTEMS LAB (THE FOOL)",
            "CHAPTER 3 - BIO PLANT (THE SUN)",
            "CHAPTER 4 - UNDERGROUND (THE CHARIOT)",
            "CHAPTER 5 - EFI CORE (WHEEL OF FATE)",
            "BACK TO MAIN MENU"
        };

        for (int i = 0; i < 6; ++i) {
            const f32 ry = start_y + i * (row_h + row_gap);
            const bool selected = (i == chapter_select_index_);
            renderer_->draw_rect({row_x, ry, row_w, row_h},
                                 selected ? Color{0.50f, 0.08f, 0.08f, 0.92f}
                                          : Color{0.08f, 0.09f, 0.12f, 0.84f}, true);
            renderer_->draw_rect({row_x, ry, row_w, row_h},
                                 selected ? Color{1.0f, 0.82f, 0.20f, 1.0f}
                                          : Color{0.40f, 0.45f, 0.55f, 0.80f}, false);
            draw_ui_text(row_x + 28.0f, ry + 19.0f, 24.0f, ch_labels[i],
                         selected ? Color::white() : Color{0.78f, 0.80f, 0.85f, 1.0f});
        }
        if (hud_) hud_->render_crosshair_only(renderer_.get());
    } else if (state == GameState::PathSelect) {
        u32 w = 0, h = 0;
        renderer_->get_resolution(w, h);
        const f32 fw = static_cast<f32>(w > 0 ? w : config_manager_.config().screen_width);
        const f32 fh = static_cast<f32>(h > 0 ? h : config_manager_.config().screen_height);
        renderer_->draw_rect({0.0f, 0.0f, fw, fh}, Color{0.04f, 0.05f, 0.09f, 1.0f}, true);

        const char* hdr = "SELECT ROUTE TO PROCEED";
        draw_ui_text((fw - measure_ui_text(hdr, 38.0f)) * 0.5f, fh * 0.16f, 38.0f, hdr,
                     Color{1.0f, 0.82f, 0.20f, 1.0f});

        char sub[64];
        std::snprintf(sub, sizeof(sub), "NEXT: %s", chapter_title(active_chapter_));
        draw_ui_text((fw - measure_ui_text(sub, 24.0f)) * 0.5f, fh * 0.25f, 24.0f, sub,
                     Color{0.55f, 0.88f, 1.0f, 1.0f});

        const f32 card_w = fw * 0.34f;
        const f32 card_h = fh * 0.34f;
        const f32 gap = fw * 0.08f;
        const f32 left_x = (fw - (card_w * 2.0f + gap)) * 0.5f;
        const f32 card_y = fh * 0.36f;

        const char* names[2] = { "ROUTE A", "ROUTE B" };
        const char* desc[2]  = { "MAIN SECURITY CORRIDOR", "MAINTENANCE BYPASS" };
        for (int i = 0; i < 2; ++i) {
            const f32 cx = left_x + i * (card_w + gap);
            const bool sel = (path_select_index_ == i);
            renderer_->draw_rect({cx, card_y, card_w, card_h},
                                 sel ? Color{0.48f, 0.08f, 0.08f, 0.94f} : Color{0.09f, 0.10f, 0.14f, 0.86f}, true);
            renderer_->draw_rect({cx, card_y, card_w, card_h},
                                 sel ? Color{1.0f, 0.82f, 0.20f, 1.0f} : Color{0.45f, 0.48f, 0.55f, 0.85f}, false);
            draw_ui_text(cx + (card_w - measure_ui_text(names[i], 34.0f)) * 0.5f, card_y + 72.0f, 34.0f,
                         names[i], sel ? Color::white() : Color{0.78f, 0.78f, 0.82f, 1.0f});
            draw_ui_text(cx + (card_w - measure_ui_text(desc[i], 19.0f)) * 0.5f, card_y + 150.0f, 19.0f,
                         desc[i], Color{0.75f, 0.85f, 0.95f, 1.0f});
        }

        const char* hint = "LEFT / RIGHT OR CLICK ROUTE";
        draw_ui_text((fw - measure_ui_text(hint, 22.0f)) * 0.5f, fh * 0.78f, 22.0f, hint,
                     Color{0.85f, 0.85f, 0.85f, 1.0f});
        if (hud_) hud_->render_crosshair_only(renderer_.get());
    } else if (state == GameState::Ending) {
        u32 w = 0, h = 0;
        renderer_->get_resolution(w, h);
        const f32 fw = static_cast<f32>(w > 0 ? w : config_manager_.config().screen_width);
        const f32 fh = static_cast<f32>(h > 0 ? h : config_manager_.config().screen_height);
        renderer_->draw_rect({0.0f, 0.0f, fw, fh}, Color{0.03f, 0.05f, 0.10f, 1.0f}, true);

        const char* hdr = "ALL CHAPTERS CLEARED!";
        draw_ui_text((fw - measure_ui_text(hdr, 48.0f)) * 0.5f, fh * 0.18f, 48.0f, hdr,
                     Color{1.0f, 0.86f, 0.22f, 1.0f});
        const char* sub = "THE WHEEL OF FATE IS STOPPED";
        draw_ui_text((fw - measure_ui_text(sub, 26.0f)) * 0.5f, fh * 0.30f, 26.0f, sub,
                     Color{0.55f, 0.92f, 1.0f, 1.0f});

        char buf[64];
        std::snprintf(buf, sizeof(buf), "FINAL SCORE: %06u", total_score_);
        draw_ui_text((fw - measure_ui_text(buf, 36.0f)) * 0.5f, fh * 0.46f, 36.0f, buf, Color::white());

        const char* grade = (total_score_ >= 25000) ? "AGENT RANK: S"
                          : (total_score_ >= 15000) ? "AGENT RANK: A"
                          : (total_score_ >= 8000)  ? "AGENT RANK: B" : "AGENT RANK: C";
        draw_ui_text((fw - measure_ui_text(grade, 32.0f)) * 0.5f, fh * 0.58f, 32.0f, grade, Color::green());

        const char* hint = "PRESS ANY BUTTON TO VIEW RANKINGS";
        draw_ui_text((fw - measure_ui_text(hint, 22.0f)) * 0.5f, fh * 0.78f, 22.0f, hint,
                     Color{1.0f, 0.82f, 0.20f, 1.0f});
    } else if (state == GameState::Rankings) {
        u32 w = 0, h = 0;
        renderer_->get_resolution(w, h);
        const f32 fw = static_cast<f32>(w > 0 ? w : config_manager_.config().screen_width);
        const f32 fh = static_cast<f32>(h > 0 ? h : config_manager_.config().screen_height);
        renderer_->draw_rect({0.0f, 0.0f, fw, fh}, Color{0.03f, 0.04f, 0.08f, 1.0f}, true);

        const char* hdr = "HIGH SCORE RANKINGS";
        draw_ui_text((fw - measure_ui_text(hdr, 40.0f)) * 0.5f, fh * 0.08f, 40.0f, hdr,
                     Color{1.0f, 0.82f, 0.20f, 1.0f});

        const f32 bx = fw * 0.14f, bw = fw * 0.72f;
        const f32 by = fh * 0.18f, bh = fh * 0.68f;
        renderer_->draw_rect({bx, by, bw, bh}, Color{0.07f, 0.09f, 0.14f, 0.92f}, true);
        renderer_->draw_rect({bx, by, bw, bh}, Color{0.45f, 0.55f, 0.75f, 0.90f}, false);

        const f32 col_no    = bx + bw * 0.05f;
        const f32 col_agent = bx + bw * 0.16f;
        const f32 col_score = bx + bw * 0.44f;
        const f32 col_ch    = bx + bw * 0.68f;
        const f32 col_rank  = bx + bw * 0.84f;
        const f32 hdr_y     = by + 20.0f;
        const Color hdr_col {0.55f, 0.88f, 1.0f, 1.0f};
        draw_ui_text(col_no,    hdr_y, 22.0f, "NO.",   hdr_col);
        draw_ui_text(col_agent, hdr_y, 22.0f, "AGENT", hdr_col);
        draw_ui_text(col_score, hdr_y, 22.0f, "SCORE", hdr_col);
        draw_ui_text(col_ch,    hdr_y, 22.0f, "CH",    hdr_col);
        draw_ui_text(col_rank,  hdr_y, 22.0f, "RANK",  hdr_col);

        const size_t n = (std::min)(high_scores_.size(), static_cast<size_t>(10));
        for (size_t i = 0; i < n; ++i) {
            const auto& e = high_scores_[i];
            const f32 ry = by + 62.0f + i * 52.0f;
            const Color rc = (i == 0) ? Color{1.0f, 0.85f, 0.20f, 1.0f} : Color::white();

            char no_buf[16], score_buf[16], ch_buf[16];
            std::snprintf(no_buf, sizeof(no_buf), "%zu.", i + 1);
            std::snprintf(score_buf, sizeof(score_buf), "%06u", e.score);
            std::snprintf(ch_buf, sizeof(ch_buf), "CH%u", e.chapter);

            draw_ui_text(col_no,    ry, 22.0f, no_buf,           rc);
            draw_ui_text(col_agent, ry, 22.0f, e.name.c_str(),   rc);
            draw_ui_text(col_score, ry, 22.0f, score_buf,        rc);
            draw_ui_text(col_ch,    ry, 22.0f, ch_buf,           rc);
            draw_ui_text(col_rank,  ry, 22.0f, e.rank.c_str(),   rc);
        }

        const char* hint = "PRESS ANY BUTTON TO RETURN";
        draw_ui_text((fw - measure_ui_text(hint, 22.0f)) * 0.5f, fh * 0.90f, 22.0f, hint,
                     Color{1.0f, 0.82f, 0.20f, 1.0f});
    } else {
        Mat4 view = Mat4::identity();
        Mat4 proj = Mat4::identity();
        compute_camera_matrices(view, proj);
        renderer_->set_view_matrix(view);
        renderer_->set_projection_matrix(proj);

        if (scene_) {
            scene_->render(renderer_.get());
        }
        if (enemies_) {
            enemies_->render(renderer_.get());
        }
        if (hud_) {
            hud_->render(renderer_.get());
        }

        if (state == GameState::Continue) {
            u32 w = 0, h = 0;
            renderer_->get_resolution(w, h);
            const f32 fw = static_cast<f32>(w > 0 ? w : config_manager_.config().screen_width);
            const f32 fh = static_cast<f32>(h > 0 ? h : config_manager_.config().screen_height);
            renderer_->draw_rect({0.0f, 0.0f, fw, fh}, Color{0.0f, 0.0f, 0.0f, 0.72f}, true);

            const f32 bw = 540.0f, bh = 320.0f;
            const f32 bx = (fw - bw) * 0.5f, by = (fh - bh) * 0.5f;
            renderer_->draw_rect({bx, by, bw, bh}, Color{0.10f, 0.03f, 0.04f, 0.94f}, true);
            renderer_->draw_rect({bx, by, bw, bh}, Color{1.0f, 0.78f, 0.15f, 1.0f}, false);

            const char* title = "CONTINUE?";
            draw_ui_text((fw - measure_ui_text(title, 44.0f)) * 0.5f, by + 34.0f, 44.0f, title, Color{1.0f, 0.85f, 0.20f, 1.0f});

            char num[8];
            const int count = (std::max)(0, static_cast<int>(continue_timer_));
            std::snprintf(num, sizeof(num), "%d", count);
            draw_ui_text((fw - measure_ui_text(num, 88.0f)) * 0.5f, by + 110.0f, 88.0f, num, Color::red());

            char cred[32];
            std::snprintf(cred, sizeof(cred), "CREDITS: %u", hud_ ? hud_->credits() : 0u);
            draw_ui_text((fw - measure_ui_text(cred, 24.0f)) * 0.5f, by + 225.0f, 24.0f, cred, Color::white());

            const char* hint = "PRESS START OR CLICK";
            draw_ui_text((fw - measure_ui_text(hint, 22.0f)) * 0.5f, by + 266.0f, 22.0f, hint, Color{0.85f, 0.85f, 0.85f, 1.0f});
        } else if (state == GameState::GameOver) {
            u32 w = 0, h = 0;
            renderer_->get_resolution(w, h);
            const f32 fw = static_cast<f32>(w > 0 ? w : config_manager_.config().screen_width);
            const f32 fh = static_cast<f32>(h > 0 ? h : config_manager_.config().screen_height);
            renderer_->draw_rect({0.0f, 0.0f, fw, fh}, Color{0.08f, 0.0f, 0.0f, 0.86f}, true);

            const char* go = "GAME OVER";
            draw_ui_text((fw - measure_ui_text(go, 64.0f)) * 0.5f, fh * 0.36f, 64.0f, go, Color::red());

            char sc[48];
            std::snprintf(sc, sizeof(sc), "FINAL SCORE: %06u", hud_ ? hud_->player1().score : 0u);
            draw_ui_text((fw - measure_ui_text(sc, 30.0f)) * 0.5f, fh * 0.52f, 30.0f, sc, Color::white());

            const char* hint = "PRESS ANY BUTTON TO RETURN";
            draw_ui_text((fw - measure_ui_text(hint, 24.0f)) * 0.5f, fh * 0.66f, 24.0f, hint, Color{1.0f, 0.82f, 0.20f, 1.0f});
        } else if (state == GameState::ChapterClear) {
            u32 w = 0, h = 0;
            renderer_->get_resolution(w, h);
            const f32 fw = static_cast<f32>(w > 0 ? w : config_manager_.config().screen_width);
            const f32 fh = static_cast<f32>(h > 0 ? h : config_manager_.config().screen_height);
            renderer_->draw_rect({0.0f, 0.0f, fw, fh}, Color{0.02f, 0.04f, 0.08f, 0.84f}, true);

            const f32 bw = 640.0f, bh = 420.0f;
            const f32 bx = (fw - bw) * 0.5f, by = (fh - bh) * 0.5f;
            renderer_->draw_rect({bx, by, bw, bh}, Color{0.06f, 0.09f, 0.14f, 0.94f}, true);
            renderer_->draw_rect({bx, by, bw, bh}, Color{1.0f, 0.82f, 0.20f, 1.0f}, false);

            char hdr[48];
            std::snprintf(hdr, sizeof(hdr), "CHAPTER %u CLEAR!", static_cast<u32>(active_chapter_));
            draw_ui_text((fw - measure_ui_text(hdr, 42.0f)) * 0.5f, by + 34.0f, 42.0f, hdr, Color{1.0f, 0.85f, 0.20f, 1.0f});

            const u32 acc = (shots_fired_ > 0) ? (shots_hit_ * 100u / shots_fired_) : 0u;
            char l1[48], l2[48], l3[48], l4[48];
            std::snprintf(l1, sizeof(l1), "SCORE: %06u", hud_ ? hud_->player1().score : 0u);
            std::snprintf(l2, sizeof(l2), "SHOTS FIRED: %u", shots_fired_);
            std::snprintf(l3, sizeof(l3), "HITS: %u  ACCURACY: %u%%", shots_hit_, acc);
            std::snprintf(l4, sizeof(l4), "CLEAR BONUS: +5000");

            draw_ui_text(bx + 64.0f, by + 125.0f, 28.0f, l1, Color::white());
            draw_ui_text(bx + 64.0f, by + 175.0f, 28.0f, l2, Color{0.85f, 0.88f, 0.95f, 1.0f});
            draw_ui_text(bx + 64.0f, by + 225.0f, 28.0f, l3, Color{0.35f, 0.90f, 1.0f, 1.0f});
            draw_ui_text(bx + 64.0f, by + 275.0f, 28.0f, l4, Color::green());

            const char* hint = "PRESS ANY BUTTON TO CONTINUE";
            draw_ui_text((fw - measure_ui_text(hint, 22.0f)) * 0.5f, by + 356.0f, 22.0f, hint, Color{1.0f, 0.82f, 0.20f, 1.0f});
        }
    }

    if (!capture_path.empty()) {
        renderer_->save_screenshot(capture_path.string());
    }

    renderer_->end_frame();
}

void Game::run_verify_sequence() {
    std::printf("[Verify] Running automated screen capture to %s\n",
                verify_frames_dir_.string().c_str());

    auto capture_state = [&](GameState st, const char* filename, int ticks) {
        state_machine_.change_state(st);
        delta_time_ = 0.016;
        for (int i = 0; i < ticks; ++i) {
            process_events();
            update(delta_time_);
        }
        render_frame(verify_frames_dir_ / filename);
    };

    capture_state(GameState::Logo,          "01_logo.png",           2);
    capture_state(GameState::TitleScreen,   "02_title.png",          2);
    capture_state(GameState::ModeSelect,    "03_main_menu.png",      2);
    capture_state(GameState::Options,       "04_options.png",        2);
    active_chapter_ = ChapterId::Chapter1_Entrance;
    active_path_b_ = false;
    capture_state(GameState::Gameplay,      "05_chapter1.png",       25);
    capture_state(GameState::Continue,      "06_continue.png",       2);
    capture_state(GameState::ChapterClear,  "07_chapter_clear.png",  2);
    attract_from_menu_ = true;
    capture_state(GameState::AttractMode,   "08_movie_frame.png",    90);
    if (video_) video_->stop();
    cutscene_sfd_name_ = "CHAPTER1_US.SFD";
    cutscene_next_state_ = GameState::ModeSelect;
    capture_state(GameState::Cutscene,      "09_chapter1_intro.png", 90);
    if (video_) video_->stop();
    capture_state(GameState::ChapterSelect, "10_chapter_select.png", 2);
    capture_state(GameState::PathSelect,    "11_path_select.png",    2);
    capture_state(GameState::Rankings,      "12_rankings.png",       2);
    active_chapter_ = ChapterId::Chapter5_WheelOfFate;
    active_path_b_ = false;
    capture_state(GameState::Gameplay,      "13_chapter5.png",       25);
    active_chapter_ = ChapterId::Chapter2_InfoSystems;
    active_path_b_ = false;
    state_machine_.change_state(GameState::ModeSelect);
    capture_state(GameState::Gameplay,      "14_chapter2.png",       15);
    active_chapter_ = ChapterId::Chapter3_BioPlant;
    active_path_b_ = true;
    state_machine_.change_state(GameState::ModeSelect);
    capture_state(GameState::Gameplay,      "15_chapter3.png",       15);
    active_chapter_ = ChapterId::Chapter4_Underground;
    active_path_b_ = false;
    state_machine_.change_state(GameState::ModeSelect);
    capture_state(GameState::Gameplay,      "16_chapter4.png",       15);

    std::fflush(stdout);
    std::fflush(stderr);
    running_ = false;
}

// ── State handlers ────────────────────────────────────────────────────────────

void Game::state_init_enter() {
    std::printf("[Init] Starting initialization...\n");
}

void Game::state_init_update() {
    // Immediately advance to logo display
    state_machine_.change_state(GameState::Logo);
}

// ── Logo ──────────────────────────────────────────────────────────────────────

namespace {

void load_tiled_sprite_sequence(
    IRenderer* renderer,
    const std::filesystem::path& dir,
    const std::string& prefix,
    auto& out_sprite) {
    out_sprite.tiles.clear();
    out_sprite.total_w = 0.0f;
    out_sprite.total_h = 0.0f;
    if (!renderer) return;

    f32 cur_x = 0.0f;
    f32 cur_y = 0.0f;
    f32 row_h = 0.0f;
    f32 row_w = 0.0f;

    for (int idx = 0; idx < 64; ++idx) {
        char suffix[16];
        std::snprintf(suffix, sizeof(suffix), "_%04d.dds", idx);
        const auto file_path = dir / (prefix + suffix);
        if (!std::filesystem::exists(file_path)) break;

        auto dds = formats::DdsLoader::load_from_file(file_path.string());
        if (!dds.is_valid || dds.pixel_data.empty()) break;

        TextureHandle tex = renderer->load_texture(
            dds.pixel_data.data(), dds.width, dds.height, dds.format);
        if (!tex.valid()) break;

        const f32 w = static_cast<f32>(dds.width);
        const f32 h = static_cast<f32>(dds.height);

        if (row_h == 0.0f) {
            row_h = h;
        } else if (h != row_h || (row_w > 0.0f && cur_x >= row_w)) {
            if (row_w == 0.0f) row_w = cur_x;
            cur_x = 0.0f;
            cur_y += row_h;
            row_h = h;
        }

        out_sprite.tiles.push_back({tex, cur_x, cur_y, w, h});
        cur_x += w;
        out_sprite.total_w = (std::max)(out_sprite.total_w, cur_x);
        out_sprite.total_h = (std::max)(out_sprite.total_h, cur_y + row_h);
    }
}

void destroy_tiled_sprite_sequence(IRenderer* renderer, auto& sprite) {
    if (renderer) {
        for (auto& t : sprite.tiles) {
            if (t.texture.valid()) {
                renderer->destroy_texture(t.texture);
            }
        }
    }
    sprite.tiles.clear();
    sprite.total_w = 0.0f;
    sprite.total_h = 0.0f;
}

} // namespace

void Game::state_logo_enter() {
    std::printf("[Logo] Displaying studio logos...\n");
    logo_timer_ = 0.0;

    if (renderer_) {
        const auto extracted =
            config_manager_.config().game_data_path.parent_path() / "extracted";
        load_tiled_sprite_sequence(
            renderer_.get(), extracted / "SPR" / "DAT_018", "scr_a_sega", logo_sprite_);
    }
}

void Game::state_logo_update() {
    logo_timer_ += delta_time_;
    if (input_) {
        const auto& p1 = input_->player(0);
        if (p1.is_pressed(Button::Start) || p1.is_pressed(Button::Trigger)) {
            state_machine_.change_state(GameState::TitleScreen);
            return;
        }
    }
    if (logo_timer_ >= kLogoDisplayTime) {
        state_machine_.change_state(GameState::TitleScreen);
    }
}

void Game::state_logo_exit() {
    destroy_tiled_sprite_sequence(renderer_.get(), logo_sprite_);
}

// ── Title Screen ("Press Any Button") ─────────────────────────────────────────

void Game::state_title_enter() {
    std::printf("[Title] Press Any Button\n");
    title_idle_timer_ = 0.0;

    if (audio_) {
        audio_->play_bgm("bgm001", true);
    }

    if (renderer_) {
        const auto extracted =
            config_manager_.config().game_data_path.parent_path() / "extracted";
        load_tiled_sprite_sequence(
            renderer_.get(), extracted / "SPR" / "DAT_019", "scr_a_titlebg", title_sprite_);
        load_tiled_sprite_sequence(
            renderer_.get(), extracted / "SPR" / "DAT_034", "scr_a_title_8", title_logo_sprite_);
    }
}

void Game::state_title_update() {
    title_idle_timer_ += delta_time_;

    if (input_) {
        const auto& p1 = input_->player(0);
        if (p1.is_pressed(Button::Start)   ||
            p1.is_pressed(Button::Trigger) ||
            p1.is_pressed(Button::Coin)    ||
            p1.is_pressed(Button::Up)      ||
            p1.is_pressed(Button::Down)) {
            if (audio_) audio_->play_sfx("cursor02");
            state_machine_.change_state(GameState::ModeSelect);
            return;
        }
    }

    // No input for kTitleIdleTimeout seconds → attract mode
    if (title_idle_timer_ >= kTitleIdleTimeout) {
        attract_from_menu_ = false;
        state_machine_.change_state(GameState::AttractMode);
    }
}

void Game::state_title_exit() {
    if (audio_) {
        audio_->stop_bgm();
    }
    destroy_tiled_sprite_sequence(renderer_.get(), title_sprite_);
    destroy_tiled_sprite_sequence(renderer_.get(), title_logo_sprite_);
}

// ── Main Menu (ModeSelect) ────────────────────────────────────────────────────

void Game::state_mode_select_enter() {
    std::printf("[Menu] Main Menu\n");
    menu_selected_index_ = 0;

    if (audio_) {
        audio_->play_bgm("bgm001", true);
    }

    if (renderer_) {
        const auto extracted =
            config_manager_.config().game_data_path.parent_path() / "extracted";
        load_tiled_sprite_sequence(
            renderer_.get(), extracted / "SPR" / "DAT_019", "scr_a_titlebg", title_sprite_);
        load_tiled_sprite_sequence(
            renderer_.get(), extracted / "SPR" / "DAT_034", "scr_a_title_8", title_logo_sprite_);
    }
}

void Game::state_mode_select_update() {
    if (!input_) return;
    const auto& p1 = input_->player(0);

    u32 rw = 0, rh = 0;
    if (renderer_) renderer_->get_resolution(rw, rh);
    const f32 fw = static_cast<f32>(rw > 0 ? rw : config_manager_.config().screen_width);
    const f32 fh = static_cast<f32>(rh > 0 ? rh : config_manager_.config().screen_height);
    const f32 mx = p1.cursor_pos.x * fw;
    const f32 my = p1.cursor_pos.y * fh;

    const f32 btn_x = fw * 0.52f;
    const f32 btn_w = fw * 0.42f;
    const f32 btn_h = 56.0f;
    const f32 btn_gap = 14.0f;
    const f32 start_y = fh * 0.22f;

    int hovered_idx = -1;
    for (int i = 0; i < 6; ++i) {
        const f32 by = start_y + i * (btn_h + btn_gap);
        if (mx >= btn_x && mx <= btn_x + btn_w && my >= by && my <= by + btn_h) {
            hovered_idx = i;
            if (menu_selected_index_ != i) {
                menu_selected_index_ = i;
                if (audio_) audio_->play_sfx("cursor01");
            }
            break;
        }
    }

    if (p1.is_pressed(Button::Up)) {
        menu_selected_index_ = (menu_selected_index_ + 5) % 6;
        if (audio_) audio_->play_sfx("cursor01");
    }
    if (p1.is_pressed(Button::Down)) {
        menu_selected_index_ = (menu_selected_index_ + 1) % 6;
        if (audio_) audio_->play_sfx("cursor01");
    }

    const bool activate = p1.is_pressed(Button::Start) ||
                          (p1.is_pressed(Button::Trigger) && hovered_idx >= 0);
    if (activate) {
        if (audio_) audio_->play_sfx("cursor02");
        if (menu_selected_index_ == 0) {
            if (hud_ && hud_->credits() > 0) {
                hud_->set_credits(hud_->credits() - 1);
            }
            story_mode_ = true;
            launch_chapter(ChapterId::Chapter1_Entrance, false, false);
            return;
        } else if (menu_selected_index_ == 1) {
            state_machine_.change_state(GameState::ChapterSelect);
            return;
        } else if (menu_selected_index_ == 2) {
            attract_from_menu_ = true;
            state_machine_.change_state(GameState::AttractMode);
            return;
        } else if (menu_selected_index_ == 3) {
            state_machine_.change_state(GameState::Options);
            return;
        } else if (menu_selected_index_ == 4) {
            state_machine_.change_state(GameState::Rankings);
            return;
        } else if (menu_selected_index_ == 5) {
            running_ = false;
            return;
        }
    }
}

void Game::state_mode_select_exit() {
    if (audio_) {
        audio_->stop_bgm();
    }
    destroy_tiled_sprite_sequence(renderer_.get(), title_sprite_);
    destroy_tiled_sprite_sequence(renderer_.get(), title_logo_sprite_);
}

// ── Options Screen ────────────────────────────────────────────────────────────

void Game::state_options_enter() {
    std::printf("[Options] Entered Options Menu\n");
    options_selected_index_ = 0;

    if (audio_) {
        audio_->play_bgm("bgm001", true);
    }

    if (renderer_) {
        const auto extracted =
            config_manager_.config().game_data_path.parent_path() / "extracted";
        load_tiled_sprite_sequence(
            renderer_.get(), extracted / "SPR" / "DAT_022", "scr_o_bg", options_bg_sprite_);
    }
}

void Game::state_options_update() {
    if (!input_) return;
    const auto& p1 = input_->player(0);

    u32 rw = 0, rh = 0;
    if (renderer_) renderer_->get_resolution(rw, rh);
    const f32 fw = static_cast<f32>(rw > 0 ? rw : config_manager_.config().screen_width);
    const f32 fh = static_cast<f32>(rh > 0 ? rh : config_manager_.config().screen_height);
    const f32 mx = p1.cursor_pos.x * fw;
    const f32 my = p1.cursor_pos.y * fh;

    const f32 row_x = fw * 0.12f;
    const f32 row_w = fw * 0.76f;
    const f32 row_h = 68.0f;
    const f32 row_gap = 18.0f;
    const f32 start_y = fh * 0.18f;

    int hovered_row = -1;
    for (int i = 0; i < 6; ++i) {
        const f32 ry = start_y + i * (row_h + row_gap);
        if (mx >= row_x && mx <= row_x + row_w && my >= ry && my <= ry + row_h) {
            hovered_row = i;
            if (options_selected_index_ != i) {
                options_selected_index_ = i;
                if (audio_) audio_->play_sfx("cursor01");
            }
            break;
        }
    }

    if (p1.is_pressed(Button::Up)) {
        options_selected_index_ = (options_selected_index_ + 5) % 6;
        if (audio_) audio_->play_sfx("cursor01");
    }
    if (p1.is_pressed(Button::Down)) {
        options_selected_index_ = (options_selected_index_ + 1) % 6;
        if (audio_) audio_->play_sfx("cursor01");
    }

    int delta = 0;
    if (p1.is_pressed(Button::Left)) delta = -1;
    if (p1.is_pressed(Button::Right) || p1.is_pressed(Button::Start)) delta = 1;
    if (p1.is_pressed(Button::Trigger) && hovered_row >= 0) delta = 1;

    if (p1.is_pressed(Button::Reload)) {
        state_machine_.change_state(GameState::ModeSelect);
        return;
    }

    if (delta != 0) {
        auto& cfg = config_manager_.config();
        if (options_selected_index_ == 0) {
            cfg.difficulty = static_cast<u32>((static_cast<int>(cfg.difficulty) + delta + 4) % 4);
        } else if (options_selected_index_ == 1) {
            int lv = static_cast<int>(cfg.lives) + delta;
            if (lv > 5) lv = 1;
            if (lv < 1) lv = 5;
            cfg.lives = static_cast<u32>(lv);
        } else if (options_selected_index_ == 2) {
            int v = static_cast<int>(cfg.music_volume) + delta * 10;
            if (v > 100) v = 0;
            if (v < 0) v = 100;
            cfg.music_volume = static_cast<u32>(v);
            if (audio_) audio_->set_bgm_volume(static_cast<f32>(cfg.music_volume) / 100.0f);
        } else if (options_selected_index_ == 3) {
            int v = static_cast<int>(cfg.sfx_volume) + delta * 10;
            if (v > 100) v = 0;
            if (v < 0) v = 100;
            cfg.sfx_volume = static_cast<u32>(v);
            if (audio_) audio_->set_sfx_volume(static_cast<f32>(cfg.sfx_volume) / 100.0f);
        } else if (options_selected_index_ == 4) {
            cfg.blood_color = (cfg.blood_color == 0) ? 1 : 0;
        } else if (options_selected_index_ == 5) {
            if (audio_) audio_->play_sfx("cursor02");
            state_machine_.change_state(GameState::ModeSelect);
            return;
        }

        config_manager_.save();
        if (audio_) audio_->play_sfx("cursor01");
    }
}

void Game::state_options_exit() {
    if (audio_) {
        audio_->stop_bgm();
    }
    destroy_tiled_sprite_sequence(renderer_.get(), options_bg_sprite_);
}

// ── Attract Mode & Cutscenes (.SFD) ─────────────────────────────────────────

std::filesystem::path Game::find_sfd_path(const std::string& filename) const {
    namespace fs = std::filesystem;
    const auto& data_root = config_manager_.config().game_data_path;
    const fs::path candidates[] = {
        data_root / "mvi" / filename,
        data_root / filename,
        data_root.parent_path() / "game_data" / "mvi" / filename,
    };
    for (const auto& p : candidates) {
        if (!p.empty() && fs::exists(p)) {
            return p;
        }
    }
    return {};
}

void Game::state_attract_enter() {
    std::printf("[Attract] Playing attract / movie FMV...\n");
    if (video_) {
        const auto sfd_path = find_sfd_path("TITLE_US_CS.SFD");
        if (!sfd_path.empty() && video_->open_file(sfd_path.string())) {
            video_->play();
            std::printf("[Attract] Playing %s\n", sfd_path.string().c_str());
        } else {
            std::printf("[Attract] TITLE_US_CS.SFD not found or unreadable\n");
        }
    }
}

void Game::state_attract_update() {
    const GameState dest = attract_from_menu_ ? GameState::ModeSelect : GameState::TitleScreen;
    if (input_) {
        const auto& p1 = input_->player(0);
        if (p1.is_pressed(Button::Trigger) ||
            p1.is_pressed(Button::Start)   ||
            p1.is_pressed(Button::Coin)    ||
            p1.is_pressed(Button::Reload)) {
            if (video_) video_->stop();
            state_machine_.change_state(dest);
            return;
        }
    }

    if (!video_ || video_->has_finished() || !video_->is_playing()) {
        state_machine_.change_state(dest);
    }
}

void Game::state_attract_exit() {
    if (video_) video_->stop();
}

void Game::state_cutscene_enter() {
    std::printf("[Cutscene] Opening %s...\n", cutscene_sfd_name_.c_str());
    if (video_ && !cutscene_sfd_name_.empty()) {
        const auto sfd_path = find_sfd_path(cutscene_sfd_name_);
        if (!sfd_path.empty() && video_->open_file(sfd_path.string())) {
            video_->play();
            return;
        }
    }
    state_machine_.change_state(cutscene_next_state_);
}

void Game::state_cutscene_update() {
    if (input_) {
        const auto& p1 = input_->player(0);
        if (p1.is_pressed(Button::Trigger) ||
            p1.is_pressed(Button::Start)   ||
            p1.is_pressed(Button::Reload)) {
            if (video_) video_->stop();
            state_machine_.change_state(cutscene_next_state_);
            return;
        }
    }

    if (!video_ || video_->has_finished() || !video_->is_playing()) {
        state_machine_.change_state(cutscene_next_state_);
    }
}

void Game::state_cutscene_exit() {
    if (video_) video_->stop();
}

// ── Chapter / Path / Ending / Rankings ────────────────────────────────────────

const char* Game::chapter_title(ChapterId ch) {
    switch (ch) {
        case ChapterId::Chapter0_Flashback:    return "CHAPTER 0 - FLASHBACK";
        case ChapterId::Chapter1_Entrance:     return "CHAPTER 1 - EFI ENTRANCE";
        case ChapterId::Chapter2_InfoSystems:  return "CHAPTER 2 - INFO SYSTEMS";
        case ChapterId::Chapter3_BioPlant:     return "CHAPTER 3 - BIO PLANT";
        case ChapterId::Chapter4_Underground:  return "CHAPTER 4 - UNDERGROUND";
        case ChapterId::Chapter5_WheelOfFate:  return "CHAPTER 5 - WHEEL OF FATE";
        default:                               return "CHAPTER";
    }
}

const char* Game::stage_bgm_for_chapter(ChapterId ch) {
    switch (ch) {
        case ChapterId::Chapter0_Flashback:
        case ChapterId::Chapter1_Entrance:    return "bgmst1";
        case ChapterId::Chapter2_InfoSystems: return "bgmst2gm";
        case ChapterId::Chapter3_BioPlant:    return "bgmst3gm";
        case ChapterId::Chapter4_Underground: return "bgmst1gm";
        case ChapterId::Chapter5_WheelOfFate: return "bgmst5gm";
        default:                              return "bgmst1";
    }
}

const char* Game::boss_bgm_for_chapter(ChapterId ch) {
    switch (ch) {
        case ChapterId::Chapter0_Flashback:   return "bgmst0bs";
        case ChapterId::Chapter1_Entrance:    return "bgmst1bs";
        case ChapterId::Chapter2_InfoSystems:
        case ChapterId::Chapter3_BioPlant:    return "bgmbs2";
        case ChapterId::Chapter4_Underground: return "bgmst1bs";
        case ChapterId::Chapter5_WheelOfFate: return "bgmlasbs";
        default:                              return "bgmst1bs";
    }
}

void Game::launch_chapter(ChapterId chapter, bool use_path_b, bool keep_score) {
    active_chapter_ = chapter;
    active_path_b_ = use_path_b;
    if (!keep_score) {
        total_score_ = 0;
        if (hud_) hud_->player1().score = 0;
    }
    char sfd[32];
    std::snprintf(sfd, sizeof(sfd), "CHAPTER%u_US.SFD", static_cast<u32>(chapter));
    cutscene_sfd_name_ = sfd;
    cutscene_next_state_ = GameState::Gameplay;
    state_machine_.change_state(GameState::Cutscene);
}

void Game::load_high_scores() {
    high_scores_.clear();
    const auto hs_path = ConfigManager::default_config_path().parent_path() / "highscores.dat";
    std::ifstream ifs(hs_path);
    if (ifs.is_open()) {
        std::string line;
        while (std::getline(ifs, line)) {
            if (line.empty()) continue;
            std::istringstream iss(line);
            HighScoreEntry e;
            if (iss >> e.name >> e.score >> e.chapter >> e.rank) {
                high_scores_.push_back(std::move(e));
            }
        }
    }
    if (high_scores_.empty()) {
        high_scores_ = {
            {"LISA",   28500, 5, "S"},
            {"G",      21400, 5, "A"},
            {"ROGAN",  16800, 4, "B"},
            {"DAN",    11200, 3, "B"},
            {"CURIEN",  6500, 2, "C"},
        };
    }
    std::sort(high_scores_.begin(), high_scores_.end(),
              [](const HighScoreEntry& a, const HighScoreEntry& b) { return a.score > b.score; });
    if (high_scores_.size() > 10) high_scores_.resize(10);
}

void Game::save_high_scores() const {
    const auto hs_path = ConfigManager::default_config_path().parent_path() / "highscores.dat";
    std::ofstream ofs(hs_path, std::ios::trunc);
    if (!ofs.is_open()) return;
    for (const auto& e : high_scores_) {
        ofs << e.name << ' ' << e.score << ' ' << e.chapter << ' ' << e.rank << '\n';
    }
}

void Game::record_high_score(u32 score, ChapterId chapter) {
    if (score == 0) return;
    const char* rk = (score >= 25000) ? "S"
                   : (score >= 15000) ? "A"
                   : (score >= 8000)  ? "B" : "C";
    high_scores_.push_back({"AGENT", score, static_cast<u32>(chapter), rk});
    std::sort(high_scores_.begin(), high_scores_.end(),
              [](const HighScoreEntry& a, const HighScoreEntry& b) { return a.score > b.score; });
    if (high_scores_.size() > 10) high_scores_.resize(10);
    save_high_scores();
}

void Game::state_chapter_select_enter() {
    std::printf("[Menu] Chapter Select\n");
    chapter_select_index_ = 0;
    if (audio_) audio_->play_bgm("bgm003", true);
    if (renderer_) {
        const auto extracted = config_manager_.config().game_data_path.parent_path() / "extracted";
        load_tiled_sprite_sequence(renderer_.get(), extracted / "SPR" / "DAT_022", "scr_o_bg", options_bg_sprite_);
    }
}

void Game::state_chapter_select_update() {
    if (!input_) return;
    const auto& p1 = input_->player(0);
    u32 rw = 0, rh = 0;
    if (renderer_) renderer_->get_resolution(rw, rh);
    const f32 fw = static_cast<f32>(rw > 0 ? rw : config_manager_.config().screen_width);
    const f32 fh = static_cast<f32>(rh > 0 ? rh : config_manager_.config().screen_height);
    const f32 mx = p1.cursor_pos.x * fw;
    const f32 my = p1.cursor_pos.y * fh;

    const f32 row_x = fw * 0.12f, row_w = fw * 0.76f;
    const f32 row_h = 64.0f, row_gap = 16.0f, start_y = fh * 0.19f;
    int hovered = -1;
    for (int i = 0; i < 6; ++i) {
        const f32 ry = start_y + i * (row_h + row_gap);
        if (mx >= row_x && mx <= row_x + row_w && my >= ry && my <= ry + row_h) {
            hovered = i;
            if (chapter_select_index_ != i) {
                chapter_select_index_ = i;
                if (audio_) audio_->play_sfx("cursor01");
            }
            break;
        }
    }
    if (p1.is_pressed(Button::Up)) {
        chapter_select_index_ = (chapter_select_index_ + 5) % 6;
        if (audio_) audio_->play_sfx("cursor01");
    }
    if (p1.is_pressed(Button::Down)) {
        chapter_select_index_ = (chapter_select_index_ + 1) % 6;
        if (audio_) audio_->play_sfx("cursor01");
    }
    if (p1.is_pressed(Button::Reload)) {
        state_machine_.change_state(GameState::ModeSelect);
        return;
    }
    const bool activate = p1.is_pressed(Button::Start) ||
                          (p1.is_pressed(Button::Trigger) && hovered >= 0);
    if (activate) {
        if (audio_) audio_->play_sfx("cursor02");
        if (chapter_select_index_ == 5) {
            state_machine_.change_state(GameState::ModeSelect);
            return;
        }
        story_mode_ = false;
        const ChapterId chosen = static_cast<ChapterId>(chapter_select_index_ + 1);
        launch_chapter(chosen, false, false);
    }
}

void Game::state_chapter_select_exit() {
    if (audio_) audio_->stop_bgm();
    destroy_tiled_sprite_sequence(renderer_.get(), options_bg_sprite_);
}

void Game::state_path_select_enter() {
    std::printf("[Flow] Path Select for Chapter %u\n", static_cast<u32>(active_chapter_));
    path_select_index_ = 0;
    screen_timer_ = 0.0;
    if (audio_) audio_->play_bgm("bgm003", true);
}

void Game::state_path_select_update() {
    screen_timer_ += delta_time_;
    if (!input_) return;
    const auto& p1 = input_->player(0);

    u32 rw = 0, rh = 0;
    if (renderer_) renderer_->get_resolution(rw, rh);
    const f32 fw = static_cast<f32>(rw > 0 ? rw : config_manager_.config().screen_width);
    const f32 fh = static_cast<f32>(rh > 0 ? rh : config_manager_.config().screen_height);
    const f32 mx = p1.cursor_pos.x * fw;
    const f32 my = p1.cursor_pos.y * fh;

    const f32 card_w = fw * 0.34f, card_h = fh * 0.34f, gap = fw * 0.08f;
    const f32 left_x = (fw - (card_w * 2.0f + gap)) * 0.5f, card_y = fh * 0.36f;
    int hovered = -1;
    for (int i = 0; i < 2; ++i) {
        const f32 cx = left_x + i * (card_w + gap);
        if (mx >= cx && mx <= cx + card_w && my >= card_y && my <= card_y + card_h) {
            hovered = i;
            if (path_select_index_ != i) {
                path_select_index_ = i;
                if (audio_) audio_->play_sfx("cursor01");
            }
            break;
        }
    }
    if (p1.is_pressed(Button::Left) || p1.is_pressed(Button::Right)) {
        path_select_index_ = 1 - path_select_index_;
        if (audio_) audio_->play_sfx("cursor01");
    }
    const bool activate = screen_timer_ > 0.25 &&
        (p1.is_pressed(Button::Start) || (p1.is_pressed(Button::Trigger) && hovered >= 0));
    if (activate) {
        if (audio_) audio_->play_sfx("cursor02");
        launch_chapter(active_chapter_, path_select_index_ == 1, true);
    }
}

void Game::state_ending_enter() {
    std::printf("[Flow] Ending reached! Total score=%u\n", total_score_);
    screen_timer_ = 0.0;
    record_high_score(total_score_, active_chapter_);
    if (audio_) audio_->play_bgm("end01", true);
}

void Game::state_ending_update() {
    screen_timer_ += delta_time_;
    if (input_ && screen_timer_ > 0.5) {
        const auto& p1 = input_->player(0);
        if (p1.is_pressed(Button::Start) || p1.is_pressed(Button::Trigger)) {
            state_machine_.change_state(GameState::Rankings);
            return;
        }
    }
    if (screen_timer_ >= 12.0) {
        state_machine_.change_state(GameState::Rankings);
    }
}

void Game::state_ending_exit() {
    if (audio_) audio_->stop_bgm();
}

void Game::state_rankings_enter() {
    std::printf("[Menu] High Score Rankings\n");
    screen_timer_ = 0.0;
    if (audio_) audio_->play_bgm("nameent", true);
}

void Game::state_rankings_update() {
    screen_timer_ += delta_time_;
    if (input_ && screen_timer_ > 0.35) {
        const auto& p1 = input_->player(0);
        if (p1.is_pressed(Button::Start) || p1.is_pressed(Button::Trigger) || p1.is_pressed(Button::Reload)) {
            if (audio_) audio_->play_sfx("cursor02");
            state_machine_.change_state(GameState::ModeSelect);
            return;
        }
    }
}

void Game::state_rankings_exit() {
    if (audio_) audio_->stop_bgm();
}

// ── Gameplay ─────────────────────────────────────────────────────────────────

void Game::state_gameplay_enter() {
    std::printf("[Gameplay] Starting %s (path=%c)\n",
                chapter_title(active_chapter_), active_path_b_ ? 'B' : 'A');
    shots_fired_ = 0;
    shots_hit_   = 0;
    continue_return_state_ = GameState::Gameplay;

    if (hud_) {
        hud_->hide_boss_health();
        hud_->player1().is_active = true;
        hud_->player1().lives     = config_manager_.config().lives;
        hud_->player1().ammo      = hud_->player1().max_ammo;
        hud_->player1().score     = total_score_;
    }
    if (scene_) {
        scene_->load_chapter(active_chapter_, active_path_b_);
        scene_->load_stage_geometry(renderer_.get(),
            config_manager_.config().game_data_path.parent_path() / "extracted");
    }
    if (enemies_) {
        enemies_->set_green_blood(config_manager_.config().blood_color != 0);
        enemies_->spawn_chapter_wave(active_chapter_, 0, active_path_b_);
    }
    if (audio_) {
        audio_->play_bgm(stage_bgm_for_chapter(active_chapter_), true);
        audio_->play_voice("voice_c_105");
    }
}

void Game::state_gameplay_update() {
    if (!enemies_) return;

    u32 player_hits = 0;
    Vec3 player_pos = scene_ ? scene_->camera_position() : Vec3{};
    enemies_->update(delta_time_, player_pos, player_hits);

    if (player_hits > 0 && hud_) {
        if (audio_) audio_->play_sfx("damage1_boko");
        if (hud_->player1().lives > player_hits) {
            hud_->player1().lives -= player_hits;
        } else {
            hud_->player1().lives = 0;
            continue_return_state_ = GameState::Gameplay;
            state_machine_.change_state(GameState::Continue);
            return;
        }
    }

    // Wave cleared → advance to next corridor wave or boss encounter
    if (enemies_->alive_count() == 0) {
        if (scene_ && scene_->current_wave() + 1 < scene_->total_waves()) {
            scene_->advance_to_next_wave();
            enemies_->spawn_chapter_wave(active_chapter_, scene_->current_wave(), active_path_b_);
        } else {
            state_machine_.change_state(GameState::BossFight);
        }
    }
}

void Game::state_gameplay_exit() {
    if (audio_) {
        audio_->stop_bgm();
    }
    if (enemies_) {
        enemies_->clear();
    }
}

// ── Boss Fight ────────────────────────────────────────────────────────────────

void Game::state_boss_enter() {
    const char* bname = EnemyManager::boss_name_for_chapter(active_chapter_);
    std::printf("[Boss] %s encounter!\n", bname);
    continue_return_state_ = GameState::BossFight;
    if (audio_) {
        audio_->play_bgm(boss_bgm_for_chapter(active_chapter_), true);
        audio_->play_voice("voice_c_106");
    }
    if (enemies_) {
        enemies_->set_green_blood(config_manager_.config().blood_color != 0);
        enemies_->spawn_chapter_boss(active_chapter_);
    }
    if (hud_) {
        hud_->show_boss_health(bname, 1.0f);
    }
}

void Game::state_boss_update() {
    if (!enemies_) return;

    u32 player_hits = 0;
    Vec3 player_pos = scene_ ? scene_->camera_position() : Vec3{};
    enemies_->update(delta_time_, player_pos, player_hits);

    if (player_hits > 0 && hud_) {
        if (audio_) audio_->play_sfx("damage1_boko");
        if (hud_->player1().lives > player_hits) {
            hud_->player1().lives -= player_hits;
        } else {
            hud_->player1().lives = 0;
            hud_->hide_boss_health();
            continue_return_state_ = GameState::BossFight;
            state_machine_.change_state(GameState::Continue);
            return;
        }
    }

    if (hud_) {
        hud_->show_boss_health(EnemyManager::boss_name_for_chapter(active_chapter_), enemies_->boss_health_fraction());
    }

    if (enemies_->alive_count() == 0) {
        if (hud_) hud_->hide_boss_health();
        std::printf("[Boss] Boss defeated!\n");
        state_machine_.change_state(GameState::ChapterClear);
    }
}

// ── Continue / Game Over / Chapter Clear ──────────────────────────────────────

void Game::state_continue_enter() {
    std::printf("[Flow] Continue countdown started\n");
    continue_timer_ = 9.9;
}

void Game::state_continue_update() {
    continue_timer_ -= delta_time_;

    if (input_) {
        const auto& p1 = input_->player(0);
        if (p1.is_pressed(Button::Coin) && hud_) {
            hud_->set_credits(hud_->credits() + 1);
            if (audio_) audio_->play_sfx("cursor01");
        }
        if ((p1.is_pressed(Button::Start) || p1.is_pressed(Button::Trigger)) &&
            hud_ && hud_->credits() > 0) {
            hud_->set_credits(hud_->credits() - 1);
            hud_->player1().lives = config_manager_.config().lives;
            hud_->player1().ammo  = hud_->player1().max_ammo;
            if (audio_) audio_->play_sfx("cursor02");
            state_machine_.change_state(continue_return_state_);
            return;
        }
    }

    if (continue_timer_ <= 0.0) {
        state_machine_.change_state(GameState::GameOver);
    }
}

void Game::state_game_over_enter() {
    std::printf("[Flow] Game Over\n");
    screen_timer_ = 0.0;
    record_high_score(total_score_, active_chapter_);
    if (audio_) audio_->play_bgm("gameover", false);
}

void Game::state_game_over_update() {
    screen_timer_ += delta_time_;
    if (input_ && screen_timer_ > 0.4) {
        const auto& p1 = input_->player(0);
        if (p1.is_pressed(Button::Start) || p1.is_pressed(Button::Trigger)) {
            if (audio_) audio_->stop_bgm();
            state_machine_.change_state(GameState::Rankings);
            return;
        }
    }
    if (screen_timer_ >= 6.0) {
        if (audio_) audio_->stop_bgm();
        state_machine_.change_state(GameState::Rankings);
    }
}

void Game::state_chapter_clear_enter() {
    std::printf("[Flow] Chapter %u Clear!\n", static_cast<u32>(active_chapter_));
    screen_timer_ = 0.0;
    if (hud_) {
        hud_->player1().score += 5000;
        total_score_ = hud_->player1().score;
    }
    if (audio_) {
        audio_->play_bgm("st_clear", false);
        audio_->play_voice("voice_c_107");
    }
}

void Game::state_chapter_clear_update() {
    screen_timer_ += delta_time_;
    const bool advance = (screen_timer_ >= 8.0) ||
        (input_ && screen_timer_ > 0.4 &&
         (input_->player(0).is_pressed(Button::Start) || input_->player(0).is_pressed(Button::Trigger)));

    if (!advance) return;

    if (audio_) audio_->stop_bgm();

    if (story_mode_ && static_cast<u32>(active_chapter_) < static_cast<u32>(ChapterId::Chapter5_WheelOfFate)) {
        const u32 next_ch = static_cast<u32>(active_chapter_) + 1;
        active_chapter_ = static_cast<ChapterId>(next_ch);
        if (next_ch >= 2 && next_ch <= 4) {
            state_machine_.change_state(GameState::PathSelect);
        } else {
            launch_chapter(active_chapter_, false, true);
        }
    } else if (story_mode_ || active_chapter_ == ChapterId::Chapter5_WheelOfFate) {
        state_machine_.change_state(GameState::Ending);
    } else {
        record_high_score(total_score_, active_chapter_);
        state_machine_.change_state(GameState::ChapterSelect);
    }
}

} // namespace hotd3
