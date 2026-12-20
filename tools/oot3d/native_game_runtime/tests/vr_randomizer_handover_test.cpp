// The full item pool in play, without the game: every check hands over what lies there
// once, and the trade items that Link owns are kept beside the one he carries.
#undef NDEBUG
#include "../oot3d_vr_randomizer_hints.h"
#include "../oot3d_vr_randomizer_menu.h"
#include "../oot3d_vr_randomizer_rooms.h"
#include "../oot3d_vr_randomizer_travel.h"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <future>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
// What the things look like is the hand-over's own business. The test looks over its shoulder.
#define private public
#include "../oot3d_vr_randomizer_handover.h"
#undef private
using namespace Oot3dA32Window::Randomizer;
namespace O = Settings;

namespace {

constexpr uint32_t Save = 0x00587958, Play = 0x08000000, Link = 0x08010000, Giver = 0x08020000;

struct Bus {
    std::unordered_map<uint32_t, uint8_t> bytes;
    template<class T> bool Get(uint32_t at, T* value) const {
        uint32_t result = 0;
        for (unsigned i = 0; i < sizeof(T); ++i) if (const auto b = bytes.find(at + i); b != bytes.end()) result |= uint32_t(b->second) << (8 * i);
        *value = T(result);
        return true;
    }
    template<class T> bool Put(uint32_t at, T value) {
        for (unsigned i = 0; i < sizeof(T); ++i) bytes[at + i] = uint8_t(uint32_t(value) >> (8 * i));
        return true;
    }
    bool Read8(uint32_t at, uint8_t* v) const { return Get(at, v); }
    bool Read16(uint32_t at, uint16_t* v) const { return Get(at, v); }
    bool Read32(uint32_t at, uint32_t* v) const { return Get(at, v); }
    bool Write8(uint32_t at, uint8_t v) { return Put(at, v); }
    bool Write16(uint32_t at, uint16_t v) { return Put(at, v); }
    bool Write32(uint32_t at, uint32_t v) { return Put(at, v); }
    uint8_t Byte(uint32_t at) const { uint8_t v; Get(at, &v); return v; }
    uint32_t Word(uint32_t at) const { uint32_t v; Get(at, &v); return v; }
};

constexpr Name Who{'L', 'i', 'n', 'k'};

Bus NewBus(bool mq) {
    Bus bus;
    for (unsigned i = 0; i < 26; ++i) bus.Write8(Save + 0x8c + i, 0xff);
    for (unsigned i = 0; i < 4; ++i) bus.Write8(Save + 0x81 + i, 0xff), bus.Write8(Save + 0x85 + i, 0xff);
    for (unsigned i = 0; i < Who.size(); ++i) bus.Write16(Save + 0x1c + 2 * i, Who[i]);
    bus.Write16(Save + 0x42, 0x30);
    bus.Write8(Save + 14, mq);
    bus.Write16(Link, 0);
    return bus;
}

void Play1(Layout l, uint32_t seed) {
    Adventure a{seed, Who, l.Pool};
    a.Excluded = l.Excluded, a.Starter = l.Starter, a.Extras = l.Extras, a.Rules = l.Rules, a.Shut = l.Shut;
    assert(Logic::Accept(l, seed, a.Placed));
    static const bool open = [] {
        std::filesystem::create_directories("handover_saves");
        Adventures.Open("handover_saves");
        return true;
    }();
    assert(open && Adventures.Store(l.Mq ? 3 : 0, a));
    Hands.Forget();
}

// What the game itself would say and store at a check
struct Asked { uint16_t Actor; int Id; uint16_t Scene; uint16_t Params; };
bool Ask(const Location& at, Bus& bus, Asked& q) {
    q = {0x100, at.Flag, at.Scene, 0};
    switch (at.Kind) {
    case ChestSource: q.Actor = ChestActor, q.Id = -0x4c; bus.Write16(Giver + 0x1c, at.Flag); return true;
    case FreestandingSource: q.Actor = ItemActor, q.Id = 0x4c; bus.Write16(Giver + 0x1a8, at.Flag); return true;
    case BossHeartSource: q.Actor = BossHeartActor; return true;
    case MaskSource: q.Actor = 0x3d; return true;
    case GiftSource:
        // These are named by something else than the item. Tried one by one below.
        if (at.Scene == 84 || (at.Scene == 91 && at.Flag == 118) || (at.Scene == 87 && at.Flag == 0x15)) return false;
        if (at.Scene == 62) q.Actor = 0x1a2;
        if (at.Scene == 80) bus.Write16(Giver + 0x1c, at.Flag == 0x46 ? 3 : 0);
        return at.Flag < 0x7e;
    default: return false;
    }
}

void Checks(bool mq) {
    auto l = Pages::NewGame(mq);
    for (auto f : {O::Tokensanity, O::ShuffleSongs}) l.Rules.Set(f, 1);
    Play1(l, 77);
    const auto& game = Adventures[mq ? 3 : 0];
    const auto& map = mq ? Logic::MqMap : Logic::NormalMap;
    unsigned offered = 0, given = 0, others = 0, missed = 0;
    for (unsigned i = 0; i < game.Placed.Entries.size(); ++i) {
        const auto& entry = game.Placed.Entries[i];
        const auto place = Logic::PlaceCoded(map, entry.Place);
        assert(place < Logic::MaxPlaces);
        const Location* check = nullptr;
        for (const auto& at : Locations) if (at.Id() == map.Places[place].Check) check = &at;
        assert(check);
        Bus bus = NewBus(mq);
        Hands.Forget();
        assert(Hands.Full(bus));
        const uint32_t word = Gates::SceneFlags(1 + i / 32, Gates::SpareFlags);
        Asked ask;
        uint32_t item = 0;
        if (Ask(*check, bus, ask)) {
            bus.Write16(Play + 0x104, ask.Scene);
            bus.Write16(Giver, ask.Actor);
            uint32_t id = uint32_t(ask.Id);
            const bool chest = ask.Id < 0;
            Hands.Offer(bus, Giver, Play, id);
            const int now = chest ? -int(id) : int(id);
            assert(now > 0 && now <= 0x7d);
            // Player takes it and the game shows it
            bus.Write32(Link + 0x12b0, Giver);
            bus.Write8(Link + 0x12ac, uint8_t(id));
            Hands.Take(bus, Link, Play);
            if (!Hands.Present(Giver)) std::fprintf(stderr, "not offered: %s (%d, scene %d)\n", check->Name, ask.Id, ask.Scene);
            if (!Hands.Present(Giver)) { ++missed; continue; }
            item = 0x77;
            (void)Hands.Store(bus, 0x2bc1dc, Play, Link, item);
            ++offered;
            // Once only. What is bought or won again stays the game's own.
            id = uint32_t(ask.Id);
            Hands.Offer(bus, Giver, Play, id);
            if (!chest) assert(id == BlueRupee || id == uint32_t(ask.Id));
        } else {
            uint32_t back = 1, actor = Giver;
            int native = -1;
            if (check->Kind == SongSource) native = 0x5a + check->Flag - 32;
            if (check->Kind == RewardSource) {
                constexpr uint8_t boss[] = {8, 9, 10, 11, 12, 4, 5, 6, 7};
                for (unsigned k = 0; k < 9; ++k) if (boss[k] == check->Flag) native = 0x66 + int(k);
            }
            if (check->Kind == TokenSource) native = 0x71, back = 0x3ad274, bus.Write16(Giver + 0x1c, uint16_t(check->Scene << 8 | check->Flag));
            if (native < 0) { ++others; continue; }
            item = uint32_t(native);
            (void)Hands.Store(bus, back, Play, actor, item);
            uint32_t again = uint32_t(native);
            assert(!Hands.Store(bus, back, Play, actor, again));
            ++given;
        }
        if (!(bus.Word(word) >> (i % 32) & 1U)) std::fprintf(stderr, "not kept: %s\n", check->Name);
        assert(bus.Word(word) >> (i % 32) & 1U);
    }
    std::printf("%s: %u offered, %u given in scenes, %u by other ways.\n", mq ? "Master Quest" : "Normal", offered, given, others);
    assert(!missed && offered > 150 && given > 10 && others < 40);
}

void Trades() {
    constexpr uint32_t Child = Save + 0x8c + 23, Adult = Save + 0x8c + 22;
    auto l = Pages::NewGame(false);
    for (unsigned i = 0; i < O::Rows[O::ChildTrades].Count; ++i) l.Rules.Switch(O::ChildTrades, i, true);
    l.Rules.Set(O::AdultTradeShuffle, 1);
    Pages::Settle(l);
    Play1(l, 5);
    Bus bus = NewBus(false);
    assert(Hands.Full(bus) && !Hands.Owned(bus, 23) && !Hands.Next(bus, 23));
    // Found one after the other: the last is carried and none is lost
    bus.Write8(Save + 0x82, 0xff);
    for (uint8_t item : {0x23, 0x26, 0x2b}) bus.Write8(Child, item), Hands.Trading(bus);
    assert(Hands.Owned(bus, 23) == (1U << 2 | 1U << 5 | 1U << 10) && bus.Byte(Child) == 0x2b);
    bus.Write8(Save + 0x82, 0x2b), bus.Write8(Save + 0x86, 23);
    assert(Hands.Next(bus, 23) && bus.Byte(Child) == 0x23 && bus.Byte(Save + 0x82) == 0x23);
    assert(Hands.Next(bus, 23) && bus.Byte(Child) == 0x26);
    // Sold, until he carries another
    uint32_t item = 0x2c;
    assert(Hands.Store(bus, 1, Play, Giver, item) && item == 0x2c);
    bus.Write8(Child, 0x2c), Hands.Trading(bus);
    assert(Hands.Owned(bus, 23) == (1U << 2 | 1U << 10) && bus.Byte(Child) == 0x2c);
    // The salesman still hears of it
    bus.Write16(Giver, 0x3d), bus.Write16(Giver + 0x1c, 0xa);
    assert(Hands.Next(bus, 23) && bus.Byte(Child) != 0x2c);
    const auto held = bus.Byte(Child);
    bus.Write16(Save + 0xf0e, 0x300), bus.Write16(Save + 0xefc, 0x1000);
    Hands.Runs(bus, Handover::ActorRuns[3], Giver);
    assert(bus.Byte(Child) == 0x2c);
    Hands.Ran(bus, Giver);
    assert(bus.Byte(Child) == held);
    bus.Write16(Save + 0xefc, 0x3000);
    Hands.Runs(bus, Handover::ActorRuns[3], Giver);
    assert(bus.Byte(Child) == held);
    Hands.Ran(bus, Giver);
    // An egg hatches
    Bus egg = NewBus(false);
    egg.Write8(Child, 0x21), Hands.Trading(egg);
    egg.Write8(Child, 0x22), Hands.Trading(egg);
    assert(Hands.Owned(egg, 23) == 2);

    // The adult's, handed over for the next check
    for (uint8_t give : {0x35, 0x31, 0x2f}) bus.Write8(Adult, give), Hands.Trading(bus);
    assert(std::popcount(Hands.Owned(bus, 22)) == 3);
    const auto& map = Logic::NormalMap;
    bool traded = false;
    for (const auto& at : Locations) {
        if (at.Kind != GiftSource || at.Flag != 0x1f || at.Bank == MasterQuest) continue;
        for (const auto& entry : Adventures[0].Placed.Entries)
            if (map.Places[Logic::PlaceCoded(map, entry.Place)].Check == at.Id()) {
                bus.Write16(Play + 0x104, at.Scene), bus.Write16(Giver, 0x100);
                uint32_t id = at.Flag;
                Hands.Offer(bus, Giver, Play, id);
                bus.Write32(Link + 0x12b0, Giver), bus.Write8(Link + 0x12ac, uint8_t(id));
                Hands.Take(bus, Link, Play);
                item = 0x77;
                const bool stores = Hands.Store(bus, 0x2bc1dc, Play, Link, item);
                assert(!(Hands.Owned(bus, 22) & 4U));
                if (!stores || item < 0x2d || item > 0x37) assert(bus.Byte(Adult) == 0x31);
                traded = true;
            }
    }
    assert(traded);
    // Fado is in the woods while Link owns the potion, whatever he carries
    bus.Write8(Adult, 0x35), bus.Write16(Play + 0x104, 0x5b), bus.Write16(Giver, 0x163), bus.Write32(0x005043e0, Play);
    Hands.Runs(bus, Handover::ActorRuns[0], Giver);
    assert(bus.Byte(Adult) == 0x31);
    Hands.Ran(bus, Giver);
    assert(bus.Byte(Adult) == 0x35);
    // Loading takes nothing back, and nothing spoils
    const auto before = bus.bytes;
    Hands.LoadUndo(bus, Handover::LoadUndoes[0]);
    assert(bus.Word(Save + 0xbc) >> 12 & 1U);
    Hands.LoadUndo(bus, Handover::LoadUndoes[1]);
    Hands.LoadUndo(bus, Handover::LoadUndoes[2]);
    assert(bus.Byte(Adult) == 0xff);
    Hands.LoadUndo(bus, Handover::LoadUndoes[3]);
    for (const auto& [at, value] : before) assert(bus.Byte(at) == value);
    assert(!Hands.Hurry(bus, 0x134d80) && Hands.Hurry(bus, 0x3cddac));
    // Nothing left
    Bus last = NewBus(false);
    last.Write8(Child, 0x24), last.Write8(Save + 0x81, 0x24), last.Write8(Save + 0x85, 23), Hands.Trading(last);
    item = 0x2c;
    assert(Hands.Store(last, 1, Play, Giver, item) && !Hands.Owned(last, 23));
    assert(last.Byte(Child) == 0xff && last.Byte(Save + 0x81) == 0xff && last.Byte(Save + 0x85) == 0xff);

    // Without shuffled trade items the trades have their time limits
    Play1(Pages::NewGame(false), 6);
    bus = NewBus(false);
    assert(Hands.Full(bus) && Hands.Hurry(bus, 0x134d80));
    bus.Write8(Adult, 0x35);
    Hands.LoadUndo(bus, Handover::LoadUndoes[2]);
    assert(bus.Byte(Adult) == 0x35);
    // And an ordinary game is left alone
    bus.Write16(Save + 0x1c, 'X');
    Hands.Forget();
    const auto own = bus.bytes;
    Hands.LoadUndo(bus, Handover::LoadUndoes[0]);
    Hands.LoadUndo(bus, Handover::LoadUndoes[2]);
    item = 0x2c;
    assert(Hands.Store(bus, 1, Play, Giver, item) && Hands.Hurry(bus, 0x134d80) && bus.bytes == own && !Hands.Owned(bus, 23));
}

// The game's side of what is asked between two frames
struct Machine {
    struct State { std::array<uint32_t, 16> r{}; std::array<uint32_t, 32> vfp{}; };
    Bus* bus;
    std::vector<uint32_t> Stored;
    Bus& Memory() { return *bus; }
    State PrimaryThreadState() { State s; s.r[13] = 0x0ff00000; return s; }
    template<class Args> bool InvokeFunction(uint32_t pc, const Args& args, uint32_t, std::string*) {
        assert(pc == Handover::StoreItem);
        uint32_t item = args[1];
        if (Hands.Store(*bus, 0x60000000, args[0], 0, item)) Stored.push_back(item);
        return true;
    }
    template<class Args> bool InvokeFunctionWithResult(uint32_t, const Args&, uint32_t, uint32_t* result, std::string*) { *result = 1; return true; }
    bool InvokeFunctionWithState(uint32_t pc, State s, uint32_t, std::string*) {
        assert(pc == OfferItem);
        bus->Write32(Link + 0x12b0, s.r[0]), bus->Write8(Link + 0x12ac, uint8_t(s.r[2]));
        return true;
    }
};

// Every pot, crate and the like, as the game starts it, breaks it and lets Link have what it leaves
void InRooms(bool mq) {
    auto l = Pages::NewGame(mq);
    for (auto f : {O::LooseItems, O::Pots, O::Crates}) l.Rules.Set(f, 1);
    for (auto f : {O::EmptyPots, O::EmptyCrates, O::Hives, O::Wonders}) l.Rules.Set(f, 1);
    l.Rules.Set(O::SilverRupees, 6);
    Pages::Settle(l);
    Play1(l, 31);
    const auto& game = Adventures[mq ? 3 : 0];
    std::array<unsigned, 32> seen{};
    unsigned dressed = 0, offered = 0, small = 0, puzzles = 0;
    for (const auto& thing : Things) {
        if (thing.Bank != Both && (thing.Bank == MasterQuest) != mq) continue;
        const auto* check = FindLocation(mq, thing.Scene, thing.Flag, Source(thing.Kind));
        assert(check);
        Bus bus = NewBus(mq);
        Hands.Forget();
        bus.Write32(0x005043e0, Play), bus.Write32(Play + 0x20ac, Link), bus.Write16(Play + 0x104, thing.Scene);
        if (thing.Scene == 62) bus.Write8(Save + 0x14f0 + 0x1c + 0x13, uint8_t(0x40 | thing.Setup));
        else {
            // The last time of day for which the game takes this list
            unsigned hour = 3;
            while (hour && Rooms::SetupUsed(thing.Scene, thing.Room, hour) != thing.Setup) --hour;
            assert(Rooms::SetupUsed(thing.Scene, thing.Room, hour) == thing.Setup);
            bus.Write32(Save + 0x14e8, hour);
        }
        // The list, with another of the same kind beside it
        uint16_t id = thing.Kind == SilverSource ? SilverRupee : thing.Kind == PotSource ? RoundPot : thing.Kind == HiveSource ? Beehive :
                      thing.Kind == WonderSource ? WonderItem : thing.Kind == CrateSource ? (thing.Index & 1 ? SmallCrate : BigCrate) :
                      thing.Part ? (thing.Scene == 98 ? SpinningPot : thing.Scene == 7 ? SkullPot : RupeeTower) : LooseItem;
        constexpr uint32_t List = 0x09000000;
        const uint16_t params = id == SilverRupee ? 0x1005 : id == LooseItem ? 0x0501 : id == WonderItem ? 0x1805 : id == RupeeTower ? 5 : 0x0a03;
        for (unsigned i = 0; i < thing.Index + 2U; ++i) {
            bus.Write16(List + 16 * i, id), bus.Write16(List + 16 * i + 2, uint16_t(-int(i) * 10)), bus.Write16(List + 16 * i + 6, 7);
            bus.Write16(List + 16 * i + 14, params);
        }
        if (id == SilverRupee) bus.Write16(List + 16 * (thing.Index + 1) + 14, 0x0145);
        Hands.Listed(bus, thing.Scene, List, thing.Index + 2U);
        const auto start = [&](uint32_t actor, uint16_t kind, float x, uint16_t p) {
            bus.Write16(actor, kind), bus.Write8(actor + 3, thing.Room), bus.Write16(actor + 0x1c, p);
            for (unsigned k : {8U, 0x28U}) bus.Write32(actor + k, std::bit_cast<uint32_t>(x)), bus.Write32(actor + k + 8, std::bit_cast<uint32_t>(7.0F));
            Hands.Runs(bus, Handover::ActorRuns[0], actor);
            Hands.Ran(bus, actor);
        };
        constexpr uint32_t Drop = 0x08030000;
        const float x = -float(thing.Index) * 10;
        const int i = [&] {
            for (unsigned k = 0; k < game.Placed.Entries.size(); ++k) {
                const auto& map = mq ? Logic::MqMap : Logic::NormalMap;
                if (map.Places[Logic::PlaceCoded(map, game.Placed.Entries[k].Place)].Check == check->Id()) return int(k);
            }
            return -1;
        }();
        start(Giver, id, x, params);
        if (i < 0) continue;            // Left as it is
        ++seen[thing.Kind];
        uint32_t taken = Giver;
        if (id == SilverRupee) {
            // Its switch does not hide it, and the door asks for what Link has.
            start(0x08040000, id, x - 10, 0x0145);
            bus.Write32(Giver + 0x1a4, 0x1745ac);     // What the game writes at 0x198430
            Hands.Runs(bus, Handover::ActorRuns[3], Giver), Hands.Ran(bus, Giver);
        } else if (id != LooseItem) {
            Hands.Runs(bus, Handover::ActorRuns[3], Giver);
            const bool pot = id == SpinningPot;
            for (unsigned n = 0; n < (id == RupeeTower ? 7U : id == SkullPot ? 9U : pot ? 3U : 1U); ++n) {
                for (unsigned type : pot ? std::vector<unsigned>{4, 0} : std::vector<unsigned>{2}) {
                    uint32_t leaves = type;
                    if (id != RupeeTower) Hands.Drops(bus, leaves);
                    const uint32_t actor = Drop + 0x1000 * (8 * n + type);
                    bus.Write16(actor, LooseItem), bus.Write16(actor + 0x1c, uint16_t(leaves));
                    Hands.Runs(bus, Handover::ActorRuns[0], actor), Hands.Ran(bus, actor);
                    if (pot ? thing.Part == (type ? 1 : 4) + n : id == RupeeTower || id == SkullPot ? thing.Part == n + 1 : true) taken = actor;
                }
            }
            if (pot && thing.Part > 6) {
                Hands.Forget();
                continue;
            }
            Hands.Ran(bus, Giver);
            assert(taken != Giver);
            // Nothing more than one
            if (!pot && id != RupeeTower && id != SkullPot) {
                uint32_t leaves = 3;
                Hands.Runs(bus, Handover::ActorRuns[3], Giver), Hands.Drops(bus, leaves), Hands.Ran(bus, Giver);
                assert(leaves == 3);
            }
        }
        const uint32_t word = Gates::SceneFlags(1 + unsigned(i) / 32, Gates::SpareFlags), bit = 1U << (i % 32);
        Machine machine{&bus, {}};
        if (id == SilverRupee) {
            for (unsigned frame = 0; frame < 20 && !Hands.Present(Handover::Page + 0x1000) && !(bus.Word(word) & bit); ++frame) {
                Hands.Update(machine);
                if (bus.Word(Link + 0x12b0)) Hands.Take(bus, Link, Play);
            }
            taken = Handover::Page + 0x1000;
        } else {
            const unsigned look = bus.Byte(taken + 0x1c);
            ++dressed;
            if (look != 6) {
                uint32_t item = 0x84;
                assert(Hands.Store(bus, 0x22b900, Play, taken, item) && item == 0x84);
            } else {
                uint32_t gives = 0x3e;
                Hands.Offer(bus, taken, Play, gives);
                bus.Write32(Link + 0x12b0, taken), bus.Write8(Link + 0x12ac, uint8_t(gives));
                Hands.Take(bus, Link, Play);
            }
        }
        if (!(bus.Word(word) & bit)) {
            ++offered;
            uint32_t item = 0x77;
            (void)Hands.Store(bus, 0x2bc1dc, Play, Link, item);
        } else ++small;
        if (!(bus.Word(word) & bit)) std::fprintf(stderr, "not kept: %s\n", check->Name);
        assert(bus.Word(word) & bit);
        // Broken again, it is the game's own.
        if (id != SilverRupee && !thing.Part) {
            start(Giver, id, x, params);
            assert(bus.Byte(Giver + 0x1c) == uint8_t(params));
        } else if (id == SilverRupee) ++puzzles;
    }
    std::printf("%s in rooms: %u silver rupees, %u pots, %u crates, %u loose items, %u wonder items, %u beehives; %u shown by Link, %u stored.\n",
                mq ? "Master Quest" : "Normal", seen[SilverSource], seen[PotSource], seen[CrateSource], seen[RupeeSource], seen[WonderSource],
                seen[HiveSource], offered, small);
    assert(seen[PotSource] > 300 && seen[CrateSource] > 100 && seen[RupeeSource] > 50 && seen[WonderSource] > 30 && seen[HiveSource] > 5 && puzzles > 20);
}

// Every cow once, whether or not Link has a bottle, and every scrub for his price
void Sellers(bool mq) {
    auto l = Pages::NewGame(mq);
    l.Rules.Set(O::Cows, 1), l.Rules.Set(O::Scrubs, 3);
    Pages::Settle(l);
    Play1(l, 12);
    constexpr uint8_t Keys[] = {48, 49, 62, 51, 52, 55, 56, 57, 58, 119, 121};
    unsigned cows = 0, scrubs = 0, least = 100, most = 0;
    for (const auto& at : Locations) {
        const bool cow = at.Kind == GiftSource && (at.Flag == 21 || at.Flag == 22) && std::strstr(at.Name, "Cow");
        if ((at.Bank != Both && (at.Bank == MasterQuest) != mq) || (!cow && at.Kind != ScrubSource)) continue;
        Bus bus = NewBus(mq);
        Hands.Forget();
        bus.Write32(0x005043e0, Play), bus.Write32(Play + 0x20ac, Link), bus.Write16(Play + 0x104, at.Scene >= 0xe0 ? 62 : at.Scene);
        bus.Write8(Save + 0x14f0 + 0x1c + 0x13, at.Scene & 0x1f);
        uint32_t id = 0x50;
        if (cow) {
            const bool second = at.Flag == 22;
            bus.Write16(Giver, CowActor), bus.Write8(Giver + 3, second ? 4 : 3);
            bus.Write32(Giver + 8, std::bit_cast<uint32_t>(at.Scene == 54 ? (second ? -3.0F : -122.0F) : second ? -142.0F : -108.0F));
            const auto bottle = [&] {
                Hands.Runs(bus, Handover::ActorRuns[3], Giver);
                const auto has = bus.Byte(Save + 0x8c + 18);
                Hands.Ran(bus, Giver);
                assert(bus.Byte(Save + 0x8c + 18) == 0xff);
                return has;
            };
            assert(bottle() == 0x14);
            Hands.Offer(bus, Giver, Play, id);
            bus.Write32(Link + 0x12b0, Giver), bus.Write8(Link + 0x12ac, uint8_t(id));
            Hands.Take(bus, Link, Play);
            uint32_t item = 0x77;
            (void)Hands.Store(bus, 0x2bc1dc, Play, Link, item);
            assert(bottle() == 0xff);
            ++cows;
            continue;
        }
        const auto which = uint16_t(std::find(std::begin(Keys), std::end(Keys), at.Flag) - std::begin(Keys));
        assert(which < 11);
        constexpr uint32_t Nut = 0x08050000, Goods = 0x5223e0;
        const auto there = [&] {
            bus.Write16(Nut, 0x195), bus.Write16(Nut + 0x1c, which);
            Hands.Runs(bus, Handover::ActorRuns[0], Nut);
            const bool gone = bus.Byte(Nut + 0x1c) == 2 && bus.Word(Save + 0xf08) & 0x800;
            Hands.Ran(bus, Nut);
            return !gone;
        };
        assert(there());
        bus.Write16(Giver, ScrubActor), bus.Write16(Giver + 0x1c, which), bus.Write32(Giver + 0x208, Goods + 16 * which);
        bus.Write32(Goods + 16 * which, 40), bus.Write32(Goods + 16 * which + 4, 0x10), bus.Write32(Goods + 16 * which + 8, 0x189668);
        Hands.Runs(bus, Handover::ActorRuns[3], Giver), Hands.Ran(bus, Giver);
        const uint32_t goods = bus.Word(Giver + 0x208), price = bus.Word(goods);
        assert(goods != Goods + 16 * which && price < 100 && bus.Word(goods + 4) == 0x10 && bus.Word(goods + 8) == 0x189644);
        least = std::min(least, price), most = std::max(most, price);
        uint32_t text = std::array<uint32_t, 11>{0x10a0, 0x10a1, 0x10a2, 0x10ca, 0x10cb, 0x10cc, 0x10cd, 0x10ce, 0x10cf, 0x10dc, 0x10dd}[which];
        Hands.Load(bus, text);
        uint32_t length = 0;
        Hands.ReadText(bus, Handover::MessageRead, text, length);
        std::string said;
        for (uint32_t k = 0; k < length; ++k) said += char(bus.Byte(Handover::Page + k));
        assert(text == Handover::Page && said == ScrubOffer(price) && said.find(std::to_string(price) + " Rupee") != said.npos);
        id = bus.Word(goods + 4);
        Hands.Offer(bus, Giver, Play, id);
        bus.Write32(Link + 0x12b0, Giver), bus.Write8(Link + 0x12ac, uint8_t(id));
        Hands.Take(bus, Link, Play);
        uint32_t item = 0x77;
        assert(Hands.Present(Giver));
        (void)Hands.Store(bus, 0x2bc1dc, Play, Link, item);
        assert(!there());
        ++scrubs;
    }
    std::printf("%s: %u cows, %u scrubs who ask for %u to %u rupees.\n", mq ? "Master Quest" : "Normal", cows, scrubs, least, most);
    assert(cows == (mq ? 10U : 9U) && scrubs > 30 && least < 20 && most > 80);
}

// The door opens by what Link has, wherever he found it.
void Doors() {
    auto l = Pages::NewGame(false);
    l.Rules.Set(O::SilverRupees, 6);
    Pages::Settle(l);
    Play1(l, 8);
    const auto at = std::find_if(std::begin(Things), std::end(Things), [](const Thing& t) { return t.Kind == SilverSource && t.Bank != MasterQuest; });
    Bus bus = NewBus(false);
    Hands.Forget();
    bus.Write32(0x005043e0, Play), bus.Write32(Play + 0x20ac, Link), bus.Write16(Play + 0x104, at->Scene), bus.Write32(Save + 0x14e8, at->Setup);
    constexpr uint32_t List = 0x09000000, Count = 0x00523c14;
    for (unsigned i = 0; i <= at->Index; ++i) bus.Write16(List + 16 * i, SilverRupee), bus.Write16(List + 16 * i + 14, 0x1000 | 9);
    bus.Write16(List + 16 * (at->Index + 1U), SilverRupee), bus.Write16(List + 16 * (at->Index + 1U) + 14, 5 << 6 | 9);
    Hands.Listed(bus, at->Scene, List, at->Index + 2U);
    bus.Write16(Giver, SilverRupee), bus.Write16(Giver + 0x1c, 5 << 6 | 9), bus.Write8(Giver + 3, at->Room);
    Hands.Runs(bus, Handover::ActorRuns[0], Giver);
    bus.Write16(Giver + 0x1aa, 5);
    Hands.Ran(bus, Giver);
    const auto sees = [&] {
        Hands.Runs(bus, Handover::ActorRuns[3], Giver);
        const auto count = bus.Word(Count) & 0xffff;
        Hands.Ran(bus, Giver);
        return count;
    };
    bus.Write16(Count, 3);
    assert(sees() == 0 && (bus.Word(Count) & 0xffff) == 3);
    const auto& map = Logic::NormalMap;
    const auto* check = FindLocation(false, at->Scene, at->Flag, SilverSource);
    unsigned puzzle = 99;
    for (unsigned p = 0; p < map.PlaceCount; ++p) if (map.Places[p].Check == check->Id()) puzzle = unsigned(Logic::PuzzleOf(map.Places[p].Holds));
    assert(puzzle < 22);
    uint32_t have = 0;
    const uint32_t word = Gates::SceneFlags(92 + puzzle / 8, Gates::SpareFlags);
    have = 4U << (4 * (puzzle % 8)), bus.Write32(word, have);
    assert(sees() == 0);
    have = 5U << (4 * (puzzle % 8)), bus.Write32(word, have);
    assert(Hands.Silvers(bus, puzzle) == 5 && sees() == 5 && (bus.Word(Count) & 0xffff) == 3);
}

} // namespace

// The chest game keeps its chests, keys and doors.
void ChestGame() {
    auto l = Pages::NewGame(false);
    l.Rules.Set(O::GameKeys, 2);
    Pages::Settle(l);
    Play1(l, 14);
    Bus bus = NewBus(false);
    Hands.Forget();
    constexpr uint32_t Seller = 0x08050000, Room = 0x08051000, Left = 0x08052000, Right = 0x08053000;
    constexpr uint32_t Chests = Play + 0x2238, Keys = Save + 0xe4;
    bus.Write32(0x005043e0, Play), bus.Write32(Play + 0x20ac, Link), bus.Write16(Play + 0x104, 16);
    bus.Write32(Chests, 0x0a), bus.Write8(Keys, 2);
    bus.Write16(Seller, 0x17c);
    Hands.Runs(bus, Handover::ActorRuns[2], Seller);
    bus.Write32(Chests, 0), bus.Write8(Keys, 0xff);
    Hands.Ran(bus, Seller);
    assert(bus.Word(Chests) == 0x0a && bus.Byte(Keys) == 2);
    bus.Write16(Room, 0x155);
    Hands.Runs(bus, Handover::ActorRuns[2], Room);
    assert(!bus.Word(Chests));
    bus.Write16(Left, 0x0a);
    Hands.Runs(bus, Handover::ActorRuns[0], Left);
    assert(bus.Word(Chests) == 0x0a);
    Hands.Ran(bus, Left);
    assert(!bus.Word(Chests));
    Hands.Ran(bus, Room);
    assert(bus.Word(Chests) == 0x0a);
    bus.Write32(Room + 0x1a8, Left), bus.Write32(Room + 0x1ac, Right);
    bus.Write16(Left + 0x38c, 1), bus.Write16(Right + 0x38c, 0);
    Hands.Runs(bus, Handover::ActorRuns[3], Room);
    assert(!(bus.Word(Left + 0x38c) & 0xffff));
    Hands.Ran(bus, Room);
    assert((bus.Word(Left + 0x38c) & 0xffff) == 1);
    // Elsewhere nothing of it is touched.
    bus.Write16(Play + 0x104, 17);
    Hands.Runs(bus, Handover::ActorRuns[2], Room);
    assert(bus.Word(Chests) == 0x0a);
    Hands.Ran(bus, Room);
}

// What an ice trap passes for, and which lesser things come in large chests
void Looks() {
    for (const unsigned look : {unsigned(O::TrapsMajor), unsigned(O::TrapsJunk), unsigned(O::TrapsAny)}) {
        auto l = Pages::NewGame(false);
        l.Rules.Set(O::IceTraps, 3), l.Rules.Set(O::TrapLook, look);
        Pages::Settle(l);
        Play1(l, 14);
        Bus bus = NewBus(false);
        Hands.Forget();
        assert(Hands.Playing(bus));
        unsigned traps = 0, major = 0, junk = 0;
        for (int i = 0; i < int(Hands.game->Placed.Entries.size()); ++i) {
            const int as = Hands.Passes(i);
            if (Hands.ItemAt(i) != Logic::Item::Ice_Trap) { assert(as == i); continue; }
            const auto item = Hands.ItemAt(as);
            assert(item != Logic::Item::Ice_Trap);
            ++traps, major += Logic::Items[item].Advances, junk += Logic::Filler::Junkish(item);
        }
        assert(traps > 2 && (look != O::TrapsMajor || major == traps) && (look != O::TrapsJunk || junk == traps));
    }
    auto l = Pages::NewGame(false);
    l.Rules.Set(O::ChestLooks, 1), l.Rules.Switch(O::MinorChests, 1, true);
    Pages::Settle(l);
    Play1(l, 14);
    Bus bus = NewBus(false);
    Hands.Forget();
    assert(Hands.Playing(bus));
    assert(Hands.Promoted(Logic::Item::Hylian_Shield) && !Hands.Promoted(Logic::Item::Bombchus) && !Hands.Promoted(Logic::Item::Deku_Nut_Capacity));
}

// With the Lens of Truth asked for, only a Link who can use it gets the game's keys.
void LensGame() {
    for (const bool asked : {false, true})
        for (unsigned has = 0; has < 4; ++has) {
            auto l = Pages::NewGame(false);
            l.Rules.Set(O::LensGame, asked);
            Pages::Settle(l);
            Play1(l, 14);
            Bus bus = NewBus(false);
            Hands.Forget();
            bus.Write16(Play + 0x104, 16), bus.Write16(Giver, 0x0a), bus.Write16(Giver + 0x1c, 0x5003);
            bus.Write8(Save + 0x8c + 13, has & 1 ? 0x0f : 0xff), bus.Write8(Save + 0x4e, has >> 1);
            uint32_t id = 0U - 0x71U;
            Hands.Offer(bus, Giver, Play, id);
            assert(id == 0U - (!asked || has == 3 ? 0x71U : 0x72U));
            // The rupees are the game's own.
            id = 0U - 0x72U;
            Hands.Offer(bus, Giver, Play, id);
            assert(id == 0U - 0x72U);
        }
}

// The loach's prize is a check of its own, and the easier way has it and the sinking lure at hand.
void Fishing() {
    for (int how : {0, 1, 2}) {
        auto l = Pages::NewGame(false);
        l.Rules.Set(O::Loach, how);
        Pages::Settle(l);
        Play1(l, 15);
        Bus bus = NewBus(false);
        Hands.Forget();
        constexpr uint32_t Owner = 0x08050000, Pond = 0x53142c;
        bus.Write32(0x005043e0, Play), bus.Write32(Play + 0x20ac, Link), bus.Write16(Play + 0x104, 73);
        bus.Write16(Owner, 0xfe), bus.Write16(Owner + 0x1c, 1);
        bus.Write32(Save + 0xed8, 0x00050400);
        for (unsigned i = 0; i < 4; ++i) {
            constexpr int16_t Places[4][3] = {{-364, -30, -269}, {1094, -44, -984}, {-544, -3, -1052}, {462, -34, -480}};
            for (unsigned k = 0; k < 3; ++k) bus.Write16(0x531570 + 6 * i + 2 * k, uint16_t(Places[i][k]));
        }
        const auto run = [&](uint32_t pc) {
            Hands.Runs(bus, pc, Owner);
            const auto seen = std::pair{bus.Word(Save + 0xed8), bus.Byte(Pond + 0x12)};
            Hands.Ran(bus, Owner);
            assert(bus.Word(Save + 0xed8) == 0x00050400);
            return seen;
        };
        assert(((run(Handover::ActorRuns[0]).first >> 16) & 7) == (how == 2 ? 3 : 5));
        bus.Write16(Pond + 0x30, 2);
        bus.Write32(Link + 0x28, std::bit_cast<uint32_t>(1000.0F)), bus.Write32(Link + 0x30, std::bit_cast<uint32_t>(-900.0F));
        (void)run(Handover::ActorRuns[3]);
        assert(bus.Byte(Pond + 1) == (how == 2 ? 2 : 0));
        bus.Write8(Pond + 1, 0);                        // Link picks it up.
        (void)run(Handover::ActorRuns[3]);
        assert(!bus.Byte(Pond + 1));
        bus.Write8(Pond + 0x12, 2);
        assert(run(Handover::ActorRuns[3]).second == 2);
        bus.Write16(Owner + 0x1b4, 11);
        assert(run(Handover::ActorRuns[3]).second == (how == 2 ? 0 : 2));
        assert(bus.Byte(Pond + 0x12) == 2);
        // A fish of 60 pounds pays as ever, and the loach gives its check.
        uint32_t id = 0x55;
        Hands.Offer(bus, Owner, Play, id);
        assert(id == 0x55);
        bus.Write8(Pond + 0x10, 1);
        Hands.Offer(bus, Owner, Play, id);
        const bool ours = Hands.Offering(Owner) >= 0;
        assert(ours == (how != 0));
    }
}

// Bombchus fall once Link has their bag.
void Bombchus() {
    for (bool on : {false, true}) {
        auto l = Pages::NewGame(false);
        l.Rules.Set(O::FreeBombchus, on);
        Pages::Settle(l);
        Play1(l, 16);
        Bus bus = NewBus(false);
        Hands.Forget();
        bus.Write32(0x005043e0, Play), bus.Write32(Play + 0x20ac, Link);
        bus.Write8(Save + 0x8c + 2, 0xff), bus.Write8(Save + 0x8c + 8, 0xff);
        assert(Hands.Picks(bus, 4) && Hands.Picks(bus, 0));
        bus.Write8(Save + 0x8c + 8, 9);
        assert(Hands.Picks(bus, 4) == !on && Hands.Picks(bus, 3));
        bus.Write8(Save + 0x8c + 2, 2), bus.Write8(Save + 0xa6 + 2, 30), bus.Write8(Save + 0xa6 + 8, 2);
        assert(Hands.Picks(bus, 4) == !on);
        bus.Write8(Save + 0xa6 + 2, 1), bus.Write8(Save + 0xa6 + 8, 30);
        assert(Hands.Picks(bus, 4));
        // The bowling alley asks for either bag.
        constexpr uint32_t Keeper = 0x08050000;
        bus.Write16(Keeper, 0x14b), bus.Write16(Play + 0x104, 75);
        const auto open = [&] {
            Hands.Runs(bus, Handover::ActorRuns[3], Keeper);
            const bool yes = bus.Word(Save + 0xef0) & 0x20;
            Hands.Ran(bus, Keeper);
            return yes;
        };
        assert(open());
        bus.Write8(Save + 0x8c + 2, 0xff);
        assert(open() == on);
        bus.Write8(Save + 0x8c + 8, 0xff);
        assert(!open());
    }
}

// A shop puts its goods out, sells one of them, and shows what is left.
void Shops(int kind, bool chus) {
    constexpr uint32_t Keeper = 0x08050000, Shelf = 0x08060000, Lists = 0x52d590, Rows = 0x524f50, Room = 0x08100000, Command = 0x08100100;
    constexpr uint16_t types[] = {0, 1, 2, 3, 4, 5, 7, 8};
    auto l = Pages::NewGame(false);
    l.Rules.Set(O::Shops, kind), l.Rules.Set(O::FreeBombchus, chus);
    Pages::Settle(l);
    Play1(l, 21);
    Bus bus = NewBus(false);
    Hands.Forget();
    bus.Write32(0x005043e0, Play), bus.Write32(Play + 0x20ac, Link);
    const auto prices = Logic::DealsOf(l.Rules, 21);
    for (unsigned row = 0; row < 0x32; ++row) bus.Write16(Rows + 0x30 * row, uint16_t(0x200 + row)), bus.Write16(Rows + 0x30 * row + 10, 10000);
    unsigned deals = 0, packs = 0, wares = 0, own = 0;
    for (unsigned which = 0; which < 8; ++which) {
        bus.Write16(Play + 0x104, Logic::Shops[which].Scene);
        bus.Write8(Play + 0x3a59, 3);
        for (unsigned k = 0; k < 8; ++k) bus.Write16(Lists + 64 * types[which] + 8 * k, k == 7 ? 0xffff : uint16_t(1 + k));
        // Its room first
        bus.Write8(Command, 11), bus.Write8(Command + 1, 4), bus.Write32(Command + 4, 0x200);
        for (unsigned i = 0; i < 4; ++i) bus.Write16(Room + 0x200 + 2 * i, i == 3 ? 0x77 : uint16_t(0x200 + 1 + i));
        bus.Write8(Command + 8, 1), bus.Write8(Command + 9, 1), bus.Write32(Command + 12, 0x300), bus.Write8(Command + 16, 0x14);
        bus.Write16(Room + 0x300, 0x3d), bus.Write16(Room + 0x300 + 14, types[which]);
        Hands.Objects(bus, Room, Play, Command);
        const uint32_t list = Room + bus.Word(Command + 4);
        const unsigned count = bus.Byte(Command + 1);
        assert(count <= 16);
        const auto loaded = [&](uint16_t id) {
            for (unsigned i = 0; i < count; ++i) { uint16_t v; bus.Read16(list + 2 * i, &v); if (v == id) return true; }
            return false;
        };
        assert(loaded(0x77));
        // The keeper opens, and puts everything out
        bus.Write16(Keeper, 0x3d), bus.Write16(Keeper + 0x1c, types[which]);
        Hands.Runs(bus, Handover::ActorRuns[0], Keeper);
        assert(((bus.Word(Save + 0xef0) & 0x20) != 0) == (which == 2));
        Hands.Ran(bus, Keeper);
        assert(!(bus.Word(Save + 0xef0) & 0x20));
        bus.Write32(Keeper + 0x228, 0x1037dc);
        Hands.Runs(bus, Handover::ActorRuns[3], Keeper);
        for (unsigned k = 0; k < 8; ++k) {
            uint16_t row;
            bus.Read16(Lists + 64 * types[which] + 8 * k, &row);
            const uint32_t item = Shelf + 0x400 * k;
            bus.Write16(item, 4), bus.Write16(item + 0x1c, row), bus.Write32(item + 0x1ac, 0);
            bus.Write32(Keeper + 0x2a4 + 4 * k, item);
            if (row == 0xffff) { assert(!kind && which != 2); continue; }
            Hands.Runs(bus, Handover::ActorRuns[0], item), Hands.Ran(bus, item);
            assert(which == 2 || kind || row == k + 1);
        }
        Hands.Ran(bus, Keeper);
        uint16_t back;
        bus.Read16(Lists + 64 * types[which] + 8 * 7, &back);
        assert(back == 0xffff);
        for (unsigned k = 0; k < 8; ++k) {
            const uint32_t item = Shelf + 0x400 * k;
            const unsigned slot = which * 8 + k;
            uint16_t row, object, price;
            bus.Read16(item + 0x1c, &row);
            if (row == 0xffff) continue;
            bus.Write32(item + 0x1ac, 0x14d5c8);
            Hands.Runs(bus, Handover::ActorRuns[3], item), Hands.Ran(bus, item);
            bus.Read16(Rows + 0x30 * row, &object), bus.Read16(Rows + 0x30 * row + 10, &price);
            if (kind || which == 2) assert(loaded(object));
            assert((row == 0x13) == (prices[slot] >= 0));
            uint32_t says = 0x70b0 + k, asks = 0x70bc + k, answer = 9;
            Hands.Load(bus, says);
            const std::string shown = Hands.Words();
            Hands.Load(bus, asks);
            assert(shown.empty() == Hands.Words().empty());
            bus.Write16(Save + 0x48, 0);
            if (row == 0x14) {
                assert(which == 2 || kind);
                assert(price == 60 || price == 99 || price == 180);
                assert(shown.find(std::to_string(price) + " Rupees") != std::string::npos);
                bus.Write8(Save + 0x8c + 8, 0xff);
                assert(Hands.Buys(bus, Handover::BuysChus, item, answer) && answer == (chus ? 2U : 4U));
                bus.Write8(Save + 0x8c + 8, 9), bus.Write8(Save + 0xa6 + 8, 5);
                assert(Hands.Buys(bus, Handover::BuysChus, item, answer) && answer == 4);
                bus.Write16(Save + 0x48, 99);
                assert(Hands.Buys(bus, Handover::BuysChus, item, answer) && answer == (price <= 99 ? 0U : 4U));
                bus.Write8(Save + 0xa6 + 8, 50);
                assert(Hands.Buys(bus, Handover::BuysChus, item, answer) && answer == 2);
                ++packs;
            } else if (row == 0x13) {
                assert(price == prices[slot] && shown.find(std::to_string(price)) != std::string::npos);
                assert(Hands.Buys(bus, Handover::BuysDeal, item, answer) && answer == (price ? 4U : 0U));
                bus.Write16(Save + 0x48, price);
                assert(Hands.Buys(bus, Handover::BuysDeal, item, answer) && !answer && !Hands.Changes(bus, item));
                bus.Write8(Keeper + 0x2fa, uint8_t(k));
                uint32_t id = 0x4d, stored = 0x77;
                Hands.Offer(bus, Keeper, Play, id);
                bus.Write32(Link + 0x12b0, Keeper), bus.Write8(Link + 0x12ac, uint8_t(id));
                Hands.Take(bus, Link, Play);
                assert(Hands.Present(Keeper));
                (void)Hands.Store(bus, 0x2bc1dc, Play, Link, stored);
                assert(Hands.Changes(bus, item) && !Hands.Changes(bus, item));
                bus.Read16(item + 0x1c, &row);
                assert(row == 0x26 && loaded(0x148 + 0) == loaded(0x148));
                ++deals;
            } else if (!shown.empty()) assert(false);
            else ++(kind ? wares : own);
        }
    }
    std::printf("Shops %d: %u deals, %u packs of Bombchus, %u other wares, %u of the game's own.\n", kind, deals, packs, wares, own);
    if (!kind) assert(!deals && packs == 8 && own);
    else assert(wares + packs + deals == 64 && (kind < 2 ? deals == 0 : deals > 0));
}

// Two of the game's wallets, and then the reference's own.
void Wallets() {
    Inventory save{};
    const auto item = Logic::Item::Progressive_Wallet;
    assert(Settle(item, save, false, false).Id == 0x45);
    save.Upgrades = 1U << 12;
    assert(Settle(item, save, false, false).Id == 0x46);
    save.Upgrades = 2U << 12;
    const auto third = Settle(item, save, false, false);
    assert(third.Do == Effect::Purse && Called(third) == "Tycoon's Wallet" && Wording(third).find("999") != std::string::npos);
}

// The Ocarina plays the notes Link has found, and every note while he is taught a song.
void FindNotes() {
    for (bool on : {false, true}) {
        auto l = Pages::NewGame(false);
        l.Rules.Set(O::Notes, on), l.Rules.Set(O::ShuffleSongs, 1);
        Pages::Settle(l);
        Play1(l, 17);
        Bus bus = NewBus(false);
        Hands.Forget();
        bus.Write32(0x005043e0, Play), bus.Write32(Play + 0x20ac, Link);
        assert(Hands.Notes(bus) == (on ? 0 : 0x1f));
        auto& entries = const_cast<Adventure&>(Adventures[0]).Placed.Entries;
        unsigned found = 0, had = 0;
        for (const auto& at : Locations) {
            if (at.Kind != SongSource || found == std::size(Logic::NoteItems)) continue;
            for (auto& entry : entries) {
                const auto place = Logic::PlaceCoded(Logic::NormalMap, entry.Place);
                if (Logic::NormalMap.Places[place].Check != at.Id()) continue;
                entry.Item = Logic::Items[Logic::NoteItems[found]].Code;
                Hands.Forget();
                uint32_t item = uint32_t(0x5a + at.Flag - 32);
                (void)Hands.Store(bus, 1, Play, Giver, item);
                had |= 1U << found++;
                assert(Hands.Notes(bus) == (on ? had : 0x1fU));
                break;
            }
            if (found == 2) {
                for (int mode : {0x11, 0x12, 0x16, 0x1a, 0x1b}) {
                    bus.Write8(Play + 0x2a90, uint8_t(mode));
                    assert(Hands.Notes(bus) == (!on || (mode >= 0x12 && mode <= 0x1a) ? 0x1f : 3));
                }
                bus.Write8(Play + 0x2a90, 0);
            }
        }
        assert(found == std::size(Logic::NoteItems) && Hands.Notes(bus) == 0x1f);
    }
    for (unsigned i = 0; i < std::size(Logic::NoteItems); ++i) {
        const auto award = Settle(Logic::NoteItems[i], {}, false, false);
        assert(award.Do == Effect::Note && award.Id == i && !Called(award).empty() && !Wording(award).empty());
    }
}

int main() {
    // Ice Cavern as an adult, Zora's River at night, Hyrule Field, a scene of its own
    assert(Rooms::SetupUsed(9, 3, 2) == 0 && Rooms::SetupUsed(9, 3, 3) == 0 && Rooms::SetupUsed(9, 3, 4) == 4);
    assert(Rooms::SetupUsed(84, 0, 1) == 0 && Rooms::SetupUsed(84, 0, 2) == 2 && Rooms::SetupUsed(84, 0, 3) == 2);
    assert(Rooms::SetupUsed(81, 0, 1) == 1 && Rooms::SetupUsed(82, 0, 3) == 3 && Rooms::SetupUsed(1, 0, 2) == 0);
    Looks();
    FindNotes();
    for (int kind = 0; kind < 7; ++kind) Shops(kind, kind & 1);
    Wallets();
    Checks(false);
    Checks(true);
    InRooms(false);
    InRooms(true);
    Sellers(false);
    Sellers(true);
    Doors();
    ChestGame();
    LensGame();
    Fishing();
    Bombchus();
    Trades();
    std::puts("Hand-over passed.");
}
