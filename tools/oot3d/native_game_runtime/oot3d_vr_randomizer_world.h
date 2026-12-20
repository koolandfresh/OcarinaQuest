// Where Link can go and what he can collect, from the rules in
// oot3d_vr_randomizer_logic.h. Follows the reference's search: each age has its
// own reach, and each place also knows whether he can be there by day and by
// night. Items are only ever added, so the order of the steps does not matter.
#pragma once
#include "oot3d_vr_randomizer_logic.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <iterator>
#include <utility>
#include <vector>

namespace Oot3dA32Window::Randomizer::Logic {

enum AgeIndex : unsigned { AsChild, AsAdult };
// Night here is the hour when Dampe is about. The reference asks for nothing finer.
enum Reach : uint8_t { Anytime = 1, InDay = 2, InNight = 4 };

// One game: its options, what each place holds, where each exit leads and what
// Link starts with. A new world is the unmodified game.
// One item for all small keys of a place. Five temples' rings can bring the boss key too.
struct RingInfo { uint16_t Ring, Key, BossKey; };
constexpr RingInfo RingItems[] = {
    {Item::Small_Key_Ring_Forest_Temple, Item::Small_Key_Forest_Temple, Item::Boss_Key_Forest_Temple},
    {Item::Small_Key_Ring_Fire_Temple, Item::Small_Key_Fire_Temple, Item::Boss_Key_Fire_Temple},
    {Item::Small_Key_Ring_Water_Temple, Item::Small_Key_Water_Temple, Item::Boss_Key_Water_Temple},
    {Item::Small_Key_Ring_Spirit_Temple, Item::Small_Key_Spirit_Temple, Item::Boss_Key_Spirit_Temple},
    {Item::Small_Key_Ring_Shadow_Temple, Item::Small_Key_Shadow_Temple, Item::Boss_Key_Shadow_Temple},
    {Item::Small_Key_Ring_Bottom_of_the_Well, Item::Small_Key_Bottom_of_the_Well, 0},
    {Item::Small_Key_Ring_Gerudo_Training_Ground, Item::Small_Key_Gerudo_Training_Ground, 0},
    {Item::Small_Key_Ring_Thieves_Hideout, Item::Small_Key_Thieves_Hideout, 0},
    {Item::Small_Key_Ring_Ganons_Castle, Item::Small_Key_Ganons_Castle, 0},
    {Item::Small_Key_Ring_Treasure_Chest_Game, Item::Small_Key_Treasure_Chest_Game, 0}
};

// The puzzles with silver rupees in the order of Settings::SilverPuzzles. A pouch holds
// all of one puzzle's.
struct SilverInfo { uint16_t Rupee, Pouch; };
constexpr SilverInfo SilverItems[] = {
#define SILVER(name) {Item::Silver_Rupee_##name, Item::Silver_Rupee_Pouch_##name}
    SILVER(Dodongos_Cavern_Staircase), SILVER(Ice_Cavern_Spinning_Scythe), SILVER(Ice_Cavern_Push_Block),
    SILVER(Bottom_of_the_Well_Basement), SILVER(Shadow_Temple_Scythe_Shortcut), SILVER(Shadow_Temple_Invisible_Blades),
    SILVER(Shadow_Temple_Huge_Pit), SILVER(Shadow_Temple_Invisible_Spikes), SILVER(Gerudo_Training_Ground_Slopes),
    SILVER(Gerudo_Training_Ground_Lava), SILVER(Gerudo_Training_Ground_Water), SILVER(Spirit_Temple_Child_Early_Torches),
    SILVER(Spirit_Temple_Adult_Boulders), SILVER(Spirit_Temple_Lobby_and_Lower_Adult), SILVER(Spirit_Temple_Sun_Block),
    SILVER(Spirit_Temple_Adult_Climb), SILVER(Ganons_Castle_Spirit_Trial), SILVER(Ganons_Castle_Light_Trial),
    SILVER(Ganons_Castle_Fire_Trial), SILVER(Ganons_Castle_Shadow_Trial), SILVER(Ganons_Castle_Water_Trial),
    SILVER(Ganons_Castle_Forest_Trial)
#undef SILVER
};
// Which puzzle an item belongs to, or -1
constexpr int PuzzleOf(uint16_t item) {
    for (unsigned i = 0; i < std::size(SilverItems); ++i)
        if (SilverItems[i].Rupee == item || SilverItems[i].Pouch == item) return int(i);
    return -1;
}
// How many silver rupees a puzzle has in a layout, and none if it is not there
constexpr unsigned SilversIn(const Map& map, unsigned puzzle) {
    unsigned n = 0;
    for (unsigned i = 0; i < map.PlaceCount; ++i) n += map.Places[i].Holds == SilverItems[puzzle].Rupee;
    return n;
}

// The shops, by the scene and the first flag of their eight places
struct Shop { uint8_t Scene, Flag; };
constexpr Shop Shops[] = {{45, 48}, {48, 48}, {50, 48}, {49, 48}, {44, 48}, {44, 56}, {47, 48}, {46, 48}};
constexpr unsigned ShopPlaces = 8 * unsigned(std::size(Shops));
// A shop's place by the number of its check, from 0, or -1
constexpr int ShopSlot(uint32_t check) {
    unsigned scene = (check >> 8) & 0xff, flag = check & 0xff;
    if (scene == 44 && flag > 60) --flag;       // The reference leaves out one number.
    for (unsigned i = 0; i < std::size(Shops); ++i)
        if (Shops[i].Scene == scene && flag >= Shops[i].Flag && flag < Shops[i].Flag + 8U) return int(i * 8 + flag - Shops[i].Flag);
    return -1;
}
constexpr uint8_t ShopFlag(unsigned slot) {
    const auto& shop = Shops[slot / 8];
    const unsigned flag = shop.Flag + slot % 8;
    return uint8_t(flag + (shop.Scene == 44 && flag >= 60));
}
constexpr const Ware* WareOf(uint16_t item) {
    for (const auto& ware : Wares) if (ware.Item == item) return &ware;
    return nullptr;
}
// The Ocarina's notes, in the order of the bits which tell whether Link has them
constexpr uint16_t NoteItems[] = {Item::Ocarina_A_Button, Item::Ocarina_C_up_Button, Item::Ocarina_C_down_Button,
                                  Item::Ocarina_C_left_Button, Item::Ocarina_C_right_Button};
// How many wallets a price takes
constexpr uint8_t PurseFor(unsigned price) { return price > 500 ? 3 : price > 200 ? 2 : price > 99 ? 1 : 0; }

struct World {
    const Map* Rules;
    std::array<uint16_t, SettingCount> Settings{};
    std::array<uint16_t, MaxPlaces> Holds{};
    std::array<uint16_t, MaxExits> Leads{};
    std::array<uint16_t, Item::Count_> Start{};
    // Places whose item no route may count on
    std::array<bool, MaxPlaces> Spare{};
    bool RingsWithBossKey = false;
    // How many wallets a shop's special deals take
    std::array<uint8_t, ShopPlaces> Purse{};
    // Regions which count as reached, and by which age: bit 0 the child. Only while
    // ways are being shuffled, for the places which nothing leads to yet.
    std::vector<std::pair<uint16_t, uint8_t>> Assumed;
    uint16_t Hub;       // Where warps and first spawns hang from

    explicit World(bool mq) : Rules(mq ? &MqMap : &NormalMap) {
        for (unsigned i = 0; i < SettingCount; ++i) Settings[i] = NativeSettings[i];
        for (unsigned i = 0; i < Rules->PlaceCount; ++i) Holds[i] = Rules->Places[i].Holds;
        for (unsigned i = 0; i < Rules->ExitCount; ++i) Leads[i] = Rules->Exits[i].To;
        // Ocarina buttons are items of their own only when they are shuffled.
        for (auto button : NoteItems) Start[button] = 1;
        Settings[keys_in_place] = 1;
        // The Fire Temple's door to the Boss Key is unlocked while keys are not
        // shuffled, so its key counts as owned. See OpenSpareDoor.
        if (!mq) Start[Item::Small_Key_Fire_Temple] = 1;
        // It also counts three more for Master Quest's own layout of the Spirit Temple.
        else Start[Item::Small_Key_Spirit_Temple] = 3;
        // One heart piece above the fortress jail is for a child who cannot get
        // there. The reference calls it reached all the same, for its rule that
        // everything must be. Nothing may be put there.
        Leads[Exit("Root", "GF Above Jail Child Locations")] = 0;
        Hub = uint16_t(Region("Root Exits"));
    }

    const char* Name(unsigned place) const { return Names[Rules->Places[place].Name]; }
    unsigned Check(uint32_t id) const {
        for (unsigned i = 0; i < Rules->PlaceCount; ++i) if (Rules->Places[i].Check == id) return i;
        return MaxPlaces;
    }
    unsigned Region(const char* name) const {
        for (unsigned i = 0; i < Rules->RegionCount; ++i)
            if (!std::strcmp(Names[Rules->Regions[i].Name], name)) return i;
        return MaxRegions;
    }
    unsigned Exit(const char* from, const char* to) const {
        const unsigned a = Region(from), b = Region(to);
        if (a == MaxRegions) return MaxExits;
        for (unsigned i = Rules->Regions[a].Exit; i < Rules->Regions[a + 1].Exit; ++i)
            if (Rules->Exits[i].To == b) return i;
        return MaxExits;
    }
};

struct Search {
    const World& Game;
    // Locked doors which are open, as bits of the map's list
    uint32_t Open;
    std::array<uint16_t, Item::Count_> Owned;
    std::array<std::array<uint8_t, MaxRegions>, 2> Reached{};
    // The step in which Link first gets something, from 1. Zero is out of reach.
    std::array<uint8_t, MaxPlaces> Sphere{};
    unsigned Spheres = 0;

    explicit Search(const World& world, uint32_t open = 0) : Game(world), Open(open) { Again(); }
    // Only where the ways go for a Link who owns this one item, and what he starts
    // with or not. He does nothing on them.
    struct Walk { bool Equipped; uint16_t Item; };
    Search(const World& world, Walk walk) : Game(world), Open(0) {
        Owned = walk.Equipped ? Game.Start : std::array<uint16_t, Item::Count_>{};
        Owned[walk.Item] = 1;
        for (auto& age : Reached) age[0] = Anytime;
        Explore();
    }
    Search(const Search&) = default;

    // From the start, for a world which has changed since
    void Again() {
        Owned = Game.Start;
        Reached = {};
        Sphere = {};
        Spheres = 0;
        // Both ages start at the root. Its exits ask which of them Link can be.
        for (auto& age : Reached) age[0] = Anytime;
        for (const auto& alias : Aliases) Owned[alias.As] = uint16_t(Owned[alias.As] + Game.Start[alias.Item] * alias.Count);
        if (Game.RingsWithBossKey)
            for (const auto& ring : RingItems) if (ring.BossKey) Owned[ring.BossKey] = uint16_t(Owned[ring.BossKey] + Game.Start[ring.Ring]);
        while (Step()) {}
    }

    void Gain(uint16_t item) {
        ++Owned[item];
        for (const auto& alias : Aliases)
            if (alias.Item == item) Owned[alias.As] = uint16_t(Owned[alias.As] + alias.Count);
        if (Game.RingsWithBossKey)
            for (const auto& ring : RingItems) if (ring.Ring == item && ring.BossKey) ++Owned[ring.BossKey];
    }
    // As if Link already had all of these
    void Give(const std::vector<uint16_t>& items) {
        for (auto item : items) Gain(item);
        while (Step()) {}
    }

    // Opens more doors and goes on from here. Nothing is ever lost, so this ends
    // where a new search with all of them would.
    void Unlock(uint32_t doors) {
        Open |= doors;
        while (Step()) {}
    }

    bool Won() const {
        return Owned[Item::Triforce] || (Game.Settings[shuffle_ganon_bosskey] == Value::shuffle_ganon_bosskey_triforce &&
                                         Owned[Item::Triforce_Piece] >= Game.Settings[triforce_goal_per_world]);
    }
    bool Has(unsigned place) const { return Sphere[place] != 0; }
    // Whether Link could buy this at one of the shops' places
    bool Sells(unsigned i, uint16_t item) const {
        const auto& place = Game.Rules->Places[i];
        const auto* ware = WareOf(item);
        for (auto age : {AsAdult, AsChild})
            if (ware && Reached[age][place.Region] && Test(place.Rule, age, place.Region) && Test(ware->Rule, age, place.Region)) return true;
        return false;
    }
    bool At(unsigned region, AgeIndex age, uint8_t when = Anytime) const { return (Reached[age][region] & when) != 0; }

    // Time is what the clock must show: a Reach flag, or 0 for whatever suits.
    bool Test(unsigned rule, AgeIndex age, unsigned region, uint8_t time = 0) const {
        const auto& n = Nodes[rule];
        const auto limit = [&](unsigned a) { return a & 0x8000 ? unsigned(Game.Settings[a & 0x7fff]) : a; };
        const auto clock = [&](uint8_t when, bool song) {
            return time ? (time & when) != 0 : (song && Test(SunsSong, age, region)) || (Reached[age][region] & when);
        };
        switch (n.Kind) {
        case False: return false;
        case True: return true;
        case Op::Has: return Owned[n.A] >= n.N;
        case HasSetting: return Owned[n.A] >= Game.Settings[n.N];
        case And: for (unsigned i = 0; i < n.N; ++i) if (!Test(Args[n.A + i], age, region, time)) return false; return true;
        case Or: for (unsigned i = 0; i < n.N; ++i) if (Test(Args[n.A + i], age, region, time)) return true; return false;
        case Not: return !Test(n.A, age, region, time);
        case Is: return Game.Settings[n.A] == n.N;
        case Less: return Game.Settings[n.A] < n.N;
        case Child: return age == AsChild;
        case Adult: return age == AsAdult;
        case Day: return clock(InDay, true);
        case Night: return clock(InNight, true);
        case Dampe: return clock(InNight, false);
        case Count: {
            unsigned found = 0;
            for (unsigned i = 1; i <= n.N; ++i) found += Test(Args[n.A + i], age, region, time);
            return found >= limit(Args[n.A]);
        }
        case Door: return (Open >> n.N) & 1;
        case Hearts: return Owned[Item::Piece_of_Heart] / 4U + 3 >= limit(n.A);
        }
        return false;
    }

    bool Near(const Lock& lock) const {
        return (Reached[AsChild][lock.Region] && Test(lock.Rule, AsChild, lock.Region)) ||
               (Reached[AsAdult][lock.Region] && Test(lock.Rule, AsAdult, lock.Region));
    }

    // Whether something which is shut now would open with this door.
    bool Leads(unsigned door) {
        const auto& map = *Game.Rules;
        const auto opens = [&](unsigned rule, unsigned region) {
            for (auto age : {AsChild, AsAdult}) {
                if (!Reached[age][region] || Test(rule, age, region)) continue;
                Open |= 1U << door;
                const bool now = Test(rule, age, region);
                Open &= ~(1U << door);
                if (now) return true;
            }
            return false;
        };
        for (unsigned from = 0; from < map.RegionCount; ++from)
            for (unsigned i = map.Regions[from].Exit; i < map.Regions[from + 1].Exit; ++i)
                if (opens(map.Exits[i].Rule, from)) return true;
        for (unsigned i = 0; i < map.PlaceCount; ++i)
            if (opens(map.Places[i].Rule, map.Places[i].Region)) return true;
        return false;
    }

private:
    // Follow every exit which opens with what Link owns.
    void Explore() {
        const auto& map = *Game.Rules;
        for (bool again = true; again;) {
            again = false;
            for (auto age : {AsChild, AsAdult}) {
                auto& reach = Reached[age];
                const auto add = [&](unsigned region, uint8_t when) {
                    if ((reach[region] & when) == when) return;
                    reach[region] |= when;
                    again = true;
                };
                // These hang from the same place as the warps and the first spawns do.
                if (const auto root = reach[Game.Hub])
                    for (const auto& [to, ages] : Game.Assumed) if (ages & (1U << age)) add(to, root);
                for (unsigned from = 0; from < map.RegionCount; ++from) {
                    if (!reach[from]) continue;
                    const auto& region = map.Regions[from];
                    if (region.Time) {
                        // A song or a reload keeps the hour, so the root gains it too.
                        add(from, uint8_t(region.Time << 1));
                        add(0, uint8_t(region.Time << 1));
                    }
                    for (unsigned i = region.Exit; i < map.Regions[from + 1].Exit; ++i) {
                        const unsigned to = Game.Leads[i], rule = map.Exits[i].Rule;
                        if (!reach[to] && Test(rule, age, from)) add(to, Anytime);
                        for (auto when : {InDay, InNight})
                            if ((reach[from] & when) && reach[to] && !(reach[to] & when) &&
                                Test(rule, age, from, when)) add(to, when);
                    }
                }
            }
        }
    }

    bool Available(unsigned i) const {
        const auto& place = Game.Rules->Places[i];
        const Ware* sold = nullptr;
        if (place.Kind == ShopPlace) {
            if (const int slot = ShopSlot(place.Check); slot >= 0 && Owned[Item::Progressive_Wallet] < Game.Purse[slot]) return false;
            sold = WareOf(Game.Holds[i]);
        }
        for (auto age : {AsAdult, AsChild})
            if (Reached[age][place.Region] && Test(place.Rule, age, place.Region) && (!sold || Test(sold->Rule, age, place.Region)))
                return true;
        return false;
    }

    void Take(unsigned i) {
        Sphere[i] = uint8_t(std::min(Spheres, 255U));
        if (Game.Holds[i] && !Game.Spare[i]) Gain(Game.Holds[i]);
    }

    bool Step() {
        ++Spheres;
        const auto& map = *Game.Rules;
        // What Link does opens the way at once. What he collects waits for the
        // next step, so a step is the set of checks open at the same time.
        bool done;
        do {
            Explore();
            done = true;
            for (unsigned i = 0; i < map.PlaceCount; ++i)
                if (map.Places[i].Check == 1 && !Sphere[i] && Available(i)) {
                    Take(i);
                    done = false;
                }
        } while (!done);
        std::array<uint16_t, MaxPlaces> open{};
        unsigned n = 0;
        for (unsigned i = 0; i < map.PlaceCount; ++i)
            if (map.Places[i].Check != 1 && !Sphere[i] && Available(i)) open[n++] = uint16_t(i);
        for (unsigned i = 0; i < n; ++i) Take(open[i]);
        return n != 0;
    }
};

// The locked doors which Link can always get open, whatever order he spends his
// keys in. Goes through every set of doors which he could have opened in a temple.
// If such a set can leave him without a spare key, or with no door left that he is
// able to use it on, then the doors outside it are not certain. What he might own
// is judged generously there, and what he is sure to own strictly.
inline uint32_t CertainDoors(const World& world) {
    const auto& map = *world.Rules;
    const uint32_t all = (1U << map.LockCount) - 1;
    World rich = world;
    constexpr unsigned Plenty = 10;
    for (auto key : {Item::Small_Key_Forest_Temple, Item::Small_Key_Fire_Temple, Item::Small_Key_Water_Temple,
                     Item::Small_Key_Spirit_Temple, Item::Small_Key_Shadow_Temple, Item::Small_Key_Bottom_of_the_Well,
                     Item::Small_Key_Gerudo_Training_Ground, Item::Small_Key_Thieves_Hideout,
                     Item::Small_Key_Ganons_Castle}) rich.Start[key] = uint16_t(rich.Start[key] + Plenty);
    // Each set of doors which he could have open in a temple, as it fills with keys
    struct Temple { uint16_t Key; uint32_t Doors; std::array<uint32_t, 128> Sets; unsigned Count; };
    std::array<Temple, 2> temples{};
    unsigned n = 0;
    for (unsigned first = 0, last; first < map.LockCount; first = last) {
        auto& temple = temples[n++];
        temple.Key = map.Locks[first].Key;
        for (last = first; last < map.LockCount && map.Locks[last].Key == temple.Key; ++last) temple.Doors |= 1U << last;
        std::array<bool, 128> seen{};
        const auto visit = [&](uint32_t doors) {
            if (!std::exchange(seen[doors >> first], true)) temple.Sets[temple.Count++] = doors;
        };
        visit(0);
        const Search shut(rich, all & ~temple.Doors);
        for (unsigned i = 0; i < temple.Count; ++i) {
            const uint32_t doors = temple.Sets[i];
            Search best = shut;
            best.Unlock(doors);
            if (best.Owned[temple.Key] <= unsigned(std::popcount(doors)) + Plenty) continue;
            for (unsigned d = first; d < last; ++d)
                if (!(doors & (1U << d)) && best.Near(map.Locks[d])) visit(doors | (1U << d));
        }
    }
    // A door which is certain in one temple can give Link what another one needs.
    uint32_t certain = 0;
    for (bool again = true; again;) {
        again = false;
        for (unsigned t = 0; t < n; ++t) {
            const auto& temple = temples[t];
            uint32_t sure = temple.Doors;
            const Search shut(world, certain & ~temple.Doors);
            for (unsigned i = 0; i < temple.Count && (sure & ~certain); ++i) {
                const uint32_t doors = temple.Sets[i], had = certain & temple.Doors;
                if ((doors & had) != had || !(sure & ~doors)) continue;
                Search poor = shut;
                poor.Unlock(doors);
                bool next = false;
                if (poor.Owned[temple.Key] > unsigned(std::popcount(doors)))
                    for (unsigned d = 0; d < map.LockCount && !next; ++d)
                        next = (temple.Doors & ~doors & (1U << d)) && poor.Leads(d);
                if (!next) sure &= doors;
            }
            if (sure & ~certain) {
                certain |= sure;
                again = true;
            }
        }
    }
    return certain;
}

// Everything Link is sure to reach in this world.
inline Search Solve(const World& world) {
    return Search(world, world.Settings[keys_in_place] ? CertainDoors(world) : 0);
}

} // namespace Oot3dA32Window::Randomizer::Logic
