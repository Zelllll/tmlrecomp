#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>

#include "recomp_ui.h"
#include "recomp_settings.h"
#include "tml_config.h"
#include "tml_support.h"
#include "recomp_input.h"
#include "ui_assets.h"
#include "ui_pause_art.h"
#include "ui_pause_model.h"

#include "ui_easing.h"
#include "ui_noise.h"
#include "ui_rml.h"

// Pause menu view, shared by the files that draw it. ui_pause.cpp handles opening, closing and data, the others
// each draw a part: items and collection, map, cursor, prompts and the layout.

namespace pause_view {
    using recompui::to_dp;
    using recompui::prompt_rml;
    using recompui::rml_escape;
    using recompui::rml_text;

    using clock = std::chrono::steady_clock;

    // page draw data: game data and menu state
    struct PauseState : recompui::PauseSnapshot {
        int screen = 0;
        int screen_cursor = 0;
        bool picker = false;
        int picker_cell = -1;
        int quit_state = 0;
        int quit_choice = 0;
        float quit_fade = 0.0f;
        bool world_map_placed = true;
        // map page is on the dungeon map, screen_cursor is the floor
        bool dungeon_map = false;
        bool equipping = false;
        int equip_cell = -1;
        int equip_button = 0;
        // point positions on the world map image, 0 to 1 from top left
        float world_map_point_x[12] = {};
        float world_map_point_y[12] = {};
    };

    // game textures for items without a bundled HD icon
    struct IconCache {
        // all songs share one note
        bool hd_song_note = false;
        // game textures as sent, queued as images on first use
        std::vector<recompui::PauseIcon> data;
        std::string game[256];
        int serial = 0;
    };

    template <size_t N> const char* lookup(const char* const (&names)[N], int i) {
        return i >= 0 && static_cast<size_t>(i) < N ? names[i] : "";
    }

    namespace pause = recompui::pause;
    using pause::item_slots;
    // 8 item cells, then the collection: sword, pass, certificate, heart pieces and the two songs
    constexpr int cell_count = 14;
    // start of the item grid and the collection's top row under the section titles, and the cells
    constexpr int grid_top_dp = 62;
    constexpr int cell_dp = 108;
    constexpr int cell_step_dp = 126;
    constexpr int staff_notes = 6;

    // staff lines, note x positions, and each button's note height from the bottom line (C down, C right, C left, C
    // up) like the ocarina pitches
    constexpr int staff_gap_dp = static_cast<int>(pause_art::staff_gap_dp);
    constexpr int staff_top_dp = grid_top_dp + cell_dp + cell_step_dp - 4 * staff_gap_dp;
    constexpr int note_left_dp = 100;
    constexpr int note_step_dp = 56;
    constexpr float menu_width_dp = 1180.0f;
    // equip icon flight and page switch
    constexpr float fly_time = 0.28f;
    constexpr float fly_fade_time = 0.06f;
    constexpr float equip_flash_time = 0.35f;
    constexpr float page_slide_dp = 24.0f;
    constexpr float page_out_time = 0.08f;
    constexpr float page_in_time = 0.12f;
    // map image in the window, see pause.rml
    constexpr float map_left_dp = 3.0f;
    constexpr float map_top_dp = 3.0f;
    constexpr float map_width_dp = 994.0f;
    constexpr float map_height_dp = 414.0f;
    constexpr float floor_map_left_dp = 308.0f;
    constexpr float floor_map_top_dp = 40.0f;
    constexpr float floor_map_scale = 4.0f;
    // floor names down the left (one row each, around the map's middle) and dungeon items down the right
    constexpr float floor_row_dp = 62.0f;
    constexpr float floor_label_height_dp = 52.0f;
    constexpr float dungeon_item_dp = 64.0f;
    constexpr float dungeon_item_step_dp = 80.0f;

    // what a floor's picture was put together from
    struct FloorDrawn {
        const recompui::FloorMap* map = nullptr;
        uint16_t visited = 0;
        bool known = false;

        bool operator==(const FloorDrawn&) const = default;
    };

    // a floor map, stacked from its room layers on a worker thread
    struct FloorPicture {
        Rml::Element* img = nullptr;
        std::string src;
        std::vector<char> pixels;
        std::future<std::vector<char>> job;
    };

    // the world map with clouds over the places not seen yet, put together on a worker thread
    struct WorldPicture {
        Rml::Element* img = nullptr;
        std::string src;
        std::vector<char> pixels;
        // a bit for each point without clouds
        uint32_t seen = 0;
    };

    struct Cell {
        Rml::Element* root = nullptr;
        Rml::Element* icon = nullptr;
        Rml::Element* count = nullptr;
        Rml::Element* badge = nullptr;
        // lights up as its item lifts off for a C button, wells only
        Rml::Element* flash = nullptr;
        std::string icon_src;
        std::string icon_class;
        std::string count_text;
        std::string badge_text;
    };

    struct ViewState {
        // menu open amount 0 to 1, and the eased fade from it
        float open_value = 0.0f;
        float fade_value = 0.0f;
        // Current page, how far in (0 to 1) and the slide direction. A page fades out before the next comes in, so two
        // are never visible at once.
        int page_shown = 0;
        float page_in = 1.0f;
        float page_dir = 1.0f;
        float prompt_value = 0.0f;
        float cursor_alpha = 0.0f;
        float name_alpha = 1.0f;
        Rml::Element* ring = nullptr;
        float ring_x = 0.0f;
        float ring_y = 0.0f;
        float ring_alpha = 0.0f;
        float marker_cover[12] = {};
        Rml::Element* flyer = nullptr;
        Rml::Element* menu = nullptr;
        Rml::Element* close = nullptr;
        Rml::Element* tab_inventory = nullptr;
        Rml::Element* tab_map = nullptr;
        Rml::Element* tab_settings = nullptr;
        // C button picker the mouse opens beside an item
        Rml::Element* picker = nullptr;
        Rml::Element* pick_icons[3] = {};
        Rml::Element* pick_glyphs[3] = {};
        std::string pick_icon_src[3];
        std::string pick_glyph_text[3];
        float picker_alpha = 0.0f;
        int picker_placed = -1;
        std::string picker_transform_value;
        std::string picker_opacity_value;
        std::string picker_display_value;
        PauseState state;
        Rml::Element* settings = nullptr;
        Rml::Element* plate = nullptr;
        Rml::Element* inventory = nullptr;
        Rml::Element* map = nullptr;
        Rml::Element* map_link = nullptr;
        Rml::Element* markers[12] = {};
        uint8_t marker_state[12] = {};
        Rml::Element* window = nullptr;
        Rml::Element* cursor = nullptr;
        int prev_screen = 0;
        bool settings_ready = false;
        Rml::Element* name = nullptr;
        Rml::Element* save_box = nullptr;
        Rml::Element* save_title = nullptr;
        Rml::Element* save_text = nullptr;
        Rml::Element* fade = nullptr;
        Rml::Element* choices[3] = {};
        Cell cells[cell_count];
        Rml::Element* notes[staff_notes] = {};
        Rml::Element* beads[staff_notes] = {};
        std::string note_text[staff_notes];
        // icon flying from its item to the C button
        struct {
            bool active = false;
            bool latched = false;
            int button = 0;
            clock::time_point start{};
            std::string src;
            float from_x = 0.0f;
            float from_y = 0.0f;
            float from_size = 0.0f;
            // the cell it left, which flashes
            int cell = -1;
            std::string flash_value;
        } fly;
        std::string stud_src;
        std::string chest_src;
        std::string skull_src;
        std::string marker_src[12];
        std::string name_rml;
        std::string plate_name;
        float plate_time = 0.0f;
        std::string save_title_value;
        std::string save_text_value;
        float cursor_x = 0.0f;
        float cursor_y = 0.0f;
        bool cursor_placed = false;
        // last values set on per-frame elements, so unchanged ones are skipped
        std::string opacity_value;
        std::string transform_value;
        std::string page_opacity_value[3];
        std::string page_transform_value[3];
        std::string page_left_value[3];
        std::string plate_opacity_value;
        // the plate's opacity, which the name in it multiplies in
        float plate_alpha = 0.0f;
        std::string cursor_transform_value;
        std::string cursor_opacity_value;
        std::string name_opacity_value;
        std::string save_opacity_value;
        std::string save_transform_value;
        std::string ring_transform_value;
        std::string ring_opacity_value;
        std::string fade_overlay_value;
        float cursor_width = 0.0f;
        float cursor_height = 0.0f;
        float quit_fade_value = 0.0f;
        // dungeon map: fade over the world map, a picture per floor, Link's room and the picked floor's contents
        Rml::Element* world_map = nullptr;
        Rml::Element* dungeon_map = nullptr;
        float dungeon_value = 0.0f;
        std::string world_opacity_value;
        std::string dungeon_opacity_value;
        std::string world_left_value;
        std::string dungeon_left_value;
        FloorPicture floor_pictures[recompui::dungeon_floors];
        FloorDrawn floor_drawn[recompui::dungeon_floors];
        float floor_alpha[recompui::dungeon_floors] = {};
        std::string floor_opacity_value[recompui::dungeon_floors];
        Rml::Element* floor_labels[recompui::dungeon_floors] = {};
        Rml::Element* floor_names[recompui::dungeon_floors] = {};
        Rml::Element* floor_link[recompui::dungeon_floors] = {};
        Rml::Element* floor_boss[recompui::dungeon_floors] = {};
        std::string floor_text[recompui::dungeon_floors];
        std::string floor_layout;
        std::string here_color_value;
        std::string here_src;
        Rml::Element* floor_here = nullptr;
        std::string here_opacity_value;
        Rml::Element* floor_marks = nullptr;
        std::string marks_rml;
        Cell dungeon_items[3];
        // each page's opacity with the menu fade in it, which children setting their own have to multiply in
        float page_alpha[3] = {};
        // world map without clouds, the picture on screen, and the one with new places that fades in over it
        std::shared_ptr<const recompui::PauseIcon> world_base;
        WorldPicture world_shown;
        WorldPicture world_next;
        float world_reveal = 0.0f;
        uint32_t world_job_seen = 0;
        std::future<std::vector<char>> world_job;
        std::string world_next_opacity_value;
        std::string link_opacity_value;
        int link_point = -1;
        clock::time_point last_frame{};
    };

    constexpr float picker_width_dp = 232.0f;
    constexpr float picker_slot_dp = 72.0f;
    constexpr float picker_gap_dp = 8.0f;
    constexpr float items_section_width_dp = 486.0f;

    extern IconCache icons;
    extern ViewState ui;

    // ui_pause_names.cpp: names
    const char* item_name(int item);
    const char* world_map_point_name(int point);

    // ui_pause_inventory.cpp: item images, and further down the items and collection
    std::string icon_src(int item);
    void load_icons(std::vector<recompui::PauseIcon>&& loaded);

    // ui_pause_util.cpp: helpers
    float wrap_pages(float d);
    float page_weight(int page);
    void set_text(Rml::Element* element, std::string& cache, const std::string& value);
    void set_property(Rml::Element* element, const char* name, std::string& cache, const std::string& value);
    Rml::Element* add_child(Rml::ElementDocument* doc, Rml::Element* parent, const char* tag, const char* cls);

    // ui_pause_inventory.cpp: items and collection
    int cell_index(int cursor);
    Rml::Element* make_cell(Rml::ElementDocument* doc, Rml::Element* parent, int left_dp, int top_dp, int width_dp,
                            int height_dp, const char* kind, Cell& cell);
    void make_staff(Rml::ElementDocument* doc, Rml::Element* parent);
    void update_staff(int song);
    void set_cell(Cell& cell, const std::string& src, const std::string& icon_class, const std::string& count,
                  const std::string& badge);
    std::string update_cells(const PauseState& s);
    int cursor_of_cell(int i);

    // ui_pause_map.cpp: world and dungeon maps
    void init_dungeon_map(Rml::ElementDocument* doc);
    // puts a finished floor picture up under a new src, also when the menu opens again
    void show_floor_picture(FloorPicture& picture);
    void update_map(const PauseState& s, float delta);
    // the world map's picture follows the places seen, on every page so it's ready when the map opens
    void update_world_picture(const PauseState& s, float delta);
    void refresh_world_picture();
    // floor name in the list, dungeon name for the plate
    Rml::Element* dungeon_map_target(const PauseState& s);
    std::string dungeon_name(const PauseState& s);

    // ui_pause_cursor.cpp: cursor
    void update_cursor(Rml::Element* target, bool visible, bool settled, float dp, float delta,
                       std::chrono::steady_clock::time_point now);

    // ui_pause_prompts.cpp
    void update_flyer(const PauseState& s, bool map, float fit);
    bool update_save_prompt(const PauseState& s, float delta);
    void update_picker(const PauseState& s, int screen, bool saving, float delta);
    std::string plate_text(const PauseState& s, int screen, const std::string& name, float delta);

    // ui_pause_layout.cpp: opening, pages and the update loop
    void refresh_images();
    float update_layout(float dp, float delta, bool want_open);
    void update_pages(int screen, float delta);
    void update_menu(const PauseState& s, bool want_open);
} // namespace pause_view
