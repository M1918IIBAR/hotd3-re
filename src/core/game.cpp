// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/game.h"
#include "core/asset_installer.h"
#include "render/renderer.h"
#include "input/input_manager.h"
#include "audio/audio_manager.h"
#include "scene/scene_manager.h"
#include "ui/hud.h"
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
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--game-data" && i + 1 < argc) {
            config_manager_.config().game_data_path = argv[++i];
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
        }
    }

    // Auto-detect or prompt to install game data if not configured
    if (config_manager_.config().game_data_path.empty() ||
        !AssetInstaller::is_valid_game_data(config_manager_.config().game_data_path)) {
        const std::filesystem::path exe_dir =
            (argc > 0 && argv && argv[0])
                ? std::filesystem::path(argv[0]).parent_path()
                : std::filesystem::current_path();

        auto found = AssetInstaller::find_existing_game_data(exe_dir);
        if (!found.empty()) {
            config_manager_.config().game_data_path = found;
            std::printf("[Game] Auto-detected game data: %s\n", found.string().c_str());
        } else {
            const auto install_root = ConfigManager::default_config_path().parent_path();
            std::filesystem::path installed;
            if (AssetInstaller::prompt_and_install(exe_dir, install_root, installed)) {
                config_manager_.config().game_data_path = installed;
                config_manager_.save(config_path);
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

    // Initialize HUD overlay
    hud_ = std::make_unique<Hud>();
    if (!hud_->init()) return false;
    hud_->load_textures(renderer_.get(), config_manager_.config().game_data_path.parent_path() / "extracted");

    // Initialize video player
    if (!init_video()) return false;

    // Initialize enemy manager
    enemies_ = std::make_unique<EnemyManager>();
    if (!enemies_->init(renderer_.get())) return false;

    // Register game states
    init_states();

    running_ = true;
    state_machine_.change_state(GameState::Init);

    std::printf("[Game] Initialization complete\n\n");
    return true;
}

void Game::run() {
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
    std::printf("[Game] Shutting down...\n");

    if (enemies_) {
        enemies_->shutdown(renderer_.get());
        enemies_.reset();
    }

    if (renderer_) {
        renderer_->shutdown();
        renderer_.reset();
    }

    input_.reset();
    audio_.reset();
    scene_.reset();
    hud_.reset();
    video_.reset();

    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }

    SDL_Quit();

    // Save config on exit
    config_manager_.save();

    s_instance_ = nullptr;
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

    state_machine_.register_state(GameState::AttractMode, "AttractMode",
        [this]() { state_attract_enter(); },
        [this]() { state_attract_update(); },
        nullptr);

    state_machine_.register_state(GameState::Gameplay, "Gameplay",
        [this]() { state_gameplay_enter(); },
        [this]() { state_gameplay_update(); },
        [this]() { state_gameplay_exit(); });

    state_machine_.register_state(GameState::BossFight, "BossFight",
        [this]() { state_boss_enter(); },
        [this]() { state_boss_update(); },
        nullptr);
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
                    if (state_machine_.is_paused()) {
                        state_machine_.unpause();
                    } else {
                        state_machine_.pause();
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

            // Player 1 Trigger / Shooting
            if (p1_input.is_pressed(Button::Trigger)) {
                if (hud_->player1().ammo > 0) {
                    hud_->player1().ammo--;
                    if (audio_) {
                        audio_->play_sfx("gun08"); // Shotgun blast sound
                    }

                    // Perform shotgun raycast against active enemy hit volumes
                    auto st = state_machine_.current_state();
                    if (enemies_ && (st == GameState::Gameplay || st == GameState::BossFight)) {
                        Mat4 view = Mat4::identity();
                        Mat4 proj = Mat4::identity();
                        compute_camera_matrices(view, proj);
                        Ray ray = HitDetection::screen_to_ray(
                            hud_->player1().crosshair_pos,
                            { screen_w, screen_h },
                            view,
                            proj);
                        if (scene_) {
                            ray.origin = scene_->camera_position();
                        }
                        auto colliders = enemies_->collect_colliders();
                        auto hits = HitDetection::cast_shotgun_blast(ray, colliders);
                        u32 score_gained = enemies_->process_shotgun_hits(hits);
                        hud_->player1().score += score_gained;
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
    if (!renderer_) return;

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

        // 1 Hz "Press Start" indicator bar
        if (static_cast<int>(title_idle_timer_ * 2.0) % 2 == 0) {
            renderer_->draw_rect({fw * 0.35f, fh * 0.78f, fw * 0.30f, 28.0f},
                                 Color{0.85f, 0.12f, 0.12f, 0.9f}, true);
        }
        if (hud_) {
            hud_->render(renderer_.get());
        }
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
    }

    renderer_->end_frame();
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
    if (logo_timer_ >= kLogoDisplayTime) {
        state_machine_.change_state(GameState::TitleScreen);
    }
}

void Game::state_logo_exit() {
    destroy_tiled_sprite_sequence(renderer_.get(), logo_sprite_);
}

// ── Title Screen ──────────────────────────────────────────────────────────────

void Game::state_title_enter() {
    std::printf("[Title] Press Start!\n");
    title_idle_timer_ = 0.0;

    // Start title BGM (bgm001.adx — theme music plays on loop at title screen)
    if (audio_) {
        audio_->play_bgm("bgm001", true);
    }

    if (renderer_) {
        const auto extracted =
            config_manager_.config().game_data_path.parent_path() / "extracted";
        load_tiled_sprite_sequence(
            renderer_.get(), extracted / "SPR" / "DAT_019", "scr_a_titlebg", title_sprite_);
    }
}

void Game::state_title_update() {
    title_idle_timer_ += delta_time_;

    // Any player input resets the idle timer
    if (input_) {
        const auto& p1 = input_->player(0);
        if (p1.is_pressed(Button::Trigger) ||
            p1.is_pressed(Button::Reload)  ||
            p1.is_pressed(Button::Start)   ||
            p1.is_pressed(Button::Coin)) {
            title_idle_timer_ = 0.0;
        }

        // Start button (Enter) or Trigger (Left Click) → begin game
        if (p1.is_pressed(Button::Start) || p1.is_pressed(Button::Trigger)) {
            if (hud_ && hud_->credits() > 0) {
                hud_->set_credits(hud_->credits() - 1);
                state_machine_.change_state(GameState::Gameplay);
                return;
            }
        }
    }

    // No input for kTitleIdleTimeout seconds → attract mode
    if (title_idle_timer_ >= kTitleIdleTimeout) {
        state_machine_.change_state(GameState::AttractMode);
    }
}

void Game::state_title_exit() {
    if (audio_) {
        audio_->stop_bgm();
    }
    destroy_tiled_sprite_sequence(renderer_.get(), title_sprite_);
}

// ── Attract Mode ─────────────────────────────────────────────────────────────

void Game::state_attract_enter() {
    std::printf("[Attract] Playing attract sequence...\n");

    // Open and play the attract-mode FMV.
    // The original game uses mvi/TITLE_US_CS.SFD (Sofdec, MPEG-1 video + ADX).
    // We open it here; actual decode is pending full Sofdec integration.
    if (video_) {
        namespace fs = std::filesystem;
        fs::path sfd_path =
            config_manager_.config().game_data_path.parent_path()
            / "game_data" / "mvi" / "TITLE_US_CS.SFD";

        if (video_->open_file(sfd_path.string())) {
            video_->play();
            std::printf("[Attract] Playing %s\n", sfd_path.string().c_str());
        } else {
            std::printf("[Attract] SFD not found — returning to title in %gs\n",
                        kTitleIdleTimeout);
        }
    }
}

void Game::state_attract_update() {
    // Any player input → back to title
    if (input_) {
        const auto& p1 = input_->player(0);
        if (p1.is_pressed(Button::Trigger) ||
            p1.is_pressed(Button::Start)   ||
            p1.is_pressed(Button::Coin)) {
            if (video_) video_->stop();
            state_machine_.change_state(GameState::TitleScreen);
            return;
        }
    }

    // Video finished → return to title
    if (!video_ || video_->has_finished() || !video_->is_playing()) {
        state_machine_.change_state(GameState::TitleScreen);
    }
}

// ── Gameplay ─────────────────────────────────────────────────────────────────

void Game::state_gameplay_enter() {
    std::printf("[Gameplay] Starting gameplay — Chapter 1\n");
    if (hud_) {
        hud_->player1().is_active = true;
        hud_->player1().lives     = 3;
        hud_->player1().ammo      = hud_->player1().max_ammo;
        hud_->player1().score     = 0;
    }
    if (scene_) {
        scene_->load_chapter(ChapterId::Chapter1_Entrance);
        scene_->load_stage_geometry(renderer_.get(),
            config_manager_.config().game_data_path.parent_path() / "extracted");
    }
    if (enemies_) {
        enemies_->spawn_chapter_wave(ChapterId::Chapter1_Entrance);
    }
    if (audio_) {
        audio_->play_bgm("bgmst1", true);
    }
}

void Game::state_gameplay_update() {
    if (!enemies_) return;

    u32 player_hits = 0;
    Vec3 player_pos = scene_ ? scene_->camera_position() : Vec3{};
    enemies_->update(delta_time_, player_pos, player_hits);

    if (player_hits > 0 && hud_) {
        if (hud_->player1().lives > player_hits) {
            hud_->player1().lives -= player_hits;
        } else {
            hud_->player1().lives = 0;
            std::printf("[Gameplay] Player out of lives — returning to Title\n");
            state_machine_.change_state(GameState::TitleScreen);
            return;
        }
    }

    // Wave cleared → advance to boss encounter
    if (enemies_->alive_count() == 0) {
        state_machine_.change_state(GameState::BossFight);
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
    std::printf("[Boss] Boss encounter!\n");
    if (audio_) {
        audio_->play_bgm("bgmboss", true);
    }
    if (enemies_) {
        enemies_->spawn_chapter_wave(ChapterId::Chapter5_WheelOfFate);
    }
    if (hud_) {
        // Show boss health bar at 100 %
        hud_->show_boss_health("DEATH", 1.0f);
    }
}

void Game::state_boss_update() {
    if (!enemies_) return;

    u32 player_hits = 0;
    Vec3 player_pos = scene_ ? scene_->camera_position() : Vec3{};
    enemies_->update(delta_time_, player_pos, player_hits);

    if (player_hits > 0 && hud_) {
        if (hud_->player1().lives > player_hits) {
            hud_->player1().lives -= player_hits;
        } else {
            hud_->player1().lives = 0;
            hud_->hide_boss_health();
            state_machine_.change_state(GameState::TitleScreen);
            return;
        }
    }

    // Update boss health bar from active boss entity
    if (hud_) {
        for (const auto& enemy : enemies_->enemies()) {
            if (enemy.is_boss) {
                f32 frac = (enemy.max_health > 0.0f) ? (enemy.health / enemy.max_health) : 0.0f;
                hud_->show_boss_health("DEATH", frac);
                break;
            }
        }
    }

    if (enemies_->alive_count() == 0) {
        if (hud_) hud_->hide_boss_health();
        std::printf("[Boss] Boss defeated!\n");
        state_machine_.change_state(GameState::TitleScreen);
    }
}

} // namespace hotd3
