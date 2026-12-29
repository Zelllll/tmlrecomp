#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Dungeon maps shared by the pause menu and the HUD minimap. The art is in assets, what's been seen and found comes
// from the save.
namespace recompui {
    // the game's floor maps and minimaps are both this size
    constexpr int map_width = 96;
    constexpr int map_height = 85;
    // max floors per dungeon, 0 the highest
    constexpr int dungeon_floors = 8;

    // a chest or the boss on a map, center in map pixels
    struct MapMark {
        bool boss = false;
        // chest flag, the mark goes away once it's opened. -1 for none.
        int chest_flag = -1;
        float x = 0.0f;
        float y = 0.0f;

        bool shown(uint32_t chests_open) const { return chest_flag < 0 || (chests_open & (1u << chest_flag)) == 0; }
    };

    // floor map: the rooms it has art for by color (assets/pause/floors), their chests and the boss
    struct FloorMap {
        uint16_t rooms = 0;
        float center_x = map_width / 2.0f;
        float center_y = map_height / 2.0f;
        std::vector<MapMark> marks;
    };

    struct DungeonFloor {
        // the game's FloorID, 1 to 8 for 8F to 1F and 9 to 16 for B1 to B8, 0 where the dungeon has no floor
        uint8_t id = 0;
        // visited room colors, a bit each
        uint16_t rooms_visited = 0;
        std::shared_ptr<const FloorMap> map;
    };

    struct DungeonMap {
        // dungeon scene, the same in its boss room. -1 outside a dungeon.
        int scene = -1;
        bool map = false;
        bool compass = false;
        bool boss_key = false;
        int link_floor = 0;
        // color of Link's room on his floor map, -1 when it isn't on one
        int link_room = -1;
        int boss_floor = -1;
        uint32_t floors_visited = 0;
        uint32_t chests_open = 0;
        DungeonFloor floors[dungeon_floors];

        // Every floor can be viewed whether Link has been on it or not. Unvisited ones are dimmer, and without the map they
        // only show rooms he's been in.
        bool floor_shown(int floor) const { return floor >= 0 && floor < dungeon_floors && floors[floor].id != 0; }
    };

    // minimap of Link's current room
    struct Minimap {
        bool shown = false;
        uint32_t alpha = 0;
        bool compass = false;
        bool track_link = false;
        // in assets, empty for none
        std::string image;
        // colored ground, not an outline
        bool terrain = false;
        float hud_scale = 1.0f;
        std::shared_ptr<const std::vector<MapMark>> marks;
        uint32_t chests_open = 0;
        // in map pixels and game angles: 0 faces down the map, a quarter turn faces right
        float link_x = 0.0f;
        float link_y = 0.0f;
        uint16_t link_yaw = 0;
        float start_x = 0.0f;
        float start_y = 0.0f;
        uint16_t start_yaw = 0;
    };
} // namespace recompui
