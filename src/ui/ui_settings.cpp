#include "ui_settings_view.h"
#include "game_info.h"

// Settings screen: rows of options in categories with one gold highlight that glides between them, drawn at a fixed
// size so it fits both the pause menu page and the overlay. Everything is clickable, and the mouse moves the same
// single selection the keyboard and controller use.

using namespace settings_view;

void recompui::settings_build(Rml::Element* parent, float width_dp, float height_dp) {
    View& view = add_view();
    build_view(view, parent, width_dp, height_dp);
    // releasing a button anywhere ends a slider drag
    parent->GetOwnerDocument()->AddEventListener("mouseup", &listener);
    if (building_overlay) {
        overlay_view = &view;
    } else {
        hosted = &view;
    }
}

void recompui::settings_enter() {
    if (hosted != nullptr) {
        enter_view(*hosted);
    }
}

void recompui::settings_leave() {
    if (hosted != nullptr) {
        leave_view(*hosted);
    }
}

void recompui::settings_update(float dt_seconds, float alpha) {
    if (hosted != nullptr) {
        update_view(*hosted, dt_seconds, alpha);
    }
}

bool recompui::settings_handle(SettingsAction action) {
    return hosted != nullptr && handle(*hosted, action);
}

bool recompui::settings_recording_input() {
    return recompui::config::binding_active();
}

namespace {
    using recomp::GameInput;
    using recomp::InputField;
    using recompui::MenuBindingType;
    using recompui::MenuKey;
    using recompui::MenuStyle;

    InputField pad_button(int32_t button) {
        return { static_cast<uint32_t>(MenuBindingType::ControllerDigital), button };
    }

    InputField keyboard_key(int32_t scancode) {
        return { static_cast<uint32_t>(MenuBindingType::Keyboard), scancode };
    }

    bool on_pad() {
        return recomp::get_last_input_device() == recomp::InputDevice::Controller;
    }

    // what the player has these on, on the last used device, then the button a menu uses for it anyway
    std::vector<InputField> prompt_fields(std::initializer_list<GameInput> inputs, InputField pad, InputField key) {
        std::vector<InputField> fields;
        for (GameInput input : inputs) {
            for (size_t i = 0; i < recomp::bindings_per_input; i++) {
                fields.push_back(recomp::get_input_binding(input, i, recomp::get_last_input_device()));
            }
        }
        fields.push_back(on_pad() ? pad : key);
        return fields;
    }

    // glyph of the first one that does this in the menu
    std::string first_glyph(const std::vector<InputField>& fields, MenuKey wanted, bool pause_menu) {
        MenuStyle style = pause_menu ? MenuStyle::PauseSettings : MenuStyle::Settings;
        for (const InputField& field : fields) {
            std::optional<MenuKey> key =
                menu_key_of(static_cast<MenuBindingType>(field.input_type), field.input_id, style);
            // C down resets in the pause menu too
            if (key == wanted || (wanted == MenuKey::Reset && key == MenuKey::CDown)) {
                return field.to_string();
            }
        }
        return "";
    }
} // namespace

std::string recompui::settings_glyph(SettingsAction action, bool pause_menu) {
    std::vector<InputField> fields;
    MenuKey wanted;
    if (action == SettingsAction::Accept) {
        wanted = MenuKey::Accept;
        fields = prompt_fields({ GameInput::A, GameInput::ACCEPT_MENU }, pad_button(SDL_CONTROLLER_BUTTON_A),
                               keyboard_key(SDL_SCANCODE_RETURN));
    } else if (action == SettingsAction::Back) {
        wanted = MenuKey::Back;
        fields = prompt_fields({ GameInput::B, GameInput::C_RIGHT }, pad_button(SDL_CONTROLLER_BUTTON_B),
                               keyboard_key(SDL_SCANCODE_ESCAPE));
    } else {
        wanted = MenuKey::Reset;
        fields = prompt_fields({ GameInput::C_DOWN, GameInput::APPLY_MENU }, pad_button(SDL_CONTROLLER_BUTTON_Y),
                               keyboard_key(SDL_SCANCODE_F));
    }
    std::string glyph = first_glyph(fields, wanted, pause_menu);
    return glyph.empty() ? fields.back().to_string() : glyph;
}

namespace {
    constexpr float menu_w_dp = 1180.0f;
    constexpr float window_w_dp = 1000.0f;
    constexpr float window_h_dp = 420.0f;

    recompui::Layer* overlay_layer = nullptr;

    struct Overlay {
        Rml::ElementDocument* doc = nullptr;
        Rml::Element* menu = nullptr;
        Rml::Element* dim = nullptr;
        Rml::Element* window = nullptr;
        Rml::Element* close = nullptr;
        // open while wanted, fades out before the layer hides
        bool wanted = false;
        float open = 0.0f;
        clock::time_point last{};

        // held directions, for repeat
        recompui::SettingsAction held = recompui::SettingsAction::Up;
        bool holding = false;
        clock::time_point next_repeat{};
        bool stick_x = false;
        bool stick_y = false;
    } ov;

    void press(recompui::SettingsAction action, bool hold) {
        View* view = overlay_view;
        if (view == nullptr) {
            return;
        }
        using A = recompui::SettingsAction;
        bool directional = action == A::Up || action == A::Down || action == A::Left || action == A::Right;
        if (hold && directional) {
            ov.held = action;
            ov.holding = true;
            ov.next_repeat = clock::now() + std::chrono::milliseconds(350);
            end_slider_hold(*view);
        }
        if (!handle(*view, action) && action == A::Back) {
            recompui::close_settings();
        }
    }

    void release_held() {
        ov.holding = false;
        if (overlay_view != nullptr) {
            end_slider_hold(*overlay_view);
        }
    }
} // namespace

void recompui::init_settings() {
    overlay_layer = load_layer(tml::get_asset_path("settings.rml"), true, true);
    ov.doc = overlay_layer->document;
    ov.menu = ov.doc->GetElementById("menu");
    ov.dim = ov.doc->GetElementById("dim");
    ov.window = ov.doc->GetElementById("window");
    ov.doc->GetElementById("board-bg")->SetAttribute("src", image_src(game::settings_board));
    build_rune_rows(ov.doc, ov.doc->GetElementById("runes"));
    building_overlay = true;
    settings_build(ov.window, window_w_dp, window_h_dp);
    building_overlay = false;
    // mouse exits: the corner button, or a click on the dimmed scene outside the slab
    ov.close = ov.doc->GetElementById("close");
    tag(ov.close, *overlay_view, "close");
    ov.close->AddEventListener("click", &listener);
    tag(ov.dim, *overlay_view, "dim");
    ov.dim->AddEventListener("click", &listener);
}

bool recompui::settings_open() {
    return ov.wanted;
}

void recompui::open_settings() {
    if (overlay_layer == nullptr || settings_open()) {
        return;
    }
    enter_view(*overlay_view);
    ov.wanted = true;
    if (!is_layer_shown(overlay_layer)) {
        ov.open = 0.0f;
        ov.last = {};
        show_layer(overlay_layer);
    }
}

void recompui::close_settings() {
    if (!settings_open()) {
        return;
    }
    release_held();
    leave_view(*overlay_view);
    ov.wanted = false;
}

void recompui::update_settings_overlay() {
    if (overlay_layer == nullptr) {
        return;
    }
    if (!is_layer_shown(overlay_layer)) {
        return;
    }
    auto now = clock::now();
    float dt =
        ov.last == clock::time_point{} ? 0.0f : std::min(std::chrono::duration<float>(now - ov.last).count(), 0.1f);
    ov.last = now;

    // a held direction repeats, and may close the screen
    if (ov.wanted && ov.holding) {
        Category& held_cat = cur(*overlay_view);
        Row& held_row = held_cat.rows[held_cat.selected];
        auto interval = held_row.kind == Kind::Slider ? std::chrono::milliseconds(35) : std::chrono::milliseconds(80);
        if (now >= ov.next_repeat) {
            press(ov.held, false);
            ov.next_repeat += interval;
        }
        if (!settings_open()) {
            return;
        }
    }

    Rml::Context* ctx = ov.doc->GetContext();
    float dp = ctx->GetDensityIndependentPixelRatio();
    Rml::Vector2i screen = ctx->GetDimensions();
    float fit = std::clamp(screen.x / dp / (menu_w_dp + 48.0f), 0.4f, 1.0f);
    if (!ov.wanted) {
        ov.open = std::max(0.0f, ov.open - dt / menu_motion::close_time);
        if (ov.open <= 0.0f) {
            hide_layer(overlay_layer);
            if (!ultramodern::is_game_started() && !is_layer_shown(launcher_layer())) {
                show_layer(launcher_layer());
            }
            return;
        }
    } else {
        ov.open = std::min(1.0f, ov.open + dt / menu_motion::open_time);
    }
    float eased = easing::cubic_out(ov.open);
    ov.menu->SetProperty("transform", "scale(" + std::to_string(fit) + ")");
    ov.menu->SetProperty("opacity", std::to_string(eased));
    ov.dim->SetProperty("opacity", std::to_string(eased));
    ov.close->SetProperty("display", recompui::get_cont_active() ? "none" : "block");

    // drawn while closing too, so the rows fade out with the menu
    update_view(*overlay_view, dt, eased);
}

std::optional<recompui::SettingsAction> recompui::settings_action(MenuKey key) {
    using A = SettingsAction;
    switch (key) {
        case MenuKey::Up: return A::Up;
        case MenuKey::Down: return A::Down;
        case MenuKey::Left: return A::Left;
        case MenuKey::Right: return A::Right;
        case MenuKey::Accept: return A::Accept;
        case MenuKey::Back: return A::Back;
        case MenuKey::PrevTab: return A::PrevTab;
        case MenuKey::NextTab: return A::NextTab;
        case MenuKey::Reset:
        case MenuKey::CDown: return A::Reset;
        default: return std::nullopt;
    }
}

bool recompui::settings_overlay_event(const SDL_Event& event) {
    if (!settings_open() || overlay_view == nullptr) {
        return false;
    }
    using A = recompui::SettingsAction;

    // a direction held on a pad or stick stops when it returns to rest
    if (std::optional<MenuRelease> release = menu_release(event)) {
        // the other axis returning to rest doesn't matter, it's near zero the whole time a direction is held
        bool horizontal = ov.held == A::Left || ov.held == A::Right;
        if (horizontal ? release->horizontal : release->vertical) {
            release_held();
        }
    }
    std::optional<MenuPress> press_event = menu_press(event, MenuStyle::Settings);
    if (!press_event) {
        return false;
    }

    // Start leaves the overlay, in the pause menu it closes the whole menu first
    std::optional<A> mapped = press_event->key == MenuKey::Start ? A::Back : settings_action(press_event->key);
    if (!mapped) {
        return false;
    }
    A action = *mapped;

    if (press_event->held) {
        // pad repeats come from here
        press(action, true);
    } else {
        // the OS repeats held keys, so those aren't tracked as held here
        if (!press_event->repeat) {
            end_slider_hold(*overlay_view);
        }
        press(action, false);
    }
    return true;
}
