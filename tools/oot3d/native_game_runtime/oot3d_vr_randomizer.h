// Seed formats 1 through 14. No guest pointers, save layout or platform RNG in the generator.
#pragma once
#include "oot3d_vr_randomizer_settings.h"
#include "oot3d_vr_randomizer_starting.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>

namespace Oot3dA32Window::Randomizer {
inline constexpr uint32_t HealthChange = 0x00352DBCU;
inline constexpr uint32_t ActorSpawn = 0x003738D0U;
inline constexpr uint32_t OfferItem = 0x003724DCU;  // Actor_OfferGetItem, before its range test
inline constexpr uint32_t OfferTaken = 0x00354940U; // Link takes it: whether he already has one is in r0

// Offer the beta on new files. A standard-only build can set TRIAEVUM_VR_RANDOMIZER=0.
#if !defined(TRIAEVUM_VR_RANDOMIZER) || TRIAEVUM_VR_RANDOMIZER
inline constexpr bool Enabled = true;
#else
inline constexpr bool Enabled = false;
#endif
constexpr uint32_t MaxSeed = 999999;
constexpr uint8_t Sword = 0x27, Sling = 0x05, Bombs = 0x32, Boom = 0x06;
struct Chest {
    uint16_t Scene, Params;
    int16_t X, Y, Z;
    constexpr uint8_t Item() const { return (Params >> 5) & 127; }
};

// Exact En_Box signatures. Avoid scripted rewards and keys.
// Preserve the native condition, size, flag and opening behaviour.
constexpr Chest Forest[] = {
    {85, 0x04e0, -232, 178, 2245},
    {40, 0x59a0, 58, 0, -55}, {40, 0x59a1, 58, 0, 35},
    {40, 0x5982, -60, 0, -55}, {40, 0x5903, -60, 0, 35},
};
constexpr Chest Normal[] = {
    {0, 0x00a1, -1391, 480, 1391}, {0, 0x5905, -1108, 656, 1581},
    {0, 0x5906, -1081, 820, 387}, {0, 0x5904, 53, -845, -278},
    {1, 0x552a, -843, 531, -1540}, {1, 0x0644, 1568, 591, -1161}, {1, 0x59c6, 1780, 471, -197},
    {2, 0x10c1, 1548, -340, -4681},
};
constexpr Chest Master[] = {
    {0, 0x8522, -1491, 1179, 1}, {0, 0x10a6, -1082, 820, 387},
    {0, 0x8524, 53, -575, -278}, {0, 0x5aa0, -1368, -880, 1078}, {0, 0x5905, -380, -880, 1029},
    {1, 0x0644, 869, 80, -920}, {1, 0x7522, 1807, 411, -1710}, {1, 0x59a3, 1650, 591, -518},
    {2, 0x10c6, 699, -1073, -2376},
};

// The map and compass may trade places only within their home dungeon.
constexpr Chest Guides[][6] = {
    {{0, 0x823, 333, 360, 253}, {0, 0x802, -1491, 840, 1},
     {1, 0x828, -961, 0, -908}, {1, 0x805, -1953, 0, -275},
     {2, 0x1822, -1793, -340, -4680}, {2, 0xb804, -669, -340, -5681}},
    {{0, 0x823, 333, 360, 253}, {0, 0x801, -1391, 480, 1391},
     {1, 0x820, 950, 0, -1518}, {1, 0x1805, -1960, 531, -28},
     {2, 0xb823, 0, -340, -111}, {2, 0xb800, -660, -1233, -1710}}
};

constexpr Chest LaterGuides[][14] = {
    {{3, 0x1821, 120, 800, -2745}, {3, 0x180f, 575, 827, -3498},
     {4, 0x082a, 1240, 2800, -210}, {4, 0x0807, -668, 2800, -1300},
     {5, 0x1822, 1510, 780, 180}, {5, 0x0809, 1526, 800, -826},
     {6, 0xb823, 60, 356, -1220}, {6, 0x3804, 358, 206, -1381},
     {7, 0x1821, -794, -63, -1000}, {7, 0x1803, 3362, -543, 855},
     {8, 0x0827, 684, -720, 75}, {8, 0x0801, -314, 0, -412},
     {9, 0x0820, 275, 262, -2608}, {9, 0x0801, 1201, -71, 649}},
    {{3, 0x182d, -458, 827, -3495}, {3, 0x180f, 575, 827, -3498},
     {4, 0x082c, -240, 0, -370}, {4, 0x080b, 2473, 2080, -50},
     {5, 0xb822, 1508, 784, 182}, {5, 0x1801, 1646, 0, 172},
     {6, 0x0820, -1565, 30, -741}, {6, 0xb803, 60, 356, -1220},
     {7, 0x0822, 3992, -543, -786}, {7, 0x1801, -794, -63, -1000},
     {8, 0x0823, 1, 0, -799}, {8, 0x1802, 1316, -20, 121},
     {9, 0xb821, 1201, -71, 641}, {9, 0x0800, 275, 262, -2607}}
};
constexpr unsigned DefaultPool = 127, ShuffleGuides = 128, TempleGuides = 256, SideGuides = 512;
constexpr unsigned AllGuides = ShuffleGuides | TempleGuides | SideGuides;
constexpr unsigned ForestDoors = 1U << 10, MoveHome = 1U << 11;
constexpr unsigned VillageDoors = 1U << 12, RanchDoors = 1U << 13, DungeonGear = 1U << 14;
constexpr unsigned Travel = ForestDoors | MoveHome | VillageDoors | RanchDoors;
constexpr unsigned ItemsOnly = DefaultPool | AllGuides;
constexpr unsigned AllOptions = ItemsOnly | Travel | DungeonGear;
constexpr unsigned OQ4Options = AllOptions;
constexpr unsigned SkipIntro = 1U << 15, StartRupees = 1U << 16, StartShield = 1U << 17;
constexpr unsigned EnemyShuffle = 1U << 18, ExtraChests = 1U << 19, ForestStart = 1U << 20;
constexpr unsigned OQ5Options = OQ4Options | EnemyShuffle | ExtraChests | StartRupees | StartShield | SkipIntro | ForestStart;
constexpr unsigned RandomAge = 1U << 21, AdultStart = 1U << 22, MixedDoors = 1U << 23;
constexpr unsigned AgeMask = RandomAge | AdultStart;
constexpr unsigned OQ6Options = OQ5Options | AgeMask | MixedDoors;
constexpr unsigned RegionalStart = 1U << 24, CrossDoors = 1U << 25;
constexpr unsigned OQ7Options = OQ6Options | RegionalStart | CrossDoors;
// Retain the old bit on its own for the original Keese and Wolfos rolls.
constexpr unsigned EnemySpecies = 1U << 26, EnemyMask = EnemySpecies | EnemyShuffle;
constexpr unsigned OQ8Options = OQ7Options | EnemySpecies;
constexpr unsigned TimeShift = 27, TimeMask = 15U << TimeShift;
constexpr unsigned PlayableOptions = OQ8Options | TimeMask;
struct StartTime { const char* label; unsigned minutes; };
constexpr StartTime Times[] = {
    {"Default (10:00)", 600}, {"Random Choice", 0}, {"Sunrise (6:30)", 390},
    {"Morning (9:00)", 540}, {"Noon (12:00)", 720}, {"Afternoon (15:00)", 900},
    {"Sunset (18:00)", 1080}, {"Evening (21:00)", 1260}, {"Midnight (00:00)", 0},
    {"Witching Hour (03:00)", 180}
};
constexpr unsigned TimeIndex(unsigned pool) { return (pool & TimeMask) >> TimeShift; }
constexpr StartTime OpeningTime(uint32_t seed, unsigned pool) {
    const unsigned i = TimeIndex(pool);
    return Times[i == 1 ? 2 + ((seed * 0x85ebca6bU) >> 29) : i < std::size(Times) ? i : 0];
}
constexpr const char* EnemyLabel(unsigned pool) {
    return (pool & EnemySpecies) ? ((pool & EnemyShuffle) ? "All areas" : "Dungeons") :
           (pool & EnemyShuffle) ? "Variants" : "Off";
}
constexpr unsigned NextEnemies(unsigned pool) {
    const unsigned mode = pool & EnemyMask;
    return (pool & ~EnemyMask) | (mode == 0 ? EnemyShuffle : mode == EnemyShuffle ? EnemySpecies :
                                mode == EnemySpecies ? EnemyMask : 0U);
}
constexpr bool ValidOptions(unsigned pool) {
    return TimeIndex(pool) < std::size(Times) && !(pool & ~PlayableOptions) && (pool & AgeMask) != AgeMask &&
           (!(pool & RegionalStart) || (pool & AgeMask)) &&
           (!(pool & CrossDoors) || (pool & MixedDoors));
}
constexpr unsigned TravelRules = Travel | MixedDoors | CrossDoors;
constexpr bool StartsAdult(uint32_t seed, unsigned pool) {
    // A separate stream. The two quests give the same answer for the same seed.
    return (pool & AdultStart) || ((pool & RandomAge) && ((seed * 0x9e3779b9U) >> 31));
}
constexpr const char* AgeLabel(unsigned pool) {
    return (pool & AdultStart) ? "Adult" : (pool & RandomAge) ? "Random" : "Child";
}

// A separate pool keeps later equipment out of child progression and leaves
// previous seeds unchanged. The Hookshot and Longshot retain their upgrade order.
constexpr uint8_t Bow = 0x04, Hammer = 0x0d, Lens = 0x0a, IronBoots = 0x2e;
constexpr Chest Gear[][4] = {
    {{3, 0xb08c, 129, 827, -3320}, {4, 0x01a5, -2180, 4680, 380},
     {8, 0x1143, 1280, -20, 210}, {9, 0x15c2, -1005, 280, 1068}},
    {{3, 0xb08c, 119, 827, -3440}, {4, 0x11a0, -361, 80, -1300},
     {8, 0xb141, 724, -720, 33}, {9, 0x15c2, -1005, 280, 1068}}
};

// The four ordinary Kokiri houses plus Link's. Keep the shop, paths out
// of the forest and dungeon unchanged.
// Each row is the exit-list index in spot04, inbound and outbound entrances,
// and interior scene. The common exterior is accessible in both ages.
struct Door { unsigned Index; uint16_t In, Out, Scene; };
constexpr std::array<Door, 5> ForestHouses{{
    {5, 0x0C9, 0x26A, 38}, {8, 0x09C, 0x33C, 39},
    {9, 0x433, 0x443, 40}, {10, 0x437, 0x447, 41}, {3, 0x272, 0x211, 52}
}};
// Only the front door of Impa's house and the ranch house participate.
// The ledge entrance to the cow and the silo stay connected to their own exits.
constexpr std::array<Door, 3> VillageHouses{{
    {5, 0x39C, 0x345, 55}, {6, 0x2FD, 0x349, 42}, {11, 0x550, 0x4EE, 80}
}};
constexpr std::array<Door, 2> RanchHouses{{
    {4, 0x04F, 0x378, 76}, {5, 0x2F9, 0x42F, 54}
}};
template<std::size_t N>
struct DoorPlan {
    std::array<unsigned, N> Inside{};
    constexpr DoorPlan() {
        for (unsigned i = 0; i < N; ++i) Inside[i] = i;
    }
    constexpr unsigned Outside(unsigned room) const {
        for (unsigned i = 0; i < Inside.size(); ++i) if (Inside[i] == room) return i;
        return Inside.size();
    }
    constexpr bool Valid() const {
        for (unsigned i = 0; i < Inside.size(); ++i)
            if (Inside[i] >= Inside.size() || Outside(Inside[i]) != i) return false;
        return true;
    }
};

using ForestPlan = DoorPlan<ForestHouses.size()>;
constexpr DoorPlan<3> PlanVillage(uint32_t seed) {
    DoorPlan<3> plan;
    unsigned rank = (seed - 1) % 5 + 1;
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned other = i + rank % (3 - i);
        rank /= 3 - i;
        const auto tmp = plan.Inside[i];
        plan.Inside[i] = plan.Inside[other];
        plan.Inside[other] = tmp;
    }
    return plan;
}
constexpr DoorPlan<2> PlanRanch() {
    DoorPlan<2> plan;
    plan.Inside = {1, 0};
    return plan;
}

// Independent of the item PRNG. Use a non-identity permutation of the
// four doors, then optionally swap Link's house with one ordinary house.
constexpr ForestPlan PlanDoors(uint32_t seed, unsigned pool) {
    ForestPlan plan;
    if (pool & ForestDoors) {
        unsigned rank = (seed - 1) % 23 + 1;
        for (unsigned i = 0; i < 3; ++i) {
            const unsigned other = i + rank % (4 - i);
            rank /= 4 - i;
            const auto tmp = plan.Inside[i];
            plan.Inside[i] = plan.Inside[other];
            plan.Inside[other] = tmp;
        }
    }
    if (pool & MoveHome) {
        // Period four is coprime to the 23 permutations above, so each
        // permutation can place the house at every ordinary door.
        const unsigned other = (seed - 1) % 4;
        plan.Inside[4] = plan.Inside[other];
        plan.Inside[other] = 4;
    }
    return plan;
}
// Interior destinations are dead ends. Keep Mido's checks in the forest,
// and the rear entrance to Impa's house and the silo out of this pool.
// Use only the front doors with ordinary day/night, child/adult spawns.
struct Interior { uint16_t OutsideScene; Door Route; };
constexpr std::array<Interior, 6> Interiors{{
    {82, VillageHouses[1]}, {82, VillageHouses[2]}, {99, RanchHouses[1]},
    {87, {4, 0x043, 0x3cc, 56}}, {82, VillageHouses[0]}, {99, RanchHouses[0]}
}};
using MixedPlan = DoorPlan<Interiors.size()>;
constexpr MixedPlan PlanMixed(uint32_t seed, unsigned pool) {
    MixedPlan plan;
    if (!(pool & MixedDoors)) return plan;
    // One cycle includes the lake. Selecting village/ranch adds their
    // remaining front door. Both sides use the very same permutation.
    unsigned order[6]{0,1,2,3};
    unsigned n = 4;
    if (pool & VillageDoors) order[n++] = 4;
    if (pool & RanchDoors) order[n++] = 5;
    uint32_t state = seed ^ 0x2d71f239U;
    for (unsigned i = n - 1; i > 1; --i) {
        state = state * 1664525U + 1013904223U;
        const unsigned j = 1 + unsigned((uint64_t(state) * i) >> 32);
        const auto tmp = order[i];
        order[i] = order[j];
        order[j] = tmp;
    }
    for (unsigned i = 0; i < n; ++i) plan.Inside[order[i]] = order[(i + 1) % n];
    return plan;
}

// A single plan serves both the solver and the native exit list. Keep
// Mido's checks and both exits of Link's house inside the forest.
constexpr auto AllInteriors = [] {
    std::array<Interior, ForestHouses.size() + Interiors.size()> result{};
    unsigned i = 0;
    for (auto door : ForestHouses) result[i++] = {85, door};
    for (auto room : Interiors) result[i++] = room;
    return result;
}();
using HousePlan = DoorPlan<AllInteriors.size()>;
constexpr HousePlan PlanHouses(uint32_t seed, unsigned pool) {
    HousePlan result;
    const auto forest = PlanDoors(seed, pool);
    const auto mixed = PlanMixed(seed, pool);
    constexpr unsigned offset = ForestHouses.size();
    for (unsigned i = 0; i < offset; ++i) result.Inside[i] = forest.Inside[i];
    for (unsigned i = 0; i < Interiors.size(); ++i) result.Inside[offset+i] = offset + mixed.Inside[i];
    if (!(pool & MixedDoors)) {
        const auto local = [&](const auto& doors, const auto& plan) {
            for (unsigned i = offset; i < AllInteriors.size(); ++i)
                for (unsigned j = 0; j < doors.size(); ++j)
                    if (AllInteriors[i].Route.In == doors[j].In)
                        for (unsigned k = offset; k < AllInteriors.size(); ++k)
                            if (AllInteriors[k].Route.In == doors[plan.Inside[j]].In)
                                result.Inside[i] = k;
        };
        if (pool & VillageDoors) local(VillageHouses, PlanVillage(seed));
        if (pool & RanchDoors) local(RanchHouses, PlanRanch());
    } else if (pool & CrossDoors) {
        // Exchange three non-progression rooms with distinct slots in the
        // mandatory part of the cycle. Rotate which regional door is left.
        constexpr unsigned visitors[] = {0, 1, 3};
        for (unsigned i = 0; i < 3; ++i) {
            const auto from = forest.Outside(visitors[i]);
            const auto to = offset + ((seed + i) % 4);
            const auto room = result.Inside[from];
            result.Inside[from] = result.Inside[to];
            result.Inside[to] = room;
        }
    }
    return result;
}

// Separate supply pool. These chests never participate in progression or map swaps.
constexpr Chest Supplies[] = {
    {3,0x8964,-1645,1156,-1297}, {3,0x5947,1993,403,-2201}, {3,0x592b,-404,-779,-1041},
    {3,0x5905,1668,523,-2594}, {7,0x5945,505,-1343,3657}, {7,0x6976,5942,-1143,2188},
    {7,0x6955,5072,-1363,-19}, {8,0x5909,-1353,-200,-736}, {6,0x890d,1301,703,-853},
    {6,0x6914,1876,923,850}, {6,0x6915,2045,923,850}
};
constexpr Chest MasterSupplies[] = {
    {3,0x8926,2151,754,-2520}, {3,0x592b,-372,-779,-2064}, {7,0x5945,505,-1343,3657},
    {7,0x79d0,1252,-1083,1083}, {7,0x794d,-4305,-1363,-363}, {7,0x6934,4583,-1363,-755},
    {7,0x892f,2110,-776,3719}, {6,0x7979,1645,843,-119}, {6,0x6902,684,813,-1536},
    {6,0x8901,-1080,1131,-458}
};
// Additional opening grants. The first twelve bits use the native quest-song
// order. The remaining bits are local to this format, never native save flags.
constexpr unsigned AllSongs = 0xfff, StarterGear = 0x1f000, Agony = 1U << 17;
constexpr unsigned StarterItems = 0xfc0000, Consumables = 1U << 24;
constexpr unsigned StarterMask = AllSongs | StarterGear | Agony | StarterItems | Consumables;
// Keep the original 25 starting inventory bits stable in older seeds.
constexpr unsigned MapShift = 25, CompassShift = 27, MaxRupees = 1U << 29;
constexpr unsigned GuideMask = 15U << MapShift, SettingsMask = StarterMask | GuideMask | MaxRupees;
enum GuidePolicy : unsigned { OwnDungeon, RemoveGuide, StartWithGuide, VanillaGuide };
constexpr const char* GuideLabels[] = {"Own Dungeon", "Remove", "Start With", "Vanilla Locations"};
constexpr GuidePolicy Policy(unsigned settings, unsigned shift) {
    return GuidePolicy((settings >> shift) & 3);
}
constexpr unsigned NextPolicy(unsigned settings, unsigned shift) {
    return (settings & ~(3U << shift)) | (((Policy(settings, shift) + 1) % 4) << shift);
}
constexpr bool ValidSettings(unsigned pool, unsigned settings) {
    return !(settings & ~SettingsMask) && (!(settings & GuideMask) || (pool & AllGuides) == AllGuides)
           && (!(settings & MaxRupees) || !(pool & StartRupees));
}
constexpr uint8_t GuideReward(unsigned settings, uint8_t item) {
    const auto mode = Policy(settings, item == 0x41 ? MapShift : CompassShift);
    return mode == RemoveGuide || mode == StartWithGuide ? 0x4c : item;
}
constexpr bool CanSwapGuides(unsigned settings) {
    return Policy(settings, MapShift) != VanillaGuide && Policy(settings, CompassShift) != VanillaGuide;
}
constexpr uint16_t OwnedAtStart(unsigned starter) {
    return uint16_t(((starter >> 12) & 3U) << 5 | ((starter >> 14) & 3U) << 9 |
                    ((starter >> 16) & 1U) << 14);
}
constexpr uint32_t QuestAtStart(unsigned starter) {
    return ((starter & AllSongs) << 6) | (starter & Agony ? 1U << 21 : 0U);
}
struct Layout {
    bool Mq;
    unsigned Pool = DefaultPool;
    // Stable bits index Forest followed by the selected quest's early checks.
    // Guide/supply pools have no progression. Gear-only checks cannot take junk.
    unsigned Excluded = 0, Starter = 0;
    uint64_t Extras = 0;
    Settings::Values Rules{};
    // Excluded locations of the full item pool
    Settings::Marks Shut{};
    constexpr unsigned MainSize() const { return std::size(Forest) + (Mq ? std::size(Master) : std::size(Normal)); }
    constexpr unsigned GuideStart() const { return MainSize() + (Pool & DungeonGear ? 4 : 0); }
    constexpr unsigned SupplyStart() const {
        return GuideStart() + (Pool & ShuffleGuides ? 6 : 0) + (Pool & TempleGuides ? 10 : 0) + (Pool & SideGuides ? 4 : 0);
    }
    constexpr unsigned Size() const {
        return SupplyStart() + ((Pool & ExtraChests) ? (Mq ? std::size(MasterSupplies) : std::size(Supplies)) : 0);
    }
    constexpr Chest operator[](unsigned i) const {
        if (i >= SupplyStart()) {
            const unsigned index = i - SupplyStart();
            return Mq ? MasterSupplies[index] : Supplies[index];
        }
        if (i >= MainSize()) {
            if (i < GuideStart()) return Gear[Mq][i - MainSize()];
            i -= GuideStart();
            if (Pool & ShuffleGuides) {
                if (i < 6) return Guides[Mq][i];
                i -= 6;
            }
            return LaterGuides[Mq][i + (Pool & TempleGuides ? 0 : 10)];
        }
        if (i < std::size(Forest)) return Forest[i];
        i -= std::size(Forest);
        return Mq ? Master[i] : Normal[i];
    }
};

// Every item of the early chests. A full item pool has its own settings for these.
constexpr unsigned EarlyItems = ItemsOnly | DungeonGear | ExtraChests;
// What a new game starts with
constexpr Layout NewGame(bool mq) {
    Layout l{mq, 0};
    l.Rules = Settings::Defaults();
    return l;
}

using Rewards = std::array<uint8_t, std::size(Forest) + std::size(Master) + 24 + std::size(Supplies)>;
// Choose from the still available starting grants. Resolve a copy so a
// preset or code carries the player's rules, never a previous seed's roll.
inline bool ResolveStarting(Layout& world, uint32_t seed) {
    namespace S = Starting;
    if (!S::Valid(world.Extras)) return false;
    if (!S::RandomEnabled.Get(world.Extras)) return true;
    const unsigned amount = S::RandomCount.Get(world.Extras);
    const unsigned omit = unsigned((world.Extras & S::TypeMask) >> S::TypeShift);
    auto state = seed ^ (world.Mq ? 0xa156c933U : 0xc337a9c5U);
    auto result = world;
    result.Extras &= ~S::RandomMask;
    for (unsigned draw = 0; draw < amount; ++draw) {
        struct Grant { unsigned pool, starter; uint64_t extras; };
        std::array<Grant, std::size(S::Items) + 27> candidates{};
        unsigned n = 0;
        const auto add = [&](unsigned pool, unsigned starter, uint64_t extras) {
            candidates[n++] = {pool, starter, extras};
        };
        for (unsigned i = 0; i < 24; ++i) {
            if ((result.Starter & (1U << i)) || (i < 12 && (omit & 1)) || (i == 12 && (omit & 4))) continue;
            add(0, 1U << i, result.Extras);
        }
        if (!(omit & 4) && !(result.Pool & StartShield)) add(StartShield, 0, result.Extras);
        if (!(omit & 32) && !(result.Pool & StartRupees) && !(result.Starter & MaxRupees))
            add(StartRupees, 0, result.Extras);
        if (!(omit & 16) && S::HeartCount(result.Extras) < 20)
            add(0, 0, S::Hearts.Set(result.Extras, S::Hearts.Get(result.Extras)+1));
        for (auto item : S::Items) {
            const unsigned level = item.Get(result.Extras);
            if (level >= item.maximum || (item.shift == S::TwoHanded.shift && level)) continue;
            if (item.shift == S::Chus.shift && (omit & 2)) continue;
            if ((item.shift == S::Sticks.shift || item.shift == S::Nuts.shift) && (omit & 8)) continue;
            add(0, 0, item.Set(result.Extras, level+1));
        }
        if (!n) return false;
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        const auto& pick = candidates[(uint64_t(state)*n) >> 32];
        result.Pool |= pick.pool;
        result.Starter |= pick.starter;
        result.Extras = pick.extras;
    }
    world = result;
    return true;
}

inline unsigned Ability(uint8_t item) {
    return item == Sword ? 1 : item == Sling ? 2 : item == Bombs ? 4 : item == Boom ? 8 :
           item == Bow ? 16 : item == Hammer ? 32 : item == Lens ? 64 : item == IronBoots ? 128 : 0;
}

constexpr bool GrantedAtStart(uint64_t extras, uint8_t item) {
    switch (item) {
    case Sword: return Starting::Sword.Get(extras);
    case Bombs: return Starting::Bombs.Get(extras);
    case Sling: return Starting::Sling.Get(extras);
    case Boom: return Starting::Boom.Get(extras);
    case Bow: return Starting::Bow.Get(extras);
    case Hammer: return Starting::Hammer.Get(extras);
    case IronBoots: return Starting::Boots.Get(extras);
    case Lens: return Starting::Lens.Get(extras);
    default: return false;
    }
}

inline unsigned InitialTools(uint64_t extras) {
    if (!extras) return 0;
    unsigned tools = 0;
    for (auto item : {Sword, Sling, Bombs, Boom, Bow, Hammer, Lens, IronBoots})
        if (GrantedAtStart(extras, item)) tools |= Ability(item);
    return tools;
}

inline unsigned Group(uint8_t item) {
    if (Ability(item) >= 16) return DungeonGear;
    if (item == 0x48) return 16;
    if (item == 0x29) return 32;
    // Layout already includes only the selected guide pairs.
    if (item == 0x40 || item == 0x41) return AllGuides;
    return Ability(item) ? Ability(item) : 64;
}

static_assert(Layout{true}.MainSize() <= 16 && Layout{false}.MainSize() <= 16);
inline unsigned Excludable(Layout world) {
    unsigned mask = 0;
    for (unsigned i = 0; i < world.MainSize(); ++i)
        if (Group(world[i].Item()) & world.Pool) mask |= 1U << i;
    return mask;
}

inline unsigned PoolSize(Layout world) {
    unsigned n = world.Size() - world.SupplyStart();
    for (unsigned i = 0; i < world.SupplyStart(); ++i) n += (Group(world[i].Item()) & world.Pool) != 0;
    return n;
}

// Conservative spheres. The shield remains buyable with renewable forest rupees.
// For shuffled equipment require the sling before entering either tree (even before the one-way room),
// bombs before Dodongo's Cavern and the boomerang before Jabu. All other events,
// tools and entrances follow the unmodified game. No early exits or tricks assumed.
inline bool Reachable(Layout world, const Rewards& items) {
    if (!Starting::Valid(world.Extras) || !ValidSettings(world.Pool, world.Starter) || (world.Excluded & ~Excludable(world))) return false;
    std::array<int, 128> counts{};
    for (unsigned i = 0; i < world.Size(); ++i) {
        // Supply chests form a separate permutation, even when the same
        // rupee denomination also appears among the early rewards.
        if (i == world.SupplyStart())
            for (int count : counts) if (count) return false;
        if (items[i] >= counts.size()) return false;
        if (i < world.MainSize() && (world.Excluded & (1U << i)) && Ability(items[i]) &&
            !GrantedAtStart(world.Extras, items[i])) return false;
        if (i < world.SupplyStart() && !(Group(world[i].Item()) & world.Pool) && items[i] != world[i].Item()) return false;
        if (i >= world.SupplyStart() && (items[i] < 0x48 || items[i] > 0x4e)) return false;
        if (i >= world.MainSize() && i < world.GuideStart() && Group(items[i]) != DungeonGear) return false;
        if (i >= world.GuideStart() && i < world.SupplyStart()) {
            if ((i - world.GuideStart()) % 2 == 0) {
                const auto a = GuideReward(world.Starter, world[i].Item());
                const auto b = GuideReward(world.Starter, world[i+1].Item());
                if (!(items[i] == a && items[i+1] == b) &&
                    !(CanSwapGuides(world.Starter) && items[i] == b && items[i+1] == a)) return false;
            }
            continue;
        }
        ++counts[world[i].Item()];
        --counts[items[i]];
    }
    for (int count : counts) if (count) return false;
    const unsigned required = (world.Pool & DungeonGear) ? 255U : 15U;
    unsigned owned = InitialTools(world.Extras) & required;
    for (;;) {
        unsigned next = owned, reached = 0;
        for (unsigned i = 0; i < world.Size(); ++i) {
            const unsigned scene = world[i].Scene;
            // A fixed tool is obtained in its original dungeon. The next dungeon
            // still needs it. A shuffled tool must be available before that dungeon.
            // Forest's bow chest and Ice Cavern are available on first adult
            // access with the vanilla Hookshot, bottle and blue fire. Require
            // the bow before Fire and before returning as a child for the well.
            const bool gear = i >= world.MainSize() && i < world.GuideStart();
            const unsigned need = gear ? (15U | (scene == 4 || scene == 8 ? 16U : 0U)) :
                                  scene == 0 ? 1 | (world.Pool & 2) :
                                  scene == 1 ? 3 | (world.Pool & 4) :
                                  scene == 2 ? 7 | (world.Pool & 8) : 0;
            if ((owned & need) != need) continue;
            next |= Ability(items[i]);
            ++reached;
        }
        if (reached == world.Size()) return next == required;
        if (next == owned) return false;
        owned = next;
    }
}

// Fresh files only. Each outdoor spawn is a native return to the
// same unlocked forest region, even when the interior behind it changes.
constexpr uint16_t ForestSpawn(uint32_t seed) {
    return ForestHouses[(seed - 1) % 4].Out;
}

// Return destinations are fixed exterior spawns even if their doors move.
// The regional option only overrides forest spawning on an adult opening.
struct Opening { uint16_t entrance, scene; };
constexpr Opening StartPoint(uint32_t seed, unsigned pool) {
    if ((pool & RegionalStart) && StartsAdult(seed, pool)) {
        const auto& d = Interiors[(seed - 1) % 4];
        return {d.Route.Out, d.OutsideScene};
    }
    if (pool & ForestStart) return {ForestSpawn(seed), 85};
    return {0xbb, 52};
}

// The opening must work with an empty inventory. An adult can return from
// the initial spawn or either non-dungeon reload point before collecting
// anything. The child solver never takes credit for an early adult item.
constexpr bool ReturnArea(int scene) {
    return scene == 52 || scene == 67 || (scene >= 81 && scene <= 100);
}

constexpr bool SafeOpening(uint32_t seed, unsigned pool, const ForestPlan& forest,
                           const MixedPlan& mixed) {
    if (!forest.Valid() || !mixed.Valid()) return false;
    if (StartsAdult(seed, pool) && (!ReturnArea(StartPoint(seed, pool).scene) ||
                                    !ReturnArea(52) || !ReturnArea(67))) return false;
    bool house = false, spawn = !(pool & ForestStart);
    for (const auto& door : ForestHouses) {
        house |= door.Scene == 52;
        spawn |= door.Out == ForestSpawn(seed);
    }
    if (!house || !spawn) return false;
    // Each freely reachable check assumed by Reachable must still be in
    // the forest or behind an unlocked forest door with a matching exit.
    for (const auto& check : Forest) {
        bool local = check.Scene == 85;
        for (unsigned room : forest.Inside)
            local |= ForestHouses[room].Scene == check.Scene;
        if (!local) return false;
    }
    for (unsigned i = 0; i < Interiors.size(); ++i) {
        const auto& d = Interiors[i];
        if (d.OutsideScene != 82 && d.OutsideScene != 87 && d.OutsideScene != 99) return false;
        for (const auto& f : ForestHouses)
            if (d.Route.Scene == f.Scene) return false;
        if (i >= 4 && !(pool & (i == 4 ? VillageDoors : RanchDoors)) && mixed.Inside[i] != i) return false;
    }
    return true;
}

// The early chests and the full item pool each have fields which the other leaves empty.
constexpr bool OneGenerator(const Layout& l) {
    return l.Rules.Full() ? !(l.Pool & EarlyItems) && !l.Excluded && !Policy(l.Starter, MapShift) && !Policy(l.Starter, CompassShift) :
                            l.Shut.Empty();
}

// Rules and a seed which belong together, whatever the items are. Resolves the
// random starting items.
inline bool Playable(Layout& world, uint32_t seed) {
    if (!Settings::Valid(world.Rules) || !ResolveStarting(world, seed)) return false;
    if (!seed || seed > MaxSeed || (world.Pool & ~PlayableOptions) || (!world.Pool && !world.Starter && !world.Extras && world.Rules.Empty()) || !Starting::Valid(world.Extras) || !ValidSettings(world.Pool, world.Starter)) return false;
    if (!ValidOptions(world.Pool) || (world.Excluded & ~Excludable(world)) || !OneGenerator(world)) return false;
    return !(world.Pool & (AgeMask | TravelRules | ForestStart)) ||
           SafeOpening(seed, world.Pool, PlanDoors(seed, world.Pool), PlanMixed(seed, world.Pool));
}

// The early chests' own shuffle. The full item pool is in oot3d_vr_randomizer_plan.h.
inline bool Generate(Layout world, uint32_t seed, Rewards& items) {
    if (world.Rules.Full() || !Playable(world, seed)) return false;
    uint32_t state = seed ^ (world.Mq ? 0x7c9145b3U : 0x1af053d9U);
    items = {};
    std::array<unsigned, std::size(Forest) + std::size(Master)> active{};
    unsigned n = 0;
    for (unsigned i = 0; i < world.Size(); ++i) {
        items[i] = world[i].Item();
        if (i < world.MainSize() && (Group(items[i]) & world.Pool)) active[n++] = i;
    }
    if (world.Pool & ExtraChests) {
        uint32_t supply = state ^ 0xf9bd0381U;
        const unsigned start = world.SupplyStart();
        for (unsigned i = world.Size() - 1; i > start; --i) {
            supply = 1664525u * supply + 1013904223u;
            std::swap(items[i], items[start + unsigned((uint64_t(supply) * (i - start + 1)) >> 32)]);
        }
        bool different = false;
        for (unsigned i = start; i < world.Size(); ++i) different |= items[i] != world[i].Item();
        if (!different) std::rotate(items.begin()+start, items.begin()+start+1, items.begin()+world.Size());
    }
    if (world.Pool & DungeonGear) {
        // 11 non-identity permutations have the bow in Forest or Ice.
        // Permute the three other rewards independently of the early PRNG.
        const unsigned rank = (seed - 1) % 11 + 1;
        auto first = items.begin() + world.MainSize();
        constexpr unsigned order[][3] = {{1,2,3},{1,3,2},{2,1,3},{2,3,1},{3,1,2},{3,2,1}};
        for (unsigned k = 0; k < 3; ++k)
            first[k + 1] = Gear[world.Mq][order[rank % 6][k]].Item();
        if (rank >= 6) std::swap(first[0], first[3]);
    }
    if (world.Pool & AllGuides) {
        // Independent groups leave the original seed stream and early pairs unchanged.
        unsigned i = world.GuideStart();
        for (unsigned group : {ShuffleGuides, TempleGuides, SideGuides}) {
            if (!(world.Pool & group)) continue;
            const unsigned pairs = group == ShuffleGuides ? 3 : group == TempleGuides ? 5 : 2;
            unsigned swap = 1 + seed % ((1U << pairs) - 1);
            for (unsigned j = 0; j < pairs; ++j, i += 2, swap >>= 1)
            {
                items[i] = GuideReward(world.Starter, items[i]);
                items[i+1] = GuideReward(world.Starter, items[i+1]);
                if ((swap & 1) && CanSwapGuides(world.Starter)) std::swap(items[i], items[i + 1]);
            }
        }
    } else if (n < 2 && !world.Starter && !world.Extras && world.Rules.Empty() && !(world.Pool & (TravelRules | DungeonGear | EnemyMask | ExtraChests | ForestStart | AgeMask | TimeMask))) return false;
    if (!n) return Reachable(world, items);
    for (unsigned trial = 0; trial < 1024; ++trial) {
        for (unsigned i = n; i > 1; --i) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            std::swap(items[active[i - 1]], items[active[(uint64_t(state) * i) >> 32]]);
        }
        bool changed = (world.Pool & (Travel | AllGuides | DungeonGear)) != 0;
        // Keep earlier placements for valid legacy settings, but allow
        // encounters or supplies alone to carry a fixed single-item pool.
        if (n < 2 && (world.Extras || world.Starter || !world.Rules.Empty() || (world.Pool & (EnemyMask | ExtraChests | ForestStart | AgeMask | MixedDoors | TimeMask)))) changed = true;
        for (unsigned j = 0; j < n && !changed; ++j)
            changed = items[active[j]] != world[active[j]].Item();
        if (changed && Reachable(world, items)) return true;
    }
    return false;
}

inline uint16_t Replace(Layout world, const Rewards& items, Chest entry) {
    for (unsigned i = 0; i < world.Size(); ++i) {
        const Chest c = world[i];
        if (entry.Scene == c.Scene && entry.Params == c.Params && entry.X == c.X &&
            entry.Y == c.Y && entry.Z == c.Z)
            return (entry.Params & 0xf01fU) | ((GrantedAtStart(world.Extras, items[i]) ? 0x4c : items[i]) << 5);
    }
    return entry.Params;
}
} // namespace Oot3dA32Window::Randomizer
