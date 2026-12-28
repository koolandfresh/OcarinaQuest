// The VR pause panel (oot3d_vr_pause.h)
#include "oot3d_vr_pause.h"
#include "oot3d_game_sounds.h"
#include "oot3d_vr_camera.h"
#include "oot3d_vr_file_settings.h"
#include "oot3d_vr_stone.h"
#include "oot3d_vr_trials.h"
#include "oot3d_vr_randomizer_handover.h"
#include "oot3d_vr_randomizer_code.h"
#include "oot3d_native_preparation_screen.h"

#include "fast/vr/vr_head.h"
#include "oot3d_menu_button_glyphs.h"
#include "oot3d_menu_font.h"
#include "oot3d_menu_help.h"
#include "oot3d_menu_model.h"
#include "oot3d_ui/ui_pause_atlas_regions.h"

#include <algorithm>
#include <bit>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <utility>

namespace Oot3dA32Window {
namespace {

using oot3d::ui::UiColor;
using oot3d::ui::UiPrimitive;
using oot3d::ui::UiVertex;
namespace Menu = Oot3dNativeGame::Menu;

// ---- the save's state, read when the panel opens ----------------------------------------------
constexpr uint32_t kSave = 0x00587958U;
constexpr uint32_t kPlayPointer = 0x005043E0U;   // The play state (+0x100 its kind, 3 = play; +0x104 the scene)

// The dungeon map: the game's own map page's tables (EUR code.bin). 0x4FDAFC: rows of 10 pointers, one a dungeon
// (+0x28 a row), each to the dungeon's 8 floor slots (4 bytes a slot, the floors bottom-aligned at slot 7). Rows
// 2..7: a floor's pieces' x, y, w, h, u, v (float arrays: the piece's place on the page - drawn at x + 56, y + 32 -
// and its rect in the floor's atlas, y from the top); 8, 9 the atlas's size (floats); 10 the pieces' count; 11 a
// pointer to the floors' UTF-16 paths (rom:/menu/map/<dungeon>/<stem>.ctxb). 0x4FDCDC: each piece's room (s16 at
// + dungeon * 0xE0 + slot * 0x1C + piece * 2). 0x4FE59C: the boss's room (s16 room, x, y a dungeon, 0..7). The
// rooms' colours as the page's 0x2F1A74 gives them (DmapRoomColour).
constexpr uint32_t kDmapTables = 0x004FDAFCU, kDmapRooms = 0x004FDCDCU, kDmapBossRooms = 0x004FE59CU;
constexpr uint32_t kGameContext = 0x0051B2F4U;   // +0xF50 s16: the floor slot Link is on, as the map page reads it
// The songs' buttons: the game's own table (EUR code.bin 0x54C222, OoT's gOcarinaSongButtons), 9 bytes a song - the
// count, then up to 8 of 0 A, 1 C-down, 2 C-right, 3 C-left, 4 C-up - in its order: Minuet .. Prelude, Saria's Song,
// Epona's Song, Zelda's Lullaby, the Sun's Song, the Song of Time, the Song of Storms (then the Scarecrow's)
constexpr uint32_t kSongButtons = 0x0054C222U;
// How the game itself plays each song back (EUR code.bin 0x54B5F2, OoT's sOcarinaSongNotes): 20 entries of 8 bytes
// a song in the same order - the note in semitones over middle C (2, 5, 9, 11, 14; 0xFF a rest), a pad, its length
// (u16, sixtieths of a second), its volume, three more - ended by an entry of no length
constexpr uint32_t kSongPlayback = 0x0054B5F2U;

struct DmapPiece {
    float X, Y, W, H, U, V;
    int Room;
};
struct DmapFloor {
    int Slot = 0, Label = 0;     // Label: menu_map_parts00's floor sign, 0..9 = 5F..1F, B1..B5
    std::string Name, Texture;   // "1F"; the atlas's host picture
    float TexW = 0.0F, TexH = 0.0F;
    std::vector<DmapPiece> Pieces;
    bool Has(int room) const {
        return std::any_of(Pieces.begin(), Pieces.end(), [&](const DmapPiece& p) { return p.Room == room; });
    }
};
struct DungeonMap {
    int Dungeon = -1;                // 0..9: the scene's, or its boss lair's
    bool Lair = false;               // In the boss's lair: Link on the boss's room
    std::vector<DmapFloor> Floors;   // Top down
    uint32_t Entered = 0;            // The rooms Link has been in (save +0x100 + 0x1C * dungeon, a bit a room)
    int Room = -1, LinkFloor = -1, BossFloor = -1;   // The floors: indices in Floors
    float X0 = 0.0F, Y0 = 0.0F, X1 = 0.0F, Y1 = 0.0F;   // All its floors' pieces' bounds (page pixels)
};

struct Snapshot {
    Randomizer::Tracker Shuffle;
    uint32_t Trades[2] = {};   // The trade items he owns: the adult's (slot 22), the child's (slot 23)
    bool Child = false;
    int Health = 0, HealthCap = 0, Rupees = 0, Skulltulas = 0, Scene = -1, SmallKeys = -1;
    int ItemsAt = -1;     // The save's index for this place's keys, map, compass and boss key (a lair: its dungeon's)
    DungeonMap Dmap;
    uint8_t Songs[12][9] = {};   // The songs' buttons (kSongButtons)
    uint8_t SongPlayback[12][20][8] = {};   // Their playback (kSongPlayback)
    uint32_t Quest = 0, Upgrades = 0;
    uint16_t Owned = 0, Worn = 0;
    uint8_t DungeonItems = 0;
    uint8_t Magic = 0, MagicLevel = 0;
    int Area = -1;          // The world map's area (save +0x15AE)
    uint32_t Visited = 0;   // The areas visited (save +0xF50, a bit an area)
    uint8_t Gs[24] = {};    // The Gold Skulltulas' flags (save +0xEB4)
    // The Items page: the game's 24 slots (save +0x8C: the item in each, 0xFF none), the counts of those with one
    // (save +0xA6 + slot; -1 none) and their bags' sizes (the game's tables, as the item wheel reads them)
    uint8_t Inventory[24] = {};
    int Ammo[24] = {}, Capacity[24] = {};
};

DungeonMap ReadDungeonMap(oot3d::recomp::a32::MemoryBus& memory, int scene, uint32_t play) {
    DungeonMap m;
    const int dungeon = scene >= 0 && scene <= 9 ? scene : scene >= 0x11 && scene <= 0x18 ? scene - 0x11 : -1;
    if (dungeon < 0) return m;
    m.Dungeon = dungeon, m.Lair = scene >= 0x11;
    const auto u32 = [&](uint32_t at) {
        uint32_t value = 0U;
        return at != 0U && memory.Read32(at, &value) ? value : 0U;
    };
    const auto f32 = [&](uint32_t at) {
        const uint32_t bits = u32(at);
        float value = 0.0F;
        std::memcpy(&value, &bits, sizeof value);
        return value;
    };
    const auto s16 = [&](uint32_t at) {
        uint16_t value = 0xFFFFU;
        (void)memory.Read16(at, &value);
        return static_cast<int>(static_cast<int16_t>(value));
    };
    const auto row = [&](uint32_t r) { return u32(kDmapTables + r * 0x28U + static_cast<uint32_t>(dungeon) * 4U); };
    const uint32_t paths = row(11U), counts = row(10U);
    bool any = false;
    for (uint32_t slot = 0; slot < 8U; ++slot) {
        const uint32_t path = paths != 0U ? u32(paths + slot * 4U) : 0U;
        if (path == 0U) continue;
        std::string text;
        for (uint32_t at = path; text.size() < 96U; at += 2U) {
            uint16_t c = 0U;
            if (!memory.Read16(at, &c) || c == 0U) break;
            text.push_back(c < 0x80U ? static_cast<char>(c) : '?');
        }
        std::string stem = text.substr(text.find_last_of('/') == std::string::npos ? 0U : text.find_last_of('/') + 1U);
        if (stem.size() > 5U && stem.compare(stem.size() - 5U, 5U, ".ctxb") == 0) stem.resize(stem.size() - 5U);
        DmapFloor floor;
        floor.Slot = static_cast<int>(slot);
        // The floor's sign from its stem's end: ..._f3, ..._b1
        const size_t mark = stem.find_last_of('_');
        const int number = mark != std::string::npos && mark + 2U < stem.size() + 1U ? std::atoi(stem.c_str() + mark + 2U) : 0;
        const char kind = mark != std::string::npos && mark + 1U < stem.size() ? stem[mark + 1U] : '?';
        if (number < 1 || number > 5 || (kind != 'f' && kind != 'b')) continue;
        floor.Label = kind == 'f' ? 5 - number : 4 + number;
        floor.Name = kind == 'f' ? std::to_string(number) + "F" : "B" + std::to_string(number);
        uint32_t tw = 0U, th = 0U;
        const char* texture = VrDungeonFloorTexture(stem, &tw, &th);
        if (texture == nullptr) {
            std::fprintf(stderr, "TRIAEVUM_VR pause panel: the dungeon map's floor %s has no picture\n", stem.c_str());
            continue;
        }
        floor.Texture = texture, floor.TexW = static_cast<float>(tw), floor.TexH = static_cast<float>(th);
        const int count = static_cast<int>(u32(counts + slot * 4U));
        uint32_t arrays[6];
        for (uint32_t r = 0; r < 6U; ++r) arrays[r] = u32(row(2U + r) + slot * 4U);
        if (count <= 0 || count > 14 || std::find(std::begin(arrays), std::end(arrays), 0U) != std::end(arrays)) continue;
        for (int piece = 0; piece < count; ++piece) {
            const uint32_t at = static_cast<uint32_t>(piece) * 4U;
            DmapPiece p{f32(arrays[0] + at), f32(arrays[1] + at), f32(arrays[2] + at), f32(arrays[3] + at),
                        f32(arrays[4] + at), f32(arrays[5] + at),
                        s16(kDmapRooms + static_cast<uint32_t>(dungeon) * 0xE0U + slot * 0x1CU + at / 2U)};
            if (!(p.W > 0.0F && p.H > 0.0F && p.W < 512.0F && p.H < 512.0F)) continue;
            if (!any) m.X0 = p.X, m.Y0 = p.Y, m.X1 = p.X + p.W, m.Y1 = p.Y + p.H, any = true;
            m.X0 = std::min(m.X0, p.X), m.Y0 = std::min(m.Y0, p.Y);
            m.X1 = std::max(m.X1, p.X + p.W), m.Y1 = std::max(m.Y1, p.Y + p.H);
            floor.Pieces.push_back(p);
        }
        if (!floor.Pieces.empty()) m.Floors.push_back(std::move(floor));
    }
    const auto floorOf = [&](int room, int slot) {
        for (size_t index = 0; index < m.Floors.size(); ++index)
            if ((slot < 0 || m.Floors[index].Slot == slot) && m.Floors[index].Has(room)) return static_cast<int>(index);
        return -1;
    };
    const int bossRoom = dungeon < 8 ? s16(kDmapBossRooms + static_cast<uint32_t>(dungeon) * 6U) : -1;
    m.BossFloor = bossRoom >= 0 ? floorOf(bossRoom, -1) : -1;
    uint8_t room = 0xFFU;
    if (play != 0U) (void)memory.Read8(play + 0x4C30U, &room);
    const int gameSlot = s16(u32(kGameContext) + 0xF50U);
    if (m.Lair) {
        m.Room = bossRoom, m.LinkFloor = m.BossFloor;
    } else {
        m.Room = static_cast<int8_t>(room);
        m.LinkFloor = floorOf(m.Room, gameSlot);
        if (m.LinkFloor < 0) m.LinkFloor = floorOf(m.Room, -1);
    }
    (void)memory.Read32(kSave + 0x100U + 0x1CU * static_cast<uint32_t>(dungeon), &m.Entered);
    uint16_t mapIndex = 0xFFFFU;
    (void)memory.Read16(kSave + 0x1592U, &mapIndex);
    std::fprintf(stderr, "TRIAEVUM_VR pause panel: dungeon map %d: %zu floors, room %d, Link's floor %d (the game's slot %d), "
                 "boss floor %d, rooms entered %08X, the save's map %d\n", dungeon, m.Floors.size(), m.Room, m.LinkFloor,
                 gameSlot, m.BossFloor, m.Entered, static_cast<int16_t>(mapIndex));
    return m;
}

Snapshot ReadSnapshot(oot3d::recomp::a32::MemoryBus& memory) {
    Snapshot s;
    uint32_t age = 0;
    uint16_t health = 0, cap = 0, rupees = 0, skulls = 0;
    (void)memory.Read32(kSave + 0x04U, &age);
    s.Child = age != 0U;
    (void)memory.Read16(kSave + 0x42U, &cap);
    (void)memory.Read16(kSave + 0x44U, &health);
    (void)memory.Read16(kSave + 0x48U, &rupees);
    (void)memory.Read16(kSave + 0xE8U, &skulls);
    (void)memory.Read8(kSave + 0x46U, &s.MagicLevel);
    (void)memory.Read8(kSave + 0x47U, &s.Magic);
    s.Health = static_cast<int16_t>(health), s.HealthCap = static_cast<int16_t>(cap);
    s.Rupees = static_cast<int16_t>(rupees), s.Skulltulas = static_cast<int16_t>(skulls);
    (void)memory.Read32(kSave + 0xBCU, &s.Quest);
    (void)memory.Read32(kSave + 0xB8U, &s.Upgrades);
    (void)memory.Read16(kSave + 0xB6U, &s.Owned);
    (void)memory.Read16(kSave + 0x8AU, &s.Worn);
    uint16_t area = 0xFFFFU;
    (void)memory.Read16(kSave + 0x15AEU, &area);
    s.Area = static_cast<int16_t>(area);
    (void)memory.Read32(kSave + 0xF50U, &s.Visited);
    for (uint32_t index = 0; index < 24U; ++index) (void)memory.Read8(kSave + 0xEB4U + index, &s.Gs[index]);
    for (uint32_t slot = 0; slot < 24U; ++slot) {
        s.Inventory[slot] = 0xFFU, s.Ammo[slot] = -1, s.Capacity[slot] = 0;
        (void)memory.Read8(kSave + 0x8CU + slot, &s.Inventory[slot]);
    }
    // The counted items by slot: the upgrade that sets the bag's size - the shifts u8 at 0x53CB1C, the sizes
    // u16[8][4] at 0x53CBE4 - or a fixed size: Bombchus 50, Magic Beans 10
    static constexpr int kStock[7][3] = {{0, 6, 0}, {1, 7, 0}, {2, 1, 0}, {3, 0, 0}, {6, 5, 0}, {8, -1, 50}, {14, -1, 10}};
    for (const auto& stock : kStock) {
        uint8_t count = 0U, shift = 0U;
        uint16_t size = 0U;
        if (!memory.Read8(kSave + 0xA6U + static_cast<uint32_t>(stock[0]), &count)) continue;
        s.Ammo[stock[0]] = std::max(0, static_cast<int>(static_cast<int8_t>(count)));
        s.Capacity[stock[0]] = stock[2];
        if (stock[1] >= 0 && memory.Read8(0x0053CB1CU + static_cast<uint32_t>(stock[1]), &shift) && shift < 30U) {
            const uint32_t level = std::min((s.Upgrades >> shift) & 7U, 3U);
            if (memory.Read16(0x0053CBE4U + (static_cast<uint32_t>(stock[1]) * 4U + level) * 2U, &size)) s.Capacity[stock[0]] = size;
        }
    }
    uint32_t play = 0U;
    uint8_t kind = 0U;
    uint16_t scene = 0U;
    if (memory.Read32(kPlayPointer, &play) && play != 0U && memory.Read8(play + 0x100U, &kind) && kind == 3U &&
        memory.Read16(play + 0x104U, &scene))
        s.Scene = scene;
    // A dungeon's own keys, map, compass and boss key; a boss's lair 0x11..0x18 its dungeon's
    // Ganon's Tower's and Ganon's Castle's collapses 0x0E, 0x0F none
    s.ItemsAt = s.Scene >= 0 && s.Scene < 0x11 ? s.Scene : s.Scene >= 0x11 && s.Scene <= 0x18 ? s.Scene - 0x11 : -1;
    if (s.Scene == 0x0E || s.Scene == 0x0F) s.ItemsAt = -1;
    if (s.ItemsAt >= 0) {
        uint8_t keys = 0xFFU;
        (void)memory.Read8(kSave + 0xD4U + static_cast<uint32_t>(s.ItemsAt), &keys);
        s.SmallKeys = static_cast<int8_t>(keys);
        (void)memory.Read8(kSave + 0xC0U + static_cast<uint32_t>(s.ItemsAt), &s.DungeonItems);
    }
    if (s.Scene >= 0) s.Dmap = ReadDungeonMap(memory, s.Scene, play);
    if constexpr (Randomizer::Enabled) {
        if (s.Scene >= 0) s.Shuffle = Randomizer::ReadTracker(memory, play, s.Scene);
        if (s.Shuffle.Seed && s.Shuffle.Rules.Full()) Randomizer::Hands.Count(memory, s.Shuffle);
        for (unsigned i = 0; i < 2; ++i) s.Trades[i] = Randomizer::Hands.Owned(memory, 22 + i);
    }
    for (uint32_t song = 0; song < 12U; ++song)
        for (uint32_t at = 0; at < 9U; ++at) (void)memory.Read8(kSongButtons + song * 9U + at, &s.Songs[song][at]);
    for (uint32_t song = 0; song < 12U; ++song)
        for (uint32_t at = 0; at < 160U; ++at)
            (void)memory.Read8(kSongPlayback + song * 160U + at, &s.SongPlayback[song][at / 8U][at % 8U]);
    uint16_t mapIndex = 0xFFFFU;   // The save's +0x1592: the game's own index for its keys
    (void)memory.Read16(kSave + 0x1592U, &mapIndex);
    std::fprintf(stderr, "TRIAEVUM_VR pause panel: scene %d (%s), %s, hearts %d/%d, rupees %d, quest %08X, upgrades %08X, "
                 "keys index %d (the save's %d): %d keys, items %02X, magic %u of level %u\n", s.Scene, s.Scene >= 0 ? "play" : "none",
                 s.Child ? "child" : "adult", s.Health, s.HealthCap, s.Rupees, s.Quest, s.Upgrades, s.ItemsAt,
                 static_cast<int16_t>(mapIndex), s.SmallKeys, s.DungeonItems, s.Magic, s.MagicLevel);
    return s;
}

// ---- names --------------------------------------------------------------------------------------
const char* ItemName(int item) {
    switch (item) {
    case 0x00: return "Deku Stick";
    case 0x01: return "Deku Nut";
    case 0x3B: return "Kokiri Sword";
    case 0x3C: return "Master Sword";
    case 0x3D: return "Biggoron's Sword";
    case 0x3E: return "Deku Shield";
    case 0x3F: return "Hylian Shield";
    case 0x40: return "Mirror Shield";
    case 0x41: return "Kokiri Tunic";
    case 0x42: return "Goron Tunic";
    case 0x43: return "Zora Tunic";
    case 0x44: return "Kokiri Boots";
    case 0x45: return "Iron Boots";
    case 0x46: return "Hover Boots";
    case 0x47: return "Bullet Bag (30)";
    case 0x48: return "Bullet Bag (40)";
    case 0x49: return "Bullet Bag (50)";
    case 0x4A: return "Quiver (30)";
    case 0x4B: return "Big Quiver (40)";
    case 0x4C: return "Biggest Quiver (50)";
    case 0x4D: return "Bomb Bag (20)";
    case 0x4E: return "Big Bomb Bag (30)";
    case 0x4F: return "Biggest Bomb Bag (40)";
    case 0x50: return "Goron's Bracelet";
    case 0x51: return "Silver Gauntlets";
    case 0x52: return "Golden Gauntlets";
    case 0x53: return "Silver Scale";
    case 0x54: return "Golden Scale";
    case 0x55: return "Giant's Knife";
    case 0x56: return "Adult's Wallet";
    case 0x57: return "Giant's Wallet";
    case 0x5A: return "Minuet of Forest";
    case 0x5B: return "Bolero of Fire";
    case 0x5C: return "Serenade of Water";
    case 0x5D: return "Requiem of Spirit";
    case 0x5E: return "Nocturne of Shadow";
    case 0x5F: return "Prelude of Light";
    case 0x60: return "Zelda's Lullaby";
    case 0x61: return "Epona's Song";
    case 0x62: return "Saria's Song";
    case 0x63: return "Sun's Song";
    case 0x64: return "Song of Time";
    case 0x65: return "Song of Storms";
    case 0x66: return "Forest Medallion";
    case 0x67: return "Fire Medallion";
    case 0x68: return "Water Medallion";
    case 0x69: return "Spirit Medallion";
    case 0x6A: return "Shadow Medallion";
    case 0x6B: return "Light Medallion";
    case 0x6C: return "Kokiri's Emerald";
    case 0x6D: return "Goron's Ruby";
    case 0x6E: return "Zora's Sapphire";
    case 0x6F: return "Stone of Agony";
    case 0x70: return "Gerudo's Card";
    case 0x71: return "Gold Skulltula Tokens";
    case 0x72: return "Heart Container";
    case 0x73: return "Pieces of Heart";
    case 0x74: return "Boss Key";
    case 0x75: return "Compass";
    case 0x76: return "Dungeon Map";
    case 0x77: return "Small Keys";
    default: return "";
    }
}

// The game's own text (SetVrPauseMessages): message 0x700 + item, the pause screen's name and
// description - "7F04 7F1D <colour> NAME 7F1D 00 7F1C 7F02 10 line 7F1C 7F02 10 line 7F05 7F06 00 7F00";
// a song's name 0x9AD + its ocarina order (no description)
std::map<uint32_t, std::string> gMessages;

struct Parsed {
    std::string Name, Description;
};

Parsed ParseMessage(const std::string& raw) {
    Parsed result;
    std::string* into = &result.Description;
    bool sawName = false, afterBreak = false;
    std::string plain;   // A message with no coloured name: all its text
    for (size_t i = 0; i < raw.size();) {
        const auto c = static_cast<uint8_t>(raw[i]);
        if (c != 0x7FU) {
            if (afterBreak || into == &result.Name) into->push_back(raw[i]);
            plain.push_back(raw[i]);
            ++i;
            continue;
        }
        if (i + 1 >= raw.size()) break;
        const auto code = static_cast<uint8_t>(raw[i + 1]);
        uint8_t argument = i + 2 < raw.size() ? static_cast<uint8_t>(raw[i + 2]) : 0U;
        i += 2;
        if (code == 0x00U) break;
        switch (code) {
        case 0x02: case 0x03: case 0x06: case 0x08: case 0x0A: case 0x0F: case 0x10: case 0x23: case 0x24: case 0x25:
        case 0x26: ++i; break;
        case 0x1D:
            ++i;
            if (!sawName && argument != 0U) sawName = true, into = &result.Name;
            else if (into == &result.Name && argument == 0U) into = &result.Description;
            break;
        case 0x1C: case 0x01:
            if (afterBreak && !result.Description.empty() && result.Description.back() != ' ') result.Description.push_back(' ');
            afterBreak = true;
            plain.push_back(' ');
            break;
        default: break;
        }
    }
    const auto trim = [](std::string& s) {
        while (!s.empty() && s.back() == ' ') s.pop_back();
        while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    };
    if (!sawName) result.Name = plain, result.Description.clear();
    trim(result.Name);
    trim(result.Description);
    return result;
}

Parsed GameText(int item) {
    uint32_t id = 0x700U + static_cast<uint32_t>(item);
    if (item >= 0x5A && item <= 0x65) id = 0x9ADU + static_cast<uint32_t>((item - 0x5A + 6) % 12);
    if (item == 0x3D) id = 0x77BU;   // Biggoron's Sword: 0x73D is the Giant's Knife
    const auto found = gMessages.find(id);
    if (found == gMessages.end()) return {};
    return ParseMessage(found->second);
}

std::string Name(int item) {
    auto text = GameText(item).Name;
    return text.empty() ? std::string(ItemName(item)) : text;
}

std::string Description(int item) { return GameText(item).Description; }

// A scene's name. The scenes' numbers are the N64 game's order, as the game's own entrance table gives them (EUR
// code.bin 0x543BB8, 4 bytes an entrance: the scene, the spawn; 0x00BB Link's House -> 0x34, 0x0053 the Temple of
// Time -> 0x43), the indoor ones' wording the game's own signs' where it has one ("House of the Twins", "Bazaar")
std::string SceneName(int scene) {
    switch (scene) {
    case 0x00: return "Inside the Deku Tree";
    case 0x01: return "Dodongo's Cavern";
    case 0x02: return "Inside Jabu-Jabu's Belly";
    case 0x03: return "Forest Temple";
    case 0x04: return "Fire Temple";
    case 0x05: return "Water Temple";
    case 0x06: return "Spirit Temple";
    case 0x07: return "Shadow Temple";
    case 0x08: return "Bottom of the Well";
    case 0x09: return "Ice Cavern";
    case 0x0A: return "Ganon's Tower";
    case 0x0B: return "Gerudo Training Ground";
    case 0x0C: return "Thieves' Hideout";
    case 0x0D: return "Inside Ganon's Castle";
    case 0x0E: return "Ganon's Tower (collapsing)";
    case 0x0F: return "Ganon's Castle (collapsing)";
    case 0x10: return "Treasure Chest Shop";
    case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17: case 0x18: return "Boss's Lair";
    case 0x19: return "Ganondorf's Lair";
    case 0x1A: return "Ganon's Tower (outside, collapsing)";
    case 0x1B: case 0x1C: case 0x1D: return "Market Entrance";
    case 0x1E: case 0x1F: return "Back Alley";
    case 0x20: case 0x21: case 0x22: return "Market";
    case 0x23: case 0x24: case 0x25: return "Temple of Time (outside)";
    case 0x26: return "House of the Know-It-All Brothers";
    case 0x27: return "House of the Twins";
    case 0x28: return "House of the Great Mido";
    case 0x29: return "Saria's House";
    case 0x2A: return "Carpenter Boss's House";
    case 0x2B: return "Back Alley House";
    case 0x2C: return "Bazaar";
    case 0x2D: return "Kokiri Shop";
    case 0x2E: return "Goron Shop";
    case 0x2F: return "Zora Shop";
    case 0x30: case 0x31: return "Potion Shop";   // Kakariko's, the Market's
    case 0x32: return "Bombchu Shop";
    case 0x33: return "Happy Mask Shop";
    case 0x34: return "Link's House";
    case 0x35: return "Back Alley House";
    case 0x36: return "Stable";
    case 0x37: return "Impa's House";
    case 0x38: return "Lakeside Laboratory";
    case 0x39: return "Carpenters' Tent";
    case 0x3A: return "Gravekeeper's Hut";
    case 0x3B: case 0x3D: return "Great Fairy's Fountain";
    case 0x3C: return "Fairy's Fountain";
    case 0x3E: return "Grotto";
    case 0x3F: case 0x40: return "Grave";
    case 0x41: return "Royal Family's Tomb";
    case 0x42: return "Shooting Gallery";
    case 0x43: return "Temple of Time";
    case 0x44: return "Chamber of Sages";
    case 0x45: case 0x46: return "Castle Hedge Maze";
    case 0x48: return VrTrialsHoldRooms() ? "Cave of Trials" : "Dampe's Grave and Windmill";
    case 0x49: return "Fishing Pond";
    case 0x4A: return "Castle Courtyard";
    case 0x4B: return "Bombchu Bowling Alley";
    case 0x4C: return "Ranch House and Silo";
    case 0x4D: return "Guard House";
    case 0x4E: return "Granny's Potion Shop";
    case 0x4F: return "Ganon's Battle Arena";
    case 0x50: return "House of Skulltula";
    case 0x51: return "Hyrule Field";
    case 0x52: return "Kakariko Village";
    case 0x53: return "Graveyard";
    case 0x54: return "Zora's River";
    case 0x55: return "Kokiri Forest";
    case 0x56: return "Sacred Forest Meadow";
    case 0x57: return "Lake Hylia";
    case 0x58: return "Zora's Domain";
    case 0x59: return "Zora's Fountain";
    case 0x5A: return "Gerudo Valley";
    case 0x5B: return "Lost Woods";
    case 0x5C: return "Desert Colossus";
    case 0x5D: return "Gerudo's Fortress";
    case 0x5E: return "Haunted Wasteland";
    case 0x5F: return "Hyrule Castle";
    case 0x60: return "Death Mountain Trail";
    case 0x61: return "Death Mountain Crater";
    case 0x62: return "Goron City";
    case 0x63: return "Lon Lon Ranch";
    case 0x64: return "Outside Ganon's Castle";
    default: return "Hyrule";
    }
}

// ---- state --------------------------------------------------------------------------------------
enum Tab : int { kTabGame = 0, kTabMap, kTabQuest, kTabItems, kTabSettings, kTabHelp, kTabCount };
const char* const kTabNames[kTabCount] = {"Game", "Map", "Quest Status", "Items", "Settings", "How to play"};

// What a hit area is: a button, a tab, an icon (its item), an option row
enum : int {
    kHitSave = 1, kHitContinue, kHitQuit, kHitRecentre, kHitQuitYes, kHitQuitNo, kHitMapDungeon, kHitMapHyrule,
    kHitBossBattle, kHitBossBack, kHitBossContinue, kHitBossTryAgain, kHitBossQuit, kHitBossList,
    kHitGameOverYes, kHitGameOverNo,
    kHitTracker, kHitTrackerBack, kHitHint, kHitTrackerPage, kHitHideHint, kHitReturnChild,
    // Settings: a question's two buttons, the scroll bar (its thumb held and dragged), the switch for the advanced
    // rows, a category's stone (+ category), a row (+ row * 4: + 0 the row, + 1 its -, + 2 its +, + 3 its slider's
    // track), a choice's value (+ row * 16 + value)
    kHitSetConfirm = 40, kHitSetCancel, kHitSetTrack, kHitSetAdvanced, kHitSetReset, kHitSetRestart,
    kHitSetPage = 60,
    kHitSetFile = 70,   // + 0..2: the file tabs (File 1..3 of the bank shown, oot3d_vr_file_settings.h)
    kHitSetRow = 4000,
    kHitOptionsDone = 20000,   // Options on their own (OpenVrOptionsPanel): Done (past the segments)
    kHitSetSegment = 6000,
    kHitHelpTopic = 80,   // + topic (How to play)
    kHitBossPlaque = 800,   // + entry
    kHitTab = 100,        // + tab
    kHitItem = 1000,      // + item id (Quest Status, Map)
    kHitInventory = 2000, // + slot (Items)
};

struct Hit {
    float X, Y, W, H;
    int Id;
};

enum class SaveState : uint8_t { None, Saving, Saved, Failed };

struct State {
    bool Open = false, Request = false;
    int Tab = kTabGame;
    Snapshot Save;
    std::vector<Hit> Hits;       // The last picture's
    int Hover = 0;               // The hit under the pointer
    int Shown = 0;               // Quest Status: the item whose details are shown (pointed at, or chosen)
    bool WasPressed = true, WasBack = true, WasTabPrevious = true, WasTabNext = true;
    SaveState Saving = SaveState::None;
    std::string SaveText;
    bool QuitArmed = false;   // Quit to title chosen: its question is up
    bool TrackerOpen = false;
    bool ChildArmed = false;
    unsigned TrackerPage = 0;
    int Hint = -1;
    int ItemSlot = -1;        // Items: the slot whose details are shown (chosen; the one pointed at comes first)
    int Frames = 0;   // Since it opened (TRIAEVUM_VR_TEST_PAUSE)
    bool MapHyrule = false;   // In a dungeon: Hyrule's map shown instead of the dungeon's
    int MapPoint = -1;        // The Hyrule map's point chosen
    int MapFloor = 0;         // The dungeon map's floor shown: an index in Save.Dmap.Floors
    VrPanelMode Mode = VrPanelMode::Pause;
    VrBossChallenge Boss;     // The Boss Challenge's modes
    int BossSel = -1;
    VrGameOverQuestion GameOver = VrGameOverQuestion::None;   // The game over's question shown (GameOver mode)
    int GameOverFrames = 0;   // Since that question came up: its buttons take a press only once it has faded in
    // Settings: the open category (a page of the VR menu's own document, SetVrPauseSettingsMenu), the row whose
    // "About" is shown (-3 none yet)
    int SettingsFocus = -3;
    int HelpTopic = 0;   // How to play's topic
    int SettingsPage = 0;
    size_t SettingsTop = 0, SettingsShown = 0;   // The rows scroll by whole rows: the first shown, how many fit
    // The scroll bar as last drawn - its track and thumb on the canvas - and its thumb held: the pointer's
    // height on the thumb where it was taken
    float TrackY = 0.0F, TrackH = 0.0F, ThumbY = 0.0F, ThumbH = 0.0F;
    bool Dragging = false;
    float DragGrab = 0.0F;
    // A slider held: its row, its track's left end and width on the canvas
    int SliderRow = -1;
    float SliderX = 0.0F, SliderW = 0.0F;
    std::string SettingsStatus;                  // A change's outcome, shown a while in the help line
    bool SettingsError = false;
    std::chrono::steady_clock::time_point SettingsStatusAt;
    bool WasLeft = true, WasRight = true;
    // Settings: the grip presses so far on the rail's Graphics stone (DeveloperKnock)
    int DeveloperKnocks = 0;
    std::chrono::steady_clock::time_point DeveloperKnockAt;
} g;
Menu::Model* gSettingsMenu = nullptr;
std::function<bool(std::string*)> gRestartGame;   // SetVrPauseRestart
std::function<void()> gDeveloperUnlock;           // SetVrPauseDeveloperUnlock

// ---- drawing ------------------------------------------------------------------------------------
// Spaced: a box's edge is its layer, its fill the next
enum : uint32_t { kLPanel = 0, kLCard = 2, kLRaise = 4, kLHover = 6, kLIcon = 8, kLText = 10 };

UiColor Hex(uint32_t rgb, float alpha = 1.0F) {
    return {static_cast<float>((rgb >> 16) & 255U) / 255.0F, static_cast<float>((rgb >> 8) & 255U) / 255.0F,
            static_cast<float>(rgb & 255U) / 255.0F, alpha};
}
// The file select's stone: dark brown text on the cream slabs, light on the carved backdrop, white with a dark
// outline on the coloured stones
constexpr uint32_t kText = 0x3D2A14, kMute = 0x6D5330, kGold = 0xB07A10, kGreen = 0x2E8A40, kRed = 0xA8322C,
                   kCyan = 0x2FB8D8, kDark = 0x14181A, kLight = 0xEFE2C4, kOutline = 0x1A2436;

UiPrimitive Solid(UiColor color, uint32_t layer) {
    UiPrimitive p;
    p.subsystem = oot3d::ui::UiSubsystem::GameplayHud;
    p.role = oot3d::ui::UiPrimitiveRole::PauseBackground;
    p.color = color;
    p.layer = layer;
    return p;
}

void Fill(std::vector<UiPrimitive>& out, float x, float y, float w, float h, UiColor color, uint32_t layer) {
    if (w <= 0.0F || h <= 0.0F || color.alpha <= 0.0F) return;
    auto p = Solid(color, layer);
    p.destination = {x, y, w, h};
    out.push_back(std::move(p));
}

void Arc(std::vector<UiPrimitive>& out, float cx, float cy, float r, float from, UiColor color, uint32_t layer) {
    constexpr int kSegments = 6;
    constexpr float kQuarter = 1.5707963F;
    for (int i = 0; i < kSegments; ++i) {
        const float a0 = from + kQuarter * static_cast<float>(i) / kSegments;
        const float a1 = from + kQuarter * static_cast<float>(i + 1) / kSegments;
        const UiVertex c{cx, cy, 0.0F, 0.0F}, p0{cx + r * std::cos(a0), cy + r * std::sin(a0), 0.0F, 0.0F},
            p1{cx + r * std::cos(a1), cy + r * std::sin(a1), 0.0F, 0.0F};
        auto p = Solid(color, layer);
        p.destination = {cx - r, cy - r, 2.0F * r, 2.0F * r};
        p.corners = std::array<UiVertex, 4>{c, p0, p1, p1};
        out.push_back(std::move(p));
    }
}

void Round(std::vector<UiPrimitive>& out, float x, float y, float w, float h, float r, UiColor color, uint32_t layer) {
    if (w <= 0.0F || h <= 0.0F || color.alpha <= 0.0F) return;
    r = std::max(0.0F, std::min({r, w * 0.5F, h * 0.5F}));
    constexpr float kPi = 3.14159265F;
    Fill(out, x + r, y, w - 2.0F * r, h, color, layer);
    Fill(out, x, y + r, r, h - 2.0F * r, color, layer);
    Fill(out, x + w - r, y + r, r, h - 2.0F * r, color, layer);
    Arc(out, x + r, y + r, r, kPi, color, layer);
    Arc(out, x + w - r, y + r, r, 1.5F * kPi, color, layer);
    Arc(out, x + w - r, y + h - r, r, 0.0F, color, layer);
    Arc(out, x + r, y + h - r, r, 0.5F * kPi, color, layer);
}

// A rounded box with an edge (`edge` wide, a layer below)
void Box(std::vector<UiPrimitive>& out, float x, float y, float w, float h, float r, UiColor fill, uint32_t layer,
         UiColor edge = {}, float edgeWidth = 0.0F) {
    if (edgeWidth > 0.0F && edge.alpha > 0.0F) {
        Round(out, x, y, w, h, r, edge, layer);
        Round(out, x + edgeWidth, y + edgeWidth, w - 2.0F * edgeWidth, h - 2.0F * edgeWidth,
              std::max(0.0F, r - edgeWidth), fill, layer + 1U);
        return;
    }
    Round(out, x, y, w, h, r, fill, layer);
}

// A stone (oot3d_vr_stone.h) at x, y, w, h: 9-slice - its corners kept square, its edges stretched along, its
// middle both ways; `edge` canvas units for the texture's slice
void Stone(std::vector<UiPrimitive>& out, VrStone stone, float x, float y, float w, float h, uint32_t layer,
           float edge = 0.0F) {
    const auto& t = VrStoneTextureOf(stone);
    const float tw = static_cast<float>(t.Width), th = static_cast<float>(t.Height), s = t.Slice;
    if (edge <= 0.0F) edge = std::min(h * 0.28F, t.Height == t.Width ? 9.0F : 11.0F);
    edge = std::min({edge, w * 0.5F, h * 0.5F});
    const float xs[4] = {x, x + edge, x + w - edge, x + w}, ys[4] = {y, y + edge, y + h - edge, y + h};
    // The middle and the edges cut from the texture's middle at the corners' own scale - the marble keeps its
    // grain - stretched only where the stone is longer than the texture
    const float perUnit = s / edge;
    const float midU = std::min(tw - 2.0F * s, (w - 2.0F * edge) * perUnit), midV = std::min(th - 2.0F * s, (h - 2.0F * edge) * perUnit);
    const float u0 = (tw - midU) * 0.5F, v0 = (th - midV) * 0.5F;
    // Each column's and row's span of the texture: the corners its corners, the middle the crop
    const float uSpan[3][2] = {{0.0F, s}, {u0, u0 + midU}, {tw - s, tw}};
    const float vSpan[3][2] = {{0.0F, s}, {v0, v0 + midV}, {th - s, th}};
    oot3d::ui::UiTextureIdentity identity{0U, 0U, t.Name};
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) {
            if (xs[col + 1] <= xs[col] || ys[row + 1] <= ys[row]) continue;
            UiPrimitive p;
            p.subsystem = oot3d::ui::UiSubsystem::GameplayHud;
            p.role = oot3d::ui::UiPrimitiveRole::AssignedItem;
            p.color = {1.0F, 1.0F, 1.0F, 1.0F};
            p.layer = layer;
            p.texture = identity;
            p.destination = {xs[col], ys[row], xs[col + 1] - xs[col], ys[row + 1] - ys[row]};
            p.uv = {uSpan[col][0] / tw, vSpan[row][0] / th, (uSpan[col][1] - uSpan[col][0]) / tw,
                    (vSpan[row][1] - vSpan[row][0]) / th};
            out.push_back(std::move(p));
        }
}

void Circle(std::vector<UiPrimitive>& out, float cx, float cy, float r, UiColor color, uint32_t layer) {
    Round(out, cx - r, cy - r, 2.0F * r, 2.0F * r, r, color, layer);
}

// Text: `mid` the line's middle
float Text(std::vector<UiPrimitive>& out, float x, float mid, float size, uint32_t rgb, const std::string& text,
           Menu::TextAlign align = Menu::TextAlign::Left, bool heading = false, float alpha = 1.0F, bool upper = false) {
    Menu::TextStyle style{heading ? Menu::FontStyle::Heading : Menu::FontStyle::Body, size, Hex(rgb, alpha), align, upper,
                          kLText};
    return Menu::AppendText(out, style, x, mid + size * 0.36F, text);
}

float Measure(float size, const std::string& text, bool heading = false) {
    return Menu::MeasureText(heading ? Menu::FontStyle::Heading : Menu::FontStyle::Body, size, text);
}

// An item's icon from the pause screens' atlas, `side` across, centred; `dim` darkened
void Icon(std::vector<UiPrimitive>& out, const std::optional<oot3d::ui::UiTextureIdentity>& icons, int item, float cx,
          float cy, float side, bool dim = false) {
    if (!icons.has_value() || item < 0) return;
    const auto* region = oot3d::ui::Oot3dItemIconAtlasRegion(static_cast<oot3d::ui::ItemId>(item));
    if (region == nullptr || !region->IsDrawable()) return;
    auto p = Solid(dim ? UiColor{0.30F, 0.32F, 0.34F, 0.55F} : UiColor{1.0F, 1.0F, 1.0F, 1.0F}, kLIcon);
    p.role = oot3d::ui::UiPrimitiveRole::AssignedItem;
    p.texture = *icons;
    p.destination = {cx - side * 0.5F, cy - side * 0.5F, side, side};
    constexpr float kW = oot3d::ui::kOot3dItemIconAtlasWidth, kH = oot3d::ui::kOot3dItemIconAtlasHeight;
    p.uv = {region->rect.x / kW, region->rect.y / kH, region->rect.width / kW, region->rect.height / kH};
    out.push_back(std::move(p));
}

// A song's plaque from the Ocarina page's parts (menu_okarina_parts00, 512 x 256: 64 x 36 each on a 64 x 40
// grid, the staff with its song's sign), `w` wide, centred
std::optional<oot3d::ui::UiTextureIdentity> gSongs;

void SongPlaque(std::vector<UiPrimitive>& out, int item, float cx, float cy, float w, bool dim = false) {
    if (!gSongs.has_value() || item < 0x5A || item > 0x65) return;
    // (column, row) by song: Minuet .. Storms
    static constexpr int kCell[12][2] = {{1, 2}, {1, 3}, {2, 0}, {2, 1}, {2, 2}, {2, 3},
                                         {0, 0}, {0, 1}, {0, 2}, {1, 0}, {0, 3}, {1, 1}};
    const auto& cell = kCell[item - 0x5A];
    const float h = w * 36.0F / 64.0F;
    auto p = Solid(dim ? UiColor{0.30F, 0.32F, 0.34F, 0.5F} : UiColor{1.0F, 1.0F, 1.0F, 1.0F}, kLIcon);
    p.role = oot3d::ui::UiPrimitiveRole::AssignedItem;
    p.texture = *gSongs;
    p.destination = {cx - w * 0.5F, cy - h * 0.5F, w, h};
    p.uv = {static_cast<float>(cell[0]) * 64.0F / 512.0F, static_cast<float>(cell[1]) * 40.0F / 256.0F, 64.0F / 512.0F,
            36.0F / 256.0F};
    out.push_back(std::move(p));
}

std::vector<VrPauseSound> gSounds;
void Sound(VrPauseSound sound) { gSounds.push_back(sound); }
// Something that would close the panel or quit, refused while a save is being written: the Error sound
void RefuseWhileSaving(const char* what) {
    Sound(VrPauseSound::Error);
    std::fprintf(stderr, "TRIAEVUM_VR pause panel: %s refused: the save is being written\n", what);
}

// The map page's parts (menu_map_parts00/01, 512 x 256) and the field map's clouds (256 x 256)
std::optional<oot3d::ui::UiTextureIdentity> gMap00, gMap01, gClouds;

// A piece of a 3DS atlas (`rect` in its pixels, y from the top) drawn at x, y, w, h on the canvas
void Piece(std::vector<UiPrimitive>& out, const std::optional<oot3d::ui::UiTextureIdentity>& atlas, float atlasW,
           float atlasH, float sx, float sy, float sw, float sh, float x, float y, float w, float h, uint32_t layer,
           UiColor color = {1.0F, 1.0F, 1.0F, 1.0F}) {
    if (!atlas.has_value()) return;
    auto p = Solid(color, layer);
    p.role = oot3d::ui::UiPrimitiveRole::AssignedItem;
    p.texture = *atlas;
    p.destination = {x, y, w, h};
    p.uv = {sx / atlasW, sy / atlasH, sw / atlasW, sh / atlasH};
    out.push_back(std::move(p));
}

bool Hovered(int id) { return g.Hover == id; }

// White text with a dark outline, as on the file select's stones
void OutlinedText(std::vector<UiPrimitive>& out, float x, float mid, float size, const std::string& text,
                  Menu::TextAlign align = Menu::TextAlign::Center, bool heading = true) {
    const float o = std::max(0.35F, size * 0.07F);
    for (const auto [dx, dy] : {std::pair{-o, 0.0F}, std::pair{o, 0.0F}, std::pair{0.0F, -o}, std::pair{0.0F, o},
                                std::pair{o, o * 1.6F}})
        Text(out, x + dx, mid + dy, size, kOutline, text, align, heading);
    Text(out, x, mid, size, 0xFFFFFF, text, align, heading);
}

// A button: a stone (blue the main one, green done or going on, red quitting, amber the rest), its label and a
// smaller line under it; pointed at, a warm glow round it. `off`: not to be used just now - dimmed, stone and text,
// no glow (it is still hit, so that a press on it can be refused aloud). `size` the label's.
void Button(std::vector<UiPrimitive>& out, float x, float y, float w, float h, int id, const std::string& label,
            const std::string& sub, bool primary, bool done = false, bool danger = false, bool go = false, bool off = false,
            float size = 12.0F) {
    const bool hover = Hovered(id) && !off;
    const VrStone stone = done || go ? VrStone::Green : danger ? VrStone::Red : primary ? VrStone::Blue : VrStone::Amber;
    if (hover) Round(out, x - 1.8F, y - 1.8F, w + 3.6F, h + 3.6F, 6.0F, Hex(0xFFF2B0, 0.85F), kLCard);
    Stone(out, stone, x, y, w, h, kLRaise);
    const float labelSize = std::min(size, size * (w - 14.0F) / std::max(1.0F, Measure(size, label, true)));
    OutlinedText(out, x + w * 0.5F, y + h * (sub.empty() ? 0.5F : 0.40F), labelSize, label);
    if (!sub.empty()) {
        const float subSize = std::min(size * 0.52F, size * 0.52F * (w - 14.0F) / std::max(1.0F, Measure(size * 0.52F, sub)));
        OutlinedText(out, x + w * 0.5F, y + h * 0.72F, subSize, sub, Menu::TextAlign::Center, false);
    }
    if (off) Round(out, x + 0.6F, y + 0.6F, w - 1.2F, h - 1.2F, 5.0F, Hex(0x18120C, 0.62F), kLText + 1U);
    g.Hits.push_back({x, y, w, h, id});
}

// A card: the file's cream slab, a heading on it
void Card(std::vector<UiPrimitive>& out, float x, float y, float w, float h, const std::string& heading) {
    Stone(out, VrStone::Cream, x, y, w, h, kLCard);
    if (!heading.empty()) Text(out, x + 9.0F, y + 9.5F, 5.4F, kMute, heading, Menu::TextAlign::Left, false, 1.0F, true);
}

// An icon slot that can be pointed at: the icon (owned), an empty ring (not yet), a count under it
void Slot(std::vector<UiPrimitive>& out, const std::optional<oot3d::ui::UiTextureIdentity>& icons, int item, float cx,
          float cy, float side, bool owned, const std::string& count = {}, bool worn = false) {
    const int id = kHitItem + item;
    if (Hovered(id) || g.Shown == id) Circle(out, cx, cy, side * 0.62F, Hex(kCyan, Hovered(id) ? 0.35F : 0.18F), kLHover);
    if (worn) Circle(out, cx, cy, side * 0.58F, Hex(kGold, 0.35F), kLHover);
    if (owned) {
        Icon(out, icons, item, cx, cy, side);
    } else {
        Circle(out, cx, cy, side * 0.42F, Hex(0x5A3C14, 0.16F), kLRaise);
    }
    if (!count.empty()) Text(out, cx, cy + side * 0.62F, 5.6F, owned ? kText : kMute, count, Menu::TextAlign::Center);
    g.Hits.push_back({cx - side * 0.55F, cy - side * 0.55F, side * 1.1F, side * 1.1F, id});
}

bool QuestBit(int bit) { return (g.Save.Quest >> bit & 1U) != 0U; }
int Upgrade(int shift, int bits = 3) { return static_cast<int>(g.Save.Upgrades >> shift & ((1U << bits) - 1U)); }
int OwnedEquip(int type, int value) { return (g.Save.Owned >> (type * 4 + value - 1) & 1U) != 0U; }
int WornEquip(int type) { return g.Save.Worn >> (type * 4) & 0xF; }

// The detail line of an item: its count or state
std::string ItemStatus(int item) {
    const auto& s = g.Save;
    char text[96];
    switch (item) {
    case 0x71: std::snprintf(text, sizeof text, "%d collected", s.Skulltulas); return text;
    case 0x73: std::snprintf(text, sizeof text, "%u of 4 pieces", (s.Quest >> 28) & 0xFU); return text;
    case 0x77:
        if (s.SmallKeys < 0) return "None for this place";
        std::snprintf(text, sizeof text, "%d held", std::max(0, s.SmallKeys));
        return text;
    default: break;
    }
    return {};
}

// A free solid shape: a list of triangles in one draw (as the item wheel's counts)
void Shape(std::vector<UiPrimitive>& out, std::vector<UiVertex>&& triangles, UiColor color, uint32_t layer) {
    if (triangles.empty() || color.alpha <= 0.0F) return;
    auto p = Solid(color, layer);
    float x0 = triangles[0].x, y0 = triangles[0].y, x1 = x0, y1 = y0;
    for (const auto& v : triangles) x0 = std::min(x0, v.x), y0 = std::min(y0, v.y), x1 = std::max(x1, v.x), y1 = std::max(y1, v.y);
    p.destination = {x0, y0, std::max(x1 - x0, 0.01F), std::max(y1 - y0, 0.01F)};
    p.triangles = std::move(triangles);
    out.push_back(std::move(p));
}

// A line's two triangles from a to b, `width` across, added to `to`
void Segment(std::vector<UiVertex>& to, float ax, float ay, float bx, float by, float width) {
    const float dx = bx - ax, dy = by - ay, length = std::sqrt(dx * dx + dy * dy);
    if (length <= 0.0F) return;
    const float nx = -dy / length * width * 0.5F, ny = dx / length * width * 0.5F;
    const UiVertex a0{ax + nx, ay + ny, 0.0F, 0.0F}, a1{ax - nx, ay - ny, 0.0F, 0.0F}, b0{bx + nx, by + ny, 0.0F, 0.0F},
        b1{bx - nx, by - ny, 0.0F, 0.0F};
    to.insert(to.end(), {a0, b0, a1, a1, b0, b1});
}

void Line(std::vector<UiPrimitive>& out, float ax, float ay, float bx, float by, float width, UiColor color, uint32_t layer) {
    std::vector<UiVertex> triangles;
    Segment(triangles, ax, ay, bx, by, width);
    Shape(out, std::move(triangles), color, layer);
}

// An arc's band about cx, cy from angle a0 to a1 (radians), radii r0 .. r1, added to `to`
void Band(std::vector<UiVertex>& to, float cx, float cy, float r0, float r1, float a0, float a1, int segments) {
    for (int i = 0; i < segments; ++i) {
        const float b0 = a0 + (a1 - a0) * static_cast<float>(i) / static_cast<float>(segments);
        const float b1 = a0 + (a1 - a0) * static_cast<float>(i + 1) / static_cast<float>(segments);
        const UiVertex i0{cx + r0 * std::cos(b0), cy + r0 * std::sin(b0), 0.0F, 0.0F}, o0{cx + r1 * std::cos(b0), cy + r1 * std::sin(b0), 0.0F, 0.0F},
            i1{cx + r0 * std::cos(b1), cy + r0 * std::sin(b1), 0.0F, 0.0F}, o1{cx + r1 * std::cos(b1), cy + r1 * std::sin(b1), 0.0F, 0.0F};
        to.insert(to.end(), {i0, o0, i1, i1, o0, o1});
    }
}

// A circle's outline (`dashed`: every second piece left out)
void Ring(std::vector<UiPrimitive>& out, float cx, float cy, float r, float width, UiColor color, uint32_t layer,
          bool dashed = false) {
    std::vector<UiVertex> triangles;
    if (!dashed) {
        Band(triangles, cx, cy, r - width * 0.5F, r + width * 0.5F, 0.0F, 6.2831853F, 32);
    } else {
        for (int i = 0; i < 8; ++i)
            Band(triangles, cx, cy, r - width * 0.5F, r + width * 0.5F, 0.7853982F * static_cast<float>(i),
                 0.7853982F * (static_cast<float>(i) + 0.55F), 3);
    }
    Shape(out, std::move(triangles), color, layer);
}

// A rounded box's outline only (`width` wide), nothing within
void Outline(std::vector<UiPrimitive>& out, float x, float y, float w, float h, float r, float width, UiColor color,
             uint32_t layer) {
    r = std::max(width, std::min({r, w * 0.5F, h * 0.5F}));
    std::vector<UiVertex> t;
    const auto rect = [&](float rx, float ry, float rw, float rh) {
        const UiVertex a{rx, ry, 0.0F, 0.0F}, b{rx + rw, ry, 0.0F, 0.0F}, c{rx, ry + rh, 0.0F, 0.0F}, d{rx + rw, ry + rh, 0.0F, 0.0F};
        t.insert(t.end(), {a, b, c, c, b, d});
    };
    rect(x + r, y, w - 2.0F * r, width), rect(x + r, y + h - width, w - 2.0F * r, width);
    rect(x, y + r, width, h - 2.0F * r), rect(x + w - width, y + r, width, h - 2.0F * r);
    Band(t, x + r, y + r, r - width, r, 3.14159265F, 4.71238898F, 5);
    Band(t, x + w - r, y + r, r - width, r, 4.71238898F, 6.2831853F, 5);
    Band(t, x + w - r, y + h - r, r - width, r, 0.0F, 1.5707963F, 5);
    Band(t, x + r, y + h - r, r - width, r, 1.5707963F, 3.14159265F, 5);
    Shape(out, std::move(t), color, layer);
}

// Where a save made here restarts, in words ("the Temple of Time"): the game's own rule, as its file loader has it (EUR code.bin 0x44FBF4, on the saved
// scene, save +0x7E - which the panel's save call 0x2FDAC8(play, 0) sets to play's scene): a dungeon 0x00..0x0D its own
// entrance (the table 0x4DD934); a boss's lair 0x11..0x18 its dungeon's entrance; Ganon's Tower's and Castle's collapses
// 0x0E, 0x0F, 0x1A, Ganondorf's lair 0x19 and Ganon's arena 0x4F Ganon's Tower's entrance (0x041B); Link's House 0x34
// itself, adult too; anywhere else Link's House as a child, the Temple of Time (0x05F4) as an adult
const char* RestartPlace(int scene, bool child) {
    if ((scene >= 0x00 && scene <= 0x0D) || (scene >= 0x11 && scene <= 0x18)) return "the dungeon entrance";
    if (scene == 0x0E || scene == 0x0F || scene == 0x19 || scene == 0x1A || scene == 0x4F) return "Ganon's Tower";
    return child || scene == 0x34 ? "Link's House" : "the Temple of Time";
}

// A save was written since the game went into play (the Game page's line; kept while the panel is closed)
bool gSavedThisSession = false;
std::chrono::steady_clock::time_point gRecentredAt{};

// ---- tabs ---------------------------------------------------------------------------------------
// Game: where Link is and how he is on the left; Continue, Save, Recentre view and Quit to title (which asks
// first) on the right
void DrawTracker(std::vector<UiPrimitive>& out, float x, float y, float w, float h) {
    const auto& t = g.Save.Shuffle;
    static constexpr const char* areas[] = {"Kokiri Forest", "Mido's House", "Deku Tree", "Dodongo's Cavern", "Jabu-Jabu",
                                            "Forest Temple", "Fire Temple", "Water Temple", "Spirit Temple",
                                            "Shadow Temple", "Bottom of the Well", "Ice Cavern"};
    static_assert(std::size(areas) == std::size(Randomizer::Tracker::Scenes));
    static constexpr const char* items[] = {"Kokiri Sword", "Slingshot", "Bomb Bag", "Boomerang",
                                            "Fairy Bow", "Megaton Hammer", "Lens of Truth", "Iron Boots"};
    static_assert(std::size(items) == std::tuple_size_v<decltype(t.Hints)>);

    // Only show areas with checks in this seed. Keep house doors and
    // optional rules visible on the same list without exposing destinations.
    struct Entry { const char* Name; const char* Rule; unsigned Opened, Total; };
    static constexpr struct { unsigned Bit; const char* Name; const char* Label; } rules[] = {
        {Randomizer::ForestDoors, "Kokiri Forest", "Doors"},
        {Randomizer::MoveHome, "Link's house", "Exit"},
        {Randomizer::VillageDoors, "Kakariko Village", "Doors"},
        {Randomizer::RanchDoors, "Lon Lon Ranch", "Doors"},
        {Randomizer::SkipIntro, "Opening scene", "Skipped"},
        {Randomizer::StartRupees, "Starting rupees", "50"},
        {Randomizer::StartShield, "Starting shield", "Deku"},
        {Randomizer::EnemyMask, "Enemy shuffle", nullptr},
        {Randomizer::ExtraChests, "Extra chests", "On"},
        {Randomizer::ForestStart, "Forest start", "Outdoors"},
        {Randomizer::MixedDoors, "Mix house doors", "On"},
        {Randomizer::RegionalStart, "Adult first spawn", "Regional"},
        {Randomizer::CrossDoors, "Include Kokiri", "On"}
    };
    std::vector<Entry> entries(t.Facts.size() + std::size(areas) + std::size(rules) + 10 + Randomizer::Settings::FieldCount + std::size(Randomizer::Logic::AreaNames));
    std::array<std::string, Randomizer::Settings::FieldCount> choices{};
    unsigned count = 0;
    // What the full item pool counts and its areas come first, since they are what is looked up in play.
    for (const auto& [name, value] : t.Facts) entries[count++] = {name.c_str(), value.c_str(), 0, 0};
    for (unsigned i = 0; i < t.Regions.size(); ++i)
        if (t.Regions[i].Total) entries[count++] = {Randomizer::Logic::AreaNames[i], nullptr, t.Regions[i].Opened, t.Regions[i].Total};
    const auto excluded = unsigned(std::popcount(t.Excluded)) + t.Shut.Count();
    const auto exclusions = std::to_string(excluded);
    Randomizer::Layout played = t.Chosen();
    Randomizer::ResolveStarting(played, t.Seed);
    const auto additional = Randomizer::Starting::Count(played.Extras) + std::popcount(played.Starter & Randomizer::StarterMask);
    const auto starter = std::to_string(additional);
    const auto hearts = std::to_string(Randomizer::Starting::HeartCount(played.Extras));
    const auto wallet = std::to_string(Randomizer::Starting::Capacity(played.Extras));
    if (Randomizer::Starting::Hearts.Get(played.Extras)) entries[count++] = {"Starting Hearts", hearts.c_str(), 0, 0};
    if (additional) entries[count++] = {"Additional starting items", starter.c_str(), 0, 0};
    if (played.Starter & Randomizer::MaxRupees) entries[count++] = {"Starting rupees", wallet.c_str(), 0, 0};
    if (played.Starter & Randomizer::GuideMask) {
        entries[count++] = {"Maps", Randomizer::GuideLabels[Randomizer::Policy(played.Starter, Randomizer::MapShift)], 0, 0};
        entries[count++] = {"Compasses", Randomizer::GuideLabels[Randomizer::Policy(played.Starter, Randomizer::CompassShift)], 0, 0};
    }
    if (excluded) entries[count++] = {"Excluded locations", exclusions.c_str(), 0, 0};
    if (played.Extras & Randomizer::Starting::DamageMask)
        entries[count++] = {"Damage Multiplier", Randomizer::Starting::DamageLabels[Randomizer::Starting::DamageIndex(played.Extras)], 0, 0};
    if (played.Extras & Randomizer::Starting::HeroMode) entries[count++] = {"Hero Mode", "On", 0, 0};
    if (played.Pool & Randomizer::TimeMask)
        entries[count++] = {"Start time", Randomizer::OpeningTime(t.Seed, played.Pool).label, 0, 0};
    if (played.Pool & Randomizer::AgeMask)
        entries[count++] = {"Starting age", Randomizer::StartsAdult(t.Seed, played.Pool) ? "Adult" : "Child", 0, 0};
    for (unsigned i = 0; i < Randomizer::Settings::FieldCount; ++i) {
        namespace S = Randomizer::Settings;
        const auto field = S::Field(i);
        if (S::Rows[i].List() ? t.Rules.Mask(field) == S::Rows[i].Native : t.Rules[field] == S::Rows[i].Native) continue;
        choices[i] = S::Shown(t.Rules, field);
        entries[count++] = {S::Rows[i].Label, choices[i].c_str(), 0, 0};
    }
    for (unsigned i = 0; i < t.Areas.size(); ++i) {
        const auto& a = t.Areas[i];
        if (a.Total) entries[count++] = {areas[i], nullptr, a.Opened, a.Total};
    }
    for (const auto& rule : rules)
        if (played.Pool & rule.Bit) entries[count++] = {rule.Name, rule.Bit == Randomizer::EnemyMask ?
                                                  Randomizer::EnemyLabel(played.Pool) : rule.Label, 0, 0};
    constexpr unsigned pageSize = 6;
    const unsigned pages = std::max(1U, (count + pageSize - 1) / pageSize);
    const unsigned page = g.TrackerPage % pages;
    const bool doorsOnly = !played.Extras && !played.Starter && played.Rules.Empty() && !(played.Pool & ~Randomizer::TravelRules);
    const float left = w * 0.51F, right = x + left + 6, width = w - left - 6;
    Card(out, x, y, left, h, doorsOnly ? "DOORS ONLY" : t.Total ? "PROGRESS & RULES" : "ADVENTURE RULES");
    Text(out, x+10, y+27, 10, kText, "Seed " + std::to_string(t.Seed), Menu::TextAlign::Left, true);
    Text(out, x+left-10, y+27, 7, kMute, t.Mq ? "Master Quest" : "Normal", Menu::TextAlign::Right);
    for (unsigned i = page * pageSize; i < std::min(count, (page + 1) * pageSize); ++i) {
        const auto& row = entries[i];
        const float cy = y + 48 + 18 * (i % pageSize);
        Text(out, x+10, cy, 8, kText, row.Name);
        const std::string value = row.Rule ? row.Rule : std::to_string(row.Opened) + " / " + std::to_string(row.Total);
        Text(out, x+left-10, cy, 8, row.Total && row.Opened == row.Total ? kGreen : kMute,
             value, Menu::TextAlign::Right, true);
    }
    if (t.Total)
        Text(out, x+10, y+h-17, 8, kText, std::to_string(t.Opened) + " of " + std::to_string(t.Total) + (t.Regions.empty() ? " chests opened" : " checked"));
    else if (doorsOnly)
        Text(out, x+10, y+h-17, 7, kMute, "Each door leads back the same way.");
    if (pages > 1)
        Text(out, x+left-10, y+h-17, 7, kMute, std::to_string(page+1) + " / " + std::to_string(pages), Menu::TextAlign::Right);

    Card(out, right, y, width, h - 37, "SHARE CODE");
    const float mid = right + width/2;
    const auto code = Randomizer::GroupCode(Randomizer::ShareCode(t.Chosen(), t.Seed));
    auto codeLine = [&](float top, const std::string& row) {
        const float size = std::min(10.0F, 10.0F * (width - 14) / std::max(1.0F, Measure(10, row, true)));
        Text(out, mid, top, size, kText, row, Menu::TextAlign::Center, true);
    };
    if (code.empty()) {
        Text(out, mid, y+28, 8, kText, "No share code", Menu::TextAlign::Center, true);
        Text(out, mid, y+46, 7, kMute, "This seed excludes too many locations.", Menu::TextAlign::Center);
    } else if (code.size() > 22) {
        // Whole groups of four digits and two spaces. Two lines up to 48 digits, then three or more.
        const std::size_t groups = (code.size() + 2) / 6, lines = std::max<std::size_t>(2, (groups + 5) / 6),
                          each = (groups + lines - 1) / lines;
        const float step = lines > 2 ? 10.0F : 14.0F;
        for (std::size_t i = 0; i < lines; ++i)
            if (6 * each * i < code.size()) codeLine(y + 26 + step * float(i), code.substr(6 * each * i, 6 * each - 2));
    } else {
        codeLine(y+28, code);
        Text(out, mid, y+46, 7, kMute, "Replay the same seed and rules.", Menu::TextAlign::Center);
    }
    const int remaining = int(std::count_if(t.Hints.begin(), t.Hints.end(), [](int area) { return area >= 0; }));
    if (t.ReturnAsChild && (g.ChildArmed || remaining == 0)) {
        Text(out, mid, y+70, 8, kText, "Return to Link's house?", Menu::TextAlign::Center, true);
        Text(out, mid, y+87, 7, kMute, "Grow up again through the story.", Menu::TextAlign::Center);
        Button(out, right+8, y+104, width-16, 29, kHitReturnChild,
               g.ChildArmed ? "Confirm return" : "Return as child", "", true);
    } else if (remaining == 0) {
        Text(out, mid, y+82, 8, kText, t.Total ? "No more tool hints" : "Keep this code", Menu::TextAlign::Center, true);
        Text(out, mid, y+102, 7, kMute, "Choose Enter code on a new file.", Menu::TextAlign::Center);
    } else {
        const bool shown = g.Hint >= 0 && g.Hint < int(t.Hints.size()) && t.Hints[g.Hint] >= 0;
        Text(out, mid, y+69, 9, kText, shown ? items[g.Hint] : "Need a clue?", Menu::TextAlign::Center, true);
        Text(out, mid, y+87, 8, kMute, shown ? areas[t.Hints[g.Hint]] : "Reveal one tool's area.", Menu::TextAlign::Center);
        const bool split = (shown && remaining > 1) || (t.ReturnAsChild && !shown);
        const float bw = split ? (width - 20) / 2 : width - 16;
        if (!shown || split)
            Button(out, right+8, y+104, bw, 29, kHitHint, shown ? "Next hint" : "Show hint", "", true);
        if (shown)
            Button(out, right+width-8-bw, y+104, bw, 29, kHitHideHint, "Hide hint", "", false);
        else if (t.ReturnAsChild)
            Button(out, right+width-8-bw, y+104, bw, 29, kHitReturnChild, "Return as child", "", false);
    }
    const float bw = pages > 1 ? (width - 4) / 2 : width;
    if (pages > 1) Button(out, right, y+h-31, bw, 31, kHitTrackerPage, page+1 == pages ? "First page" : "Next page", "", true);
    Button(out, right+width-bw, y+h-31, bw, 31, kHitTrackerBack, "Back", "", false);
}

void DrawGame(std::vector<UiPrimitive>& out, const std::optional<oot3d::ui::UiTextureIdentity>& icons, float x0, float y0,
              float w, float h) {
    const auto& s = g.Save;
    if (s.Shuffle.Seed && g.TrackerOpen) return DrawTracker(out, x0, y0, w, h);
    const float leftW = 172.0F, pad = 9.0F;
    Card(out, x0, y0, leftW, h, "");
    // The place's name: the longest - "House of the Know-It-All Brothers" - made smaller to stay on the card
    const std::string place = SceneName(s.Scene);
    const float placeSize = std::min(14.0F, 14.0F * (leftW - 2.0F * pad) / std::max(1.0F, Measure(14.0F, place, true)));
    Text(out, x0 + pad, y0 + 14.0F, placeSize, kText, place, Menu::TextAlign::Left, true);
    Text(out, x0 + pad, y0 + 26.0F, 7.0F, kMute, s.Child ? "Young Link" : "Adult Link");
    // The tiles: hearts, magic, rupees, Gold Skulltulas
    const float tileW = (leftW - 2.0F * pad - 4.0F) * 0.5F, tileH = 32.5F, tilesY = y0 + 34.5F;
    const auto tile = [&](int index, int item, const std::string& label, const std::string& value) {
        const float tx = x0 + pad + static_cast<float>(index % 2) * (tileW + 4.0F);
        const float ty = tilesY + static_cast<float>(index / 2) * (tileH + 4.0F);
        Box(out, tx, ty, tileW, tileH, 5.0F, Hex(0x5A3C14, 0.14F), kLRaise);
        Icon(out, icons, item, tx + 13.5F, ty + tileH * 0.5F, 20.0F);
        Text(out, tx + 26.5F, ty + 10.5F, 6.0F, kMute, label);
        if (!value.empty()) {
            const float size = std::min(11.0F, 11.0F * (tileW - 30.0F) / std::max(1.0F, Measure(11.0F, value, true)));
            Text(out, tx + 26.5F, ty + 22.0F, size, kText, value, Menu::TextAlign::Left, true);
        }
        return std::pair{tx, ty};
    };
    char text[96];
    std::snprintf(text, sizeof text, "%d / %d", (s.Health + 15) / 16, s.HealthCap / 16);
    tile(0, 0x72, "Hearts", text);
    // Magic: a bar, as the game's meter - the save's level 1 a meter of 0x30, 2 the double one of 0x60
    {
        const bool has = s.MagicLevel > 0;
        const auto [tx, ty] = tile(1, s.MagicLevel > 1 ? 0x79 : 0x78, "Magic", has ? "" : "None yet");
        if (has) {
            const float bw = tileW - 33.0F, share = std::clamp(static_cast<float>(s.Magic) / (48.0F * static_cast<float>(s.MagicLevel)), 0.0F, 1.0F);
            Round(out, tx + 26.5F, ty + 19.5F, bw, 4.6F, 2.3F, Hex(0x5A3C14, 0.35F), kLHover);
            if (share > 0.0F) Round(out, tx + 26.5F, ty + 19.5F, std::max(4.6F, bw * share), 4.6F, 2.3F, Hex(0x2FA050), kLIcon);
        }
    }
    static constexpr int kWallet[4] = {99, 200, 500, 999};
    std::snprintf(text, sizeof text, "%d / %d", s.Rupees, kWallet[Upgrade(12, 2)]);
    tile(2, Upgrade(12, 2) >= 2 ? 0x57 : 0x56, "Rupees", text);
    std::snprintf(text, sizeof text, "%d / 100", s.Skulltulas);
    tile(3, 0x71, "Gold Skulltulas", text);
    // Saved in this session or not, and where a save restarts
    float ly = tilesY + 2.0F * tileH + 4.0F + 12.0F;
    {
        const float cx = x0 + pad + 4.5F;
        if (gSavedThisSession) {
            Circle(out, cx, ly + 3.0F, 4.2F, Hex(kGreen), kLHover);
            Line(out, cx - 2.2F, ly + 3.1F, cx - 0.6F, ly + 4.8F, 1.1F, Hex(0xFFFFFF), kLIcon);
            Line(out, cx - 0.8F, ly + 4.8F, cx + 2.4F, ly + 1.2F, 1.1F, Hex(0xFFFFFF), kLIcon);
        } else {
            Ring(out, cx, ly + 3.0F, 3.8F, 0.8F, Hex(kMute, 0.8F), kLHover);
        }
        const std::string line = std::string(gSavedThisSession ? "Saved in this session" : "Not saved in this session") +
                                 ", a save restarts at " + RestartPlace(s.Scene, s.Child);
        for (const auto& part : Menu::WrapText(Menu::FontStyle::Body, 6.4F, line, leftW - 2.0F * pad - 13.0F))
            Text(out, x0 + pad + 12.0F, ly, 6.4F, kMute, part), ly += 8.2F;
    }
    // In a place with small keys of its own: how many are in hand
    if (s.SmallKeys >= 0) {
        ly += 3.0F;
        Icon(out, icons, 0x77, x0 + pad + 4.5F, ly, 10.0F);
        std::snprintf(text, sizeof text, "Small keys here: %d", std::max(0, s.SmallKeys));
        Text(out, x0 + pad + 12.0F, ly, 6.4F, kText, text);
    }
    // The right: Continue, Save, then Recentre view and Quit to title side by side - or Quit's question
    const float bx = x0 + leftW + 7.75F, bw = x0 + w - bx;
    const bool saving = g.Saving == SaveState::Saving;
    if (g.QuitArmed) {
        const float cy = y0 + 30.0F, ch = 112.0F;
        Card(out, bx, cy, bw, ch, "");
        Text(out, bx + bw * 0.5F, cy + 22.0F, 12.0F, kText, "Quit to the title screen?", Menu::TextAlign::Center, true);
        Text(out, bx + bw * 0.5F, cy + 40.0F, 7.0F, kMute,
             g.Saving == SaveState::Saved || gSavedThisSession ? "Anything since your last save is lost."
                                                               : "You have not saved in this session. Unsaved progress is lost.",
             Menu::TextAlign::Center);
        const float qw = (bw - 30.0F) * 0.5F;
        Button(out, bx + 10.0F, cy + 62.0F, qw, 36.0F, kHitQuitNo, "Keep playing", "", false, false, false, true, false, 10.0F);
        Button(out, bx + 20.0F + qw, cy + 62.0F, qw, 36.0F, kHitQuitYes, "Quit to title", "", false, false, true, false, false, 10.0F);
        return;
    }
    const float continueH = 44.0F, saveH = 41.0F, smallH = 27.5F, gap = 4.0F;
    float by = y0 + (h - continueH - saveH - smallH - 2.0F * gap) * 0.5F;
    if (s.Shuffle.Seed) {
        by = y0 + 10;
        Button(out, bx, by, bw, 29, kHitTracker, "Randomizer", "Seed " + std::to_string(s.Shuffle.Seed) +
               (s.Shuffle.Total ? "   /   Progress and share code" : "   /   Rules and share code"), true);
        by += 29 + gap;
    }
    // While the save is written neither closes the panel nor quits - UpdateVrPause refuses them - so both are dimmed
    Button(out, bx, by, bw, continueH, kHitContinue, "Continue", saving ? "After the save" : "Back to the game", false, false,
           false, true, saving);
    by += continueH + gap;
    const std::string where = std::string("You'll restart at ") + RestartPlace(s.Scene, s.Child);
    switch (g.Saving) {
    case SaveState::None: Button(out, bx, by, bw, saveH, kHitSave, "Save", where, true); break;
    case SaveState::Saving: Button(out, bx, by, bw, saveH, kHitSave, "Saving...", "Please wait", true); break;
    case SaveState::Saved: Button(out, bx, by, bw, saveH, kHitSave, "Saved", where, false, true); break;
    case SaveState::Failed:
        Button(out, bx, by, bw, saveH, kHitSave, "Save failed", g.SaveText.empty() ? "Try again" : g.SaveText, true);
        break;
    }
    by += saveH + gap;
    const float half = (bw - gap) * 0.5F;
    const bool recentred = std::chrono::steady_clock::now() - gRecentredAt < std::chrono::seconds(2);
    Button(out, bx, by, half, smallH, kHitRecentre, "Recentre view", recentred ? "Done" : "Forward is where you look", false,
           false, false, false, false, 9.0F);
    Button(out, bx + half + gap, by, half, smallH, kHitQuit, "Quit to title", saving ? "After the save" : "Asks first", false,
           false, true, false, saving, 9.0F);
}

// The Hyrule map's own marks over its picture (`k` canvas units a map pixel): the areas' clouds, Link's
// place (the world map page's tables)
// The world map page's tables, BossMap... owner 0x506CB0: page pixels = menu_map_parts01 pixels, 320 x 240
struct MapCloud { int Area; float X, Y, W, H, U, V; };
constexpr MapCloud kClouds[16] = {
    {19, 136, 76, 42, 24, 104, 0},  {18, 175, 9, 38, 24, 146, 0},    {16, 180, 4, 72, 40, 184, 0},
    {15, 146, 14, 48, 28, 0, 196},  {14, 136, 26, 68, 36, 188, 112}, {11, 0, 14, 80, 68, 176, 40},
    {12, 38, 27, 72, 50, 0, 110},   {9, 51, 42, 68, 72, 104, 24},    {6, 84, 95, 104, 108, 0, 0},
    {8, 264, 29, 56, 32, 0, 160},   {7, 272, 45, 48, 32, 0, 224},    {2, 225, 33, 48, 32, 48, 224},
    {3, 213, 46, 96, 40, 92, 108},  {5, 239, 69, 40, 32, 56, 160},   {1, 189, 30, 48, 32, 48, 192},
    {0, 96, 34, 160, 108, 96, 148}};
// The areas' frames ("you are here", the save's area +0x15AE: 0..21)
constexpr float kAreaFrames[22][4] = {
    {119, 44, 95, 101}, {194, 38, 39, 31}, {226, 41, 37, 22}, {220, 49, 74, 36}, {234, 89, 73, 49}, {246, 74, 16, 25},
    {94, 125, 71, 72},  {287, 45, 27, 31}, {277, 36, 26, 25}, {67, 59, 42, 39},  {240, 89, 25, 24}, {5, 30, 46, 44},
    {55, 33, 43, 49},   {38, 41, 28, 28},  {147, 37, 46, 30}, {159, 21, 29, 30}, {194, 16, 23, 40}, {199, 4, 28, 29},
    {181, 8, 30, 32},   {141, 72, 31, 34}, {216, 45, 23, 20}, {159, 21, 29, 30}};
// The page's 12 points: their icon (16 x 16), name label (96 x 32 in menu_map_parts01), the Gold Skulltulas'
// save byte (+0xEB4 + index) and its all-found mask, and the area each stands for
struct MapPoint { float X, Y, LabelU, LabelV; int GsIndex; uint8_t GsMask; int Area; };
constexpr MapPoint kPoints[12] = {
    {36, 47, 416, 0, 21, 0x0F, 13},   {64, 50, 416, 32, 20, 0x03, 12},  {81, 70, 416, 64, 19, 0x0F, 9},
    {116, 165, 416, 96, 18, 0x1F, 6}, {148, 79, 416, 128, 11, 0x0F, 19}, {164, 40, 416, 160, 14, 0x0F, 14},
    {186, 80, 416, 192, 10, 0x03, 0}, {197, 24, 416, 224, 15, 0xFF, 16}, {213, 46, 320, 0, 16, 0xFF, 1},
    {243, 87, 320, 32, 13, 0x0F, 10}, {268, 104, 320, 64, 12, 0x07, 4},  {291, 54, 320, 96, 17, 0xFF, 7}};
// The Cave of Trials is a room of Dampe's grave, so the save has Link in the graveyard's area there: on the map he is in
// Hyrule Field, the frame round the place of the cave's entrance in its south-east
constexpr float kTrialsFrame[4] = {189, 107, 23, 21};
int MapArea() { return VrTrialsHoldRooms() ? 0 : g.Save.Area; }
const float* MapAreaFrame() { return VrTrialsHoldRooms() ? kTrialsFrame : kAreaFrames[g.Save.Area]; }
constexpr int kHitMapPoint = 900;   // + point
constexpr int kHitMapRow = 920;     // + point: its row in the list of places
// The points' names: the 3DS page's own labels (menu_map_parts01's twelve pictures), west to east
constexpr const char* kPointNames[12] = {"Haunted Wasteland", "Gerudo's Fortress", "Gerudo Valley", "Lake Hylia",
                                         "Lon Lon Ranch",     "Market",            "Hyrule Field",  "Death Mountain",
                                         "Kakariko Village",  "Lost Woods",        "Kokiri Forest", "Zora's Domain"};
// The point pointed at - on the map or in the list - else the one chosen (-1 none)
int MapPointShown() {
    if (g.Hover >= kHitMapPoint && g.Hover < kHitMapPoint + 12) return g.Hover - kHitMapPoint;
    if (g.Hover >= kHitMapRow && g.Hover < kHitMapRow + 12) return g.Hover - kHitMapRow;
    return g.MapPoint;
}

std::optional<oot3d::ui::UiTextureIdentity> gCursor;   // menu_cursor00 (128 x 128)

void DrawHyruleOverlays(std::vector<UiPrimitive>& out, float mx, float my, float k, bool mirror) {
    const auto& s = g.Save;
    const int area = MapArea();
    // Mirrored: a mark `w` wide at page x lands at 320 - x - w
    const auto pageX = [&](float x, float w) { return mx + k * (mirror ? 320.0F - x - w : x); };
    // Clouds over the areas not yet visited (save +0xF50, a bit an area; mirrored, each cloud flipped too)
    for (const auto& c : kClouds)
        if ((s.Visited >> c.Area & 1U) == 0U)
            Piece(out, gClouds, 256.0F, 256.0F, mirror ? c.U + c.W : c.U, c.V, mirror ? -c.W : c.W, c.H, pageX(c.X, c.W),
                  my + k * c.Y, k * c.W, k * c.H, kLHover);
    // The current area's cyan frame (menu_cursor00's corner at 0,32 - mirrored for the others - and its edge)
    if (area >= 0 && area < 22) {
        const float* r = MapAreaFrame();
        const float x = pageX(r[0], r[2]), y = my + k * r[1], w = k * r[2], h = k * r[3], c = k * 8.0F;
        const auto corner = [&](float px, float py, bool flipX, bool flipY) {
            Piece(out, gCursor, 128.0F, 128.0F, flipX ? 8.0F : 0.0F, flipY ? 40.0F : 32.0F, flipX ? -8.0F : 8.0F,
                  flipY ? -8.0F : 8.0F, px, py, c, c, kLIcon);
        };
        corner(x, y, false, false), corner(x + w - c, y, true, false);
        corner(x, y + h - c, false, true), corner(x + w - c, y + h - c, true, true);
        Piece(out, gCursor, 128.0F, 128.0F, 10.0F, 32.0F, 1.0F, 8.0F, x + c, y, w - 2.0F * c, c, kLIcon);   // Top
        Piece(out, gCursor, 128.0F, 128.0F, 10.0F, 40.0F, 1.0F, -8.0F, x + c, y + h - c, w - 2.0F * c, c, kLIcon);
        Piece(out, gCursor, 128.0F, 128.0F, 0.0F, 39.0F, 8.0F, 1.0F, x, y + c, c, h - 2.0F * c, kLIcon);    // Sides
        Piece(out, gCursor, 128.0F, 128.0F, 8.0F, 39.0F, -8.0F, 1.0F, x + w - c, y + c, c, h - 2.0F * c, kLIcon);
    }
    // A name beside a mark on the map (to its right; to its left where the map ends), white with a dark outline
    const auto label = [&](float left, float right, float mid, const std::string& name) {
        const float width = Measure(6.6F, name, true);
        if (right + 2.0F + width <= mx + k * 320.0F - 2.0F) OutlinedText(out, right + 2.0F, mid, 6.6F, name, Menu::TextAlign::Left);
        else OutlinedText(out, left - 2.0F, mid, 6.6F, name, Menu::TextAlign::Right);
    };
    const int shown = MapPointShown();
    // Where Link is: the frame's name - its point's where it has one, else the place's own
    if (area >= 0 && area < 22) {
        std::string name = SceneName(s.Scene);
        bool own = false;   // The point shown is Link's own: its ring's label says it
        for (int index = 0; index < 12; ++index)
            if (kPoints[index].Area == area && !VrTrialsHoldRooms()) name = kPointNames[index], own = index == shown;
        const float* r = MapAreaFrame();
        // Beside the frame's middle - or by its foot, out of the way of a ringed point's own name at that height
        float mid = my + k * (r[1] + r[3] * 0.5F);
        if (shown >= 0 && std::fabs(my + k * (kPoints[shown].Y + 8.0F) - mid) < 10.0F) mid = my + k * (r[1] + r[3]) - 6.0F;
        if (!own) label(pageX(r[0], r[2]), pageX(r[0], r[2]) + k * r[2], mid, name);
    }
    // The points of the places visited: the blue orb, glowing on Link's; the one pointed at (here or in the list)
    // ringed and named
    for (int index = 0; index < 12; ++index) {
        const auto& p = kPoints[index];
        if ((s.Visited >> p.Area & 1U) == 0U) continue;
        const float x = pageX(p.X, 16.0F), y = my + k * p.Y, side = k * 16.0F;
        const int id = kHitMapPoint + index;
        const bool here = p.Area == area;
        Piece(out, gCursor, 128.0F, 128.0F, 16.0F, 32.0F, 16.0F, 16.0F, x, y, side, side, kLIcon + 1U);
        if (here) Piece(out, gCursor, 128.0F, 128.0F, 32.0F, 32.0F, 16.0F, 16.0F, x - side * 0.25F, y - side * 0.25F,
                        side * 1.5F, side * 1.5F, kLIcon + 1U);
        if (index == shown) {
            const float cx = x + side * 0.5F, cy = y + side * 0.5F, radius = side * 1.05F;
            Ring(out, cx, cy, radius, 1.5F, Hex(0x1A2436, 0.75F), kLIcon + 2U);
            Ring(out, cx, cy, radius, 0.9F, Hex(0xFFF2B0), kLIcon + 3U);
            label(cx - radius - 0.5F, cx + radius + 0.5F, cy, kPointNames[index]);
        }
        g.Hits.push_back({x - side * 0.4F, y - side * 0.4F, side * 1.8F, side * 1.8F, id});
    }
}

// ---- the dungeon map ----------------------------------------------------------------------------
constexpr int kHitMapFloor = 950;   // + floor
// menu_map_parts00 (512 x 256): the dungeons' name plates (0..9), the floors' signs (67, 2 + 22 * sign, 26 x 18:
// 5F..1F, B1..B5), the parchment, the marks
constexpr float kDmapPlates[10][4] = {{99, 93, 131, 16},  {102, 115, 117, 20}, {99, 140, 131, 19}, {105, 164, 111, 19},
                                      {208, 188, 98, 19}, {198, 212, 118, 19}, {203, 235, 110, 20}, {362, 188, 109, 20},
                                      {359, 212, 118, 16}, {378, 236, 78, 16}};
constexpr float kDmapParchment[4] = {256, 0, 208, 176}, kDmapSkull[4] = {488, 24, 24, 24}, kDmapLink[4] = {496, 88, 16, 16};
// The legend's swatches: the game's colours as they come out on the parchment
constexpr uint32_t kDmapHere = 0x46965F, kDmapEntered = 0x46427D, kDmapKnown = 0x766941;

bool DungeonMapShown() { return g.Save.ItemsAt >= 0 && !g.MapHyrule && !g.Save.Dmap.Floors.empty(); }

// A card's rows of a place's items: the icon (pointed at for its text), its name, Yes / - or a count, 11.5 apart
struct ItemRow {
    int Item;
    bool Have;
    std::string Value;
};
void DrawItemRows(std::vector<UiPrimitive>& out, const std::optional<oot3d::ui::UiTextureIdentity>& icons, float rx,
                  float rw, float y, const ItemRow* rows, int count) {
    for (int index = 0; index < count; ++index) {
        const auto& row = rows[index];
        const float ry = y + static_cast<float>(index) * 11.5F;
        Slot(out, icons, row.Item, rx + 13.0F, ry, 11.0F, row.Have);
        Text(out, rx + 23.0F, ry, 6.0F, row.Have ? kText : kMute, Name(row.Item));
        if (!row.Value.empty()) Text(out, rx + rw - 10.0F, ry, 8.0F, kText, row.Value, Menu::TextAlign::Right, true);
        else Text(out, rx + rw - 10.0F, ry, 7.0F, row.Have ? kGreen : kMute, row.Have ? "Yes" : "-", Menu::TextAlign::Right, true);
    }
}

// The keys of a place with keys but no floors in the game's map tables (no Dungeon Map or Compass there):
// Ganon's Tower its boss key; the Gerudo Training Ground, the Thieves' Hideout, Ganon's Castle and the Treasure
// Chest Shop their small keys
int PlaceKeyRows(ItemRow* rows) {
    const auto& s = g.Save;
    int count = 0;
    if (s.Scene == 0x0A) rows[count++] = {0x74, (s.DungeonItems & 1U) != 0U, ""};
    if (s.Scene == 0x0B || s.Scene == 0x0C || s.Scene == 0x0D || s.Scene == 0x10)
        rows[count++] = {0x77, s.SmallKeys > 0, std::to_string(std::max(0, s.SmallKeys))};
    return count;
}

// Which keys a dungeon with a map of its own has, by the save's index 0..9 (a lair: its dungeon's). From the
// game's scene files (romfs scene/<name>_*info.zsi, Master Quest's <name>_*_dd_info.zsi): small keys where a
// room holds a small key (chest GI 0x42, En_Item00 0x11) and the scene has locked doors (En_Door type 1,
// Door_Shutter type 0xB); a boss key where the scene has the boss door (Door_Shutter type 5) and its key
// (a chest GI 0x3F; the Forest Temple's is spawned by its twisting room). Normal and Master Quest agree for
// all ten: Deku Tree, Dodongo's Cavern, Jabu-Jabu and the Ice Cavern none; Bottom of the Well small keys
// only; the five temples both.
// A boss key held, or a small key count the save has set (not its 0xFF), always shows whatever the table says:
// the N64 game's pause map shows them by those two alone.
constexpr int kDungeonSmallKeys = 1, kDungeonBossKey = 2;
int DungeonKeyKinds(int itemsAt, bool bossKeyHeld, int smallKeys) {
    static constexpr int kKinds[10] = {0, 0, 0, 3, 3, 3, 3, 3, 1, 0};
    int kinds = itemsAt >= 0 && itemsAt < 10 ? kKinds[itemsAt] : 0;
    if (bossKeyHeld) kinds |= kDungeonBossKey;
    if (smallKeys >= 0) kinds |= kDungeonSmallKeys;
    return kinds;
}

void MapPart(std::vector<UiPrimitive>& out, const float (&part)[4], float x, float y, float w, float h, uint32_t layer) {
    Piece(out, gMap00, 512.0F, 256.0F, part[0], part[1], part[2], part[3], x, y, w, h, layer);
}

// One of the atlas's marks (Link's head, the boss's skull), `size` square about cx, cy: the marks are packed against
// the map's frame pieces and each other, so the rect is pulled in half a texel all round (the picture with it) and
// the filtering takes nothing from its neighbours, which would otherwise show as stray lines round them
void MapMark(std::vector<UiPrimitive>& out, const float (&part)[4], float cx, float cy, float size, uint32_t layer) {
    const float inset = 0.5F * size / part[2];
    Piece(out, gMap00, 512.0F, 256.0F, part[0] + 0.5F, part[1] + 0.5F, part[2] - 1.0F, part[3] - 1.0F,
          cx - size * 0.5F + inset, cy - size * 0.5F + inset, size - 2.0F * inset, size - 2.0F * inset, layer);
}

// A room's colour on floor `floor` (the page's 0x2F1A74, multiplied with the atlas's grey): Link's room on his floor
// pulsing green (36 frames at 30 a second), a room entered blue (purple on the parchment), one the Dungeon Map shows
// dark and faint; the rest hidden
UiColor DmapRoomColour(const DungeonMap& m, int floor, int room) {
    if (room == m.Room && floor == m.LinkFloor) {
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const auto t = static_cast<float>(std::fmod(seconds * 30.0, 36.0));
        return t < 18.0F ? UiColor{0.0F, 0.245F + 0.04194F * t, 0.196F + 0.02833F * t, 1.0F}
                         : UiColor{0.0F, 1.0F - 0.04194F * (t - 18.0F), 0.706F - 0.02833F * (t - 18.0F), 1.0F};
    }
    if (room >= 0 && room < 32 && (m.Entered >> room & 1U) != 0U) return {0.0F, 0.0F, 1.0F, 1.0F};
    if ((g.Save.DungeonItems & 4U) != 0U) return {0.137F, 0.047F, 0.0F, 0.7F};
    return {0.0F, 0.0F, 0.0F, 0.0F};
}

// The dungeon's own map, where Hyrule's is: on the left of a cream slab the floors'
// stones, the one shown blue (Link's head on his floor, the boss's skull on its floor with the Compass); the 3DS
// page's parchment with the dungeon's name plate and the floor's rooms in the game's colours; on the right where
// Link is, the dungeon's items and keys, what the colours mean, and Hyrule's map
void DrawDungeonMap(std::vector<UiPrimitive>& out, const std::optional<oot3d::ui::UiTextureIdentity>& icons, float x0,
                    float y0, float w, float h) {
    const auto& s = g.Save;
    const auto& m = s.Dmap;
    const int count = static_cast<int>(m.Floors.size());
    g.MapFloor = std::clamp(g.MapFloor, 0, count - 1);
    const bool compass = (s.DungeonItems & 2U) != 0U, mapOwned = (s.DungeonItems & 4U) != 0U;
    const float mapW = h * 320.0F / 240.0F;
    Stone(out, VrStone::Cream, x0, y0, mapW, h, kLCard);
    // The floors' stones
    const float railX = x0 + 6.0F, railW = 30.0F, gap = 5.0F;
    const float stoneH = std::min(26.0F, (h - 16.0F - static_cast<float>(count - 1) * gap) / static_cast<float>(count));
    float sy = y0 + (h - (static_cast<float>(count) * stoneH + static_cast<float>(count - 1) * gap)) * 0.5F;
    for (int index = 0; index < count; ++index, sy += stoneH + gap) {
        const auto& floor = m.Floors[static_cast<size_t>(index)];
        const int id = kHitMapFloor + index;
        const bool on = index == g.MapFloor;
        if (Hovered(id)) Round(out, railX - 1.6F, sy - 1.6F, railW + 3.2F, stoneH + 3.2F, 5.0F, Hex(0xFFF2B0, 0.85F), kLCard);
        Stone(out, on ? VrStone::Blue : VrStone::Green, railX, sy, railW, stoneH, kLRaise, 6.0F);
        const float lh = std::min(stoneH * 0.6F, 13.0F), lw = lh * 26.0F / 18.0F, cy = sy + stoneH * 0.5F;
        Piece(out, gMap00, 512.0F, 256.0F, 67.0F, 2.0F + 22.0F * static_cast<float>(floor.Label), 26.0F, 18.0F,
              railX + (railW - lw) * 0.5F, cy - lh * 0.5F, lw, lh, kLIcon);
        const bool link = index == m.LinkFloor, boss = compass && index == m.BossFloor;
        if (link) MapMark(out, kDmapLink, railX + railW, cy, 11.0F, kLIcon + 1U);
        if (boss) MapMark(out, kDmapSkull, link ? railX : railX + railW, cy, 12.0F, kLIcon + 1U);
        g.Hits.push_back({railX - 2.0F, sy - gap * 0.5F, railW + 4.0F, stoneH + gap, id});
    }
    // The parchment, the name plate, the floor's name
    const float px = x0 + 40.0F, py = y0 + 5.0F, pw = mapW - 45.0F, ph = h - 10.0F;
    MapPart(out, kDmapParchment, px, py, pw, ph, kLRaise);
    const auto& plate = kDmapPlates[m.Dungeon];
    const float plateH = 11.0F, plateW = std::min(plateH * plate[2] / plate[3], pw - 34.0F);
    MapPart(out, plate, px + 5.0F, py + 4.0F, plateW, plateW * plate[3] / plate[2], kLIcon);
    const auto& floor = m.Floors[static_cast<size_t>(g.MapFloor)];
    Text(out, px + pw - 6.6F, py + 11.6F, 10.0F, 0xF4E6BE, floor.Name, Menu::TextAlign::Right, true, 0.7F);
    Text(out, px + pw - 7.0F, py + 11.0F, 10.0F, kText, floor.Name, Menu::TextAlign::Right, true);
    // The rooms: every floor on one scale, so the floors line up as the game's do
    const float ax = px + 6.0F, ay = py + 20.0F, aw = pw - 12.0F, ah = ph - 25.0F;
    const float bw = std::max(1.0F, m.X1 - m.X0), bh = std::max(1.0F, m.Y1 - m.Y0);
    const float k = std::min(aw / bw, ah / bh);
    const float ox = ax + (aw - k * bw) * 0.5F - k * m.X0, oy = ay + (ah - k * bh) * 0.5F - k * m.Y0;
    const std::optional<oot3d::ui::UiTextureIdentity> atlas{oot3d::ui::UiTextureIdentity{0U, 0U, floor.Texture}};
    // Master Quest: the game has no floors of its own for it - its page flips every piece's corners to 320 - x
    // (0x2F227C), the picture mirrored with them; here about the floors' bounds, which the fit centres the same
    const bool mirror = VrWorldMirrored();
    for (const auto& p : floor.Pieces) {
        const UiColor colour = DmapRoomColour(m, g.MapFloor, p.Room);
        if (colour.alpha <= 0.0F) continue;
        const float x = mirror ? m.X0 + m.X1 - p.X - p.W : p.X;
        Piece(out, atlas, floor.TexW, floor.TexH, mirror ? p.U + p.W : p.U, p.V, mirror ? -p.W : p.W, p.H, ox + k * x,
              oy + k * p.Y, k * p.W, k * p.H, kLHover, colour);
    }
    // The right: where Link is
    const float rx = x0 + mapW + 8.0F, rw = w - mapW - 8.0F;
    Card(out, rx, y0, rw, 38.0F, "You are in");
    const std::string place = SceneName(m.Lair ? m.Dungeon : s.Scene);
    const float nameSize = std::min(9.0F, 9.0F * (rw - 16.0F) / std::max(1.0F, Measure(9.0F, place, true)));
    Text(out, rx + 8.0F, y0 + 17.0F, nameSize, kText, place, Menu::TextAlign::Left, true);
    if (m.Lair) {
        Text(out, rx + 8.0F, y0 + 28.0F, 6.0F, kMute, "Boss Room");
    } else if (m.LinkFloor >= 0) {
        MapMark(out, kDmapLink, rx + 13.0F, y0 + 28.0F, 9.0F, kLIcon);
        Text(out, rx + 21.0F, y0 + 28.0F, 6.0F, kMute, m.Floors[static_cast<size_t>(m.LinkFloor)].Name);
    }
    // Its items and keys
    // The Boss Key and Small Keys rows only in a dungeon that has them (DungeonKeyKinds); the card shrinks to
    // its rows and the legend follows it
    const float fy = y0 + 42.0F;
    const int kinds = DungeonKeyKinds(s.ItemsAt, (s.DungeonItems & 1U) != 0U, s.SmallKeys);
    ItemRow rows[4] = {{0x76, mapOwned, ""}, {0x75, compass, ""}};
    int rowCount = 2;
    if ((kinds & kDungeonBossKey) != 0) rows[rowCount++] = {0x74, (s.DungeonItems & 1U) != 0U, ""};
    if ((kinds & kDungeonSmallKeys) != 0)
        rows[rowCount++] = {0x77, s.SmallKeys > 0, std::to_string(std::max(0, s.SmallKeys))};
    const float foundH = 62.0F - 11.5F * static_cast<float>(4 - rowCount);
    Card(out, rx, fy, rw, foundH, "Found here");
    DrawItemRows(out, icons, rx, rw, fy + 18.0F, rows, rowCount);
    // What the colours mean
    const float ly = fy + foundH + 4.0F;
    Card(out, rx, ly, rw, 42.0F, "");
    // Its rows spread over the card: the two room colours, then the boss's floor mark
    const std::pair<uint32_t, const char*> legend[2] = {{kDmapHere, "Current location"}, {kDmapEntered, "Visited rooms"}};
    for (int index = 0; index < 2; ++index) {
        const float cy = ly + 10.0F + static_cast<float>(index) * 11.0F;
        Box(out, rx + 8.0F, cy - 2.6F, 10.0F, 5.2F, 1.4F, Hex(legend[index].first), kLIcon, Hex(0x2C1E46, 0.8F), 0.6F);
        Text(out, rx + 23.0F, cy, 5.6F, kText, legend[index].second);
    }
    MapMark(out, kDmapSkull, rx + 12.75F, ly + 32.0F, 8.5F, kLIcon);
    Text(out, rx + 23.0F, ly + 32.0F, 5.6F, kText, "Boss floor (Compass)");
    // Hyrule's map
    Button(out, rx, y0 + h - 18.0F, rw, 18.0F, kHitMapHyrule, "World Map", "", false);
}

void DrawMap(std::vector<UiPrimitive>& out, const std::optional<oot3d::ui::UiTextureIdentity>& icons, float x0, float y0,
             float w, float h) {
    const auto& s = g.Save;
    const bool dungeon = s.ItemsAt >= 0;
    if (dungeon && !g.MapHyrule && !s.Dmap.Floors.empty()) {
        DrawDungeonMap(out, icons, x0, y0, w, h);
        return;
    }
    // Hyrule's map (menu_map_parts01's page, 320 x 238) on a slab - also in a place with keys but no floors in the
    // game's map tables (Ganon's Castle, the training ground...): always this panel's own page, never the game's 3DS one
    const float slabW = 242.5F, inset = 3.5F;
    Stone(out, VrStone::Cream, x0, y0, slabW, h, kLCard);
    const float mapH = h - 2.0F * inset, mapW = std::min(slabW - 2.0F * inset, mapH * 320.0F / 240.0F);
    const float mx = x0 + (slabW - mapW) * 0.5F, my = y0 + inset;
    // Master Quest's world is mirrored, so is its map: the picture flipped and every mark at its mirrored place
    const bool mirror = VrWorldMirrored();
    Piece(out, gMap01, 512.0F, 256.0F, mirror ? 320.0F : 0.0F, 0.0F, mirror ? -320.0F : 320.0F, 240.0F, mx, my, mapW, mapH,
          kLRaise);
    DrawHyruleOverlays(out, mx, my, mapW / 320.0F, mirror);
    const float rx = x0 + slabW + 5.5F, rw = w - slabW - 5.5F;
    // Below the list: in a dungeon a stone to its own map; in a place with keys but no map of its own, its keys
    ItemRow keys[2];
    const int keyRows = dungeon && s.Dmap.Floors.empty() ? PlaceKeyRows(keys) : 0;
    float bottom = 0.0F;
    if (dungeon && !s.Dmap.Floors.empty()) {
        Button(out, rx, y0 + h - 18.0F, rw, 18.0F, kHitMapDungeon, "Dungeon Map", "", false, false, false, false, false, 9.0F);
        bottom = 21.5F;
    } else if (keyRows > 0) {
        const float cardH = 17.0F + 11.5F * static_cast<float>(keyRows);
        Card(out, rx, y0 + h - cardH, rw, cardH, "Found here");
        DrawItemRows(out, icons, rx, rw, y0 + h - cardH + 18.0F, keys, keyRows);
        bottom = cardH + 3.5F;
    }
    // The places: the page's twelve points, west to east - each one visited by its name, with its Gold Skulltulas'
    // mark; pointed at, its point on the map is ringed and named
    const float listH = h - bottom;
    Card(out, rx, y0, rw, listH, "Locations visited");
    const float legendH = 11.0F, rowsTop = y0 + 14.0F;
    const float pitch = std::min(12.25F, (listH - 14.0F - legendH - 5.0F) / 12.0F);
    const int shown = MapPointShown();
    const auto skulltulas = [&](float cx, float cy, bool all, float size) {
        if (all) Icon(out, icons, 0x71, cx, cy, size);
        else Ring(out, cx, cy, size * 0.42F, 0.6F, Hex(kMute, 0.9F), kLIcon, true);
    };
    for (int index = 0; index < 12; ++index) {
        const auto& p = kPoints[index];
        const float ry = rowsTop + static_cast<float>(index) * pitch, mid = ry + pitch * 0.5F;
        const float bx = rx + 5.0F, bw = rw - 10.0F, bh = pitch - 0.8F;
        const bool visited = (s.Visited >> p.Area & 1U) != 0U, here = visited && p.Area == MapArea();
        if (!visited) continue;   // a place not visited: its row stays blank
        if (index == shown) {
            Round(out, bx, ry + 0.4F, bw, bh, 3.0F, Hex(0xFFE9A0, 0.8F), kLRaise);
            Outline(out, bx - 0.2F, ry + 0.2F, bw + 0.4F, bh + 0.4F, 3.2F, 0.8F, Hex(kGold), kLHover);
        } else if (here) {
            Round(out, bx, ry + 0.4F, bw, bh, 3.0F, Hex(kCyan, 0.22F), kLRaise);
            Outline(out, bx - 0.2F, ry + 0.2F, bw + 0.4F, bh + 0.4F, 3.2F, 0.8F, Hex(0x1E9CB8), kLHover);
        }
        Piece(out, gCursor, 128.0F, 128.0F, 16.0F, 32.0F, 16.0F, 16.0F, rx + 6.0F, mid - 5.5F, 11.0F, 11.0F, kLIcon);
        Text(out, rx + 19.0F, mid, 6.8F, kText, kPointNames[index]);
        skulltulas(rx + rw - 12.0F, mid, (s.Gs[p.GsIndex] & p.GsMask) == p.GsMask, 8.0F);
        if (here) Text(out, rx + rw - 19.0F, mid, 5.0F, kMute, "Current Location", Menu::TextAlign::Right);
        g.Hits.push_back({bx, ry, bw, pitch, kHitMapRow + index});
    }
    const float ly = y0 + listH - legendH + 1.0F;
    skulltulas(rx + 11.5F, ly, true, 6.5F);
    Text(out, rx + 16.5F, ly, 5.0F, kMute, "All Gold Skulltulas found");
    const char* remaining = "Amount remaining";
    const float remainingX = rx + rw - 9.0F - Measure(5.0F, remaining);
    skulltulas(remainingX - 4.5F, ly, false, 6.5F);
    Text(out, remainingX, ly, 5.0F, kMute, remaining);
}

// ---- the song demo (Quest Status): a song chosen plays, as on the 3DS screen - each note appears on the staff
// with its sound. Its notes' times are the game's own playback table (kSongPlayback: 20 entries of 8
// bytes a song - the note in semitones over middle C (2 D, 5 F, 9 A, 11 B, 14 the high D; 0xFF a rest), its length
// in sixtieths of a second, its volume - in the songs' table order). Its sound is the game's own Ocarina
// instrument (NA_SE_OC_OCARINA's: BANK_ITEM program 12, read from the sound archive at start by
// ReadOot3dSoundInstrument), each note rendered at key 60 + the note with the instrument's envelope and release.
// The window host mixes it on a channel of its own (VrPauseSongDemoPcm), so the panel's own sounds are never cut
// off or held up. ------
struct SongDemo {
    int Item = -1;                        // The song playing (-1 none)
    std::chrono::steady_clock::time_point Started;
    std::vector<float> NoteAt, NoteEnd;   // Each sounding note's start and end, seconds
    std::vector<int> NotePitch, NoteVolume;
    float Length = 0.0F;
    uint64_t Serial = 0;                  // Changes with each start and stop (the host's voice follows it)
    std::vector<int16_t> Pcm;             // Its whole sound, stereo, at PcmRate (made when the host first asks)
    uint32_t PcmRate = 0;
    uint64_t PcmSerial = 0;
    // Until when the host's voice may still sound - the reverb's tail outlasts the song (the serial is not
    // changed when a demo ends by itself)
    std::chrono::steady_clock::time_point SoundsUntil;
} gDemo;
// The Ocarina's instrument (SetVrPauseOcarina; empty: the demo is silent) and the game's effect bus A reverb
// (empty: the demo is dry)
std::optional<Oot3dNativeGame::GameInstrument> gOcarina;
std::optional<Oot3dNativeGame::NativeAudioReverbEffect> gOcarinaReverb;
// The picture runs this far behind the request: the host has the sound a moment ahead in its output
constexpr float kDemoLead = 0.12F;

void StopSongDemo(const char* why) {
    const auto now = std::chrono::steady_clock::now();
    const bool tail = gDemo.Item < 0 && now < gDemo.SoundsUntil;   // A finished song's reverb tail: cut too
    if (gDemo.Item < 0 && !tail) return;
    std::fprintf(stderr, "TRIAEVUM_VR pause panel: song demo%s stopped (%s)\n", tail ? "'s reverb tail" : "", why);
    gDemo.Item = -1;
    gDemo.SoundsUntil = now;
    ++gDemo.Serial;
}

void StartSongDemo(int item) {
    static constexpr int kTable[12] = {0, 1, 2, 3, 4, 5, 8, 7, 6, 9, 10, 11};   // By item 0x5A..0x65
    const auto& song = g.Save.SongPlayback[kTable[item - 0x5A]];
    gDemo.NoteAt.clear(), gDemo.NoteEnd.clear(), gDemo.NotePitch.clear(), gDemo.NoteVolume.clear();
    float t = 0.0F;
    for (int entry = 0; entry < 20; ++entry) {
        const int note = song[entry][0], length = song[entry][2] | song[entry][3] << 8;
        if (length == 0) break;
        const float seconds = static_cast<float>(length) / 60.0F;
        if (note != 0xFF) {
            gDemo.NoteAt.push_back(t), gDemo.NoteEnd.push_back(t + seconds);
            gDemo.NotePitch.push_back(note), gDemo.NoteVolume.push_back(song[entry][4]);
        }
        t += seconds;
    }
    if (gDemo.NoteAt.empty()) return;
    gDemo.Item = item, gDemo.Length = t, gDemo.Started = std::chrono::steady_clock::now();
    ++gDemo.Serial;
    std::fprintf(stderr, "TRIAEVUM_VR pause panel: song demo: %s, %zu notes, %.2f s\n", Name(item).c_str(), gDemo.NoteAt.size(),
                 static_cast<double>(t));
}

// The demo's place now: the note sounding (-1 before the first, the count when it is over)
int SongDemoNote(int* count) {
    if (count != nullptr) *count = static_cast<int>(gDemo.NoteAt.size());
    if (gDemo.Item < 0) return -1;
    const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - gDemo.Started).count() - kDemoLead;
    if (t > gDemo.Length + 0.25F) {
        std::fprintf(stderr, "TRIAEVUM_VR pause panel: song demo over\n");
        gDemo.Item = -1;   // Its sound has run out by itself: the serial stays
        return -1;
    }
    int note = -1;
    for (size_t index = 0; index < gDemo.NoteAt.size(); ++index)
        if (t >= gDemo.NoteAt[index]) note = static_cast<int>(index);
    return note;
}

// A song's notes on a staff (the game's own table, Snapshot.Songs; `top` the top line, `step` between the lines), each
// the Quest controller's glyph that plays it in VR - as the Ocarina's own staff shows them (oot3d_vr_input: a stick
// pushed for the four C notes, A for the A note) - at its pitch: the A note the D under the staff, C-down F, C-right
// A, C-left B, C-up the D on the fourth line. A song not learned yet: the staff only.
// `lit` (the song's demo): the note sounding now (0 the first) - it glows, the ones before it are solid, the ones
// still to come faint; -1 every note solid.
void SongStaff(std::vector<UiPrimitive>& out, int item, float x, float top, float w, bool owned, float step = 4.2F,
               float glyphH = 9.0F, int lit = -1, bool waiting = false) {
    for (int line = 0; line < 5; ++line)
        Fill(out, x, top + static_cast<float>(line) * step - 0.25F, w, 0.5F, Hex(kMute, 0.6F), kLRaise);
    if (!owned) return;
    static constexpr int kTable[12] = {0, 1, 2, 3, 4, 5, 8, 7, 6, 9, 10, 11};   // By item 0x5A..0x65
    const uint8_t* song = g.Save.Songs[kTable[item - 0x5A]];
    const int count = song[0];
    if (count < 1 || count > 8) return;
    static constexpr float kPitch[5] = {-1.0F, 1.0F, 3.0F, 4.0F, 6.0F};   // Half-steps over the bottom line
    static constexpr Menu::ButtonGlyphIcon kGlyph[5] = {Menu::ButtonGlyphIcon::VrButtonA, Menu::ButtonGlyphIcon::VrStickDown,
                                                        Menu::ButtonGlyphIcon::VrStickRight, Menu::ButtonGlyphIcon::VrStickLeft,
                                                        Menu::ButtonGlyphIcon::VrStickUp};
    const float spacing = std::min(glyphH * 1.9F, (w - 16.0F) / static_cast<float>(count));
    const float bottom = top + 4.0F * step;
    Menu::ButtonGlyphColors colours;
    colours.Body = {0.86F, 0.87F, 0.89F, 1.0F};   // The Quest 3 controller's pale shell, as on the Ocarina's staff
    for (int note = 0; note < count; ++note) {
        const int button = song[1 + note];
        if (button > 4) continue;
        const float cx = x + w * 0.5F + (static_cast<float>(note) - static_cast<float>(count - 1) * 0.5F) * spacing;
        const float cy = bottom - kPitch[button] * step * 0.5F;
        // `waiting`: the demo asked for, its first note not sounding yet - every note still to come
        const bool now = lit >= 0 && note == lit && !waiting, later = lit >= 0 && (note > lit || waiting);
        if (now) {
            Circle(out, cx, cy, glyphH * 0.66F, Hex(0xFFD860, 0.9F), kLHover);
            Fill(out, cx + glyphH * 0.72F, top - step * 0.4F, 0.7F, 4.8F * step, Hex(kGold, 0.9F), kLHover);
        }
        Menu::AppendButtonGlyph(out, Menu::ButtonGlyph::Symbol(kGlyph[button]), cx, cy, now ? glyphH * 1.12F : glyphH,
                                later ? 0.3F : 1.0F, kLIcon, Menu::ButtonGlyphCellForPixels(glyphH * 4.0F), colours);
    }
}

// A name on one line: made smaller when it would run off (`width` the room)
float Fitted(float size, const std::string& text, float width, bool heading = true) {
    return std::min(size, size * width / std::max(1.0F, Measure(size, text, heading)));
}

// Quest Status: the quest items in one card (medallions above; the stones, the treasures, the Gold Skulltulas' count and
// the heart pieces beneath), Equipment (a gold frame marks what is worn), Upgrades; the songs and, under them, the card
// of what is pointed at or chosen - a song's notes, an item's own text
void DrawQuest(std::vector<UiPrimitive>& out, const std::optional<oot3d::ui::UiTextureIdentity>& icons, float x0, float y0,
               float w, float h) {
    const auto& s = g.Save;
    const float leftW = 165.0F, gap = 3.75F;
    // An icon that can be pointed at, a count beside it; one not obtained: its place blank, nothing to point at
    const auto slot = [&](int item, float cx, float cy, float side, bool owned, const std::string& count = {}) {
        if (!owned) return;
        const int id = kHitItem + item;
        if (Hovered(id) || g.Shown == id) Circle(out, cx, cy, side * 0.62F, Hex(0xFFE9A0, Hovered(id) ? 0.75F : 0.45F), kLHover);
        Icon(out, icons, item, cx, cy, side);
        if (!count.empty()) Text(out, cx + side * 0.56F, cy + 0.5F, 7.4F, kText, count, Menu::TextAlign::Left, true);
        g.Hits.push_back({cx - side * 0.55F, cy - side * 0.55F, side * 1.1F, side * 1.1F, id});
    };
    // Quest Items
    float y = y0;
    Card(out, x0, y, leftW, 83.0F, "Quest Items");
    for (int index = 0; index < 6; ++index)
        slot(0x66 + index, x0 + 17.0F + static_cast<float>(index) * 26.2F, y + 30.0F, 19.0F, QuestBit(index));
    const float ry2 = y + 62.0F;
    for (int index = 0; index < 3; ++index)
        slot(0x6C + index, x0 + 15.5F + static_cast<float>(index) * 18.6F, ry2, 16.0F, QuestBit(18 + index));
    slot(0x6F, x0 + 72.0F, ry2, 16.0F, QuestBit(21));
    slot(0x70, x0 + 91.0F, ry2, 16.0F, QuestBit(22));
    char text[32];
    std::snprintf(text, sizeof text, "%d", s.Skulltulas);
    slot(0x71, x0 + 110.0F, ry2, 15.0F, QuestBit(23) || s.Skulltulas > 0, text);
    std::snprintf(text, sizeof text, "%u/4", (s.Quest >> 28) & 0xFU);
    slot(0x73, x0 + 138.0F, ry2, 15.0F, true, text);
    // Equipment: swords, shields, tunics, boots - a gold frame marks what is worn
    y += 83.0F + gap;
    const float equipH = 45.25F;
    Card(out, x0, y, leftW, equipH, "Equipment");
    static constexpr int kGear[4][3] = {{0x3B, 0x3C, 0x3D}, {0x3E, 0x3F, 0x40}, {0x41, 0x42, 0x43}, {0x44, 0x45, 0x46}};
    for (int type = 0; type < 4; ++type)
        for (int value = 1; value <= 3; ++value) {
            const float cx = x0 + 13.0F + static_cast<float>(type * 3 + value - 1) * 12.64F, cy = y + 23.5F;
            const bool owned = type == 0 && value == 3 ? OwnedEquip(0, 3) || OwnedEquip(0, 4) : OwnedEquip(type, value);
            const int item = kGear[type][value - 1], id = kHitItem + item;
            if (!owned) continue;   // Not obtained: its place blank
            if (WornEquip(type) == value) {
                Round(out, cx - 6.4F, cy - 6.4F, 12.8F, 12.8F, 2.6F, Hex(0xFFE9A0, 0.55F), kLRaise);
                Outline(out, cx - 6.6F, cy - 6.6F, 13.2F, 13.2F, 2.8F, 0.9F, Hex(kGold), kLHover);
            } else if (Hovered(id) || g.Shown == id) {
                Round(out, cx - 6.2F, cy - 6.2F, 12.4F, 12.4F, 2.6F, Hex(0xFFE9A0, Hovered(id) ? 0.75F : 0.45F), kLRaise);
            }
            Icon(out, icons, item, cx, cy, 11.6F);
            g.Hits.push_back({cx - 6.3F, cy - 7.0F, 12.6F, 14.0F, id});
        }
    Text(out, x0 + 9.0F, y + 35.5F, 5.2F, kMute, "Hold Y for the equipment quick menu");
    // Upgrades
    y += equipH + gap;
    Card(out, x0, y, leftW, y0 + h - y, "Upgrades");
    const int strength = Upgrade(6), scale = Upgrade(9), wallet = std::min(Upgrade(12, 2), 2), quiver = Upgrade(0), bombs = Upgrade(3),
              bullets = Upgrade(14);
    const int ups[6] = {strength > 0 ? 0x4F + strength : 0x50, scale > 0 ? 0x52 + scale : 0x53, wallet > 0 ? 0x55 + wallet : 0x56,
                        quiver > 0 ? 0x49 + quiver : 0x4A, bombs > 0 ? 0x4C + bombs : 0x4D, bullets > 0 ? 0x46 + bullets : 0x47};
    const bool have[6] = {strength > 0, scale > 0, wallet > 0, quiver > 0, bombs > 0, bullets > 0};
    for (int index = 0; index < 6; ++index)
        slot(ups[index], x0 + 17.0F + static_cast<float>(index) * 26.2F, y + 27.0F, 19.0F, have[index]);
    // Songs
    const float rx = x0 + leftW + 4.75F, rw = w - leftW - 4.75F;
    const float songsH = 83.0F, songPitch = 10.8F;
    Card(out, rx, y0, rw, songsH, "Songs");
    static constexpr int kSongs[12] = {0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x5F};
    // Two columns, each as wide as its longest name needs, what is left over shared between them
    constexpr float kSongSize = 6.8F, kNameAt = 24.0F, kColumnsPad = 5.0F;
    float nameW[2] = {0.0F, 0.0F};
    for (int index = 0; index < 12; ++index) nameW[index / 6] = std::max(nameW[index / 6], Measure(kSongSize, Name(kSongs[index])));
    const float columnsW = rw - 2.0F * kColumnsPad;
    const float spare = std::max(0.0F, columnsW - (2.0F * kNameAt + nameW[0] + nameW[1])) * 0.5F;
    const float leftColumnW = std::min(kNameAt + nameW[0] + spare, columnsW * 0.5F + 12.0F);
    for (int index = 0; index < 12; ++index) {
        const int item = kSongs[index];
        const bool owned = QuestBit(6 + (item - 0x5A));
        const int column = index / 6;
        const float cx = rx + kColumnsPad + (column == 0 ? 0.0F : leftColumnW);
        const float cw = column == 0 ? leftColumnW : columnsW - leftColumnW;
        const float cy = y0 + 18.8F + static_cast<float>(index % 6) * songPitch;
        const int id = kHitItem + item;
        if (!owned) continue;   // Not learned: its place blank
        if (g.Shown == id) {
            Round(out, cx, cy - 5.3F, cw - 1.0F, 10.6F, 3.0F, Hex(0xFFE9A0, 0.8F), kLRaise);
            Outline(out, cx - 0.2F, cy - 5.5F, cw - 0.6F, 11.0F, 3.2F, 0.8F, Hex(kGold), kLHover);
        } else if (Hovered(id)) {
            Round(out, cx, cy - 5.3F, cw - 1.0F, 10.6F, 3.0F, Hex(0xFFE9A0, 0.6F), kLRaise);
        }
        SongPlaque(out, item, cx + 11.5F, cy, 16.5F, false);
        Text(out, cx + kNameAt, cy, kSongSize, kText, Name(item));
        g.Hits.push_back({cx, cy - 5.45F, cw - 1.0F, 10.9F, id});
    }
    // The card of what is pointed at (or was chosen)
    const float dy = y0 + songsH + gap, dh = y0 + h - dy;
    Card(out, rx, dy, rw, dh, "");
    const int shown = (g.Hover >= kHitItem && g.Hover < kHitInventory ? g.Hover : g.Shown) - kHitItem;
    if (shown < 0) return;
    // A song: its plaque and name over its notes (one not learned: the card blank)
    if (shown >= 0x5A && shown <= 0x65) {
        const bool owned = QuestBit(6 + (shown - 0x5A));
        if (!owned) return;
        const std::string name = Name(shown);
        SongPlaque(out, shown, rx + 18.0F, dy + 13.5F, 22.0F, false);
        Text(out, rx + 33.5F, dy + 13.5F, Fitted(9.5F, name, rw - 85.0F), kText, name, Menu::TextAlign::Left, true);
        // Its demo: the note sounding lit, those to come faint; "Playing..." and which note it is
        int count = 0;
        const int note = gDemo.Item == shown ? SongDemoNote(&count) : -1;
        const bool playing = gDemo.Item == shown;
        SongStaff(out, shown, rx + 8.0F, dy + 28.0F, rw - 16.0F, owned, 9.2F, 13.0F, playing ? std::max(note, 0) : -1,
                  playing && note < 0);
        if (playing) {
            Stone(out, VrStone::Amber, rx + rw - 47.0F, dy + 6.5F, 39.0F, 14.0F, kLRaise, 4.5F);
            OutlinedText(out, rx + rw - 27.5F, dy + 13.5F, 7.0F, "Playing...");
            char text[32];
            std::snprintf(text, sizeof text, "Note %d of %d", std::clamp(note + 1, 1, count), count);
            Text(out, rx + 8.0F, dy + dh - 9.5F, 6.2F, kMute, text);
        }
        return;
    }
    // An item: its icon, its name and its count beside it; under them its description, the game's own text, whole
    const std::string name = Name(shown), status = ItemStatus(shown), description = Description(shown);
    Box(out, rx + 8.0F, dy + 7.0F, 26.0F, 26.0F, 5.0F, Hex(0x5A3C14, 0.16F), kLRaise);
    Icon(out, icons, shown, rx + 21.0F, dy + 20.0F, 23.0F);
    Text(out, rx + 40.0F, dy + (status.empty() ? 20.0F : 15.0F), Fitted(10.0F, name, rw - 48.0F), kText, name,
         Menu::TextAlign::Left, true);
    if (!status.empty()) Text(out, rx + 40.0F, dy + 27.0F, 6.6F, kGold, status);
    if (!description.empty()) {
        const auto lines = Menu::WrapText(Menu::FontStyle::Body, 6.8F, description, rw - 16.0F);
        float ly = dy + 44.0F;
        for (const auto& line : lines) {
            if (ly > dy + dh - 5.0F) break;
            Text(out, rx + 8.0F, ly, 6.8F, kText, line, Menu::TextAlign::Left, false, 0.9F);
            ly += 9.0F;
        }
    }
}

// ---- Items: the game's own 24 slots to look at (nothing is put on a button here: the wheels choose in play; no
// marks for an item's place on a wheel) ----
// How an item is used in VR, in a line or two (the hands' own ways: oot3d_vr_combat.cpp, oot3d_vr_input.cpp,
// oot3d_vr_wheel.cpp); empty for one with no way of its own - the card then has the game's own text
std::string HowToUse(int item) {
    const bool trigger = Fast::Vr::CurrentSettings().BottleTrigger;   // A bottle is used by it
    switch (item) {
    case 0x00: return "Use it with the trigger.";
    case 0x01: return "Hold the trigger to draw, then release in a throw.";
    case 0x02: return "Hold the trigger to draw, then release in a throw or drop.";
    case 0x03:
        return "Reach your bow hand over its shoulder and pull the trigger to take it out. Pull the string back with your "
               "other hand's trigger and let go to shoot.";
    case 0x04: case 0x0C: case 0x12:
        return "While you draw the bow, a short squeeze of the grip changes the arrow. Magic arrows use magic.";
    case 0x05: case 0x0D: case 0x13: return "Cast it with the trigger. It uses magic.";
    case 0x06:
        return "Reach your slingshot hand over its shoulder and pull the trigger to take it out. Pull the band back with "
               "your other hand's trigger and let go.";
    case 0x07: case 0x08:
        return "Raise your shield hand to your mouth and pull its trigger, or pick it on the gear wheel. Push a stick up, "
               "down, left or right, or press A, for the notes. B stops.";
    case 0x09: return "Hold the trigger to draw, then place it on the ground and let go. It runs the way your hand points.";
    case 0x0A: case 0x0B: return "Point your hand and pull the trigger.";
    case 0x0E: return "Hold the trigger, throw, and let go.";
    case 0x0F: return "Pick it on the gear wheel to look through it, and again to put it away. It uses magic.";
    case 0x10: return "Plant one in soft soil with the trigger.";
    case 0x11: return "Swing it down hard. It is heavy in one hand: hold it with your other hand's grip too.";
    case 0x14: return "Sweep the opening through what you want to catch.";
    case 0x15: case 0x16: case 0x17: case 0x1A: case 0x1F: case 0x20:
        return trigger ? "Drink it with the trigger." : "Shake it upside down above your mouth to drink.";
    case 0x18: case 0x19: case 0x1C: case 0x1D:
        return trigger ? "Let it out with the trigger." : "Turn it upside down and shake it to let it out.";
    case 0x1B: case 0x1E: return "Use it with the trigger.";
    default: break;
    }
    if (item >= 0x24 && item <= 0x2B)
        return "Pick it on the gear wheel to wear it, and again to take it off.";
    if (item >= 0x21 && item <= 0x37) return "Pick it on the gear wheel to hold it out.";
    return {};
}

// The item a slot shows: the bow's slot the plain bow, whichever magic arrow the game last had on it (0x38..0x3A) -
// in VR the arrow is changed as the bow is drawn
int ShownItem(int item) { return item >= 0x38 && item <= 0x3A ? 0x03 : item; }

void DrawItems(std::vector<UiPrimitive>& out, const std::optional<oot3d::ui::UiTextureIdentity>& icons, float x0, float y0,
               float w, float h) {
    const auto& s = g.Save;
    const float gridW = 249.5F;
    Card(out, x0, y0, gridW, h, "Inventory");
    constexpr float kCellW = 37.25F, kCellH = 37.5F, kStepX = 40.0F, kStepY = 40.0F;
    for (int slot = 0; slot < 24; ++slot) {
        const float cx = x0 + 6.5F + static_cast<float>(slot % 6) * kStepX, cy = y0 + 14.0F + static_cast<float>(slot / 6) * kStepY;
        const int item = s.Inventory[slot] == 0xFFU ? -1 : ShownItem(s.Inventory[slot]), id = kHitInventory + slot;
        const bool chosen = item >= 0 && (Hovered(id) || (g.ItemSlot == slot && !(g.Hover >= kHitInventory && g.Hover < kHitInventory + 24)));
        Round(out, cx, cy, kCellW, kCellH, 4.0F, chosen ? Hex(0xFFE9A0, 0.85F) : Hex(0x5A3C14, 0.12F), kLRaise);
        if (chosen) Outline(out, cx - 0.4F, cy - 0.4F, kCellW + 0.8F, kCellH + 0.8F, 4.2F, 1.0F, Hex(kGold), kLHover);
        if (item < 0) continue;
        Icon(out, icons, item, cx + kCellW * 0.5F, cy + kCellH * 0.5F - 0.5F, 28.0F);
        if (s.Ammo[slot] >= 0) {
            const bool full = s.Capacity[slot] > 0 && s.Ammo[slot] >= s.Capacity[slot];
            Text(out, cx + kCellW - 3.0F, cy + kCellH - 5.5F, 7.0F, s.Ammo[slot] == 0 ? kMute : full ? kGreen : kText,
                 std::to_string(s.Ammo[slot]), Menu::TextAlign::Right, true);
        }
        g.Hits.push_back({cx, cy, kCellW, kCellH, id});
    }
    // The details of the slot pointed at (or chosen)
    const float dx = x0 + gridW + 5.25F, dw = w - gridW - 5.25F;
    Card(out, dx, y0, dw, h, "");
    int slot = g.Hover >= kHitInventory && g.Hover < kHitInventory + 24 ? g.Hover - kHitInventory : g.ItemSlot;
    if (slot >= 0 && s.Inventory[slot] == 0xFFU) slot = -1;
    if (slot < 0) return;
    const int item = ShownItem(s.Inventory[slot]);
    Box(out, dx + 7.0F, y0 + 13.0F, 32.0F, 32.0F, 5.0F, Hex(0x5A3C14, 0.14F), kLRaise);
    Icon(out, icons, item, dx + 23.0F, y0 + 29.0F, 28.0F);
    const std::string name = Name(item);
    std::string count;
    if (s.Ammo[slot] >= 0) {
        static constexpr std::pair<int, const char*> kUnits[7] = {{0, "sticks"}, {1, "nuts"}, {2, "bombs"}, {3, "arrows"},
                                                                 {6, "seeds"},  {8, "Bombchus"}, {14, "beans"}};
        const char* unit = "";
        for (const auto& [at, word] : kUnits)
            if (at == slot) unit = word;
        char text[64];
        if (s.Capacity[slot] > 0) std::snprintf(text, sizeof text, "%d of %d %s", s.Ammo[slot], s.Capacity[slot], unit);
        else std::snprintf(text, sizeof text, "%d %s", s.Ammo[slot], unit);
        count = text;
    }
    const float nameW = dw - 51.0F;
    const auto nameLines = Menu::WrapText(Menu::FontStyle::Heading, 10.0F, name, nameW);
    if (nameLines.size() <= 1U || !count.empty()) {
        Text(out, dx + 44.0F, y0 + (count.empty() ? 29.0F : 25.0F), Fitted(10.0F, name, nameW), kText, name, Menu::TextAlign::Left, true);
    } else {   // A long name with no count under it: on two lines
        Text(out, dx + 44.0F, y0 + 23.5F, Fitted(9.0F, nameLines[0], nameW), kText, nameLines[0], Menu::TextAlign::Left, true);
        std::string rest;
        for (size_t i = 1; i < nameLines.size(); ++i) rest += (i > 1U ? " " : "") + nameLines[i];
        Text(out, dx + 44.0F, y0 + 34.5F, Fitted(9.0F, rest, nameW), kText, rest, Menu::TextAlign::Left, true);
    }
    if (!count.empty()) Text(out, dx + 44.0F, y0 + 36.5F, 6.6F, kGold, count);
    // How it is used in VR (an item with no way of its own: the game's own text)
    std::string how = HowToUse(item);
    if (how.empty()) how = Description(item);
    float ly = y0 + 56.0F;
    float bottom = y0 + h - 8.0F;
    // The randomizer: several trade items of one kind, the carried one framed. Chosen again, he takes the next.
    if (const uint32_t owned = slot >= 22 ? s.Trades[slot - 22] : 0U; std::popcount(owned) > 1) {
        const float step = std::min(15.0F, (dw - 14.0F) / static_cast<float>(std::popcount(owned)));
        bottom -= 34.0F;
        Text(out, dx + 7.0F, bottom + 10.0F, 6.6F, kGold, "Select again to carry another:");
        float ix = dx + 7.0F + step * 0.5F;
        for (int at = 0; at < 11; ++at) {
            if ((owned >> at & 1U) == 0U) continue;
            const int other = (slot == 22 ? 0x2D : 0x21) + at;
            if (other == item) Outline(out, ix - step * 0.5F, bottom + 15.0F, step, step, 2.0F, 0.8F, Hex(kGold), kLHover);
            Icon(out, icons, other, ix, bottom + 15.0F + step * 0.5F, step - 1.5F);
            ix += step;
        }
    }
    for (const auto& line : Menu::WrapText(Menu::FontStyle::Body, 6.6F, how, dw - 14.0F)) {
        if (ly > bottom) break;
        Text(out, dx + 7.0F, ly, 6.6F, kText, line), ly += 8.8F;
    }
}

// ---- the Boss Challenge's modes ----------------------------------------------------------------
constexpr const char* kBossNames[9] = {"Gohma", "King Dodongo", "Barinade", "Phantom Ganon", "Volvagia",
                                       "Morpha", "Bongo Bongo", "Twinrova", "Gauntlet"};
// On the plaques: two lines where the 3DS plaque has them
constexpr const char* kBossPlaque[9][2] = {{"Gohma", ""}, {"King", "Dodongo"}, {"Barinade", ""}, {"Phantom", "Ganon"},
                                           {"Volvagia", ""}, {"Morpha", ""}, {"Bongo", "Bongo"}, {"Twinrova", ""},
                                           {"Gauntlet", ""}};
constexpr const char* kBossTitles[9] = {"Gohma, Parasitic Armoured Arachnid", "King Dodongo, Infernal Dinosaur",
                                        "Barinade, Bio-Electric Anemone",    "Phantom Ganon, Evil Spirit from Beyond",
                                        "Volvagia, Subterranean Lava Dragon", "Morpha, Giant Aquatic Amoeba",
                                        "Bongo Bongo, Phantom Shadow Beast",  "Twinrova, Sorceress Sisters",
                                        "The Gauntlet - beat them all!"};

// A time in game frames (30 a second) as m:ss.cc
std::string BossTime(uint32_t frames) {
    const uint32_t centis = static_cast<uint32_t>(static_cast<uint64_t>(frames) * 100U / 30U);
    char text[32];
    std::snprintf(text, sizeof text, "%02u:%02u.%02u", centis / 6000U, centis / 100U % 60U, centis % 100U);
    return text;
}

// A picture the host made, by name (oot3d_vr_stone.h), a part of it at x, y, w, h
void HostPiece(std::vector<UiPrimitive>& out, const char* name, float texW, float texH, float sx, float sy, float sw, float sh,
               float x, float y, float w, float h, uint32_t layer) {
    if (name == nullptr) return;
    Piece(out, oot3d::ui::UiTextureIdentity{0U, 0U, name}, texW, texH, sx, sy, sw, sh, x, y, w, h, layer);
}

// A boss's plaque: its stone and name; greyed when it is not beaten yet
void BossPlaque(std::vector<UiPrimitive>& out, int entry, float x, float y, float w, float h, bool available, bool chosen,
                int id) {
    if (chosen) Round(out, x - 2.0F, y - 2.0F, w + 4.0F, h + 4.0F, 5.0F, Hex(0xFFF2B0, 0.95F), kLCard);
    else if (available && Hovered(id)) Round(out, x - 1.5F, y - 1.5F, w + 3.0F, h + 3.0F, 5.0F, Hex(0xFFF2B0, 0.6F), kLCard);
    Stone(out, kVrBossStones[entry], x, y, w, h, kLRaise, 6.0F);
    if (!available) Round(out, x + 1.0F, y + 1.0F, w - 2.0F, h - 2.0F, 4.0F, Hex(0x18120C, 0.62F), kLHover);
    const auto& lines = kBossPlaque[entry];
    const float size = 8.0F;
    if (lines[1][0] == '\0') OutlinedText(out, x + w * 0.5F, y + h * 0.5F, size, lines[0]);
    else {
        OutlinedText(out, x + w * 0.5F, y + h * 0.5F - size * 0.55F, size, lines[0]);
        OutlinedText(out, x + w * 0.5F, y + h * 0.5F + size * 0.55F, size, lines[1]);
    }
    if (available && id >= 0) g.Hits.push_back({x, y, w, h, id});
}

void BossTitle(std::vector<UiPrimitive>& out, float W, const char* title) {
    OutlinedText(out, W * 0.5F, 20.0F, 13.0F, title);
}

void DrawBossSelect(std::vector<UiPrimitive>& out, float W) {
    const auto& b = g.Boss;
    BossTitle(out, W, "Boss Challenge");
    const float pw = 62.0F, ph = 22.0F, gx = 5.0F, gy = 6.0F, gridX = 14.0F, gridY = 36.0F;
    for (int entry = 0; entry < 9; ++entry)
        BossPlaque(out, entry, gridX + static_cast<float>(entry % 3) * (pw + gx), gridY + static_cast<float>(entry / 3) * (ph + gy),
                   pw, ph, b.Available[entry], entry == g.BossSel, kHitBossPlaque + entry);
    // The rules
    const float rulesY = gridY + 3.0F * (ph + gy) + 2.0F, rulesW = 3.0F * pw + 2.0F * gx;
    Card(out, gridX, rulesY, rulesW, 44.0F, "Rules");
    const auto lines = Menu::WrapText(Menu::FontStyle::Body, 6.4F,
                                      "Fight your opponents...again! Take the Gauntlet if you're up to taking them out in a row!",
                                      rulesW - 16.0F);
    float ly = rulesY + 20.0F;
    for (const auto& line : lines) Text(out, gridX + 8.0F, ly, 6.4F, kText, line), ly += 8.4F;
    // The chosen boss: its portrait and records
    const float cx = gridX + rulesW + 12.0F, cw = W - cx - 14.0F;
    Card(out, cx, 34.0F, cw, 134.0F, g.BossSel >= 0 ? kBossTitles[g.BossSel] : "");
    if (g.BossSel >= 0) {
        // At most 88 high: on the cinema's wider canvas the card is wider, its records still under the portrait
        const float ih = std::min((cw - 16.0F) * 240.0F / 400.0F, 88.0F), iw = ih * 400.0F / 240.0F;
        HostPiece(out, VrBossPortrait(g.BossSel), 1024.0F, 256.0F, 0.0F, 0.0F, 400.0F, 240.0F, cx + (cw - iw) * 0.5F, 48.0F, iw, ih,
                  kLIcon);
        const float ry = 48.0F + ih + 8.0F;
        const bool cleared = b.Clears[g.BossSel] > 0;
        Text(out, cx + 8.0F, ry, 5.4F, kMute, "BEST TIME");
        Text(out, cx + 8.0F, ry + 11.0F, 12.0F, kText, cleared ? BossTime(b.Best[g.BossSel]) : "--:--.--", Menu::TextAlign::Left, true);
        char count[32];
        std::snprintf(count, sizeof count, "%u time%s", b.Clears[g.BossSel], b.Clears[g.BossSel] == 1U ? "" : "s");
        Text(out, cx + cw - 8.0F, ry, 5.4F, kMute, "CLEARED", Menu::TextAlign::Right);
        Text(out, cx + cw - 8.0F, ry + 11.0F, 9.0F, kText, count, Menu::TextAlign::Right, true);
    }
    const float bw = (cw - 6.0F) * 0.5F;
    Button(out, cx, 174.0F, bw, 32.0F, kHitBossBattle, "Battle", "", true);
    Button(out, cx + bw + 6.0F, 174.0F, bw, 32.0F, kHitBossBack, "Cancel", "", false, false, true);
}

// The fight's card: its plaque, the time so far and the best
void BossFightCard(std::vector<UiPrimitive>& out, float x, float y, float w) {
    const auto& b = g.Boss;
    Card(out, x, y, w, 42.0F, "");
    if (b.Entry >= 0) BossPlaque(out, b.Entry, x + 8.0F, y + 10.0F, 64.0F, 22.0F, true, false, -1);
    Text(out, x + 82.0F, y + 11.0F, 5.4F, kMute, "TIME");
    Text(out, x + 82.0F, y + 24.0F, 13.0F, kText, BossTime(b.Time), Menu::TextAlign::Left, true);
    if (b.Entry >= 0 && b.Clears[b.Entry] > 0)
        Text(out, x + w - 8.0F, y + 24.0F, 6.4F, kMute, "Best " + BossTime(b.Best[b.Entry]), Menu::TextAlign::Right);
}

void DrawBossFight(std::vector<UiPrimitive>& out, float W) {
    BossTitle(out, W, "Boss Challenge");
    const float w = 230.0F, x = (W - w) * 0.5F;
    BossFightCard(out, x, 34.0F, w);
    Button(out, x, 84.0F, w, 36.0F, kHitBossContinue, "Continue", "Back to the fight", false, false, false, true);
    Button(out, x, 126.0F, w, 36.0F, kHitBossTryAgain, "Try again", "Start this fight over", true);
    Button(out, x, 168.0F, w, 36.0F, kHitBossQuit, "Quit to boss selection", "The time is not kept", false, false, true);
}

void DrawBossResult(std::vector<UiPrimitive>& out, float W) {
    const auto& b = g.Boss;
    // The game's own banner: "CHALLENGE CLEARED!" or "CHALLENGE FAILED", and "NEW RECORD!"
    if (VrBossPartsLoaded()) {
        const float bw = b.Cleared ? 220.0F : 205.0F, bh = bw * (b.Cleared ? 40.0F / 296.0F : 38.0F / 276.0F);
        HostPiece(out, kVrBossParts, 512.0F, 256.0F, b.Cleared ? 208.0F : 218.0F, b.Cleared ? 118.0F : 164.0F,
                  b.Cleared ? 296.0F : 276.0F, b.Cleared ? 40.0F : 38.0F, (W - bw) * 0.5F, 8.0F, bw, bh, kLIcon);
        if (b.NewRecord)
            HostPiece(out, kVrBossParts, 512.0F, 256.0F, 384.0F, 0.0F, 104.0F, 54.0F, (W + bw) * 0.5F - 50.0F, 34.0F, 52.0F, 27.0F,
                      kLText);
    } else {
        BossTitle(out, W, b.Cleared ? "Challenge cleared!" : "Challenge failed");
    }
    const float w = 300.0F, x = (W - w) * 0.5F, y = 46.0F, h = 116.0F;
    Card(out, x, y, w, h, "");
    const float iw = 160.0F, ih = 96.0F;
    if (b.Entry >= 0) HostPiece(out, VrBossPortrait(b.Entry), 1024.0F, 256.0F, 0.0F, 0.0F, 400.0F, 240.0F, x + 10.0F, y + 10.0F, iw, ih, kLIcon);
    const float tx = x + iw + 22.0F;
    Text(out, tx, y + 22.0F, 5.8F, kMute, b.Entry >= 0 ? kBossNames[b.Entry] : "", Menu::TextAlign::Left, false, 1.0F, true);
    Text(out, tx, y + 40.0F, 5.4F, kMute, "YOUR TIME");
    Text(out, tx, y + 54.0F, 14.0F, kText, BossTime(b.Time), Menu::TextAlign::Left, true);
    if (b.Entry >= 0 && b.BestBefore > 0)
        Text(out, tx, y + 72.0F, 6.2F, kMute, (b.NewRecord ? "Best was " : "Best ") + BossTime(b.BestBefore));
    const float bw = (w - 8.0F) * 0.5F;
    Button(out, x, 172.0F, bw, 34.0F, kHitBossTryAgain, "Try again", "", true);
    Button(out, x + bw + 8.0F, 172.0F, bw, 34.0F, kHitBossBack, "Back to Link's House", "", false, false, true);
}

// The game over, in place of its 3DS page: the game's question as the game asks it, its two answers on stones. The
// buttons only once the question has been up a moment (kGameOverReady frames): a press already held, or made as it
// appears, never answers what was not seen yet.
constexpr int kGameOverReady = 18;
void DrawGameOver(std::vector<UiPrimitive>& out, float W) {
    OutlinedText(out, W * 0.5F, 34.0F, 20.0F, "GAME OVER");
    const float w = 300.0F, x = (W - w) * 0.5F;
    const char* question = nullptr;
    const char* yes = "Yes";
    const char* no = "No";
    const char *yesSub = "", *noSub = "";
    switch (g.GameOver) {
    case VrGameOverQuestion::Save:
        question = "Save your progress?";
        yesSub = "Write it to your file", noSub = "Do not save";
        break;
    case VrGameOverQuestion::Continue:
        question = "Continue playing?";
        yesSub = "Try again from the entrance", noSub = "Back to the title screen";
        break;
    case VrGameOverQuestion::Saving: question = "Saving..."; break;
    default: break;
    }
    if (question == nullptr) return;
    Card(out, x, 62.0F, w, 54.0F, "");
    OutlinedText(out, W * 0.5F, 89.0F, 13.0F, question);
    if (g.GameOver != VrGameOverQuestion::Save && g.GameOver != VrGameOverQuestion::Continue) return;
    const bool ready = g.GameOverFrames >= kGameOverReady;
    const float bw = (w - 8.0F) * 0.5F;
    Button(out, x, 130.0F, bw, 46.0F, kHitGameOverYes, yes, yesSub, true, false, false, false, !ready);
    Button(out, x + bw + 8.0F, 130.0F, bw, 46.0F, kHitGameOverNo, no, noSub, false, false, g.GameOver == VrGameOverQuestion::Continue,
           false, !ready);
}

// ---- How to play: eight topics down the left; each a few tiles (a title and a line or two - a picture only where the
// game has an icon for the thing, never a made-up one) and under them the buttons that matter there. The wording
// follows the hands' own code as it stands (oot3d_vr_input.cpp, oot3d_vr_combat.cpp, oot3d_vr_wheel.cpp);
// riding is the game's own controls. In the keys "{D}" is the sword hand's side (R; L when left-handed) and "{O}"
// the other's: the sticks and the face buttons do not swap. --------------------
enum : int { kHelpNoIcon = -1, kHelpSword = -2, kHelpShield = -3, kHelpBow = -4, kHelpOcarina = -5 };
struct HelpTile {
    const char* Title;
    const char* Text;
    int Icon;
};
struct HelpKey {
    const char* Key;
    const char* What;
};
struct HelpTopic {
    const char* Name;
    HelpTile Tiles[6];
    HelpKey Keys[14];
    const char* Note;
};
enum HelpPage { kBasics, kSword, kBow, kItems, kMusic, kClimb, kRide, kMove, kFish, kButtons, kHelpTopics };
const HelpTopic kHelp[kHelpTopics] = {
    {"The basics",
     {{"Walk", "Push the left stick. You walk the way you look - or, by a setting, the way your left hand points.", kHelpNoIcon},
      {"Turn", "Push the right stick left or right. Settings has smooth and snap turning.", kHelpNoIcon},
      {"Walk in your room", "Your own steps move Link too. Walls and drops stop him.", kHelpNoIcon},
      {"Act, talk, open", "Press A, as the game asks.", kHelpNoIcon},
      {"Pick things up", "Touch rupees, hearts and ammo with a hand.", kHelpNoIcon},
      {"Navi", "Press X when she calls, or pick her on the gear wheel (hold Y).", kHelpNoIcon}},
     {{"L stick", "Walk"}, {"R stick", "Turn"}, {"A", "Act, talk, open"}, {"X", "Navi, when she calls"},
      {"L stick click", "Recentre the view"}, {"Menu", "This menu"},
      {"B", "Back, in the game's text boxes"}},
     nullptr},
    {"Sword & shield",
     {{"Draw the sword", "Squeeze the grip behind your sword shoulder. The trigger there puts it away.", kHelpSword},
      {"Swing", "Swing or stab with your hand to strike.", kHelpNoIcon},
      {"Charged strike", "Hold the trigger to charge, then swing. The first hit uses the charge. Release to reset.", kHelpNoIcon},
      {"Shield", "Hold your other hand's grip, and hold the shield in the attack's way.", kHelpShield},
      {"Target an enemy", "With Z-targeting on in Settings, tap B to lock on and again to let go.", kHelpNoIcon},
      {"Biggoron's Sword", "Heavy in one hand: grip it with your other hand too. No shield with it.", 0x3D}},
     {{"{D} grip", "At the shoulder: draw the sword"}, {"{D} trigger", "At the shoulder: put it away"},
      {"{D} trigger", "Hold to charge, then swing"}, {"{O} grip", "Shield"}, {"B", "Lock on (Z-targeting on)"},
      {"L stick", "Walk"}, {"R stick", "Turn"}, {"A", "Act, talk, open"}},
     nullptr},
    {"Bow & hookshot",
     {{"Take out the bow", "Pull your shield hand's trigger behind its shoulder. Again to put it away.", kHelpBow},
      {"Shoot", "Take the string with your other hand's trigger, pull back and let go.", kHelpNoIcon},
      {"Magic arrows", "While you draw, a short squeeze of the grip changes the arrow.", 0x04},
      {"Hookshot", "Let the trigger go after equipping. Aim, then squeeze again to fire.", 0x0A},
      {"Boomerang", "Hold the trigger, throw and let go.", 0x0E},
      {"Aiming", "A reticle shows where the bow aims, a red dot where the hookshot will hit.", kHelpNoIcon}},
     {{"{O} trigger", "At the shoulder: bow out, or away"}, {"{D} trigger", "Take the string, let go to shoot"},
      {"{D} grip", "While drawing: change the arrow"}, {"{D} grip", "Hold: item wheel"},
      {"{D} trigger", "Fire the hookshot"}, {"{D} trigger", "Hold, throw, let go: boomerang"}},
     nullptr},
    {"Items & wheels",
     {{"Item wheel", "Hold the sword hand's grip, move your hand onto an item and let go. A quick tap puts the item away.", kHelpNoIcon},
      {"Gear wheel", "Hold Y. Move your shield hand to the gear you want and release Y.", kHelpNoIcon},
      {"Bombs and nuts", "The trigger takes one out. Throw it and let go; a still hand drops it.", 0x02},
      {"Bombchus", "Hold one near the floor and let go. It runs the way your hand points.", 0x09},
      {"Bottles", "Sweep to catch. Hold at your mouth to drink. Turn upside down and shake to pour.", 0x14},
      {"Lift and throw", "Pull a trigger by a pot, rock or bush to lift it. Throw and let go.", kHelpNoIcon}},
     {{"{D} grip", "Hold: item wheel"}, {"{D} grip", "Tap: put the item away"}, {"Left Y", "Hold for gear"},
      {"{D} trigger", "Use the item in hand"}, {"Triggers", "By a pot or rock: lift, throw"}, {"A", "Act, talk, open"}},
     nullptr},
    {"Ocarina",
     {{"Take it out", "Pull your shield hand's trigger at your mouth, or pick it on the gear wheel.", kHelpOcarina},
      {"Play", "Push either stick up, down, left or right for four notes. A is the fifth.", kHelpNoIcon},
      {"Stop", "Press B or Y to put it away.", kHelpNoIcon},
      {"Songs", "Quest Status lists your songs. Choose one there to hear it and see its notes.", kHelpNoIcon}},
     {{"{O} trigger", "At your mouth: Ocarina out"}, {"Left Y", "Hold for gear"}, {"Sticks", "Up, down, left, right: notes"},
      {"A", "The fifth note"}, {"B", "Stop playing"}, {"Y", "Stop playing"}},
     nullptr},
    {"Climbing & swimming",
     {{"Climb", "Pull a trigger at a ladder or vines to take hold, then pull yourself along.", kHelpNoIcon},
      {"Let go", "Let go with both hands to drop off.", kHelpNoIcon},
      {"Or the stick", "Walk onto a ladder without taking hold and the left stick climbs.", kHelpNoIcon},
      {"Swim", "The left stick swims, the way you look.", kHelpNoIcon},
      {"Dive", "Look down and push the left stick forward.", kHelpNoIcon},
      {"Iron Boots", "On the gear wheel. Or: both hands at your feet, head bowed, both triggers.", 0x45}},
     {{"Triggers", "At a ladder or vines: take hold"}, {"Triggers", "Both let go: drop off"}, {"L stick", "Swim; look down to dive"},
      {"Left Y", "Hold for gear (boots)"}},
     nullptr},
    {"Riding",
     {{"Mount", "Stand at Epona's side and press A.", kHelpNoIcon},
      {"Ride", "The left stick rides, the way you look.", kHelpNoIcon},
      {"Speed up", "Press A to spend a carrot.", kHelpNoIcon},
      {"Jump", "Ride straight at a fence with speed.", kHelpNoIcon},
      {"Bow", "Take it from your shoulder as on foot. Plain arrows only, and no sword.", 0x03},
      {"Get down", "Stop, then press A.", kHelpNoIcon}},
     {{"A", "Mount, carrot, get down"}, {"L stick", "Ride"}, {"{O} trigger", "At the shoulder: bow"},
      {"{D} trigger", "Take the string, let go to shoot"}},
     nullptr},
    {"Moving objects",
     {{"Get close", "Face a movable object. Keep a hand free to grab it.", kHelpNoIcon},
      {"Push or pull", "Hold a trigger and move the left stick. Release to let go.", kHelpNoIcon},
      {"Lift", "Hold a trigger near the base of a heavy object. Release to heave it.", kHelpNoIcon},
      {"Strength", "Large rocks need Silver Gauntlets. Heavy pillars need Golden Gauntlets.", kHelpNoIcon},
      {"Grab markers", "Side arrows mean push or pull. An upward arrow means lift.", kHelpNoIcon},
      {"Small objects", "Reach for a pot or rock. Hold a trigger to carry it. Swing and release to throw.", kHelpNoIcon}},
     {{"Triggers", "Hold to grab"}, {"L stick", "Move while holding"}, {"A", "Use the game's prompt"}},
     nullptr},
    {"Fishing", {}, {}, "Borrow the rod from the pond owner. Face the water and stand still to cast."},
    {"Buttons",
     {},
     {{"L stick", "Walk"}, {"L stick click", "Recentre the view"}, {"R stick", "Turn"},
      {"{O} trigger", "Bow at the shoulder, Ocarina at the mouth, lift, climb"}, {"{O} grip", "Shield"},
      {"{D} trigger", "Use the item in hand, bowstring, charged strike, lift, climb"},
      {"{D} grip", "Hold: item wheel. Tap: put away. At the shoulder: sword"}, {"A", "Act, talk, open"},
      {"B", "Lock on (Z-targeting on)"}, {"X", "Navi, when she calls"}, {"Left Y", "Hold for gear"}, {"Menu", "This menu"}},
     "Sword hand swaps wheels, shoulders, triggers and grips. Sticks and face buttons stay the same."},
};

// Resolve the page on every visit, including when a different file's settings
// have just been loaded. Physical Y and the two sticks never swap hands.
HelpTopic ActiveHelp(int page, const Fast::Vr::Settings& vr) {
    auto t = kHelp[page];
    switch (page) {
    case kBasics:
        t.Tiles[0].Text = vr.WalkByHand ? "Point your left hand and push the left stick to walk that way."
                                        : "Push the left stick to walk the way you look.";
        t.Tiles[1].Text = vr.SnapTurnDegrees > 0.0F ? "Tilt the right stick left or right for a snap turn."
                                                    : "Hold the right stick left or right to turn smoothly.";
        if (!vr.RoomScale) t.Tiles[2] = {"Room movement", "Use the left stick to move Link. Room movement is off.", kHelpNoIcon};
        break;
    case kSword:
        if (vr.SwordButton) {
            t.Tiles[0].Text = "With an empty sword hand, tap the grip or squeeze it behind your shoulder.";
            t.Keys[0].What = "Tap empty or grip at shoulder";
        }
        if (vr.LockOn) {
            t.Tiles[4].Text = "Tap B to lock on to an enemy. Tap B again to release.";
            t.Keys[4].What = "Lock on or release";
        } else {
            t.Tiles[4] = {"Free aim", "Z-targeting is off. You can switch it on in Gameplay.", kHelpNoIcon};
            t.Keys[4].What = "Back in dialogue";
        }
        break;
    case kBow:
        t.Tiles[5].Text = vr.AimReticle
            ? (vr.HookDot ? "Draw the bow to see its aim. The hookshot dot turns yellow on a target." : "Draw the bow to see its aim. The hookshot dot is off.")
            : (vr.HookDot ? "The bow reticle is off. A yellow hookshot dot marks a target." : "The bow reticle and hookshot dot are both off.");
        break;
    case kItems:
        if (!vr.HandThrow) {
            t.Tiles[2].Text = "Use the item trigger. Hand throwing is off.";
            t.Tiles[3].Text = "Use the item trigger to send a Bombchu forward.";
            t.Keys[4] = {"A", "Pick up or grab when prompted"};
            t.Keys[5] = {};
        } else {
            t.Keys[4] = {"Triggers", "Lift or grab a movable object"};
        }
        if (vr.BottleTrigger) t.Tiles[4].Text = "Sweep to catch. Press the item trigger to drink or pour out what is inside.";
        t.Tiles[5] = {"Megaton Hammer", vr.HammerTrigger ? "Swing to strike or press the item trigger."
                                                           : "Swing to strike. Swing sideways to hit a block from the side.", kHelpNoIcon};
        break;
    case kClimb:
        if (!vr.HandClimb) {
            t.Tiles[0].Text = "Walk up to a ladder or vines. Use the left stick to climb.";
            t.Tiles[1].Text = "Use the game's A prompt to drop down.";
            t.Tiles[2] = {"Climb by hand", "Hand climbing is off. Switch it on in Controls.", kHelpNoIcon};
            t.Keys[0] = {"L stick", "Climb"};
            t.Keys[1] = {"A", "Let go when prompted"};
        }
        break;
    case kRide:
        t.Tiles[2].Text = !vr.HudLayer ? "Press A to spend a carrot. Turn on the HUD panel to see how many remain."
            : vr.RidingStaminaWrist ? "Press A to spend a carrot. Check your right wrist for boosts."
                                    : "Press A to spend a carrot. Look low ahead for your remaining boosts.";
        break;
    case kMove:
        if (!vr.HandThrow) {
            t.Tiles[1].Text = "Hold A at the Grab prompt and use the left stick. Release to let go.";
            t.Tiles[2].Text = "Press A when the game offers a lift. Follow its prompt to throw.";
            t.Tiles[4].Text = "Trigger grabs and their markers need Throw by hand in Controls.";
            t.Tiles[5].Text = "Use the game's A prompt to pick up a pot or rock.";
            t.Keys[0] = {"A", "Grab or lift when prompted"};
            t.Keys[2] = {};
        } else if (!vr.GrabCue) {
            t.Tiles[4].Text = "Markers are off. You can still grab with a trigger when the game offers it.";
        }
        break;
    case kFish:
        t.Tiles[0] = {"Steady the rod", "Squeeze your free grip on the butt behind your rod hand or just ahead of the reel.", kHelpNoIcon};
        t.Tiles[1] = {"Cast", vr.LeftHanded ? "Stand still. Hold the left trigger, swing forward a little and release. Or press B."
                                           : "Stand still. Hold the right trigger, swing forward a little and release. Or press B.", kHelpNoIcon};
        t.Tiles[2] = {"Lure", "Tap A to brake. In the water, tap B or hold the rod trigger and flick sideways.", kHelpNoIcon};
        t.Tiles[3] = {"Wind", vr.FishingReverseReel ? "Grip beside the reel with your free hand. Circle towards you at the top, then down."
                                                    : "Grip beside the reel with your free hand. Circle towards the tip at the top, then down.", kHelpNoIcon};
        t.Tiles[4] = {"Strike", "At a bite, lift the rod quickly or tap A. Keep winding or hold A to reel in.", kHelpNoIcon};
        t.Tiles[5] = {"Land your catch", "Raise the rod near shore or hold A and pull the left stick back. The owner weighs your catch.", kHelpNoIcon};
        t.Keys[0] = {"{D} trigger", "Cast or twitch"};
        t.Keys[1] = {"{O} grip", "Brace or wind"};
        t.Keys[2] = {"B", "Cast or twitch"};
        t.Keys[3] = {"A", "Brake or reel"};
        t.Keys[4] = {"A + X", "Reel faster"};
        t.Keys[5] = {"Y", "Focus"};
        break;
    case kButtons: {
        // Each found by its name, and a new one put right after the last: a gap in the list has no name to draw
        const auto key = [&t](const char* name) -> HelpKey& {
            return *std::find_if(std::begin(t.Keys), std::end(t.Keys) - 1, [name](const HelpKey& k) {
                return name == nullptr ? k.Key == nullptr : k.Key != nullptr && std::strcmp(k.Key, name) == 0;
            });
        };
        key("{O} trigger").What = "Bow at shoulder, Ocarina at mouth";
        key("{D} trigger").What = "Item, bowstring, charged strike";
        if (vr.SwordButton) key("{D} grip").What = "Hold for items, tap empty for sword";
        key("B").What = vr.LockOn ? "Lock on or release" : "Back in dialogue";
        if (vr.HandThrow || vr.HandClimb)
            key(nullptr) = {"Triggers", vr.HandThrow && vr.HandClimb ? "Lift, grab or climb" : vr.HandThrow ? "Lift or grab" : "Climb"};
        break;
    }
    }
    return t;
}

// The pause button's name where the panel shows it ("Menu" in its lists): both stick clicks where the settings say so
bool PauseWithSticks() { return Fast::Vr::CurrentSettings().PauseWithSticks; }

std::string HelpKeyName(const char* key) {
    std::string name = key;
    if (name == "Menu" && PauseWithSticks()) return "Both stick clicks";
    const bool left = Fast::Vr::CurrentSettings().LeftHanded;
    for (const auto& [token, word] : {std::pair{"{D}", left ? "L" : "R"}, std::pair{"{O}", left ? "R" : "L"}})
        if (const size_t at = name.find(token); at != std::string::npos) name.replace(at, 3U, word);
    return name;
}

// A key's pill (white, a dark edge) and what it does; `keyW` the pills' column
void DrawHelpKey(std::vector<UiPrimitive>& out, const HelpKey& key, float x, float mid, float keyW, float room) {
    const std::string name = HelpKeyName(key.Key);
    Round(out, x, mid - 3.9F, keyW, 7.8F, 2.0F, Hex(kText), kLRaise);
    Round(out, x + 0.6F, mid - 3.3F, keyW - 1.2F, 6.6F, 1.5F, Hex(0xFFFFFF), kLHover);
    Text(out, x + keyW * 0.5F, mid, Fitted(5.4F, name, keyW - 4.0F), kText, name, Menu::TextAlign::Center, true);
    // What it does: on one line, or on two smaller ones where it is long
    const float textRoom = room - keyW - 5.0F;
    if (Measure(6.4F, key.What) <= textRoom) {
        Text(out, x + keyW + 3.5F, mid, 6.4F, kText, key.What);
    } else {
        const auto lines = Menu::WrapText(Menu::FontStyle::Body, 5.8F, key.What, textRoom);
        float ly = mid - 3.5F * static_cast<float>(std::min<size_t>(lines.size(), 2U) - 1U);
        for (size_t i = 0; i < lines.size() && i < 2U; ++i) Text(out, x + keyW + 3.5F, ly, 5.8F, kText, lines[i]), ly += 7.0F;
    }
}

void DrawHelp(std::vector<UiPrimitive>& out, const std::optional<oot3d::ui::UiTextureIdentity>& icons, float x0, float y0,
              float w, float h) {
    const auto& s = g.Save;
    g.HelpTopic = std::clamp(g.HelpTopic, 0, kHelpTopics - 1);
    // The rail
    const float railW = 71.0F, pitch = (h + 1.5F) / kHelpTopics, stoneH = pitch - 1.5F;
    for (int i = 0; i < kHelpTopics; ++i) {
        const float ry = y0 + static_cast<float>(i) * pitch;
        const int id = kHitHelpTopic + i;
        const bool open = i == g.HelpTopic;
        if (Hovered(id) && !open) Round(out, x0 - 1.2F, ry - 1.2F, railW + 2.4F, stoneH + 2.4F, 5.0F, Hex(0xFFF2B0, 0.8F), kLCard);
        Stone(out, open ? VrStone::Blue : VrStone::Green, x0, ry, railW, stoneH, kLRaise, 5.5F);
        const auto lines = Menu::WrapText(Menu::FontStyle::Heading, 7.2F, kHelp[i].Name, railW - 12.0F);
        if (lines.size() <= 1U) {
            OutlinedText(out, x0 + railW * 0.5F, ry + stoneH * 0.5F, Fitted(7.6F, kHelp[i].Name, railW - 12.0F), kHelp[i].Name);
        } else {
            OutlinedText(out, x0 + railW * 0.5F, ry + stoneH * 0.5F - 3.4F, 6.6F, lines[0]);
            OutlinedText(out, x0 + railW * 0.5F, ry + stoneH * 0.5F + 3.4F, 6.6F, lines[1]);
        }
        g.Hits.push_back({x0, ry, railW, stoneH, id});
    }
    // The topic
    const auto topic = ActiveHelp(g.HelpTopic, Fast::Vr::CurrentSettings());
    const float cx = x0 + railW + 5.5F, cw = x0 + w - cx;
    Card(out, cx, y0, cw, h, "");
    Text(out, cx + 8.0F, y0 + 12.5F, 10.0F, kText, topic.Name, Menu::TextAlign::Left, true);
    const float colW = (cw - 13.0F - 3.25F) * 0.5F;
    int tiles = 0;
    for (const auto& tile : topic.Tiles)
        if (tile.Title != nullptr) ++tiles;
    for (int i = 0; i < tiles; ++i) {
        const auto& tile = topic.Tiles[i];
        const float tx = cx + 6.5F + static_cast<float>(i % 2) * (colW + 3.25F), ty = y0 + 21.0F + static_cast<float>(i / 2) * 34.5F;
        const float th = 31.5F;
        Box(out, tx, ty, colW, th, 4.0F, Hex(0x5A3C14, 0.12F), kLRaise);
        // The picture: the game's own icon for the thing, this Link's where it differs by age - none where there is none
        int icon = tile.Icon;
        if (icon == kHelpSword) icon = s.Child ? 0x3B : 0x3C;
        else if (icon == kHelpShield) icon = s.Child ? 0x3E : 0x3F;
        else if (icon == kHelpBow) icon = s.Child ? 0x06 : 0x03;
        else if (icon == kHelpOcarina) icon = s.Inventory[7] == 0x07U ? 0x07 : 0x08;
        float textX = tx + 5.0F;
        if (icon >= 0) Icon(out, icons, icon, tx + 14.5F, ty + th * 0.5F, 21.0F), textX = tx + 28.5F;
        const float room = tx + colW - 4.0F - textX;
        float size = 6.2F;
        auto lines = Menu::WrapText(Menu::FontStyle::Body, size, tile.Text, room);
        while (lines.size() > 2U && size > 5.0F) size -= 0.3F, lines = Menu::WrapText(Menu::FontStyle::Body, size, tile.Text, room);
        const float linePitch = size * 1.24F, blockH = 9.0F + linePitch * static_cast<float>(lines.size());
        float ly = ty + (th - blockH) * 0.5F + 4.0F;
        Text(out, textX, ly, 7.6F, kText, tile.Title, Menu::TextAlign::Left, true);
        ly += 9.2F;
        for (const auto& line : lines) Text(out, textX, ly, size, kText, line, Menu::TextAlign::Left, false, 0.9F), ly += linePitch;
    }
    // The buttons: two columns under the tiles (the Buttons topic: the whole card)
    int keys = 0;
    for (const auto& key : topic.Keys)
        if (key.Key != nullptr) ++keys;
    const int tileRows = (tiles + 1) / 2;
    float ky = y0 + 21.0F + static_cast<float>(tileRows) * 34.5F;
    if (tiles > 0) {
        Fill(out, cx + 7.0F, ky + 1.0F, cw - 14.0F, 0.4F, Hex(kMute, 0.5F), kLRaise);
        ky += 8.0F;
    } else {
        ky += 5.0F;
    }
    const int rows = (keys + 1) / 2;
    const float room = y0 + h - 7.0F - (topic.Note != nullptr ? 10.0F : 0.0F) - ky;
    const float keyPitch = std::clamp(rows > 1 ? room / static_cast<float>(rows) : 10.25F, 9.0F, tiles > 0 ? 10.25F : 15.0F);
    for (int column = 0; column < 2; ++column) {
        float keyW = 26.0F;
        for (int i = column * rows; i < std::min(keys, (column + 1) * rows); ++i)
            keyW = std::max(keyW, Measure(5.4F, HelpKeyName(topic.Keys[i].Key), true) + 7.0F);
        keyW = std::min(keyW, 44.0F);
        for (int i = column * rows; i < std::min(keys, (column + 1) * rows); ++i)
            DrawHelpKey(out, topic.Keys[i], cx + 6.5F + static_cast<float>(column) * (colW + 3.25F),
                        ky + (static_cast<float>(i - column * rows) + 0.5F) * keyPitch, keyW, colW);
    }
    if (topic.Note != nullptr) Text(out, cx + 8.0F, y0 + h - 10.5F, 6.0F, kMute, topic.Note);
}

// ---- Settings: the VR settings in the panel's stone - a rail of the six
// categories on the left (the in-game menu's own VR pages and rows, SetVrPauseSettingsMenu, read and written through
// their callbacks), the open category's rows in the middle (a choice as buttons side by side, a number as a slider
// between - and +), "About this setting" on the right: what the row pointed at does, its default value and whether it
// needs a restart. The rows for experts are behind "Show advanced settings". ------------------------------------------
Menu::Tab* SettingsTab() {
    if (gSettingsMenu == nullptr) return nullptr;
    auto& tabs = gSettingsMenu->Doc().Tabs;
    if (tabs.empty()) return nullptr;
    g.SettingsPage = std::clamp(g.SettingsPage, 0, static_cast<int>(tabs.size()) - 1);
    return &tabs[static_cast<size_t>(g.SettingsPage)];
}

bool RowEnabled(const Menu::Row& row) { return !row.Available || row.Available(); }
int RowValue(const Menu::Row& row) { return row.Read ? row.Read() : row.Value; }

std::string RowValueText(const Menu::Row& row, int value) {
    if (row.Kind == Menu::RowKind::Number) return row.Format ? row.Format(value) : std::to_string(value);
    if (row.Kind == Menu::RowKind::Choice && value >= 0 && value < static_cast<int>(row.Choices.size()))
        return row.Choices[static_cast<size_t>(value)];
    if (row.Kind == Menu::RowKind::Toggle) return value != 0 ? "On" : "Off";
    return row.Kind == Menu::RowKind::Info ? row.Text : std::string();
}

// The category's rows as shown, in order: a row's index; kSetAdvancedHeading and kSetAdvancedSwitch (the panel's own
// "For experts" heading and "Show advanced settings" switch) after the plain rows of a category that has rows for
// experts, those rows after them while the switch is on
constexpr int kSetAdvancedHeading = -1, kSetAdvancedSwitch = -2;
bool gShowAdvanced = false;   // Kept while the game runs; off at each start
std::vector<int> SettingRows(const Menu::Tab& tab) {
    std::vector<int> rows;
    bool any = false;
    for (size_t index = 0; index < tab.Rows.size(); ++index) {
        if (tab.Rows[index].Advanced) any = true;
        else rows.push_back(static_cast<int>(index));
    }
    if (!any) return rows;
    rows.push_back(kSetAdvancedHeading), rows.push_back(kSetAdvancedSwitch);
    if (gShowAdvanced)
        for (size_t index = 0; index < tab.Rows.size(); ++index)
            if (tab.Rows[index].Advanced) rows.push_back(static_cast<int>(index));
    return rows;
}
float SettingRowHeight(const Menu::Tab& tab, int row) {
    if (row == kSetAdvancedHeading) return 6.0F;
    if (row >= 0 && tab.Rows[static_cast<size_t>(row)].Kind == Menu::RowKind::Heading)
        return tab.Rows[static_cast<size_t>(row)].Key.empty() ? 1.0F : 6.0F;
    return 15.5F;
}
constexpr float kSetRowGap = 3.5F, kSetTop = 35.5F, kSetBottom = 215.5F, kSetX = 90.5F, kSetW = 187.5F, kSetRailW = 71.0F;
constexpr uint32_t kSetBlue = 0x3D7FD0;

// A small triangle at cx, cy pointing left (-1), right (1), up (-2) or down (2)
void Arrow(std::vector<UiPrimitive>& out, float cx, float cy, float r, int way, UiColor color, uint32_t layer) {
    UiVertex a{}, b{}, c{};
    switch (way) {
    case -1: a = {cx - r, cy, 0.0F, 0.0F}, b = {cx + 0.7F * r, cy - r, 0.0F, 0.0F}, c = {cx + 0.7F * r, cy + r, 0.0F, 0.0F}; break;
    case 1: a = {cx + r, cy, 0.0F, 0.0F}, b = {cx - 0.7F * r, cy + r, 0.0F, 0.0F}, c = {cx - 0.7F * r, cy - r, 0.0F, 0.0F}; break;
    case -2: a = {cx, cy - r, 0.0F, 0.0F}, b = {cx + r, cy + 0.7F * r, 0.0F, 0.0F}, c = {cx - r, cy + 0.7F * r, 0.0F, 0.0F}; break;
    default: a = {cx, cy + r, 0.0F, 0.0F}, b = {cx - r, cy - 0.7F * r, 0.0F, 0.0F}, c = {cx + r, cy - 0.7F * r, 0.0F, 0.0F}; break;
    }
    auto p = Solid(color, layer);
    p.destination = {cx - r, cy - r, 2.0F * r, 2.0F * r};
    p.corners = std::array<UiVertex, 4>{a, b, c, c};
    out.push_back(std::move(p));
}

// A switch at the row's right
void SwitchKnob(std::vector<UiPrimitive>& out, float right, float mid, bool on, float alpha) {
    const float sx = right - 22.0F;
    Round(out, sx, mid - 5.8F, 22.0F, 11.6F, 5.8F, on ? Hex(kSetBlue, alpha) : Hex(0x5A3C14, 0.30F * alpha), kLHover);
    Circle(out, on ? sx + 16.2F : sx + 5.8F, mid, 4.5F, Hex(0xFFFFFF, alpha), kLIcon);
}

// A row: a heading on the backdrop; an action an amber stone; the rest a cream slab, its label at the left (a tag
// after it when it waits for a restart) and its value at the right - a toggle's switch, a choice's values side by
// side (the one set blue), a number's value and its slider between - and +
void DrawSettingRow(std::vector<UiPrimitive>& out, const Menu::Row& row, size_t index, float x, float y, float w, float h) {
    const int id = kHitSetRow + static_cast<int>(index) * 4;
    if (row.Kind == Menu::RowKind::Heading) {
        if (!row.Key.empty())
            Text(out, x + 1.0F, y + h * 0.5F + 0.5F, 5.6F, kLight, row.Key, Menu::TextAlign::Left, false, 0.9F, true);
        return;
    }
    const bool enabled = RowEnabled(row);
    const float alpha = enabled ? 1.0F : 0.45F;
    const int seg0 = kHitSetSegment + static_cast<int>(index) * 16;
    const bool hover = (g.Hover >= id && g.Hover < id + 4) || (g.Hover >= seg0 && g.Hover < seg0 + 16);
    if (row.Kind == Menu::RowKind::Action) {
        if (hover && enabled) Round(out, x - 1.2F, y - 1.2F, w + 2.4F, h + 2.4F, 6.0F, Hex(0xFFF2B0, 0.85F), kLCard);
        Stone(out, VrStone::Amber, x, y, w, h, kLRaise, 5.0F);
        OutlinedText(out, x + w * 0.5F, y + h * 0.5F, 7.6F, row.Key);
        if (enabled) g.Hits.push_back({x, y, w, h, id});
        return;
    }
    if (hover) Round(out, x - 1.3F, y - 1.3F, w + 2.6F, h + 2.6F, 5.0F, Hex(0xFFF2B0, 0.95F), kLCard);
    Stone(out, VrStone::Cream, x, y, w, h, kLRaise, 5.0F);
    g.Hits.push_back({x, y, w, h, id});   // The row: pointed at for its About pane; a toggle flips
    const float mid = y + h * 0.5F, right = x + w - 6.0F;
    float labelEnd = x + 6.0F + Text(out, x + 6.0F, mid, 7.2F, kText, row.Key, Menu::TextAlign::Left, false, alpha);
    if (row.Restart) {
        const float tw = Measure(4.8F, "restart", true) + 4.4F;
        Round(out, labelEnd + 3.0F, mid - 3.4F, tw, 6.8F, 1.8F, Hex(0xE0A040, alpha), kLHover);
        Text(out, labelEnd + 3.0F + tw * 0.5F, mid, 4.8F, 0x5A3206, "restart", Menu::TextAlign::Center, true, alpha);
        labelEnd += tw + 3.0F;
    }
    const int value = RowValue(row);
    switch (row.Kind) {
    case Menu::RowKind::Toggle: SwitchKnob(out, right, mid, value != 0, alpha); break;
    case Menu::RowKind::Number: {
        // The value's text, -, the track filled to the value with its knob there, +: the track pointed at and held
        // sets the value where the pointer is; - and + a step; the left stick steps it too
        const float plusX = right - 3.8F, trackW = 57.0F, trackX = plusX - 8.2F - trackW, minusX = trackX - 8.2F;
        const float range = static_cast<float>(std::max(1, row.Maximum - row.Minimum));
        const float t = std::clamp(static_cast<float>(value - row.Minimum) / range, 0.0F, 1.0F);
        const bool live = enabled && (g.SliderRow == static_cast<int>(index) || Hovered(id + 3));
        Text(out, minusX - 7.5F, mid, 7.2F, kText, RowValueText(row, value), Menu::TextAlign::Right, true, alpha);
        const auto end = [&](float cx, int part, bool plus) {
            const bool on = enabled && Hovered(id + part);
            Circle(out, cx, mid, 4.6F, on ? Hex(kSetBlue, 0.95F) : Hex(0x5A3C14, 0.24F * alpha), kLHover);
            const UiColor ink = Hex(on ? 0xFFFFFF : kText, alpha);
            Fill(out, cx - 2.2F, mid - 0.45F, 4.4F, 0.9F, ink, kLIcon);
            if (plus) Fill(out, cx - 0.45F, mid - 2.2F, 0.9F, 4.4F, ink, kLIcon);
            if (enabled) g.Hits.push_back({cx - 5.6F, y, 11.2F, h, id + part});
        };
        end(minusX, 1, false), end(plusX, 2, true);
        Round(out, trackX, mid - 1.6F, trackW, 3.2F, 1.6F, Hex(0x5A3C14, 0.28F * alpha), kLHover);
        if (row.Recommended >= row.Minimum && row.Recommended <= row.Maximum) {
            // The recommended value: a gold tick across the track
            const float rx = trackX + trackW * static_cast<float>(row.Recommended - row.Minimum) / range;
            Round(out, rx - 0.7F, mid - 4.4F, 1.4F, 8.8F, 0.7F, Hex(kGold, alpha), kLHover + 1U);
        }
        if (t > 0.0F) Round(out, trackX, mid - 1.6F, std::max(3.2F, trackW * t), 3.2F, 1.6F, Hex(kSetBlue, alpha), kLIcon);
        Circle(out, trackX + trackW * t, mid, live ? 5.0F : 4.4F, live ? Hex(0xD8ECFF, alpha) : Hex(0xFFFFFF, alpha), kLText);
        if (enabled) g.Hits.push_back({trackX - 2.4F, y, trackW + 4.8F, h, id + 3});
        break;
    }
    case Menu::RowKind::Choice: {
        const int count = static_cast<int>(std::min<size_t>(row.Choices.size(), 16U));
        float size = 6.4F, pad = 4.2F, total = 0.0F;
        for (int i = 0; i < count; ++i) total += Measure(size, row.Choices[static_cast<size_t>(i)], true) + 2.0F * pad;
        const float room = right - labelEnd - 5.0F;
        if (total > room && total > 0.0F) {
            const float k = std::max(0.6F, room / total);
            size *= k, pad *= k, total *= k;
        }
        float sx = right - total;
        Round(out, sx - 0.8F, mid - 5.4F, total + 1.6F, 10.8F, 3.0F, Hex(0x5A3C14, 0.20F * alpha), kLHover);
        for (int i = 0; i < count; ++i) {
            const auto& name = row.Choices[static_cast<size_t>(i)];
            const float sw = Measure(size, name, true) + 2.0F * pad;
            const bool set = i == value, can = enabled && (!row.ChoiceAvailable || row.ChoiceAvailable(i));
            if (set) Round(out, sx, mid - 4.6F, sw, 9.2F, 2.4F, Hex(kSetBlue, alpha), kLIcon);
            else if (can && Hovered(seg0 + i)) Round(out, sx, mid - 4.6F, sw, 9.2F, 2.4F, Hex(0xFFF2B0, 0.9F), kLIcon);
            Text(out, sx + sw * 0.5F, mid, size, set ? 0xFFFFFF : kText, name, Menu::TextAlign::Center, true,
                 set ? alpha : can ? 0.85F * alpha : 0.4F * alpha);
            if (enabled) g.Hits.push_back({sx, y, sw, h, seg0 + i});
            sx += sw;
        }
        break;
    }
    case Menu::RowKind::Info: Text(out, right, mid, 7.0F, kMute, row.Text, Menu::TextAlign::Right); break;
    default: break;
    }
}

// The rail: the categories' stones (green, the open one blue)
void DrawSettingsRail(std::vector<UiPrimitive>& out, float x, float y) {
    const auto& tabs = gSettingsMenu->Doc().Tabs;
    const float h = 19.5F, pitch = 23.25F;
    for (size_t i = 0; i < tabs.size() && i < 7U; ++i) {
        const float ry = y + static_cast<float>(i) * pitch;
        const int id = kHitSetPage + static_cast<int>(i);
        const bool open = static_cast<int>(i) == g.SettingsPage;
        if (Hovered(id) && !open) Round(out, x - 1.2F, ry - 1.2F, kSetRailW + 2.4F, h + 2.4F, 5.0F, Hex(0xFFF2B0, 0.8F), kLCard);
        Stone(out, open ? VrStone::Blue : VrStone::Green, x, ry, kSetRailW, h, kLRaise, 5.5F);
        const auto lines = Menu::WrapText(Menu::FontStyle::Heading, 7.2F, tabs[i].Title, kSetRailW - 12.0F);
        if (lines.size() <= 1U) {
            OutlinedText(out, x + kSetRailW * 0.5F, ry + h * 0.5F, Fitted(7.6F, tabs[i].Title, kSetRailW - 12.0F), tabs[i].Title);
        } else {
            OutlinedText(out, x + kSetRailW * 0.5F, ry + h * 0.5F - 3.6F, 6.8F, lines[0]);
            OutlinedText(out, x + kSetRailW * 0.5F, ry + h * 0.5F + 3.6F, 6.8F, lines[1]);
        }
        g.Hits.push_back({x, ry, kSetRailW, h, id});
    }
}

// "Restart to apply": the game closed and started again, after asking (closing does not save)
void AskGameRestart() {
    Menu::Modal modal;
    modal.Title = "Restart the game?";
    modal.Lines = {"The game closes and starts again, so the changes that wait for a restart take effect.",
                   gSavedThisSession ? "Anything since your last save is lost." : "You have not saved in this session. Unsaved progress is lost."};
    modal.ConfirmLabel = "Restart";
    modal.CancelLabel = "Not now";
    modal.OnConfirm = [] {
        std::string error;
        const bool ok = gRestartGame && gRestartGame(&error);
        std::fprintf(stderr, "TRIAEVUM_VR pause panel: restart to apply: %s %s\n", ok ? "asked for" : "could not", error.c_str());
        if (ok) return;
        g.SettingsStatus = "Could not restart" + (error.empty() ? std::string() : ": " + error) + ". Close the game and start it again.";
        g.SettingsError = true;
        g.SettingsStatusAt = std::chrono::steady_clock::now();
        Sound(VrPauseSound::Error);
    };
    gSettingsMenu->SetModal(std::move(modal));
}

// "Reset this page" (the rail's foot): the open category's rows, as shown, back to their defaults - after asking
void AskSettingsReset(Menu::Tab& tab) {
    Menu::Modal modal;
    modal.Title = "Reset this page?";
    bool hidden = false, shared = false;
    for (const auto& row : tab.Rows) {
        hidden |= row.Advanced && !gShowAdvanced;
        shared |= row.SharedAcrossFiles && row.HasDefault;
    }
    const int file = VrSettingsFileShown();
    const std::string target = file < 0 ? "the current settings" :
        std::string(VrSettingsBankMasterQuest() ? "Master Quest" : "Normal") + " file " + std::to_string(file % 3 + 1);
    modal.Lines = {"Reset the visible settings on " + tab.Title + " for " + target + "?"};
    if (hidden) modal.Lines.push_back("Hidden advanced settings will keep their values.");
    if (shared) modal.Lines.push_back("Object sizes and Ruto settings reset for every file in both quests.");
    for (const auto& row : tab.Rows)
        if (row.HasDefault && row.Write && !(row.Advanced && !gShowAdvanced) && RowValue(row) != row.DefaultValue &&
            row.AsksBefore(row.DefaultValue) && !row.Warning.empty())
            modal.Lines.push_back(row.Key + ": " + row.Warning);
    modal.ConfirmLabel = "Reset";
    modal.CancelLabel = "Keep";
    const int page = g.SettingsPage;
    modal.OnConfirm = [page] {
        if (gSettingsMenu == nullptr || page < 0 || static_cast<size_t>(page) >= gSettingsMenu->Doc().Tabs.size()) return;
        int changed = 0, waiting = 0;
        bool failed = false;
        for (auto& row : gSettingsMenu->Doc().Tabs[static_cast<size_t>(page)].Rows) {
            if (!row.HasDefault || !row.Write || (row.Advanced && !gShowAdvanced)) continue;
            if (RowValue(row) == row.DefaultValue) continue;
            const auto result = row.Write(row.DefaultValue);
            row.Value = RowValue(row);
            if (result.Error) failed = true;
            else ++changed, waiting += row.Restart ? 1 : 0;
        }
        char text[96];
        if (changed == 0) std::snprintf(text, sizeof text, "Everything here was at its default already");
        else std::snprintf(text, sizeof text, "%d setting%s reset%s", changed, changed == 1 ? "" : "s", waiting > 0 ? ": some after a restart" : "");
        g.SettingsStatus = failed ? "Not every setting could be reset" : text;
        g.SettingsError = failed;
        g.SettingsStatusAt = std::chrono::steady_clock::now();
        std::fprintf(stderr, "TRIAEVUM_VR pause panel: category %d reset: %d changed%s\n", page, changed, failed ? ", some failed" : "");
    };
    gSettingsMenu->SetModal(std::move(modal));
}

// "About this setting": the row pointed at (or the last one) - its name, what it does, its default and when it
// takes effect; a change's outcome for a while at its foot
void DrawSettingsAbout(std::vector<UiPrimitive>& out, const Menu::Tab& tab, float x, float y, float w, float h) {
    Card(out, x, y, w, h, "About this setting");
    const float left = x + 7.5F, room = w - 15.0F;
    const Menu::Row* row = g.SettingsFocus >= 0 && static_cast<size_t>(g.SettingsFocus) < tab.Rows.size()
                               ? &tab.Rows[static_cast<size_t>(g.SettingsFocus)] : nullptr;
    std::string name, help, tipText, defaultText, effect, warning;
    bool enabled = true;
    if (g.SettingsFocus == kSetAdvancedSwitch) {
        name = "Show advanced settings";
        help = "Show SpaceWarp, refresh rate, resolution and peripheral detail.";
        tipText = "Hiding these settings preserves their values.";
        defaultText = "Off", effect = "At once";
    } else if (row != nullptr) {
        name = row->Key, help = row->Help, defaultText = row->DefaultText, warning = row->Warning;
        tipText = row->LiveTip ? row->LiveTip() : row->Tip;
        enabled = RowEnabled(*row);
        if (row->Kind != Menu::RowKind::Action) {
            if (!row->SharedAcrossFiles && !VrShownSettingsLive()) effect = "When loaded";
            else effect = row->Restart ? "After a restart" : "At once";
        }
    } else {
        name = tab.Title;
    }
    float ly = y + 21.0F;
    for (const auto& line : Menu::WrapText(Menu::FontStyle::Heading, 9.0F, name, room))
        Text(out, left, ly, 9.0F, kText, line, Menu::TextAlign::Left, true), ly += 10.5F;
    ly += 1.0F;
    for (const auto& line : Menu::WrapText(Menu::FontStyle::Body, 6.4F, help, room)) Text(out, left, ly, 6.4F, kText, line), ly += 8.4F;
    if (!enabled && row != nullptr && !row->UnavailableReason.empty()) {
        ly += 2.5F;
        for (const auto& line : Menu::WrapText(Menu::FontStyle::Body, 6.4F, row->UnavailableReason, room))
            Text(out, left, ly, 6.4F, kRed, line), ly += 8.4F;
    }
    if (!warning.empty()) {
        ly += 2.5F;
        for (const auto& line : Menu::WrapText(Menu::FontStyle::Body, 6.4F, warning, room)) Text(out, left, ly, 6.4F, kRed, line), ly += 8.4F;
    }
    if (!tipText.empty()) {
        ly += 2.5F;
        for (const auto& line : Menu::WrapText(Menu::FontStyle::Body, 6.4F, tipText, room)) Text(out, left, ly, 6.4F, kMute, line), ly += 8.4F;
    }
    const auto fact = [&](const char* label, const std::string& value) {
        if (value.empty()) return;
        Fill(out, left, ly - 0.5F, room, 0.4F, Hex(kMute, 0.45F), kLRaise);
        Text(out, left, ly + 6.5F, 6.2F, kMute, label);
        Text(out, x + w - 7.5F, ly + 6.5F, Fitted(6.6F, value, room - Measure(6.2F, label) - 4.0F), kText, value, Menu::TextAlign::Right, true);
        ly += 12.5F;
    };
    ly += 1.5F;
    fact("Default", defaultText);
    if (row != nullptr && g.SettingsFocus != kSetAdvancedSwitch) fact("Recommended", row->RecommendedText);
    fact("Takes effect", effect);
    // "Restart to apply": while settings changed here wait for a restart, and the host can restart the game
    int waiting = Fast::Vr::PendingRestartSettings();
    for (const auto& page : gSettingsMenu->Doc().Tabs)
        for (const auto& other : page.Rows) waiting += other.Waiting && other.Waiting() ? 1 : 0;
    float foot = y + h;
    if (waiting > 0 && gRestartGame) {
        char text[48];
        std::snprintf(text, sizeof text, "%d change%s waiting", waiting, waiting == 1 ? " is" : "s are");
        Button(out, x + 7.0F, y + h - 30.0F, w - 14.0F, 22.5F, kHitSetRestart, "Restart to apply", text, false, false, false, false,
               g.Saving == SaveState::Saving, 8.6F);
        foot = y + h - 30.0F;
    } else if (waiting > 0) {
        char text[64];
        std::snprintf(text, sizeof text, "%d change%s for the next start", waiting, waiting == 1 ? " waits" : "s wait");
        Text(out, left, y + h - 12.5F, 6.0F, kGold, text);
        foot = y + h - 9.0F;
    }
    // A change's outcome, a while
    if (!g.SettingsStatus.empty() && std::chrono::steady_clock::now() - g.SettingsStatusAt < std::chrono::seconds(3)) {
        const auto lines = Menu::WrapText(Menu::FontStyle::Body, 6.0F, g.SettingsStatus, room);
        float sy = foot - 12.5F - 7.8F * static_cast<float>(lines.size() > 0U ? lines.size() - 1U : 0U);
        for (const auto& line : lines) Text(out, left, sy, 6.0F, g.SettingsError ? kRed : kGreen, line), sy += 7.8F;
    }
}

// The file tabs (oot3d_vr_file_settings.h): File 1, File 2, File 3 of the bank shown, the page buttons' stones made
// smaller - the one shown blue, the others green - spread over `w` from `x`; nothing while there are no file tabs
void DrawFileTabs(std::vector<UiPrimitive>& out, float x, float y, float w, float h) {
    const int shown = VrSettingsFileShown();
    if (shown < 0) return;
    const float gap = 3.5F, tw = (w - 2.0F * gap) / 3.0F;
    for (int slot = 0; slot < 3; ++slot) {
        const float tx = x + static_cast<float>(slot) * (tw + gap);
        const int id = kHitSetFile + slot;
        const bool open = shown % 3 == slot;
        const std::string name = "File " + std::to_string(slot + 1);
        if (Hovered(id) && !open) Round(out, tx - 1.2F, y - 1.2F, tw + 2.4F, h + 2.4F, 5.0F, Hex(0xFFF2B0, 0.8F), kLCard);
        Stone(out, open ? VrStone::Blue : VrStone::Green, tx, open ? y + 0.5F : y, tw, h, kLRaise, 5.0F);
        OutlinedText(out, tx + tw * 0.5F, y + h * 0.5F + (open ? 0.5F : 0.0F), Fitted(7.6F, name, tw - 8.0F), name);
        g.Hits.push_back({tx, y, tw, h, id});
    }
}

// `fileTabs`: the file tabs over the About card (in play; the Options on their own have them in their header row)
void DrawSettings(std::vector<UiPrimitive>& out, float x0, float y0, float w, float h, bool fileTabs) {
    Menu::Tab* tab = SettingsTab();
    if (tab == nullptr) {
        Text(out, x0 + w * 0.5F, y0 + h * 0.5F, 8.0F, kLight, "The VR settings are not available here", Menu::TextAlign::Center);
        return;
    }
    DrawSettingsRail(out, x0, y0);
    if (!gSettingsMenu->CurrentModal().has_value())
        Button(out, x0, y0 + h - 16.25F, kSetRailW, 16.25F, kHitSetReset, "Reset this page", "", false, false, false, false, false, 7.4F);
    // A question the menu asked (Quit game: are you sure?): its card in place of the rows
    if (auto& modal = gSettingsMenu->CurrentModal(); modal.has_value()) {
        const float areaX = kSetX, areaW = x0 + w - kSetX;
        const float mw = std::min(260.0F, areaW - 20.0F), mx = areaX + (areaW - mw) * 0.5F;
        std::vector<std::string> lines;
        for (const auto& line : modal->Lines)
            for (auto& wrapped : Menu::WrapText(Menu::FontStyle::Body, 6.6F, line, mw - 24.0F)) lines.push_back(std::move(wrapped));
        const float mh = 34.0F + 9.0F * static_cast<float>(lines.size()) + 44.0F;
        const float my = std::max(y0 + 4.0F, y0 + (h - mh) * 0.5F);
        Card(out, mx, my, mw, mh, "");
        Text(out, mx + mw * 0.5F, my + 17.0F, 12.0F, kText, modal->Title, Menu::TextAlign::Center, true);
        float ly = my + 34.0F;
        for (const auto& line : lines) Text(out, mx + 12.0F, ly, 6.6F, kText, line), ly += 9.0F;
        const float by = my + mh - 38.0F;
        if (modal->SingleButton()) {
            Button(out, mx + mw * 0.25F, by, mw * 0.5F, 28.0F, kHitSetConfirm, modal->ConfirmLabel, "", true, false, false, false, false, 9.0F);
        } else {
            const float bw = (mw - 30.0F) * 0.5F;
            Button(out, mx + 12.0F, by, bw, 28.0F, kHitSetCancel, modal->CancelLabel, "", false, false, false, false, false, 9.0F);
            Button(out, mx + 18.0F + bw, by, bw, 28.0F, kHitSetConfirm, modal->ConfirmLabel, "", false, false, true, false, false, 9.0F);
        }
        return;
    }
    // The rows: whole rows from the first shown, as many as fit
    const auto rows = SettingRows(*tab);
    g.SettingsTop = std::min(g.SettingsTop, rows.empty() ? size_t{0} : rows.size() - 1U);
    float y = kSetTop;
    size_t shown = 0;
    for (size_t at = g.SettingsTop; at < rows.size(); ++at) {
        const int index = rows[at];
        const float rh = SettingRowHeight(*tab, index);
        if (y + rh > kSetBottom + 0.01F) break;
        // A heading is not left alone at the foot: it comes with its first row
        const bool heading = index == kSetAdvancedHeading || (index >= 0 && tab->Rows[static_cast<size_t>(index)].Kind == Menu::RowKind::Heading);
        if (heading && at + 1U < rows.size() &&
            y + rh + kSetRowGap + SettingRowHeight(*tab, rows[at + 1U]) > kSetBottom + 0.01F)
            break;
        if (index == kSetAdvancedHeading) {
            Text(out, kSetX + 1.0F, y + rh * 0.5F + 0.5F, 5.6F, kLight, "For experts", Menu::TextAlign::Left, false, 0.9F, true);
        } else if (index == kSetAdvancedSwitch) {
            const bool hover = Hovered(kHitSetAdvanced);
            if (hover) Round(out, kSetX - 1.3F, y - 1.3F, kSetW + 2.6F, rh + 2.6F, 5.0F, Hex(0xFFF2B0, 0.95F), kLCard);
            Stone(out, VrStone::Cream, kSetX, y, kSetW, rh, kLRaise, 5.0F);
            Text(out, kSetX + 6.0F, y + rh * 0.5F, 7.2F, kText, "Show advanced settings");
            SwitchKnob(out, kSetX + kSetW - 6.0F, y + rh * 0.5F, gShowAdvanced, 1.0F);
            g.Hits.push_back({kSetX, y, kSetW, rh, kHitSetAdvanced});
        } else {
            DrawSettingRow(out, tab->Rows[static_cast<size_t>(index)], static_cast<size_t>(index), kSetX, y, kSetW, rh);
        }
        y += rh + kSetRowGap;
        ++shown;
    }
    g.SettingsShown = shown;
    // The scroll bar: the window's share of the rows - a thumb wide enough to take with the pointer and drag;
    // pressed on the bar beside it, the thumb jumps there and is held
    g.TrackH = 0.0F;
    const float barX = kSetX + kSetW + 3.25F, barW = 6.5F;
    if (g.SettingsTop > 0 || g.SettingsTop + shown < rows.size()) {
        const float trackY = kSetTop, trackH = kSetBottom - kSetTop;
        const bool live = Hovered(kHitSetTrack) || g.Dragging;
        Round(out, barX + 1.0F, trackY, barW - 2.0F, trackH, 2.2F, Hex(0x140A04, live ? 0.6F : 0.45F), kLRaise);
        const float total = static_cast<float>(std::max<size_t>(1U, rows.size()));
        const float thumbH = std::max(18.0F, trackH * static_cast<float>(shown) / total);
        const float thumbY = std::min(trackY + trackH * static_cast<float>(g.SettingsTop) / total, trackY + trackH - thumbH);
        if (live) Round(out, barX - 1.0F, thumbY - 1.0F, barW + 2.0F, thumbH + 2.0F, 4.0F, Hex(0xFFF2B0, 0.8F), kLCard);
        Stone(out, g.Dragging ? VrStone::Blue : VrStone::Amber, barX, thumbY, barW, thumbH, kLRaise + 1U, 3.0F);
        // The bar's whole column takes the pointer: a target wider than it looks
        g.Hits.push_back({barX - 2.5F, trackY, barW + 5.0F, trackH, kHitSetTrack});
        g.TrackY = trackY, g.TrackH = trackH, g.ThumbY = thumbY, g.ThumbH = thumbH;
    }
    const float aboutX = barX + barW + 6.25F;
    if (fileTabs && VrSettingsFileShown() >= 0) {
        const float tabsH = 16.0F, below = tabsH + 4.0F;
        DrawFileTabs(out, aboutX, y0 + 0.5F, x0 + w - aboutX, tabsH);
        DrawSettingsAbout(out, *tab, aboutX, y0 + below, x0 + w - aboutX, h - below);
        return;
    }
    DrawSettingsAbout(out, *tab, aboutX, y0, x0 + w - aboutX, h);
}

// A change's outcome, for the About pane's foot, with its sound
void SettingsOutcome(const Menu::WriteResult& result) {
    g.SettingsStatus = result.Message.empty() ? std::string(Menu::kStatusSaved) : result.Message;
    g.SettingsError = result.Error;
    g.SettingsStatusAt = std::chrono::steady_clock::now();
    Sound(result.Error ? VrPauseSound::Error : VrPauseSound::Select);
}

// A row's value set (`value`), or a step on (`direction` -1 back, 1 on: a toggle flips, a choice stops at its ends,
// a number too), or an action done
void SetSetting(Menu::Row& row, int next) {
    if (!RowEnabled(row) || !row.Write) {
        Sound(VrPauseSound::Error);
        return;
    }
    if (row.Kind == Menu::RowKind::Choice && row.ChoiceAvailable && !row.ChoiceAvailable(next)) {
        Sound(VrPauseSound::Error);
        return;
    }
    if (next == RowValue(row)) return;
    if (row.AsksBefore(next) && gSettingsMenu != nullptr) {
        // Asked first (the Edge detail: a shader rebuild at the next start); the row found again by its name
        Menu::Modal modal;
        modal.Title = row.ConfirmTitle;
        modal.Lines = row.ConfirmLines;
        modal.ConfirmLabel = row.ConfirmLabel.empty() ? std::string("Change") : row.ConfirmLabel;
        modal.CancelLabel = "Keep";
        modal.OnConfirm = [key = row.Key, next] {
            Menu::Tab* tab = SettingsTab();
            if (tab == nullptr) return;
            for (auto& candidate : tab->Rows)
                if (candidate.Key == key && candidate.Write) {
                    SettingsOutcome(candidate.Write(next));
                    candidate.Value = RowValue(candidate);
                    return;
                }
        };
        gSettingsMenu->SetModal(std::move(modal));
        Sound(VrPauseSound::Select);
        return;
    }
    SettingsOutcome(row.Write(next));
    row.Value = RowValue(row);
}
void StepSetting(Menu::Row& row, int direction) {
    if (!RowEnabled(row)) {
        Sound(VrPauseSound::Error);
        return;
    }
    if (row.Kind == Menu::RowKind::Action) {
        if (row.Activate) SettingsOutcome(row.Activate());
        return;
    }
    const int value = RowValue(row);
    int next = value;
    switch (row.Kind) {
    case Menu::RowKind::Toggle: next = value != 0 ? 0 : 1; break;
    case Menu::RowKind::Choice: {
        const int count = static_cast<int>(row.Choices.size());
        for (int candidate = value + direction; candidate >= 0 && candidate < count; candidate += direction)
            if (!row.ChoiceAvailable || row.ChoiceAvailable(candidate)) {
                next = candidate;
                break;
            }
        break;
    }
    case Menu::RowKind::Number: next = std::clamp(value + direction * std::max(1, row.Step), row.Minimum, row.Maximum); break;
    default: return;
    }
    if (next == value) {
        Sound(VrPauseSound::Error);
        return;
    }
    SetSetting(row, next);
}

// The Settings tab's own controls; true when it took the input (a question up, a thumb or slider held, something
// of its own chosen), false to leave it to the panel (the tabs, B)
bool UpdateSettings(const VrPauseInput& input, bool click, bool back, bool left, bool right) {
    Menu::Tab* tab = SettingsTab();
    if (tab == nullptr) return false;
    // A question up: its answer, B the cancel
    if (auto& modal = gSettingsMenu->CurrentModal(); modal.has_value()) {
        const bool confirm = click && g.Hover == kHitSetConfirm;
        const bool cancel = back || (click && g.Hover == kHitSetCancel);
        if (confirm && g.Saving == SaveState::Saving) {   // Quit game's yes while a save is written: refused
            RefuseWhileSaving("the question's answer");
            return true;
        }
        if (confirm || cancel) {
            Menu::Modal taken = std::move(*modal);
            gSettingsMenu->SetModal(std::nullopt);
            Sound(confirm ? VrPauseSound::Select : VrPauseSound::Back);
            if (confirm || taken.SingleButton()) {
                if (taken.OnConfirm) taken.OnConfirm();
            } else if (taken.OnCancel) {
                taken.OnCancel();
            }
        }
        return true;
    }
    const int pages = static_cast<int>(gSettingsMenu->Doc().Tabs.size());
    auto& rows = tab->Rows;
    const auto shownRows = SettingRows(*tab);
    const auto scroll = [&](int direction, size_t steps) {
        for (size_t step = 0; step < steps; ++step) {
            if (direction < 0 && g.SettingsTop > 0) --g.SettingsTop;
            else if (direction > 0 && g.SettingsTop + g.SettingsShown < shownRows.size()) ++g.SettingsTop;
        }
    };
    if (input.Scroll > 0.0F) scroll(-1, 1U);
    else if (input.Scroll < 0.0F) scroll(1, 1U);
    // The scroll bar's thumb held: taken by a press on the bar (on the thumb where it was pressed, beside it at its
    // middle), it follows the pointer's height until the trigger lets go - wherever the pointer goes meanwhile
    if (!input.Pressed) g.Dragging = false;
    if (click && g.Hover == kHitSetTrack && g.TrackH > 0.0F) {
        const bool onThumb = input.Y >= g.ThumbY && input.Y <= g.ThumbY + g.ThumbH;
        g.DragGrab = onThumb ? input.Y - g.ThumbY : g.ThumbH * 0.5F;
        g.Dragging = true;
    }
    if (g.Dragging && input.PointerPresent && g.TrackH > 0.0F && !shownRows.empty()) {
        // The last first row: the one from which the page's last rows fill the window
        size_t lastTop = shownRows.size();
        for (float used = 0.0F; lastTop > 0U; --lastTop) {
            const float rh = SettingRowHeight(*tab, shownRows[lastTop - 1U]);
            if (kSetTop + used + rh > kSetBottom + 0.01F) break;
            used += rh + kSetRowGap;
        }
        const float at = (input.Y - g.DragGrab - g.TrackY) / g.TrackH * static_cast<float>(shownRows.size());
        const size_t top = static_cast<size_t>(std::clamp(std::lround(at), 0L, static_cast<long>(std::min(lastTop, shownRows.size() - 1U))));
        g.SettingsTop = top;
        return true;   // Held: no row is pointed at or changed meanwhile
    }
    // A slider held: taken by a press on its track, the value follows the pointer along it until the trigger
    // lets go (a step's tick as it moves)
    if (!input.Pressed) g.SliderRow = -1;
    if (click && g.Hover >= kHitSetRow && g.Hover < kHitSetSegment && (g.Hover - kHitSetRow) % 4 == 3) {
        const size_t at = static_cast<size_t>(g.Hover - kHitSetRow) / 4U;
        for (const auto& hit : g.Hits)
            if (hit.Id == g.Hover && at < rows.size())
                g.SliderRow = static_cast<int>(at), g.SliderX = hit.X + 2.4F, g.SliderW = hit.W - 4.8F;
    }
    if (g.SliderRow >= 0 && static_cast<size_t>(g.SliderRow) < rows.size() && g.SliderW > 0.0F) {
        Menu::Row& held = rows[static_cast<size_t>(g.SliderRow)];
        g.SettingsFocus = g.SliderRow;
        if (input.PointerPresent && held.Write && RowEnabled(held)) {
            const float t = std::clamp((input.X - g.SliderX) / g.SliderW, 0.0F, 1.0F);
            const int step = std::max(1, held.Step);
            const int value = std::clamp(
                held.Minimum + static_cast<int>(std::lround(t * static_cast<float>(held.Maximum - held.Minimum) / step)) * step,
                held.Minimum, held.Maximum);
            if (value != RowValue(held)) {
                const auto result = held.Write(value);
                g.SettingsStatus = result.Message.empty() ? std::string(Menu::kStatusSaved) : result.Message;
                g.SettingsError = result.Error;
                g.SettingsStatusAt = std::chrono::steady_clock::now();
                Sound(result.Error ? VrPauseSound::Error : VrPauseSound::Cursor);
                held.Value = RowValue(held);
            }
        }
        return true;   // Held: no other row is pointed at or changed meanwhile
    }
    const int id = g.Hover;
    // The row pointed at: the About pane's
    int index = -1, part = 0, segment = -1;
    if (id >= kHitSetSegment && id < kHitSetSegment + 16 * 400) index = (id - kHitSetSegment) / 16, segment = (id - kHitSetSegment) % 16;
    else if (id >= kHitSetRow && id < kHitSetSegment) index = (id - kHitSetRow) / 4, part = (id - kHitSetRow) % 4;
    Menu::Row* row = index >= 0 && static_cast<size_t>(index) < rows.size() ? &rows[static_cast<size_t>(index)] : nullptr;
    if (row != nullptr) g.SettingsFocus = index;
    else if (id == kHitSetAdvanced) g.SettingsFocus = kSetAdvancedSwitch;
    // The left stick on a row pointed at: its value back or on
    if ((left || right) && row != nullptr && (row->Kind == Menu::RowKind::Choice || row->Kind == Menu::RowKind::Number)) {
        StepSetting(*row, left ? -1 : 1);
        return true;
    }
    if (!click) return false;
    if (id >= kHitSetFile && id < kHitSetFile + 3) {   // A file tab: its set shown and changed from now on
        const int slot = id - kHitSetFile, was = VrSettingsFileShown() % 3;
        if (slot != was) {
            Sound(slot > was ? VrPauseSound::PageRight : VrPauseSound::PageLeft);
            ShowVrSettingsFile(slot);
            g.SettingsFocus = -3, g.Dragging = false, g.SliderRow = -1;
            g.SettingsStatus.clear();
        }
        return true;
    }
    if (id >= kHitSetPage && id < kHitSetPage + pages) {
        const int page = id - kHitSetPage;
        if (page != g.SettingsPage) {
            Sound(page > g.SettingsPage ? VrPauseSound::PageRight : VrPauseSound::PageLeft);
            g.SettingsPage = page, g.SettingsTop = 0, g.SettingsFocus = -3;
            g.Dragging = false, g.SliderRow = -1;
            g.SettingsStatus.clear();
        }
        return true;
    }
    if (id == kHitSetRestart) {
        if (g.Saving == SaveState::Saving) {
            RefuseWhileSaving("Restart to apply");
            return true;
        }
        Sound(VrPauseSound::Select);
        AskGameRestart();
        return true;
    }
    if (id == kHitSetReset) {
        Sound(VrPauseSound::Select);
        AskSettingsReset(*tab);
        return true;
    }
    if (id == kHitSetAdvanced) {
        gShowAdvanced = !gShowAdvanced;
        Sound(VrPauseSound::Select);
        std::fprintf(stderr, "TRIAEVUM_VR pause panel: advanced settings %s\n", gShowAdvanced ? "shown" : "hidden");
        return true;
    }
    if (row == nullptr) return false;
    if (segment >= 0) SetSetting(*row, segment);
    else if (row->Kind == Menu::RowKind::Toggle || row->Kind == Menu::RowKind::Action) StepSetting(*row, 1);
    else if (row->Kind == Menu::RowKind::Number && (part == 1 || part == 2)) StepSetting(*row, part == 1 ? -1 : 1);
    return true;
}

}   // namespace

void SetVrPauseMessages(std::map<uint32_t, std::string> messages) {
    gMessages = std::move(messages);
    std::fprintf(stderr, "TRIAEVUM_VR pause panel: %zu of the game's item texts (Fairy Bow: \"%s\")\n", gMessages.size(),
                 GameText(0x03).Name.c_str());
}

bool gAvailable = false, gInPlay = false;
void SetVrPauseAvailable(bool available) { gAvailable = available; }
bool VrPauseAvailable() { return gAvailable; }
void SetVrInPlay(bool inPlay) {
    if (!inPlay) gSavedThisSession = false;   // The title, the file select: another session of play begins after them
    gInPlay = inPlay;
}
bool VrInPlay() { return gInPlay; }

int gGamePausePage = -1;
void NoteVrGamePause(int pausePage) { gGamePausePage = pausePage; }
int VrGamePausePage() { return gGamePausePage; }

std::vector<VrPauseSound> TakeVrPauseSounds() { return std::exchange(gSounds, {}); }
uint32_t VrPauseSoundId(VrPauseSound sound) { return VrPauseSoundIds()[static_cast<size_t>(sound)]; }

struct Pcm {
    uint32_t Rate = 0;
    uint16_t Channels = 0;
    std::vector<int16_t> Samples;
    uint32_t OutputRate = 0;   // The cached resample's
    std::vector<int16_t> Output;
};
std::map<uint32_t, Pcm> gPcm;

void SetVrPauseSoundPcm(uint32_t id, uint32_t rate, uint16_t channels, std::vector<int16_t> samples) {
    if (rate == 0U || channels == 0U || samples.empty()) return;
    auto& pcm = gPcm[id];
    pcm.Rate = rate, pcm.Channels = channels, pcm.Samples = std::move(samples);
    pcm.OutputRate = 0U, pcm.Output.clear();
}

const std::vector<int16_t>* VrPauseSoundForOutput(uint32_t id, uint32_t rate) {
    const auto found = gPcm.find(id);
    if (found == gPcm.end() || rate == 0U) return nullptr;
    auto& pcm = found->second;
    if (pcm.OutputRate != rate) {   // Linear resampling to the output's rate, stereo
        const size_t frames = pcm.Samples.size() / pcm.Channels;
        const size_t outFrames = static_cast<size_t>(static_cast<uint64_t>(frames) * rate / pcm.Rate);
        pcm.Output.assign(outFrames * 2U, 0);
        for (size_t frame = 0; frame < outFrames; ++frame) {
            const double at = static_cast<double>(frame) * pcm.Rate / rate;
            const size_t i0 = std::min(frames - 1U, static_cast<size_t>(at)), i1 = std::min(frames - 1U, i0 + 1U);
            const double t = at - static_cast<double>(i0);
            for (int channel = 0; channel < 2; ++channel) {
                const size_t c = pcm.Channels == 1U ? 0U : static_cast<size_t>(channel);
                const double value = pcm.Samples[i0 * pcm.Channels + c] * (1.0 - t) + pcm.Samples[i1 * pcm.Channels + c] * t;
                pcm.Output[frame * 2U + static_cast<size_t>(channel)] =
                    static_cast<int16_t>(std::clamp(value, -32768.0, 32767.0));
            }
        }
        pcm.OutputRate = rate;
    }
    return &pcm.Output;
}


void SetVrPauseOcarina(Oot3dNativeGame::GameInstrument instrument,
                       std::optional<Oot3dNativeGame::NativeAudioReverbEffect> reverb) {
    gOcarina = std::move(instrument);
    gOcarinaReverb = std::move(reverb);
}

const std::vector<int16_t>* VrPauseSongDemoPcm(uint32_t rate, uint64_t* serial) {
    if (serial != nullptr) *serial = gDemo.Serial;
    if (gDemo.Item < 0 || rate == 0U) return nullptr;
    if (gDemo.PcmSerial == gDemo.Serial && gDemo.PcmRate == rate) return gDemo.Pcm.empty() ? nullptr : &gDemo.Pcm;
    gDemo.PcmSerial = gDemo.Serial, gDemo.PcmRate = rate;
    gDemo.Pcm.clear();
    if (!gOcarina) {   // The staff still runs; the demo is silent
        static bool told = false;
        if (!std::exchange(told, true))
            std::fprintf(stderr, "TRIAEVUM_VR pause panel: song demo silent (the Ocarina's instrument could not be read)\n");
        return nullptr;
    }
    const auto& ocarina = *gOcarina;
    // Volume as the game's playback sets it: the entry's volume / 127, the Ocarina's factor 1.4 (0x2CFD24), the
    // instrument's velocity, track and region volumes, the sound's own volume, and the Effects player's slider
    // (vr.cfg sound_effects, squared as oot3d_vr_sound applies it)
    const auto square = [](int v) {
        const float x = static_cast<float>(std::clamp(v, 0, 127)) / 127.0F;
        return x * x;
    };
    const float effects = std::clamp(static_cast<float>(Fast::Vr::CurrentSettings().SoundEffects) / 100.0F, 0.0F, 1.0F);
    const float level = 1.4F * square(ocarina.Velocity) * square(ocarina.TrackVolume) * square(ocarina.TrackVolume2) *
                        square(ocarina.RegionVolume) * static_cast<float>(std::clamp(ocarina.SoundVolume, 0, 255)) / 127.0F *
                        effects * effects;
    // Each note a fresh start of the sound, as the game starts it again for every entry (0x2CFD74 first stops the
    // one sounding with 0x3102DC(sound, 0): no fade, no release): key = the sequence's key (60, its transpose
    // VAR5 = 0) + the note, held for the entry's length with the game's envelope, then stopped - by the next
    // note, a rest (stop by id 0x48963C) or the song's end
    const float tailSeconds = gOcarinaReverb ? 4.0F : 0.1F;   // The reverb's tail, trimmed below
    const size_t frames = static_cast<size_t>((gDemo.Length + tailSeconds) * static_cast<float>(rate));
    std::vector<float> mix(frames * 2U, 0.0F);
    for (size_t index = 0; index < gDemo.NoteAt.size(); ++index) {
        const auto start = static_cast<size_t>(std::lround(static_cast<double>(gDemo.NoteAt[index]) * rate));
        const double seconds = static_cast<double>(gDemo.NoteEnd[index]) - static_cast<double>(gDemo.NoteAt[index]);
        const float gain = level * static_cast<float>(std::clamp(gDemo.NoteVolume[index], 0, 127)) / 127.0F;
        Oot3dNativeGame::RenderOot3dInstrumentNote(ocarina, ocarina.Key + (gDemo.NotePitch[index] & 0x3F), seconds, gain, rate,
                                                   start, mix, true);
    }
    // Effect bus A, as the game mixes it: the dry sound at the main send to the output, and at the effect send
    // (fxsend_a, 80 of 127) into the game's own reverb (oot3d_native_audio_dsp's model of the nn::snd FxReverb the
    // game appends to AUX A, its parameters from code.bin), returned at full volume
    if (gOcarinaReverb) {
        const float mainSend = static_cast<float>(std::clamp(ocarina.MainSend, 0, 127)) / 127.0F;
        const float effectSend = static_cast<float>(std::clamp(ocarina.FxSendA, 0, 127)) / 127.0F;
        try {
            Oot3dNativeGame::NativeAudioDspEffectChain chain;
            chain.SetSampleRates(gOcarinaReverb->NativeSampleRate, rate);
            chain.ConfigureBus(0, {*gOcarinaReverb, 1.0F});
            std::vector<int32_t> send(mix.size());
            for (size_t i = 0; i < mix.size(); ++i) send[i] = static_cast<int32_t>(std::lround(mix[i] * effectSend * 32767.0F));
            const auto returned = chain.ProcessStereoBus(0, send);
            const float returnVolume = chain.BusSettings(0).ReturnVolume;
            for (size_t i = 0; i < mix.size() && i < returned.size(); ++i)
                mix[i] = mix[i] * mainSend + static_cast<float>(returned[i]) / 32767.0F * returnVolume;
        } catch (const std::exception& error) {
            static bool told = false;
            if (!std::exchange(told, true)) std::fprintf(stderr, "TRIAEVUM_VR pause panel: song demo dry (%s)\n", error.what());
        }
        // The tail cut where it falls below -72 dB, its last 50 ms faded
        size_t last = 0;
        for (size_t i = 0; i < mix.size(); ++i)
            if (std::fabs(mix[i]) > 0.00025F) last = i / 2U;
        const size_t keep = std::min(frames, last + 1U + rate / 100U);
        const size_t fade = std::min<size_t>(keep, rate / 20U);
        for (size_t frame = keep - fade; frame < keep; ++frame) {
            const float k = static_cast<float>(keep - frame) / static_cast<float>(fade);
            mix[frame * 2U] *= k, mix[frame * 2U + 1U] *= k;
        }
        mix.resize(keep * 2U);
    }
    gDemo.Pcm.resize(mix.size());
    for (size_t i = 0; i < mix.size(); ++i)
        gDemo.Pcm[i] = static_cast<int16_t>(std::lround(std::clamp(mix[i], -1.0F, 1.0F) * 32767.0F));
    gDemo.SoundsUntil = std::chrono::steady_clock::now() +
                        std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(
                            static_cast<double>(mix.size() / 2U) / rate + 0.25));
    // Tests: TRIAEVUM_VR_SONG_DEMO_DUMP=<file.wav> - the demo's sound as the host is given it
    if (const char* path = std::getenv("TRIAEVUM_VR_SONG_DEMO_DUMP"); path != nullptr && *path != '\0') {
        if (std::FILE* file = std::fopen(path, "wb"); file != nullptr) {
            const uint32_t bytes = static_cast<uint32_t>(gDemo.Pcm.size() * 2U);
            const uint32_t header[11] = {0x46464952U, 36U + bytes, 0x45564157U, 0x20746D66U, 16U, 0x00020001U, rate, rate * 4U,
                                         0x00100004U, 0x61746164U, bytes};
            std::fwrite(header, sizeof header, 1U, file);
            std::fwrite(gDemo.Pcm.data(), 2U, gDemo.Pcm.size(), file);
            std::fclose(file);
        }
    }
    return &gDemo.Pcm;
}

void RequestVrPause() { g.Request = true; }
bool TakeVrPauseRequest() { return std::exchange(g.Request, false); }
bool VrPauseOpen() { return g.Open; }
bool gRunsGame = false;
bool VrPauseHoldsGame() { return g.Open && !gRunsGame && g.Mode != VrPanelMode::GameOver; }   // (The game over runs on)
void SetVrPauseRunsGame(bool runs) { gRunsGame = runs; }

bool OpenVrPause(oot3d::recomp::a32::MemoryBus& memory) {
    g.Save = ReadSnapshot(memory);
    g.TrackerOpen = false;
    g.Hint = -1;
    if (g.Save.Scene < 0) {
        std::fprintf(stderr, "TRIAEVUM_VR pause panel not opened: not in play\n");
        return false;
    }
    g.Open = true;
    g.Mode = VrPanelMode::Pause;
    g.Tab = kTabGame;
    g.Hover = 0, g.Shown = 0, g.ItemSlot = -1;
    g.WasPressed = g.WasBack = g.WasTabPrevious = g.WasTabNext = true;   // The opening press is not a click
    g.Saving = SaveState::None;
    g.SaveText.clear();
    g.QuitArmed = false;
    g.Frames = 0;
    g.Dragging = false, g.SliderRow = -1;
    g.SettingsFocus = -3, g.SettingsTop = 0;
    g.MapFloor = std::max(0, g.Save.Dmap.LinkFloor);   // The dungeon map opens on Link's floor
    ShowVrSettingsFileForPanel();   // Settings: the file in play's tab
    // Tests: TRIAEVUM_VR_TEST_SETTINGS=page - the panel opens on the VR settings' page
    if (const char* page = std::getenv("TRIAEVUM_VR_TEST_SETTINGS"); page != nullptr) {
        g.SettingsPage = std::atoi(page);
        ShowVrPauseSettings();
    }
    Sound(VrPauseSound::Open);
    std::fprintf(stderr, "TRIAEVUM_VR pause panel open\n");
    return true;
}

void SetVrPauseSettingsMenu(Menu::Model* model) { gSettingsMenu = model; }
void SetVrPauseRestart(std::function<bool(std::string* error)> restart) { gRestartGame = std::move(restart); }
void SetVrPauseDeveloperUnlock(std::function<void()> unlock) { gDeveloperUnlock = std::move(unlock); }

void ShowVrPauseSettings() {
    if (gSettingsMenu == nullptr || !g.Open || g.Mode != VrPanelMode::Pause) return;
    if (gSettingsMenu->CurrentModal().has_value()) gSettingsMenu->SetModal(std::nullopt);   // The menu's own, left over
    g.Tab = kTabSettings;
    g.QuitArmed = false;
    g.Dragging = false, g.SliderRow = -1;
    g.SettingsTop = 0, g.SettingsFocus = -3;
    g.SettingsStatus.clear();
    std::fprintf(stderr, "TRIAEVUM_VR pause panel: Settings (category %d)\n", g.SettingsPage);
}

bool VrPauseSettingsShown() { return g.Open && g.Mode == VrPanelMode::Pause && g.Tab == kTabSettings; }

// Options on their own: the Settings tab alone, opened outside play (no save is read, no other tab is shown)
bool gOptionsOnly = false;

bool OpenVrOptionsPanel() {
    if (gSettingsMenu == nullptr) return false;
    StopSongDemo("Options opened");
    g.Open = true;
    g.Mode = VrPanelMode::Pause;
    g.Hover = 0, g.Shown = 0, g.ItemSlot = -1;
    g.WasPressed = g.WasBack = g.WasTabPrevious = g.WasTabNext = true;   // The opening press is not a click
    g.Saving = SaveState::None;
    g.SaveText.clear();
    g.QuitArmed = false;
    g.Frames = 0;
    gOptionsOnly = true;
    ShowVrSettingsFileForPanel();   // The file tab it opens on
    ShowVrPauseSettings();
    Sound(VrPauseSound::Open);
    std::fprintf(stderr, "TRIAEVUM_VR pause panel open: Options on their own\n");
    return true;
}

bool VrOptionsPanelOpen() { return g.Open && gOptionsOnly; }

void OpenVrBossPanel(VrPanelMode mode, const VrBossChallenge& boss) {
    g.Open = true;
    g.Mode = mode;
    g.Boss = boss;
    g.BossSel = boss.Entry >= 0 && boss.Entry < 9 && boss.Available[boss.Entry] ? boss.Entry : -1;
    for (int entry = 0; entry < 9 && g.BossSel < 0; ++entry)
        if (boss.Available[entry]) g.BossSel = entry;
    g.Hover = 0;
    g.WasPressed = g.WasBack = g.WasTabPrevious = g.WasTabNext = true;
    g.Frames = 0;
    Sound(VrPauseSound::Open);
    std::fprintf(stderr, "TRIAEVUM_VR boss challenge panel open: %s (boss %d, time %u, %s)\n",
                 mode == VrPanelMode::BossSelect ? "choose a boss" : mode == VrPanelMode::BossFight ? "mid-fight" : "result",
                 boss.Entry, boss.Time, boss.Cleared ? "cleared" : "-");
}

void ShowVrGameOverPanel(VrGameOverQuestion question) {
    if (!g.Open || g.Mode != VrPanelMode::GameOver) {
        StopSongDemo("the game over");
        g.Open = true;
        g.Mode = VrPanelMode::GameOver;
        g.Hover = 0;
        g.WasPressed = g.WasBack = g.WasTabPrevious = g.WasTabNext = true;
        g.GameOver = VrGameOverQuestion::None;
        std::fprintf(stderr, "TRIAEVUM_VR game over panel open\n");
    }
    if (question != g.GameOver) {
        static const char* const kNames[4] = {"none", "save?", "saving", "continue?"};
        std::fprintf(stderr, "TRIAEVUM_VR game over panel: %s\n", kNames[static_cast<int>(question)]);
        g.GameOver = question;
        g.GameOverFrames = 0;
        g.Frames = 0;   // (TRIAEVUM_VR_TEST_PAUSE's frames count from each question)
        g.WasPressed = true;   // A press held as it appears is not an answer
    }
}

VrPanelMode VrPauseMode() { return g.Mode; }
int VrBossChoice() { return g.BossSel; }

bool gBossCover = false;
void SetVrBossCover(bool cover) {
    if (cover != gBossCover) std::fprintf(stderr, "TRIAEVUM_VR boss challenge cover %s\n", cover ? "up" : "down");
    gBossCover = cover;
}
bool VrBossCoverShown() { return gBossCover && !g.Open; }

void CloseVrPause() {
    StopSongDemo("the panel closed");
    if (g.Open) {
        Sound(VrPauseSound::Close);
        std::fprintf(stderr, "TRIAEVUM_VR pause panel closed\n");
    }
    g.Mode = VrPanelMode::Pause;
    g.Open = false;
    gOptionsOnly = false;
    ShowVrSettingsFileInEffect();   // The VR menu's floating panel: the set in effect
}

// A save the panel asked for is being written (Save pressed, no result yet)
bool VrPauseSaving() { return g.Open && g.Saving == SaveState::Saving; }
void RefuseVrPauseClose(const char* what) { RefuseWhileSaving(what); }

void SetVrPauseSaveResult(bool ok, const std::string& text) {
    g.Saving = ok ? SaveState::Saved : SaveState::Failed;
    if (ok) gSavedThisSession = true;
    g.SaveText = text;
    Sound(ok ? VrPauseSound::SaveDone : VrPauseSound::Error);
}

void NextVrTradeItem(oot3d::recomp::a32::MemoryBus& memory) {
    if constexpr (Randomizer::Enabled)
        if (g.ItemSlot >= 22 && g.ItemSlot < 24 && Randomizer::Hands.Next(memory, static_cast<unsigned>(g.ItemSlot)))
            (void)memory.Read8(kSave + 0x8CU + static_cast<uint32_t>(g.ItemSlot), &g.Save.Inventory[g.ItemSlot]);
}

// Settings' Developer page is not in the menu until it is asked for: the grip pressed ten times with the pointer on
// the rail's Graphics stone, each press within three seconds of the one before. True: the press was one of those
// (it does not change the tab). Once the page is there the grips change the tab as everywhere.
bool DeveloperKnock() {
    if (gSettingsMenu == nullptr || !gDeveloperUnlock || gSettingsMenu->CurrentModal().has_value()) return false;
    const auto& tabs = gSettingsMenu->Doc().Tabs;
    const int page = g.Hover - kHitSetPage;
    if (page < 0 || static_cast<size_t>(page) >= tabs.size() || tabs[static_cast<size_t>(page)].Title != "Graphics") {
        g.DeveloperKnocks = 0;
        return false;
    }
    for (const auto& tab : tabs)
        if (tab.Title == "Developer") return false;
    const auto now = std::chrono::steady_clock::now();
    if (g.DeveloperKnocks > 0 && now - g.DeveloperKnockAt > std::chrono::seconds(3)) g.DeveloperKnocks = 0;
    g.DeveloperKnockAt = now;
    if (++g.DeveloperKnocks < 10) return true;
    g.DeveloperKnocks = 0;
    gDeveloperUnlock();
    Sound(VrPauseSound::Select);
    g.SettingsStatus = "Developer settings shown until the game closes";
    g.SettingsError = false;
    g.SettingsStatusAt = now;
    std::fprintf(stderr, "TRIAEVUM_VR pause panel: the Developer page asked for (ten grip presses on Graphics)\n");
    return true;
}

VrPauseAction UpdateVrPause(const VrPauseInput& realInput, float /*canvasWidth*/) {
    if (!g.Open) return VrPauseAction::None;
    // Tests: TRIAEVUM_VR_TEST_PAUSE="frame:x,y[:h];..." - frames since the panel opened, the pointer at
    // canvas x, y for 8 frames, pressed for the last 4 (":h" only pointing; ":g" pointing with the right grip
    // pressed for the last 4; "frame:x,y>y2" a drag, below)
    VrPauseInput input = realInput;
    // TRIAEVUM_VR_TEST_PAUSE_FIGHT: the mid-fight panel's own, when set
    static const char* pauseScript = std::getenv("TRIAEVUM_VR_TEST_PAUSE");
    static const char* fightScript = std::getenv("TRIAEVUM_VR_TEST_PAUSE_FIGHT");
    const char* script = g.Mode == VrPanelMode::BossFight && fightScript != nullptr ? fightScript : pauseScript;
    if (script != nullptr) {
        const int frame = g.Frames++;
        for (const char* p = script; *p != '\0';) {
            int at = 0;
            float x = 0.0F, y = 0.0F, toY = 0.0F;
            char hover = 0;
            // "frame:x,y>y2": a drag - pressed at y from frame + 4, moved to y2 by frame + 28, let go at frame + 32
            if (std::sscanf(p, "%d:%f,%f>%f", &at, &x, &y, &toY) == 4) {
                if (frame >= at && frame < at + 36) {
                    const float t = std::clamp(static_cast<float>(frame - at - 4) / 24.0F, 0.0F, 1.0F);
                    input.PointerPresent = true, input.X = x, input.Y = y + (toY - y) * t;
                    input.Pressed = frame >= at + 4 && frame < at + 32;
                }
                const char* next = std::strchr(p, ';');
                if (next == nullptr) break;
                p = next + 1;
                continue;
            }
            const int matched = std::sscanf(p, "%d:%f,%f:%c", &at, &x, &y, &hover);
            if (matched >= 3 && frame >= at && frame < at + 8) {
                input.PointerPresent = true, input.X = x, input.Y = y;
                input.Pressed = (matched < 4 || (hover != 'h' && hover != 'g')) && frame >= at + 4;
                if (matched == 4 && hover == 'g') input.TabNext = frame >= at + 4;
            }
            const char* next = std::strchr(p, ';');
            if (next == nullptr) break;
            p = next + 1;
        }
    }
    const int hoverBefore = g.Hover;
    g.Hover = 0;
    if (input.PointerPresent)
        for (const auto& hit : g.Hits)
            if (input.X >= hit.X && input.X <= hit.X + hit.W && input.Y >= hit.Y && input.Y <= hit.Y + hit.H) g.Hover = hit.Id;
    if (g.Hover != 0 && g.Hover != hoverBefore && !input.Pressed)
        Fast::Vr::HapticPulse(input.PointerHand, 0.10F);
    const bool click = input.Pressed && !g.WasPressed;
    const bool back = input.Back && !g.WasBack;
    const bool previous = input.TabPrevious && !g.WasTabPrevious, next = input.TabNext && !g.WasTabNext;
    const bool left = input.Left && !g.WasLeft, right = input.Right && !g.WasRight;
    g.WasPressed = input.Pressed, g.WasBack = input.Back, g.WasTabPrevious = input.TabPrevious, g.WasTabNext = input.TabNext;
    g.WasLeft = input.Left, g.WasRight = input.Right;
    // The game over: only its two answers, once its question has faded in (no B, no Menu: the game's question waits)
    if (g.Mode == VrPanelMode::GameOver) {
        ++g.GameOverFrames;
        const bool asking = g.GameOver == VrGameOverQuestion::Save || g.GameOver == VrGameOverQuestion::Continue;
        if (!click || !asking || g.GameOverFrames < kGameOverReady) return VrPauseAction::None;
        if (g.Hover == kHitGameOverYes || g.Hover == kHitGameOverNo) {
            Sound(VrPauseSound::Select);
            const bool yes = g.Hover == kHitGameOverYes;
            std::fprintf(stderr, "TRIAEVUM_VR game over panel: %s answered %s\n",
                         g.GameOver == VrGameOverQuestion::Save ? "save?" : "continue?", yes ? "yes" : "no");
            g.GameOver = VrGameOverQuestion::None;   // Until the game asks its next
            return yes ? VrPauseAction::GameOverYes : VrPauseAction::GameOverNo;
        }
        return VrPauseAction::None;
    }
    // The Boss Challenge's modes: B the native screens' back (the list: back to Link's House, as the 3DS menu's B;
    // mid-fight: continue; the result: the boss list)
    if (g.Mode != VrPanelMode::Pause) {
        if (back) {
            switch (g.Mode) {
            case VrPanelMode::BossSelect: Sound(VrPauseSound::Back); return VrPauseAction::BossBack;
            case VrPanelMode::BossFight: return VrPauseAction::Continue;
            default:
                Sound(VrPauseSound::PageLeft);
                g.Mode = VrPanelMode::BossSelect;
                return VrPauseAction::None;
            }
        }
        if (!click) return VrPauseAction::None;
        const int id = g.Hover;
        if (id >= kHitBossPlaque && id < kHitBossPlaque + 9) {
            Sound(VrPauseSound::Select);
            g.BossSel = id - kHitBossPlaque;
            return VrPauseAction::None;
        }
        switch (id) {
        case kHitBossBattle:
            if (g.BossSel < 0 || !g.Boss.Available[g.BossSel]) {
                Sound(VrPauseSound::Error);
                return VrPauseAction::None;
            }
            Sound(VrPauseSound::Select);
            return VrPauseAction::BossBattle;
        case kHitBossBack: Sound(VrPauseSound::Back); return VrPauseAction::BossBack;
        case kHitBossContinue: return VrPauseAction::Continue;
        case kHitBossTryAgain:
            Sound(VrPauseSound::Select);
            if (g.Mode == VrPanelMode::BossResult) g.BossSel = g.Boss.Entry;
            return g.Mode == VrPanelMode::BossResult ? VrPauseAction::BossBattle : VrPauseAction::BossTryAgain;
        case kHitBossQuit: Sound(VrPauseSound::Back); return VrPauseAction::BossQuit;
        default: return VrPauseAction::None;
        }
    }
    if (g.Tab != kTabQuest || g.Mode != VrPanelMode::Pause) StopSongDemo("the page left");
    if (g.Tab != kTabSettings) g.Dragging = false, g.SliderRow = -1;
    else if ((previous || next) && DeveloperKnock()) return VrPauseAction::None;
    else if (UpdateSettings(input, click, back, left, right)) return VrPauseAction::None;
    // While a save is being written (until SetVrPauseSaveResult; the host gives up on a stuck one after 900 frames)
    // nothing closes the panel or quits: B on the Pause tab, Continue, Quit to title and the way to the VR settings
    // (their own Quit game) are refused with the Error sound - the Menu button and the stick clicks by the host
    const bool saving = g.Saving == SaveState::Saving;
    if (gOptionsOnly) {   // Options on their own: no other tab; B or Done closes them
        if (back || (click && g.Hover == kHitOptionsDone)) {
            Sound(VrPauseSound::Back);
            return VrPauseAction::Continue;
        }
        // The grips: the file tab before or after (no other tab here)
        if ((previous || next) && VrSettingsFileShown() >= 0 && !gSettingsMenu->CurrentModal().has_value()) {
            const int slot = (VrSettingsFileShown() % 3 + (next ? 1 : 2)) % 3;
            Sound(next ? VrPauseSound::PageRight : VrPauseSound::PageLeft);
            ShowVrSettingsFile(slot);
            g.SettingsFocus = -3, g.Dragging = false, g.SliderRow = -1;
            g.SettingsStatus.clear();
        }
        return VrPauseAction::None;
    }
    if (previous || next) {
        StopSongDemo("the tab changed");
        g.Tab = (g.Tab + (next ? 1 : kTabCount - 1)) % kTabCount;
        g.QuitArmed = false;
        Sound(next ? VrPauseSound::PageRight : VrPauseSound::PageLeft);
        return VrPauseAction::None;
    }
    if (back) {
        StopSongDemo("B");
        if (g.Tab == kTabGame && g.TrackerOpen) {
            g.TrackerOpen = false;
            Sound(VrPauseSound::Back);
            return VrPauseAction::None;
        }
        if (g.QuitArmed) {   // Quit's question: B is its "Keep playing"
            Sound(VrPauseSound::Back);
            g.QuitArmed = false;
            return VrPauseAction::None;
        }
        if (g.Tab != kTabGame) {
            Sound(VrPauseSound::PageLeft);
            g.Tab = kTabGame;
            return VrPauseAction::None;
        }
        if (saving) {
            RefuseWhileSaving("B");
            return VrPauseAction::None;
        }
        return VrPauseAction::Continue;   // The close's sound
    }
    // The dungeon map: the right stick a floor up or down
    if (g.Tab == kTabMap && DungeonMapShown() && input.Scroll != 0.0F) {
        const int floor = std::clamp(g.MapFloor + (input.Scroll > 0.0F ? -1 : 1), 0,
                                     static_cast<int>(g.Save.Dmap.Floors.size()) - 1);
        if (floor != g.MapFloor) g.MapFloor = floor, Sound(VrPauseSound::Cursor);
    }
    if (!click) return VrPauseAction::None;
    const int id = g.Hover;
    // The song's demo stops at once when anything else is chosen - a song chosen starts its own below
    if (id != 0) StopSongDemo("something else chosen");
    if (id >= kHitMapFloor && id < kHitMapFloor + 8) {
        Sound(VrPauseSound::Select);
        g.MapFloor = id - kHitMapFloor;
        if (g.MapFloor < static_cast<int>(g.Save.Dmap.Floors.size()))
            std::fprintf(stderr, "TRIAEVUM_VR pause panel: the dungeon map's %s\n",
                         g.Save.Dmap.Floors[static_cast<size_t>(g.MapFloor)].Name.c_str());
        return VrPauseAction::None;
    }
    if (id >= kHitTab && id < kHitTab + kTabCount) {
        const int tab = id - kHitTab;
        if (tab != g.Tab) Sound(tab > g.Tab ? VrPauseSound::PageRight : VrPauseSound::PageLeft);
        g.Tab = tab;
        g.QuitArmed = false;
        return VrPauseAction::None;
    }
    if ((id >= kHitMapPoint && id < kHitMapPoint + 12) || (id >= kHitMapRow && id < kHitMapRow + 12)) {
        Sound(VrPauseSound::Select);
        g.MapPoint = id >= kHitMapRow ? id - kHitMapRow : id - kHitMapPoint;
        return VrPauseAction::None;
    }
    if (id >= kHitHelpTopic && id < kHitHelpTopic + kHelpTopics) {
        if (id - kHitHelpTopic != g.HelpTopic) Sound(id - kHitHelpTopic > g.HelpTopic ? VrPauseSound::PageRight : VrPauseSound::PageLeft);
        g.HelpTopic = id - kHitHelpTopic;
        return VrPauseAction::None;
    }
    if (id >= kHitInventory && id < kHitInventory + 24) {
        Sound(VrPauseSound::Select);
        const int slot = id - kHitInventory;
        const bool again = g.ItemSlot == slot && slot >= 22 && std::popcount(g.Save.Trades[slot - 22]) > 1;
        g.ItemSlot = slot;
        return again ? VrPauseAction::NextTradeItem : VrPauseAction::None;
    }
    if (id >= kHitItem && id < kHitInventory) {
        Sound(VrPauseSound::Select);
        g.Shown = id;
        // A song learned: it plays, as on the 3DS screen - again from its start when it is chosen again
        const int item = id - kHitItem;
        if (item >= 0x5A && item <= 0x65 && QuestBit(6 + (item - 0x5A))) StartSongDemo(item);
        return VrPauseAction::None;
    }
    if (saving && (id == kHitContinue || id == kHitQuit || id == kHitQuitYes)) {
        RefuseWhileSaving(id == kHitContinue ? "Continue" : "Quit to title");
        return VrPauseAction::None;
    }
    if (id != 0 && id != kHitContinue) Sound(VrPauseSound::Select);   // Continue: the close's
    switch (id) {
    case kHitTracker:
        g.ChildArmed = false;
        g.TrackerOpen = true;
        g.TrackerPage = 0;
        g.Hint = -1;
        break;
    case kHitReturnChild:
        if (g.Save.Shuffle.ReturnAsChild && g.TrackerOpen && g.Saving != SaveState::Saving) {
            g.ChildArmed = !g.ChildArmed;
            if (!g.ChildArmed) return VrPauseAction::ReturnAsChild;
        }
        break;
    case kHitTrackerPage: g.ChildArmed = false; ++g.TrackerPage; break;
    case kHitHideHint: g.Hint = -1; break;
    case kHitTrackerBack: g.TrackerOpen = false; break;
    case kHitHint:
        for (int step = 1; step <= int(g.Save.Shuffle.Hints.size()); ++step) {
            const int candidate = (g.Hint + step) % int(g.Save.Shuffle.Hints.size());
            if (g.Save.Shuffle.Hints[candidate] >= 0) { g.Hint = candidate; break; }
        }
        break;
    case kHitSave:
        if (g.Saving == SaveState::Saving) return VrPauseAction::None;
        g.Saving = SaveState::Saving;
        return VrPauseAction::Save;
    case kHitContinue: return VrPauseAction::Continue;
    case kHitQuit: g.QuitArmed = true; break;   // It asks first
    case kHitQuitNo: g.QuitArmed = false; break;
    case kHitQuitYes:
        g.QuitArmed = false;
        return VrPauseAction::QuitToTitle;
    case kHitRecentre:
        Fast::Vr::RequestRecenter();
        gRecentredAt = std::chrono::steady_clock::now();
        std::fprintf(stderr, "TRIAEVUM_VR pause panel: recentre asked for\n");
        break;
    case kHitMapDungeon:
    case kHitMapHyrule:
        g.MapHyrule = id == kHitMapHyrule;
        std::fprintf(stderr, "TRIAEVUM_VR pause panel: the %s map (frame %d)\n", g.MapHyrule ? "Hyrule" : "dungeon", g.Frames);
        break;
    default: break;
    }
    return VrPauseAction::None;
}

// The panel: the chosen file's violet slab, the file select's own backdrop (the triforce) within it
void PanelStone(std::vector<UiPrimitive>& out, float W) {
    const float H = 240.0F;
    Stone(out, VrStone::Violet, 1.0F, 1.0F, W - 2.0F, H - 2.0F, kLPanel, 7.0F);
    uint32_t backdropW = 0U, backdropH = 0U;
    if (VrStoneBackdrop(&backdropW, &backdropH)) {
        UiPrimitive p = Solid({1.0F, 1.0F, 1.0F, 1.0F}, kLPanel + 1U);
        p.role = oot3d::ui::UiPrimitiveRole::AssignedItem;
        p.texture = oot3d::ui::UiTextureIdentity{0U, 0U, kVrStoneBackdrop};
        p.destination = {6.0F, 6.0F, W - 12.0F, H - 12.0F};
        p.uv = {0.0F, 0.0F, 320.0F / static_cast<float>(backdropW), 240.0F / static_cast<float>(backdropH)};
        out.push_back(std::move(p));
    } else {
        Fill(out, 6.0F, 6.0F, W - 12.0F, H - 12.0F, Hex(0x2A1A0D), kLPanel + 1U);
    }
    Fill(out, 6.0F, 6.0F, W - 12.0F, H - 12.0F, Hex(0x140A04, 0.14F), kLPanel + 1U);
}

std::vector<UiPrimitive> BuildVrPausePresentation(const VrPauseAtlases& atlases, float canvasWidth) {
    const auto& icons = atlases.Icons;
    gSongs = atlases.Songs;
    gMap00 = atlases.Map00, gMap01 = atlases.Map01, gClouds = atlases.Clouds, gCursor = atlases.Cursor;
    std::vector<UiPrimitive> out;
    out.reserve(1200);
    g.Hits.clear();
    const bool cover = !g.Open && gBossCover;
    if (!g.Open && !cover) return out;
    const float W = canvasWidth;
    PanelStone(out, W);
    if (cover) {   // The Boss Challenge's menu between its screens: the stone and its title
        BossTitle(out, W, "Boss Challenge");
        return out;
    }
    // The footer's controls: each button on a small amber stone
    struct Hint { const char* Key; const char* What; };
    const auto footer = [&](const Hint* hints, int count) {
        float hintsW = 0.0F;
        for (int index = 0; index < count; ++index) hintsW += 26.0F + Measure(6.0F, hints[index].What) + 12.0F;
        float hx = (W - hintsW) * 0.5F;
        for (int index = 0; index < count; ++index) {
            Stone(out, VrStone::Amber, hx, 222.0F, 24.0F, 11.0F, kLRaise, 4.0F);
            const bool sticks = std::strcmp(hints[index].Key, "Menu") == 0 && PauseWithSticks();
            OutlinedText(out, hx + 12.0F, 227.5F, 5.4F, sticks ? "Sticks" : hints[index].Key);
            Text(out, hx + 27.0F, 227.5F, 6.0F, kLight, hints[index].What);
            hx += 26.0F + Measure(6.0F, hints[index].What) + 12.0F;
        }
    };
    // The Boss Challenge's modes (no tabs)
    if (g.Mode != VrPanelMode::Pause) {
        static constexpr Hint kSelect[3] = {{"Trigger", "Choose"}, {"B", "Cancel"}, {"Menu", "Close"}};
        static constexpr Hint kFight[2] = {{"Trigger", "Choose"}, {"B", "Continue"}};
        static constexpr Hint kResult[2] = {{"Trigger", "Choose"}, {"B", "Boss list"}};
        switch (g.Mode) {
        case VrPanelMode::BossSelect: DrawBossSelect(out, W), footer(kSelect, 3); break;
        case VrPanelMode::BossFight: DrawBossFight(out, W), footer(kFight, 2); break;
        case VrPanelMode::BossResult: DrawBossResult(out, W), footer(kResult, 2); break;
        case VrPanelMode::GameOver: {
            static constexpr Hint kGameOverHints[1] = {{"Trigger", "Choose"}};
            DrawGameOver(out, W);
            if (g.GameOver == VrGameOverQuestion::Save || g.GameOver == VrGameOverQuestion::Continue) footer(kGameOverHints, 1);
            break;
        }
        default: break;
        }
        return out;
    }
    // Options on their own: their name in place of the tabs, Done at the right, the Settings page
    if (gOptionsOnly) {
        static constexpr Hint kOptionHints[4] = {{"Trigger", "Select"}, {"L stick", "Change value"}, {"R stick", "Scroll"},
                                                 {"B", "Close"}};
        static constexpr Hint kOptionFileHints[5] = {{"Trigger", "Select"}, {"L stick", "Change value"}, {"R stick", "Scroll"},
                                                     {"Grips", "Change file"}, {"B", "Close"}};
        const float doneW = 52.0F;
        const float doneX = W - 14.0F - doneW;
        if (VrSettingsFileShown() >= 0) {
            // The file tabs (oot3d_vr_file_settings.h): the header at the left - naming Master Quest's bank when its
            // files are shown - File 1, File 2, File 3 in a row between it and Done
            const std::string head = VrSettingsBankMasterQuest() ? "Options \xE2\x80\x94 Master Quest" : "Options";
            const float headW = std::clamp(Measure(9.6F, head, true) + 24.0F, 120.0F, 172.0F);
            Stone(out, VrStone::Blue, 14.0F, 11.85F, headW, 18.5F, kLRaise, 6.0F);
            OutlinedText(out, 14.0F + headW * 0.5F, 11.85F + 9.25F, Fitted(9.6F, head, headW - 14.0F), head);
            const float roomX = 14.0F + headW + 10.0F, roomW = doneX - 10.0F - roomX;
            const float tabsW = std::min(roomW, 3.0F * 46.0F + 7.0F);
            DrawFileTabs(out, roomX + (roomW - tabsW) * 0.5F, 12.75F, tabsW, 16.0F);
        } else {
            const float headW = 120.0F;
            Stone(out, VrStone::Blue, (W - headW) * 0.5F, 11.85F, headW, 18.5F, kLRaise, 6.0F);
            OutlinedText(out, W * 0.5F, 11.85F + 9.25F, 9.6F, "Options");
        }
        if (Hovered(kHitOptionsDone)) Round(out, doneX - 1.2F, 10.05F, doneW + 2.4F, 20.9F, 5.0F, Hex(0xFFF2B0, 0.8F), kLCard);
        Stone(out, VrStone::Green, doneX, 11.25F, doneW, 18.5F, kLRaise, 6.0F);
        OutlinedText(out, doneX + doneW * 0.5F, 20.5F, 9.6F, "Done");
        g.Hits.push_back({doneX, 11.25F, doneW, 18.5F, kHitOptionsDone});
        DrawSettings(out, 14.0F, 35.0F, W - 28.0F, 180.5F, false);
        if (VrSettingsFileShown() >= 0) footer(kOptionFileHints, 5);
        else footer(kOptionHints, 4);
        return out;
    }
    // The tabs: green stones, the open one blue - as large as lets them all on, "L grip" and "R grip" at their ends
    const float tabPad = 9.0F, tabGap = 3.5F, tabH = 18.5F, tabY = 11.25F, tabsRoom = W - 2.0F * 36.0F;
    float names = 0.0F;
    for (const char* name : kTabNames) names += Measure(9.6F, name, true);
    const float tabSize = std::clamp(9.6F * (tabsRoom - kTabCount * 2.0F * tabPad - (kTabCount - 1) * tabGap) / std::max(1.0F, names),
                                     6.0F, 9.6F);
    float total = (kTabCount - 1) * tabGap;
    for (const char* name : kTabNames) total += Measure(tabSize, name, true) + 2.0F * tabPad;
    float tx = (W - total) * 0.5F;
    Text(out, tx - 6.0F, tabY + tabH * 0.5F, 5.6F, kLight, "L grip", Menu::TextAlign::Right);
    for (int tab = 0; tab < kTabCount; ++tab) {
        const float tw = Measure(tabSize, kTabNames[tab], true) + 2.0F * tabPad;
        const int id = kHitTab + tab;
        const bool open = tab == g.Tab;
        if (Hovered(id) && !open) Round(out, tx - 1.2F, tabY - 1.2F, tw + 2.4F, tabH + 2.4F, 5.0F, Hex(0xFFF2B0, 0.8F), kLCard);
        Stone(out, open ? VrStone::Blue : VrStone::Green, tx, open ? tabY + 0.6F : tabY, tw, tabH, kLRaise, 6.0F);
        OutlinedText(out, tx + tw * 0.5F, tabY + tabH * 0.5F + (open ? 0.6F : 0.0F), tabSize, kTabNames[tab]);
        g.Hits.push_back({tx, tabY, tw, tabH, id});
        tx += tw + tabGap;
    }
    Text(out, tx - tabGap + 6.0F, tabY + tabH * 0.5F, 5.6F, kLight, "R grip");
    // The page
    const float x0 = 14.0F, y0 = 35.0F, w = W - 28.0F, h = 180.5F;
    switch (g.Tab) {
    case kTabGame: DrawGame(out, icons, x0, y0, w, h); break;
    case kTabMap: DrawMap(out, icons, x0, y0, w, h); break;
    case kTabQuest: DrawQuest(out, icons, x0, y0, w, h); break;
    case kTabItems: DrawItems(out, icons, x0, y0, w, h); break;
    case kTabSettings: DrawSettings(out, x0, y0, w, h, true); break;
    case kTabHelp: DrawHelp(out, icons, x0, y0, w, h); break;
    default: break;
    }
    static constexpr Hint kHints[4] = {{"Trigger", "Select"}, {"Grips", "Change tab"}, {"B", "Back"}, {"Menu", "Close"}};
    static constexpr Hint kDungeonHints[5] = {{"Trigger", "Select"}, {"R stick", "Floor up / down"}, {"Grips", "Change tab"},
                                              {"B", "Back"}, {"Menu", "Close"}};
    static constexpr Hint kSettingHints[6] = {{"Trigger", "Select"}, {"L stick", "Change value"}, {"R stick", "Scroll"},
                                              {"Grips", "Change tab"},  {"B", "Back"},               {"Menu", "Close"}};
    if (g.Tab == kTabSettings) footer(kSettingHints, 6);
    else if (g.Tab == kTabMap && DungeonMapShown()) footer(kDungeonHints, 5);
    else footer(kHints, 4);
    return out;
}

// The start-up preparation screen: the panel's stone, the title in the tabs' outlined white, a line under it in the
// footer's light text, and a cream card holding the step, its count, the bar in the settings sliders' blue on their
// track, the time left and the notes
std::vector<UiPrimitive> BuildVrPreparationPresentation(const Oot3dNativeGame::PreparationView& view, float canvasWidth) {
    std::vector<UiPrimitive> out;
    if (!VrStonesReady()) return out;
    out.reserve(400);
    const float W = canvasWidth;
    PanelStone(out, W);
    OutlinedText(out, W * 0.5F, 48.0F, Fitted(15.0F, view.Title, W - 40.0F), view.Title);
    Text(out, W * 0.5F, 68.0F, Fitted(7.4F, view.Subtitle, W - 40.0F, false), kLight, view.Subtitle, Menu::TextAlign::Center);

    std::string timeLeft;
    if (view.SecondsLeft >= 90.0) {
        char text[48];
        std::snprintf(text, sizeof text, "About %d minutes left", static_cast<int>((view.SecondsLeft + 30.0) / 60.0));
        timeLeft = text;
    } else if (view.SecondsLeft >= 45.0) {
        timeLeft = "About a minute left";
    } else if (view.SecondsLeft >= 0.0) {
        timeLeft = "Less than a minute left";
    } else if (view.Long) {
        timeLeft = "Measuring the time left";
    }
    // The row under the bar only when it has something to say
    const bool underRow = !view.Indeterminate || !timeLeft.empty();
    const float cw = std::min(300.0F, W - 40.0F), cx = (W - cw) * 0.5F, cy = 84.0F;
    const float notesH = view.Long ? 8.0F + 9.0F * static_cast<float>(view.Notes.size()) : 0.0F;
    const float ch = (underRow ? 62.0F : 48.0F) + notesH;
    Card(out, cx, cy, cw, ch, "");
    const float left = cx + 12.0F, right = cx + cw - 12.0F, barW = right - left;
    std::string count;
    if (view.Total != 0U) {
        char text[64];
        std::snprintf(text, sizeof text, "%zu of %zu", view.Done, view.Total);
        count = text;
    }
    const float countW = count.empty() ? 0.0F : Measure(7.6F, count, true) + 6.0F;
    Text(out, left, cy + 16.0F, Fitted(9.0F, view.Step, barW - countW), kText, view.Step, Menu::TextAlign::Left, true);
    if (!count.empty()) Text(out, right, cy + 16.0F, 7.6F, kText, count, Menu::TextAlign::Right, true);

    // The bar: the track, the amount (or, while no count is known, a stretch sweeping along it), a light edge on top
    const float by = cy + 27.0F, bh = 9.0F;
    Round(out, left, by, barW, bh, bh * 0.5F, Hex(0x5A3C14, 0.28F), kLRaise);
    float fillX = left, fillW = barW * std::clamp(view.Fraction, 0.0F, 1.0F);
    if (view.Indeterminate) {
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const float t = static_cast<float>(std::fmod(seconds, 1.6) / 1.6);
        const float stretch = barW * 0.28F;
        fillX = left - stretch + (barW + stretch) * t;
        fillW = stretch;
        const float clippedX = std::max(left, fillX);
        fillW = std::min(left + barW, fillX + fillW) - clippedX;
        fillX = clippedX;
    }
    if (fillW > 0.5F) {
        const float w = std::max(bh, fillW);
        Round(out, std::min(fillX, left + barW - w), by, w, bh, bh * 0.5F, Hex(kSetBlue), kLIcon);
        Round(out, std::min(fillX, left + barW - w) + 2.0F, by + 1.2F, std::max(0.0F, w - 4.0F), 2.4F, 1.2F,
              Hex(0xFFFFFF, 0.28F), kLText);
    }
    // Under it: how far, and the time left once the rate is measured
    const float uy = by + bh + 9.0F;
    if (!view.Indeterminate) {
        char percent[16];
        std::snprintf(percent, sizeof percent, "%d%%", static_cast<int>(std::clamp(view.Fraction, 0.0F, 1.0F) * 100.0F));
        Text(out, left, uy, 6.6F, kMute, percent);
    }
    if (!timeLeft.empty()) Text(out, right, uy, 6.6F, kMute, timeLeft, Menu::TextAlign::Right);
    if (view.Long) {
        float ny = uy + 6.0F;
        Fill(out, left, ny, barW, 0.4F, Hex(kMute, 0.45F), kLRaise);
        ny += 9.0F;
        for (const auto& note : view.Notes) {
            Text(out, cx + cw * 0.5F, ny, Fitted(6.6F, note, barW, false), kText, note, Menu::TextAlign::Center);
            ny += 9.0F;
        }
    }
    return out;
}

}   // namespace Oot3dA32Window
