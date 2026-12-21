// Which check a thing in a room is: a pot, a crate, a rupee which lies about, a
// beehive, a wonder item or a silver rupee. A room's own list of actors tells them
// apart, so the last lists are kept as the game loads them.
#pragma once
#include "oot3d_vr_randomizer_locations.h"
#include "oot3d_vr_randomizer_objects.h"

#include <algorithm>
#include <array>
#include <bit>
#include <vector>

namespace Oot3dA32Window::Randomizer {

enum ThingActor : uint16_t {
    LooseItem = 0x15, SkullPot = 0xbb, SmallCrate = 0x110, RoundPot = 0x111, WonderItem = 0x112, SilverRupee = 0x117, FlyingPot = 0x11d,
    SpinningPot = 0x15c, Beehive = 0x19e, BigCrate = 0x1a0, RupeeTower = 0x1ab
};
constexpr bool IsThing(uint16_t id) {
    switch (id) {
    case LooseItem: case SkullPot: case SmallCrate: case RoundPot: case WonderItem: case SilverRupee: case FlyingPot: case SpinningPot: case Beehive:
    case BigCrate: case RupeeTower: return true;
    default: return false;
    }
}

class Rooms {
public:
    struct Entry { uint16_t Id = 0, Params = 0; std::array<int16_t, 3> At{}; bool operator==(const Entry&) const = default; };
    // Where an actor stands in its room's list
    struct Spot { uint8_t Scene = 0, Room = 0, Setup = 0, Index = 0xff; bool Known() const { return Index != 0xff; } };

private:
    struct Listing { uint16_t Scene = 0xffff; std::vector<Entry> Entries; };
    std::array<Listing, 4> lists;
    unsigned newest = 0;

    // The game keeps the hour and the age of the scene's lists here, and in a grotto its number.
    static constexpr uint32_t Save = 0x587958U, SetupAt = Save + 0x14e8U, GrottoAt = Save + 0x14f0U + 0x1cU + 0x13U;

public:
    void Forget() { lists = {}; }

    // A room's list as the game is about to read it, before anything in it is changed
    template<class Bus>
    void Listed(Bus& bus, uint16_t scene, uint32_t rows, unsigned count) {
        Listing list{scene, {}};
        for (unsigned i = 0; i < count; ++i) {
            std::array<uint16_t, 8> row;
            for (unsigned k = 0; k < 8; ++k) if (!bus.Read16(rows + 16 * i + 2 * k, &row[k])) return;
            list.Entries.push_back({row[0], row[7], {int16_t(row[1]), int16_t(row[2]), int16_t(row[3])}});
        }
        lists[newest = (newest + 1) % lists.size()] = std::move(list);
    }
    // Which of a room's lists the game takes (0x378ff8): without one of its own the adult's night has the adult's day, and all else the first.
    static unsigned SetupUsed(uint8_t scene, uint8_t room, unsigned setup) {
        unsigned own = 0;
        for (const auto& lists : OwnLists) if (lists.Scene == scene && lists.Room == room) own = lists.Setups;
        if (setup < 16 && (own >> setup) & 1U) return setup;
        return setup == 3 && own & 4U ? 2 : 0;
    }
    // Which of a room's lists the game takes now, or -1
    template<class Bus>
    static int SetupNow(Bus& bus, uint8_t scene, uint8_t room) {
        uint8_t grotto = 0;
        uint32_t setup = 0;
        if (scene == 62) return bus.Read8(GrottoAt, &grotto) ? grotto & 0x1f : -1;
        return bus.Read32(SetupAt, &setup) ? int(SetupUsed(scene, room, setup)) : -1;
    }
    // For an actor whose own start has not run yet
    template<class Bus>
    Spot Find(Bus& bus, uint32_t play, uint32_t actor) const {
        Entry wants;
        Spot spot;
        uint16_t scene;
        uint32_t setup = 0;
        if (!play || !bus.Read16(play + 0x104, &scene) || scene > 0xff || !bus.Read16(actor, &wants.Id) || !bus.Read16(actor + 0x1c, &wants.Params) ||
            !bus.Read8(actor + 3, &spot.Room)) return spot;
        for (unsigned i = 0; i < 3; ++i) {
            uint32_t word;
            if (!bus.Read32(actor + 8 + 4 * i, &word)) return spot;
            const float at = std::bit_cast<float>(word);
            if (!(at > -32769.0F && at < 32768.0F)) return spot;
            wants.At[i] = int16_t(at);
        }
        if (scene == 62) {
            uint8_t grotto;
            if (!bus.Read8(GrottoAt, &grotto)) return spot;
            setup = grotto & 0x1fU;
        } else {
            if (!bus.Read32(SetupAt, &setup)) return spot;
            setup = SetupUsed(uint8_t(scene), spot.Room, setup);
        }
        for (unsigned back = 0; back < lists.size(); ++back) {
            const auto& list = lists[(newest + lists.size() - back) % lists.size()];
            if (list.Scene != scene) continue;
            const auto at = std::find(list.Entries.begin(), list.Entries.end(), wants);
            if (at == list.Entries.end()) continue;
            spot.Scene = uint8_t(scene), spot.Setup = uint8_t(setup), spot.Index = uint8_t(at - list.Entries.begin());
            return spot;
        }
        return spot;
    }
    static const Thing* ThingAt(bool mq, const Spot& spot, unsigned part = 0) {
        if (!spot.Known()) return nullptr;
        const auto before = [&](const Thing& t) { return t.Scene < spot.Scene; };
        for (auto t = std::partition_point(std::begin(Things), std::end(Things), before); t != std::end(Things) && t->Scene == spot.Scene; ++t)
            if (t->Room == spot.Room && t->Setup == spot.Setup && t->Index == spot.Index && t->Part == part &&
                (t->Bank == Both || (t->Bank == MasterQuest) == mq)) return t;
        return nullptr;
    }
    static const Location* Check(bool mq, const Thing* thing) {
        return thing ? FindLocation(mq, thing->Scene, thing->Flag, Source(thing->Kind)) : nullptr;
    }
    // A silver rupee of the puzzle which this actor, in the same room, counts for
    const Thing* Puzzle(bool mq, const Spot& spot, uint16_t params) const {
        for (const auto& list : lists) {
            if (list.Scene != spot.Scene || spot.Index >= list.Entries.size() || list.Entries[spot.Index].Params != params) continue;
            for (unsigned i = 0; i < list.Entries.size(); ++i) {
                const auto& entry = list.Entries[i];
                if (entry.Id != SilverRupee || (entry.Params & 0x3f) != (params & 0x3f) || entry.Params == params) continue;
                auto other = spot;
                other.Index = uint8_t(i);
                if (const auto* thing = ThingAt(mq, other); thing && thing->Kind == SilverSource) return thing;
            }
        }
        return nullptr;
    }
};

} // namespace Oot3dA32Window::Randomizer
