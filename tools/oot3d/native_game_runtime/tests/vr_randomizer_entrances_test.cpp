// Shuffled ways: every choice gives a world which can be finished, ways stay in
// pairs and in their own pools, and a stored game reads back the same.
#include "../oot3d_vr_randomizer_plan.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <map>
#include <set>

using namespace Oot3dA32Window::Randomizer;
namespace O = Settings;

static Layout Game(bool mq) {
    Layout l{mq, 0};
    l.Rules = O::Defaults();
    return l;
}
static unsigned Group(const Logic::Doors& d, WayKind k) {
    switch (k) {
    case WayKind::ChildBoss: return 1;
    case WayKind::AdultBoss: case WayKind::SpecialBoss: return d.Bosses > 1 ? 1 : 2;
    case WayKind::Dungeon: case WayKind::DungeonSpecial: return 3;
    case WayKind::Interior: case WayKind::SpecialInterior: case WayKind::Hideout: return 4;
    case WayKind::Grotto: case WayKind::Grave: return 5;
    case WayKind::Overworld: return 6;
    default: return 0;
    }
}
static void Check(const char* name, const Layout& l, uint32_t seed) {
    const auto start = std::chrono::steady_clock::now();
    Placement items;
    Logic::World made(l.Mq);
    const bool good = Logic::Arrange(l, seed, items, &made);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("%s %s seed %u: %s, %zu turns, %.0f ms\n", l.Mq ? "MQ" : "Normal", name, seed, good ? "made" : "FAILED", items.Turns.size(), ms);
    if (!good) return;
    const auto doors = Logic::DoorsOf(l.Rules);
    std::map<unsigned, unsigned> as;
    for (const auto& t : items.Turns) as[t.Way] = t.As;
    const auto leads = [&](unsigned w) { return as.contains(w) ? as[w] : w; };
    std::set<unsigned> used;
    for (const auto& t : items.Turns) {
        const auto& a = Ways[t.Way];
        const auto& b = Ways[t.As];
        assert(!(a.FromScene && a.FromScene == b.ToScene && a.Kind != WayKind::BlueWarp));
        if (!Logic::OneWay(a.Kind)) {
            // The way back goes to where Link came from.
            assert(leads(Logic::WayBack(t.As)) == Logic::WayBack(t.Way));
            assert(Group(doors, a.Kind) == Group(doors, b.Kind) && used.insert(t.As).second);
            // Both are ways in or both are ways out, other than between two places outdoors.
            assert(a.Kind == WayKind::Overworld || t.Way % 2 == t.As % 2);
        }
    }
    Placement again;
    assert(Logic::Parse(Text(items), l.Mq, again) && again == items);
    const auto world = Logic::Restore(l, seed, items);
    assert(world.Holds == made.Holds && world.Leads == made.Leads);
    assert(Logic::Search(world).Won());
}

int main(int argc, char** argv) {
    const unsigned seeds = argc > 1 ? unsigned(std::atoi(argv[1])) : 2;
    const auto set = [](Layout l, std::initializer_list<std::pair<O::Field, unsigned>> list) {
        for (auto [f, v] : list) l.Rules.Set(f, v);
        return l;
    };
    for (bool mq : {false, true}) {
        // Every place has a land or a dungeon to be listed under.
        const auto& rules = mq ? Logic::MqMap : Logic::NormalMap;
        for (unsigned i = 0; i < rules.PlaceCount; ++i)
            if (rules.Places[i].Check) assert(*Logic::AreaNames[Logic::UsualAreas(mq)[rules.Places[i].Region]]);
        for (unsigned i = 0; i < Logic::WayCount; ++i) if (Ways[i].From) {
            const Logic::World world(mq);
            assert(Logic::WaysOf(world).Exit[i] != Logic::NoWay);
        }
        const auto game = Game(mq);
        for (uint32_t seed = 1; seed <= seeds; ++seed) {
            Check("nothing", game, seed);
            Check("simple interiors", set(game, {{O::Interiors, 1}}), seed);
            Check("all interiors", set(game, {{O::Interiors, 2}, {O::OpenForest, 1}}), seed);
            Check("interiors and hideout", set(game, {{O::Interiors, 1}, {O::HideoutDoors, 1}, {O::FortressHeart, 2}}), seed);
            Check("grottos", set(game, {{O::Grottos, 1}}), seed);
            Check("dungeons", set(game, {{O::DungeonDoors, 1}}), seed);
            Check("dungeons and Ganon, open forest", set(game, {{O::DungeonDoors, 2}, {O::OpenForest, 0}}), seed);
            Check("bosses by age", set(game, {{O::BossDoors, 1}}), seed);
            Check("all bosses and the tower", set(game, {{O::BossDoors, 2}, {O::TowerDoor, 1}}), seed);
            Check("overworld", set(game, {{O::OverworldDoors, 1}, {O::OpenForest, 0}}), seed);
            Check("river and owls", set(game, {{O::RiverExit, 1}, {O::OwlDrops, 1}}), seed);
            Check("warp songs", set(game, {{O::WarpSongs, 1}}), seed);
            auto spawns = set(game, {{O::OpenForest, 0}});
            spawns.Rules.Switch(O::Spawns, 0, true).Switch(O::Spawns, 1, true);
            Check("spawns", spawns, seed);
            Check("everything", set(spawns, {{O::Interiors, 2}, {O::HideoutDoors, 1}, {O::Grottos, 1}, {O::DungeonDoors, 2}, {O::BossDoors, 2},
                                             {O::TowerDoor, 1}, {O::OverworldDoors, 1}, {O::RiverExit, 1}, {O::OwlDrops, 1}, {O::WarpSongs, 1}}), seed);
        }
    }
    std::puts("Entrances passed.");
}
