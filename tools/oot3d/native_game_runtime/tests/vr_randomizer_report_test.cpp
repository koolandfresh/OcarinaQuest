// The report must describe the same seed the game plays, and say why one fails.
#include "../oot3d_vr_randomizer_report.h"
#include "../oot3d_vr_randomizer_menu.h"
#include <atomic>
#include <cassert>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <thread>
using namespace Oot3dA32Window::Randomizer;
using namespace Oot3dA32Window::Randomizer::Report;
namespace P = Progression;
namespace S = Starting;

static void CheckSeed(const Layout& rules, uint32_t seed) {
    Rewards items{}, validated{};
    const bool routed = P::Validate(rules, seed, validated), valid = Oot3dA32Window::Randomizer::Logic::Validate(rules, seed, validated);
    const auto verdict = Diagnose(rules, seed);
    assert(bool(verdict) == valid);
    assert(valid == verdict.Detail.empty());
    assert((routed && !valid) == (verdict.Why == Reason::Unproven));
    if (!valid) return;
    assert(Generate(rules, seed, items) && items == validated);
    auto world = rules;
    assert(ResolveStarting(world, seed));
    std::set<uint32_t> ids;
    const auto result = P::Explore(world, seed, items, P::BuildWorld(world, seed));
    for (unsigned i = 0; i < world.Size(); ++i) {
        const auto* entry = FindLocation(world.Mq, world[i]);
        assert(entry && ids.insert(entry->Id()).second);
        assert(std::strcmp(Item(items[i]), "Unknown item") && items[i] && result.sphere[i]);
        const auto give = Awarded(world, items, i);
        assert(give == (GrantedAtStart(world.Extras, items[i]) ? 0x4c : items[i]));
        if (!Shuffled(world, i)) assert(items[i] == world[i].Item());
        if (i < world.MainSize() && (world.Excluded & (1U << i))) assert(!Ability(give));
    }
    // The playthrough alone wins as well, and nothing in it is spare.
    if (seed % 16 == 0) {
        const Proof proof(world, seed, items);
        const auto stops = Playthrough(proof.World, proof.Found, proof.Doors);
        assert(!stops.empty());
        for (std::size_t skip = 0; skip <= stops.size(); ++skip) {
            auto bare = proof.World;
            for (unsigned i = 0; i < bare.Rules->PlaceCount; ++i) if (bare.Rules->Places[i].Check != 1) bare.Holds[i] = 0;
            for (std::size_t i = 0; i < stops.size(); ++i) if (i != skip) bare.Holds[stops[i].Place] = proof.World.Holds[stops[i].Place];
            assert(Oot3dA32Window::Randomizer::Logic::Search(bare, proof.Doors).Won() == (skip == stops.size()));
        }
    }
    // Replaying only the trace, with every other tool taken away, still wins.
    const auto win = Trace(world, seed, items, P::BuildWorld(world, seed));
    assert(win.Route.Has(P::Ending));
    auto route = P::BuildWorld(world, seed);
    route.unavailable = ~win.Events;
    auto kept = items;
    for (unsigned i = 0; i < world.Size(); ++i)
        if (Ability(kept[i]) && std::find(win.Checks.begin(), win.Checks.end(), i) == win.Checks.end()) kept[i] = 0x4c;
    assert(P::Explore(world, seed, kept, route).Has(P::Ending));
    // Each story step in it is needed.
    for (unsigned e = 0; e < P::Ending; ++e) {
        const auto flag = P::Flag(P::Event(e));
        if (!(win.Events & flag) || !win.Route.when[e]) continue;
        auto less = route;
        less.unavailable |= flag;
        assert(!P::Explore(world, seed, kept, less).Has(P::Ending));
    }
}

static std::map<std::string, std::string> Snapshot(const std::filesystem::path& folder) {
    std::map<std::string, std::string> result;
    for (const auto& file : std::filesystem::directory_iterator(folder)) {
        std::ifstream in(file.path(), std::ios::binary);
        result[file.path().filename().string()] = {std::istreambuf_iterator<char>(in), {}};
    }
    return result;
}

int main() {
    constexpr unsigned Full = ItemsOnly | DungeonGear | ExtraChests;
    std::atomic<unsigned> seeds = 0, next = 0;
    std::vector<std::thread> threads;
    const unsigned workers = std::clamp(std::thread::hardware_concurrency() / 2, 1U, 8U);
    for (unsigned t = 0; t < workers; ++t) threads.emplace_back([&] {
        for (unsigned k; (k = next++) < 1200;) {
            const bool mq = k >= 600;
            const uint32_t seed = k % 600 + 1;
            const unsigned pools[] = {DefaultPool, ItemsOnly, Full, OQ5Options, OQ6Options & ~AdultStart, 0x3dfffff, Full & ~1U, Full | TravelRules};
            CheckSeed({mq, pools[seed % 8]}, seed);
            CheckSeed({mq, Full, 1U << (seed % Layout{mq}.MainSize()), (seed % 16) << MapShift,
                       S::RandomCount.Set(S::RandomEnabled.Mask(), seed % 11)}, seed);
            // Arbitrary bits, so refused rules are compared as well.
            const unsigned noise = seed * 0x9e3779b9U;
            CheckSeed({mq, noise & PlayableOptions, (noise >> 7) & 0xffff, seed % 5 ? 0U : (noise & SettingsMask)}, seed);
            seeds += 3;
        }
    });
    for (auto& thread : threads) thread.join();

    // The four recorded playtests. Entrance, shuffled room and way back.
    struct Example { bool mq; uint32_t seed; uint16_t start, door, room, back; };
    constexpr Example examples[] = {
        {false, 123456, 0x3cc, 0x043, 0x2f9, 0x3cc}, {true, 123455, 0x42f, 0x2f9, 0x04f, 0x42f},
        {false, 123453, 0x349, 0x2fd, 0x04f, 0x349}, {true, 123454, 0x4ee, 0x550, 0x04f, 0x4ee}
    };
    for (const auto& x : examples) {
        const Layout world{x.mq, 0x3dfffff};
        CheckSeed(world, x.seed);
        assert(StartPoint(x.seed, world.Pool).entrance == x.start);
        const auto text = Write(world, x.seed);
        assert(text.find("\"proof\": {\"ending\": true") != std::string::npos && text.find("\"playthrough\": [\n") != std::string::npos);
        assert(text == Write(world, x.seed) && text.find("\"valid\": true") != std::string::npos);
        assert(text.find(Text("\"vanilla\": \"%04X\", \"entrance\": \"%04X\"", x.door, x.room)) != std::string::npos);
        const auto returns = text.find("\"returns\"");
        const auto houses = PlanHouses(x.seed, world.Pool);
        unsigned k = 0;
        while (AllInteriors[k].Route.In != x.room) ++k;
        assert(AllInteriors[houses.Outside(k)].Route.Out == x.back);
        assert(text.find(Text("\"vanilla\": \"%04X\", \"entrance\": \"%04X\"", AllInteriors[k].Route.Out, x.back), returns) != std::string::npos);
    }

    for (bool mq : {false, true}) {
        const uint32_t seed = 123456;
        const Layout world{mq, OQ5Options | AdultStart | MixedDoors};
        const auto route = P::BuildWorld(world, seed);
        Rewards items{};
        assert(P::Validate(world, seed, items) && Diagnose(world, seed, items, route));
        const auto why = [&](const Rewards& r, const World& w) { return Diagnose(world, seed, r, w); };
        // Bow behind its own gate in Fire and in the Well, but not in Forest or Ice.
        for (unsigned spot = 0; spot < 4; ++spot) {
            auto moved = items;
            auto first = moved.begin() + world.MainSize();
            std::iter_swap(std::find(first, first + 4, Bow), first + spot);
            const auto v = why(moved, route);
            const bool locked = spot == 1 || spot == 2;
            assert(locked ? v.Why == Reason::LockedTool && v.Detail.find("The Bow is in") == 0 : bool(v));
        }
        auto bad = route;
        bad.houses.Inside[5] = bad.houses.Inside[6];
        assert(why(items, bad).Why == Reason::BadReturn);
        bad = route;
        bad.allowReturn = false;
        assert(why(items, bad).Why == Reason::NoStart);
        bad = route;
        bad.unavailable = P::Flag(P::Trials);
        auto v = why(items, bad);
        assert(v.Why == Reason::NoEnding && v.Detail.find("Ganon's trials") != std::string::npos);
        bad = route;
        --bad.keys[0];
        assert(why(items, bad).Why == Reason::NoEnding);
        auto broken = items;
        broken[0] = 0;
        assert(why(broken, route).Why == Reason::Unassigned);
        broken = items;
        broken[world.Size() - 1] = 0x55;
        assert(why(broken, route).Why == Reason::ItemBalance);
        auto excluded = world;
        unsigned at = 0;
        while (items[at] != Sling) ++at;
        excluded.Excluded = 1U << at;
        assert(Diagnose(excluded, seed, items, route).Why == Reason::Excluded);
        assert(Diagnose({mq, Full}, 0).Why == Reason::Seed);
        assert(Diagnose({mq, Full | RegionalStart}, 1).Why == Reason::Options);
        assert(Diagnose({mq, DefaultPool & ~1U, 1}, 1).Why == Reason::Exclusions);
        assert(Diagnose({mq, 1}, 1).Why == Reason::NothingShuffled);
        // One forest chest cannot hold both tools which the first dungeon needs.
        const auto crowded = Diagnose({mq, 1 | 2}, 1);
        assert(crowded.Why == Reason::Placement && crowded.Detail.find("Needed before Deku Tree: Kokiri Sword, Slingshot. The pool has 2 such tools but only 1 open") == 0);
        assert(!P::Validate({mq, 1 | 2}, 1, items));
        // A tool behind the Song of Time block in Master Quest's Deku Tree, seed 94
        if (mq) {
            const auto stuck = Diagnose({mq, DefaultPool}, 94);
            assert(P::Validate({mq, DefaultPool}, 94, items) && stuck.Why == Reason::Unproven);
            assert(stuck.Detail.find("Deku Tree MQ After Spinning Log Chest") != std::string::npos);
        }
        const auto refused = Write({mq, Full | RegionalStart}, 1);
        assert(refused.find("\"valid\": false") != std::string::npos && refused.find("\"reason\": \"options\"") != std::string::npos);
        assert(refused.find("\"locations\"") == std::string::npos);
    }

    // Old and new records open for a report without any change on disk.
    const auto folder = std::filesystem::current_path() / "report_saves";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directory(folder);
    const char* old[] = {"OQ1 0 123456 82 105 99 104 0 0 0 0\n", "OQ4 3 123456 32767 82 105 99 104 0 0 0 0\n"};
    std::ofstream(folder / "ocarinaquest_randomizer_0.txt", std::ios::binary) << old[0];
    std::ofstream(folder / "ocarinaquest_randomizer_3.txt", std::ios::binary) << old[1];
    Name name{'R'};
    Files writer;
    writer.Open(folder);
    assert(writer.Store(1, 123453, name, 0x3dfffff));
    assert(writer.Store(4, 7, name, Full, 2, 0, S::HeroMode));
    const auto before = Snapshot(folder);
    assert(before.size() == 8);
    Files reader;
    reader.Open(folder);
    for (int slot : {0, 1, 3, 4}) {
        const auto& file = reader[slot];
        assert(file.Seed && !file.Broken);
        const Layout world{slot >= 3, file.Pool, file.Excluded, file.Starter, file.Extras};
        Rewards items{};
        assert(Generate(world, file.Seed, items) && items == file.Items);
        assert(Write(world, file.Seed).find("\"valid\": true") != std::string::npos);
    }
    assert(Snapshot(folder) == before);
    std::filesystem::remove_all(folder);
    // The full item pool: prices, ways and goals as the game has them
    for (const bool mq : {false, true}) {
        namespace O = Settings;
        auto l = Pages::NewGame(mq);
        l.Rules.Set(O::Shops, 4), l.Rules.Set(O::OverworldDoors, 1), l.Rules.Set(O::Bridge, 2);
        Pages::Settle(l);
        Placement items;
        const uint32_t seed = Logic::Roll(l, 77, items);
        assert(seed);
        const auto text = Write(l, seed, &items);
        const auto count = [&](const char* what) {
            unsigned n = 0;
            for (auto at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) ++n;
            return n;
        };
        assert(count("\"valid\": true") == 1 && count("\"ending\": true") == 1);
        assert(count("\"price\": ") == 64 && count("\"arrivesFrom\": ") == items.Turns.size() && items.Turns.size() > 20);
        assert(count("\"goals\": {\"bridge\": ") == 1 && count("\"sphere\": 0}") == 0);
        assert(std::count(text.begin(), text.end(), '{') == std::count(text.begin(), text.end(), '}'));
    }
    std::printf("Verified reports for %u rule sets, %u locations and %u failure reasons.\n", seeds.load(),
                unsigned(std::size(Locations)), unsigned(std::size(ReasonNames)) - 1);
}
