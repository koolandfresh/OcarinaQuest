// World rules: what Link can reach in the unmodified game, what each option
// opens, and the worlds which must be refused. With --answer it solves the
// worlds which check_world_logic.py also gives to the reference's own code.
#include "../oot3d_vr_randomizer_code.h"

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace Oot3dA32Window::Randomizer;
using namespace Oot3dA32Window::Randomizer::Logic;
namespace S = Starting;

#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); std::exit(1); } } while (false)

// One world a line: the quest, then s, i, h and x entries with an index and a
// value for a setting, a starting item, what a place holds and an exit's target.
static int Answer() {
    for (std::string line; std::getline(std::cin, line);) {
        std::istringstream in(line);
        int mq;
        if (!(in >> mq)) continue;
        Logic::World world(mq != 0);
        for (unsigned i = 0; i < world.Rules->ExitCount; ++i) world.Leads[i] = world.Rules->Exits[i].To;
        char kind;
        for (unsigned at, value; in >> kind >> at >> value;) {
            auto& where = *(kind == 's' ? &world.Settings[at] : kind == 'i' ? &world.Start[at] :
                            kind == 'h' ? &world.Holds[at] : &world.Leads[at]);
            where = uint16_t(value);
        }
        const Search found(world);
        for (const auto& age : found.Reached) {
            for (unsigned i = 0; i < world.Rules->RegionCount; ++i) std::putchar('0' + age[i]);
            std::putchar(' ');
        }
        for (unsigned i = 0; i < world.Rules->PlaceCount; ++i) std::putchar(found.Has(i) ? '1' : '0');
        std::printf(" %d %u\n", found.Won(), found.Spheres);
    }
    return 0;
}

static unsigned Spot(const Logic::World& world, const char* name) {
    for (unsigned i = 0; i < world.Rules->PlaceCount; ++i) if (!std::strcmp(world.Name(i), name)) return i;
    std::printf("no place %s\n", name);
    std::exit(1);
}
static bool Gets(const Logic::World& world, const char* name) { return Solve(world).Has(Spot(world, name)); }
static void Block(Logic::World& world, const char* from, const char* to) {
    const unsigned i = world.Exit(from, to);
    CHECK(i < MaxExits);
    world.Leads[i] = uint16_t(world.Region(from));
}

static void Vanilla() {
    for (bool mq : {false, true}) {
        const Logic::World world(mq);
        const auto found = Solve(world);
        unsigned checks = 0;
        for (unsigned i = 0; i < world.Rules->PlaceCount; ++i) {
            if (world.Rules->Places[i].Check < 2) continue;
            ++checks;
            const bool glitch = !std::strcmp(world.Name(i), "GF Freestanding PoH");
            if (found.Has(i) == glitch) { std::printf("%s: %s\n", glitch ? "reached" : "out of reach", world.Name(i)); std::exit(1); }
        }
        CHECK(found.Won() && checks == (mq ? 1595 : 1367));
        // With the bow, two of the Water Temple's doors lead nowhere new.
        CHECK(std::popcount(CertainDoors(world)) == int(world.Rules->LockCount) - (mq ? 0 : 2));
        // Counted as the reference does, neither quest's own key layout passes.
        auto strict = world;
        strict.Settings[keys_in_place] = 0;
        CHECK(!Solve(strict).Won());
    }
}

static void Refusals() {
    for (bool mq : {false, true}) {
        const Logic::World game(mq);
        // Nowhere does time pass: neither day nor night comes, for anything which needs one
        std::vector<Region> still(game.Rules->Regions, game.Rules->Regions + game.Rules->RegionCount + 1);
        for (auto& region : still) region.Time = 0;
        auto rules = *game.Rules;
        rules.Regions = still.data();
        auto frozen = game;
        frozen.Rules = &rules;
        for (unsigned i = 0; i < game.Rules->PlaceCount; ++i)
            if (frozen.Holds[i] == Item::Suns_Song) frozen.Holds[i] = 0;
        CHECK(!Solve(frozen).Won() && !Gets(frozen, "Graveyard Dampe Gravedigging Tour"));
        CHECK(!Gets(frozen, "Song from Malon") && !Gets(frozen, "Market Treasure Chest Game Reward"));
        CHECK(Gets(frozen, "HC Zeldas Letter"));
        // The Sun's Song brings the night, but not the hour for Dampe
        frozen.Start[Item::Ocarina] = frozen.Start[Item::Suns_Song] = 1;
        CHECK(Gets(frozen, "Song from Malon") && !Gets(frozen, "Graveyard Dampe Gravedigging Tour"));
        // No way to the Master Sword: Link stays a child
        auto young = game;
        Block(young, "Temple of Time", "Beyond Door of Time");
        const auto child = Solve(young);
        CHECK(!child.Won() && child.Has(Spot(young, "Song from Ocarina of Time")));
        for (unsigned i = 1; i < young.Rules->RegionCount; ++i)
            CHECK(!child.Reached[AsAdult][i] || !std::strncmp(Names[young.Rules->Regions[i].Name], "Root", 4));
        // A tool behind itself, until Link starts with it
        const auto hold = [](Logic::World& world, const char* place, uint16_t item) { world.Holds[Spot(world, place)] = item; };
        auto self = game;
        hold(self, "KF Kokiri Sword Chest", 0);
        hold(self, mq ? "Deku Tree MQ Compass Chest" : "Deku Tree Compass Chest", Item::Kokiri_Sword);
        CHECK(!Solve(self).Won());
        self.Start[Item::Kokiri_Sword] = 1;
        CHECK(Solve(self).Won());
        // Two tools behind each other. One of the two is fine.
        auto ring = game;
        hold(ring, mq ? "Dodongos Cavern MQ Bomb Bag Chest" : "Dodongos Cavern Bomb Bag Chest", 0);
        hold(ring, mq ? "Jabu Jabus Belly MQ Boomerang Chest" : "Jabu Jabus Belly Boomerang Chest", Item::Bomb_Bag);
        CHECK(!Solve(ring).Won());
        ring.Start[Item::Bomb_Bag] = 1;
        hold(ring, mq ? "Dodongos Cavern MQ Bomb Bag Chest" : "Dodongos Cavern Bomb Bag Chest", Item::Boomerang);
        CHECK(Solve(ring).Won());
    }
    // Behind a Song of Time block, which the milestone search cannot see
    Logic::World log(true);
    log.Holds[Spot(log, "Deku Tree MQ Slingshot Chest")] = 0;
    log.Holds[Spot(log, "Deku Tree MQ After Spinning Log Chest")] = Item::Slingshot;
    CHECK(!Solve(log).Won());
    log.Start[Item::Slingshot] = 1;
    CHECK(Solve(log).Won());
    // With the Fire Temple's spare lock in place the first key can be wasted
    Logic::World lock(false);
    CHECK(Solve(lock).Has(Spot(lock, "Fire Temple Megaton Hammer Chest")));
    lock.Start[Item::Small_Key_Fire_Temple] = 0;
    CHECK(!Solve(lock).Has(Spot(lock, "Fire Temple Megaton Hammer Chest")));
}

// Each option opens something for a Link who owns nothing else.
static void Options() {
    struct Case { uint16_t Setting, Value; const char* Opens; std::vector<uint16_t> Own; bool Already; };
    const Case cases[] = {
        {open_forest, Value::open_forest_open, "HF Ocarina of Time Item", {Item::Kokiri_Emerald, Item::Goron_Ruby, Item::Zora_Sapphire}, false},
        {open_forest, Value::open_forest_open, "Kak Anju as Child", {}, false},
        {open_kakariko, Value::open_kakariko_open, "DMT Freestanding PoH", {Item::Slingshot, Item::Kokiri_Sword}, false},
        {open_door_of_time, Value::open_door_of_time_open, "Graveyard Dampe Race Hookshot Chest", {Item::Slingshot, Item::Kokiri_Sword}, false},
        {zora_fountain, Value::zora_fountain_open, "ZF Iceberg Freestanding PoH", {Item::Slingshot, Item::Kokiri_Sword, Item::Bomb_Bag,
            Item::Kokiri_Emerald, Item::Goron_Ruby, Item::Zora_Sapphire, Item::Ocarina, Item::Ocarina, Item::Song_of_Time, Item::Zeldas_Lullaby}, false},
        {starting_age, Value::starting_age_adult, "Graveyard Dampe Race Hookshot Chest", {}, false},
        {shortcuts_Deku_Tree, 1, "Deku Tree Queen Gohma Heart", {Item::Kokiri_Sword, Item::Slingshot}, true},
    };
    for (const auto& c : cases) {
        Logic::World world(false);
        // Shops, what enemies and plants drop and the Master Sword stay.
        for (unsigned i = 0; i < world.Rules->PlaceCount; ++i) {
            const char* item = Names[ItemNames[world.Holds[i]]];
            if (world.Rules->Places[i].Check != 1 && std::strncmp(item, "Buy ", 4) && !std::strstr(item, "Drop") &&
                std::strcmp(item, "Time Travel")) world.Holds[i] = 0;
        }
        for (auto item : c.Own) ++world.Start[item];
        const bool before = Gets(world, c.Opens);
        world.Settings[c.Setting] = c.Value;
        const bool after = Gets(world, c.Opens);
        if (!after || before != c.Already) {
            std::printf("%s, %s: before %d, after %d\n", SettingNames[c.Setting], c.Opens, before, after);
            std::exit(1);
        }
    }
}

// Players who open doors in any order they like. Whatever they do, the doors
// which the proof calls certain end up open.
static void Doors(unsigned worlds) {
    std::array<unsigned, 8> stuck{}, sound{};
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < stuck.size(); ++t) threads.emplace_back([&, t] {
        std::mt19937 dice(100 + t);
        const auto pick = [&](unsigned n) { return unsigned(dice() % n); };
        for (unsigned k = 0; k < worlds / stuck.size(); ++k) {
            Logic::World world(k & 1);
            const auto& map = *world.Rules;
            // What the chests hold changes places, so that a door may hide its own way in
            std::vector<unsigned> chests;
            for (unsigned i = 0; i < map.PlaceCount; ++i)
                if (map.Places[i].Check >> 24 == 1 && !std::strstr(Names[ItemNames[map.Places[i].Holds]], "Key")) chests.push_back(i);
            for (unsigned n = pick(3) * 12; n; --n) std::swap(world.Holds[chests[pick(unsigned(chests.size()))]], world.Holds[chests[pick(unsigned(chests.size()))]]);
            for (unsigned n = pick(2) * pick(14); n; --n) ++world.Start[1 + pick(Item::Count_ - 1)];
            for (const auto& lock : std::vector<Lock>(map.Locks, map.Locks + map.LockCount)) world.Start[lock.Key] = 0;
            if (world.Rules == &NormalMap) world.Start[Item::Small_Key_Fire_Temple] = 1;
            const uint32_t certain = CertainDoors(world), all = (1U << map.LockCount) - 1;
            // Opening doors later ends where a search with them open from the start does.
            const uint32_t some = dice() & all;
            Search late(world, some & dice());
            late.Unlock(some);
            const Search fresh(world, some);
            CHECK(late.Reached == fresh.Reached && late.Owned == fresh.Owned);
            for (unsigned player = 0; player < 6; ++player) {
                uint32_t open = 0;
                for (;;) {
                    const Search now(world, open);
                    std::vector<unsigned> can;
                    for (unsigned d = 0; d < map.LockCount; ++d) {
                        if (open & (1U << d)) continue;
                        unsigned used = 0;
                        for (unsigned e = 0; e < map.LockCount; ++e) used += (open >> e & 1) && map.Locks[e].Key == map.Locks[d].Key;
                        if (now.Owned[map.Locks[d].Key] > used && now.Near(map.Locks[d])) can.push_back(d);
                    }
                    if (can.empty()) break;
                    open |= 1U << can[pick(unsigned(can.size()))];
                }
                if (certain & ~open) { std::printf("a certain door stayed shut: %x of %x\n", certain & ~open, certain); std::exit(1); }
                stuck[t] += open != all;
                sound[t] += open == all;
            }
        }
    });
    for (auto& thread : threads) thread.join();
    unsigned a = 0, b = 0;
    for (unsigned t = 0; t < stuck.size(); ++t) { a += stuck[t]; b += sound[t]; }
    std::printf("%u players opened every door, %u could not. No certain door stayed shut.\n", b, a);
    CHECK(a && b);
}

// Seeds as the menu makes them. The proof refuses a Master Quest seed exactly
// when a tool lies behind the Song of Time block.
static void Seeds(unsigned count) {
    struct Case { unsigned Pool, Starter; uint64_t Extras; };
    const Case cases[] = {
        {DefaultPool, 0, 0}, {DefaultPool | DungeonGear, 0, 0}, {0x3dfffff, 0, 0},
        {Travel | MixedDoors | CrossDoors | DefaultPool | DungeonGear, 0, 0},
        {DefaultPool | DungeonGear, 0, S::Hammer.Set(0, 1)}, {DefaultPool | DungeonGear, 0, S::Hook.Set(0, 2)},
        {DefaultPool | DungeonGear, AllSongs & ~(1U << 10), S::Strength.Set(0, 3)},
        {DefaultPool | DungeonGear, 0, S::RandomCount.Set(S::RandomEnabled.Set(0, 1), 10)},
        {DefaultPool | DungeonGear, 0, 4ULL << S::DamageShift}
    };
    std::array<unsigned, 18> proved{}, refused{};
    std::vector<std::thread> threads;
    for (unsigned j = 0; j < proved.size(); ++j) threads.emplace_back([&, j] {
        const auto& c = cases[j / 2];
        for (unsigned k = 0; k < count; ++k) {
            const uint32_t seed = (k * 7919U + j * 104729U) % MaxSeed + 1;
            Layout layout{bool(j & 1), c.Pool, 0, c.Starter, c.Extras};
            Rewards items{};
            if (!Progression::Validate(layout, seed, items)) continue;
            CHECK(ResolveStarting(layout, seed));
            bool hidden = false;
            for (unsigned i = 0; i < layout.MainSize(); ++i)
                hidden |= layout.Mq && layout[i].Params == 0x5aa0 && Ability(items[i]) && !GrantedAtStart(layout.Extras, items[i]);
            if (hidden && (layout.Starter & 1U << 10)) continue;
            const bool good = Proves(layout, seed, items);
            // A code for a new game stands or falls with the proof, and a refused one changes nothing.
            const Layout rules{bool(j & 1), c.Pool, 0, c.Starter, c.Extras};
            Layout taken{rules.Mq, 1};
            uint32_t number = 0;
            Placement none;
            CHECK(good == !ImportCode(ShareCode(rules, seed), number, taken, none) && none.Empty());
            CHECK(number == (good ? seed : 0) && taken.Pool == (good ? rules.Pool : 1U));
            CHECK(!good || (taken.Starter == rules.Starter && taken.Extras == rules.Extras && !taken.Excluded));
            if (good == hidden) { std::printf("seed %u of case %u, %s: proved %d\n", seed, j / 2, j & 1 ? "MQ" : "Normal", good); std::exit(1); }
            ++(good ? proved : refused)[j];
        }
    });
    for (auto& thread : threads) thread.join();
    unsigned a = 0, b = 0;
    for (unsigned j = 0; j < proved.size(); ++j) { a += proved[j]; b += refused[j]; CHECK(proved[j] && !(j & 1 ? 0 : refused[j])); }
    const Layout layout{true, DefaultPool};
    Rewards items{};
    CHECK(Logic::Validate(layout, NextSeed(layout, 94), items) && NextSeed(layout, 94) != 94);
    std::printf("%u seeds proved, %u refused for a tool behind the Song of Time block.\n", a, b);
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--answer") return Answer();
    Vanilla();
    Refusals();
    Options();
    ::Doors(800);
    Seeds(40);
    std::printf("World rules passed.\n");
}
