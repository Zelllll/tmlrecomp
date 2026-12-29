#include <cstdint>

#include "ui_pause_view.h"
#include "ui_assets.h"
#include "ui_runes.h"

// Pause menu. The game isn't actually paused, it just stops updating while this is open (src/game/ui_bridge.cpp),
// and the menu handles input itself (ui_pause_model.cpp). Three pages: items and collection, map, settings. It reads
// a copy of the save data and sends commands back to change it, see recomp_pause.h.
//
// This file handles opening and closing, data in and out, and the mouse. Drawing is in the ui_pause_*.cpp files,
// which share ui_pause_view.h.

using namespace pause_view;

namespace {

    // latest data from the game, and its textures
    struct {
        std::mutex mutex;
        recompui::PauseSnapshot snapshot;
        bool snapshot_new = false;
        // index from the first
        uint64_t snapshot_seq = 0;
        std::vector<recompui::PauseIcon> icons;
        recompui::PauseIcon world_map;
        bool icons_new = false;
    } incoming;

    // commands for the game, taken on its next tick
    struct {
        std::mutex mutex;
        std::deque<recompui::PauseCommand> queue;
    } commands;

    // The menu is open from the game's request until it's closed and all its commands were taken. The game doesn't
    // update meanwhile. Also touched from the game thread.
    std::atomic<bool> menu_active{ false };
    // close time, so the Start that closed it doesn't reopen it
    std::atomic<int64_t> closed_ms{ 0 };
    constexpr int64_t reopen_delay_ms = 250;

    // model and its copy of the game data
    recompui::pause::Model model;
    recompui::PauseSnapshot snapshot;
    // Which game snapshot that is, and the latest one when the menu was requested. The menu waits for that one, since
    // the copy from the last close is stale.
    uint64_t taken_seq = 0;
    std::atomic<uint64_t> requested_seq{ 0 };
    // opened since the request
    bool opened = false;
    // open time on SDL's clock, so the opening Start isn't read as a close
    uint32_t opened_ticks = 0;
    clock::time_point last_update{};
    // UI is built, the game can request the menu
    std::atomic<bool> menu_ready{ false };
    // after Save to Title the screen stays black until the launcher is up over the title scene
    bool quit_hold = false;

    int64_t now_ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    recompui::Layer* layer = nullptr;
    // the dim is its own layer under the HUD, which stays bright like in the game
    recompui::Layer* dim_layer = nullptr;
    float dim_shown = -1.0f;

    bool is_within(Rml::Element* element, Rml::Element* ancestor) {
        for (; element != nullptr; element = element->GetParentNode()) {
            if (element == ancestor) {
                return true;
            }
        }
        return false;
    }

    // Mouse handling. It only reacts to movement and clicks, so an idle mouse never steals the selection from the
    // controller.
    class PauseListener : public Rml::EventListener {
    public:
        void ProcessEvent(Rml::Event& event) override {
            if (ui.fade_value < 0.4f) {
                return;
            }
            const Rml::String& type = event.GetType();
            bool click = type == "click";
            Rml::Element* element = event.GetCurrentElement();
            Rml::String act = element->GetAttribute<Rml::String>("pact", "");
            int arg = element->GetAttribute<int>("parg", 0);
            bool asking = model.quit_state == pause::QuitAsking;

            // the document itself, a click nothing else handled
            if (act.empty()) {
                if (!click) {
                    return;
                }
                Rml::Element* target = event.GetTargetElement();
                if (asking) {
                    if (!is_within(target, ui.save_box)) {
                        model.cancel_quit();
                    }
                } else if (model.picker && !is_within(target, ui.picker)) {
                    model.close_picker();
                }
                return;
            }
            event.StopPropagation();

            if (asking && act != "choice") {
                if (click) {
                    model.cancel_quit();
                }
                return;
            }
            if (model.quit_state == pause::QuitSaved || model.quit_state == pause::QuitFading || model.equipping) {
                return;
            }

            if (act == "tab") {
                if (click) {
                    model.go_to_screen(arg);
                }
            } else if (act == "close") {
                if (click) {
                    model.close();
                }
            } else if (act == "cell") {
                int index = element->GetAttribute<int>("pui", 0);
                bool item = element->GetAttribute<int>("pitem", 0) != 0;
                bool filled = !item || !ui.cells[index].icon_src.empty();
                if (!click) {
                    if (!model.picker && filled) {
                        model.select_cell(arg, snapshot);
                    }
                } else if (item && filled && !(model.picker && model.picker_cell == arg)) {
                    model.open_picker(arg, snapshot);
                } else if (model.picker && model.picker_cell == arg) {
                    model.close_picker();
                } else {
                    model.close_picker();
                    if (filled) {
                        model.select_cell(arg, snapshot);
                    }
                }
            } else if (act == "marker") {
                model.select_map_point(arg, snapshot);
            } else if (act == "floor") {
                model.select_floor(arg, snapshot);
            } else if (act == "choice") {
                if (asking) {
                    if (click) {
                        model.accept(arg);
                    } else {
                        model.choose(arg);
                    }
                }
            } else if (act == "pick") {
                if (click) {
                    model.equip_from_picker(arg);
                }
            } else if (act == "plate") {
                if (click) {
                    model.switch_map(snapshot);
                }
            }
        }
    };

    PauseListener pause_listener;

    void listen(Rml::Element* element, const char* act, int arg, bool hover) {
        element->SetAttribute("pact", Rml::String(act));
        element->SetAttribute("parg", arg);
        element->AddEventListener("click", &pause_listener);
        if (hover) {
            element->AddEventListener("mousemove", &pause_listener);
        }
    }
} // namespace

bool recompui::pause_menu_visible() {
    return layer != nullptr && is_layer_shown(layer);
}

void recompui::init_pause() {
    icons.hd_song_note = asset_exists("ui_textures/song_note.png");
    if (icons.hd_song_note) {
        queue_asset_image("?/pause/song_note", "ui_textures/song_note.png");
    }

    // keyboard and controller belong to the menu while it's open, see update_pause
    layer = load_layer(tml::get_asset_path("pause.rml"), false, true);
    Rml::ElementDocument* doc = layer->document;
    ui.menu = doc->GetElementById("menu");
    ui.tab_inventory = doc->GetElementById("tab-inventory");
    ui.tab_map = doc->GetElementById("tab-map");
    ui.tab_settings = doc->GetElementById("tab-settings");
    ui.settings = doc->GetElementById("settings-screen");
    ui.plate = doc->GetElementById("plate");
    ui.inventory = doc->GetElementById("inventory-screen");
    ui.map = doc->GetElementById("map-screen");
    ui.window = doc->GetElementById("window");
    ui.cursor = doc->GetElementById("cursor");
    ui.cursor->SetAttribute("src", image_src("pause/cursor.png"));
    for (Rml::Element* tab : { ui.tab_inventory, ui.tab_map, ui.tab_settings }) {
        tab->GetFirstChild()->SetAttribute("src", image_src("pause/tab.png"));
    }
    ui.name = doc->GetElementById("name");
    ui.save_box = doc->GetElementById("save-box");
    ui.save_title = doc->GetElementById("save-title");
    ui.save_text = doc->GetElementById("save-text");
    ui.fade = doc->GetElementById("fade");
    for (int i = 0; i < 3; i++) {
        ui.choices[i] = doc->GetElementById("choice-" + std::to_string(i));
    }
    doc->GetElementById("board-bg")->SetAttribute("src", image_src("pause/slab.png"));
    doc->GetElementById("plate-bg")->SetAttribute("src", image_src("pause/plate.png"));
    doc->GetElementById("save-bg")->SetAttribute("src", image_src("pause/prompt.png"));
    doc->GetElementById("map-paper")->SetAttribute("src", image_src("pause/map_paper.png"));
    recompui::settings_build(ui.settings, 1000.0f, 420.0f);
    ui.world_shown.img = doc->GetElementById("map-image");
    ui.world_next.img = doc->GetElementById("map-image-next");
    ui.stud_src = image_src("pause/stud.png");
    Rml::Element* markers = doc->GetElementById("map-markers");
    for (int p = 0; p < 12; p++) {
        Rml::ElementPtr marker = doc->CreateElement("img");
        marker->SetClass("marker", true);
        marker->SetProperty("display", "none");
        ui.markers[p] = markers->AppendChild(std::move(marker));
        listen(ui.markers[p], "marker", p, true);
    }
    Rml::ElementPtr ring = doc->CreateElement("img");
    ring->SetClass("marker", true);
    ring->SetClass("marker-ring", true);
    ui.ring = markers->AppendChild(std::move(ring));
    // an img that joins the document with a src loads right away, and nothing can be uploaded outside a frame
    ui.ring->SetAttribute("src", image_src("pause/stud_selected.png"));
    ui.map_link = doc->GetElementById("map-link");
    ui.map_link->SetAttribute("src", image_src("pause/map_link.png"));
    listen(ui.map_link, "marker", 0, true);
    init_dungeon_map(doc);
    for (int f = 0; f < recompui::dungeon_floors; f++) {
        listen(ui.floor_labels[f], "floor", f, true);
    }

    build_rune_rows(doc, doc->GetElementById("runes"));

    Rml::Element* items = doc->GetElementById("items-section");
    Rml::Element* collection = doc->GetElementById("collection-section");
    for (int row = 0; row < 2; row++) {
        for (int col = 0; col < 4; col++) {
            make_cell(doc, items, col * cell_step_dp, grid_top_dp + row * cell_step_dp, cell_dp, cell_dp, "well",
                      ui.cells[row * 4 + col]);
        }
    }
    // Laid out like the original quest status page in the item grid's two rows: key items in smaller wells and the
    // heart along the first, evenly spaced, then the song notes over a staff whose bottom line is level with the bottom
    // of the grid
    for (int col = 0; col < 3; col++) {
        make_cell(doc, collection, col * 94, grid_top_dp + 18, 72, 72, "slot", ui.cells[8 + col]);
    }
    make_cell(doc, collection, 298, grid_top_dp, cell_dp, cell_dp, "heart", ui.cells[11]);
    make_cell(doc, collection, 150, grid_top_dp + cell_step_dp - 10, 44, 52, "song", ui.cells[12]);
    make_cell(doc, collection, 276, grid_top_dp + cell_step_dp - 10, 44, 52, "song", ui.cells[13]);
    for (int i = 0; i < cell_count; i++) {
        listen(ui.cells[i].root, "cell", cursor_of_cell(i), true);
        ui.cells[i].root->SetAttribute("pui", i);
        ui.cells[i].root->SetAttribute("pitem", i < 8 ? 1 : 0);
    }
    // C buttons for mouse picking, over the items
    ui.picker = add_child(doc, items, "div", "picker");
    ui.picker->SetId("picker");
    add_child(doc, ui.picker, "img", "picker-bg")->SetAttribute("src", image_src("pause/picker.png"));
    for (int b = 0; b < 3; b++) {
        Rml::Element* pick = add_child(doc, ui.picker, "div", "pick");
        pick->SetProperty("left", std::to_string(b * (picker_slot_dp + picker_gap_dp)) + "dp");
        add_child(doc, pick, "img", "well")->SetAttribute("src", image_src("pause/well_small.png"));
        add_child(doc, pick, "img", "pick-frame")->SetAttribute("src", image_src("pause/cursor.png"));
        ui.pick_icons[b] = add_child(doc, pick, "img", "icon");
        ui.pick_icons[b]->SetProperty("visibility", "hidden");
        ui.pick_glyphs[b] = add_child(doc, pick, "div", "badge");
        listen(pick, "pick", b, false);
    }
    for (int tab = 0; tab < 3; tab++) {
        listen(tab == 0 ? ui.tab_inventory : tab == 1 ? ui.tab_map : ui.tab_settings, "tab", tab, false);
    }
    ui.close = doc->GetElementById("close");
    listen(ui.close, "close", 0, false);
    for (int i = 0; i < 3; i++) {
        listen(ui.choices[i], "choice", i, true);
    }
    listen(ui.plate, "plate", 0, false);
    // a click nothing else handled
    doc->AddEventListener("click", &pause_listener);
    ui.flyer = doc->GetElementById("flyer");
    make_staff(doc, collection);

    dim_layer = load_layer(tml::get_asset_path("pause_dim.rml"), false, false);
    menu_ready = true;
}

bool recompui::pause_menu_open() {
    if (menu_active.load()) {
        return true;
    }
    // commands are taken before the game continues
    std::lock_guard lock{ commands.mutex };
    return !commands.queue.empty();
}

bool recompui::request_pause_menu() {
    if (!menu_ready.load() || menu_active.load() || now_ms() - closed_ms.load() < reopen_delay_ms) {
        return false;
    }
    {
        // the game sent its data right before the request
        std::lock_guard lock{ incoming.mutex };
        requested_seq = incoming.snapshot_seq;
    }
    menu_active = true;
    return true;
}

void recompui::set_pause_snapshot(const PauseSnapshot& latest) {
    std::lock_guard lock{ incoming.mutex };
    incoming.snapshot = latest;
    incoming.snapshot_new = true;
    incoming.snapshot_seq++;
}

void recompui::set_pause_images(PauseImages&& images) {
    std::lock_guard lock{ incoming.mutex };
    incoming.icons = std::move(images.icons);
    incoming.world_map = std::move(images.world_map);
    incoming.icons_new = true;
}

bool recompui::take_pause_command(PauseCommand& command) {
    std::lock_guard lock{ commands.mutex };
    if (commands.queue.empty()) {
        command = {};
        return false;
    }
    command = commands.queue.front();
    commands.queue.pop_front();
    return true;
}

namespace {
    bool settings_key(recompui::MenuKey key) {
        std::optional<recompui::SettingsAction> action = recompui::settings_action(key);
        return action && recompui::settings_handle(*action);
    }

    // page draw data, game data plus the model
    PauseState view_of_model() {
        PauseState s;
        static_cast<recompui::PauseSnapshot&>(s) = snapshot;
        s.screen = model.screen;
        s.dungeon_map = model.dungeon_map;
        s.screen_cursor = model.screen != pause::ScreenMap ? model.cursor
                          : model.dungeon_map              ? model.floor
                                                           : model.map_point;
        s.picker = model.picker;
        s.picker_cell = model.picker_cell;
        s.quit_state = quit_hold ? pause::QuitFading : model.quit_state;
        s.quit_choice = model.quit_choice;
        s.quit_fade = quit_hold ? 1.0f : model.quit_fade;
        s.equipping = model.equipping;
        s.equip_cell = model.equip_cell;
        s.equip_button = model.equip_button;
        for (int p = 0; p < pause::world_map_points; p++) {
            s.world_map_point_x[p] = pause::world_map_point_x[p];
            s.world_map_point_y[p] = pause::world_map_point_y[p];
        }
        return s;
    }
} // namespace

bool recompui::pause_event(const SDL_Event& event) {
    if (!opened || model.closed || event.common.timestamp <= opened_ticks) {
        return false;
    }
    if (std::optional<MenuRelease> release = menu_release(event)) {
        model.release(*release);
    }
    bool in_settings = model.screen == pause::ScreenSettings && model.quit_state == pause::QuitNone;
    MenuStyle style = in_settings ? MenuStyle::PauseSettings : MenuStyle::Pause;
    if (std::optional<MenuPress> press = menu_press(event, style)) {
        // the d-pad has the C buttons by default, so on items it equips like in the game
        std::optional<MenuKey> c = dpad_binding(event, MenuStyle::Pause);
        bool equips = c == MenuKey::CLeft || c == MenuKey::CDown || c == MenuKey::CRight;
        bool on_item = model.cursor % pause::cols < 4 && model.cursor / pause::cols < 2;
        if (equips && on_item && model.screen == pause::ScreenInventory && !model.picker &&
            model.quit_state == pause::QuitNone) {
            return model.press(*c, snapshot, false);
        }
        return model.press(press->key, snapshot, press->held);
    }
    return false;
}

void recompui::update_pause() {
    if (layer == nullptr) {
        return;
    }

    std::vector<PauseIcon> new_icons;
    bool icons_new;
    PauseIcon world_map;
    {
        std::lock_guard lock{ incoming.mutex };
        if (incoming.snapshot_new) {
            snapshot = incoming.snapshot;
            taken_seq = incoming.snapshot_seq;
            incoming.snapshot_new = false;
        }
        icons_new = incoming.icons_new;
        if (icons_new) {
            new_icons = std::move(incoming.icons);
            world_map = std::move(incoming.world_map);
            incoming.icons_new = false;
        }
    }
    if (icons_new) {
        load_icons(std::move(new_icons));
    }
    // TML's world map, with the icons
    if (icons_new && !world_map.rgba.empty()) {
        ui.world_base = std::make_shared<const PauseIcon>(std::move(world_map));
    }

    // Game requested the menu: open where it was left, with the data it sent
    bool active = menu_active.load();
    if (active && !opened && taken_seq >= requested_seq.load()) {
        opened = true;
        opened_ticks = SDL_GetTicks();
        model.open(snapshot);
        // cursor starts on its slot instead of gliding from the last position
        ui.cursor_placed = false;
        model.settings = settings_key;
    }
    if (!active) {
        opened = false;
    }

    if (opened) {
        auto now = clock::now();
        float dt = last_update == clock::time_point{}
                       ? 0.0f
                       : std::min(std::chrono::duration<float>(now - last_update).count(), 0.1f);
        last_update = now;
        model.settings_locked = settings_recording_input();
        model.update(dt, snapshot);
        if (!model.commands.empty()) {
            std::lock_guard lock{ commands.mutex };
            for (const PauseCommand& command : model.commands) {
                commands.queue.push_back(command);
                quit_hold = quit_hold || command.kind == PauseCommandKind::Quit;
            }
            model.commands.clear();
        }
        // closed: the game continues while the menu fades out
        if (model.closed) {
            menu_active = false;
            closed_ms = now_ms();
            opened = false;
        }
    } else {
        last_update = {};
    }

    // the launcher brings its own black cover, so drop the menu at once
    if (quit_hold && recompui::frontend_shown()) {
        quit_hold = false;
        ui.open_value = 0.0f;
    }

    bool want_open = opened;
    // after closing it fades out by itself
    bool want_shown = want_open || ui.open_value > 0.0f || quit_hold;
    bool shown = is_layer_shown(layer);
    bool opening = want_shown && !shown;
    // input belongs to the menu while it's open and goes back to the game as it fades
    layer->captures_input = want_open;

    if (want_shown) {
        if (opening) {
            refresh_images();
        }
        update_menu(view_of_model(), want_open);
    }

    if (want_shown && std::abs(ui.fade_value - dim_shown) > 0.001f) {
        dim_shown = ui.fade_value;
        dim_layer->document->SetProperty("opacity", std::to_string(dim_shown));
    }

    if (want_shown && !shown) {
        show_layer(layer);
    }
    // dim follows the menu
    if (want_shown && !is_layer_shown(dim_layer)) {
        dim_shown = -1.0f;
        show_layer(dim_layer);
    }
    if (!want_shown && shown) {
        if (ui.settings_ready) {
            recompui::settings_leave();
        }
        hide_layer(layer);
        if (is_layer_shown(dim_layer)) {
            hide_layer(dim_layer);
        }
        dim_shown = -1.0f;
        ui.picker_alpha = 0.0f;
        // open from zero next time
        ui.open_value = 0.0f;
        ui.fade_value = 0.0f;
        ui.cursor_alpha = 0.0f;
        ui.ring_alpha = 0.0f;
        ui.name_alpha = 1.0f;
        ui.last_frame = {};
        ui.settings_ready = false;
    }
}
