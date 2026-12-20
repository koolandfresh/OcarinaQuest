// Shuffles the whole item pool by the world rules, as the reference does. First
// what the pool is made of, then where each item goes: a place for an item is only
// chosen among those which Link can reach with every item not placed yet. The
// result is kept with the game's record, so later changes here alter no old game.
#pragma once
#include "oot3d_vr_randomizer_world.h"

#include <string_view>
#include <vector>

namespace Oot3dA32Window::Randomizer::Logic {

// Where an item of a dungeon may go. In the order of the reference's choices.
enum class Range : uint8_t { Remove, StartWith, Vanilla, Own, Regional, Overworld, AnyDungeon, Anywhere, Bosses, Fortress };
enum class Songs : uint8_t { SongPlaces, Dungeons, Anywhere };
enum class Part : uint8_t { None, Dungeons, Overworld, All };
enum class PoolSize : uint8_t { Ludicrous, Plentiful, Balanced, Scarce, Minimal };
enum class Traps : uint8_t { Off, Normal, Extra, Mayhem, Onslaught, Count, Percent };
enum class GanonKey : uint8_t { Placed, Stones, Medallions, Rewards, Tokens, Hearts, Triforce, Scene };

// What is shuffled. These are the reference's defaults.
struct Shuffle {
    Range Maps = Range::Own, Compasses = Range::Own, Keys = Range::Own, BossKeys = Range::Own, GanonsKey = Range::Own,
          HideoutKeys = Range::Vanilla, GameKeys = Range::Vanilla, Rewards = Range::Bosses, Silver = Range::Vanilla;
    GanonKey Goal = GanonKey::Placed;
    Songs Song = Songs::SongPlaces;
    Part Tokens = Part::None;
    PoolSize Size = PoolSize::Balanced;
    Traps Trap = Traps::Normal;
    unsigned TrapAmount = 0;        // For a number or a share of one's own
    // Pots, crates, and rupees and hearts which lie about
    Part Pots = Part::None, Crates = Part::None, Loose = Part::None;
    bool EmptyPots = false, EmptyCrates = false, Hives = false, Wonders = false;
    uint32_t Pouches = 0;           // Puzzles whose silver rupees come as one, as bits of SilverItems
    bool Scrubs = false, Cows = false, Sword = false, Ocarinas = false, Card = false, Beans = false, Merchants = false,
         Frogs = false, HundredTokens = false, Loach = false, Notes = false, FortressHeart = false, AdultTrades = false, OneMajor = false,
         BlueFireArrows = false, SkipZelda = false;
    bool RauruForced = false;       // His place holds a reward, wherever the others go
    uint16_t ChildTrades = 0;       // Bits of ChildTrade
    uint16_t AdultTrade = 0x7ff;    // Bits of AdultTrade, which the first trade is chosen from
    uint8_t TriforcePieces = 0;
    // What each place in a shop asks for a special deal, or -1 for one of the shops'
    // own goods. Those are only mixed with Shops.
    bool Shops = false, Deals = false;
    std::array<int16_t, ShopPlaces> Prices = [] { std::array<int16_t, ShopPlaces> none{}; none.fill(-1); return none; }();
    uint8_t Guarantee = 0;          // Settings::Guarantee
    uint16_t Rings = 0;             // Temples whose keys come as one ring, as bits from the first dungeon
    bool RingsWithBossKey = false;
    // Dungeons which are already done, as bits from the first one, and the rewards whose
    // dungeons are, as bits of Settings::RewardItems
    uint16_t Empty = 0, EmptyRewards = 0;

    // Whether a temple's ring brings this boss key with it
    bool RingHolds(uint16_t bossKey) const {
        return RingsWithBossKey && Keys != Range::Vanilla && Items[bossKey].Home >= FirstDungeon &&
               ((Rings >> (Items[bossKey].Home - FirstDungeon)) & 1) && Items[bossKey].Kind == BossKeyItem;
    }
};
constexpr uint16_t AdultTrade[] = {
    Item::Pocket_Egg, Item::Pocket_Cucco, Item::Cojiro, Item::Odd_Mushroom, Item::Odd_Potion, Item::Poachers_Saw,
    Item::Broken_Sword, Item::Prescription, Item::Eyeball_Frog, Item::Eyedrops, Item::Claim_Check
};
// In the order of Settings::RewardItems
constexpr uint16_t RewardList[] = {
    Item::Kokiri_Emerald, Item::Goron_Ruby, Item::Zora_Sapphire, Item::Light_Medallion, Item::Forest_Medallion,
    Item::Fire_Medallion, Item::Water_Medallion, Item::Shadow_Medallion, Item::Spirit_Medallion
};
constexpr uint16_t ChildTrade[] = {
    Item::Weird_Egg, Item::Chicken, Item::Zeldas_Letter, Item::Keaton_Mask, Item::Skull_Mask, Item::Spooky_Mask,
    Item::Bunny_Hood, Item::Goron_Mask, Item::Zora_Mask, Item::Gerudo_Mask, Item::Mask_of_Truth
};

// The same numbers on every machine
struct Dice {
    uint64_t State;
    uint32_t Next() {
        uint64_t x = State += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        return uint32_t((x ^ (x >> 31)) >> 32);
    }
    unsigned Below(unsigned n) { return unsigned((uint64_t(Next()) * n) >> 32); }
    template<class T> void Mix(std::vector<T>& list) {
        for (unsigned i = unsigned(list.size()); i > 1; --i) std::swap(list[i - 1], list[Below(i)]);
    }
};

constexpr uint8_t AreaNamed(std::string_view name) {
    for (unsigned i = 1; i < std::size(AreaNames); ++i) if (name == AreaNames[i]) return uint8_t(i);
    return 0;
}
namespace Area {
constexpr uint8_t Root = AreaNamed("Link's Pocket"), Temple = AreaNamed("Temple of Time"),
                  Fortress = AreaNamed("Gerudo's Fortress"), Hideout = AreaNamed("Thieves' Hideout"),
                  Market = AreaNamed("Market"), Tower = AreaNamed("Ganon's Castle");
static_assert(Root && Temple && Fortress && Hideout && Market && Tower);
}
// The areas which a regional item is kept to
enum class Colour : uint8_t { White, Green, Red, Blue, LightBlue, Pink, Yellow };
constexpr Colour ColourOf(unsigned area) {
    constexpr std::string_view green[] = {"Kokiri Forest", "Deku Tree", "Lost Woods", "Sacred Forest Meadow", "Forest Temple"},
        red[] = {"Death Mountain Trail", "Dodongo's Cavern", "Goron City", "Death Mountain Crater", "Fire Temple"},
        blue[] = {"Zora's River", "Zora's Domain", "Zora's Fountain", "Jabu Jabu's Belly", "Ice Cavern", "Lake Hylia", "Water Temple"},
        pink[] = {"Kakariko Village", "Bottom of the Well", "Graveyard", "Shadow Temple"},
        yellow[] = {"Gerudo Valley", "Gerudo's Fortress", "Thieves' Hideout", "Gerudo Training Ground", "Haunted Wasteland",
                    "Desert Colossus", "Spirit Temple"};
    const std::string_view name = AreaNames[area];
    if (area <= Area::Root) return Colour::White;
    for (auto n : green) if (n == name) return Colour::Green;
    for (auto n : red) if (n == name) return Colour::Red;
    for (auto n : blue) if (n == name) return Colour::Blue;
    for (auto n : pink) if (n == name) return Colour::Pink;
    for (auto n : yellow) if (n == name) return Colour::Yellow;
    return Colour::LightBlue;
}

// Where each region lies, through this world's entrances. An exit which only
// leads one way counts after every other.
inline std::array<uint8_t, MaxRegions> Areas(const World& world, bool (*oneWay)(const World&, unsigned exit) = nullptr) {
    const auto& map = *world.Rules;
    std::array<uint8_t, MaxRegions> result{};
    std::vector<std::vector<uint16_t>> into(map.RegionCount);
    for (unsigned from = 0; from < map.RegionCount; ++from)
        for (unsigned i = map.Regions[from].Exit; i < map.Regions[from + 1].Exit; ++i) into[world.Leads[i]].push_back(uint16_t(i));
    std::vector<uint16_t> owner(map.ExitCount);
    for (unsigned from = 0; from < map.RegionCount; ++from)
        for (unsigned i = map.Regions[from].Exit; i < map.Regions[from + 1].Exit; ++i) owner[i] = uint16_t(from);
    for (unsigned start = 0; start < map.RegionCount; ++start) {
        std::vector<uint16_t> now{uint16_t(start)}, later;
        std::vector<bool> seen(map.RegionCount);
        while (!result[start] && (!now.empty() || !later.empty())) {
            if (now.empty()) std::swap(now, later);
            const unsigned region = now.front();
            now.erase(now.begin());
            // Ways which lead nowhere are kept at the root.
            if (seen[region] || (region == 0 && start != 0)) continue;
            seen[region] = true;
            const auto area = map.Regions[region].Area;
            if (area) {
                result[start] = area;
                break;
            }
            for (auto exit : into[region]) (oneWay && oneWay(world, exit) ? later : now).push_back(owner[exit]);
        }
    }
    return result;
}

// What the rules call the adult's first trade item
constexpr uint16_t FirstTrade(uint16_t item) {
    switch (item) {
    case Item::Odd_Potion: return Value::selected_adult_trade_item_odd_potion;
    case Item::Poachers_Saw: return Value::selected_adult_trade_item_poachers_saw;
    case Item::Broken_Sword: return Value::selected_adult_trade_item_broken_sword;
    case Item::Prescription: return Value::selected_adult_trade_item_prescription;
    case Item::Eyeball_Frog: return Value::selected_adult_trade_item_eyeball_frog;
    case Item::Eyedrops: return Value::selected_adult_trade_item_eyedrops;
    case Item::Claim_Check: return Value::selected_adult_trade_item_claim_check;
    default: return Value::selected_adult_trade_item_none;
    }
}

class Filler {
    const Shuffle& how;
    Dice dice;
    std::vector<uint16_t> pool, dungeon, owed, wares;
    std::vector<std::pair<uint16_t, int>> junk;
    // Pool places by state: not shuffled, open, given an item, or for a shop's own goods
    enum State : uint8_t { Fixed, Open, Filled, Shelf };
    std::array<State, MaxPlaces> state{};
    std::array<bool, MaxPlaces> minor{};
    std::array<uint8_t, MaxRegions> areas{};

    static constexpr bool Far(Range r) {
        return r == Range::Regional || r == Range::Overworld || r == Range::AnyDungeon || r == Range::Anywhere;
    }
    static bool Covers(Part part, bool inside) {
        return part == Part::All || part == (inside ? Part::Dungeons : Part::Overworld);
    }
    static unsigned SceneOf(const Place& place) { return (place.Check >> 8) & 0xff; }
public:
    // What gives way to an item which is owed
    static bool Junkish(uint16_t item) {
        return Items[item].Junk > 0 || item == Item::Recovery_Heart || item == Item::Bombs_20 || item == Item::Arrows_30 ||
               item == Item::Ice_Trap;
    }
private:
    // Every bottle which holds something, other than a letter. Sorted as the reference.
    static constexpr uint16_t Bottles[] = {
        Item::Bottle, Item::Bottle_with_Blue_Fire, Item::Bottle_with_Blue_Potion, Item::Bottle_with_Bugs,
        Item::Bottle_with_Fairy, Item::Bottle_with_Fish, Item::Bottle_with_Green_Potion, Item::Bottle_with_Milk,
        Item::Bottle_with_Poe, Item::Bottle_with_Red_Potion, Item::Bottle_with_Big_Poe
    };

    uint16_t Junk() {
        if (!owed.empty()) {
            const auto item = owed.back();
            owed.pop_back();
            return item;
        }
        int total = 0;
        for (const auto& [item, weight] : junk) total += weight;
        int roll = int(dice.Below(unsigned(total)));
        for (const auto& [item, weight] : junk) if ((roll -= weight) < 0) return item;
        return junk.back().first;
    }
    void AtMost(uint16_t item, unsigned most) {
        unsigned n = 0;
        for (auto& has : pool) if (has == item && n++ >= most) has = Junk();
    }
    static uint16_t RingOf(uint16_t key) {
        constexpr std::pair<uint16_t, uint16_t> rings[] = {
            {Item::Small_Key_Forest_Temple, Item::Small_Key_Ring_Forest_Temple},
            {Item::Small_Key_Fire_Temple, Item::Small_Key_Ring_Fire_Temple},
            {Item::Small_Key_Water_Temple, Item::Small_Key_Ring_Water_Temple},
            {Item::Small_Key_Spirit_Temple, Item::Small_Key_Ring_Spirit_Temple},
            {Item::Small_Key_Shadow_Temple, Item::Small_Key_Ring_Shadow_Temple},
            {Item::Small_Key_Bottom_of_the_Well, Item::Small_Key_Ring_Bottom_of_the_Well},
            {Item::Small_Key_Gerudo_Training_Ground, Item::Small_Key_Ring_Gerudo_Training_Ground},
            {Item::Small_Key_Ganons_Castle, Item::Small_Key_Ring_Ganons_Castle},
            {Item::Small_Key_Thieves_Hideout, Item::Small_Key_Ring_Thieves_Hideout},
            {Item::Small_Key_Treasure_Chest_Game, Item::Small_Key_Ring_Treasure_Chest_Game}
        };
        for (const auto& [one, all] : rings) if (one == key) return all;
        return key;
    }
    // Bits 0 to 11 are the dungeons, 12 the hideout and 13 the chest game.
    bool Ringed(uint16_t key) const {
        const auto home = Items[key].Home;
        const unsigned bit = home >= FirstDungeon ? home - FirstDungeon : home == Area::Hideout ? 12 : 13;
        return (how.Rings >> bit) & 1;
    }

public:
    World Game;
    // The places whose item was shuffled or changed
    std::vector<uint16_t> Placed;
    // The item which the last throw could not place, if that is why it failed
    uint16_t Stuck = Item::None;

    Filler(World world, const Shuffle& shuffle, uint64_t seed) : how(shuffle), dice{seed}, Game(std::move(world)) {}

    const std::vector<uint16_t>& Pool() const { return pool; }
    const std::vector<uint16_t>& DungeonPool() const { return dungeon; }
    const std::vector<uint16_t>& Wares() const { return wares; }
    bool IsOpen(unsigned place) const { return state[place] == Open; }
    bool IsShelf(unsigned place) const { return state[place] == Shelf; }

    // What is shuffled, what stays and what Link starts with. False if there is not
    // enough junk to make room for everything.
    bool Collect(const std::vector<bool>& excluded) {
        const auto& map = *Game.Rules;
        const bool mq = Game.Rules == &MqMap;
        Game.Settings[keys_in_place] = 0;
        Game.RingsWithBossKey = how.RingsWithBossKey;
        const bool keysanity = Far(how.Keys) || how.Keys == Range::Remove;
        if (!mq) Game.Start[Item::Small_Key_Fire_Temple] = keysanity ? 0 : 1;
        else Game.Start[Item::Small_Key_Spirit_Temple] = how.Keys == Range::Vanilla ? 3 : 0;
        if (how.Keys != Range::Vanilla) Game.Start[Item::Small_Key_Shadow_Temple] = 0;
        areas = Areas(Game);

        constexpr std::pair<uint16_t, int> weights[] = {
            {Item::Arrows_10, 2}, {Item::Arrows_5, 8}, {Item::Bombs_10, 2}, {Item::Bombs_5, 8}, {Item::Deku_Nuts_5, 5},
            {Item::Deku_Seeds_30, 5}, {Item::Deku_Stick_1, 5}, {Item::Rupees_20, 4}, {Item::Rupees_5, 10}, {Item::Rupees_50, 1}
        };
        junk.assign(std::begin(weights), std::end(weights));
        if (how.Trap == Traps::Extra) junk.push_back({Item::Ice_Trap, 10});
        if (how.Trap == Traps::Mayhem || how.Trap == Traps::Onslaught) junk.assign(1, {Item::Ice_Trap, 1});

        const bool openFountain = Game.Settings[zora_fountain] == Value::zora_fountain_open,
                   openFortress = Game.Settings[gerudo_fortress] == Value::gerudo_fortress_open,
                   fastFortress = Game.Settings[gerudo_fortress] == Value::gerudo_fortress_fast;
        unsigned letters = openFountain ? 0 : 1, potions = 1;
        uint16_t adult = 0;
        for (unsigned i = 0, n = 0; i < std::size(AdultTrade); ++i)
            if (how.AdultTrade & (1U << i) && dice.Below(++n) == 0) adult = AdultTrade[i];
        // What the rules ask about the pool itself
        Game.Settings[selected_adult_trade_item] = how.AdultTrades ? uint16_t(Value::selected_adult_trade_item_none) : FirstTrade(adult);
        Game.Settings[adult_trade_shuffle] = how.AdultTrades;
        if (how.AdultTrades) Game.Settings[disable_trade_revert] = 1;
        Game.Settings[Logic::keysanity] = keysanity;
        Game.Settings[shuffle_expensive_merchants] = how.Merchants;
        Game.Settings[blue_fire_arrows] = how.BlueFireArrows;
        Game.Settings[shuffle_individual_ocarina_notes] = how.Notes;
        for (auto note : NoteItems) Game.Start[note] = how.Notes ? 0 : 1;
        if (how.Size == PoolSize::Plentiful) {
            constexpr uint16_t more[] = {
                Item::Biggoron_Sword, Item::Boomerang, Item::Lens_of_Truth, Item::Megaton_Hammer, Item::Iron_Boots, Item::Goron_Tunic,
                Item::Zora_Tunic, Item::Hover_Boots, Item::Mirror_Shield, Item::Fire_Arrows, Item::Light_Arrows, Item::Dins_Fire,
                Item::Progressive_Hookshot, Item::Progressive_Strength_Upgrade, Item::Progressive_Scale, Item::Progressive_Wallet,
                Item::Magic_Meter, Item::Deku_Stick_Capacity, Item::Deku_Nut_Capacity, Item::Bow, Item::Slingshot, Item::Bomb_Bag,
                Item::Double_Defense
            };
            owed.assign(std::begin(more), std::end(more));
            for (unsigned i = 0; i < std::size(ChildTrade); ++i)
                if ((how.ChildTrades & (1U << i)) && !(i == 1 && (how.ChildTrades & 1)) && !(i < 3 && how.SkipZelda))
                    owed.push_back(ChildTrade[i]);
            if (how.AdultTrades) {
                for (unsigned i = 0; i < std::size(AdultTrade); ++i)
                    if ((how.AdultTrade & (1U << i)) && !(i == 1 && (how.AdultTrade & 1))) owed.push_back(AdultTrade[i]);
            } else if (adult) owed.push_back(adult);
            if (!openFountain) ++letters;
            if (how.Sword) owed.push_back(Item::Kokiri_Sword);
            if (how.Ocarinas) owed.push_back(Item::Ocarina);
            if (how.Beans && Game.Start[Item::Magic_Bean] < 10) owed.push_back(Item::Magic_Bean_Pack);
            const auto key = [&](uint16_t one) { owed.push_back(Ringed(one) ? RingOf(one) : one); };
            if (!openFortress && Far(how.HideoutKeys)) key(Item::Small_Key_Thieves_Hideout);
            if (Far(how.GameKeys)) key(Item::Small_Key_Treasure_Chest_Game);
            if (how.Card) owed.push_back(Item::Gerudo_Membership_Card);
            if (Far(how.Keys))
                for (auto one : {Item::Small_Key_Forest_Temple, Item::Small_Key_Fire_Temple, Item::Small_Key_Water_Temple,
                                 Item::Small_Key_Shadow_Temple, Item::Small_Key_Spirit_Temple, Item::Small_Key_Bottom_of_the_Well,
                                 Item::Small_Key_Gerudo_Training_Ground, Item::Small_Key_Ganons_Castle}) key(one);
            if (Far(how.BossKeys))
                for (auto one : {Item::Boss_Key_Forest_Temple, Item::Boss_Key_Fire_Temple, Item::Boss_Key_Water_Temple,
                                 Item::Boss_Key_Shadow_Temple, Item::Boss_Key_Spirit_Temple})
                    if (!how.RingHolds(one)) owed.push_back(one);
            if (how.Goal == GanonKey::Placed && Far(how.GanonsKey)) owed.push_back(Item::Boss_Key_Ganons_Castle);
            if (Far(how.Silver))
                for (unsigned i = 0; i < std::size(SilverItems); ++i)
                    if (SilversIn(map, i)) owed.push_back((how.Pouches >> i) & 1 ? SilverItems[i].Pouch : SilverItems[i].Rupee);
            if (Far(how.Rewards)) for (unsigned i = 1; i < Item::Count_; ++i) if (Items[i].Kind == RewardItem) owed.push_back(uint16_t(i));
            if (how.Song == Songs::Anywhere) for (unsigned i = 1; i < Item::Count_; ++i) if (Items[i].Kind == SongItem) owed.push_back(uint16_t(i));
        }
        for (unsigned n = how.Notes ? how.Size == PoolSize::Plentiful ? 2 : 1 : 0; n; --n) owed.insert(owed.end(), std::begin(NoteItems), std::end(NoteItems));
        for (unsigned i = 0; i < how.TriforcePieces; ++i) owed.push_back(Item::Triforce_Piece);
        // A third wallet, for the dearest special deals
        if (how.Deals) owed.push_back(Item::Progressive_Wallet);

        // The reward which is sure to be Rauru's. He has the place of it in the pool.
        uint16_t gone = Item::Light_Medallion;
        if (how.RauruForced && (how.Rewards == Range::AnyDungeon || how.Rewards == Range::Overworld || how.Rewards == Range::Anywhere))
            gone = RewardList[dice.Below(unsigned(std::size(RewardList)))];

        std::array<uint8_t, Item::Count_> done{};
        for (unsigned i = 0; i < map.PlaceCount; ++i) {
            const auto& place = map.Places[i];
            uint16_t item = place.Holds;
            const auto vanilla = item;
            if (place.Kind == PotPlace || place.Kind == BossPotPlace || place.Kind == CratePlace) {
                // An empty one which joins brings junk. A pot's Deku Shield never shows up in the game.
                const bool crate = place.Kind == CratePlace, none = !item || item == Item::Deku_Shield;
                if (!Covers(crate ? how.Crates : how.Pots, place.Kind == BossPotPlace || map.Regions[place.Region].Area >= FirstDungeon) ||
                    (none && !(crate ? how.EmptyCrates : how.EmptyPots))) continue;
                pool.push_back(none ? Junk() : item);
                state[i] = Open;
                continue;
            }
            if (place.Check <= 1 || !item) continue;
            const auto& info = Items[item];
            const bool inside = map.Regions[place.Region].Area >= FirstDungeon;
            bool move = false, aside = false;
            // One of a dungeon's own items, by how far it may go
            const auto kept = [&](Range range) {
                if (range == Range::Vanilla || move) return;
                if (range == Range::Remove || range == Range::StartWith) {
                    ++Game.Start[item];
                    item = Junk();
                    move = true;
                } else if (Far(range)) move = true;
                else aside = true;
            };
            if (place.Kind == TokenPlace)
                move = Covers(how.Tokens, inside);
            else if (place.Kind == RupeePlace) move = Covers(how.Loose, inside);
            else if (place.Kind == HivePlace) move = how.Hives;
            else if (place.Kind == WonderPlace) move = how.Wonders;
            else if (place.Kind == ShopPlace) {
                if (!how.Shops) continue;
                const auto slot = unsigned(ShopSlot(place.Check));
                wares.push_back(item);
                if (how.Prices[slot] >= 0) Game.Purse[slot] = PurseFor(unsigned(how.Prices[slot]));
                state[i] = how.Prices[slot] >= 0 ? Open : Shelf;
                continue;
            }
            // Bombchu Bowling goes on to sell its last two prizes.
            else if (SceneOf(place) == 0x4b && (item == Item::Bomb_1 || item == Item::Bombchus_10)) move = false;
            else if (place.Kind == ScrubPlace) {
                move = item == Item::Piece_of_Heart || item == Item::Deku_Stick_Capacity || item == Item::Deku_Nut_Capacity;
                if (!move && how.Scrubs) {
                    move = true;
                    item = ScrubItem(item);
                }
            } else if (item == Item::Kokiri_Sword) move = how.Sword;
            else if (item == Item::Ice_Arrows) {
                move = true;
                if (how.BlueFireArrows) item = Item::Blue_Fire_Arrows;
            } else if (item == Item::Ocarina) move = how.Ocarinas;
            else if (item == Item::Giants_Knife) move = how.Merchants;
            else if (item == Item::Bombchus || item == Item::Bombchus_5 || item == Item::Bombchus_10 || item == Item::Bombchus_20)
                move = how.Merchants || SceneOf(place) != 0x5e;
            else if (item == Item::Blue_Potion) {
                move = how.Merchants;
                if (move) item = Junk();
            } else if (item == Item::Milk) {
                move = how.Cows;
                if (move) item = Junk();
            } else if (item == Item::Gerudo_Membership_Card) {
                move = how.Card && !openFortress;
                if (openFortress) {
                    Game.Start[Item::Gerudo_Membership_Card] = how.Card ? 0 : 1;
                    if (how.Card) owed.push_back(item);
                    Game.Holds[i] = Item::None;
                    continue;
                }
            } else if (item == Item::Bottle || item == Item::Bottle_with_Milk || item == Item::Rutos_Letter) {
                move = true;
                if (letters) item = Item::Rutos_Letter, --letters;
                else if (how.Merchants && potions) item = Item::Bottle_with_Blue_Potion, --potions;
                else item = Bottles[dice.Below(std::size(Bottles))];
            } else if (item == Item::Buy_Magic_Bean) {
                move = how.Beans;
                if (move) item = Game.Start[Item::Magic_Bean] < 10 ? uint16_t(Item::Magic_Bean_Pack) : Junk();
            } else if (SceneOf(place) == 0x54 && item == Item::Rupees_50) move = how.Frogs;
            else if (SceneOf(place) == 0x50 && item == Item::Rupees_200) move = how.HundredTokens;
            else if (SceneOf(place) == 0x49 && item == Item::Rupees_50) move = how.Loach;
            else if (const auto trade = Find(AdultTrade, item); trade >= 0) {
                if (!how.AdultTrades) {
                    move = trade == 0 && adult;
                    if (move) item = adult;
                } else if (how.AdultTrade & (1U << trade)) move = true;
                else if (trade == 0 && (how.AdultTrade & 2)) item = Item::Pocket_Cucco, move = true;
            } else if (const auto child = Find(ChildTrade, item); child >= 0) {
                if (child == 0 && how.SkipZelda) {
                    ++Game.Start[item];
                    Game.Holds[i] = Item::None;
                    continue;
                }
                if (how.ChildTrades & (1U << child)) move = true;
                else if (child == 0 && (how.ChildTrades & 2)) item = Item::Chicken, move = true;
            } else if (item == Item::Piece_of_Heart_Out_of_Logic) {
                move = how.FortressHeart;
            } else if (item == Item::Small_Key_Thieves_Hideout) {
                move = how.HideoutKeys != Range::Vanilla;
                if (openFortress || (fastFortress && std::strcmp(Game.Name(i), "Hideout 1 Torch Jail Gerudo Key"))) {
                    Game.Holds[i] = Item::None;
                    continue;
                }
                if (move && Ringed(item)) item = done[vanilla] ? Junk() : RingOf(item);
            } else if (item != Item::Piece_of_Heart_Treasure_Chest_Game && SceneOf(place) == 0x10) {
                move = how.GameKeys != Range::Vanilla;
                if (item == Item::Small_Key_Treasure_Chest_Game) {
                    if (how.GameKeys == Range::Remove) ++Game.Start[item], item = Junk();
                    else if (move && Ringed(item))
                        item = std::strcmp(Game.Name(i), "Market Treasure Chest Game Salesman") ? Junk() : RingOf(item);
                }
            } else if (info.Kind == RewardItem) {
                if (item == gone) item = Item::Light_Medallion;
                if (how.RauruForced && vanilla == Item::Light_Medallion && how.Rewards != Range::Vanilla && how.Rewards != Range::Bosses) {
                    Game.Holds[i] = gone;
                    state[i] = Filled;          // Written down with the rest
                    continue;
                }
                if (Far(how.Rewards) || (how.Rewards == Range::Own && item == Item::Light_Medallion)) move = true;
                else if (how.Rewards == Range::Own) aside = true;
                else if (how.Rewards == Range::Vanilla) continue;
                else {
                    state[i] = Open;
                    continue;
                }
            } else if (item == Item::Boss_Key_Ganons_Castle) {
                if (how.Goal == GanonKey::Placed) kept(how.GanonsKey);
                else if (how.Goal == GanonKey::Scene) {
                    // The scene's own item takes this place.
                    state[i] = Open;
                    continue;
                } else item = Junk(), move = true;
            } else if (info.Kind == BossKeyItem) {
                if (how.RingHolds(item)) item = Junk(), move = true;
                else kept(how.BossKeys);
            } else if (info.Kind == SilverItem) {
                if (const int puzzle = PuzzleOf(item); how.Silver != Range::Vanilla && ((how.Pouches >> puzzle) & 1)) {
                    item = done[vanilla] ? Junk() : SilverItems[puzzle].Pouch;
                    move = done[vanilla] != 0;
                }
                kept(how.Silver);
            } else if (info.Kind == MapItem) kept(how.Maps);
            else if (info.Kind == CompassItem) kept(how.Compasses);
            else if (info.Kind == SmallKeyItem) {
                if (how.Keys != Range::Vanilla && Ringed(item)) {
                    item = done[vanilla] ? Junk() : RingOf(item);
                    move = done[vanilla] != 0;
                }
                kept(how.Keys);
            } else move = place.Kind == ChestPlace || place.Kind == GiftPlace || place.Kind == SongPlace ||
                          place.Kind == FreestandingPlace || place.Kind == ScenePlace || place.Kind == HeartPlace;
            done[vanilla] = uint8_t(std::min(done[vanilla] + 1, 255));
            if (!move && !aside) {
                Game.Holds[i] = item;
                continue;
            }
            (aside ? dungeon : pool).push_back(item);
            state[i] = Open;
        }
        if (how.Shops) Stock();
        if (how.Goal == GanonKey::Scene) Fix("ToT Light Arrows Cutscene", Item::Boss_Key_Ganons_Castle);
        else if (how.Goal != GanonKey::Placed) Fix("Gift from Sages", Item::Boss_Key_Ganons_Castle);
        if (how.Trap == Traps::Off || how.Trap >= Traps::Count) AtMost(Item::Ice_Trap, 0);
        if (how.Trap == Traps::Onslaught) {
            for (const auto& [item, weight] : weights) AtMost(item, 0);
            for (auto item : {Item::Recovery_Heart, Item::Bombs_20, Item::Arrows_30}) AtMost(item, 0);
        }
        if (how.Size == PoolSize::Scarce || how.Size == PoolSize::Minimal) {
            const bool least = how.Size == PoolSize::Minimal;
            const std::pair<uint16_t, unsigned> most[] = {
                {Item::Bombchus_5, 1}, {Item::Bombchus_10, least ? 0 : 2}, {Item::Bombchus_20, 0}, {Item::Magic_Meter, 1},
                {Item::Double_Defense, 0}, {Item::Deku_Stick_Capacity, least ? 0 : 1}, {Item::Deku_Nut_Capacity, least ? 0 : 1},
                {Item::Bow, least ? 1 : 2}, {Item::Slingshot, least ? 1 : 2}, {Item::Bomb_Bag, least ? 1 : 2}, {Item::Heart_Container, 0},
                {Item::Nayrus_Love, 1}, {Item::Piece_of_Heart, least ? 0 : 99}
            };
            for (const auto& [item, n] : most) AtMost(item, n);
        }
        if (how.Size == PoolSize::Plentiful || how.Size == PoolSize::Ludicrous) {
            unsigned pieces = 0, n = 0;
            for (auto item : pool) pieces += item == Item::Piece_of_Heart;
            for (auto& item : pool)
                if (item == Item::Piece_of_Heart && n < pieces / 4 * 4) item = n++ % 4 ? Junk() : uint16_t(Item::Heart_Container);
        }
        // What is owed still takes the place of junk.
        while (!owed.empty()) {
            std::vector<unsigned> spare;
            for (unsigned i = 0; i < pool.size(); ++i) if (Junkish(pool[i])) spare.push_back(i);
            if (spare.empty()) return false;
            pool[spare[dice.Below(unsigned(spare.size()))]] = owed.back();
            owed.pop_back();
        }
        // So does what Link starts with.
        for (unsigned item = 1; item < Item::Count_; ++item)
            for (unsigned n = Starts(uint16_t(item)); n; --n) {
                const auto at = std::find(pool.begin(), pool.end(), item);
                if (at == pool.end()) break;
                *at = Junk();
            }
        if (how.Size == PoolSize::Ludicrous) Overfill();
        if (how.Trap >= Traps::Count) {
            std::vector<unsigned> spare;
            for (unsigned i = 0; i < pool.size(); ++i) if (Junkish(pool[i])) spare.push_back(i);
            dice.Mix(spare);
            const auto most = unsigned(spare.size());
            spare.resize(std::min(most, how.Trap == Traps::Count ? how.TrapAmount : (most * how.TrapAmount + 50) / 100));
            for (auto i : spare) pool[i] = Item::Ice_Trap;
        }
        for (unsigned i = 0; i < map.PlaceCount; ++i) {
            if (state[i] == Shelf) Game.Holds[i] = Item::None;
            if (state[i] != Open) continue;
            Game.Holds[i] = Item::None;
            minor[i] = false;
            if (i < excluded.size() && excluded[i]) shut.push_back(uint16_t(i));
        }
        return true;
    }

    // Everything which is to be placed
    std::vector<uint16_t> Owed() const {
        auto all = pool;
        all.insert(all.end(), dungeon.begin(), dungeon.end());
        all.insert(all.end(), wares.begin(), wares.end());      // Sold somewhere, where Link can go
        // Place hands these to the bosses by itself.
        if (how.Rewards == Range::Bosses)
            for (unsigned i = 1; i < Item::Count_; ++i) if (Items[i].Kind == RewardItem) all.push_back(uint16_t(i));
        return all;
    }
    // The ways have changed since Collect.
    void Survey(bool (*oneWay)(const World&, unsigned exit)) { areas = Areas(Game, oneWay); }

    // Every item of the pool to a place. False if this throw of the dice fails.
    bool Place() {
        const auto& map = *Game.Rules;
        constexpr std::string_view dungeonSongs[] = {
            "Deku Tree Queen Gohma Heart", "Dodongos Cavern King Dodongo Heart", "Jabu Jabus Belly Barinade Heart",
            "Forest Temple Phantom Ganon Heart", "Fire Temple Volvagia Heart", "Water Temple Morpha Heart",
            "Spirit Temple Twinrova Heart", "Shadow Temple Bongo Bongo Heart", "Sheik in Ice Cavern", "Song from Impa",
            "Gerudo Training Ground MQ Ice Arrows Chest", "Gerudo Training Ground Maze Path Final Chest",
            "Bottom of the Well Lens of Truth Chest", "Bottom of the Well MQ Lens of Truth Chest"
        };
        std::vector<uint16_t> places, songPlaces, bossPlaces, songs, progress, priority, rest;
        for (unsigned i = 0; i < map.PlaceCount; ++i) {
            if (state[i] != Open) continue;
            const auto kind = map.Places[i].Kind;
            const bool song = how.Song == Songs::SongPlaces ? kind == SongPlace : how.Song == Songs::Dungeons &&
                std::find(std::begin(dungeonSongs), std::end(dungeonSongs), Game.Name(i)) != std::end(dungeonSongs);
            if (kind == RewardPlace && how.Rewards == Range::Bosses) bossPlaces.push_back(uint16_t(i));
            else (song ? songPlaces : places).push_back(uint16_t(i));
        }
        if (how.Rewards == Range::Bosses) {
            std::vector<uint16_t> rewards;
            for (unsigned i = 1; i < Item::Count_; ++i) if (Items[i].Kind == RewardItem) rewards.push_back(uint16_t(i));
            // Some settings need certain rewards on certain bosses: a Door of Time
            // which asks for the stones wants them all where a child can get them.
            bool good = false;
            for (unsigned tries = 400; tries && !good; --tries) {
                dice.Mix(rewards);
                for (unsigned i = 0; i < bossPlaces.size() && i < rewards.size(); ++i) Put(bossPlaces[i], rewards[i]);
                Search rich(Game);
                rich.Give(dungeon);
                rich.Give(pool);
                rich.Give(wares);
                good = Enough(rich);
            }
            if (!good) return false;
        }
        Precomplete();
        if (!Shelve()) return false;
        // What may only lie in one part of the world goes before the rest, as in the
        // reference, so that there is room for all of it.
        const auto bound = [&](uint16_t item) {
            const auto range = RangeOf(item);
            return range == Range::Regional || range == Range::Overworld || range == Range::AnyDungeon;
        };
        for (auto item : pool) if (bound(item)) dungeon.push_back(item);
        std::erase_if(pool, bound);
        dice.Mix(pool);
        for (auto item : pool) {
            const auto& info = Items[item];
            if (info.Kind == SongItem && how.Song != Songs::Anywhere) songs.push_back(item);
            else (info.Advances ? progress : info.Priority ? priority : rest).push_back(item);
        }
        Search found(Game);
        // The dungeons' own items first, boss keys before the rest
        if (!dungeon.empty()) {
            dice.Mix(dungeon);
            std::stable_sort(dungeon.begin(), dungeon.end(), [](uint16_t a, uint16_t b) { return Order(a) < Order(b); });
            Search rich = found;
            rich.Give(pool);
            if (!Restrict(rich, places, dungeon)) return false;
            found.Again();
        }
        // A dungeon which is done holds nothing else of worth.
        dice.Mix(rest);
        for (unsigned i = 0; i < places.size() && !rest.empty();) {
            if (!IsEmpty(areas[map.Places[places[i]].Region])) {
                ++i;
                continue;
            }
            Put(places[i], rest.back());
            rest.pop_back();
            places.erase(places.begin() + i);
        }
        if (!songs.empty()) {
            bool good = false;
            for (unsigned tries = 15; tries && !good; --tries) {
                auto spots = songPlaces;
                auto list = songs;
                dice.Mix(list);
                Search rich = found;
                rich.Give(progress);
                good = Restrict(rich, spots, list);
                if (good) songPlaces = spots;
                else for (auto spot : songPlaces) Clear(spot);
            }
            if (!good) return false;
            found.Again();
        }
        places.insert(places.end(), songPlaces.begin(), songPlaces.end());
        if (how.OneMajor && !OnePerDungeon(found, places, progress)) return false;
        if (!Restrict(found, places, progress)) return false;
        while (!priority.empty() && !places.empty()) {
            dice.Mix(places);
            const auto at = std::find_if(places.begin(), places.end(), [&](uint16_t p) { return Fits(p, priority.back()); });
            if (at == places.end()) return false;
            Put(*at, priority.back());
            places.erase(at);
            priority.pop_back();
        }
        dice.Mix(places);
        for (; !places.empty() && !rest.empty(); places.pop_back(), rest.pop_back()) Put(places.back(), rest.back());
        if (!places.empty() || !rest.empty()) return false;
        Placed.clear();
        for (unsigned i = 0; i < map.PlaceCount; ++i)
            if (state[i] == Filled || (map.Places[i].Check > 1 && Game.Holds[i] != map.Places[i].Holds)) Placed.push_back(uint16_t(i));
        return Finished();
    }

    bool IsMajor(uint16_t item) const { return Major(item); }

    // The whole game can be won and nothing shuffled is out of reach, by the chosen guarantee.
    bool Finished() const { return Enough(Search(Game)); }

    // The rewards in places which Link need not go to: the dungeons around them are done.
    std::vector<uint16_t> Free() const {
        std::vector<uint16_t> places;
        if (how.Rewards != Range::Vanilla && how.Rewards != Range::Bosses && how.Rewards != Range::Own) return places;
        for (unsigned i = 0; i < Game.Rules->PlaceCount; ++i)
            if (Game.Rules->Places[i].Check > 1 && Items[Game.Holds[i]].Kind == RewardItem && IsEmpty(areas[Game.Rules->Places[i].Region]))
                places.push_back(uint16_t(i));
        return places;
    }
    // Which dungeons are done, once the rewards are where they belong, and what that
    // gives Link from the start
    void Precomplete() {
        empty = how.Empty;
        if (how.EmptyRewards && (how.Rewards == Range::Vanilla || how.Rewards == Range::Bosses || how.Rewards == Range::Own))
            for (unsigned i = 0; i < std::size(RewardList); ++i) {
                if (!(how.EmptyRewards & (1U << i))) continue;
                if (how.Rewards == Range::Own) Empties(Items[RewardList[i]].Home);
                else for (unsigned p = 0; p < Game.Rules->PlaceCount; ++p)
                    if (Game.Rules->Places[p].Check > 1 && Game.Holds[p] == RewardList[i]) Empties(areas[Game.Rules->Places[p].Region]);
            }
        if (!empty) return;
        if (how.Rewards == Range::Own) {
            for (auto item : RewardList) if (IsEmpty(Items[item].Home)) ++Game.Start[item];
        } else for (auto place : Free()) ++Game.Start[Game.Holds[place]];
        // Its own keys stay inside, however far the others go.
        if (Game.Rules == &NormalMap && how.Keys != Range::Remove && IsEmpty(AreaNamed("Fire Temple"))) Game.Start[Item::Small_Key_Fire_Temple] = 1;
        const auto home = [&](uint16_t item) { return Kept(item) && IsEmpty(Items[item].Home); };
        for (auto item : pool) if (home(item)) dungeon.push_back(item);
        std::erase_if(pool, home);
    }
    uint16_t Done() const { return empty; }

private:
    uint16_t empty = 0;
    std::vector<uint16_t> shut;     // Excluded places, for junk alone

    static constexpr uint16_t Finishable = [] {
        uint16_t bits = 0;
        for (auto name : {"Deku Tree", "Dodongo's Cavern", "Jabu Jabu's Belly", "Forest Temple", "Fire Temple", "Water Temple",
                          "Shadow Temple", "Spirit Temple"}) bits |= uint16_t(1U << (AreaNamed(name) - FirstDungeon));
        return bits;
    }();
    void Empties(unsigned area) { if (area >= FirstDungeon) empty |= uint16_t(1U << (area - FirstDungeon)) & Finishable; }
    bool IsEmpty(unsigned area) const { return area >= FirstDungeon && ((empty >> (area - FirstDungeon)) & 1); }
    static constexpr bool Kept(uint16_t item) {
        const auto kind = Items[item].Kind;
        return kind == MapItem || kind == CompassItem || kind == SmallKeyItem || kind == BossKeyItem || kind == SilverItem;
    }

    bool Enough(const Search& end) const {
        if (!end.Won()) return false;
        if (how.Guarantee) return true;
        for (unsigned i = 0; i < Game.Rules->PlaceCount; ++i) if (state[i] != Fixed && !end.Has(i)) return false;
        return true;
    }

    template<std::size_t N>
    static int Find(const uint16_t (&list)[N], uint16_t item) {
        for (unsigned i = 0; i < N; ++i) if (list[i] == item) return int(i);
        return -1;
    }
    // What the shops have: some of each thing Link may need, others at random, and junk
    // in the pool for every special deal
    void Stock() {
        constexpr std::pair<uint16_t, unsigned> least[] = {
            {Item::Buy_Deku_Shield, 1}, {Item::Buy_Hylian_Shield, 1}, {Item::Buy_Goron_Tunic, 1}, {Item::Buy_Zora_Tunic, 1},
            {Item::Buy_Deku_Nut_5, 2}, {Item::Buy_Deku_Nut_10, 1}, {Item::Buy_Deku_Stick_1, 2}, {Item::Buy_Deku_Seeds_30, 1},
            {Item::Buy_Arrows_10, 2}, {Item::Buy_Arrows_30, 1}, {Item::Buy_Arrows_50, 1}, {Item::Buy_Bombchu_5, 1},
            {Item::Buy_Bombchu_10, 2}, {Item::Buy_Bombchu_20, 1}, {Item::Buy_Bombs_5_for_25_Rupees, 1},
            {Item::Buy_Bombs_5_for_35_Rupees, 1}, {Item::Buy_Bombs_10, 1}, {Item::Buy_Bombs_20, 1}, {Item::Buy_Green_Potion, 1},
            {Item::Buy_Red_Potion_for_30_Rupees, 1}, {Item::Buy_Blue_Fire, 1}, {Item::Buy_Fairys_Spirit, 1},
            {Item::Buy_Bottle_Bug, 1}, {Item::Buy_Fish, 1}
        };
        std::vector<uint16_t> some;
        for (const auto& [item, n] : least)
            for (unsigned i = 0; i < n; ++i) {
                some.push_back(item);
                if (const auto at = std::find(wares.begin(), wares.end(), item); at != wares.end()) wares.erase(at);
            }
        unsigned shelves = 0, deals = 0;
        for (unsigned i = 0; i < Game.Rules->PlaceCount; ++i) shelves += state[i] == Shelf;
        for (auto price : how.Prices) deals += price >= 0;
        dice.Mix(wares);
        while (some.size() < shelves) some.push_back(wares.back()), wares.pop_back();
        wares = some;
        for (unsigned i = 0; i < deals; ++i) pool.push_back(Junk());
        if (!how.Deals) return;
        constexpr std::pair<uint16_t, unsigned> rupees[] = {{Item::Rupees_20, 5}, {Item::Rupees_50, 3}, {Item::Rupees_200, 2}};
        for (const auto& [item, n] : rupees)
            for (unsigned i = 0; i < n; ++i)
                if (const auto at = std::find(pool.begin(), pool.end(), uint16_t(Item::Rupees_5)); at != pool.end()) *at = item;
                else owed.push_back(item);
    }
    // The shops' own goods come first: every shop is open to a Link who has the rest.
    // Assumes all else in hand, and puts each ware where Link could still go to buy it.
    bool Shelve() {
        if (wares.empty()) return true;
        std::vector<uint16_t> all;
        for (unsigned i = 0; i < Game.Rules->PlaceCount; ++i) if (state[i] == Shelf) all.push_back(uint16_t(i));
        for (unsigned tries = 15; tries; --tries) {
            auto shelves = all, left = wares;
            dice.Mix(left);
            // Tunics are for an adult, and not every shop is. They come off the end first.
            std::stable_partition(left.begin(), left.end(), [](uint16_t item) {
                return item != Item::Buy_Goron_Tunic && item != Item::Buy_Zora_Tunic;
            });
            Search now(Game);
            bool good = true;
            while (good && !left.empty()) {
                const auto item = left.back();
                left.pop_back();
                Search rich = now;
                rich.Give(dungeon);
                rich.Give(pool);
                rich.Give(left);
                dice.Mix(shelves);
                auto at = std::find_if(shelves.begin(), shelves.end(), [&](uint16_t p) { return rich.Sells(p, item); });
                if (at == shelves.end()) {
                    if (!how.Guarantee) good = false;
                    at = shelves.begin();
                }
                Put(*at, item);
                if (now.Sells(*at, item)) now.Gain(item);
                shelves.erase(at);
            }
            if (good) return true;
            for (auto spot : all) Game.Holds[spot] = Item::None, state[spot] = Shelf;
        }
        return false;
    }
    uint16_t ScrubItem(uint16_t sold) {
        switch (sold) {
        case Item::Buy_Deku_Shield: return Item::Deku_Shield;
        case Item::Buy_Deku_Nut_5: return Item::Deku_Nuts_5;
        case Item::Buy_Deku_Stick_1: return Item::Deku_Stick_1;
        case Item::Buy_Bombs_5_for_35_Rupees: return Item::Bombs_5;
        case Item::Buy_Red_Potion_for_30_Rupees: return Item::Recovery_Heart;
        case Item::Buy_Green_Potion: return Item::Rupees_5;
        case Item::Buy_Arrows_30: case Item::Buy_Deku_Seeds_30:
            return dice.Below(4) ? Item::Arrows_30 : Item::Deku_Seeds_30;
        default: return Junk();
        }
    }
    void Fix(const char* name, uint16_t item) {
        for (unsigned i = 0; i < Game.Rules->PlaceCount; ++i)
            if (!std::strcmp(Game.Name(i), name)) {
                state[i] = Fixed;
                Game.Holds[i] = item;
            }
    }
    // How many of an item's copies Link has from the start, counting only real starting items
    unsigned Starts(uint16_t item) const {
        const auto kind = Items[item].Kind;
        if (kind != PlainItem && kind != SongItem) return 0;
        unsigned n = Game.Start[item];
        if (item == Item::Piece_of_Heart) n = n / 4;        // A heart from the start replaces no piece
        return Items[item].Advances && item != Item::Gerudo_Membership_Card ? n : 0;
    }
    // The other items again and again in place of junk
    void Overfill() {
        constexpr uint16_t base[] = {
            Item::Light_Arrows, Item::Megaton_Hammer, Item::Progressive_Hookshot, Item::Progressive_Strength_Upgrade, Item::Dins_Fire,
            Item::Hover_Boots, Item::Mirror_Shield, Item::Boomerang, Item::Iron_Boots, Item::Fire_Arrows, Item::Progressive_Scale,
            Item::Progressive_Wallet, Item::Magic_Meter, Item::Bow, Item::Slingshot, Item::Bomb_Bag, Item::Bombchus_10,
            Item::Lens_of_Truth, Item::Goron_Tunic, Item::Zora_Tunic, Item::Biggoron_Sword, Item::Double_Defense, Item::Farores_Wind,
            Item::Nayrus_Love, Item::Stone_of_Agony, Item::Deku_Stick_Capacity, Item::Deku_Nut_Capacity
        };
        std::vector<uint16_t> more;
        for (unsigned item = 1; item < Item::Count_; ++item) {
            const auto kind = Items[item].Kind;
            if (item == Item::Light_Medallion && how.Rewards == Range::Own) continue;   // It has room for one.
            if (item == Item::Silver_Rupee_Dodongos_Cavern_Staircase) continue;         // Nor does the reference repeat it.
            const bool extra = kind == SmallKeyItem || kind == HideoutKeyItem || kind == GameKeyItem || kind == BossKeyItem ||
                kind == GanonKeyItem || kind == SilverItem || (kind == SongItem && how.Song == Songs::Anywhere) ||
                (kind == RewardItem && how.Rewards != Range::Vanilla && how.Rewards != Range::Bosses) || item == Item::Ocarina || item == Item::Kokiri_Sword ||
                item == Item::Gerudo_Membership_Card || item == Item::Magic_Bean_Pack || item == Item::Ice_Arrows ||
                item == Item::Blue_Fire_Arrows || Find(NoteItems, uint16_t(item)) >= 0 ||
                (Find(AdultTrade, uint16_t(item)) >= 0 && item != Item::Claim_Check) ||
                (Find(ChildTrade, uint16_t(item)) >= 0 && item != Item::Goron_Mask && item != Item::Zora_Mask && item != Item::Gerudo_Mask);
            if (extra && std::find(pool.begin(), pool.end(), item) != pool.end()) more.push_back(uint16_t(item));
        }
        more.insert(more.end(), std::begin(base), std::end(base));
        const auto held = [](uint16_t item) {
            return item == Item::Triforce_Piece || item == Item::Gold_Skulltula_Token || item == Item::Rutos_Letter ||
                   item == Item::Heart_Container || item == Item::Piece_of_Heart || item == Item::Piece_of_Heart_Treasure_Chest_Game ||
                   Find(Bottles, item) >= 0 || Items[item].Kind == ShopItem || Items[item].Kind == SongItem ||
                   Find(AdultTrade, item) >= 0 || Find(ChildTrade, item) >= 0;
        };
        std::vector<uint16_t*> spare;
        for (auto& item : pool)
            if (!held(item) && std::find(more.begin(), more.end(), item) == more.end()) spare.push_back(&item);
        const unsigned copies = unsigned((spare.size() + more.size() - 1) / more.size());
        for (unsigned i = 0; i < spare.size(); ++i) *spare[i] = more[i / copies];
        // A second letter, and the other bottles drawn again
        unsigned letters = unsigned(std::count(pool.begin(), pool.end(), uint16_t(Item::Rutos_Letter))) ? std::min(2U, copies) : 0;
        for (auto& item : pool)
            if (item == Item::Rutos_Letter || Find(Bottles, item) >= 0) {
                item = letters ? uint16_t(Item::Rutos_Letter) : Bottles[dice.Below(std::size(Bottles))];
                letters -= letters != 0;
            }
    }

    static int Order(uint16_t item) {
        const auto kind = Items[item].Kind;
        return kind == BossKeyItem || kind == GanonKeyItem ? 3 : kind == SmallKeyItem ? 2 : 1;
    }
    Range RangeOf(uint16_t item) const {
        switch (Items[item].Kind) {
        case MapItem: return how.Maps;
        case CompassItem: return how.Compasses;
        case SmallKeyItem: return how.Keys;
        case HideoutKeyItem: return how.HideoutKeys;
        case GameKeyItem: return how.GameKeys;
        case BossKeyItem: return how.BossKeys;
        case GanonKeyItem: return how.GanonsKey;
        case SilverItem: return how.Silver;
        case RewardItem: return how.Rewards;
        default: return Range::Anywhere;
        }
    }
    bool Major(uint16_t item) const {
        const auto& info = Items[item];
        if (info.Kind == EventItem || info.Kind == ShopItem || !info.Advances || info.Kind == MapItem || info.Kind == CompassItem) return false;
        const bool hearts = Game.Settings[bridge] == Value::bridge_hearts || how.Goal == GanonKey::Hearts;
        if (info.Kind == TokenItem) return Game.Settings[bridge] == Value::bridge_tokens || how.Goal == GanonKey::Tokens;
        if (item == Item::Bombchus || item == Item::Bombchus_5 || item == Item::Bombchus_10 || item == Item::Bombchus_20)
            return Game.Settings[free_bombchu_drops] != 0;
        if (item == Item::Heart_Container || item == Item::Piece_of_Heart || item == Item::Piece_of_Heart_Treasure_Chest_Game) return hearts;
        const auto range = RangeOf(item);
        return range != Range::Own && range != Range::Vanilla && range != Range::Bosses;
    }
    // Whether an item may lie there, reachable or not
    bool Fits(unsigned place, uint16_t item) const {
        const auto kind = Game.Rules->Places[place].Kind;
        const auto& info = Items[item];
        const unsigned area = areas[Game.Rules->Places[place].Region];
        if (how.Song == Songs::SongPlaces && (kind == SongPlace) != (info.Kind == SongItem) &&
            (info.Kind == SongItem || !SongsShort())) return false;
        // A dungeon which is done keeps its own things, and only those.
        if (empty && (Kept(item) || info.Kind == GanonKeyItem)) {
            if (IsEmpty(area)) return area == info.Home;
            if (IsEmpty(info.Home)) return false;
        }
        switch (RangeOf(item)) {
        case Range::Own:
            return item == Item::Light_Medallion ? area == Area::Root || area == Area::Temple : area == info.Home;
        case Range::Fortress: return area == Area::Fortress || area == Area::Hideout;
        case Range::Regional: return ColourOf(area) == ColourOf(info.Home);
        case Range::Overworld: return area < FirstDungeon;
        case Range::AnyDungeon: return area >= FirstDungeon;
        default: return true;
        }
    }
    // A song from the start leaves its place to something else.
    bool SongsShort() const {
        for (unsigned i = 1; i < Item::Count_; ++i) if (Items[i].Kind == SongItem && Game.Start[i]) return true;
        return false;
    }
    void Put(unsigned place, uint16_t item) {
        Game.Holds[place] = item;
        state[place] = Filled;
    }
    void Clear(unsigned place) {
        Game.Holds[place] = Item::None;
        Game.Spare[place] = false;
        state[place] = Open;
    }

    // Assumes every item of the list and takes them back one by one. Each goes to a
    // place which the others still open. A count places only so many of them.
    bool Restrict(const Search& base, std::vector<uint16_t>& places, std::vector<uint16_t>& items, int count = -1) {
        std::vector<uint16_t> left;
        Search now = base;
        std::stable_sort(items.begin(), items.end(), [](uint16_t a, uint16_t b) { return Items[a].Priority > Items[b].Priority; });
        while (!items.empty() && !places.empty() && count) {
            const auto item = items.back();
            items.pop_back();
            std::vector<uint16_t> spots;
            const bool major = Major(item);
            for (auto p : places) if (!(major && minor[p]) && (!Items[item].Priority || Fits(p, item))) spots.push_back(p);
            dice.Mix(spots);
            // Eighty silver rupees out of their dungeons would fill every place where Link
            // begins, and leave nothing there to go on with. They take the others first.
            if (Items[item].Kind == SilverItem && how.Silver == Range::Overworld)
                std::stable_partition(spots.begin(), spots.end(), [&](uint16_t p) { return !now.Has(p); });
            Search rich = now;
            for (auto other : left) rich.Gain(other);
            rich.Give(items);
            const bool ask = !how.Guarantee || !rich.Won();
            unsigned spot = MaxPlaces;
            for (auto p : spots) {
                if (!Fits(p, item) || (ask && !rich.Has(p))) continue;
                // An excluded place only holds what nothing needs.
                if (Items[item].Advances && std::find(shut.begin(), shut.end(), p) != shut.end()) {
                    if (!Enough(rich)) continue;
                    Game.Spare[p] = true;
                }
                spot = p;
                break;
            }
            if (spot == MaxPlaces) {
                if (count < 0) {
                    Stuck = item;
                    return false;
                }
                left.push_back(item);
                continue;
            }
            Put(spot, item);
            if (now.Has(spot) && !Game.Spare[spot]) now.Gain(item);
            places.erase(std::find(places.begin(), places.end(), uint16_t(spot)));
            --count;
        }
        if (count > 0 || (count < 0 && !items.empty())) return false;
        items.insert(items.end(), left.begin(), left.end());
        return true;
    }

    // One item which matters in each dungeon, and two for the Spirit Temple
    bool OnePerDungeon(Search& found, std::vector<uint16_t>& places, std::vector<uint16_t>& progress) {
        std::vector<uint16_t> major, other;
        std::vector<uint8_t> dungeons;
        for (unsigned d = FirstDungeon; d < std::size(AreaNames); ++d) if (!IsEmpty(d)) dungeons.push_back(uint8_t(d));
        if (!IsEmpty(Items[Item::Spirit_Medallion].Home)) dungeons.push_back(Items[Item::Spirit_Medallion].Home);
        dice.Mix(dungeons);
        dice.Mix(progress);
        for (auto item : progress) (Major(item) ? major : other).push_back(item);
        Search rich = found;
        rich.Give(other);
        std::vector<uint16_t> inside;
        for (auto d : dungeons) {
            std::vector<uint16_t> here;
            for (auto p : places) if (areas[Game.Rules->Places[p].Region] == d) here.push_back(p);
            inside.insert(inside.end(), here.begin(), here.end());
            const auto before = here;
            if (!Restrict(rich, here, major, 1)) return false;
            for (auto p : before) if (state[p] == Filled) places.erase(std::find(places.begin(), places.end(), p));
        }
        for (auto p : inside) minor[p] = true;
        progress = other;
        progress.insert(progress.end(), major.begin(), major.end());
        dice.Mix(progress);
        found.Again();
        return true;
    }
};

} // namespace Oot3dA32Window::Randomizer::Logic
