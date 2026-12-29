#include "ui_pause_view.h"
#include "../../lib/rt64/src/contrib/stb/stb_image.h"

// Pause menu maps: the world map, and in a dungeon the dungeon map, switchable.

namespace pause_view {
    namespace {
        // Floor maps are stacked from a layer per room (assets/pause/floors/<floor>_<color>_*.png): every room the map
        // shows as a brown stain, then the ones Link has been in, in blue
        constexpr int layer_width = recompui::map_width * 8;
        constexpr int layer_height = recompui::map_height * 8;
        int picture_count = 0;
        // clouds clearing off a new place
        constexpr float cloud_reveal_time = 1.2f;

        std::string layer_name(int floor, int color, const char* kind) {
            return "pause/floors/" + std::to_string(floor) + "_" + std::to_string(color) + "_" + kind + ".png";
        }

        std::vector<char> stack_floor(int floor, uint16_t rooms, uint16_t visited, bool known) {
            constexpr size_t size = static_cast<size_t>(layer_width) * layer_height * 4;
            std::vector<float> stack(size, 0.0f);
            auto add = [&](const std::string& name) {
                std::vector<char> png = recompui::read_asset(name);
                int width = 0, height = 0, channels = 0;
                stbi_uc* layer = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(png.data()),
                                                       static_cast<int>(png.size()), &width, &height, &channels, 4);
                if (layer == nullptr) {
                    return;
                }
                if (width == layer_width && height == layer_height) {
                    for (size_t i = 0; i < size; i += 4) {
                        float a = layer[i + 3] / 255.0f;
                        for (int c = 0; c < 3; c++) {
                            stack[i + c] = layer[i + c] * a + stack[i + c] * (1.0f - a);
                        }
                        stack[i + 3] = a + stack[i + 3] * (1.0f - a);
                    }
                }
                stbi_image_free(layer);
            };
            for (int color = 0; color < 16; color++) {
                if (known && (rooms & (1u << color)) != 0) {
                    add(layer_name(floor, color, "known"));
                }
            }
            for (int color = 0; color < 16; color++) {
                if ((rooms & visited & (1u << color)) != 0) {
                    add(layer_name(floor, color, "visited"));
                }
            }
            std::vector<char> out(size);
            for (size_t i = 0; i < size; i += 4) {
                float a = stack[i + 3];
                for (int c = 0; c < 3; c++) {
                    out[i + c] = static_cast<char>(a > 0.0f ? std::lround(std::min(stack[i + c] / a, 255.0f)) : 0);
                }
                out[i + 3] = static_cast<char>(std::lround(a * 255.0f));
            }
            return out;
        }

        float floor_left(const recompui::FloorMap& map) {
            return floor_map_left_dp + (recompui::map_width * 0.5f - map.center_x) * floor_map_scale;
        }

        float floor_top(const recompui::FloorMap& map) {
            return floor_map_top_dp + (recompui::map_height * 0.5f - map.center_y) * floor_map_scale;
        }

        void place_floor(Rml::Element* img, const recompui::FloorMap& map) {
            img->SetProperty("left", std::to_string(floor_left(map)) + "dp");
            img->SetProperty("top", std::to_string(floor_top(map)) + "dp");
        }

        // dungeon items in gItemIcons order, top to bottom like the game's page
        constexpr int dungeon_item_icons[3] = { 0x74, 0x75, 0x76 };

        // floor name like the game's buttons: 8F to 1F, then B1 to B8
        std::string floor_name(uint8_t id) {
            if (id >= 1 && id <= 8) {
                return std::to_string(9 - id) + "F";
            }
            if (id >= 9 && id <= 16) {
                return "B" + std::to_string(id - 8);
            }
            return "";
        }

        std::string opacity_text(float value) {
            char text[16];
            snprintf(text, sizeof(text), "%.3f", value);
            return text;
        }

        float settle(float& value, float target, float delta) {
            easing::approach(value, target, 0.04f, delta);
            if (std::abs(target - value) < 0.01f) {
                value = target;
            }
            return value;
        }

        uint32_t places_seen(const PauseState& s) {
            uint32_t seen = 0;
            for (int p = 0; p < pause::world_map_points; p++) {
                seen |= s.world_map_points[p] != 0 ? 1u << p : 0u;
            }
            return seen;
        }

        // The clouds over each place are a picture the size of the map (assets/pause/map_cloud_<point>.png), painted from
        // the same sheet as the ones around it, so they join up.
        std::vector<char> cover_world(std::shared_ptr<const recompui::PauseIcon> base, uint32_t seen) {
            std::vector<char> out = base->rgba;
            for (int p = 0; p < pause::world_map_points; p++) {
                std::string name = "pause/map_cloud_" + std::to_string(p) + ".png";
                if ((seen & (1u << p)) != 0 || !recompui::asset_exists(name)) {
                    continue;
                }
                std::vector<char> png = recompui::read_asset(name);
                int width = 0, height = 0, channels = 0;
                stbi_uc* cloud = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(png.data()),
                                                       static_cast<int>(png.size()), &width, &height, &channels, 4);
                if (cloud == nullptr) {
                    continue;
                }
                if (static_cast<uint32_t>(width) == base->width && static_cast<uint32_t>(height) == base->height) {
                    for (size_t i = 0; i < out.size(); i += 4) {
                        int a = cloud[i + 3];
                        for (int c = 0; a != 0 && c < 3; c++) {
                            int under = static_cast<uint8_t>(out[i + c]);
                            out[i + c] = static_cast<char>((cloud[i + c] * a + under * (255 - a) + 127) / 255);
                        }
                    }
                }
                stbi_image_free(cloud);
            }
            return out;
        }

        void queue_world_picture(WorldPicture& picture) {
            std::string old_src = picture.src;
            picture.src = "?/pause/world_map_" + std::to_string(picture_count++);
            recompui::queue_image_from_bytes_rgba32(picture.src, picture.pixels, ui.world_base->width,
                                                    ui.world_base->height);
            picture.img->SetAttribute("src", picture.src);
            picture.img->SetProperty("visibility", "visible");
            if (!old_src.empty()) {
                recompui::release_image(old_src);
            }
        }

        // the new picture takes the old one's place
        void settle_world_picture() {
            WorldPicture& shown = ui.world_shown;
            WorldPicture& next = ui.world_next;
            if (next.src.empty()) {
                return;
            }
            std::string old_src = shown.src;
            shown.src = std::move(next.src);
            shown.pixels = std::move(next.pixels);
            shown.seen = next.seen;
            shown.img->SetAttribute("src", shown.src);
            shown.img->SetProperty("visibility", "visible");
            next.img->SetProperty("visibility", "hidden");
            next.img->RemoveAttribute("src");
            next.src.clear();
            next.pixels.clear();
            ui.world_reveal = 0.0f;
            if (!old_src.empty()) {
                recompui::release_image(old_src);
            }
        }

        // how far a place has come out of the clouds
        float place_shown(int point) {
            if ((ui.world_shown.seen & (1u << point)) != 0) {
                return 1.0f;
            }
            return !ui.world_next.src.empty() && (ui.world_next.seen & (1u << point)) != 0
                       ? easing::smoothstep(ui.world_reveal)
                       : 0.0f;
        }

        void update_world(const PauseState& s, float delta, float alpha) {
            // a marker for each place seen
            float point_x[12] = {};
            float point_y[12] = {};
            for (int p = 0; p < 12; p++) {
                uint8_t point = s.world_map_placed ? s.world_map_points[p] : 0;
                if (point != ui.marker_state[p]) {
                    ui.marker_state[p] = point;
                    // its opacity is set again below, a new place starts out under the clouds
                    ui.marker_cover[p] = -1.0f;
                    ui.markers[p]->SetProperty("display", point != 0 ? "block" : "none");
                }
                if (point != 0) {
                    point_x[p] = map_left_dp + s.world_map_point_x[p] * map_width_dp;
                    point_y[p] = map_top_dp + s.world_map_point_y[p] * map_height_dp;
                    ui.markers[p]->SetProperty("left", std::to_string(point_x[p]) + "dp");
                    ui.markers[p]->SetProperty("top", std::to_string(point_y[p]) + "dp");
                }
                if (ui.marker_src[p].empty()) {
                    ui.marker_src[p] = ui.stud_src;
                    ui.markers[p]->SetAttribute("src", ui.stud_src);
                }
            }

            // Link's face over the place he's in
            int here = -1;
            for (int p = 0; p < 12; p++) {
                here = ui.marker_state[p] == 2 ? p : here;
            }
            if (here != ui.link_point) {
                ui.link_point = here;
                ui.map_link->SetProperty("visibility", here >= 0 ? "visible" : "hidden");
                if (here >= 0) {
                    ui.map_link->SetProperty("left", std::to_string(point_x[here]) + "dp");
                    ui.map_link->SetProperty("top", std::to_string(point_y[here]) + "dp");
                    ui.map_link->SetAttribute("parg", here);
                }
            }
            set_property(ui.map_link, "opacity", ui.link_opacity_value,
                         opacity_text(here >= 0 ? place_shown(here) * alpha : 0.0f));

            // the selected one gets a ring that glides between places
            int cursor = s.dungeon_map ? -1 : s.screen_cursor;
            int selected = cursor >= 0 && cursor < 12 && ui.marker_state[cursor] != 0 ? cursor : -1;
            if (selected >= 0) {
                if (ui.ring_alpha < 0.05f || page_weight(pause::ScreenMap) < 0.3f) {
                    ui.ring_x = point_x[selected];
                    ui.ring_y = point_y[selected];
                } else {
                    float follow = easing::follow(0.035f, delta);
                    ui.ring_x += (point_x[selected] - ui.ring_x) * follow;
                    ui.ring_y += (point_y[selected] - ui.ring_y) * follow;
                }
            }
            settle(ui.ring_alpha, selected >= 0 ? 1.0f : 0.0f, delta);
            ui.ring->SetProperty("visibility", ui.ring_alpha > 0.0f ? "visible" : "hidden");
            char text[64];
            snprintf(text, sizeof(text), "translate(%.2fdp, %.2fdp)", ui.ring_x, ui.ring_y);
            set_property(ui.ring, "transform", ui.ring_transform_value, text);
            set_property(ui.ring, "opacity", ui.ring_opacity_value,
                         opacity_text(ui.ring_alpha * (selected >= 0 ? place_shown(selected) : 1.0f) * alpha));
            // the ring holds the stud, the marker under it steps aside
            for (int p = 0; p < 12; p++) {
                if (ui.marker_state[p] == 0) {
                    continue;
                }
                float near =
                    std::clamp(1.0f - std::hypot(point_x[p] - ui.ring_x, point_y[p] - ui.ring_y) / 16.0f, 0.0f, 1.0f);
                float cover = (1.0f - ui.ring_alpha * near) * place_shown(p) * alpha;
                if (std::abs(cover - ui.marker_cover[p]) > 0.004f) {
                    ui.marker_cover[p] = cover;
                    ui.markers[p]->SetProperty("opacity", std::to_string(cover));
                }
            }
        }

        // floor names, one row per floor the dungeon has, the same rows whichever have been seen
        void layout_floors(const recompui::DungeonMap& d) {
            std::string layout;
            int rows = 0;
            for (const recompui::DungeonFloor& floor : d.floors) {
                layout += floor_name(floor.id) + " ";
                rows += floor.id != 0 ? 1 : 0;
            }
            if (layout == ui.floor_layout) {
                return;
            }
            ui.floor_layout = layout;
            float top = floor_map_top_dp + recompui::map_height * floor_map_scale * 0.5f - rows * floor_row_dp * 0.5f +
                        (floor_row_dp - floor_label_height_dp) * 0.5f;
            int row = 0;
            for (int f = 0; f < recompui::dungeon_floors; f++) {
                uint8_t id = d.floors[f].id;
                ui.floor_labels[f]->SetProperty("display", id != 0 ? "block" : "none");
                if (id != 0) {
                    ui.floor_labels[f]->SetProperty("top", std::to_string(top + row * floor_row_dp) + "dp");
                    row++;
                }
            }
        }

        // floor pictures, stacked again when their rooms change, with the picked one faded in
        void update_floor_pictures(const recompui::DungeonMap& d, int picked, float delta, float alpha) {
            for (int f = 0; f < recompui::dungeon_floors; f++) {
                const recompui::DungeonFloor& floor = d.floors[f];
                FloorPicture& picture = ui.floor_pictures[f];
                if (picture.job.valid() && picture.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                    picture.pixels = picture.job.get();
                    show_floor_picture(picture);
                }
                std::shared_ptr<const recompui::FloorMap> map = floor.map;
                FloorDrawn want{ map.get(), floor.rooms_visited, d.map };
                if (map != nullptr && want != ui.floor_drawn[f] && !picture.job.valid()) {
                    ui.floor_drawn[f] = want;
                    place_floor(picture.img, *map);
                    picture.job = std::async(std::launch::async, stack_floor, f, map->rooms, want.visited, want.known);
                }
                float shown = settle(ui.floor_alpha[f], f == picked && map != nullptr ? 1.0f : 0.0f, delta) * alpha;
                set_property(picture.img, "opacity", ui.floor_opacity_value[f], opacity_text(shown));
            }

            // Link's room on his floor, a green that slowly brightens and dims
            const recompui::DungeonFloor* here =
                d.link_floor >= 0 && d.link_floor < recompui::dungeon_floors ? &d.floors[d.link_floor] : nullptr;
            bool on_it = here != nullptr && here->map != nullptr && d.link_room > 0 && d.link_room < 16 &&
                         (here->map->rooms & (1u << d.link_room)) != 0;
            if (on_it) {
                std::string src = recompui::image_src(layer_name(d.link_floor, d.link_room, "here"));
                if (src != ui.here_src) {
                    ui.here_src = src;
                    ui.floor_here->SetAttribute("src", src);
                    place_floor(ui.floor_here, *here->map);
                    ui.floor_here->SetProperty("visibility", "visible");
                }
            }
            // one second each way
            double seconds = std::chrono::duration<double>(clock::now().time_since_epoch()).count();
            float t = static_cast<float>(std::fmod(seconds, 2.0));
            t = t < 1.0f ? t : 2.0f - t;
            constexpr float dim[3] = { 70.0f, 128.0f, 68.0f };
            constexpr float bright[3] = { 112.0f, 178.0f, 98.0f };
            char color[16];
            snprintf(color, sizeof(color), "#%02x%02x%02x", static_cast<int>(dim[0] + (bright[0] - dim[0]) * t),
                     static_cast<int>(dim[1] + (bright[1] - dim[1]) * t),
                     static_cast<int>(dim[2] + (bright[2] - dim[2]) * t));
            set_property(ui.floor_here, "image-color", ui.here_color_value, color);
            float shown = on_it ? ui.floor_alpha[d.link_floor] * alpha : 0.0f;
            set_property(ui.floor_here, "opacity", ui.here_opacity_value, opacity_text(shown));
        }

        // the compass shows the picked floor's unopened chests and the boss
        void update_marks(const recompui::DungeonMap& d, int picked) {
            std::string rml;
            const recompui::DungeonFloor* floor = picked >= 0 ? &d.floors[picked] : nullptr;
            if (d.compass && floor != nullptr && floor->map != nullptr) {
                for (const recompui::MapMark& mark : floor->map->marks) {
                    if (!mark.shown(d.chests_open)) {
                        continue;
                    }
                    char tag[160];
                    snprintf(tag, sizeof(tag),
                             "<img class=\"map-mark\" src=\"%s\" style=\"left: %.1fdp; top: %.1fdp;\"/>",
                             (mark.boss ? ui.skull_src : ui.chest_src).c_str(),
                             floor_left(*floor->map) + mark.x * floor_map_scale,
                             floor_top(*floor->map) + mark.y * floor_map_scale);
                    rml += tag;
                }
            }
            set_text(ui.floor_marks, ui.marks_rml, rml);
        }

        void update_dungeon(const PauseState& s, float delta, float alpha) {
            const recompui::DungeonMap& d = s.dungeon;
            int picked = s.dungeon_map ? s.screen_cursor : d.link_floor;
            layout_floors(d);
            update_floor_pictures(d, picked, delta, alpha);
            update_marks(d, picked);
            for (int f = 0; f < recompui::dungeon_floors; f++) {
                bool shown = d.floor_shown(f);
                set_text(ui.floor_names[f], ui.floor_text[f], shown ? floor_name(d.floors[f].id) : "");
                // floors only known from the map are dimmer than ones Link has been on
                ui.floor_labels[f]->SetClass("dim", (d.floors_visited & (1u << f)) == 0);
                ui.floor_link[f]->SetProperty("visibility", shown && f == d.link_floor ? "visible" : "hidden");
                ui.floor_boss[f]->SetProperty("visibility",
                                              shown && d.compass && f == d.boss_floor ? "visible" : "hidden");
            }
            bool owned[3] = { d.boss_key, d.compass, d.map };
            for (int i = 0; i < 3; i++) {
                set_cell(ui.dungeon_items[i], owned[i] ? icon_src(dungeon_item_icons[i]) : "", "", "", "");
            }
        }
    } // namespace

    void refresh_world_picture() {
        settle_world_picture();
        if (!ui.world_shown.src.empty()) {
            queue_world_picture(ui.world_shown);
        }
    }

    void update_world_picture(const PauseState& s, float delta) {
        WorldPicture& shown = ui.world_shown;
        WorldPicture& next = ui.world_next;
        if (ui.world_job.valid() && ui.world_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            settle_world_picture();
            next.pixels = ui.world_job.get();
            next.seen = ui.world_job_seen;
            // New places come out of the clouds. The first picture, or one from another file with fewer, just changes.
            bool reveals = !shown.src.empty() && (shown.seen & ~next.seen) == 0;
            queue_world_picture(next);
            if (!reveals) {
                settle_world_picture();
            }
        }
        uint32_t seen = places_seen(s);
        bool current = next.src.empty() ? !shown.src.empty() && shown.seen == seen : next.seen == seen;
        if (ui.world_base != nullptr && !ui.world_job.valid() && !current) {
            ui.world_job_seen = seen;
            if ((shown.seen & ~seen) != 0) {
                shown.img->SetProperty("visibility", "hidden");
            }
            ui.world_job = std::async(std::launch::async, cover_world, ui.world_base, seen);
        }
        if (next.src.empty()) {
            return;
        }
        // it waits for the map to be in view
        float alpha = ui.page_alpha[pause::ScreenMap] * (1.0f - easing::smoothstep(ui.dungeon_value));
        if (alpha > 0.98f) {
            ui.world_reveal = std::min(1.0f, ui.world_reveal + delta / cloud_reveal_time);
        }
        set_property(next.img, "opacity", ui.world_next_opacity_value,
                     opacity_text(easing::smoothstep(ui.world_reveal) * alpha));
        if (ui.world_reveal >= 1.0f) {
            settle_world_picture();
        }
    }

    void init_dungeon_map(Rml::ElementDocument* doc) {
        ui.world_map = doc->GetElementById("world-map");
        ui.dungeon_map = doc->GetElementById("dungeon-map");
        ui.chest_src = recompui::image_src("pause/map_chest.png");
        ui.skull_src = recompui::image_src("pause/map_skull.png");
        float map_height = recompui::map_height * floor_map_scale;
        Rml::Element* pictures = doc->GetElementById("floor-maps");
        for (FloorPicture& picture : ui.floor_pictures) {
            picture.img = add_child(doc, pictures, "img", "floor-map");
        }
        ui.floor_here = doc->GetElementById("floor-here");
        ui.floor_marks = doc->GetElementById("floor-marks");
        Rml::Element* floors = doc->GetElementById("floors");
        for (int f = 0; f < recompui::dungeon_floors; f++) {
            ui.floor_labels[f] = add_child(doc, floors, "div", "floor");
            ui.floor_labels[f]->SetProperty("display", "none");
            add_child(doc, ui.floor_labels[f], "img", "floor-well")
                ->SetAttribute("src", recompui::image_src("pause/floor_well.png"));
            ui.floor_names[f] = add_child(doc, ui.floor_labels[f], "span", "floor-name");
            ui.floor_link[f] = add_child(doc, ui.floor_labels[f], "img", "floor-link");
            ui.floor_link[f]->SetAttribute("src", recompui::image_src("pause/floor_link.png"));
            ui.floor_link[f]->SetProperty("visibility", "hidden");
            ui.floor_boss[f] = add_child(doc, ui.floor_labels[f], "img", "floor-boss");
            ui.floor_boss[f]->SetAttribute("src", ui.skull_src);
            ui.floor_boss[f]->SetProperty("visibility", "hidden");
        }
        Rml::Element* items = doc->GetElementById("dungeon-items");
        float top = floor_map_top_dp + map_height * 0.5f - dungeon_item_dp * 0.5f - dungeon_item_step_dp;
        for (int i = 0; i < 3; i++) {
            make_cell(doc, items, 0, static_cast<int>(top + i * dungeon_item_step_dp),
                      static_cast<int>(dungeon_item_dp), static_cast<int>(dungeon_item_dp), "slot",
                      ui.dungeon_items[i]);
        }
    }

    void show_floor_picture(FloorPicture& picture) {
        if (picture.pixels.empty()) {
            return;
        }
        std::string old_src = picture.src;
        picture.src = "?/pause/floor_" + std::to_string(picture_count++);
        recompui::queue_image_from_bytes_rgba32(picture.src, picture.pixels, layer_width, layer_height);
        if (!old_src.empty()) {
            recompui::release_image(old_src);
        }
        picture.img->SetAttribute("src", picture.src);
        picture.img->SetProperty("visibility", "visible");
    }

    void update_map(const PauseState& s, float delta) {
        // world and dungeon maps crossfade, opening on whichever is shown
        float target = s.dungeon_map ? 1.0f : 0.0f;
        if (ui.fade_value < 0.05f) {
            ui.dungeon_value = target;
        }
        settle(ui.dungeon_value, target, delta);
        float page = ui.page_alpha[pause::ScreenMap];
        float dungeon = easing::smoothstep(ui.dungeon_value);
        set_property(ui.world_map, "opacity", ui.world_opacity_value, opacity_text(page * (1.0f - dungeon)));
        set_property(ui.dungeon_map, "opacity", ui.dungeon_opacity_value, opacity_text(page * dungeon));
        // the hidden one is moved off to the side, the dungeon map sits over the world map and would take its mouse input
        set_property(ui.world_map, "left", ui.world_left_value, dungeon < 1.0f ? "0dp" : "-6000dp");
        set_property(ui.dungeon_map, "left", ui.dungeon_left_value, dungeon > 0.0f ? "0dp" : "-6000dp");

        update_world(s, delta, page * (1.0f - dungeon));
        if (s.dungeon.scene >= 0) {
            update_dungeon(s, delta, page * dungeon);
        }
    }

    Rml::Element* dungeon_map_target(const PauseState& s) {
        int floor = s.screen_cursor;
        return s.dungeon_map && floor >= 0 && floor < recompui::dungeon_floors ? ui.floor_labels[floor] : nullptr;
    }

    std::string dungeon_name(const PauseState& s) {
        const char* name = recompui::scene_name(static_cast<uint32_t>(s.dungeon.scene));
        return name != nullptr ? name : "";
    }
} // namespace pause_view
