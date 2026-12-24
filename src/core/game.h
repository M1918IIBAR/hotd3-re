// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Main Game class — owns all subsystems and runs the main loop.

#pragma once

#include "core/types.h"
#include "core/state_machine.h"
#include "core/config.h"
#include "scene/scene_manager.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

struct SDL_Window;

namespace hotd3 {

namespace ui { class GameFont; }

// Forward declarations
class IRenderer;
class InputManager;
class AudioManager;
class SceneManager;
class Hud;
class VideoPlayer;
class EnemyManager;

class Game {
public:
    Game();
    ~Game();

    // No copy/move
    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;

    // Initialize all subsystems
    bool init(int argc, char* argv[]);

    // Run the main game loop (blocks until exit)
    void run();

    // Clean shutdown
    void shutdown();

    // Accessors
    bool is_running() const { return running_; }
    StateMachine& state_machine() { return state_machine_; }
    ConfigManager& config_manager() { return config_manager_; }
    IRenderer* renderer() { return renderer_.get(); }
    InputManager* input() { return input_.get(); }
    AudioManager* audio() { return audio_.get(); }
    SceneManager* scene() { return scene_.get(); }
    Hud* hud() { return hud_.get(); }
    VideoPlayer* video() { return video_.get(); }
    EnemyManager* enemies() { return enemies_.get(); }

    // Global instance (set during init, cleared during shutdown)
    static Game* instance();

private:
    // Subsystems
    ConfigManager                config_manager_;
    StateMachine                 state_machine_;
    std::unique_ptr<IRenderer>   renderer_;
    std::unique_ptr<InputManager> input_;
    std::unique_ptr<AudioManager> audio_;
    std::unique_ptr<SceneManager> scene_;
    std::unique_ptr<Hud>          hud_;
    std::unique_ptr<VideoPlayer>  video_;
    std::unique_ptr<EnemyManager> enemies_;

    // SDL
    SDL_Window* window_ = nullptr;

    // State
    bool running_ = false;
    u64  frame_count_ = 0;

    // Timing
    // Original HOTD3 runs at fixed 60fps (16.667ms per frame)
    // We support unlocked framerate with delta time
    f64  target_frame_time_ = 1.0 / 60.0;
    f64  delta_time_ = 0.0;
    f64  total_time_ = 0.0;

    // Title / attract idle timer (seconds without input → attract mode)
    f64  title_idle_timer_ = 0.0;
    static constexpr f64 kTitleIdleTimeout = 15.0; // 15 s, same as arcade

    // Logo display timer
    f64  logo_timer_ = 0.0;
    static constexpr f64 kLogoDisplayTime = 3.0;    // 3 s

    // Front-end split-tile sprites (Sega 640x480 / 320x112 DDS atlases)
    struct SpriteTile {
        TextureHandle texture;
        f32 x = 0.0f;
        f32 y = 0.0f;
        f32 w = 0.0f;
        f32 h = 0.0f;
    };
    struct TiledSprite {
        std::vector<SpriteTile> tiles;
        f32 total_w = 0.0f;
        f32 total_h = 0.0f;
        bool valid() const { return !tiles.empty() && total_w > 0.0f && total_h > 0.0f; }
    };

    TiledSprite logo_sprite_;
    TiledSprite title_sprite_;
    TiledSprite title_logo_sprite_;
    TiledSprite press_start_sprite_;
    int         menu_selected_index_ = 0;

    TiledSprite options_bg_sprite_;
    int         options_selected_index_ = 0;

    // Verify & chapter results / continue state tracking
    u32 shots_fired_ = 0;
    u32 shots_hit_   = 0;
    u32 total_score_ = 0;
    f64 continue_timer_ = 9.9;
    f64 screen_timer_   = 0.0;
    GameState continue_return_state_ = GameState::Gameplay;

    ChapterId active_chapter_ = ChapterId::Chapter1_Entrance;
    bool      active_path_b_  = false;
    bool      story_mode_     = true;
    int       chapter_select_index_ = 0;
    int       path_select_index_    = 0;

    struct HighScoreEntry {
        std::string name;
        u32 score = 0;
        u32 chapter = 1;
        std::string rank;
    };
    std::vector<HighScoreEntry> high_scores_;
    u32 last_hit_sfx_idx_ = 0;

    bool        attract_from_menu_ = false;
    std::string cutscene_sfd_name_;
    GameState   cutscene_next_state_ = GameState::Gameplay;

    std::unique_ptr<ui::GameFont> game_font_;
    std::filesystem::path verify_frames_dir_;
    bool verify_mode_ = false;
    bool recomp_mode_ = false;
    u64  recomp_max_calls_ = 0;
    void run_verify_sequence();

    void compute_camera_matrices(Mat4& out_view, Mat4& out_proj) const;

    // ── Initialization ───────────────────────────────────────────────────
    bool init_sdl();
    bool init_window();
    bool init_renderer();
    bool init_input();
    bool init_audio();
    bool init_video();
    void init_states();

    // ── Main loop internals ──────────────────────────────────────────────
    void process_events();
    void update(f64 dt);
    void render();
    void render_frame(const std::filesystem::path& capture_path = {});

    // ── State handlers ───────────────────────────────────────────────────
    // These implement the behavior for each game state.
    // They're registered with the StateMachine during init_states().

    // Init
    void state_init_enter();
    void state_init_update();

    // Logo
    void state_logo_enter();
    void state_logo_update();
    void state_logo_exit();

    // Title screen ("Press Any Button")
    void state_title_enter();
    void state_title_update();
    void state_title_exit();

    // Main menu (ModeSelect), ChapterSelect, PathSelect, Rankings
    void state_mode_select_enter();
    void state_mode_select_update();
    void state_mode_select_exit();

    void state_chapter_select_enter();
    void state_chapter_select_update();
    void state_chapter_select_exit();

    void state_path_select_enter();
    void state_path_select_update();

    void state_ending_enter();
    void state_ending_update();
    void state_ending_exit();

    void state_rankings_enter();
    void state_rankings_update();
    void state_rankings_exit();

    void launch_chapter(ChapterId chapter, bool use_path_b, bool keep_score);
    void load_high_scores();
    void save_high_scores() const;
    void record_high_score(u32 score, ChapterId chapter);
    static const char* chapter_title(ChapterId ch);
    static const char* stage_bgm_for_chapter(ChapterId ch);
    static const char* boss_bgm_for_chapter(ChapterId ch);

    // Attract mode & Cutscenes (.SFD)
    std::filesystem::path find_sfd_path(const std::string& filename) const;
    void state_attract_enter();
    void state_attract_update();
    void state_attract_exit();
    void state_cutscene_enter();
    void state_cutscene_update();
    void state_cutscene_exit();

    // Gameplay
    void state_gameplay_enter();
    void state_gameplay_update();
    void state_gameplay_exit();

    // Boss fight
    void state_boss_enter();
    void state_boss_update();

    // Chapter progression / end screens
    void state_continue_enter();
    void state_continue_update();
    void state_game_over_enter();
    void state_game_over_update();
    void state_chapter_clear_enter();
    void state_chapter_clear_update();

    // Options menu
    void state_options_enter();
    void state_options_update();
    void state_options_exit();

    static Game* s_instance_;
};

} // namespace hotd3
