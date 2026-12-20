// What the game hands over for each of the reference's items. Most have an entry of
// their own in its get-item table. The rest borrow one spare entry, with a model and
// text of the game's, and what they do is written to the save here.
#pragma once
#include "oot3d_vr_randomizer_awards.h"
#include "oot3d_vr_randomizer_world.h"

#include <array>
#include <string>
#include <string_view>

namespace Oot3dA32Window::Randomizer {

enum class Effect : uint8_t {
    Row,        // The game's own entry, or one of Reward's
    Give,       // An item which its own code stores, without an entry that shows it
    Key, Guide, Meter, Defense, Fill, Beans, Piece, Trap, Silver, Health, Purse, Note
};
enum GuideBit : uint8_t { BossKeyBit = 1, CompassBit = 2, MapBit = 4 };
// Text is a message of the game's. With OwnWords, Wording has the text instead.
// The game's note models are unfinished (one plain red shape), so songs show the two
// ocarinas. A Triforce Piece shows the medallion with the Triforce on it.
constexpr uint8_t SilverModel = 113, PurseModel = 35, WarpSongModel = 47, SongModel = 70, TriforceModel = 17;
constexpr uint8_t OwnWords = 0x60, SpareRow = 0x7d, ChestTrap = 0x7c, SharedGauntlets = 0x35;
struct Award {
    Effect Do = Effect::Row;
    uint8_t Id = 0;             // The entry, the item, the bottle's contents or the guide's bit
    uint8_t Area = 0, Count = 0;
    uint8_t Draw = 0, Text = OwnWords;
    uint16_t Item = 0;
    constexpr bool Valid() const { return Do != Effect::Row || Id; }
};

constexpr Award Entry(uint8_t id) { return {Effect::Row, id}; }

// Every item which the full pool can place. An empty award means that the game has
// nothing for it yet.
constexpr Award AwardOf(uint16_t item) {
    namespace I = Logic::Item;
    // A pouch holds as many as its layout has. See Settle.
    if (const int puzzle = Logic::PuzzleOf(item); puzzle >= 0)
        return {Effect::Silver, 0, uint8_t(puzzle), uint8_t(item == Logic::SilverItems[puzzle].Rupee), SilverModel};
    const auto key = [](uint8_t area, uint8_t count = 1) { return Award{Effect::Key, 0, area, count, 2}; };
    const auto guide = [](uint8_t bit, uint8_t area) {
        return Award{Effect::Guide, bit, area, 0, uint8_t(bit == BossKeyBit ? 10 : bit == CompassBit ? 11 : 28)};
    };
    const auto give = [](uint8_t id, uint8_t draw, uint8_t text) { return Award{Effect::Give, id, 0, 0, draw, text}; };
    const auto fill = [](uint8_t id, uint8_t draw) { return Award{Effect::Fill, id, 0, 0, draw}; };
    switch (item) {
    case I::Progressive_Hookshot: return Entry(ProgressiveHookshot);
    case I::Progressive_Strength_Upgrade: return Entry(ProgressiveStrength);
    case I::Bomb_Bag: return Entry(ProgressiveBombBag);
    case I::Bow: return Entry(ProgressiveBow);
    case I::Slingshot: return Entry(ProgressiveSlingshot);
    case I::Progressive_Wallet: return Entry(ProgressiveWallet);
    case I::Progressive_Scale: return Entry(ProgressiveScale);
    case I::Deku_Stick_Capacity: return Entry(ProgressiveSticks);
    case I::Deku_Nut_Capacity: return Entry(ProgressiveNuts);
    case I::Ocarina: return Entry(ProgressiveOcarina);

    case I::Kokiri_Sword: return Entry(0x27);
    case I::Giants_Knife: return Entry(0x28);
    case I::Deku_Shield: return Entry(0x29);
    case I::Hylian_Shield: return Entry(0x2a);
    case I::Mirror_Shield: return Entry(0x2b);
    case I::Goron_Tunic: return Entry(0x2c);
    case I::Zora_Tunic: return Entry(0x2d);
    case I::Iron_Boots: return Entry(0x2e);
    case I::Hover_Boots: return Entry(0x2f);
    case I::Biggoron_Sword: return Entry(0x57);
    case I::Boomerang: return Entry(0x06);
    case I::Lens_of_Truth: return Entry(0x0a);
    case I::Megaton_Hammer: return Entry(0x0d);
    case I::Stone_of_Agony: return Entry(0x39);
    case I::Gerudo_Membership_Card: return Entry(0x3a);
    case I::Fire_Arrows: return Entry(0x58);
    case I::Ice_Arrows: case I::Blue_Fire_Arrows: return Entry(0x59);
    case I::Light_Arrows: return Entry(0x5a);
    case I::Dins_Fire: return Entry(0x5c);
    case I::Farores_Wind: return Entry(0x5d);
    case I::Nayrus_Love: return Entry(0x5e);

    case I::Bottle: return Entry(0x0f);
    case I::Bottle_with_Milk: return Entry(0x14);
    case I::Rutos_Letter: return Entry(0x15);
    case I::Bottle_with_Red_Potion: return fill(0x15, 43);
    case I::Bottle_with_Green_Potion: return fill(0x16, 44);
    case I::Bottle_with_Blue_Potion: return fill(0x17, 45);
    case I::Bottle_with_Fairy: return fill(0x18, 1);
    case I::Bottle_with_Fish: return fill(0x19, 1);
    case I::Bottle_with_Blue_Fire: return fill(0x1c, 1);
    case I::Bottle_with_Bugs: return fill(0x1d, 1);
    case I::Bottle_with_Big_Poe: return fill(0x1e, 1);
    case I::Bottle_with_Poe: return fill(0x20, 1);
    case I::Milk: return Entry(0x50);
    case I::Blue_Potion: return Entry(0x12);

    case I::Zeldas_Letter: return Entry(0x0b);
    case I::Weird_Egg: return Entry(0x47);
    case I::Chicken: return Entry(0x19);
    case I::Keaton_Mask: return Entry(0x1a);
    case I::Skull_Mask: return Entry(0x17);
    case I::Spooky_Mask: return Entry(0x18);
    case I::Bunny_Hood: return Entry(0x1b);
    case I::Goron_Mask: return Entry(0x51);
    case I::Zora_Mask: return Entry(0x52);
    case I::Gerudo_Mask: return Entry(0x53);
    case I::Mask_of_Truth: return Entry(0x1c);
    case I::Pocket_Egg: return Entry(0x1d);
    case I::Pocket_Cucco: return Entry(0x1e);
    case I::Cojiro: return Entry(0x0e);
    case I::Odd_Mushroom: return Entry(0x1f);
    case I::Odd_Potion: return Entry(0x20);
    case I::Poachers_Saw: return Entry(0x21);
    case I::Broken_Sword: return Entry(0x22);
    case I::Prescription: return Entry(0x23);
    case I::Eyeball_Frog: return Entry(0x24);
    case I::Eyedrops: return Entry(0x25);
    case I::Claim_Check: return Entry(0x26);

    case I::Piece_of_Heart: case I::Piece_of_Heart_Out_of_Logic: return Entry(0x3e);
    case I::Piece_of_Heart_Treasure_Chest_Game: return Entry(0x76);
    case I::Heart_Container: return Entry(0x3d);
    case I::Recovery_Heart: return Entry(0x48);
    case I::Rupee_1: return Entry(0x4c);
    case I::Rupees_5: return Entry(0x4d);
    case I::Rupees_20: return Entry(0x4e);
    case I::Rupees_50: return Entry(0x55);
    case I::Rupees_200: return Entry(0x56);
    case I::Rupee_Treasure_Chest_Game_1: return Entry(0x72);
    case I::Rupees_Treasure_Chest_Game_5: return Entry(0x73);
    case I::Rupees_Treasure_Chest_Game_20: return Entry(0x74);
    case I::Rupees_Treasure_Chest_Game_50: return Entry(0x75);
    case I::Bomb_1: return Entry(0x65);
    case I::Bombs_5: return Entry(0x01);
    case I::Bombs_10: return Entry(0x66);
    case I::Bombs_20: return Entry(0x67);
    case I::Bombchus_5: return Entry(0x6a);
    case I::Bombchus_10: case I::Bombchus: return Entry(0x03);
    case I::Bombchus_20: return Entry(0x6b);
    case I::Deku_Stick_1: return Entry(0x07);
    case I::Deku_Nuts_5: return Entry(0x02);
    case I::Deku_Nuts_10: return Entry(0x64);
    case I::Arrows_5: return Entry(0x49);
    case I::Arrows_10: return Entry(0x4a);
    case I::Arrows_30: return Entry(0x4b);
    case I::Deku_Seeds_30: return Entry(0x69);
    case I::Magic_Bean: case I::Buy_Magic_Bean: return Entry(0x16);
    case I::Fairy_Drop: return {Effect::Health, 0, 0, 8, 9};
    case I::Magic_Bean_Pack: return {Effect::Beans, 0, 0, 10, 62};

    case I::Buy_Arrows_30: return Entry(0x4b);
    case I::Buy_Bombs_5_for_35_Rupees: return Entry(0x01);
    case I::Buy_Deku_Nut_5: return Entry(0x02);
    case I::Buy_Deku_Seeds_30: return Entry(0x69);
    case I::Buy_Deku_Shield: return Entry(0x29);
    case I::Buy_Deku_Stick_1: return Entry(0x07);
    case I::Buy_Green_Potion: return Entry(0x11);
    case I::Buy_Red_Potion_for_30_Rupees: return Entry(0x10);

    case I::Magic_Meter: return {Effect::Meter, 0, 0, 0, 31, 0xe4};
    case I::Double_Defense: return {Effect::Defense, 0, 0, 0, 19, 0xe5};
    case I::Triforce_Piece: return {Effect::Piece, 0, 0, 1, TriforceModel};
    case I::Ice_Trap: return {Effect::Trap, ChestTrap, 0, 0, 55};
    case I::Gold_Skulltula_Token: return {Effect::Give, 0x71, 0, 0, 99};

    case I::Ocarina_A_Button: return {Effect::Note, 0, 0, 0, SongModel};
    case I::Ocarina_C_up_Button: return {Effect::Note, 1, 0, 0, SongModel};
    case I::Ocarina_C_down_Button: return {Effect::Note, 2, 0, 0, SongModel};
    case I::Ocarina_C_left_Button: return {Effect::Note, 3, 0, 0, SongModel};
    case I::Ocarina_C_right_Button: return {Effect::Note, 4, 0, 0, SongModel};

    case I::Minuet_of_Forest: return give(0x5a, WarpSongModel, 0x73);
    case I::Bolero_of_Fire: return give(0x5b, WarpSongModel, 0x74);
    case I::Serenade_of_Water: return give(0x5c, WarpSongModel, 0x75);
    case I::Requiem_of_Spirit: return give(0x5d, WarpSongModel, 0x76);
    case I::Nocturne_of_Shadow: return give(0x5e, WarpSongModel, 0x77);
    case I::Prelude_of_Light: return give(0x5f, WarpSongModel, 0x78);
    case I::Zeldas_Lullaby: return give(0x60, SongModel, 0xd4);
    case I::Eponas_Song: return give(0x61, SongModel, 0xd2);
    case I::Sarias_Song: return give(0x62, SongModel, 0xd1);
    case I::Suns_Song: return give(0x63, SongModel, 0xd3);
    case I::Song_of_Time: return give(0x64, SongModel, 0xd5);
    case I::Song_of_Storms: return give(0x65, SongModel, 0xd6);
    case I::Forest_Medallion: return give(0x66, 12, 0x3e);
    case I::Fire_Medallion: return give(0x67, 13, 0x3c);
    case I::Water_Medallion: return give(0x68, 14, 0x3d);
    case I::Spirit_Medallion: return give(0x69, 15, 0x3f);
    case I::Shadow_Medallion: return give(0x6a, 16, 0x41);
    case I::Light_Medallion: return give(0x6b, 17, 0x40);
    case I::Kokiri_Emerald: return give(0x6c, 136, 0x80);
    case I::Goron_Ruby: return give(0x6d, 137, 0x81);
    case I::Zora_Sapphire: return give(0x6e, 138, 0x82);

    case I::Small_Key_Forest_Temple: return key(3);
    case I::Small_Key_Fire_Temple: return key(4);
    case I::Small_Key_Water_Temple: return key(5);
    case I::Small_Key_Spirit_Temple: return key(6);
    case I::Small_Key_Shadow_Temple: return key(7);
    case I::Small_Key_Bottom_of_the_Well: return key(8);
    case I::Small_Key_Gerudo_Training_Ground: return key(11);
    case I::Small_Key_Thieves_Hideout: return key(12);
    case I::Small_Key_Ganons_Castle: return key(13);
    case I::Small_Key_Treasure_Chest_Game: return key(16);
    // A ring holds as many as its dungeon's layout has. See Settle.
    case I::Small_Key_Ring_Forest_Temple: return key(3, 0);
    case I::Small_Key_Ring_Fire_Temple: return key(4, 0);
    case I::Small_Key_Ring_Water_Temple: return key(5, 0);
    case I::Small_Key_Ring_Spirit_Temple: return key(6, 0);
    case I::Small_Key_Ring_Shadow_Temple: return key(7, 0);
    case I::Small_Key_Ring_Bottom_of_the_Well: return key(8, 0);
    case I::Small_Key_Ring_Gerudo_Training_Ground: return key(11, 0);
    case I::Small_Key_Ring_Thieves_Hideout: return key(12, 0);
    case I::Small_Key_Ring_Ganons_Castle: return key(13, 0);
    case I::Small_Key_Ring_Treasure_Chest_Game: return key(16, 0);
    case I::Boss_Key_Forest_Temple: return guide(BossKeyBit, 3);
    case I::Boss_Key_Fire_Temple: return guide(BossKeyBit, 4);
    case I::Boss_Key_Water_Temple: return guide(BossKeyBit, 5);
    case I::Boss_Key_Spirit_Temple: return guide(BossKeyBit, 6);
    case I::Boss_Key_Shadow_Temple: return guide(BossKeyBit, 7);
    case I::Boss_Key_Ganons_Castle: return guide(BossKeyBit, 10);
    case I::Map_Deku_Tree: return guide(MapBit, 0);
    case I::Map_Dodongos_Cavern: return guide(MapBit, 1);
    case I::Map_Jabu_Jabus_Belly: return guide(MapBit, 2);
    case I::Map_Forest_Temple: return guide(MapBit, 3);
    case I::Map_Fire_Temple: return guide(MapBit, 4);
    case I::Map_Water_Temple: return guide(MapBit, 5);
    case I::Map_Spirit_Temple: return guide(MapBit, 6);
    case I::Map_Shadow_Temple: return guide(MapBit, 7);
    case I::Map_Bottom_of_the_Well: return guide(MapBit, 8);
    case I::Map_Ice_Cavern: return guide(MapBit, 9);
    case I::Compass_Deku_Tree: return guide(CompassBit, 0);
    case I::Compass_Dodongos_Cavern: return guide(CompassBit, 1);
    case I::Compass_Jabu_Jabus_Belly: return guide(CompassBit, 2);
    case I::Compass_Forest_Temple: return guide(CompassBit, 3);
    case I::Compass_Fire_Temple: return guide(CompassBit, 4);
    case I::Compass_Water_Temple: return guide(CompassBit, 5);
    case I::Compass_Spirit_Temple: return guide(CompassBit, 6);
    case I::Compass_Shadow_Temple: return guide(CompassBit, 7);
    case I::Compass_Bottom_of_the_Well: return guide(CompassBit, 8);
    case I::Compass_Ice_Cavern: return guide(CompassBit, 9);
    default: return {};
    }
}

// How many small keys the game's own layout holds for a ring's dungeon.
constexpr unsigned KeysIn(bool mq, uint16_t key) {
    const auto& map = mq ? Logic::MqMap : Logic::NormalMap;
    unsigned count = 0;
    for (unsigned i = 0; i < map.PlaceCount; ++i) count += map.Places[i].Check > 1 && map.Places[i].Holds == key;
    return count;
}

// The award for an item as Link is now: the next step of an upgrade, or a blue rupee
// for what he has no room for.
constexpr Award Settle(uint16_t item, const Inventory& save, bool mq, bool ringsBossKey) {
    auto award = AwardOf(item);
    award.Item = item;
    // The reference's third wallet. The game has no more than two.
    if (award.Do == Effect::Row && award.Id == ProgressiveWallet && save.Upgrade(12, 3) >= 2)
        return {Effect::Purse, 0, 0, 0, PurseModel, OwnWords, item};
    if (award.Do == Effect::Row && award.Id) {
        const auto id = Resolve(save, award.Id);
        award.Id = id ? id : BlueRupee;
        // This one starts Nabooru's capture. Its strength is given without the scene.
        if (award.Id == SharedGauntlets) return {Effect::Give, 0x51, 0, 0, 73, 0x5b, item};
    } else if (award.Do == Effect::Fill && !save.BottleSlot(0xff)) {
        award = Entry(BlueRupee);
        award.Item = item;
    } else if (award.Do == Effect::Silver && !award.Count) {
        award.Count = uint8_t(Logic::SilversIn(mq ? Logic::MqMap : Logic::NormalMap, award.Area));
        award.Id = 1;
    } else if (award.Do == Effect::Key && !award.Count) {
        for (const auto& ring : Logic::RingItems)
            if (ring.Ring == item) {
                award.Count = uint8_t(KeysIn(mq, ring.Key));
                award.Id = ringsBossKey && ring.BossKey ? BossKeyBit : 0;
            }
    }
    return award;
}

constexpr const char* DungeonName(uint8_t area) {
    switch (area) {
    case 0: return "Deku Tree";
    case 1: return "Dodongo's Cavern";
    case 2: return "Jabu-Jabu's Belly";
    case 3: return "Forest Temple";
    case 4: return "Fire Temple";
    case 5: return "Water Temple";
    case 6: return "Spirit Temple";
    case 7: return "Shadow Temple";
    case 8: return "Bottom of the Well";
    case 9: return "Ice Cavern";
    case 10: case 13: return "Ganon's Castle";
    case 11: return "Gerudo Training Ground";
    case 12: return "Thieves' Hideout";
    case 16: return "Treasure Chest Game";
    default: return "";
    }
}

// The reference's names with what its tables leave out
inline std::string Proper(std::string name) {
    constexpr std::pair<const char*, const char*> marks[] = {
        {"Zeldas", "Zelda's"}, {"Eponas", "Epona's"}, {"Sarias", "Saria's"}, {"Suns Song", "Sun's Song"}, {"Nayrus", "Nayru's"},
        {"Farores", "Farore's"}, {"Dins", "Din's"}, {"Rutos", "Ruto's"}, {"Poachers", "Poacher's"}, {"Giants", "Giant's"},
        {"Biggoron Sword", "Biggoron's Sword"}, {"Dodongos", "Dodongo's"}, {"Jabu Jabus", "Jabu Jabu's"}, {"Ganons", "Ganon's"},
        {"Thieves Hideout", "Thieves' Hideout"}, {"Links", "Link's"}, {"Midos", "Mido's"}, {"Impas", "Impa's"}, {"Dampes", "Dampe's"},
        {"Talons", "Talon's"}, {"Royal Familys", "Royal Family's"}, {"Zoras", "Zora's"}, {"Darunias", "Darunia's"}, {"Pierre", "Pierre's"},
        {"Scarecrow Song", "Scarecrow's Song"}, {"Stone of Agony", "Shard of Agony"}};
    for (const auto& [from, to] : marks)
        if (const auto at = name.find(from); at != std::string::npos && name.compare(at, std::strlen(to), to)) name.replace(at, std::strlen(from), to);
    return name;
}
// What Link would get for it, in a few words: an upgrade by the name of its next step.
inline std::string Called(const Award& award) {
    if (award.Do == Effect::Purse) return "Tycoon's Wallet";
    if (award.Do == Effect::Row) switch (award.Id) {
        case 0x08: return "Hookshot";
        case 0x09: return "Longshot";
        case 0x54: return "Goron's Bracelet";
        case 0x35: return "Silver Gauntlets";
        case 0x36: return "Golden Gauntlets";
        case 0x32: return "Bomb Bag";
        case 0x33: return "Big Bomb Bag";
        case 0x34: return "Biggest Bomb Bag";
        case 0x04: return "Fairy Bow";
        case 0x30: return "Big Quiver";
        case 0x31: return "Biggest Quiver";
        case 0x05: return "Fairy Slingshot";
        case 0x60: return "Big Bullet Bag";
        case 0x7b: return "Biggest Bullet Bag";
        case 0x45: return "Adult's Wallet";
        case 0x46: return "Giant's Wallet";
        case 0x37: return "Silver Scale";
        case 0x38: return "Golden Scale";
        case 0x77: case 0x78: return "Deku Stick Upgrade";
        case 0x79: case 0x7a: return "Deku Nut Upgrade";
        case 0x3b: return "Fairy Ocarina";
        case 0x0c: return "Ocarina of Time";
        case BlueRupee: return "Rupees (5)";
        default: break;
    }
    if (award.Do == Effect::Note)
        return std::array<const char*, 5>{"Ocarina A Note", "Ocarina C-up Note", "Ocarina C-down Note", "Ocarina C-left Note", "Ocarina C-right Note"}[award.Id % 5];
    if (award.Item == Logic::Item::Progressive_Strength_Upgrade) return "Silver Gauntlets";
    return Proper(Logic::Names[Logic::ItemNames[award.Item]]);
}

// What a shelf of a shop says: what lies there with its price, or the question whether to
// buy it, as the game sets both. A special deal is there only once.
inline std::string Selling(std::string name, unsigned price, bool deal, bool question) {
    const std::string end("\x7f\0", 2), line = "\x7f\x1c", plain("\x7f\x1d\0", 3), red = "\x7f\x1d\x41";
    // Whose key or map it is goes on the line of the price if it is too long for the first.
    std::string whose;
    if (const auto at = name.find(" ("); name.size() > 30 && at != std::string::npos) whose = name.substr(at + 1) + " ", name.resize(at);
    const std::string cost = whose + std::to_string(price) + (price == 1 ? " Rupee" : " Rupees");
    if (question) return "\x7f\x04" + name + line + cost + "\x7f\x05" + line + std::string("\x7f\x1a\xff\xff\xff\xff") + "\x7f\x1d\x42" "Buy" + line + "Don't buy" + plain + end;
    return "\x7f\x04" + red + name + line + cost + plain + (deal ? line + "There is only one of these." : std::string()) +
           "\x7f\x05" + std::string("\x7f\x06\0", 3) + end;
}

// What a scrub asks of Link once he is beaten. The game's own question follows.
inline std::string ScrubOffer(unsigned price) {
    const std::string red = "\x7f\x1d\x41", plain("\x7f\x1d\0", 3);
    return std::string("\x7f\x0e\x00\x01\x00\x02\xf2", 7) + "All right! You win! In return, I will sell\x7f\x1cyou a " + red +
           "mysterious item" + plain + " for " + red + std::to_string(price) + (price == 1 ? " Rupee" : " Rupees") + plain + "!" +
           "\x7f\x03\x10\xa3" + std::string("\x7f\0", 2);
}

// The message box for an award without a text of the game's. Its control codes start
// with 7F: an icon, a colour, a new line, and the end.
// Pieces and goal are for what is counted: how many there are with this one, and how many it takes.
inline std::string Wording(const Award& award, unsigned pieces = 0, unsigned goal = 0) {
    const auto icon = [](unsigned item) { return std::string("\x7f\x0f") + char(item); };
    const auto in = [](char colour, std::string_view text) {
        return std::string("\x7f\x1d") + colour + std::string(text) + std::string("\x7f\x1d\0", 3);
    };
    constexpr char Red = 0x41, Green = 0x42, Blue = 0x43, Light = 0x44, Yellow = 0x46;
    const std::string start = "\x7f\x04", done = "\x7f\x05", line = "\x7f\x1c", end("\x7f\0", 2);
    const std::string place = award.Area == 13 || award.Area == 10 || award.Area == 1 || award.Area == 2 ?
                              DungeonName(award.Area) : std::string("the ") + DungeonName(award.Area);
    std::string text;
    switch (award.Do) {
    case Effect::Key:
        if (award.Count == 1) text = icon(0x77) + start + "You found a " + in(Red, "Small Key") + "!" + done + line + "It opens a door in" + line;
        else text = icon(0x77) + start + "You found a " + in(Red, "Small Key Ring") + "!" + done + line +
                    (award.Id ? "It holds the Boss Key and every key for" : "It holds every small key for") + line;
        return text + in(Light, place) + "." + end;
    case Effect::Guide:
        text = award.Id == BossKeyBit ? icon(0x74) + start + "You got the " + in(Red, "Boss Key") + "!" :
               award.Id == CompassBit ? icon(0x75) + start + "You found the " + in(Red, "Compass") + "!" :
                                        icon(0x76) + start + "You found the " + in(Red, "Dungeon Map") + "!";
        return text + done + line + "It belongs to " + in(Light, place) + "." + end;
    case Effect::Fill: {
        const char* what = award.Id == 0x15 ? "Red Potion" : award.Id == 0x16 ? "Green Potion" : award.Id == 0x17 ? "Blue Potion" :
                           award.Id == 0x18 ? "Fairy" : award.Id == 0x19 ? "Fish" : award.Id == 0x1c ? "Blue Fire" :
                           award.Id == 0x1d ? "Bugs" : award.Id == 0x1e ? "Big Poe" : "Poe";
        return icon(award.Id) + start + "You got a " + in(Red, "Bottle") + "!" + done + line + "Inside: " + in(Light, what) + "." + end;
    }
    case Effect::Beans:
        return icon(0x10) + start + "You got a pack of " + in(Red, "Magic Beans") + "!" + done + line + "There are ten of them." + end;
    case Effect::Piece:
        text = start + "You found a " + in(Yellow, "Triforce Piece") + "!" + done;
        if (pieces && goal) text += line + (pieces >= goal ? "You have found " + in(Light, "enough of them") + "!" :
                                            "That makes " + in(Light, std::to_string(pieces)) + ". You need " + in(Light, std::to_string(goal)) + ".");
        return text + end;
    case Effect::Silver:
        text = start + "You found a " + in(Light, award.Id ? "Silver Rupee Pouch" : "Silver Rupee") + "!" + done + line +
               in(Light, Settings::SilverPuzzles[award.Area]);
        if (goal) text += line + (pieces >= goal ? std::string("You have found all of them!") :
                                  "You have " + in(Light, std::to_string(pieces)) + " of " + in(Light, std::to_string(goal)) + ".");
        return text + end;
    case Effect::Health:
        return icon(0x18) + start + "You found a " + in(Red, "Fairy") + "!" + done + line + "It heals your wounds." + end;
    case Effect::Note: {
        constexpr const char* names[] = {"A Note", "C-up Note", "C-down Note", "C-left Note", "C-right Note"};
        constexpr const char* plays[] = {"Press A", "Push a stick up", "Push a stick down", "Push a stick left", "Push a stick right"};
        return start + "You got the Ocarina's " + in(Red, names[award.Id % 5]) + "!" + done + line + plays[award.Id % 5] + " to play it." + end;
    }
    case Effect::Purse:
        return icon(0x57) + start + "You got the " + in(Red, "Tycoon's Wallet") + "!" + done + line + "It holds up to " + in(Light, "999 Rupees") + "." + end;
    case Effect::Trap:
        return start + in(Blue, "It was an Ice Trap!") + done + end;
    case Effect::Give:
        if (award.Id == 0x71) return icon(0x71) + start + "You got a " + in(Red, "Gold Skulltula Token") + "!" + done + end;
        break;
    default: break;
    }
    (void)Green;
    return start + "You got something!" + done + end;
}

// Every item of the full pool that a game can hold has to be one which Link can take.
constexpr bool GrantsComplete() {
    for (const auto* map : {&Logic::NormalMap, &Logic::MqMap})
        for (unsigned i = 0; i < map->PlaceCount; ++i) {
            const auto& place = map->Places[i];
            if (place.Check <= 1 || place.Kind == Logic::ShopPlace || !place.Holds) continue;
            if (!AwardOf(place.Holds).Valid()) return false;
        }
    return true;
}
static_assert(GrantsComplete());

} // namespace Oot3dA32Window::Randomizer
