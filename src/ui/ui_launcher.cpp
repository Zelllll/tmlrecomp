#include "game_info.h"
#include "ui_launcher_view.h"

// Front end: title screen and file select. Drawn over the game's title scene, which runs behind it
// (patches/frontend.c), and asks the game to load, create, copy and erase files.

std::string version_string;

std::atomic<bool> rom_valid{ false };
static std::atomic<bool> name_typing{ false };

extern std::vector<recomp::GameEntry> supported_games;

using namespace launcher_view;

namespace launcher_view {
    FrontEnd fe;
    recompui::Layer* layer = nullptr;
    std::thread art_thread;
    std::atomic<bool> art_cancel{ false };
    std::thread rom_thread;
    std::atomic<bool> rom_busy{ false };
    RomResult rom_result;

    Rml::Element* add_image(Rml::Element* parent, const std::string& src, const char* classes) {
        Rml::ElementPtr element = parent->GetOwnerDocument()->CreateElement("img");
        Rml::Element* raw = parent->AppendChild(std::move(element));
        raw->SetAttribute("src", src);
        if (classes != nullptr) {
            raw->SetClassNames(classes);
        }
        return raw;
    }

    // context is open. A new screen fades in after the logo starts moving
    void animate_reveal(std::chrono::steady_clock::time_point now) {
        float t = std::chrono::duration<float>(now - fe.reveal_start).count() - fe.reveal_delay;
        if (t >= reveal_time) {
            fe.content->RemoveProperty("opacity");
            fe.reveal_active = false;
            return;
        }
        fe.content->SetProperty("opacity", std::to_string(easing::cubic_out(t / reveal_time)));
    }
} // namespace launcher_view

recompui::Layer* recompui::launcher_layer() {
    return layer;
}

bool recompui::frontend_shown() {
    return layer != nullptr && is_layer_shown(layer);
}

bool recompui::frontend_typing() {
    return name_typing.load();
}

namespace {
    std::optional<Move> move_for(recompui::MenuKey key) {
        using recompui::MenuKey;
        switch (key) {
            case MenuKey::Up: return Move::Up;
            case MenuKey::Down: return Move::Down;
            case MenuKey::Left: return Move::Left;
            case MenuKey::Right: return Move::Right;
            default: return std::nullopt;
        }
    }
} // namespace

// Keyboard and controller on the front end, same controls as the other menus (ui_menu_input.h). The mouse goes
// through the document, see the fe events.
bool recompui::frontend_event(const SDL_Event& event) {
    // settings and dialogs in front take the controls
    if (!frontend_shown() || settings_open() || dialog_open()) {
        return false;
    }
    bool typing = fe.screen == Screen::Name;
    if (std::optional<MenuRelease> release = menu_release(event)) {
        fe.repeater.release(release->horizontal, release->vertical);
    }
    if (event.type == SDL_TEXTINPUT) {
        if (!typing) {
            return false;
        }
        for (const char* c = event.text.text; *c != '\0'; c++) {
            if (std::isalnum(static_cast<unsigned char>(*c)) || *c == '-' || *c == '.') {
                fe.actions.push_back(std::string(":key:") + *c);
            } else if (*c == ' ') {
                fe.actions.push_back(":space");
            }
        }
        return true;
    }

    bool key_down = event.type == SDL_KEYDOWN;
    bool button_down = event.type == SDL_CONTROLLERBUTTONDOWN;
    if (key_down && event.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
        fe.actions.push_back(":escape");
        return true;
    }
    // any button on the title screen
    if (fe.screen == Screen::Title && rom_valid && ((key_down && !event.key.repeat) || button_down)) {
        fe.actions.push_back(":title");
        return true;
    }
    if (typing && key_down) {
        if (event.key.keysym.scancode == SDL_SCANCODE_BACKSPACE) {
            fe.actions.push_back(":delete");
            return true;
        }
        // printable keys come in as text
        SDL_Keycode sym = event.key.keysym.sym;
        if (sym >= SDLK_SPACE && sym < SDLK_DELETE) {
            return true;
        }
    }
    // Start is also on Apply, which plain menus check first, but here it confirms
    if (button_down && event.cbutton.button == SDL_CONTROLLER_BUTTON_START) {
        fe.actions.push_back(typing ? ":done" : ":accept");
        return true;
    }

    std::optional<MenuPress> press = menu_press(event, MenuStyle::Plain);
    if (!press) {
        return false;
    }
    if (std::optional<Move> move = move_for(press->key)) {
        fe.moves.push_back(*move);
        if (press->held) {
            fe.repeater.hold(press->key, std::chrono::steady_clock::now());
        }
        return true;
    }
    if (press->key == MenuKey::Accept) {
        fe.actions.push_back(":accept");
        return true;
    }
    if (press->key == MenuKey::Back) {
        fe.actions.push_back(typing ? ":delete" : ":escape");
        return true;
    }
    return false;
}

void recompui::update_frontend() {
    if (layer == nullptr) {
        return;
    }
    if (std::optional<MenuKey> held = fe.repeater.poll(std::chrono::steady_clock::now())) {
        if (std::optional<Move> move = move_for(*held)) {
            fe.moves.push_back(*move);
        }
    }
    // the game boots right away behind the title screen so its file select is ready when needed
    if (rom_valid && !fe.started && !ultramodern::is_game_started()) {
        fe.started = true;
        recomp::start_game(supported_games[0].game_id);
    }

    {
        std::lock_guard lock{ rom_result.mutex };
        if (rom_result.ready) {
            rom_result.ready = false;
            if (rom_result.valid) {
                rom_valid = true;
                set_screen(Screen::Title);
                fe.cover_lifted = false;
                fe.cover_start = -1.0f;
                fe.shown_time = {};
                fe.actions.clear();
                fe.moves.clear();
            } else {
                recompui::message_box(rom_result.message.c_str());
            }
        }
    }
    bool game_started = ultramodern::is_game_started();
    bool config_open = recompui::settings_open();
    FrontendState state = get_frontend_state();
    // the file select going idle while loading a file means gameplay has started, a frame hitch alone doesn't count
    bool fresh = frontend_fresh();
    if (!fresh && state.loading) {
        fe.in_game = true;
    } else if (!fresh && recompui::hud_active()) {
        // however the file select was left, the game drawing its interface means the launcher is done
        fe.in_game = true;
    } else if (fresh && !state.loading) {
        fe.in_game = false;
    }
    // settings overlay goes over the title, which stays up behind it
    bool want_shown = !fe.in_game;
    bool shown = is_layer_shown(layer);

    if (want_shown && !shown && !is_capturing_input()) {
        show_layer(layer);
        shown = true;
        // comes back where it was left, selection included
        fe.cursor_snap = true;
        // back after a game
        if (game_started && fe.screen == Screen::Title) {
            fe.dirty = true;
        }
    } else if (!want_shown && shown) {
        hide_layer(layer);
        shown = false;
        if (fe.in_game) {
            // next time it's up is after quitting the game, on the file select
            fe.screen = Screen::Files;
            fe.dirty = true;
        }
    }

    // UI actions run next frame so the elements the event came from still exist
    if (state.loading || std::chrono::steady_clock::now() - fe.load_sent > std::chrono::seconds(3)) {
        fe.load_sent = {};
    }
    bool load_waiting = fe.load_sent != std::chrono::steady_clock::time_point{};
    if (config_open || recompui::dialog_open() || state.loading || fe.shown.loading || load_waiting ||
        fe.cover_opacity > 0.5f || fe.screen != fe.built_screen || fe.reveal_active) {
        // input for the overlay in front, during a file load, while the screen is still black, or while the next
        // screen comes in, so mashing a button doesn't run through all of them
        fe.actions.clear();
        fe.moves.clear();
    }
    Screen before = fe.screen;
    while (!fe.actions.empty() && fe.screen == before) {
        std::string action = fe.actions.front();
        fe.actions.pop_front();
        do_action(action);
    }
    fe.actions.clear();
    name_typing = shown && fe.screen == Screen::Name;
    if (!fe.has_shown || state_changed(fe.shown, state)) {
        // keep the viewed file in sync with the game
        fe.shown = state;
        fe.has_shown = true;
        fe.dirty = true;
    }
    if (state.loading && !fe.was_loading) {
        fe.dirty = true;
    }
    fe.was_loading = state.loading;

    if (shown) {
        auto now = std::chrono::steady_clock::now();
        if (fe.shown_time == std::chrono::steady_clock::time_point{}) {
            fe.shown_time = now;
        }
        float seconds = std::chrono::duration<float>(now - fe.shown_time).count();
        float dt = fe.cursor_time == std::chrono::steady_clock::time_point{}
                       ? 0.0f
                       : std::min(0.05f, std::chrono::duration<float>(now - fe.cursor_time).count());
        fe.cursor_time = now;

        // black until the title scene is ready, a ROM picked at the launcher takes a moment to start
        if (!fe.scene_seen && rom_valid && fresh && state.ready) {
            fe.scene_seen = true;
            fe.dirty = true; // Replace the loading message once the title can accept input.
        }
        float bg_target = fe.scene_seen ? 0.0f : 1.0f;
        // start in the right state, fading in from nothing showed what was behind it
        float bg_alpha = fe.bg_alpha < 0.0f ? bg_target : fe.bg_alpha;
        easing::approach(bg_alpha, bg_target, background_tau, dt);
        if (std::abs(bg_alpha - bg_target) < 0.004f) {
            bg_alpha = bg_target;
        }
        if (fe.bg_alpha != bg_alpha) {
            fe.bg_alpha = bg_alpha;
            fe.bg->SetProperty("opacity", std::to_string(bg_alpha));
        }
        if (!fe.cover_lifted) {
            bool ready = fe.fx_built && (fe.scene_seen || !rom_valid);
            if (fe.cover_start < 0.0f && (ready || seconds > cover_wait_max)) {
                fe.cover_start = seconds;
            }
            float lift = fe.cover_start < 0.0f ? 0.0f : std::min(1.0f, (seconds - fe.cover_start) / cover_lift_time);
            if (lift >= 1.0f || fe.shown.loading) {
                // handed to the stylesheet, which lowers it while a file loads
                fe.cover->RemoveProperty("opacity");
                fe.cover->RemoveProperty("transition");
                fe.cover_lifted = true;
                fe.cover_opacity = 0.0f;
            } else {
                fe.cover_opacity = 1.0f - easing::smoothstep(lift);
                fe.cover->SetProperty("transition", "none");
                fe.cover->SetProperty("opacity", std::to_string(fe.cover_opacity));
            }
        }
        fe.body->SetClass("leaving", fe.shown.loading);
        if (fe.fx_ready) {
            if (!fe.fx_built) {
                build_fx();
            }
            animate_fx(seconds);
        }
        if (fe.reveal_active) {
            animate_reveal(now);
        }
        fe.body->SetClass("behind", config_open);
        if (!config_open) {
            update_selection(dt);
        }
    } else {
        fe.cursor_time = {};
        fe.moves.clear();
        fe.shown_time = {};
        fe.bg_alpha = -1.0f;
        fe.cover_lifted = false;
        fe.cover_start = -1.0f;
        fe.cover_opacity = 1.0f;
        if (fe.fx_built) {
            reset_fx();
        }
    }

    if (!shown || !fe.dirty) {
        return;
    }
    fe.dirty = false;

    // while a file loads the screen holds as the cover comes down
    if (fe.shown.loading) {
        fe.sels.clear();
        return;
    }
    std::string markup = screen_rml();
    fe.sels = build_sels;
    bool same_screen = !fe.markup.empty() && fe.screen == fe.built_screen;
    if (markup == fe.markup && same_screen) {
        return;
    }
    bool small = fe.screen != Screen::Title && fe.screen != Screen::Menu;
    if (!same_screen) {
        fe.reveal_active = true;
        fe.reveal_start = std::chrono::steady_clock::now();
        fe.reveal_delay = small != fe.body->IsClassSet("small") ? reveal_after_logo : 0.0f;
        fe.content->SetProperty("opacity", "0");
        fe.cursor_snap = true;
    }
    fe.built_screen = fe.screen;
    fe.markup = markup;
    fe.screen_el->SetInnerRML(markup);
    // keep the selection on the same spot when rebuilt for typing
    fe.sel_els.clear();
    Rml::ElementList picks;
    fe.screen_el->GetElementsByClassName(picks, "sel");
    fe.sel_els.assign(picks.begin(), picks.end());
    fix_selection();
    fe.layout_dirty = true;
    fe.body->SetClass("small", small);
    fe.body->SetClass("waiting", fe.screen == Screen::Title && rom_valid);
}

namespace {
    struct {
        std::mutex mutex;
        recompui::FrontendState state;
        std::chrono::steady_clock::time_point time{};
        uint32_t seq = 0;
        uint32_t request[6] = {};
    } incoming;
} // namespace

void recompui::set_frontend_state(FrontendState&& state) {
    std::lock_guard lock{ incoming.mutex };
    incoming.state = std::move(state);
    incoming.time = std::chrono::steady_clock::now();
}

recompui::FrontendState recompui::get_frontend_state() {
    std::lock_guard lock{ incoming.mutex };
    return incoming.state;
}

bool recompui::frontend_fresh() {
    std::lock_guard lock{ incoming.mutex };
    return incoming.time != std::chrono::steady_clock::time_point{} &&
           std::chrono::steady_clock::now() - incoming.time < std::chrono::milliseconds(250);
}

void recompui::frontend_request(FrontendRequest kind, uint32_t a, uint32_t b, const uint8_t* name) {
    std::lock_guard lock{ incoming.mutex };
    incoming.request[1] = static_cast<uint32_t>(kind);
    incoming.request[2] = a;
    incoming.request[3] = b;
    incoming.request[4] = 0;
    incoming.request[5] = 0;
    if (name != nullptr) {
        for (int i = 0; i < 4; i++) {
            incoming.request[4] |= static_cast<uint32_t>(name[i]) << (24 - i * 8);
            incoming.request[5] |= static_cast<uint32_t>(name[i + 4]) << (24 - i * 8);
        }
    }
    incoming.request[0] = ++incoming.seq;
}

void recompui::frontend_pending(uint32_t* words) {
    std::lock_guard lock{ incoming.mutex };
    for (int i = 0; i < 6; i++) {
        words[i] = incoming.request[i];
    }
}

namespace {
    // event element or nearest ancestor with that attribute
    Rml::Element* with_attribute(Rml::Element* element, const char* name) {
        while (element != nullptr && !element->HasAttribute(name)) {
            element = element->GetParentNode();
        }
        return element;
    }

    // Mouse on the front end: click picks, hover selects, wheel moves the selection, right button goes back
    class FrontendListener : public Rml::EventListener {
        void ProcessEvent(Rml::Event& event) override {
            using clock = std::chrono::steady_clock;
            auto now = clock::now();
            Rml::Element* target = event.GetTargetElement();
            switch (event.GetId()) {
                case Rml::EventId::Click:
                    if (Rml::Element* el = with_attribute(target, "fe-click")) {
                        // a double click shouldn't also pick what the first click brought up under the pointer
                        static clock::time_point last_pick{};
                        static clock::time_point last_type{};
                        static std::string last_typed;
                        std::string action = el->GetAttribute<Rml::String>("fe-click", "");
                        bool typed =
                            action.rfind("key:", 0) == 0 || action == "space" || action == "delete" || action == "case";
                        if (typed) {
                            if (action == last_typed && now - last_type < std::chrono::milliseconds(120)) {
                                return;
                            }
                            last_typed = action;
                            last_type = now;
                        } else {
                            if (now - last_pick < std::chrono::milliseconds(200)) {
                                return;
                            }
                            last_pick = now;
                        }
                        fe.actions.push_back(":" + action);
                    }
                    break;
                case Rml::EventId::Mousemove:
                    if (Rml::Element* el = with_attribute(target, "fe-hover")) {
                        fe.actions.push_back(":hover:" + el->GetAttribute<Rml::String>("fe-hover", ""));
                    }
                    break;
                case Rml::EventId::Mousescroll: {
                    // one step per notch, trackpad scroll streams get thinned out
                    static clock::time_point last_scroll{};
                    float delta = event.GetParameter<float>("wheel_delta_y", 0.0f);
                    bool steers = fe.screen != Screen::Name && !(fe.screen == Screen::Title && rom_valid);
                    if (delta != 0.0f && steers && now - last_scroll >= std::chrono::milliseconds(70)) {
                        last_scroll = now;
                        fe.moves.push_back(delta > 0.0f ? Move::Down : Move::Up);
                    }
                    break;
                }
                case Rml::EventId::Mousedown: {
                    if (event.GetParameter<int>("button", 0) == 1 && fe.screen != Screen::Title) {
                        fe.actions.push_back(":escape");
                    }
                    break;
                }
                default: break;
            }
        }
    } frontend_listener;
} // namespace

void recompui::init_frontend() {
    rom_valid = recomp::is_rom_valid(supported_games[0].game_id);
    version_string = recomp::get_project_version().to_string();
    layer = recompui::load_layer(tml::get_asset_path("launcher.rml"), true, true);
    load_logo_art();
    Rml::ElementDocument* doc = layer->document;
    fe.bg = doc->GetElementById("bg");
    fe.cover = doc->GetElementById("cover");
    fe.content = doc->GetElementById("content");
    fe.screen_el = doc->GetElementById("screen");
    fe.cursor = doc->GetElementById("cursor");
    for (Rml::Element*& corner : fe.corners) {
        corner = add_image(fe.cursor, image_src(std::string(game::file_art) + "focus.png"), nullptr);
    }
    fe.doc = doc;
    fe.body = doc;
    for (const char* type : { "click", "mousemove", "mousescroll", "mousedown" }) {
        doc->AddEventListener(type, &frontend_listener);
    }
}

void recompui::shutdown_frontend() {
    art_cancel = true;
    if (art_thread.joinable()) {
        art_thread.join();
    }
    if (rom_thread.joinable()) {
        rom_thread.join();
    }
}
