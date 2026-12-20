#pragma once
#include "oot3d_vr_randomizer_files.h"

namespace Oot3dA32Window::Randomizer::Enemies {

// The object command immediately precedes the actor command in retail rooms.
// Plan both lists before the game loads the first bank slot. Never add slots,
// move spawn points, consume the item RNG or patch the installed room files.
struct Species {
    uint16_t id, object, params;
};
constexpr Species RedTektite{0x1b, 0x16, 0xffff}, Slug{0x38, 0x25, 0xffff},
                  Wolf{0x1af, 0x183, 0xff00}, Lizard{0x25, 0x1b, 0xffff},
                  Shell{0xc5, 0xb5, 0xffff}, Spike{0xec, 0xe5, 0};
constexpr Species Ground[]{RedTektite, Slug, Wolf, Lizard, {0x2f, 0x1f, 0xffff}, {0xdd, 0xd4, 0xffff}};
// The first of them are all that games made before the full item pool know, so that theirs stay as they are.
constexpr unsigned FirstGround = 4;
constexpr Species Water[]{Shell, Spike};
constexpr Species Air[]{{0x13, 0xd, 2}, {0x1c0, 8, 0}}; // flying Keese and Guays
struct Actor {
    uint16_t id, params;
    uint32_t roll;
};

inline uint32_t Mix(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    return x ^ (x >> 16);
}

// All members using the replaced object must be independent spawns. In
// particular, retain switch IDs, paired Lizalfos, ambushes and hidden actors.
inline uint16_t Object(uint16_t id, bool wide = true) {
    // Stalfos, Armos and Bubbles, for games of the full item pool
    if (wide) switch (id) {
    case 0x02: return 0x32;
    case 0x54: return 0x38;
    case 0x69: return 0x5d;
    }
    for (auto s : Ground) if (s.id == id) return s.object;
    for (auto s : Water) if (s.id == id) return s.object;
    for (auto s : Air) if (s.id == id) return s.object;
    switch (id) {
    case 0x12: return 0xc;
    case 0x1d: return 0x18;
    case 0x2d: return 0x12;
    case 0x34: return 0x21;
    case 0x55: case 0xc7: return 0x39; // withered Babas share this object
    case 0x2f: return 0x1f;
    case 0x8e: case 0x11: return 0xb; // Wallmasters share the Floormaster object
    case 0xdd: return 0xd4;
    case 0x121: return 0x114;
    default: return 0;
    }
}
inline bool Independent(const Actor& a, bool wide = true) {
    if (wide) switch (a.id) {
    // Not the Stalfos who wait or drop in, the statues to push, nor any but the blue Bubbles
    case 0x02: case 0x54: case 0x69: return a.params == 0xffff;
    case 0x121: return a.params == 0xffff || a.params == 0;
    }
    switch (a.id) {
    case 0x12: case 0x1b: case 0x2f: case 0x38: case 0xdd: case 0xc5:
        return a.params == 0xffff; // blue Tektites need water support
    case 0x1d: case 0x2d: case 0x34: return a.params == 0xffff;
    case 0x1c0: return a.params == 0;
    case 0x55: return a.params == 1; // leave renewable small and withered Babas
    case 0x25: return a.params == 0xfffe || a.params == 0xffff;
    case 0x8e: case 0xec: case 0x121: return a.params == 0;
    case 0x1af: return a.params == 0xff00 || a.params == 0xff01;
    default: return false;
    }
}

inline uint16_t Form(Actor a) {
    switch (a.id) {
    case 0x0e: // Octorok volley length. Low byte also distinguishes its projectiles.
        if (a.params == 0 || a.params == 0xff00) return uint16_t((1 + a.roll % 3) << 8);
        break;
    case 0x37: // Skulltulas. Preserve high flags and the fixed third type.
        if (a.params <= 1) return uint16_t(a.roll & 1);
        break;
    case 0x8a: { // Beamos. Vary sight distance by one step, retaining model and collision.
        const int range = a.params >> 8;
        if (range >= 4 && range <= 12 && (a.params & 255) <= 1)
            return uint16_t((std::clamp(range + int(a.roll % 3) - 1, 4, 12) << 8) | (a.params & 255));
        break;
    }
    case 0x13: // no fire or invisible Keese in the pool
        if (a.params == 3 && (a.roll & 1)) return 3;
        if (a.params >= 2 && a.params <= 4) return uint16_t(2 + 2*((a.roll >> 1) & 1));
        break;
    case 0x1af:
        if ((a.params & 0xfffe) == 0xff00) return uint16_t(0xff00 | (a.roll & 1));
        break;
    case 0x90: // ordinary standing ReDeads and Gibdos only
        if (a.params == 0x7f01 || a.params == 0x7f02 || a.params == 0x7ffe) {
            constexpr uint16_t forms[]{0x7f01, 0x7f02, 0x7ffe};
            return forms[a.roll % 3];
        }
        break;
    case 0x113: // retain the encounter and switch, change only armour
        if (a.params >= 0xff01 && a.params <= 0xff03) return uint16_t(0xff01 + a.roll % 3);
        break;
    }
    return a.params;
}

template<class Bus>
unsigned MixRoom(Bus& bus, uint32_t base, uint32_t cmd, unsigned scene, uint32_t seed, bool mq, bool wide = true) {
    uint8_t type, next, n, m;
    uint32_t objects, actors;
    if (cmd > UINT32_MAX - 16 || !bus.Read8(cmd, &type) || type != 0x0b ||
        !bus.Read8(cmd + 8, &next) || next != 1 || !bus.Read8(cmd + 1, &n) ||
        !bus.Read8(cmd + 9, &m) || n > 16 || m == 0 || m > 96 ||
        !bus.Read32(cmd + 4, &objects) || !bus.Read32(cmd + 12, &actors) ||
        (objects & 1) || (actors & 1) || objects > 0x1000000 || actors > 0x1000000 ||
        base > UINT32_MAX - 0x1001000 || objects + 2U*n > actors ||
        base + objects < cmd + 16) return 0;
    objects += base;
    actors += base;
    uint16_t bank[16]{};
    Actor spawns[96]{};
    uint32_t room = Mix(seed ^ (scene << 16) ^ (mq ? 0x84372be5U : 0U) ^ m);
    for (unsigned i = 0; i < n; ++i)
        if (!bus.Read16(objects + i*2, &bank[i])) return 0;
    for (unsigned i = 0; i < m; ++i) {
        auto& a = spawns[i];
        uint32_t at = actors + 16*i;
        uint16_t x, y, z;
        if (!bus.Read16(at, &a.id) || !bus.Read16(at + 14, &a.params) ||
            !bus.Read16(at + 2, &x) || !bus.Read16(at + 4, &y) || !bus.Read16(at + 6, &z)) return 0;
        a.roll = Mix(room ^ (uint32_t(x) << 16) ^ z ^ Mix(y + i*65536U));
        room = Mix(room ^ a.roll);
    }

    struct Edit { uint32_t at; uint16_t old, value; };
    std::array<Edit, 16 + 2*96> edits{};
    unsigned size = 0, changes = 0;
    auto edit = [&](uint32_t at, uint16_t old, uint16_t value) {
        if (old != value) edits[size++] = {at, old, value};
    };
    Species targets[16]{};
    for (unsigned i = 0; i < n; ++i) {
        const auto object = bank[i];
        if (!object || std::count(bank, bank+n, object) != 1) continue;
        // Bari spawn Biri themselves, even if no Biri are in the static list.
        // Leave the Deku Tree supply routes alone. Do not move airborne
        // actors into water, and do not turn outdoor spawns into floor traps.
        if ((object == 0x21 && std::find(bank, bank+n, 0x56) != bank+n) ||
            (object == 0x39 && scene == 0)) continue;
        bool found = false, safe = true;
        for (unsigned j = 0; j < m; ++j) {
            const auto& a = spawns[j];
            if (Object(a.id, wide) != object) continue;
            found = true;
            if (!Independent(a, wide)) safe = false;
        }
        if (!found || !safe) continue;
        auto choose = [&](const auto& group, unsigned kinds) {
            const unsigned start = Mix(room ^ i) % kinds;
            for (unsigned k = 0; k < kinds; ++k) {
                const auto candidate = group[(start + k) % kinds];
                if (candidate.object == object) continue;
                if (std::find(bank, bank+n, candidate.object) != bank+n) continue;
                bool reserved = false;
                for (unsigned t = 0; t < i; ++t)
                    if (targets[t].object == candidate.object) reserved = true;
                if (reserved) continue;
                targets[i] = candidate;
                edit(objects + 2*i, object, candidate.object);
                return;
            }
        };
        if (object == Shell.object || object == Spike.object) choose(Water, unsigned(std::size(Water)));
        else if (object == 8 || object == 0x12 || object == 0x21 || object == 0x5d) choose(Air, unsigned(std::size(Air)));
        else choose(Ground, wide ? unsigned(std::size(Ground)) : FirstGround);
    }
    for (unsigned i = 0; i < m; ++i) {
        const auto& a = spawns[i];
        Actor result = a;
        const auto object = Object(a.id, wide);
        for (unsigned j = 0; object && j < n; ++j) {
            if (bank[j] != object || !targets[j].id) continue;
            result.id = targets[j].id;
            result.params = targets[j].params;
            break;
        }
        // A flying replacement has no guaranteed perch.
        result.params = result.id == 0x13 && a.id != result.id ? uint16_t(2 + 2*(a.roll & 1)) : Form(result);
        if (result.id == a.id && result.params == a.params) continue;
        ++changes;
        edit(actors + 16*i, a.id, result.id);
        edit(actors + 16*i + 14, a.params, result.params);
    }
    for (unsigned i = 0; i < size; ++i) {
        if (bus.Write16(edits[i].at, edits[i].value)) continue;
        while (i) { --i; (void)bus.Write16(edits[i].at, edits[i].old); }
        return 0;
    }
    return changes;
}

template<class Bus>
void Apply(Bus& bus, uint32_t base, uint32_t play, uint32_t command) {
    uint8_t mq;
    uint16_t scene;
    if (!bus.Read16(play + 0x104, &scene)) return;
    const bool dungeon = scene <= 9 || scene == 11 || scene == 13;
    // Omit boss arenas, tower escape, the Trials room and cutscene maps.
    if (!dungeon && scene != 62 && scene != 63 && scene != 64 && (scene < 81 || scene > 100)) return;
    const auto* file = Active(bus, mq);
    if (!file || !(file->Pool & EnemySpecies) || (!dungeon && !(file->Pool & EnemyShuffle))) return;
    const auto count = MixRoom(bus, base, command, scene, file->Seed, mq != 0, file->Rules.Full());
    if (count) std::fprintf(stderr, "TRIAEVUM_VR randomizer: scene %u mixed %u enemy spawns\n",
                            unsigned(scene), count);
}
} // namespace Oot3dA32Window::Randomizer::Enemies
