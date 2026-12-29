#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include "recomp_ui.h"
#include "ui_assets.h"
#include "ui_menu_input.h"
#include "recomp_settings.h"
#include "tml_config.h"
#include "tml_support.h"
#include "tml_game.h"
#include "librecomp/game.hpp"
#include "ultramodern/ultramodern.hpp"
#include "RmlUi/Core.h"
#include "nfd.h"
#include "../../lib/rt64/src/contrib/stb/stb_image.h"

#include "ui_easing.h"
#include "ui_noise.h"
#include "ui_rml.h"

// Front end internals shared by its files: file names, title effects, screen markup, actions and selection
// movement. ui_launcher.cpp has the public side, the events and the update.

extern std::atomic<bool> rom_valid;
extern std::string version_string;
extern std::vector<recomp::GameEntry> supported_games;

namespace launcher_view {
    using recompui::to_dp;
    using recompui::rml_escape;
    using recompui::rml_text;

    enum class Screen { Title, Menu, Files, FileMenu, Name, CopyTo, EraseConfirm };

    constexpr int name_length = 8;
    // fade speed of the art behind the front end, it gives way to the title scene once the game is running
    constexpr float background_tau = 0.25f;
    // cover lift, and the max wait for the art and title scene
    constexpr float cover_lift_time = 1.2f;
    constexpr float cover_wait_max = 4.0f;
    constexpr float reveal_time = 0.14f;
    // the logo takes a moment to move up, the screen follows it
    constexpr float reveal_after_logo = 0.08f;
    constexpr float logo_box_dp = 860.0f;
    // logo shadow offset below it, and the shadow image padding per side, in logo pixels
    constexpr float logo_shadow_drop_dp = 5.0f;
    constexpr float logo_shadow_pad = 48.0f;
    // how fast the selection catches up to where it moved
    constexpr float cursor_tau = 0.04f;

    // focus.png, the corners around a file: its size, how much of it is a dp, and how far it goes past the file
    constexpr float focus_px_w = 2088.0f;
    constexpr float focus_px_h = 376.0f;
    constexpr float focus_px_per_dp = 2.0f;
    constexpr float focus_outset_dp = 22.0f;

    enum class Move { Up, Down, Left, Right };

    // one pickable item on a screen, in build order
    struct Selectable {
        std::string action;
        bool enabled = true;
    };

    struct FrontEnd {
        Screen screen = Screen::Title;
        Screen built_screen = Screen::Title;
        int file = 0;
        std::string name;
        // name keyboard: capital for the next letter only, and caps lock
        bool shift = false;
        bool caps = false;
        bool dirty = true;
        bool started = false;
        // the title scene has been up, so show the forest instead of the art
        bool scene_seen = false;
        bool was_loading = false;
        // a file load was asked for and the game hasn't started it yet, it waits for the scene to fade in
        std::chrono::steady_clock::time_point load_sent{};
        bool in_game = false;
        std::deque<std::string> actions;
        recompui::FrontendState shown;
        bool has_shown = false;
        Rml::Element* content = nullptr;
        Rml::Element* screen_el = nullptr;
        Rml::Element* cursor = nullptr;
        // its corners: top left, top right, bottom left, bottom right
        Rml::Element* corners[4] = {};
        Rml::ElementDocument* doc = nullptr;
        Rml::Element* body = nullptr;
        // single selection owned here instead of by the focus chain, so the pointer and buttons move the same thing
        int sel = 0;
        std::vector<Selectable> sels;
        std::vector<Rml::Element*> sel_els;
        std::deque<Move> moves;
        // a direction held on a pad or stick
        recompui::MenuRepeater repeater;
        bool layout_dirty = false;
        bool cursor_snap = true;
        // half size corners on the buttons and keys
        bool cursor_small = false;
        // the size the corners were last fitted to
        float cursor_fit[2] = {};
        float cursor_rect[4] = {};
        std::chrono::steady_clock::time_point cursor_time{};
        // the title effects (ui_launcher_fx.cpp), loaded on another thread
        std::atomic<bool> fx_ready{ false };
        bool fx_built = false;
        Rml::Element* bg = nullptr;
        float bg_alpha = -1.0f;
        // black over everything each time it opens, lifted once the art and title scene are ready
        Rml::Element* cover = nullptr;
        bool cover_lifted = false;
        float cover_start = -1.0f;
        // how much of the screen the cover still hides. Buttons wait for it, or they'd pick things nobody can see
        float cover_opacity = 1.0f;
        std::string markup;
        bool reveal_active = false;
        float reveal_delay = 0.0f;
        std::chrono::steady_clock::time_point reveal_start{};
        float logo_dp_per_px = 1.0f;
        int logo_px_w = 1;
        int logo_px_h = 1;
        std::chrono::steady_clock::time_point shown_time{};
    };
    struct RomResult {
        std::mutex mutex;
        bool ready = false;
        bool valid = false;
        std::string message;
    };

    struct Rect {
        float x, y, w, h;
    };

    extern FrontEnd fe;
    extern recompui::Layer* layer;
    extern std::thread art_thread;
    extern std::atomic<bool> art_cancel;
    extern std::thread rom_thread;
    extern std::atomic<bool> rom_busy;
    extern RomResult rom_result;
    extern std::vector<Selectable> build_sels;

    // ui_launcher_names.cpp: file names and text
    char decode_char(uint8_t c);
    uint8_t encode_char(char c);
    std::string file_name(const recompui::FrontendFile& file);

    // ui_launcher.cpp
    Rml::Element* add_image(Rml::Element* parent, const std::string& src, const char* classes = nullptr);
    void animate_reveal(std::chrono::steady_clock::time_point now);

    // ui_launcher_camera.cpp: the title scene's view and projection as MtxF, eased between game frames
    struct TitleView {
        float m[16] = {};
    };
    bool title_view(TitleView& out);

    // The title effects: the logo and what's drawn over the title scene (ui_launcher_fx.cpp and
    // ui_launcher_light.cpp). Art loads on art_thread, which sets fe.fx_ready;
    // build_fx then runs once, animate_fx every frame while the front end is up with t in seconds since it came up,
    // and reset_fx when it's hidden.
    void load_logo_art();
    void build_fx();
    void animate_fx(float t);
    void reset_fx();

    // ui_launcher_flame.cpp: the logo's flame, called from ui_launcher_fx.cpp. Its art is assets/<folder>/fire/NN.png,
    // core.png and ember.png. The size and logo position are in pixels of the fire frames.
    struct Flame {
        const char* folder;
        float width;
        float height;
        float logo_x;
        float logo_y;
        float logo_width;
    };
    // on art_thread
    void load_flame_art(const Flame& flame);
    void build_flame(const Flame& flame);
    void animate_flame(float t, float fade);
    void reset_flame();

    // ui_launcher_screens.cpp: screen text
    float ui_scale();
    std::string hearts_rml(const recompui::FrontendFile& file);
    std::string sel_open(const char* cls, const std::string& action, bool enabled = true);
    void set_screen(Screen screen, int sel = 0);
    std::string name_rml();
    std::string screen_rml();
    void start_name_entry(int file);
    void send_new_file();

    // ui_launcher_actions.cpp: what the choices do
    void do_action(const std::string& action);
    void check_rom(std::filesystem::path path);
    void pick_rom(const std::filesystem::path& path);
    void select_rom();

    // ui_launcher_nav.cpp: selection movement
    bool state_changed(const recompui::FrontendState& a, const recompui::FrontendState& b);
    Rect rect_of(Rml::Element* element);
    int neighbor(Move move);
    void fix_selection();
    void update_selection(float dt);
} // namespace launcher_view
