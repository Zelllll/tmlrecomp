#include "ui_settings_view.h"

// Per-frame drawing of the settings page.

namespace settings_view {
    namespace {
        void set_opacity(Rml::Element* element, std::string& shown, float value) {
            char text[16];
            snprintf(text, sizeof(text), "%.3f", value);
            if (shown != text) {
                shown = text;
                element->SetProperty("opacity", text);
            }
        }

        // what the visible category page shows at, with the host's fade in it
        float page_alpha(const View& view) {
            return view.alpha * view.outer;
        }
    } // namespace

    void update_text(View& view) {
        Category& cat = cur(view);

        std::string info;
        std::optional<recompui::config::BindingRefusal> refused = recompui::config::binding_refusal();
        if (view.confirming_reset) {
            info = rml_escape("Reset " + cat.name + "?");
        } else if (refused) {
            info = "<span class=\"sv-glyph\">" + rml_escape(refused->field.to_string()) +
                   "</span> is already used for " + rml_escape(binding_name(refused->owner));
        }
        if (info != view.info_shown) {
            view.info_shown = info;
            view.info->SetInnerRML(info);
        }

        // pills at the bottom right: Reset, or the two answers once asked
        std::string pills;
        bool recording = recompui::config::binding_active();
        bool pause_menu = &view != overlay_view;
        if (view.confirming_reset) {
            pills = prompt_rml(recompui::settings_glyph(recompui::SettingsAction::Accept, pause_menu), "Reset") + "|" +
                    prompt_rml(recompui::settings_glyph(recompui::SettingsAction::Back, pause_menu), "Keep");
        } else if (cat.reset && !recording) {
            pills = "|" + prompt_rml(recompui::settings_glyph(recompui::SettingsAction::Reset, pause_menu), "Reset");
        }
        if (pills != view.pills_shown) {
            view.pills_shown = pills;
            size_t bar = pills.find('|');
            std::string first = pills.substr(0, bar);
            std::string second = bar == std::string::npos ? "" : pills.substr(bar + 1);
            view.pill_a->SetInnerRML(first);
            view.pill_a->SetProperty("display", first.empty() ? "none" : "block");
            view.pill_a->SetAttribute("act", "confirm");
            view.pill_b->SetInnerRML(second);
            view.pill_b->SetProperty("display", second.empty() ? "none" : "block");
            view.pill_b->SetAttribute("act", view.confirming_reset ? "cancel" : "reset");
        }
    }

    void update_rows(View& view, float dt) {
        Category& cat = vis(view);
        bool recording = recompui::config::binding_active();
        bool is_active_page = view.shown == view.active;
        float page = page_alpha(view);
        for (size_t r = 0; r < cat.rows.size(); r++) {
            Row& row = cat.rows[r];
            if (!row_visible(row) || row.kind == Kind::Header) {
                continue;
            }
            bool selected = is_active_page && static_cast<int>(r) == cat.selected;
            bool enabled = row_enabled(row);
            int state = (selected ? 1 : 0) | (enabled ? 2 : 0) | (recording ? 4 : 0);
            if (row.kind == Kind::Slider) {
                int value = row.get();
                state |= (value <= row.min ? 8 : 0) | (value >= row.max ? 16 : 0);
            }
            bool changed = state != row.shown_state;
            row.shown_state = state;
            if (changed) {
                row.label_el->SetClass("off", !enabled);
            }

            if (row.kind == Kind::Choice && row.pills) {
                int index = clamp_option(row, row.get());
                for (size_t i = 0; i < row.options.size(); i++) {
                    std::string key = std::to_string(static_cast<int>(i) == index);
                    if (key != row.shown_pill[i]) {
                        row.shown_pill[i] = key;
                        bool on = static_cast<int>(i) == index;
                        row.pill_els[i]->SetInnerRML(rml_escape(row.options[i]));
                        row.pill_els[i]->SetClass("on", on);
                    }
                }
            } else if (row.kind == Kind::Choice) {
                int index = clamp_option(row, row.get());
                const std::string& text = row.options[index];
                if (text != row.shown[0]) {
                    row.shown[0] = text;
                    row.value->SetInnerRML(rml_escape(text));
                }
                if (changed) {
                    row.value->SetClass("off", !enabled);
                    row.arrow_left->SetProperty("display", enabled ? "block" : "none");
                    row.arrow_right->SetProperty("display", enabled ? "block" : "none");
                }
                float tri = selected ? 1.0f : 0.55f;
                set_opacity(row.tri_left, row.tri_shown[0], tri * page);
                set_opacity(row.tri_right, row.tri_shown[1], tri * page);
            } else if (row.kind == Kind::Slider) {
                int value = row.get();
                std::string text = std::to_string(value) + row.unit;
                if (text != row.shown[0]) {
                    row.shown[0] = text;
                    row.value->SetInnerRML(rml_escape(text));
                }
                float frac = row.max > row.min ? static_cast<float>(value - row.min) / (row.max - row.min) : 0.0f;
                if (std::abs(frac - row.shown_fill) > 0.0005f) {
                    row.shown_fill = frac;
                    row.fill->SetProperty("width", to_dp(std::max(8.0f, (bar_w_dp - 6.0f) * frac)));
                }
                float tri = selected ? 1.0f : 0.55f;
                set_opacity(row.tri_left, row.tri_shown[0], (value > row.min ? tri : 0.2f) * page);
                set_opacity(row.tri_right, row.tri_shown[1], (value < row.max ? tri : 0.2f) * page);
            } else {
                for (int s = 0; s < slots_per_binding; s++) {
                    std::string markup;
                    if (s < 2) {
                        if (recording && selected && cat.slot == s) {
                            markup = "Press...";
                        } else {
                            bool glyph = false;
                            std::string text = binding_text(row, s, glyph);
                            markup = glyph ? "<span class=\"sv-glyph\">" + rml_escape(text) + "</span>"
                                           : "<span class=\"sv-add\">+</span>";
                        }
                    } else if (selected && !recording) {
                        // only the selected row shows a clear button (a multiplication sign), the others keep the space empty
                        markup = "<span class=\"sv-clear\">\xC3\x97</span>";
                    }
                    if (markup != row.shown[s]) {
                        row.shown[s] = markup;
                        row.slots[s]->SetInnerRML(markup);
                        // shown, it follows the page's opacity
                        if (s == 2 && markup.empty()) {
                            row.slots[s]->SetProperty("opacity", "0");
                        } else if (s == 2) {
                            row.slots[s]->RemoveProperty("opacity");
                        }
                    }
                }
            }
        }
        (void)dt;
    }

    void update_cursor(View& view, float dt) {
        Category& cat = vis(view);
        Row& row = cat.rows[cat.selected];
        bool on_active = view.shown == view.active;
        float target_y = visible_index(cat, cat.selected) * row_dp;
        if (!view.cursor_placed) {
            view.cursor_y = target_y;
            view.cursor_placed = true;
        } else {
            view.cursor_y += (target_y - view.cursor_y) * easing::follow(cursor_tau, dt);
        }
        // highlight stays within the visible rows
        if (view.cursor->GetParentNode() != cat.content) {
            Rml::ElementPtr moved = view.cursor->GetParentNode()->RemoveChild(view.cursor);
            cat.content->InsertBefore(std::move(moved), cat.content->GetFirstChild());
        }
        float want = on_active && selectable(row) ? 1.0f : 0.0f;
        view.cursor_alpha += (want - view.cursor_alpha) * easing::follow(0.05f, dt);
        // scrolled out of the list the highlight goes with its row, nothing clips it
        float row_y = view.cursor_y - cat.scroll;
        float outside = std::max(std::max(-row_y, row_y + row_dp - rows_dp), 0.0f);
        float in_list = std::clamp(1.0f - outside / (row_dp * 0.5f), 0.0f, 1.0f);
        float highlight = view.cursor_alpha * in_list * page_alpha(view);
        view.cursor->SetProperty("top", to_dp(view.cursor_y));
        view.cursor->SetProperty("opacity", std::to_string(highlight));
        view.cursor->SetProperty("visibility", in_list > 0.0f ? "visible" : "hidden");

        // the selected box on a binding row glides along the row
        bool on_binding = row.kind == Kind::Binding && row.slots[0] != nullptr;
        if (on_binding) {
            Rml::Vector2f root_pos = row.root->GetAbsoluteOffset(Rml::BoxArea::Border);
            Rml::Vector2f slot_pos = row.slots[cat.slot]->GetAbsoluteOffset(Rml::BoxArea::Border);
            Rml::Vector2f slot_size = row.slots[cat.slot]->GetBox().GetSize(Rml::BoxArea::Border);
            float dp = view.doc->GetContext()->GetDensityIndependentPixelRatio();
            float x = (slot_pos.x - root_pos.x) / dp - 3.0f;
            float w = slot_size.x / dp;
            if (view.slot_w <= 0.0f) {
                view.slot_x = x;
                view.slot_w = w;
            } else {
                view.slot_x += (x - view.slot_x) * easing::follow(cursor_tau, dt);
                view.slot_w += (w - view.slot_w) * easing::follow(cursor_tau, dt);
            }
            view.slot_cursor->SetProperty("left", to_dp(view.slot_x));
            view.slot_cursor->SetProperty("width", to_dp(view.slot_w));
            view.slot_cursor->SetProperty("opacity", std::to_string(highlight));
        } else {
            view.slot_w = 0.0f;
            view.slot_cursor->SetProperty("opacity", "0");
        }
    }

    void update_view(View& view, float dt, float outer) {
        dt = std::min(dt, 0.1f);
        view.outer = outer;

        // the outgoing page fades first and the next one fades in after, never both at once
        float target = view.shown == view.active ? 1.0f : 0.0f;
        if (view.alpha != target) {
            float step = dt / (target > view.alpha ? in_time : out_time);
            view.alpha =
                target > view.alpha ? std::min(target, view.alpha + step) : std::max(target, view.alpha - step);
            if (view.alpha <= 0.0f && view.shown != view.active) {
                vis(view).page->SetProperty("display", "none");
                view.shown = view.active;
                view.page_opacity.clear();
                relayout(vis(view));
                view.cursor_placed = false;
                view.slot_w = 0.0f;
                view.cursor_alpha = 0.0f;
                vis(view).scroll = vis(view).scroll_target;
                vis(view).page->SetProperty("display", "block");
            }
        }
        set_opacity(vis(view).page, view.page_opacity, page_alpha(view));

        Category& cat = vis(view);
        if (visible_signature(cat) != cat.signature) {
            relayout(cat);
        }
        settle_selection(view);

        update_rows(view, dt);

        float max_scroll = std::max(0.0f, cat.visible_count * row_dp - rows_dp);
        cat.scroll_target = std::clamp(cat.scroll_target, 0.0f, max_scroll);
        cat.scroll += (cat.scroll_target - cat.scroll) * easing::follow(scroll_tau, dt);
        if (std::abs(cat.scroll_target - cat.scroll) < 0.1f) {
            cat.scroll = cat.scroll_target;
        }
        if (cat.scroll != cat.applied_scroll) {
            cat.applied_scroll = cat.scroll;
            cat.content->SetProperty("transform", "translateY(" + to_dp(-cat.scroll) + ")");
            cull_rows(cat);
        }
        update_cursor(view, dt);

        // tabs: the active one is bright with a gold underline that glides along
        for (size_t c = 0; c < view.cats.size(); c++) {
            view.cats[c].tab->SetClass("active", static_cast<int>(c) == view.active);
        }
        float underline_target = view.tabs_left + view.active * tab_w_dp + (tab_w_dp - 120.0f) * 0.5f;
        if (view.underline_x < 0.0f) {
            view.underline_x = underline_target;
        } else {
            view.underline_x += (underline_target - view.underline_x) * easing::follow(0.04f, dt);
        }
        view.underline->SetProperty("left", to_dp(view.underline_x));
        set_opacity(view.underline, view.underline_opacity, view.outer);

        if (max_scroll > 0.0f) {
            float track = rows_dp - 12.0f;
            float thumb = std::max(24.0f, track * rows_dp / (cat.visible_count * row_dp));
            float top = rows_top_dp + 6.0f + (track - thumb) * (cat.scroll / max_scroll);
            view.scroll_bar->SetProperty("height", to_dp(thumb));
            view.scroll_bar->SetProperty("top", to_dp(top));
            set_opacity(view.scroll_bar, view.scroll_opacity, view.outer);
        } else {
            set_opacity(view.scroll_bar, view.scroll_opacity, 0.0f);
        }

        update_text(view);
    }

    void enter_view(View& view) {
        recompui::config::discard_graphics();
        // the controls page starts on whichever device was used last
        recomp::InputDevice last_device = recomp::get_last_input_device();
        if (last_device == recomp::InputDevice::Controller || last_device == recomp::InputDevice::Keyboard) {
            recompui::config::binding_device() = last_device;
        }
        view.active = 0;
        view.shown = 0;
        view.alpha = 1.0f;
        view.confirming_reset = false;
        view.cursor_placed = false;
        view.cursor_alpha = 0.0f;
        end_slider_hold(view);
        view.drag_row = -1;
        view.underline_x = -1.0f;
        view.slot_w = 0.0f;
        view.info_shown.clear();
        view.pills_shown.clear();
        view.page_opacity.clear();
        for (size_t c = 0; c < view.cats.size(); c++) {
            Category& cat = view.cats[c];
            cat.selected = 0;
            cat.slot = 0;
            cat.scroll = cat.scroll_target = 0.0f;
            cat.applied_scroll = -1.0f;
            cat.page->SetProperty("opacity", c == 0 ? "1" : "0");
            cat.page->SetProperty("display", c == 0 ? "block" : "none");
            for (Row& row : cat.rows) {
                for (std::string& s : row.shown) {
                    s.clear();
                }
                for (std::string& s : row.shown_pill) {
                    s.clear();
                }
                for (std::string& s : row.tri_shown) {
                    s.clear();
                }
                row.shown_fill = -1.0f;
                row.shown_state = -1;
            }
            relayout(cat);
        }
        settle_selection(view);
        view.entered = true;
    }

    void leave_view(View& view) {
        if (recompui::config::binding_active()) {
            recomp::cancel_scanning_input();
        }
        view.drag_row = -1;
        tml::save_config();
        view.entered = false;
    }
} // namespace settings_view
