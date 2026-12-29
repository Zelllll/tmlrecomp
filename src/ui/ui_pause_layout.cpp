#include "ui_pause_view.h"

// Pause menu layout: opening and closing, pages, and the update that draws everything.

namespace pause_view {
    ViewState ui;

    void refresh_images() {
        for (FloorPicture& picture : ui.floor_pictures) {
            show_floor_picture(picture);
        }
        // icons get queued again the next time something shows one
        for (std::string& src : icons.game) {
            if (!src.empty()) {
                recompui::release_image(src);
                src.clear();
            }
        }
        refresh_world_picture();
        ui.picker_alpha = 0.0f;
    }

    // The menu opens and closes on its own clock, the game's fade steps with its frames. Opening eases out and closing
    // eases in from the same progress. Returns the scale for narrow windows.
    float update_layout(float dp, float delta, bool want_open) {
        ui.open_value =
            std::clamp(ui.open_value + (want_open ? delta / menu_motion::open_time : -delta / menu_motion::close_time),
                       0.0f, 1.0f);
        float rest = 1.0f - ui.open_value;
        ui.fade_value = 1.0f - rest * rest * rest;
        set_property(ui.menu, "opacity", ui.opacity_value, std::to_string(ui.fade_value));

        // laid out for 16:10 and wider, narrower windows scale it down to fit
        Rml::Vector2i screen = ui.window->GetContext()->GetDimensions();
        float fit = std::clamp(screen.x / dp / (menu_width_dp + 48.0f), 0.4f, 1.0f);
        set_property(ui.menu, "transform", ui.transform_value, "scale(" + std::to_string(fit) + ")");
        return fit;
    }

    // A page fades out, then the next slides in a little in the direction of the page sound. Hidden pages are moved off
    // to the side since children that set their own visibility ignore a parent's fade.
    void update_pages(int screen, float delta) {
        if (ui.fade_value < 0.05f) {
            ui.page_shown = screen;
            ui.page_in = 1.0f;
        } else if (ui.page_shown != screen) {
            ui.page_in -= delta / page_out_time;
            if (ui.page_in <= 0.0f) {
                ui.page_dir = wrap_pages(static_cast<float>(screen - ui.page_shown)) >= 0.0f ? 1.0f : -1.0f;
                ui.page_shown = screen;
                ui.page_in = 0.0f;
            }
        } else {
            ui.page_in = std::min(1.0f, ui.page_in + delta / page_in_time);
        }
        ui.page_in = std::max(ui.page_in, 0.0f);

        // the save prompt dims what's behind it. A page's own opacity replaces the menu's, so it carries the menu fade
        float dim = 1.0f - 0.45f * ui.prompt_value;
        Rml::Element* pages[3] = { ui.inventory, ui.map, ui.settings };
        bool arriving = ui.page_shown == screen;
        for (int i = 0; i < 3; i++) {
            float weight = page_weight(i);
            float rest = 1.0f - weight;
            char text[48];
            ui.page_alpha[i] = easing::smoothstep(weight) * dim * ui.fade_value;
            snprintf(text, sizeof(text), "%.3f", ui.page_alpha[i]);
            set_property(pages[i], "opacity", ui.page_opacity_value[i], text);
            // only the incoming page moves, the outgoing one just fades
            snprintf(text, sizeof(text), "translateX(%.2fdp)",
                     arriving && i == ui.page_shown ? ui.page_dir * page_slide_dp * rest * rest * rest : 0.0f);
            set_property(pages[i], "transform", ui.page_transform_value[i], text);
            set_property(pages[i], "left", ui.page_left_value[i], weight > 0.0f ? "0dp" : "-6000dp");
        }
        // the name plate goes with the page, and is empty on settings
        ui.plate_alpha = ui.page_shown == pause::ScreenSettings ? 0.0f : easing::smoothstep(ui.page_in) * ui.fade_value;
        set_property(ui.plate, "opacity", ui.plate_opacity_value, std::to_string(ui.plate_alpha));
    }

    void update_menu(const PauseState& s, bool want_open) {
        float dp = ui.window->GetContext()->GetDensityIndependentPixelRatio();
        auto now = clock::now();
        // the menu doesn't update while closed, so the first frame after has a long gap
        float delta = ui.last_frame == clock::time_point{}
                          ? 0.0f
                          : std::min(std::chrono::duration<float>(now - ui.last_frame).count(), 0.1f);
        ui.last_frame = now;

        ui.state = s;
        ui.close->SetProperty("display", recompui::get_cont_active() ? "none" : "block");
        float fit = update_layout(dp, delta, want_open);

        int screen = static_cast<int>(std::min<uint32_t>(s.screen, pause::ScreenCount - 1));
        bool map = screen == pause::ScreenMap;
        bool settings = screen == pause::ScreenSettings;
        ui.tab_inventory->SetClass("active", screen == pause::ScreenInventory);
        ui.tab_map->SetClass("active", map);
        ui.tab_settings->SetClass("active", settings);
        bool saving = update_save_prompt(s, delta);
        // all pages stay laid out so the map art is drawn before it first shows
        update_pages(screen, delta);
        bool settled = ui.page_shown == screen && ui.page_in > 0.95f;

        // settings scroll back to the top each time they open
        if (settings && !ui.settings_ready) {
            recompui::settings_enter();
        } else if (!settings && ui.settings_ready) {
            recompui::settings_leave();
        }
        ui.settings_ready = settings;
        if (page_weight(pause::ScreenSettings) > 0.0f) {
            recompui::settings_update(delta, ui.page_alpha[pause::ScreenSettings]);
        }

        update_world_picture(s, delta);
        std::string name;
        Rml::Element* target = nullptr;
        if (screen == pause::ScreenInventory) {
            name = update_cells(s);
            int index = cell_index(s.screen_cursor);
            target = index >= 0 ? ui.cells[index].root : nullptr;
        } else if (map) {
            name = s.dungeon_map ? dungeon_name(s) : world_map_point_name(s.screen_cursor);
            target = dungeon_map_target(s);
            settled = settled && ui.dungeon_value > 0.0f;
            update_map(s, delta);
        }

        if (screen != ui.prev_screen) {
            // the other screen was off to the side until this frame, start fresh at the new slot
            ui.cursor_placed = false;
            ui.prev_screen = screen;
        }
        update_picker(s, screen, saving, delta);
        update_cursor(target, !saving, settled, dp, delta, now);
        update_flyer(s, screen != pause::ScreenInventory, fit);

        // the old name fades out before the new one is set, so both are never visible
        std::string plate = plate_text(s, screen, name, delta);
        if (plate != ui.name_rml) {
            ui.name_alpha = std::max(0.0f, ui.name_alpha - delta / 0.06f);
            if (ui.name_alpha <= 0.0f) {
                set_text(ui.name, ui.name_rml, plate);
            }
        } else {
            ui.name_alpha = std::min(1.0f, ui.name_alpha + delta / 0.1f);
        }
        set_property(ui.name, "opacity", ui.name_opacity_value,
                     std::to_string(easing::smoothstep(ui.name_alpha) * ui.plate_alpha));
    }
} // namespace pause_view
