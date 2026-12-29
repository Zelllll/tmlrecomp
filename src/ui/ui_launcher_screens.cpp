#include "ui_launcher_view.h"
#include "game_info.h"

// Front end screen text.

namespace launcher_view {
    std::vector<Selectable> build_sels;

    float ui_scale() {
        Rml::Context* context = layer->document->GetContext();
        return context != nullptr ? context->GetDensityIndependentPixelRatio() : 1.0f;
    }

    std::string hearts_rml(const recompui::FrontendFile& file) {
        int hearts = static_cast<int>(file.health_capacity / 16);
        hearts = std::clamp(hearts, 3, 20);
        // loading a save with under three hearts of health gives it three, whatever the capacity
        int units = std::max(static_cast<int>(file.health), 48);
        // two rows of ten fit the widest eight letter name
        std::string out = hearts > 10 ? "<div class=\"card-hearts double\">" : "<div class=\"card-hearts\">";
        out += "<div class=\"heart-line\">";
        float scale = ui_scale();
        for (int i = 0; i < hearts; i++) {
            if (i == 10) {
                out += "</div><div class=\"heart-line\">";
            }
            int fill = std::clamp(units - i * 16, 0, 16);
            int quarters = (fill + 3) / 4;
            out += "<img src=\"" + recompui::hud_heart(quarters, 30.0f, scale) + "\"/>";
        }
        return out + "</div></div>";
    }

    // opens something pickable: the pointer moves the selection onto it and a click picks it
    std::string sel_open(const char* cls, const std::string& action, bool enabled) {
        int index = static_cast<int>(build_sels.size());
        build_sels.push_back({ action, enabled });
        std::string out = "<div class=\"" + std::string(cls) + " sel" + (enabled ? "" : " disabled") + "\"";
        out += " fe-click=\"" + (enabled ? action : std::string("disabled")) + "\" fe-hover=\"" +
               std::to_string(index) + "\">";
        return out;
    }

    // plate and slot are one image, the text and icons go over it
    static std::string file_image(const char* name, const char* cls) {
        return "<img class=\"" + std::string(cls) + "\" src=\"" +
               recompui::image_src(std::string(game::file_art) + name + ".png") + "\"/>";
    }

    static std::string card_rml(int index, bool summary = false) {
        const auto& file = fe.shown.files[index];
        bool copying = fe.screen == Screen::CopyTo;
        std::string out = summary ? "<div class=\"card\">"
                                  : sel_open("card", "file:" + std::to_string(index), !copying || !file.occupied);
        out += file_image("slot", "surface");
        if (!summary) {
            out += file_image("active", "surface lit");
        }
        out += "<div class=\"card-num\">" + std::to_string(index + 1) + "</div>";
        if (!file.occupied) {
            out += std::string("<div class=\"vacancy\">") + (copying ? "Copy Here" : "New Game") + "</div>";
        } else {
            const char* place = recompui::area_name(file.scene);
            out += "<div class=\"card-main\"><div class=\"card-name\">" + rml_text(file_name(file)) + "</div>";
            if (place) {
                out += "<div class=\"area\">" + rml_text(place) + "</div>";
            }
            out += "</div>" + hearts_rml(file);
            out += "<div class=\"card-stats\">";
            if (file.deaths != 0) {
                out += "<div class=\"deaths\">" + std::to_string(file.deaths) +
                       (file.deaths == 1 ? " death" : " deaths") + "</div>";
            }
            out += "<img src=\"" + recompui::hud_rupee(30.0f, ui_scale()) + "\"/><div>" + std::to_string(file.rupees) +
                   "</div></div>";
        }
        return out + "</div>";
    }

    static std::string file_button(const char* cls, const std::string& action, const std::string& label,
                                   bool enabled = true) {
        bool key = action.starts_with("key:");
        return sel_open(cls, action, enabled) + file_image(key ? "key" : "button", "surface") +
               file_image(key ? "lit" : "pressed", "surface lit") + "<div class=\"label\">" + label + "</div></div>";
    }

    static std::string file_panel(const char* cls, const std::string& heading) {
        std::string out = "<div class=\"file-panel " + std::string(cls) + "\">";
        if (fe.screen != Screen::Files && fe.screen != Screen::CopyTo) {
            out += file_image("board", "board");
        }
        return out + "<div class=\"heading\">" + heading + "</div>";
    }

    // sel starts selected, a disabled one gives way to the first enabled one once built
    void set_screen(Screen screen, int sel) {
        fe.screen = screen;
        fe.sel = sel;
        fe.dirty = true;
    }

    std::string name_rml() {
        std::string out = "<div class=\"name-display\">";
        for (int i = 0; i < name_length; i++) {
            bool next = i == static_cast<int>(fe.name.size());
            std::string c = i < static_cast<int>(fe.name.size()) ? rml_text(std::string(1, fe.name[i])) : "&nbsp;";
            out += std::string("<div class=\"char") + (next ? " next" : "") + "\">" + c + "</div>";
        }
        out += "</div>";
        return out;
    }

    static std::string menu_rml(bool play_first) {
        auto option = [](const char* action, const char* label) {
            return sel_open("title-option", action) + "<div class=\"caption\">" + label + "</div></div>";
        };
        std::string out;
        if (!play_first) {
            out += "<div class=\"rom-help\">Choose an Ocarina of Time ROM to play.<br/>US NTSC 1.0</div>";
        }
        out += "<div class=\"title-row choices\">";
        out += play_first ? option("play", "Play") : option("rom", "Select ROM");
        out += option("settings", "Settings");
        out += option("quit", "Quit");
        return out + "</div>";
    }

    std::string screen_rml() {
        const recompui::FrontendState& state = fe.shown;
        std::string out;
        build_sels.clear();
        switch (fe.screen) {
            case Screen::Title:
                if (!rom_valid) {
                    out += menu_rml(false);
                } else {
                    out += "<div id=\"press\" fe-click=\"title\"><div class=\"title-row\">";
                    out += fe.scene_seen ? "Press Any Button" : "Loading…";
                    out += "</div></div>";
                }
                out += "<div class=\"version\">v" + version_string + "</div>";
                break;
            case Screen::Menu:
                out += menu_rml(true);
                out += "<div class=\"version\">v" + version_string + "</div>";
                break;
            case Screen::Files:
            case Screen::CopyTo: {
                bool copying = fe.screen == Screen::CopyTo;
                out += file_panel("files",
                                  copying ? "Copy File " + std::to_string(fe.file + 1) + " to…" : "Select a File");
                if (!state.ready) {
                    out += "<div class=\"sub\">Loading files...</div>";
                } else {
                    for (int i = 0; i < 3; i++) {
                        out += card_rml(i);
                    }
                }
                out += "</div>";
                break;
            }
            case Screen::FileMenu:
            case Screen::EraseConfirm: {
                bool erase = fe.screen == Screen::EraseConfirm;
                std::string number = std::to_string(fe.file + 1);
                out += file_panel("detail", erase ? "Erase File " + number + "?" : "File " + number);
                out += card_rml(fe.file, true);
                if (erase) {
                    out += "<div class=\"sub\">This can't be undone.</div><div class=\"actions\">";
                    out += file_button("command", "back", "Keep It");
                    out += file_button("command danger", "erase_yes", "Erase");
                } else {
                    bool can_copy = std::any_of(std::begin(state.files), std::end(state.files),
                                                [](const auto& file) { return !file.occupied; });
                    out += "<div class=\"actions\">";
                    out += file_button("command", "load", "Play");
                    out += file_button("command", "copy", "Copy", can_copy);
                    out += file_button("command", "erase", "Erase");
                    out += file_button("command", "back", "Back");
                }
                out += "</div></div>";
                break;
            }
            case Screen::Name: {
                out += file_panel("naming", "Enter Your Name") + name_rml();
                out += "<div class=\"keys\">";
                std::string letters = fe.shift || fe.caps ? "ABCDEFGHIJKLMNOPQRSTUVWXYZ" : "abcdefghijklmnopqrstuvwxyz";
                std::string rows[] = { letters.substr(0, 9), letters.substr(9, 9), letters.substr(18, 8) + "-",
                                       "0123456789." };
                for (const std::string& row : rows) {
                    out += "<div class=\"key-row\">";
                    for (char c : row) {
                        std::string label(1, c);
                        out += file_button("key", "key:" + label, label);
                    }
                    out += "</div>";
                }
                out += "<div class=\"key-row\">";
                out += file_button(fe.shift ? "key wide latched" : "key wide", "shift", "Shift");
                out += file_button(fe.caps ? "key wide latched" : "key wide", "caps", "Caps");
                out += file_button("key wide", "space", "Space");
                out += file_button("key wide", "delete", "Delete");
                out += file_button("key wide accent", "done", "Done");
                out += "</div></div></div>";
                break;
            }
        }
        return out;
    }

    void start_name_entry(int file) {
        fe.file = file;
        fe.name.clear();
        // a name starts with a capital
        fe.shift = true;
        fe.caps = false;
        set_screen(Screen::Name);
    }

    void send_new_file() {
        uint8_t name[8];
        for (int i = 0; i < name_length; i++) {
            name[i] = i < static_cast<int>(fe.name.size()) ? encode_char(fe.name[i]) : encode_char(' ');
        }
        recompui::frontend_request(recompui::FrontendRequest::New, fe.file, 0, name);
    }
} // namespace launcher_view
