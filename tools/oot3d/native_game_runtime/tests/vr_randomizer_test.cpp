// Standalone C++17 regression test, no executable game or save required.
#include "../oot3d_vr_randomizer_files.h"
#include "../oot3d_vr_randomizer_presets.h"
#include "../oot3d_vr_randomizer_code.h"
#include "../oot3d_vr_randomizer_routes.h"
#include <cassert>
#include <chrono>
#include <cstdio>
using namespace Oot3dA32Window::Randomizer;

// The general age and start preflight uses synthetic routes. The actual
// paired forest doors are checked separately against the scene command.
static void TestRoutes() {
    enum { Field, Town, Temple, House, Shop, Isolated, Count };
    Routes<Count, 2> graph{};
    graph.temple = Temple;
    graph.outside = {Field, Town};
    graph.inside = {House, Shop};
    graph.enter = graph.exit = {1, 0};
    for (auto& age : graph.ages) {
        age.paths[Field].set(Town);
        age.paths[Town].set(Field).set(Temple);
        age.paths[Temple].set(Town);
        age.start = House;
        age.saveWarp = Field;
        age.timePasses.set(Field);
        age.refills.set(Shop);
    }
    graph.ages[1].start = Temple;
    assert(graph.Safe());
    auto bad = graph;
    bad.exit[0] = 0;
    assert(!bad.Safe());
    bad = graph;
    bad.enter[0] = 0;
    assert(!bad.Safe());
    for (unsigned a : {0U, 1U}) {
        bad = graph;
        bad.ages[a].start = Isolated;
        assert(!bad.Safe());
        bad = graph;
        bad.ages[a].saveWarp = Isolated;
        assert(!bad.Safe());
        bad = graph;
        bad.ages[a].paths[Town].reset(Temple);
        assert(!bad.Safe());
        bad = graph;
        bad.ages[a].paths[Temple].reset();
        assert(!bad.Safe());
        bad = graph;
        bad.ages[a].timePasses.reset();
        assert(!bad.Safe());
        bad = graph;
        bad.ages[a].refills.reset();
        assert(!bad.Safe());
        bad = graph;
        bad.forbidden[a].set(Shop);
        assert(!bad.Safe());
    }
}

static void TestFiles() {
    namespace fs = std::filesystem;
    auto dir = fs::temp_directory_path() / ("vr-seed-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    assert(fs::create_directory(dir));
    Name name{65, 66};
    Files files;
    files.Open(dir);
    assert(files.Store(0, 123456, name, 255));
    assert(files.Store(3, 123456, name));
    Files loaded;
    loaded.Open(dir);
    assert(loaded[0].Matches(name) && loaded[0].Pool == 255 && loaded[0].Items == files[0].Items);
    assert(loaded[0].Unreadable(Name{65}) && !loaded[1].Unreadable(name));
    assert(loaded[3].Matches(name) && loaded[3].Items != loaded[0].Items);
    struct Memory {
        uint16_t scene = 85;
        std::array<uint16_t, 16> exits{};
        unsigned fail = 100;
        bool Write16(uint32_t at, uint16_t value) {
            if (at >= 0x40000) { doors.at((at - 0x40000) / 2) = value; return true; }
            const auto i = (at - 0x20000) / 2;
            if (fail == i) return false;
            exits.at(i) = value;
            return true;
        }
        // Only a full pool game takes things out of a room.
        bool Write32(uint32_t, uint32_t) { return false; }
        bool Write8(uint32_t, uint8_t) { return false; }
        uint8_t mq = 0;
        Name player;
        uint32_t live = 0, saved = 0;
        // The scene's doors at 0x40000: one to unlock, one with another lock, a
        // shutter with the same number and the first door again while it is there.
        std::array<uint16_t, 32> doors{0, 0, 9, 0, 0, 0, 0, 0x97, 0, 0, 9, 0, 0, 0, 0, 0x9d,
                                       0, 0, 0x2e, 0, 0, 0, 0, 0x97, 0, 0, 0xfff7, 0, 0, 0, 0, 0x97};
        bool Read8(uint32_t at, uint8_t* result) {
            if (at == 0x30001) { *result = 1; return true; }
            if (at == 0x10000 + 0x5b88) { *result = 4; return true; }
            assert(at == 0x587958 + 14);
            *result = mq;
            return true;
        }
        bool Read16(uint32_t at, uint16_t* result) {
            if (at == 0x10104) *result = scene;
            else if (at >= 0x40000 && at < 0x50000) *result = doors.at((at - 0x40000) / 2);
            else if (at >= 0x20000 && at < 0x20020) *result = exits.at((at - 0x20000) / 2);
            else *result = player.at((at - 0x587958 - 0x1c) / 2);
            return true;
        }
        bool Read32(uint32_t at, uint32_t* result) {
            *result = at == 0x10000 + 0x5b8c ? 0x40000 : at == 0x10000 + 0x2238 ? live : at == 0x587958 + 0xec + 28*40 ? saved : 0;
            return true;
        }
    } bus{85, {}, 100, 0, name};
    Adventures.Open(dir);
    auto tracker = ReadTracker(bus, 0x10000, 40);
    assert(tracker.Total == 19 && !tracker.Opened && tracker.Seed == 123456);
    bus.live = 1;
    tracker = ReadTracker(bus, 0x10000, 40);
    assert(tracker.Opened == 1 && tracker.Areas[1].Opened == 1);
    bus.live = 0;
    bus.saved = 1;
    assert(ReadTracker(bus, 0x10000, 0).Opened == 1);
    bus.mq = 1;
    tracker = ReadTracker(bus, 0x10000, 0);
    assert(tracker.Mq && tracker.Total == 14);
    bus.player[0]++;
    assert(!ReadTracker(bus, 0x10000, 0).Seed);
    bus.player = name;
    for (uint8_t mq : {0, 1}) {
        const int slot = mq ? 3 : 0;
        bus.mq = mq;
        for (auto door : ForestHouses) bus.exits[door.Index] = door.In;
        const auto original = bus.exits;
        ApplyExits(bus, 0x20000, 0x10000, 0);
        assert(bus.exits == original);
        assert(Adventures.Store(slot, 123456, name, AllOptions));
        Files reopened;
        reopened.Open(dir);
        assert(reopened[slot].Matches(name) && reopened[slot].Pool == AllOptions);
        const Layout world{mq != 0, AllOptions};
        assert(PoolSize(world) == 37U + mq);
        bus.saved = 0;
        const auto full = ReadTracker(bus, 0x10000, 85);
        assert(full.Total == world.Size());
        for (auto hint : full.Hints) assert(hint >= 0);
        auto checkRegion = [&](uint16_t scene, const auto& doors, const auto& plan) {
            bus.scene = scene;
            bus.exits.fill(0x5555);
            for (auto door : doors) bus.exits[door.Index] = door.In;
            auto expected = bus.exits;
            for (unsigned i = 0; i < doors.size(); ++i)
                expected[doors[i].Index] = doors[plan.Inside[i]].In;
            ApplyExits(bus, 0x20000, 0x10000, 0);
            assert(bus.exits == expected);
            for (unsigned i = 0; i < doors.size(); ++i) {
                const auto& room = doors[plan.Inside[i]];
                bus.scene = room.Scene;
                bus.exits.fill(0x5555);
                bus.exits[0] = room.Out;
                bus.exits[1] = room.Scene == 55 ? 0x5dc : 0x5d4;
                expected = bus.exits;
                expected[0] = doors[i].Out;
                ApplyExits(bus, 0x20000, 0x10000, 0);
                assert(bus.exits == expected);
            }
        };
        checkRegion(82, VillageHouses, PlanVillage(123456));
        checkRegion(99, RanchHouses, PlanRanch());
        for (unsigned i = 0; i < world.Size(); ++i) {
            const auto chest = world[i];
            bus.scene = chest.Scene;
            // One 16-byte En_Box record at file offset zero.
            bus.exits = {10, uint16_t(chest.X), uint16_t(chest.Y), uint16_t(chest.Z), 0, 0, 0, chest.Params};
            auto expected = bus.exits;
            ++bus.exits[3];
            ApplyRoom(bus, 0x20000, 0x10000, 0x30000);
            --bus.exits[3];
            assert(bus.exits == expected);
            ApplyRoom(bus, 0x20000, 0x10000, 0x30000);
            expected[7] = (chest.Params & 0xf01f) | (reopened[slot].Items[i] << 5);
            assert(bus.exits == expected);
        }
        // Only Normal's Fire Temple loses that one lock.
        auto unlocked = bus.doors;
        for (uint16_t scene : {3, 5, 4}) {
            bus.scene = scene;
            bus.exits.fill(0);
            ApplyRoom(bus, 0x20000, 0x10000, 0x30000);
            if (scene == 4 && !mq) unlocked[7] = 0x3f;
            assert(bus.doors == unlocked);
        }
        bus.doors[7] = 0x97;
        bus.scene = 85;
        bus.exits = original;
        const auto plan = PlanDoors(123456, Travel);
        bus.fail = 10;
        ApplyExits(bus, 0x20000, 0x10000, 0);
        if (plan.Inside[3] != 3) assert(bus.exits == original);
        bus.fail = 100;
        bus.exits = original;
        bus.exits[10] = 0xffff;
        ApplyExits(bus, 0x20000, 0x10000, 0);
        bus.exits[10] = original[10];
        assert(bus.exits == original);
        ApplyExits(bus, 0x20000, 0x10000, 0);
        const auto exterior = bus.exits;
        for (unsigned i = 0; i < ForestHouses.size(); ++i) {
            const auto room = ForestHouses[plan.Inside[i]];
            assert(exterior[ForestHouses[i].Index] == room.In);
            bus.scene = room.Scene;
            bus.exits.fill(room.Out);
            ApplyExits(bus, 0x20000, 0x10000, 0);
            assert(bus.exits[0] == ForestHouses[i].Out);
            assert(bus.exits[1] == (room.Scene == 52 ? ForestHouses[i].Out : room.Out));
        }
        bus.scene = 85;
        bus.exits.fill(0);
        for (unsigned extra : {0U, VillageDoors, RanchDoors, VillageDoors | RanchDoors}) {
            const unsigned pool = MixedDoors | extra | AdultStart;
            assert(Adventures.Store(slot, 123456, name, pool));
            const auto mixed = PlanMixed(123456, pool);
            for (unsigned i = 0; i < Interiors.size(); ++i) {
                bus.scene = Interiors[i].OutsideScene;
                bus.exits.fill(0);
                for (const auto& d : Interiors)
                    if (d.OutsideScene == bus.scene) bus.exits.at(d.Route.Index) = d.Route.In;
                ApplyExits(bus, 0x20000, 0x10000, 0);
                const auto& room = Interiors[mixed.Inside[i]].Route;
                assert(bus.exits.at(Interiors[i].Route.Index) == room.In);
                bus.scene = room.Scene;
                bus.exits.fill(0xffff);
                bus.exits[0] = room.Out;
                ApplyExits(bus, 0x20000, 0x10000, 0);
                assert(bus.exits[0] == Interiors[i].Route.Out && bus.exits[1] == 0xffff);
            }
        }
        const unsigned cross = Travel | MixedDoors | CrossDoors | RegionalStart | AdultStart;
        assert(Adventures.Store(slot, 123456, name, cross));
        Files crossRead;
        crossRead.Open(dir);
        assert(crossRead[slot].Matches(name) && crossRead[slot].Pool == cross);
        const auto combined = PlanHouses(123456, cross);
        for (unsigned i = 0; i < AllInteriors.size(); ++i) {
            const auto& from = AllInteriors[i];
            const auto& to = AllInteriors[combined.Inside[i]].Route;
            bus.scene = from.OutsideScene;
            bus.exits.fill(0xffff);
            for (auto d : AllInteriors)
                if (d.OutsideScene == bus.scene) bus.exits.at(d.Route.Index) = d.Route.In;
            ApplyExits(bus, 0x20000, 0x10000, 0);
            assert(bus.exits.at(from.Route.Index) == to.In);
            bus.scene = to.Scene;
            bus.exits.fill(0xffff);
            bus.exits[0] = to.Out;
            if (to.Scene == 52) bus.exits[1] = to.Out;
            ApplyExits(bus, 0x20000, 0x10000, 0);
            assert(bus.exits[0] == from.Route.Out);
            assert(bus.exits[1] == (to.Scene == 52 ? from.Route.Out : 0xffff));
        }
        // OQ7 PC traces from four fresh adult starts. Keep independent expected
        // exit IDs so a matching error in the planner and patcher cannot pass.
        struct RouteTrace {
            uint32_t seed;
            uint16_t outside, index, entrance, inside, originalReturn, spawn;
        };
        constexpr RouteTrace traces[] = {
            {123456, 87, 4, 0x2f9, 54, 0x42f, 0x3cc},
            {123455, 99, 5, 0x04f, 76, 0x378, 0x42f},
            {123453, 82, 6, 0x04f, 76, 0x378, 0x349},
            {123454, 82, 11, 0x04f, 76, 0x378, 0x4ee},
        };
        constexpr unsigned rules = 0x3dfffff;
        for (const auto& t : traces) {
            assert(Adventures.Store(slot, t.seed, name, rules));
            const auto start = StartPoint(t.seed, rules);
            assert(StartsAdult(t.seed, rules) && ReturnArea(start.scene));
            assert(start.scene == t.outside && start.entrance == t.spawn);
            bus.scene = t.outside;
            bus.exits.fill(0xffff);
            for (const auto& d : AllInteriors)
                if (d.OutsideScene == t.outside) bus.exits.at(d.Route.Index) = d.Route.In;
            ApplyExits(bus, 0x20000, 0x10000, 0);
            assert(bus.exits.at(t.index) == t.entrance);
            bus.scene = t.inside;
            bus.exits.fill(0xffff);
            bus.exits[0] = t.originalReturn;
            ApplyExits(bus, 0x20000, 0x10000, 0);
            assert(bus.exits[0] == t.spawn && bus.exits[1] == 0xffff);
        }
        assert(Adventures.Store(slot, 123456, name, world.Pool));
        bus.scene = 85;
        bus.exits.fill(0);
    }
    // A missing primary recovers the latest full settings, including updated
    // records, only for the matching slot and player. Erasing clears both.
    for (int slot : {0, 3}) {
        const auto file = dir / ("ocarinaquest_randomizer_" + std::to_string(slot) + ".txt");
        assert(fs::remove(file));
        Files recovered;
        recovered.Open(dir);
        assert(recovered[slot].Matches(name) && recovered[slot].Unreadable(Name{65}));
        assert(recovered[slot].Seed == 123456 && recovered[slot].Pool == AllOptions);
        assert(recovered[slot].Items == Adventures[slot].Items);
    }
    assert(loaded.Store(0, 0, {}));
    std::ofstream(dir / "ocarinaquest_randomizer_3.txt") << "OQ2 3 1234";
    Files again;
    again.Open(dir);
    assert(!again[0].Seed && again[3].Unreadable(name));
    assert(again.Store(3, 0, {}));
    // Old formats must reproduce the same items and routes and must never
    // interpret a new setting bit in a truncated or mismatched seed file.
    const auto checkFormat = [&](const char* record, unsigned expected) {
        const auto path = dir / "ocarinaquest_randomizer_0.txt";
        std::ofstream(path) << record << " 65 66 0 0 0 0 0 0\n";
        Files restored;
        restored.Open(dir);
        if (expected) {
            assert(restored[0].Matches(name) && restored[0].Pool == expected);
            Rewards expectedItems{};
            assert(Generate({false, expected}, 123456, expectedItems));
            assert(restored[0].Items == expectedItems);
        } else {
            assert(restored[0].Unreadable(name));
        }
        assert(fs::remove(path));
    };
    checkFormat("OQ1 0 123456", DefaultPool);
    checkFormat("OQ2 0 123456 1023", ItemsOnly);
    checkFormat("OQ3 0 123456 4095", ItemsOnly | ForestDoors | MoveHome);
    checkFormat("OQ4 0 123456 32767", AllOptions);
    checkFormat("OQ2 0 123456 1024", 0);
    checkFormat("OQ3 0 123456 4096", 0);
    checkFormat("OQ4 0 123456 32768", 0);
    checkFormat("OQ5 0 123456 2097151", OQ5Options);
    checkFormat("OQ5 0 123456 2097152", 0);
    checkFormat("OQ6 0 123456 2097152", RandomAge);
    checkFormat("OQ6 0 123456 6291456", 0);
    checkFormat("OQ6 0 123456 12582912", AdultStart | MixedDoors);
    checkFormat("OQ6 0 123456 20971520", 0);
    checkFormat("OQ7 0 123456 20971520", RegionalStart | AdultStart);
    checkFormat("OQ7 0 123456 16777216", 0);
    checkFormat("OQ7 0 123456 33554432", 0);
    for (int index : {0, 3}) {
        assert(Adventures.Store(index, 123456, name, OQ5Options));
        const auto prefix = dir / ("ocarinaquest_randomizer_" + std::to_string(index));
        assert(fs::remove(prefix.string() + ".txt"));
        assert(fs::remove(prefix.string() + ".bak"));
        Files lost;
        lost.Open(dir);
        assert(lost[index].Unreadable(name));
        assert(lost.Store(index, 0, {}));
        Files clean;
        clean.Open(dir);
        assert(!clean[index].Unreadable(name));
    }
    assert(fs::remove(dir));
}

// Use the production transition with a recording stand-in for native calls.
struct ReturnGame {
    static constexpr uint32_t save = 0x587958, play = 0x10000;
    std::array<uint16_t, 0x100> data{};
    uint32_t pending = 0, fail = 0;
    uint8_t ageOnLoad = 0, mq = 0, transition = 0;
    uint16_t scene = 85;
    bool accept = false, prepared = false;
    ReturnGame& Memory() { return *this; }
    bool Read32(uint32_t at, uint32_t* value) {
        if (at == 0x5043e0) *value = play;
        else if (at == 0x50bb58) *value = pending;
        else if (at == save + 0x14dc) *value = 1;
        else if (at == save + 0x14e4 || at == save + 4 || at == save + 0xbc) *value = 0;
        else return false;
        return true;
    }
    bool Read8(uint32_t at, uint8_t* value) {
        if (at == save + 14) *value = mq;
        else if (at == play + 0x100) *value = 3;
        else if (at == play + 0x101) *value = 2;
        else if (at == play + 0x5c00) *value = ageOnLoad;
        else if (at == play + 0x5c2d) *value = transition;
        else return false;
        return true;
    }
    bool Write8(uint32_t at, uint8_t value) {
        assert(at == play + 0x5c00);
        ageOnLoad = value;
        return true;
    }
    bool Read16(uint32_t at, uint16_t* value) {
        *value = at == play + 0x104 ? scene : data.at(at-save);
        return true;
    }
    bool Write16(uint32_t at, uint16_t value) {
        if (at == save + fail) return false;
        data.at(at-save) = value;
        return true;
    }
    bool InvokeFunctionWithResult(uint32_t pc, const std::array<uint32_t,3>& args, uint32_t,
                                  uint32_t* result, std::string*) {
        assert(pc == 0x3348e8 && args[0] == play && args[1] == 0xbb && args[2] == 20);
        *result = accept;
        return true;
    }
    bool InvokeFunction(uint32_t pc, const std::array<uint32_t,1>& args, uint32_t, std::string*) {
        assert(pc == 0x35da3c && args[0] == play && accept);
        return prepared = true;
    }
};

// The six numbered presets of earlier builds, as those wrote them
static void TestPresets() {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("vr-presets-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    assert(fs::create_directory(dir));
    const auto file = [&](bool mq, int i) { return dir / (std::string("ocarinaquest_preset_") + (mq ? "mq_" : "normal_") + std::to_string(i + 1) + ".txt"); };
    for (bool mq : {false, true})
        for (int i = 0; i < 6; ++i) {
            const unsigned pool = ItemsOnly | EnemyMask | TravelRules | RandomAge | SkipIntro | (unsigned(i) << TimeShift);
            const unsigned starter = MaxRupees | (1U << i) | (VanillaGuide << MapShift);
            std::ofstream(file(mq, i)) << "OQP1 " << mq << ' ' << i << ' ' << pool << ' ' << (1U << (i+mq)) << ' ' << starter << '\n';
        }
    for (bool mq : {false, true}) {
        Presets loaded;
        loaded.Open(dir, mq);
        assert(loaded.List().size() == 6);
        for (int i = 0; i < 6; ++i) {
            const auto& preset = loaded.List()[i];
            const auto& rules = preset.Rules;
            assert(preset.Readable && preset.Name == "Preset " + std::to_string(i + 1));
            assert(rules.Mq == mq && rules.Excluded == (1U << (i+mq)) && rules.Rules.Empty());
            assert(rules.Starter == (MaxRupees | (1U << i) | (VanillaGuide << MapShift)));
            assert(rules.Pool == (ItemsOnly | EnemyMask | TravelRules | RandomAge | SkipIntro | (unsigned(i) << TimeShift)));
        }
        while (!loaded.List().empty()) assert(loaded.Erase(0));
        assert(!loaded.Erase(0) && loaded.Save("x", {!mq, 127}) < 0 && loaded.Save("  ", {mq, 127}) < 0);
    }
    assert(fs::is_empty(dir));
    Presets presets;
    for (const auto* data : {"OQP2 0 0 127 0 0", "OQP1 1 0 127 0 0", "OQP1 0 1 127 0 0",
                             "OQP1 0 0 127 0", "OQP1 0 0 127 0 0 extra", "OQP1 0 0 127 65536 0"}) {
        std::ofstream(file(false, 0)) << data;
        presets.Open(dir, false);
        assert(presets.List().size() == 1 && !presets.List()[0].Readable);
    }
    // A folder in the place of the temporary file: the old preset stays.
    const int at = presets.Save("Mine", {false, ItemsOnly});
    assert(at >= 0);
    const auto path = presets.List()[unsigned(at)].File;
    auto tmp = path;
    tmp += ".tmp";
    assert(fs::create_directory(tmp) && !presets.Replace(unsigned(at), {false, DefaultPool}));
    presets.Open(dir, false);
    assert(presets.List()[unsigned(at)].Readable && presets.List()[unsigned(at)].Rules.Pool == ItemsOnly);
    fs::remove_all(dir);
}

static void TestOpening() {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("vr-start-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    assert(fs::create_directory(dir));
    Adventures.Open(dir);
    struct Game {
        uint32_t entrance = 0xbb, age = 1, movie = 0xfff1, mode = 0, slot = 1, fail = ~0U;
        uint16_t rupees = 2, equipment = 1, info = 0x80;
        uint16_t child = 0, button = 0xffff, worn = 0x1100;
        uint32_t quest = 0;
        uint8_t mq = 0;
        uint16_t clock = 123;
        uint32_t upgrades = 0;
        std::array<uint16_t, 5> inventory{0xffff, 0xffff, 0xffff, 0xffff, 0};
        Name player{65};
        bool Read32(uint32_t address, uint32_t* value) const {
            switch (address - 0x587958) {
                case 0: *value = entrance; break;
                case 4: *value = age; break;
                case 8: *value = movie; break;
                case 0xbc: *value = quest; break;
                case 0xb8: *value = upgrades; break;
                case 0x14e4: *value = mode; break;
                case 0x14dc: *value = slot; break;
                default: return false;
            }
            return true;
        }
        bool Read8(uint32_t address, uint8_t* value) const {
            if (address >= 0x53cb1c && address < 0x53cb24) {
                constexpr uint8_t shifts[] = {0,3,6,9,12,14,17,20};
                *value = shifts[address-0x53cb1c];
                return true;
            }
            *value = mq;
            return address == 0x587958 + 14;
        }
        std::array<uint16_t,256> other{};
        std::array<uint16_t,5> dungeon{0x101,0x101,0x101,0x101,0x101};
        bool Read16(uint32_t address, uint16_t* value) const {
            const unsigned offset = address - 0x587958;
            if (offset >= 0xc0 && offset < 0xca) { *value = dungeon.at((offset-0xc0)/2); return true; }
            if (address >= 0x53cbe4 && address < 0x53cc24) {
                constexpr uint16_t caps[] = {0,30,40,50, 0,20,30,40, 0,0,0,0, 0,0,0,0,
                                             0,0,0,0, 0,30,40,50, 0,10,20,30, 0,20,30,40};
                *value = caps[(address-0x53cbe4)/2];
            }
            else if (offset == 0x8c) *value = inventory[0];
            else if (offset == 0x90) *value = inventory[1];
            else if (offset == 0x96) *value = inventory[2];
            else if (offset == 0x9c) *value = inventory[3];
            else if (offset == 0xa6) *value = inventory[4];
            else if (offset == 0x0c) *value = clock;
            else if (offset == 0x48) *value = rupees;
            else if (offset == 0x5e) *value = child;
            else if (offset == 0x80) *value = button;
            else if (offset == 0x8a) *value = worn;
            else if (offset == 0xb6) *value = equipment;
            else if (offset == 0xf10) *value = info;
            else if (offset >= 0x42) *value = other.at(offset);
            else *value = player.at((offset - 0x1c) / 2);
            return true;
        }
        bool Write32(uint32_t address, uint32_t value) {
            const unsigned offset = address - 0x587958;
            if (offset == fail) return false;
            if (offset == 0xbc) { quest = value; return true; }
            if (offset == 0xb8) { upgrades = value; return true; }
            assert(offset == 0 || offset == 4 || offset == 8);
            (offset == 4 ? age : offset ? movie : entrance) = value;
            return true;
        }
        bool Write16(uint32_t address, uint16_t value) {
            const unsigned offset = address - 0x587958;
            if (offset == fail) return false;
            if (offset >= 0xc0 && offset < 0xca) { dungeon.at((offset-0xc0)/2) = value; return true; }
            if (offset == 0x0c) { clock = value; return true; }
            if (offset == 0x8c) { inventory[0] = value; return true; }
            if (offset == 0x90) { inventory[1] = value; return true; }
            if (offset == 0x96) { inventory[2] = value; return true; }
            if (offset == 0x9c) { inventory[3] = value; return true; }
            if (offset == 0xa6) { inventory[4] = value; return true; }
            if (offset == 0xf10) { info = value; return true; }
            if (offset == 0x5e) { child = value; return true; }
            if (offset == 0x80) { button = value; return true; }
            if (offset == 0x8a) { worn = value; return true; }
            if (offset != 0x48 && offset != 0xb6) { other.at(offset) = value; return true; }
            (offset == 0x48 ? rupees : equipment) = value;
            return true;
        }
    };
    for (unsigned seed = 1; seed <= 4; ++seed) {
        Game fresh;
        fresh.mq = seed % 2;
        const int slot = fresh.slot + fresh.mq * 3;
        // Exercise the full configuration including the long code
        // boundary, high bits and a non-empty inventory before the opening.
        {
            namespace S = Starting;
            const unsigned pool = ItemsOnly | DungeonGear | ExtraChests | AdultStart | RegionalStart;
            const unsigned flags = StarterMask | MaxRupees | (StartWithGuide << MapShift);
            uint64_t all = 0;
            for (auto item : S::Items) all = item.Set(all, item.maximum);
            assert(S::Valid(all) && !S::Valid(all | (1ULL << 40)));
            Layout noProgressionChests{bool(fresh.mq), pool, 0, flags, all};
            noProgressionChests.Excluded = Excludable(noProgressionChests);
            Rewards scratch{};
            assert(Progression::Validate(noProgressionChests, seed, scratch));
            noProgressionChests.Extras = 0;
            assert(!Progression::Validate(noProgressionChests, seed, scratch));
            assert(!S::Valid(S::Magic.Set(0,3)) && !S::Valid(S::Hearts.Set(0,18)));
            // Each mode must round-trip with a high inventory mask and keep
            // unrelated slots, healing, and scripted costs unchanged.
            assert(!S::Valid(5ULL << S::DamageShift));
            const uint64_t random = S::RandomCount.Set(S::TypeMask | S::RandomEnabled.Mask(), 3);
            auto config = random;
            constexpr int loss[] = {4,8,16,32,640};
            for (auto index : {1,2,3,4,0}) {
                assert(S::DamageIndex(config) == unsigned(index));
                Layout layout{bool(fresh.mq), pool, 0, MaxRupees, config};
                assert(Adventures.Store(slot, seed, fresh.player, pool, 0, MaxRupees, config));
                Files reload;
                reload.Open(dir);
                assert(reload[slot].Matches(fresh.player) && reload[slot].Extras == config);
                assert(S::DamageIndex(reload[slot].ForPlay(fresh.mq).Extras) == unsigned(index));
                Presets presets, readback;
                presets.Open(dir, fresh.mq);
                assert(presets.Save("p", layout) == 0);
                readback.Open(dir, fresh.mq);
                assert(readback.List()[0].Rules.Extras == config && readback.Erase(0));
                auto digits = ShareCode(layout, seed);
                Layout restored{bool(fresh.mq)};
                uint32_t replay = 0;
                assert(!ReadCode(digits, fresh.mq, replay, restored.Pool, &restored.Excluded,
                                   &restored.Starter, &restored.Extras));
                assert(restored.Extras == config && restored.Starter == MaxRupees && replay == seed);
                for (unsigned caller : {0x35d3a4U,0x35daf4U,0x3cf3b0U,0x4c023cU}) {
                    for (int change : {8,0,-8}) {
                        uint32_t delta = uint32_t(change);
                        ApplyDamage(fresh, caller, delta);
                        assert(int32_t(delta) == (change < 0 ? -loss[index] : change));
                    }
                    auto other = fresh;
                    other.player[0] += 1;
                    uint32_t delta = uint32_t(-8);
                    ApplyDamage(other, caller, delta);
                    assert(int32_t(delta) == -8);
                }
                uint32_t cost = uint32_t(-16);
                ApplyDamage(fresh, 0x49629c, cost);
                assert(int32_t(cost) == -16);
                config = S::NextDamage(config);
            }
            assert(config == random);
            struct Drop : Game {
                uint32_t param = 0;
                bool Read32(uint32_t at, uint32_t* out) const {
                    if (at != 0x700008) return Game::Read32(at, out);
                    *out = param;
                    return true;
                }
                bool Write32(uint32_t at, uint32_t value) {
                    assert(at == 0x700008);
                    param = value;
                    return true;
                }
            };
            for (uint64_t mode : {uint64_t(0), S::HeroMode, S::NextDamage(random) | S::HeroMode}) {
                assert(Adventures.Store(slot, seed, fresh.player, pool, 0, 0, mode));
                Files loaded;
                loaded.Open(dir);
                assert(loaded[slot].Matches(fresh.player) && loaded[slot].Extras == mode);
                auto code = ShareCode({bool(fresh.mq), pool, 0, 0, mode}, seed);
                Layout copy{bool(fresh.mq)};
                uint32_t replay = 0;
                assert(!ReadCode(code, fresh.mq, replay, copy.Pool, &copy.Excluded, &copy.Starter, &copy.Extras));
                assert(copy.Extras == mode && copy.Pool == pool);
                Drop drop{fresh};
                for (unsigned lr : {0x353628U,0x36e04cU,0x37486cU,0x3749b8U,0x3e2778U,0x15912cU}) {
                    for (unsigned type = 0; type <= 0x19; ++type) {
                        drop.param = 0x8200U | type;
                        ApplyHeroMode(drop, lr, 0x700000);
                        assert(drop.param == ((mode && type == 3 && lr != 0x15912cU) ? 0x8200U : 0x8200U | type));
                    }
                }
                ++drop.player[0];
                drop.param = 3;
                ApplyHeroMode(drop, 0x353628, 0x700000);
                assert(drop.param == 3);
            }
            // Opening the same file after a restart must reproduce the
            // grants, while the preset retains the original draw rules.
            for (unsigned types = 0; types < 64; ++types) {
                const auto extras = S::RandomCount.Set(S::RandomEnabled.Mask() |
                    (uint64_t(types) << S::TypeShift), 10);
                Layout resolved{bool(fresh.mq), pool, 0, 0, extras};
                assert(ResolveStarting(resolved, seed));
                auto actual = fresh, expected = fresh;
                assert(Adventures.Store(slot, seed, fresh.player, pool, 0, 0, extras));
                Files saved;
                saved.Open(dir);
                assert(saved[slot].Extras == extras && saved[slot].Matches(fresh.player));
                const auto loaded = saved[slot].ForPlay(fresh.mq);
                assert(loaded.Extras == resolved.Extras && loaded.Pool == resolved.Pool &&
                       loaded.Starter == resolved.Starter);
                ApplyOpening(actual);
                assert(Adventures.Store(slot, seed, fresh.player, resolved.Pool, 0, resolved.Starter, resolved.Extras));
                ApplyOpening(expected);
                assert(actual.age == 0 && expected.age == 0);
                assert(actual.inventory == expected.inventory && actual.other == expected.other &&
                       actual.quest == expected.quest && actual.upgrades == expected.upgrades &&
                       actual.equipment == expected.equipment && actual.rupees == expected.rupees);
            }
            for (unsigned hp = 3; hp <= 20; ++hp) {
                auto game = fresh;
                const auto extras = S::Hearts.Set(all, hp-3);
                const Layout world{bool(fresh.mq), pool, 2, flags, extras};
                const auto code = ShareCode(world, seed);
                unsigned rules = 0, excluded = 0, grant = 0;
                uint32_t replay = 0;
                uint64_t selected = 0;
                assert(code.size() == LoadoutDigits && code.front() == '0');
                assert(!ReadCode(code, fresh.mq, replay, rules, &excluded, &grant, &selected));
                assert(rules == pool && excluded == 2 && grant == flags && replay == seed && selected == extras);
                assert(ReadCode(code, fresh.mq, replay, rules, &excluded, &grant));
                assert(!ReadCode(ShareCode({bool(fresh.mq)}, seed), fresh.mq, replay, rules, &excluded, &grant, &selected));
                assert(selected == 0);
                Presets first, next;
                first.Open(dir, fresh.mq);
                assert(first.Save("p", world) == 0);
                next.Open(dir, fresh.mq);
                assert(next.List()[0].Readable && next.List()[0].Rules.Extras == extras);
                assert(next.Erase(0));
                assert(Adventures.Store(slot, seed, game.player, pool, 2, flags, extras));
                Files saved;
                saved.Open(dir);
                assert(saved[slot].Extras == extras && saved[slot].Matches(game.player));
                unsigned replaced = 0;
                for (unsigned i = 0; i < world.Size(); ++i) {
                    const auto item = saved[slot].Items[i];
                    const auto actual = (Replace(world, saved[slot].Items, world[i]) >> 5) & 127;
                    if (Ability(item)) { assert(actual == 0x4c); ++replaced; }
                    else assert(actual == item);
                }
                assert(replaced == 8);
                game.other[0x42] = game.other[0x44] = 48;
                game.other[0xe6] = 0xfa;
                game.other[0x52] = 0xaa00;
                for (auto fail : {0xa4U,0x46U,0x52U,0xe6U,0xb8U,0x94U,0xaeU,0xb4U,0U}) {
                    auto copy = game;
                    copy.fail = fail;
                    ApplyOpening(copy);
                    assert(copy.other == game.other && game.dungeon == copy.dungeon && game.inventory == copy.inventory);
                    assert(copy.equipment == game.equipment && copy.rupees == game.rupees && !copy.upgrades && !copy.quest);
                }
                ApplyOpening(game);
                assert(game.other[0x42] == 16*hp && game.other[0x44] == 16*hp);
                assert(game.other[0x46] == 0x6002 && game.other[0x4e] == 1 && game.other[0x50] == 0x101);
                assert(game.other[0x52] == 0xaa01 && game.other[0x4a] == 8 && game.other[0xe6] == 0x14fa);
                assert(game.rupees == 500 && game.upgrades == 0x36e4db && game.other[0xa4] == 0x4645);
                assert((game.inventory == std::array<uint16_t,5>{0x0100,0x0504,0x0d0c,0x1312,0x281e}));
                assert(game.other[0x8e] == 0x0302 && game.other[0x92] == 0x0806 && game.other[0x94] == 0x0b09);
                assert(game.other[0x98] == 0x0f0e && game.other[0x9a] == 0x1110);
                assert(game.other[0xa8] == 0x3228 && game.other[0xac] == 50 && game.other[0xae] == 20 && game.other[0xb4] == 10);
                game.other[0x44] = 1;
                ApplyOpening(game);
                assert(game.other[0x44] == 1);
            }
        }
        for (unsigned m = 0; m < 4; ++m) for (unsigned k = 0; k < 4; ++k) {
            const unsigned opts = StarterMask | MaxRupees | (m << MapShift) | (k << CompassShift);
            const unsigned pool = ItemsOnly | DungeonGear | ExtraChests | AdultStart | RegionalStart | StartShield |
                                  (5U << TimeShift) | Travel | MixedDoors | CrossDoors;
            const Layout world{bool(fresh.mq), pool, 1, opts};
            Rewards items{};
            assert(Progression::Validate(world, seed, items));
            for (unsigned i = world.GuideStart(); i < world.SupplyStart(); i += 2) {
                const auto a = items[i], b = items[i+1];
                assert((a == 0x41 || b == 0x41) == (m == OwnDungeon || m == VanillaGuide));
                assert((a == 0x40 || b == 0x40) == (k == OwnDungeon || k == VanillaGuide));
                if (m == VanillaGuide) assert(a == 0x41);
                if (k == VanillaGuide) assert(b == 0x40);
            }
            const auto code = ShareCode(world, seed);
            unsigned rules = 0, excluded = 0, grant = 0;
            uint32_t replay = 0;
            assert(code.size() == InventoryDigits && code.front() == '9');
            assert(!ReadCode(code, fresh.mq, replay, rules, &excluded, &grant));
            assert(rules == pool && excluded == 1 && grant == opts && replay == seed);
            assert(Adventures.Store(slot, seed, fresh.player, pool, 1, opts));
            Files saved;
            saved.Open(dir);
            assert(saved[slot].Starter == opts && saved[slot].Items == items);
            auto game = fresh;
            game.fail = 0;
            ApplyOpening(game);
            assert(game.dungeon == fresh.dungeon && game.rupees == fresh.rupees);
            game = fresh;
            ApplyOpening(game);
            assert(game.rupees == 99);
            for (unsigned wallet = 1; wallet <= 2; ++wallet) {
                game.upgrades = (game.upgrades & ~0x3000U) | (wallet << 12);
                Wallet.Update(game);
                assert(game.rupees == (wallet == 1 ? 200 : 500));
                game.rupees = 3;
                Wallet.Update(game);
                assert(game.rupees == 3);
                ApplyOpening(game);
                Wallet.Update(game);
                assert(game.rupees == 3);
            }
            for (auto pair : game.dungeon)
                assert(pair == 0x101 * (1 + (m == StartWithGuide ? 4 : 0) + (k == StartWithGuide ? 2 : 0)));
            game = fresh;
            Wallet.Begin(game);
            game.player[0]++;
            game.upgrades |= 0x1000;
            Wallet.Update(game);
            assert(game.rupees == fresh.rupees);
        }
        for (unsigned starter = 1; starter <= Consumables; starter <<= 1) {
            const auto code = ShareCode({bool(fresh.mq), DefaultPool, 1, starter}, seed);
            unsigned pool = 0, excluded = 0, grant = 0;
            uint32_t replay = 0;
            assert(code.size() == InventoryDigits && !ReadCode(code, fresh.mq, replay, pool, &excluded, &grant));
            assert(pool == DefaultPool && excluded == 1 && grant == starter && replay == seed);
            assert(!ReadCode(ShareCode({bool(fresh.mq)}, seed), fresh.mq, replay, pool, &excluded, &grant));
            assert(!grant && !excluded);
        }
        {
            auto game = fresh;
            game.quest = 0x40000002U;
            const unsigned pool = DefaultPool | AdultStart | RegionalStart | StartShield | StartRupees | (5U << TimeShift);
            assert(Adventures.Store(slot, seed, game.player, pool, 1, StarterMask));
            Files check;
            check.Open(dir);
            assert(check[slot].Matches(game.player) && check[slot].Starter == StarterMask);
            for (unsigned fail : {0xbcU, 0x90U, 0x96U, 0x9cU, 0xa6U, 0xb8U, 0U}) {
                auto rollback = game;
                rollback.fail = fail;
                ApplyOpening(rollback);
                assert(rollback.inventory == game.inventory && rollback.quest == game.quest && !rollback.upgrades);
                assert(rollback.age == 1 && rollback.equipment == game.equipment && rollback.clock == game.clock);
            }
            ApplyOpening(game);
            assert(game.quest == 0x4023ffc2 && game.equipment == 0x4673 && game.upgrades == 0x120000);
            assert((game.inventory == std::array<uint16_t,5>{0x0100,0x0504,0x0d0c,0x1312,0x140a}));
            assert(Adventures.Store(slot, seed, fresh.player, 0, 0, 1U << 19));
            game = fresh;
            ApplyOpening(game);
            assert(game.inventory[1] == 0x05ff && !game.quest && !game.upgrades);
        }
        for (unsigned i = 0; i < std::size(Times); ++i) {
            auto game = fresh;
            const unsigned pool = DefaultPool | (i << TimeShift) | EnemyMask;
            assert(Adventures.Store(slot, seed, game.player, pool, 1));
            Files check;
            check.Open(dir);
            assert(check[slot].Matches(game.player) && check[slot].Excluded == 1 && check[slot].Pool == pool);
            assert(!Ability(check[slot].Items[0]));
            uint32_t imported = 0;
            unsigned options = 0, excluded = 0;
            const auto code = ShareCode({bool(game.mq), pool, 1}, seed);
            assert(code.size() == ExtendedDigits && !ReadCode(code, game.mq, imported, options, &excluded));
            assert(imported == seed && options == pool && excluded == 1);
            for (unsigned pos = 0; pos < code.size(); ++pos) {
                auto typo = code;
                typo[pos] = typo[pos] == '9' ? '0' : char(typo[pos] + 1);
                assert(ReadCode(typo, game.mq, imported, options, &excluded));
                assert(imported == seed && options == pool && excluded == 1);
            }
            assert(!ReadCode(ShareCode({bool(game.mq)}, seed), game.mq, imported, options, &excluded));
            assert(!excluded && options == DefaultPool);
            Rewards rewards{};
            assert(!Generate({bool(game.mq), pool, 31}, seed, rewards));
            assert(!Generate({bool(game.mq), pool, 1U << 14}, seed, rewards));
            assert(!Generate({bool(game.mq), pool & ~1U, 1}, seed, rewards));
            game.fail = 8;
            ApplyOpening(game);
            assert(game.clock == fresh.clock && game.movie == fresh.movie);
            game = fresh;
            ApplyOpening(game);
            assert(game.clock == (i ? OpeningTime(seed, pool).minutes * 65536U / 1440U : fresh.clock));
            assert(game.movie == (i ? 0 : fresh.movie));
            game.clock = 789;
            ApplyOpening(game);
            assert(game.clock == 789);
        }
        assert(Adventures.Store(slot, seed, fresh.player, OQ5Options | AdultStart | RegionalStart));
        auto regional = fresh;
        ApplyOpening(regional);
        assert(regional.age == 0 && regional.movie == 0 && regional.entrance == Interiors[seed-1].Route.Out);
        assert(Adventures.Store(slot, seed, fresh.player, OQ5Options));
        for (unsigned failed : {0x48U, 0xb6U, 8U, 0xf10U, 0U}) {
            auto game = fresh;
            game.fail = failed;
            ApplyOpening(game);
            assert(game.movie == 0xfff1 && game.entrance == 0xbb && game.rupees == 2 && game.equipment == 1);
            assert(game.info == 0x80);
        }
        for (int condition = 0; condition < 6; ++condition) {
            auto game = fresh;
            if (condition == 0) game.slot = 0;
            if (condition == 1) game.player[0] = 66;
            if (condition == 2) game.age = 0;
            if (condition == 3) game.mode = 1;
            if (condition == 4) game.movie = 0;
            if (condition == 5) game.entrance = 0x211;
            const auto before = game;
            ApplyOpening(game);
            assert(game.movie == before.movie && game.entrance == before.entrance &&
                   game.rupees == 2 && game.equipment == 1);
        }
        ApplyOpening(fresh);
        assert(fresh.movie == 0 && fresh.entrance == ForestHouses[seed - 1].Out &&
               fresh.rupees == 50 && fresh.equipment == 0x11 && fresh.info == 0x81);
        fresh.rupees = 0;
        fresh.entrance = 0xbb;
        ApplyOpening(fresh);
        assert(fresh.rupees == 0 && fresh.entrance == 0xbb);
        assert(Adventures.Store(slot, seed, fresh.player, OQ5Options | AdultStart | MixedDoors));
        ReturnGame active;
        active.mq = fresh.mq;
        active.data[0x1c] = 65;
        active.data[0x80] = 0x0b3c;
        active.data[0x8a] = 0x3322;
        active.data[0xb6] = 0x7737;
        active.data[0x8c] = 0x0304;
        active.data[0xec] = 0x4321;
        const auto initial = active.data;
        assert(!ReturnToChild(active) && active.data == initial && !active.ageOnLoad && !active.prepared);
        active.accept = true;
        active.pending = 1;
        assert(!ReturnToChild(active) && active.data == initial);
        active.pending = 0;
        active.transition = 20;
        assert(!ReturnToChild(active) && active.data == initial);
        active.transition = 0;
        active.scene = 3;
        assert(!ReturnToChild(active) && active.data == initial);
        active.scene = 67;
        for (unsigned offset : {0x80U, 0x82U, 0x84U, 0x86U, 0x88U, 0x8aU, 0xb6U}) {
            active.fail = offset;
            assert(!ReturnToChild(active) && active.data == initial && !active.ageOnLoad);
        }
        active.fail = 0;
        assert(ReturnToChild(active) && active.prepared && active.ageOnLoad == 1);
        assert(active.data[0x80] == 0xffff && active.data[0x8a] == 0x1100 && active.data[0xb6] == 0x7735);
        assert(active.data[0x8c] == 0x0304 && active.data[0xec] == 0x4321);
        for (unsigned failed : {0x48U, 0xb6U, 0xf10U, 0x80U, 0x8aU, 4U, 8U, 0U, ~0U}) {
            Game game;
            game.mq = fresh.mq;
            game.fail = failed;
            ApplyOpening(game);
            if (failed != ~0U) {
                assert(game.movie == 0xfff1 && game.entrance == 0xbb && game.rupees == 2 && game.equipment == 1);
                assert(game.age == 1 && game.info == 0x80 && !game.child && game.worn == 0x1100 && game.button == 0xffff);
                continue;
            }
            assert(!game.age && !game.movie && !game.child && game.worn == 0x1102 && game.button == 0xff3c);
            assert(CanReturnAsChild(game));
            game.quest = 0x20;
            assert(!CanReturnAsChild(game));
            game.quest = 0;
            game.age = 1;
            game.entrance = 0xbb;
            ApplyOpening(game);
            assert(game.age == 1 && !CanReturnAsChild(game));
        }
        assert(Adventures.Store(slot, 0, {}));
    }
    // Only the folder of the named presets is left
    fs::remove(dir / "randomizer_presets");
    assert(fs::remove(dir));
}

static void TestExtended() {
    unsigned count[2]{};
    for (auto enemy : Encounters) {
        ++count[enemy.Mq];
        bool changed = false;
        for (unsigned seed = 1; seed <= 128; ++seed) {
            const auto result = Variant(seed, enemy);
            assert(result == Variant(seed, enemy));
            if (enemy.Id == 0x1af) assert(result == 0xff00 || result == 0xff01);
            else assert(result >= 2 && result <= 4);
            changed |= result != enemy.Params;
        }
        assert(changed);
        enemy.Count = 0;
        assert(Variant(12, enemy) == enemy.Params);
    }
    assert(count[0] == 34 && count[1] == 32);
    for (bool mq : {false, true}) {
        Layout world{mq, OQ5Options};
        assert(world.Size() == 48);
        uint32_t seed = 0;
        unsigned options = 0;
        auto code = ShareCode(world, 123456);
        assert(ReadCode(code, !mq, seed, options) && !seed && !options);
        assert(!ReadCode(code, mq, seed, options) && seed == 123456 && options == OQ5Options);
        for (unsigned i = 0; i < CodeDigits; ++i) {
            auto corrupt = code;
            corrupt[i] = code[i] == '9' ? '0' : code[i] + 1;
            assert(ReadCode(corrupt, mq, seed, options));
            assert(seed == 123456 && options == OQ5Options);
        }
        for (unsigned s = 1; s <= 32768; ++s) {
            Rewards items{}, legacy{};
            assert(Generate(world, s, items) && Reachable(world, items));
            assert(Generate({mq, OQ4Options}, s, legacy));
            assert(std::equal(items.begin(), items.begin() + world.SupplyStart(), legacy.begin()));
            bool shuffled = false;
            for (unsigned i = world.SupplyStart(); i < world.Size(); ++i) {
                shuffled |= items[i] != world[i].Item();
                assert(((Replace(world, items, world[i]) >> 5) & 127) == items[i]);
            }
            assert(shuffled);
        }
    }
}

int main() {
    TestExtended();
    TestPresets();
    TestOpening();
    unsigned adultSeeds = 0;
    for (unsigned seed = 1; seed <= MaxSeed; ++seed) {
        adultSeeds += StartsAdult(seed, RandomAge);
        assert(!StartsAdult(seed, OQ5Options) && StartsAdult(seed, AdultStart));
        for (unsigned extra : {0U, VillageDoors, RanchDoors, VillageDoors | RanchDoors}) {
            const auto plan = PlanMixed(seed, MixedDoors | extra);
            assert(plan.Valid());
            const unsigned expected = 15U | ((extra & VillageDoors) ? 16U : 0U) | ((extra & RanchDoors) ? 32U : 0U);
            unsigned visited = 0, at = 0;
            do {
                assert(!(visited & (1U << at)));
                visited |= 1U << at;
                assert(plan.Outside(plan.Inside[at]) == at);
                at = plan.Inside[at];
            } while (at);
            assert(visited == expected);
            for (unsigned i = 0; i < Interiors.size(); ++i)
                if (!(visited & (1U << i))) assert(plan.Inside[i] == i);
        }
        for (unsigned options : {ForestDoors, MoveHome, Travel}) {
            const auto plan = PlanDoors(seed, options);
            assert(plan.Valid());
            assert((plan.Inside[4] != 4) == bool(options & MoveHome));
            assert(plan.Inside != ForestPlan{}.Inside);
        }
    }
    assert(adultSeeds > 490000 && adultSeeds < 510000);
    for (bool mq : {false, true}) {
        for (unsigned seed : {1U, 2U, 123456U, MaxSeed}) {
            Rewards baseline{}, actual{};
            assert(Generate({mq, OQ5Options}, seed, baseline));
            assert(!Generate({mq, AgeMask}, seed, actual));
            for (unsigned options : {RandomAge, AdultStart, MixedDoors, RandomAge | MixedDoors, AdultStart | MixedDoors}) {
                const Layout w{mq, OQ5Options | options};
                assert(Generate(w, seed, actual) && actual == baseline && Reachable(w, actual));
                const auto code = ShareCode(w, seed);
                uint32_t number = 0;
                unsigned pool = 0;
                assert(code.size() == 16 && code[0] == '2');
                assert(ReadCode(code, !mq, number, pool));
                assert(!ReadCode(code, mq, number, pool) && number == seed && pool == w.Pool);
            }
        }
    }
    for (unsigned rank = 1; rank <= 23; ++rank) {
        unsigned seen = 0;
        for (unsigned n = 0; n < 4; ++n)
            seen |= 1U << PlanDoors(rank + 23*n, Travel).Outside(4);
        assert(seen == 15);
    }
    for (unsigned seed = 1; seed <= 5; ++seed) {
        auto plan = PlanVillage(seed);
        assert(plan.Valid() && plan.Inside != DoorPlan<3>{}.Inside);
        for (unsigned j = 1; j < seed; ++j) assert(plan.Inside != PlanVillage(j).Inside);
    }
    static_assert(PlanRanch().Valid() && PlanRanch().Inside[0] == 1);
    TestRoutes();
    TestFiles();
    for (bool mq : {false, true}) {
        Layout w{mq};
        Rewards r{};
        assert(!Generate(w, 0, r) && !Generate(w, MaxSeed + 1, r));
        for (unsigned i = 0; i < w.Size(); ++i) r[i] = w[i].Item();
        assert(!Reachable(w, r)); // Unshuffled sling is behind our stricter tree gate.
        for (unsigned seed = 1; seed <= MaxSeed; ++seed) {
            assert(Generate(w, seed, r) && Reachable(w, r));
            if (seed > 1000) continue;
            Rewards again{};
            assert(Generate(w, seed, again) && again == r);
            for (unsigned i = 0; i < w.Size(); ++i) {
                auto chest = w[i];
                auto p = Replace(w, r, chest);
                assert((p & 0xf01f) == (chest.Params & 0xf01f) && ((p >> 5) & 127) == r[i]);
                ++chest.Z;
                assert(Replace(w, r, chest) == chest.Params);
                if (Ability(r[i])) {
                    auto bad = r;
                    std::swap(bad[i], bad[w.Size() - 1]);
                    assert(!Reachable(w, bad));
                }
            }
        }
        // Exhaust all 24 possible gear placements, including bow locks.
        const Layout gear{mq, DungeonGear};
        assert(Generate(gear, 1, r));
        auto start = r.begin() + gear.MainSize();
        std::sort(start, start + 4);
        unsigned legal = 0;
        do {
            const bool valid = start[0] == Bow || start[3] == Bow;
            assert(Reachable(gear, r) == valid);
            if (valid) ++legal;
        } while (std::next_permutation(start, start + 4));
        assert(legal == 12);
        std::array<Rewards, 11> seen{};
        for (unsigned i = 0; i < seen.size(); ++i) {
            assert(Generate(gear, i+1, seen[i]) && Reachable(gear, seen[i]));
            unsigned changes = 0;
            for (unsigned j = gear.MainSize(); j < gear.GuideStart(); ++j)
                changes += seen[i][j] != gear[j].Item();
            assert(changes >= 2);
            for (unsigned j = 0; j < i; ++j) assert(seen[i] != seen[j]);
        }
        for (unsigned pool = 0; pool <= AllOptions; ++pool) {
            const Layout custom{mq, pool};
            for (unsigned seed : {1U, 50U, 123456U, MaxSeed}) {
                if (!Generate(custom, seed, r)) {
                    // Three rupee checks in Mido's house guarantee a legal placement.
                    // A pool of e.g. just slingshot and guides cannot move the sling.
                    assert(!(pool & 64));
                    assert(!(pool & (Travel | DungeonGear | AllGuides)) || (pool & 14));
                    continue;
                }
                assert(Reachable(custom, r));
                for (unsigned i = custom.GuideStart(); i < custom.Size(); i += 2) {
                    const auto a = custom[i], b = custom[i+1];
                    assert(a.Scene == b.Scene && a.Item() == 0x41 && b.Item() == 0x40);
                    assert(pool & (a.Scene < 3 ? ShuffleGuides : a.Scene < 8 ? TempleGuides : SideGuides));
                    assert(r[i] != r[i+1] && r[i] + r[i+1] == 0x81);
                }
                unsigned changed = 0;
                for (unsigned i = 0; i < custom.Size(); ++i) {
                    if (!(Group(custom[i].Item()) & pool)) assert(custom[i].Item() == r[i]);
                    if (custom[i].Item() != r[i]) ++changed;
                }
                assert(changed >= 2 || (pool & Travel));
            }
        }
        assert(Generate(w, 123456, r));
        constexpr uint8_t normal[] = {0x05,0x32,0x27,0x29,0x06,0x48,0x48,0x4d,0x48,0x4e,0x4d,0x4c,0x48};
        constexpr uint8_t master[] = {0x27,0x05,0x4c,0x48,0x06,0x4d,0x55,0x32,0x4d,0x4d,0x29,0x48,0x29,0x29};
        assert(std::equal(r.begin(), r.begin() + w.Size(), mq ? master : normal));
        std::printf("%s %u validated seeds. 123456:", mq ? "MQ" : "Normal", MaxSeed);
        for (unsigned i = 0; i < w.Size(); ++i) std::printf(" %02x", unsigned(r[i]));
        std::puts("");
    }
}
