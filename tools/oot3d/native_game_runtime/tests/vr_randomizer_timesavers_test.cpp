// The options which save time, without the game: what they set as a place is made, what
// they do around an actor's step and between two frames, and where ways lead instead.
#include "../oot3d_vr_randomizer_timesavers.h"
#include <cassert>
#include <cstdio>
#include <unordered_map>
using namespace Oot3dA32Window::Randomizer;
namespace O = Settings;
namespace T = Timesavers;

namespace {

constexpr uint32_t Save = 0x00587958, Play = 0x08000000, Link = 0x08010000, Actor = 0x08020000, Shot = 0x08030000, Fake = 0x08040000;

struct Bus {
    std::unordered_map<uint32_t, uint8_t> bytes;
    template<class V> bool Get(uint32_t at, V* value) const {
        uint32_t result = 0;
        for (unsigned i = 0; i < sizeof(V); ++i) if (const auto b = bytes.find(at + i); b != bytes.end()) result |= uint32_t(b->second) << (8 * i);
        *value = V(result);
        return true;
    }
    template<class V> bool Put(uint32_t at, V value) {
        for (unsigned i = 0; i < sizeof(V); ++i) bytes[at + i] = uint8_t(uint32_t(value) >> (8 * i));
        return true;
    }
    bool Read8(uint32_t at, uint8_t* v) const { return Get(at, v); }
    bool Read16(uint32_t at, uint16_t* v) const { return Get(at, v); }
    bool Read32(uint32_t at, uint32_t* v) const { return Get(at, v); }
    bool Write8(uint32_t at, uint8_t v) { return Put(at, v); }
    bool Write16(uint32_t at, uint16_t v) { return Put(at, v); }
    bool Write32(uint32_t at, uint32_t v) { return Put(at, v); }
    uint8_t Byte(uint32_t at) const { uint8_t v; Get(at, &v); return v; }
    uint16_t Half(uint32_t at) const { uint16_t v; Get(at, &v); return v; }
    uint32_t Word(uint32_t at) const { uint32_t v; Get(at, &v); return v; }
};

O::Values With(std::initializer_list<std::pair<O::Field, unsigned>> list) {
    auto v = O::Defaults();
    v.Set(O::FastChests, 0);
    for (const auto& [field, value] : list) v.Set(field, value);
    assert(v.Full());
    return v;
}

void Flags() {
    const auto load = [](const O::Values& rules, bool mq = false, uint32_t points = 0) {
        Bus bus;
        bus.Write32(Gates::PoePoints, points);
        Gates::OnLoad(bus, rules, 7, mq);
        return bus;
    };
    const auto plain = load(With({}));
    assert(!(plain.Half(Gates::EventFlags + 2) & 0x100) && !(plain.Half(Save + 0xf0e) & 0xf00) && !plain.Word(Gates::PoePoints));
    assert(load(With({{O::SkipRace, 1}})).Half(Gates::EventFlags + 2) & 0x100);
    const auto masks = load(With({{O::MaskQuest, 1}}));
    assert((masks.Half(Save + 0xf0e) & 0xf00) == 0xf00 && (masks.Half(Save + 0xefc) & 0xf000) == 0xf000);
    const auto beans = load(With({{O::PlantBeans, 1}}));
    unsigned planted = 0;
    for (const auto& soil : Gates::Beans) {
        const auto now = beans.Word(Gates::SceneFlags(soil.Scene, Gates::SwitchFlags));
        assert((now & soil.Switches) == soil.Switches);
        planted += unsigned(std::popcount(soil.Switches));
    }
    assert(planted == 10);
    assert((load(With({{O::RutoReady, 1}})).Half(Save + 0xf38) & 0x82) == 0x82);
    assert(!(load(With({{O::RutoReady, 1}}), true).Half(Save + 0xf38) & 0x82));
    const auto three = With({{O::Poes, 2}});        // The first choice is one
    assert(three.Amount(O::Poes) == 3 && load(three).Word(Gates::PoePoints) == 700 && load(three, false, 900).Word(Gates::PoePoints) == 900);
}

void Draws() {
    unsigned cuccos = 0, poes = 0;
    for (uint32_t seed = 1; seed <= 4000; ++seed) {
        const auto counts = O::CountsOf(With({{O::RandomCuccos, 1}, {O::RandomPoes, 1}}), seed);
        assert(counts.Cuccos <= 7 && counts.Poes >= 1 && counts.Poes <= 10);
        cuccos |= 1U << counts.Cuccos, poes |= 1U << counts.Poes;
        const auto one = O::CountsOf(With({{O::RandomPoes, 1}}), seed);
        assert(one.Poes == counts.Poes && one.Cuccos == 7);
    }
    assert(cuccos == 0xff && poes == 0x7fe);
    const auto empty = O::CountsOf({}, 5);
    assert(empty.Cuccos == 7 && empty.Poes == 10);
}

void Ways() {
    const auto both = With({{O::SkipTower, 1}, {O::SkipStealth, 1}});
    assert(T::Instead(both, 0x43f) == 0x517 && T::Instead(both, 0x7a) == 0x5f0 && T::Instead(both, 0xbb) == 0xbb);
    assert(T::Instead(With({}), 0x43f) == 0x43f && T::Instead({}, 0x7a) == 0x7a);
}

void Cuccos() {
    const auto count = [](unsigned have, unsigned goal) {
        Bus bus;
        bus.Write16(Actor + 0x858, uint16_t(have));
        T::CountCuccos(bus, Actor + 0x800, goal);
        return bus.Half(Actor + 0x858);
    };
    assert(count(0, 0) == 7 && count(2, 3) == 2 && count(3, 3) == 7 && count(5, 7) == 5 && count(7, 7) == 7);
}

void Chests() {
    using L = T::Look;
    for (unsigned kind = 0; kind < 16; ++kind) {
        const auto large = T::KindFor(kind, L::Large), small = T::KindFor(kind, L::Small), boss = T::KindFor(kind, L::BossKey);
        assert(T::KindFor(small, L::Large) == large && T::KindFor(large, L::Small) == small);
        if (kind >= 9 && kind <= 11) assert(large == kind && small == kind && boss == kind);
        assert(boss == (large == 0 ? 2U : large));
    }
    Bus bus;
    bus.Write16(Actor + 0x1c, 0x57a3);
    T::Dress(bus, Actor, L::Large);
    assert(bus.Half(Actor + 0x1c) == 0x07a3);
    T::Dress(bus, Actor, L::BossKey);
    assert(bus.Half(Actor + 0x1c) == 0x27a3);
}

void Actors() {
    T::Around in;
    in.Play = Play, in.Fake = Fake;
    const auto blue = With({{O::BlueArrows, 1}});
    // An ice arrow on red ice, through either shape. No other arrow does it.
    for (const uint32_t shape : {0x1c0U, 0x218U}) for (const uint16_t kind : {4, 3}) for (const bool on : {true, false}) {
        Bus bus;
        T::Steps steps;
        bus.Write8(Actor + shape + 0x11, 2);
        bus.Write32(Actor + shape + 8, Shot);
        bus.Write16(Shot, T::Arrow), bus.Write16(Shot + 0x1c, kind);
        steps.Before(bus, on ? blue : With({}), in, T::RedIce, Actor);
        const bool melts = on && kind == 4;
        uint16_t by = 0;
        bus.Read16(bus.Word(Actor + 0x1c8), &by);
        assert((by == T::BlueFire && (bus.Byte(Actor + 0x1d1) & 2)) == melts);
    }
    // Mud walls in Dodongo's Cavern alone
    for (const uint16_t scene : {1, 2}) for (const uint16_t params : {0x0000, 0x4000}) {
        Bus bus;
        T::Steps steps;
        in.Scene = scene;
        bus.Write16(Actor + 0x1c, params), bus.Write32(Actor + 0x1e4, 0x48);
        steps.Before(bus, blue, in, T::MudWall, Actor);
        assert(bus.Word(Actor + 0x1e4) == (scene == 1 && !params ? 0x1048U : 0x48U));
    }
    // Dampé gives what is still there, and both at once after a fast race.
    for (const bool won : {false, true}) for (const bool quick : {false, true}) for (const bool on : {false, true}) {
        Bus bus;
        T::Steps steps;
        in.RaceWon = won;
        bus.Write32(Actor + 0xb18, 0x00158c68), bus.Write16(Save + 0x1560, quick ? 55 : 70), bus.Write8(Actor + 0xb1c, 1);
        steps.Before(bus, With({{O::ShortGames, on}}), in, T::Racer, Actor);
        const bool both = on && quick && !won;
        assert(bus.Byte(Actor + 0xb1c) == (won || both) && (bus.Word(Play + 0x2240) == 0x10) == both);
    }
    // The ship, only while it sails
    Bus ship;
    T::Steps steps;
    const auto boat = With({{O::FastBoat, 1}});
    steps.Before(ship, boat, in, T::Ship, Actor);
    assert(!ship.Word(Actor + 0x6c));
    ship.Write32(Actor + 0x1bc, 0x003dfa20);
    steps.Before(ship, boat, in, T::Ship, Actor);
    assert(T::Number(ship, Actor + 0x6c) == 10.0F);
}

void Pierre() {
    constexpr uint32_t Mode = Play + 0x2b7e, Learned = Save + 0xefe;
    T::Around in;
    in.Play = Play;
    const auto out = [](Bus& bus) {
        bus.Write32(Play + 0x20ac, Link), bus.Write32(Link + 0x1714, 0x08000000), bus.Write16(Mode, 1);
    };
    for (const unsigned kind : {0U, 1U, 2U}) for (const bool learned : {false, true}) {
        Bus bus;
        T::Steps steps;
        const auto rules = With({{O::Scarecrow, kind}});
        steps.Before(bus, rules, in, T::PierreSpot, Actor);
        assert(!bus.Half(Mode));                        // The ocarina is put away.
        out(bus);
        bus.Write16(Learned, learned ? 0x1001 : 1);
        steps.Before(bus, rules, in, T::PierreSpot, Actor);
        const bool comes = kind == 2 || (kind == 1 && learned);
        assert((bus.Half(Mode) == 0xb) == comes && bool(bus.Half(Learned) & 0x1000) == (learned || comes));
        steps.After(bus, Actor + 4);                    // Someone else's step
        assert((bus.Half(Mode) == 0xb) == comes);
        steps.After(bus, Actor);
        assert(bus.Half(Mode) == 1 && bus.Half(Learned) == (learned ? 0x1001 : 1));
        if (!comes) continue;
        steps.Before(bus, rules, in, T::PierreSpot, Actor);
        bus.Write16(Mode, 4);                           // He came, and the game goes on from there.
        steps.After(bus, Actor);
        assert(bus.Half(Mode) == 4 && bus.Half(Learned) == (learned ? 0x1001 : 1));
    }
}

// A roll into a wall costs once, however long it bounces back.
void Bonks() {
    constexpr uint16_t costs[] = {0, 4, 8, 16, 32, 100};
    for (unsigned how = 0; how < 6; ++how) {
        Bus bus;
        T::Bonking bonking;
        const auto rules = With({{O::Bonks, how}});
        bus.Write16(Save + 0x44, 100), bus.Write32(Link + 0x1708, T::Bonking::Rolling);
        const auto step = [&](uint16_t bump) { bus.Write16(Link + 0x2238, bump), bonking.Update(bus, rules, Link); return bus.Half(Save + 0x44); };
        assert(step(0) == 100 && step(1) == 100 - costs[how] && step(1) == 100 - costs[how] && step(0) == 100 - costs[how]);
        bus.Write16(Save + 0x44, 6);
        assert(step(1) == (how ? how == 1 ? 2 : 0 : 6));
        // The same note means something else in his other actions.
        bus.Write16(Save + 0x44, 100), (void)step(0), bus.Write32(Link + 0x1708, 0x00349514);
        assert(step(1) == 100);
    }
}

void Wears() {
    constexpr uint32_t Table = 0x08050000, Mask = Link + 0x1b7;
    Bus bus;
    T::Wearing wearing;
    bus.Write32(0x0051b2f4, Table), bus.Write16(Table + 0x6e, 550), bus.Write32(Save + 4, 1);
    const auto rules = With({{O::FastHood, 1}, {O::KeepMasks, 1}});
    uint32_t seed = 1;
    const auto speed = [&](const O::Values& v) { wearing.Update(bus, v, seed, Link); return bus.Half(Table + 0x6e); };
    assert(speed(rules) == 550);
    bus.Write8(Mask, 4), bus.Write8(Save + 0x8c + 23, 0x27);
    assert(speed(rules) == 825 && speed(rules) == 825);
    bus.Write16(Table + 0x6e, 400);                     // Other boots
    assert(speed(rules) == 600);
    bus.Write8(Mask, 3);
    assert(speed(rules) == 400);
    bus.Write8(Mask, 4);
    assert(speed(rules) == 600);
    // To another place and back on, once Link stands there
    wearing.Arrive(), bus.Write8(Mask, 0);
    (void)speed(rules), (void)speed(rules);
    assert(!bus.Byte(Mask));
    assert(speed(rules) == 600 && bus.Byte(Mask) == 4);
    // One he took off by himself stays off, and so does one he no longer has.
    const auto move = [&] { wearing.Arrive(), bus.Write8(Mask, 0); for (int i = 0; i < 4; ++i) (void)speed(rules); };
    bus.Write8(Mask, 0), (void)speed(rules), move();
    assert(!bus.Byte(Mask));
    bus.Write8(Mask, 4), (void)speed(rules);
    bus.Write8(Save + 0x8c + 23, 0x2c), move();
    assert(!bus.Byte(Mask) && bus.Half(Table + 0x6e) == 400);
    // Another file begins without one.
    bus.Write8(Save + 0x8c + 23, 0x27), bus.Write8(Mask, 4), (void)speed(rules);
    seed = 2, move();
    assert(!bus.Byte(Mask));
}

} // namespace

int main() {
    Flags(), Draws(), Ways(), Cuccos(), Chests(), Actors(), Pierre(), Bonks(), Wears();
    std::puts("Timesavers passed.");
}
