#include <algorithm>
#include <map>

#include "librecomp/game.hpp"
#include "dungeon_map.h"
#include "tml_game.h"
#include "tml_ram.h"

namespace {
    // MapMarkData (map_mark.h): three mark lists per minimap, one kind each
    constexpr int mark_lists = 3;
    constexpr uint32_t marks_size = 0x26;
    constexpr uint32_t mark_point_size = 3;
    constexpr int mark_boss = 1;
    constexpr int max_mark_points = 12;
    constexpr int dungeon_count = 10;

    // a ROM file, decompressed on first use, with the game's big-endian reads
    struct File {
        const std::vector<uint8_t>& bytes;

        explicit File(uint32_t vrom) : bytes(load(vrom)) {}

        static const std::vector<uint8_t>& load(uint32_t vrom) {
            static std::map<uint32_t, std::vector<uint8_t>> files;
            auto [found, added] = files.try_emplace(vrom);
            if (added) {
                found->second = tml::rom_file(recomp::get_rom(), vrom);
            }
            return found->second;
        }

        bool has(uint32_t at, uint32_t size) const { return at + size <= bytes.size(); }
        uint8_t u8(uint32_t at) const { return bytes[at]; }
        uint32_t u32(uint32_t at) const {
            return (bytes[at] << 24) | (bytes[at + 1] << 16) | (bytes[at + 2] << 8) | bytes[at + 3];
        }
    };

    bool on_map(const recompui::MapMark& mark) {
        return mark.x >= 0.0f && mark.y >= 0.0f && mark.x <= recompui::map_width && mark.y <= recompui::map_height;
    }
} // namespace

std::shared_ptr<const std::vector<recompui::MapMark>> tml::minimap_marks(uint8_t* rdram, uint32_t dungeon,
                                                                         uint32_t room) {
    static std::map<std::pair<uint32_t, uint32_t>, std::shared_ptr<const std::vector<recompui::MapMark>>> cache;
    auto key = std::make_pair(dungeon, room);
    if (auto found = cache.find(key); found != cache.end()) {
        return found->second;
    }
    auto marks = std::make_shared<std::vector<recompui::MapMark>>();
    cache[key] = marks;
    // the game's own check, rooms past the dungeon's minimaps have none
    uint32_t map_data = tml::word(rdram, tml::ram::map_data);
    uint32_t minimap_count = tml::byte(rdram, tml::word(rdram, map_data + 0x1C) + dungeon);
    File rom{ tml::rom::map_mark_data };
    uint32_t table = tml::rom::map_marks - tml::rom::map_mark_data_vram;
    if (dungeon >= dungeon_count || room >= minimap_count || !rom.has(table, dungeon_count * 4)) {
        return marks;
    }
    uint32_t at = (rom.u32(table + dungeon * 4) - tml::rom::map_mark_data_vram) + room * mark_lists * marks_size;
    for (int list = 0; list < mark_lists && rom.has(at, marks_size); list++, at += marks_size) {
        int8_t kind = static_cast<int8_t>(rom.u8(at));
        if (kind < 0) {
            break;
        }
        int count = std::min<int>(rom.u8(at + 1), max_mark_points);
        for (int i = 0; i < count; i++) {
            uint32_t point = at + 2 + i * mark_point_size;
            recompui::MapMark mark;
            mark.boss = kind == mark_boss;
            mark.chest_flag = mark.boss ? -1 : static_cast<int8_t>(rom.u8(point));
            // drawn 8 pixels square from here
            mark.x = rom.u8(point + 1) + 4.0f;
            mark.y = rom.u8(point + 2) + 4.0f;
            if (on_map(mark)) {
                marks->push_back(mark);
            }
        }
    }
    return marks;
}

namespace {
    // Hollow Root Keep
    struct FloorMarks {
        int floor;
        uint16_t rooms;
        float center_x;
        float center_y;
        recompui::MapMark marks[5];
    };

    // clang-format off
    const FloorMarks floors[] = {
        { 5, 0x3FFE, 57.7f, 40.8f, { { false, 13, 66.9f, 29.3f }, { false, 7, 57.8f, 13.0f }, { false, 8, 82.3f, 49.5f },
                       { false, 9, 68.0f, 64.3f }, { false, 12, 37.2f, 53.5f } } },
        { 6, 0x20FC, 33.2f, 42.5f, { { false, 3, 57.8f, 7.9f }, { false, 4, 55.4f, 5.9f }, { false, 1, 40.4f, 75.8f } } },
        { 7, 0x007E, 21.9f, 35.9f, { { false, 10, 33.9f, 43.8f }, { false, 11, 19.2f, 39.0f }, { false, 14, 33.9f, 15.9f },
                       { true, -1, 19.3f, 52.9f } } },
    };
    // clang-format on
} // namespace

std::shared_ptr<const recompui::FloorMap> tml::floor_map(int floor) {
    static std::map<int, std::shared_ptr<const recompui::FloorMap>> cache;
    if (auto found = cache.find(floor); found != cache.end()) {
        return found->second;
    }
    std::shared_ptr<recompui::FloorMap> map;
    for (const FloorMarks& entry : floors) {
        if (entry.floor != floor) {
            continue;
        }
        map = std::make_shared<recompui::FloorMap>();
        map->rooms = entry.rooms;
        map->center_x = entry.center_x;
        map->center_y = entry.center_y;
        for (const recompui::MapMark& mark : entry.marks) {
            if (mark.boss || mark.chest_flag >= 0) {
                map->marks.push_back(mark);
            }
        }
    }
    return cache[floor] = map;
}
