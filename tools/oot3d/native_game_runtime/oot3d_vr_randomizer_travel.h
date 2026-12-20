// Shuffled ways in play. The game's scenes keep their own exits. As a change of
// scene begins, the entrance it asks for is the number of the way Link takes, and
// the one which the seed put there takes its place.
#pragma once
#include "oot3d_vr_randomizer_files.h"
#include "oot3d_vr_randomizer_timesavers.h"

namespace Oot3dA32Window::Randomizer {

class Passage {
    static constexpr uint32_t Save = 0x00587958U, EntranceScenes = 0x00543bb8U;
    static constexpr uint32_t RespawnFlag = Save + 0x14ecU, Returns = Save + 0x14f0U + 0x1cU, NextMovie = 0x00588ef8U;
    static constexpr uint16_t FromTemple = 0x0472, None = 0xffff;

    const Adventure* game = nullptr;
    uint32_t seed = 0;
    std::array<uint16_t, Logic::WayCount> as{};
    uint16_t done = None;       // The entrance which this change of scene was given
    uint16_t inside = None;     // The way down to the grotto or the grave Link is in
    bool direct = false, home = false;

    static bool IsGrotto(unsigned way) { return Ways[way].Kind == WayKind::Grotto; }
    static bool IsUnder(unsigned way) { return IsGrotto(way) || Ways[way].Kind == WayKind::Grave; }
    static bool Town(unsigned scene) { return scene >= 27 && scene <= 37; }

    // The scene of the place from which a way starts: where its way back comes out,
    // at any age and hour
    template<class Bus>
    static bool StartsIn(Bus& bus, unsigned way, uint16_t scene) {
        const unsigned back = Logic::WayBack(way);
        if (!Ways[back].From) return true;
        for (unsigned i = 0; i < 4; ++i) {
            uint8_t there;
            if (!bus.Read8(EntranceScenes + 4U * (Ways[back].Index + i), &there)) return false;
            if (there == scene || (Town(there) && Town(scene))) return true;
        }
        return false;
    }

    // The way which Link takes, or None for a change of scene which is not one
    template<class Bus>
    uint16_t Taken(Bus& bus, uint16_t scene, uint16_t next, int32_t flag) const {
        const auto find = [&](auto fits) {
            for (unsigned i = 0; i < Logic::WayCount; ++i) if (Ways[i].From && Ways[i].Kind != WayKind::Extra && fits(Ways[i], i)) return uint16_t(i);
            return None;
        };
        if (flag == -3) return find([&](const Way& w, unsigned) { return w.Kind == WayKind::WarpSong && w.Index == next; });
        if (flag == 2) return inside != None && IsGrotto(inside) ? uint16_t(Logic::WayBack(inside)) : None;
        if (flag != 0 && flag != -2) return None;
        const bool battle = (scene >= 17 && scene <= 24) || scene == 68;
        if (const auto warp = find([&](const Way& w, unsigned) {
                return w.Kind == WayKind::BlueWarp && (w.Index == next || (battle && w.Extra && w.Extra == next)); }); warp != None) return warp;
        if (home && next == 0xbb) return find([&](const Way& w, unsigned) { return w.Kind == WayKind::Spawn && w.Index == next; });
        uint32_t entrance, movie;
        uint16_t after;
        // The last entrance again is a fresh start of this place. A movie's own scene is
        // no way either, unless it only began where Link stood.
        if (!bus.Read32(Save, &entrance) || entrance == next || !bus.Read32(Save + 8, &movie) || (movie >= 0xfff0 && movie != 0xfffd) ||
            !bus.Read16(NextMovie, &after) || (after >= 0xfff0 && after != 0xfffd)) return None;
        uint8_t there, content;
        if (!bus.Read8(EntranceScenes + 4U * next, &there) || there == scene) return None;
        if (!bus.Read8(Returns + 0x13, &content)) return None;
        if (const auto hole = find([&](const Way& w, unsigned i) {
                return w.Kind == WayKind::Grotto && i % 2 == 0 && w.Index == next && uint8_t(w.Extra) == content && StartsIn(bus, i, scene); });
            hole != None) return hole;
        return find([&](const Way& w, unsigned i) {
            if (w.Index != next || w.Kind == WayKind::Grotto || w.Kind == WayKind::WarpSong || w.Kind == WayKind::Spawn || w.Kind == WayKind::BlueWarp)
                return false;
            if (w.Kind == WayKind::OwlDrop || w.Kind == WayKind::OverworldOneWay) return true;
            return w.Kind == WayKind::Grave && i % 2 ? inside == Logic::WayBack(i) : StartsIn(bus, i, scene);
        });
    }

public:
    static constexpr uint32_t PlayUpdate = 0x002e2e60U, Loaded = 0x0044fd00U;

    template<class Bus>
    bool Playing(Bus& bus) {
        uint8_t mq;
        const auto* now = Active(bus, mq);
        if (!now || !now->Full() || now->Placed.Turns.empty()) {
            game = nullptr;
            return false;
        }
        if (now == game && now->Seed == seed) return true;
        game = now, seed = now->Seed;
        for (unsigned i = 0; i < as.size(); ++i) as[i] = uint16_t(i);
        for (const auto& turn : now->Placed.Turns) as[turn.Way] = turn.As;
        done = inside = None;
        return true;
    }
    // The game's areas outdoors are not next to each other any more.
    template<class Bus>
    bool Apart(Bus& bus) {
        uint8_t mq;
        const auto* now = Active(bus, mq);
        return now && now->Full() && now->Rules[Settings::OverworldDoors];
    }
    template<class Bus>
    bool Moved(Bus& bus, uint16_t entrance) {
        if (!Playing(bus)) return false;
        for (unsigned i = 0; i < as.size(); ++i) if (Ways[i].From && Ways[i].Index == entrance && as[i] != i) return true;
        return false;
    }
    void Forget() { game = nullptr; }
    // The next change of scene is a test's or a tool's own. It goes where it says.
    void Direct() { direct = true; }
    void Home() { home = true; }

    // Each frame of the game, before it looks at what was asked for. True if Link is on
    // his way to the courtyard of the Temple of Time, which can be part of the Market.
    template<class Bus>
    bool Update(Bus& bus, uint32_t play) {
        uint8_t trigger;
        uint16_t next, scene;
        uint32_t flag = 0, age = 0, entrance = None;
        if (!bus.Read8(play + 0x5c2d, &trigger) || !bus.Read16(play + 0x5c32, &next)) return false;
        if (trigger != 20) {
            done = None;
            return false;
        }
        if (next == None || next == done) return false;
        done = next;
        const bool mine = std::exchange(direct, false);
        static const bool trace = std::getenv("TRIAEVUM_VR_TEST_TAKE") != nullptr;
        uint8_t mq;
        if (const auto* file = mine ? nullptr : Active(bus, mq))
            if (const auto other = Timesavers::Instead(file->Rules, next); other != next) {
                if (!bus.Write16(play + 0x5c32, other)) return false;
                std::fprintf(stderr, "TRIAEVUM_VR randomizer: %04x left out, on to %04x\n", unsigned(next), unsigned(other));
                done = next = other;
            }
        if (!Playing(bus)) return false;
        uint16_t way = None;
        if (!mine && bus.Read16(play + 0x104, &scene) && bus.Read32(RespawnFlag, &flag)) way = Taken(bus, scene, next, int32_t(flag));
        home = false;
        if (trace) {
            uint32_t movie = 0;
            uint16_t after = 0;
            uint8_t content = 0, there = 0;
            (void)bus.Read32(Save + 8, &movie), (void)bus.Read16(NextMovie, &after), (void)bus.Read32(Save, &entrance);
            (void)bus.Read8(Returns + 0x13, &content), (void)bus.Read8(EntranceScenes + 4U * next, &there);
            std::fprintf(stderr, "TRIAEVUM_VR travel: next %04x scene %u there %u flag %d save %x movie %x after %x content %x mine %d way %d\n",
                         unsigned(next), unsigned(scene), unsigned(there), int32_t(flag), entrance, movie, unsigned(after), unsigned(content), mine, way == None ? -1 : way);
        }
        if (way == None || !bus.Read32(Save + 4, &age)) {
            // Somewhere else altogether, unless it is the same place again after a fall
            const auto how = int32_t(flag);
            if ((how == 0 || how == 2 || how == -3) && bus.Read32(Save, &entrance) && entrance != next) inside = None;
            return false;
        }
        const unsigned to = as[way];
        const auto& a = Ways[way];
        const auto& b = Ways[to];
        // Up the hole he came down by: the game still knows where that is
        const bool up = IsGrotto(to) && to % 2, down = IsUnder(to) && to % 2 == 0;
        uint16_t goes = b.Kind == WayKind::BlueWarp && age && b.Extra ? b.Extra : b.Index;
        bool good = true;
        if (up) {
            good = bus.Read16(Returns + 0x10, &goes) && bus.Write32(RespawnFlag, 2);
        } else {
            // A song's arrival is for the places which songs lead to.
            const bool lands = a.Kind == WayKind::WarpSong && (b.Kind == WayKind::WarpSong || b.Kind == WayKind::BlueWarp);
            if (!lands && int32_t(flag)) good = bus.Write32(RespawnFlag, 0);
            if (down && IsGrotto(to)) good = good && bus.Write8(Returns + 0x13, uint8_t(b.Extra));
        }
        inside = down ? uint16_t(to) : None;
        if (!good || (goes != next && !bus.Write16(play + 0x5c32, goes))) return false;
        done = goes;
        if (way != to) std::fprintf(stderr, "TRIAEVUM_VR randomizer: %s -> %s leads to %s from %s (%04x to %04x)\n", a.From, a.To, b.To, b.From,
                                    unsigned(next), unsigned(goes));
        return way != to && goes == FromTemple;
    }

    template<class Bus>
    void Load(Bus& bus) {
        uint32_t entrance, movie;
        uint16_t scene;
        done = inside = None;
        if (!Playing(bus) || !bus.Read32(Save, &entrance) || !bus.Read32(Save + 8, &movie) || movie >= 0xfff0 || !bus.Read16(Save + 0x7e, &scene)) return;
        auto start = FirstSpawn(*game, uint16_t(entrance));
        // A game saved beside a boss goes on at the door of the dungeon around it.
        constexpr uint16_t bosses[][3] = {{17, 0x40f, 0x000}, {18, 0x40b, 0x004}, {19, 0x301, 0x028}, {20, 0x00c, 0x169}, {21, 0x305, 0x165},
                                          {22, 0x417, 0x010}, {23, 0x08d, 0x082}, {24, 0x413, 0x037}, {None, 0x41b, 0x467}};
        for (const auto& boss : bosses) {
            if (boss[0] != scene) continue;
            for (unsigned i = 0; i < as.size(); ++i)
                if (Ways[i].From && Ways[i].Index != boss[1] && Ways[as[i]].Index == boss[1] && !Logic::OneWay(Ways[i].Kind))
                    for (const auto& other : bosses) if (Ways[i].Index == other[1]) start = other[2];
        }
        if (start == entrance || !bus.Write32(Save, start)) return;
        std::fprintf(stderr, "TRIAEVUM_VR randomizer: starts at %04x instead of %04x\n", unsigned(start), unsigned(entrance));
    }

    // The Deku Tree's mouth opens for a child alone. With dungeons shuffled it is open to both
    // ages, once Mido lets them by.
    static constexpr uint16_t TreeMouth = 0x3e;
    template<class Bus>
    static void OpenMouth(Bus& bus, const Settings::Values& rules, uint32_t actor) {
        uint16_t events;
        uint32_t age;
        if (rules[Settings::DungeonDoors] && bus.Read32(Save + 4, &age) && age == 0 && bus.Read16(Save + 0xeec, &events) &&
            (Settings::ForestOf(rules) == Settings::ForestOpen || (events & 0x10U)))
            (void)bus.Write32(actor + 0x1c0, 0x3f800000U);
    }
};
inline Passage Travels;

} // namespace Oot3dA32Window::Randomizer
