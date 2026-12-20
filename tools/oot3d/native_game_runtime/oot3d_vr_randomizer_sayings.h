// The words of the randomizer's hints, and how a text becomes a message of the
// game's. Colours stand in a text as <r...>, with the letters of Ink.
#pragma once
#include "oot3d_vr_randomizer_grants.h"
#include "oot3d_vr_randomizer_plan.h"

#include <span>

namespace Oot3dA32Window::Randomizer::Hints {

namespace O = Randomizer::Settings;
using namespace Randomizer::Logic;

// ---- A text as a message ----

constexpr unsigned BoxWidth = 282, BoxLines = 4;
// How wide the letters of the game's message font are, from the space on
constexpr uint8_t Letters[] = {
    4, 3, 5, 9, 9, 11, 9, 4, 5, 5, 6, 8, 4, 6, 3, 6, 8, 4, 8, 8, 8, 8, 8, 8, 8, 8, 3, 3, 8, 9, 8, 7, 11, 11, 9, 10, 9, 8, 8, 10, 9, 3, 8, 9,
    7, 11, 9, 11, 9, 11, 9, 9, 9, 9, 10, 12, 9, 10, 9, 5, 6, 5, 7, 8, 4, 8, 8, 8, 8, 8, 5, 8, 7, 3, 4, 7, 3, 10, 7, 9, 8, 8, 5, 7, 5, 7, 8,
    9, 8, 8, 8, 5, 3, 5, 6};
static_assert(std::size(Letters) == 95);
constexpr char Ink(char letter) {
    return letter == 'r' ? 0x41 : letter == 'g' ? 0x42 : letter == 'b' ? 0x43 : letter == 'l' ? 0x44 : letter == 'p' ? 0x45 : 0x46;
}
inline std::string Plain(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i)
        if (text[i] == '<') ++i;
        else if (text[i] != '>') out += text[i] == '\n' || text[i] == '\f' ? ' ' : text[i];
    return out;
}
inline unsigned WidthOf(std::string_view text) {
    unsigned wide = 0;
    // A letter of two bytes counts once.
    for (const char c : Plain(text)) wide += c >= ' ' && c < 127 ? Letters[c - ' '] : (uint8_t(c) & 0xc0) == 0x80 ? 0U : 8U;
    return wide;
}
// In lines and boxes which fit. A new line in the text is kept, and a form feed
// starts a box. Yes and No are a choice which ends it, on the last two lines of a box.
inline std::string Message(std::string_view text, const char* yes = nullptr, const char* no = nullptr) {
    const std::string line = "\x7f\x1c", box = "\x7f\x01\x7f\x1c";
    std::string out, row, word;
    unsigned lines = 0;
    const auto coded = [](const std::string& plain) {
        std::string result;
        for (std::size_t i = 0; i < plain.size(); ++i)
            if (plain[i] == '<') result += std::string("\x7f\x1d") + Ink(plain[++i]);
            else if (plain[i] == '>') result += std::string("\x7f\x1d\0", 3);
            else result += plain[i];
        return result;
    };
    const auto end = [&] {
        if (lines == BoxLines) out += box, lines = 0;
        else if (lines) out += line;
        out += coded(row);
        row.clear();
        ++lines;
    };
    const auto put = [&] {
        if (word.empty()) return;
        if (!row.empty() && WidthOf(row + " " + word) > BoxWidth) end();
        row += (row.empty() ? "" : " ") + word;
        word.clear();
    };
    for (const char c : text) {
        if (c == ' ') put();
        else if (c == '\n') put(), end();
        else if (c == '\f') {
            put();
            if (!row.empty()) end();
            lines = BoxLines;
        } else word += c;
    }
    put();
    if (!row.empty()) end();
    if (yes) {
        if (lines > 2) out += box, lines = 1;
        for (; lines < 3; ++lines) out += line;
        out += std::string("\x7f\x1a\xff\xff\xff\xff\x7f\x1d\x42") + yes + line + no + std::string("\x7f\x1d\0", 3);
    }
    return out + std::string("\x7f\0", 2);
}

// ---- Names ----

constexpr bool Vowel(char c) { return c == 'A' || c == 'E' || c == 'I' || c == 'O' || c == 'U'; }
// An item as part of a sentence
inline std::string Clear(uint16_t item) {
    switch (item) {
    case Item::Progressive_Strength_Upgrade: return "a Strength Upgrade";
    case Item::Progressive_Scale: return "a Zora Scale";
    case Item::Ice_Trap: return "an Ice Trap";
    case Item::Piece_of_Heart_Treasure_Chest_Game: return "a Piece of Heart";
    case Item::Ocarina_A_Button: return "the Ocarina's A Note";
    case Item::Ocarina_C_up_Button: return "the Ocarina's C-up Note";
    case Item::Ocarina_C_down_Button: return "the Ocarina's C-down Note";
    case Item::Ocarina_C_left_Button: return "the Ocarina's C-left Note";
    case Item::Ocarina_C_right_Button: return "the Ocarina's C-right Note";
    case Item::Double_Defense: return "Double Defense";
    case Item::Cojiro: return "Cojiro";
    case Item::Deku_Stick_Capacity: return "a Deku Stick Upgrade";
    case Item::Deku_Nut_Capacity: return "a Deku Nut Upgrade";
    default: break;
    }
    const auto kind = Items[item].Kind;
    std::string name = NameOf(item), whose;
    for (const char* word : {"Progressive ", "Buy "}) if (name.starts_with(word)) name.erase(0, std::strlen(word));
    if (const auto at = name.find(" for "); at != std::string::npos && kind == ShopItem) name.erase(at);
    // Goods which come by the number
    if (const auto at = name.rfind(" ("); at != std::string::npos && name[at + 2] >= '0' && name[at + 2] <= '9') {
        const auto count = name.substr(at + 2, name.size() - at - 3);
        name.resize(at);
        if (count != "1") return count + " " + name + (name.back() == 's' ? "" : "s");
    }
    // Whose key or rupee it is
    if (const auto at = name.find(" ("); at != std::string::npos && ((kind >= MapItem && kind <= SilverItem) || name.starts_with("Small Key Ring"))) {
        whose = " (" + Proper(name.substr(at + 2, name.size() - at - 3)) + ")";
        name.resize(at);
    }
    name = Proper(name);
    if (name.find("'s ") != std::string::npos) return name + whose;
    const bool one = kind == RewardItem || kind == SongItem || item == Item::Lens_of_Truth || item == Item::Mirror_Shield || item == Item::Megaton_Hammer ||
        item == Item::Kokiri_Sword || item == Item::Boomerang || item == Item::Stone_of_Agony || item == Item::Gerudo_Membership_Card ||
        item == Item::Iron_Boots || item == Item::Hover_Boots || item == Item::Fire_Arrows || item == Item::Ice_Arrows || item == Item::Light_Arrows ||
        item == Item::Blue_Fire_Arrows || item == Item::Mask_of_Truth;
    if (one) return "the " + name + whose;
    if (name.back() == 's' && kind != CompassItem) return name;
    return (Vowel(name[0]) ? "an " : "a ") + name + whose;
}
// The same as a riddle, for when Clearer Hints is off
inline std::string Veiled(uint16_t item) {
    switch (item) {
    case Item::Progressive_Hookshot: return "a chain with a hunger for wood";
    case Item::Progressive_Strength_Upgrade: return "the might to move mountains";
    case Item::Progressive_Scale: return "a longer breath";
    case Item::Progressive_Wallet: return "room for riches";
    case Item::Bow: return "a string that strikes from afar";
    case Item::Slingshot: return "a fork that spits seeds";
    case Item::Bomb_Bag: return "a sack of thunder";
    case Item::Bombchus: case Item::Bombchus_5: case Item::Bombchus_10: case Item::Bombchus_20: return "mice with a short temper";
    case Item::Boomerang: return "a friend who always comes back";
    case Item::Megaton_Hammer: return "a dragon's headache";
    case Item::Lens_of_Truth: return "an eye without lies";
    case Item::Magic_Meter: return "a spark within";
    case Item::Dins_Fire: return "a ring of flames";
    case Item::Farores_Wind: return "a door you carry with you";
    case Item::Nayrus_Love: return "a blue embrace";
    case Item::Fire_Arrows: return "a burning sting";
    case Item::Ice_Arrows: return "a freezing sting";
    case Item::Light_Arrows: return "evil's undoing";
    case Item::Iron_Boots: return "shoes that sink";
    case Item::Hover_Boots: return "shoes that scorn the floor";
    case Item::Mirror_Shield: return "a wall that throws light back";
    case Item::Hylian_Shield: return "a knight's wall";
    case Item::Deku_Shield: return "a wall that fears fire";
    case Item::Goron_Tunic: return "a cool red coat";
    case Item::Zora_Tunic: return "a coat for the deep";
    case Item::Kokiri_Sword: return "a forest child's blade";
    case Item::Biggoron_Sword: return "a blade for two hands";
    case Item::Stone_of_Agony: return "a shiver that finds secrets";
    case Item::Ocarina: return "a voice of clay";
    case Item::Gerudo_Membership_Card: return "a thief's welcome";
    case Item::Rutos_Letter: return "a princess's plea";
    case Item::Zeldas_Letter: return "a royal favour";
    case Item::Magic_Bean: case Item::Magic_Bean_Pack: return "a ride that grows from the ground";
    case Item::Double_Defense: return "a stronger skin";
    case Item::Triforce_Piece: return "a shard of the gods";
    case Item::Gold_Skulltula_Token: return "a golden spider's remains";
    case Item::Piece_of_Heart: case Item::Piece_of_Heart_Treasure_Chest_Game: return "a quarter of love";
    case Item::Heart_Container: return "a whole heart";
    case Item::Ice_Trap: return "a cold surprise";
    case Item::Minuet_of_Forest: return "the tune of tall trees";
    case Item::Bolero_of_Fire: return "a tune of red heat";
    case Item::Serenade_of_Water: return "the tune of still water";
    case Item::Requiem_of_Spirit: return "the tune of sand and stone";
    case Item::Nocturne_of_Shadow: return "the tune of the buried";
    case Item::Prelude_of_Light: return "the tune of the temple's light";
    case Item::Zeldas_Lullaby: return "a royal child's bedtime";
    case Item::Eponas_Song: return "a mare's favourite";
    case Item::Sarias_Song: return "a Goron's favourite dance";
    case Item::Suns_Song: return "a turn of day and night";
    case Item::Song_of_Time: return "a tune older than the temple";
    case Item::Song_of_Storms: return "a tune that calls the rain";
    case Item::Claim_Check: return "a promise of great steel";
    default: break;
    }
    switch (Items[item].Kind) {
    case SmallKeyItem: case HideoutKeyItem: case GameKeyItem: return "a way past a lock";
    case BossKeyItem: case GanonKeyItem: return "a way to a master of evil";
    case MapItem: return "a picture of many rooms";
    case CompassItem: return "a needle that knows the way";
    case SilverItem: return "a piece of a silver set";
    default: break;
    }
    if (Items[item].Bottle) return "a vessel of glass";
    return Items[item].Junk >= 0 ? "something small" : Clear(item);
}

inline std::string Lands(unsigned area) {
    if (area == 1) return "Link's own pockets";
    if (area == 8) return "the land around Ganon's Castle";
    const std::string name = AreaNames[area];
    for (const char* bare : {"Hyrule", "Lon", "Kokiri", "Death", "Goron", "Zora", "Lake", "Kakariko", "Gerudo V", "Gerudo's", "Dodongo", "Jabu", "Ganon"})
        if (name.starts_with(bare)) return name;
    return "the " + name;
}
inline std::string VeiledLands(unsigned area) {
    constexpr const char* names[] = {
        "", "your own pockets", "the wide green plain", "the home of milk and horses", "the town of many doors", "the hall of the great sword",
        "the castle's meadow", "the king's house", "the ring of fire around evil", "the home of children without age", "the woods that keep the lost",
        "the glade where a friend plays", "the path of falling rocks", "the city of rock eaters", "the mountain's burning heart", "the stream of frogs",
        "the halls behind the waterfall", "the bath of a great fish", "the still water with the island", "the village at the mountain's foot",
        "the rest of the dead", "the gorge of the broken bridge", "the house of women thieves", "the cells of the carpenters", "the sea of sand",
        "the foot of a stone goddess", "an old tree's belly", "the cave of the fire breathers", "the belly of a guardian", "the dark below the well",
        "the cave of red ice", "the thieves' school", "the mansion among the trees", "the furnace in the mountain", "the halls below the lake",
        "the goddess in the sand", "the hall of hidden horrors", "the seat of evil"};
    static_assert(std::size(names) == std::size(AreaNames));
    return names[area];
}
// Where a way leads, by the region behind it
inline std::string Beyond(const World& world, unsigned region, std::span<const uint8_t> areas) {
    const auto& at = world.Rules->Regions[region];
    std::string name = Names[at.Name];
    if (const auto cut = name.find(" Boss Room"); cut != std::string::npos) return name.substr(0, cut) + "'s lair";
    if (at.Area) return Lands(at.Area);
    constexpr const char* prefixes[] = {"KF ", "LW ", "SFM ", "HF ", "LH ", "GV ", "GF ", "HC ", "OGC ", "Kak ", "GC ", "DMT ", "DMC ", "ZR ", "ZD ", "ZF ",
                                        "LLR ", "ToT ", "Market ", "Graveyard ", "Colossus "};
    for (const char* prefix : prefixes) {
        if (!name.starts_with(prefix)) continue;
        // Inside a building or a hole
        name = Proper(name.substr(std::strlen(prefix)));
        return (name.find("'s ") == std::string::npos ? "the " : "") + name + (areas[region] ? " in " + Lands(areas[region]) : "");
    }
    return areas[region] ? Lands(areas[region]) : Proper(name);
}

// ---- What is worth a hint by itself ----

enum Told : uint8_t { AlwaysTold, SongTold, OutsideTold, DungeonTold };
// The texts go on with the item's name.
struct Spot { const char* Place; Told Kind; const char* Clear; const char* Veiled; };
constexpr Spot Spots[] = {
    {"Deku Theater Skull Mask", AlwaysTold, "wearing the <gSkull Mask> on a stage in the Lost Woods earns", "a bony face on a forest stage earns"},
    {"Deku Theater Mask of Truth", AlwaysTold, "wearing the <gMask of Truth> on a stage in the Lost Woods earns", "an honest face on a forest stage earns"},
    {"Song from Ocarina of Time", AlwaysTold, "the <gOcarina of Time> teaches", "what a princess threw teaches"},
    {"HF Ocarina of Time Item", AlwaysTold, "the <gmoat of the Market> holds", "what a princess threw is"},
    {"Kak 30 Gold Skulltula Reward", AlwaysTold, "destroying <y30 Gold Skulltulas> earns", "a family's third thanks is"},
    {"Kak 40 Gold Skulltula Reward", AlwaysTold, "destroying <y40 Gold Skulltulas> earns", "a family's fourth thanks is"},
    {"Kak 50 Gold Skulltula Reward", AlwaysTold, "destroying <y50 Gold Skulltulas> earns", "a family's fifth thanks is"},
    {"ZR Frogs Ocarina Game", AlwaysTold, "the last game of the <gfrogs in Zora's River> earns", "a choir in the river pays with"},
    {"KF Links House Cow", AlwaysTold, "the cow in <gLink's house> gives", "a prize from the races gives"},
    {"Market 10 Big Poes", AlwaysTold, "the <gPoe collector> pays with", "a guard who loves ghosts pays with"},
    {"DMC Deku Scrub", AlwaysTold, "a lone <gscrub in Death Mountain Crater> sells", "a shrub in the heat sells"},
    {"Song from Royal Familys Tomb", SongTold, "the <gRoyal Family's Tomb> teaches", "a grave's poem teaches"},
    {"Sheik in Forest", SongTold, "Sheik in the <gforest> teaches", "a stranger among the trees teaches"},
    {"Sheik at Temple", SongTold, "Sheik at the <gTemple of Time> teaches", "a stranger by the pedestal teaches"},
    {"Sheik in Crater", SongTold, "Sheik in the <gcrater> teaches", "a stranger in the heat teaches"},
    {"Sheik in Ice Cavern", SongTold, "Sheik in the <gIce Cavern> teaches", "a stranger in the cold teaches"},
    {"Sheik in Kakariko", SongTold, "Sheik in <gKakariko> teaches", "a stranger in a burning village teaches"},
    {"Sheik at Colossus", SongTold, "Sheik at the <gDesert Colossus> teaches", "a stranger in the sand teaches"},
    {"Song from Saria", SongTold, "<gSaria> in the meadow teaches", "a green-haired friend teaches"},
    {"Song from Malon", SongTold, "<gMalon> at the ranch teaches", "a farm girl teaches"},
    {"Song from Windmill", SongTold, "the man in the <gwindmill> teaches", "an angry musician teaches"},
    {"Song from Impa", SongTold, "<gImpa> teaches", "a royal nurse teaches"},
    {"GC Darunias Joy", OutsideTold, "<gDarunia's dance> earns", "a happy Goron gives"},
    {"GF HBA 1000 Points", OutsideTold, "<y1000 points> on horseback earn", "a thief's good mark is worth"},
    {"GF HBA 1500 Points", OutsideTold, "<y1500 points> on horseback earn", "a thief's best mark is worth"},
    {"Wasteland Chest", OutsideTold, "two torches in the <gHaunted Wasteland> bring", "two fires in the sand bring"},
    {"GC Maze Left Chest", OutsideTold, "the left chest of <gGoron City's maze> holds", "behind the city's boulders lies"},
    {"GV Chest", OutsideTold, "the chest at the top of <gGerudo Valley> holds", "high above the gorge lies"},
    {"Graveyard Royal Familys Tomb Chest", OutsideTold, "the chest in the <gRoyal Family's Tomb> holds", "a flame in a royal grave uncovers"},
    {"GC Pot Freestanding PoH", OutsideTold, "<gGoron City's> spinning pot holds", "a spinning jar holds"},
    {"ZD King Zora Thawed", OutsideTold, "thawing <gKing Zora> earns", "a cold king's thanks is"},
    {"ZR Frogs in the Rain", OutsideTold, "the frogs of <gZora's River> in a storm give", "rain pleases a choir that gives"},
    {"HC Great Fairy Reward", OutsideTold, "the <gfairy of Hyrule Castle> gives", "a fairy by the king's house gives"},
    {"OGC Great Fairy Reward", OutsideTold, "the <gfairy outside Ganon's Castle> gives", "a fairy close to evil gives"},
    {"DMC Great Fairy Reward", OutsideTold, "the <gfairy of the crater> gives", "a fairy in the heat gives"},
    {"DMT Great Fairy Reward", OutsideTold, "the <gfairy of Death Mountain Trail> gives", "a fairy on the summit gives"},
    {"ZF Great Fairy Reward", OutsideTold, "the <gfairy of Zora's Fountain> gives", "a fairy behind a rock gives"},
    {"Colossus Great Fairy Reward", OutsideTold, "the <gfairy of the Desert Colossus> gives", "a fairy in the sand gives"},
    {"Market Treasure Chest Game Reward", OutsideTold, "winning the <gTreasure Chest Game> earns", "a gambler's luck is worth"},
    {"LH Underwater Item", OutsideTold, "the bottom of <gLake Hylia> holds", "on the lake's floor lies"},
    {"LH Sun", OutsideTold, "shooting the <gsun at Lake Hylia> brings", "the morning sun on the lake drops"},
    {"LH Adult Fishing", OutsideTold, "an adult's big fish at <gLake Hylia> earns", "a grown angler's pride is"},
    {"LH Child Fishing", OutsideTold, "a child's big fish at <gLake Hylia> earns", "a young angler's pride is"},
    {"GF Chest", OutsideTold, "the chest on the roof of <gGerudo's Fortress> holds", "on the thieves' roof lies"},
    {"DMT Biggoron", OutsideTold, "<gBiggoron> gives", "the largest smith gives"},
    {"Kak Man on Roof", OutsideTold, "the man on a <groof in Kakariko> gives", "a man who likes the view gives"},
    {"LLR Freestanding PoH", OutsideTold, "the silo of <gLon Lon Ranch> holds", "behind the ranch's crates lies"},
    {"Market Bombchu Bowling First Prize", OutsideTold, "the first prize of <gBombchu Bowling> is", "a rolling mouse wins"},
    {"Deku Tree Queen Gohma Heart", DungeonTold, "<gQueen Gohma> guards", "a giant eye guards"},
    {"Jabu Jabus Belly Boomerang Chest", DungeonTold, "the stingers inside <gJabu Jabu> guard", "jelly in a fish guards"},
    {"Forest Temple Floormaster Chest", DungeonTold, "a Floormaster in the <gForest Temple> guards", "a hand below the trees guards"},
    {"Forest Temple Bow Chest", DungeonTold, "an army of the dead in the <gForest Temple> guards", "bones in a mansion guard"},
    {"Fire Temple Scarecrow Chest", DungeonTold, "a scarecrow in the <gFire Temple> leads to", "a friend of straw leads to"},
    {"Fire Temple Megaton Hammer Chest", DungeonTold, "the highest room of the <gFire Temple> holds", "above the dragon's fire lies"},
    {"Fire Temple MQ Chest On Fire", DungeonTold, "a burning chest in the <gFire Temple> holds", "wrapped in flames lies"},
    {"Water Temple River Chest", DungeonTold, "beyond the river of the <gWater Temple> lies", "down a hidden river lies"},
    {"Water Temple Boss Key Chest", DungeonTold, "behind rolling boulders in the <gWater Temple> lies", "behind rolling stones lies"},
    {"Water Temple MQ Boss Key Chest", DungeonTold, "in the depths of the <gWater Temple> lies", "far below the lake lies"},
    {"Water Temple Longshot Chest", DungeonTold, "<gDark Link> guards", "a fight with yourself earns"},
    {"Spirit Temple Silver Gauntlets Chest", DungeonTold, "one hand of the <gDesert Colossus> holds", "in one hand a goddess holds"},
    {"Spirit Temple Mirror Shield Chest", DungeonTold, "the other hand of the <gDesert Colossus> holds", "in the other hand a goddess holds"},
    {"Shadow Temple Invisible Floormaster Chest", DungeonTold, "an unseen hand in the <gShadow Temple> guards", "a hand nobody sees guards"},
    {"Shadow Temple Boss Key Chest", DungeonTold, "behind closing walls in the <gShadow Temple> lies", "between two walls of wood lies"},
    {"Shadow Temple Freestanding Key", DungeonTold, "a burning skull in the <gShadow Temple> holds", "a skull with a flame holds"},
    {"Bottom of the Well Lens of Truth Chest", DungeonTold, "<gDead Hand> in the well guards", "many hands in the dark guard"},
    {"Ice Cavern Iron Boots Chest", DungeonTold, "the last chest of the <gIce Cavern> holds", "the end of the cold path holds"},
    {"Gerudo Training Ground Maze Path Final Chest", DungeonTold, "the final prize of the <gGerudo Training Ground> is", "the thieves' best pupil earns"},
    {"Gerudo Training Ground MQ Ice Arrows Chest", DungeonTold, "the final prize of the <gGerudo Training Ground> is", "the thieves' best pupil earns"},
    {"Ganons Castle Shadow Trial Golden Gauntlets Chest", DungeonTold, "deep in the Shadow Trial of <gGanon's Castle> lies", "evil's own darkness hides"},
};
// Who sells something once, what he says, and what for
struct Merchant { const char* Place; uint16_t Text, Price; const char *Says, *Yes, *No; };
constexpr Merchant Merchants[] = {
    {"GC Medigoron", 0x304f, 200, "This is too good for a small customer, but...", "Buy", "Don't buy"},
    {"Wasteland Bombchu Salesman", 0x6077, 200, "Welcome! I sell things strange and rare from all over the world.", "Buy", "Don't buy"},
    {"Kak Granny Buy Blue Potion", 0x500c, 100, "This is no common potion, young man.", "Buy", "Don't buy"},
    {"ZR Magic Bean Salesman", 0x405e, 10, "Chomp chomp chomp... I have something special today!", "Yes", "No"},
};
// For a stone which has nothing to tell
constexpr const char* Idle[] = {
    "They say that a Cucco never forgets a face.",
    "They say that Talon once slept through an earthquake.",
    "They say that stones like us have seen it all, and were told half of it.",
    "They say that Dodongos make poor bakers. They burn everything.",
    "They say that Mido practises his frown in a mirror.",
    "They say that the owl would gladly say all of it again.",
    "They say that a Redead only wants a hug.",
    "They say that Gorons count rocks to fall asleep, and wake up hungry.",
    "They say that Biggoron has never found gloves in his size.",
    "They say that King Zora once went for a run. It took a year.",
    "They say that the carpenters' bridge is nearly finished.",
    "They say that Bongo Bongo wanted to play the flute.",
    "They say that this stone has nothing to tell you. It is right.",
    "They say that breaking pots is how some people say hello.",
    "They say that a scarecrow danced until dawn and was late for work.",
    "They say that the Running Man is only running from a question.",
    "They say that fairies dream of a bottle with a window.",
    "They say that an Octorok's favourite stone is the one that comes back.",
    "They say that a Like Like has excellent taste in shields.",
    "They say that cows are good listeners, if you play the right song.",
};

} // namespace Oot3dA32Window::Randomizer::Hints
