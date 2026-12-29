#include "ui_pause_view.h"

namespace pause_view {
    // The equipped icon lifts out of its slot and flies to the C button on the HUD. The menu holds the item back until
    // it lands, then asks the game to equip it.
    void update_flyer(const PauseState& s, bool map, float fit) {
        bool equipping = !map && s.equipping;
        auto now = clock::now();
        if (!equipping) {
            ui.fly.latched = false;
        } else if (!ui.fly.latched) {
            ui.fly.latched = true;
            int index = cell_index(s.equip_cell);
            Rml::Element* icon = index >= 0 && index < 8 ? ui.cells[index].icon : nullptr;
            if (icon != nullptr && !ui.cells[index].icon_src.empty()) {
                // layout position, then through the menu's fit scale around its center
                Rml::Vector2f menu_pos = ui.menu->GetAbsoluteOffset(Rml::BoxArea::Border);
                Rml::Vector2f menu_size = ui.menu->GetBox().GetSize(Rml::BoxArea::Border);
                Rml::Vector2f menu_center = menu_pos + menu_size * 0.5f;
                Rml::Vector2f size = icon->GetBox().GetSize(Rml::BoxArea::Border);
                Rml::Vector2f center = icon->GetAbsoluteOffset(Rml::BoxArea::Border) + size * 0.5f;
                center = menu_center + (center - menu_center) * fit;
                ui.fly.active = true;
                ui.fly.start = now;
                ui.fly.cell = index;
                ui.fly.button = std::clamp(s.equip_button, 0, 2);
                ui.fly.src = ui.cells[index].icon_src;
                ui.fly.from_x = center.x;
                ui.fly.from_y = center.y;
                ui.fly.from_size = size.x * fit;
                ui.flyer->SetAttribute("src", ui.fly.src);
                ui.flyer->SetProperty("width", std::to_string(ui.fly.from_size) + "px");
                ui.flyer->SetProperty("height", std::to_string(ui.fly.from_size) + "px");
            }
        }

        float elapsed = std::chrono::duration<float>(now - ui.fly.start).count();
        // opacity is inherited by value, so the flash carries the page's, which has the menu's in it
        if (ui.fly.cell >= 0 && ui.cells[ui.fly.cell].flash != nullptr) {
            float rest = std::max(0.0f, 1.0f - elapsed / equip_flash_time);
            char text[16];
            snprintf(text, sizeof(text), "%.3f", rest * rest * 0.55f * ui.page_alpha[pause::ScreenInventory]);
            set_property(ui.cells[ui.fly.cell].flash, "opacity", ui.fly.flash_value, text);
            if (rest <= 0.0f) {
                ui.fly.cell = -1;
                ui.fly.flash_value.clear();
            }
        }
        float x, y, size;
        if (elapsed >= fly_time) {
            ui.fly.active = false;
        }
        if (!ui.fly.active || !recompui::hud_c_item_rect(ui.fly.button, x, y, size)) {
            ui.flyer->SetProperty("visibility", "hidden");
            return;
        }
        float rest = 1.0f - elapsed / fly_time;
        float eased = 1.0f - rest * rest * rest;
        float cx = ui.fly.from_x + (x - ui.fly.from_x) * eased;
        float cy = ui.fly.from_y + (y - ui.fly.from_y) * eased;
        float side = ui.fly.from_size + (size - ui.fly.from_size) * eased;
        float half = ui.fly.from_size * 0.5f;
        char transform[96];
        snprintf(transform, sizeof(transform), "translate(%.2fpx, %.2fpx) scale(%.4f)", cx - half, cy - half,
                 ui.fly.from_size > 0.0f ? side / ui.fly.from_size : 1.0f);
        ui.flyer->SetProperty("transform", transform);
        float alpha = std::min(1.0f, elapsed / 0.04f) * std::min(1.0f, (fly_time - elapsed) / fly_fade_time);
        ui.flyer->SetProperty("opacity", std::to_string(alpha));
        ui.flyer->SetProperty("visibility", "visible");
    }

    // The B prompt: save, save and quit to title, or cancel. Laid out like the quit dialog. Returns whether it's open.
    bool update_save_prompt(const PauseState& s, float delta) {
        bool saving = s.quit_state == pause::QuitAsking || s.quit_state == pause::QuitSaved;
        if (saving) {
            bool saved = s.quit_state == pause::QuitSaved;
            set_text(ui.save_title, ui.save_title_value, saved ? "Game saved." : "Save your progress?");
            set_text(ui.save_text, ui.save_text_value,
                     saved ? "" : "Save to Title saves, then goes back to the title screen.");
            for (int i = 0; i < 3; i++) {
                ui.choices[i]->SetProperty("display", saved ? "none" : "inline-block");
                ui.choices[i]->SetClass("selected", static_cast<int>(s.quit_choice) == i);
            }
        }
        // quick in and out, from slightly below
        float target = saving ? 1.0f : 0.0f;
        if (ui.fade_value < 0.05f) {
            ui.prompt_value = target;
        } else {
            easing::approach(ui.prompt_value, target, 0.04f, delta);
            if (std::abs(target - ui.prompt_value) < 0.004f) {
                ui.prompt_value = target;
            }
        }
        ui.save_box->SetProperty("visibility", ui.prompt_value > 0.0f ? "visible" : "hidden");
        char transform[48];
        snprintf(transform, sizeof(transform), "translateY(%.2fdp)", (1.0f - ui.prompt_value) * 10.0f);
        set_property(ui.save_box, "transform", ui.save_transform_value, transform);
        set_property(ui.save_box, "opacity", ui.save_opacity_value, std::to_string(ui.prompt_value * ui.fade_value));
        // the game counts the fade in its own frames, this follows it smoothly
        if (s.quit_state == pause::QuitFading) {
            float fade_target = std::min(s.quit_fade * 1.2f, 1.0f);
            easing::approach(ui.quit_fade_value, fade_target, 0.05f, delta);
        } else {
            ui.quit_fade_value = 0.0f;
        }
        set_property(ui.fade, "opacity", ui.fade_overlay_value, std::to_string(ui.quit_fade_value));
        return saving;
    }

    // C buttons for mouse picking, opening toward the other row so the tray clears the frame
    void update_picker(const PauseState& s, int screen, bool saving, float delta) {
        static const recomp::GameInput c_inputs[3] = { recomp::GameInput::C_LEFT, recomp::GameInput::C_DOWN,
                                                       recomp::GameInput::C_RIGHT };
        float target = s.picker && screen == pause::ScreenInventory && !saving ? 1.0f : 0.0f;
        easing::approach(ui.picker_alpha, target, 0.04f, delta);
        if (std::abs(target - ui.picker_alpha) < 0.01f) {
            ui.picker_alpha = target;
        }
        set_property(ui.picker, "display", ui.picker_display_value, ui.picker_alpha > 0.0f ? "block" : "none");
        if (ui.picker_alpha <= 0.0f) {
            return;
        }
        if (s.picker_cell != ui.picker_placed) {
            ui.picker_placed = s.picker_cell;
            int col = s.picker_cell % pause::cols;
            int row = s.picker_cell / pause::cols;
            float left = std::clamp(col * cell_step_dp + cell_dp * 0.5f - picker_width_dp * 0.5f, 0.0f,
                                    items_section_width_dp - picker_width_dp);
            float top = grid_top_dp + (1 - row) * cell_step_dp + (cell_dp - picker_slot_dp) * 0.5f;
            ui.picker->SetProperty("left", std::to_string(left) + "dp");
            ui.picker->SetProperty("top", std::to_string(top) + "dp");
        }
        for (int b = 0; b < 3; b++) {
            uint8_t item = s.button_items[b + 1];
            std::string src = item != 0xFF ? icon_src(item) : "";
            if (src != ui.pick_icon_src[b]) {
                ui.pick_icon_src[b] = src;
                ui.pick_icons[b]->SetAttribute("src", src);
                ui.pick_icons[b]->SetProperty("visibility", src.empty() ? "hidden" : "visible");
            }
            set_text(ui.pick_glyphs[b], ui.pick_glyph_text[b], recompui::bound_glyph(c_inputs[b], "C"));
        }
        char text[48];
        snprintf(text, sizeof(text), "translateY(%.2fdp)", (1.0f - ui.picker_alpha) * 6.0f);
        set_property(ui.picker, "transform", ui.picker_transform_value, text);
        set_property(ui.picker, "opacity", ui.picker_opacity_value,
                     std::to_string(ui.picker_alpha * ui.page_alpha[pause::ScreenInventory]));
    }

    std::string plate_text(const PauseState& s, int screen, const std::string& name, float delta) {
        // same timing as OoT
        constexpr float name_time = 40.0f / 20.0f;
        constexpr float use_time = 30.0f / 20.0f;
        ui.plate_time = name == ui.plate_name ? std::fmod(ui.plate_time + delta, name_time + use_time) : 0.0f;
        ui.plate_name = name;

        std::string use;
        if (screen == pause::ScreenInventory && s.screen_cursor % pause::cols < 4) {
            use = prompt_rml(recompui::bound_glyph(recomp::GameInput::C_LEFT, "C") +
                                 recompui::bound_glyph(recomp::GameInput::C_DOWN, "C") +
                                 recompui::bound_glyph(recomp::GameInput::C_RIGHT, "C"),
                             "to Equip");
        } else if (screen == pause::ScreenMap && s.dungeon.scene >= 0) {
            use = prompt_rml(recompui::bound_glyph(recomp::GameInput::A, "A"),
                             s.dungeon_map ? "to World Map" : "to Dungeon Map");
        }
        bool busy = s.picker || s.equipping || s.quit_state != pause::QuitNone;
        return !use.empty() && !busy && !name.empty() && ui.plate_time >= name_time ? use : rml_escape(name);
    }
} // namespace pause_view
