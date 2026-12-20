#pragma once
// The options which save the player time, and a few which change how things behave.
// What they set once and for all is in gates.h. This is what goes on in the game:
// before and after the step of an actor, and between two frames.
#include "oot3d_vr_randomizer_gates.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace Oot3dA32Window::Randomizer::Timesavers {

namespace O = Settings;
using Gates::Save;

constexpr uint16_t Chest = 0x0a, Arrow = 0x16, MudWall = 0x59, Ship = 0xb0, RedIce = 0xef, BlueFire = 0xf0, Racer = 0x122,
                   CuccoLady = 0x13c, PierreSpot = 0x1c9;
constexpr bool Cares(uint16_t id) {
    return id == Chest || id == MudWall || id == Ship || id == RedIce || id == Racer || id == PierreSpot;
}

// EnNiwLady has counted the cuccos in her pen and looks whether they are all there.
// R4 is 0x800 into her actor.
constexpr uint32_t CuccosCounted = 0x0017941cU;
template<class Bus>
void CountCuccos(Bus& bus, uint32_t r4, unsigned goal) {
    uint16_t count;
    if (goal >= 7 || !bus.Read16(r4 + 0x58, &count)) return;
    (void)bus.Write16(r4 + 0x58, uint16_t(count >= goal ? 7 : std::min<unsigned>(count, 6)));
}

// Where a way leads instead. From Ganondorf straight to the last fight, and from the
// castle's grounds into the courtyard.
constexpr uint16_t Instead(const O::Values& rules, uint16_t entrance) {
    if (!rules.Full()) return entrance;
    if (entrance == 0x43f && rules[O::SkipTower]) return 0x517;
    if (entrance == 0x7a && rules[O::SkipStealth]) return 0x5f0;
    return entrance;
}

// A chest's kind is how it comes to be there and how large it is. Those which wait for
// a song or a switch only come in one size.
enum class Look { Large, Small, BossKey };
constexpr unsigned KindFor(unsigned kind, Look look) {
    constexpr uint8_t pairs[][2] = {{0, 5}, {1, 7}, {3, 8}, {4, 6}, {12, 13}};
    if (kind == 2) kind = 0;
    for (const auto& [large, small] : pairs)
        if (kind == large || kind == small) return look == Look::Small ? small : look == Look::BossKey && !large ? 2U : large;
    return kind;
}
// Before it starts
template<class Bus>
void Dress(Bus& bus, uint32_t chest, Look look) {
    uint16_t params;
    if (!bus.Read16(chest + 0x1c, &params)) return;
    const auto now = uint16_t((params & 0xfff) | KindFor(params >> 12, look) << 12);
    if (now != params) (void)bus.Write16(chest + 0x1c, now);
}

template<class Bus>
float Number(Bus& bus, uint32_t at) {
    uint32_t bits = 0;
    (void)bus.Read32(at, &bits);
    return std::bit_cast<float>(bits);
}

// What an actor's step needs to know about the game
struct Around {
    uint32_t Play = 0;
    uint16_t Scene = 0;
    bool RaceWon = false, RaceHeart = false;    // The chest and the heart piece at the end of Dampé's race
    uint32_t Fake = 0;                          // Room for a stand-in of an actor
};

class Steps {
    // What was lent to one step: the ocarina's mode, and Pierre's song
    uint32_t lent = 0;
    uint16_t mode = 0;
    bool song = false;

    static constexpr uint32_t SongLearned = Gates::EventFlags + 18;

public:
    template<class Bus>
    void Before(Bus& bus, const O::Values& rules, const Around& in, uint16_t id, uint32_t actor) {
        uint32_t step = 0;
        uint16_t params = 0;
        (void)bus.Read16(actor + 0x1c, &params);
        switch (id) {
        case Chest:
            // Seen through the lens alone, as the game's own hidden ones
            if (rules[O::HiddenChests] && bus.Read32(actor + 4, &step)) (void)bus.Write32(actor + 4, step | 0x80U);
            break;
        case Ship:
            if (rules[O::FastBoat] && bus.Read32(actor + 0x1bc, &step) && step == 0x003dfa20U && Number(bus, actor + 0x6c) < ShipSpeed)
                (void)bus.Write32(actor + 0x6c, std::bit_cast<uint32_t>(ShipSpeed));
            break;
        case Racer: {
            // He looks for the hookshot to know whether his chest was opened.
            uint16_t took = 0;
            bool again = in.RaceWon;
            if (rules[O::ShortGames] && !again && bus.Read32(actor + 0xb18, &step) && step == 0x00158c68U &&
                bus.Read16(Save + 0x1560, &took) && took <= 60 && !in.RaceHeart) {
                // Both at once: his chest in the last room, and the prize for a fast race
                uint32_t clear;
                if (bus.Read32(in.Play + 0x2240, &clear)) (void)bus.Write32(in.Play + 0x2240, clear | 1U << 4);
                again = true;
            }
            (void)bus.Write8(actor + 0xb1c, again);
            break;
        }
        case RedIce: if (rules[O::BlueArrows]) Melt(bus, in, actor); break;
        case MudWall:
            // Ice arrows count among what can break it.
            if (rules[O::BlueArrows] && in.Scene == 1 && (params >> 13 & 3) < 2 && bus.Read32(actor + 0x1e4, &step) && (step & 0x48U) == 0x48U)
                (void)bus.Write32(actor + 0x1e4, step | IceArrow);
            break;
        case PierreSpot: Call(bus, rules, in, actor); break;
        default: break;
        }
    }
    template<class Bus>
    void After(Bus& bus, uint32_t actor) {
        if (!lent || lent != actor) return;
        lent = 0;
        uint16_t now;
        // He puts the ocarina away himself when he comes.
        if (mode && bus.Read16(playing, &now) && now == 0xb) (void)bus.Write16(playing, mode);
        if (song && bus.Read16(SongLearned, &now)) (void)bus.Write16(SongLearned, uint16_t(now & ~0x1000U));
        mode = 0, song = false;
    }
    void Forget() { lent = 0, mode = 0, song = false; }

private:
    static constexpr float ShipSpeed = 10.0F;
    static constexpr uint32_t IceArrow = 0x1000U;
    uint32_t playing = 0;

    // Red ice asks whether blue fire touched it. Its two shapes are 0x1c0 and 0x218 into it.
    template<class Bus>
    void Melt(Bus& bus, const Around& in, uint32_t actor) {
        for (uint32_t shape : {actor + 0x1c0U, actor + 0x218U}) {
            uint8_t hit = 0;
            uint16_t id = 0, kind = 0;
            uint32_t by = 0;
            if (!bus.Read8(shape + 0x11, &hit)) continue;
            // What Link shoots goes through the first one otherwise.
            if (shape == actor + 0x1c0U && (hit & 0x21U) == 0x21U && !(hit & 8U)) (void)bus.Write8(shape + 0x11, hit |= 8U);
            if (!(hit & 2U) || !bus.Read32(shape + 8, &by) || !by || !bus.Read16(by, &id) || id != Arrow || !bus.Read16(by + 0x1c, &kind) || kind != 4)
                continue;
            (void)bus.Write16(in.Fake, BlueFire);
            (void)bus.Write32(actor + 0x1c8U, in.Fake);
            if (bus.Read8(actor + 0x1d1U, &hit)) (void)bus.Write8(actor + 0x1d1U, hit | 2U);
            return;
        }
    }
    // Pierre comes once his song was played nearby. Here it is enough to take out the ocarina.
    template<class Bus>
    void Call(Bus& bus, const O::Values& rules, const Around& in, uint32_t actor) {
        uint16_t now = 0, learned = 0;
        uint32_t player = 0, doing = 0;
        playing = in.Play + 0x2b7eU;
        if (!rules[O::Scarecrow] || !bus.Read16(playing, &now) || !now || now == 0xb || now == 4 ||
            !bus.Read32(in.Play + 0x20acU, &player) || !player || !bus.Read32(player + 0x1714U, &doing) || !(doing & 0x08000000U) ||
            !bus.Read16(SongLearned, &learned)) return;
        if (!(learned & 0x1000U)) {
            if (rules[O::Scarecrow] != O::ScarecrowFree) return;
            (void)bus.Write16(SongLearned, uint16_t(learned | 0x1000U));
            song = true;
        }
        lent = actor, mode = now;
        (void)bus.Write16(playing, 0xb);
    }
};

// Between two frames
// Rolling into something hurts. The action of the roll notes the bump, after which it only bounces back.
class Bonking {
    bool hurt = false;

public:
    static constexpr uint32_t Rolling = 0x00492a5cU;
    void Forget() { *this = {}; }
    template<class Bus>
    void Update(Bus& bus, const O::Values& rules, uint32_t player) {
        const unsigned how = rules[O::Bonks];
        uint32_t action = 0;
        uint16_t bump = 0, health = 0;
        if (!how || !bus.Read32(player + 0x1708U, &action) || !bus.Read16(player + 0x2238U, &bump)) return;
        const bool now = action == Rolling && bump;
        if (now && !hurt && bus.Read16(Save + 0x44, &health)) {
            constexpr uint16_t costs[] = {0, 4, 8, 16, 32, 0xffff};
            (void)bus.Write16(Save + 0x44, health > costs[how] ? uint16_t(health - costs[how]) : 0);
        }
        hurt = now;
    }
};

class Wearing {
    int16_t pace = 0, given = 0;        // The game's own running speed, and what was made of it
    uint8_t mask = 0, settling = 0;
    uint32_t game = 0;
    bool arrived = false;

public:
    // Another area is made, where Link begins without his mask. He has it back once he stands there.
    void Arrive() { settling = 3, arrived = true; }
    static constexpr uint8_t BunnyHood = 4;

    template<class Bus>
    void Update(Bus& bus, const O::Values& rules, uint32_t seed, uint32_t player) {
        uint8_t now = 0;
        if (seed != game) *this = {}, game = seed;
        if (!bus.Read8(player + 0x1b7U, &now)) return;
        if (settling && --settling) return;
        if (rules[O::KeepMasks]) {
            // Still his, and he is still a child
            uint32_t adult = 1;
            uint8_t owned = 0;
            if (arrived && mask && !now && bus.Read32(Save + 4, &adult) && adult && bus.Read8(Save + 0x8c + 23, &owned) && owned == 0x23 + mask)
                (void)bus.Write8(player + 0x1b7U, now = mask);
            mask = now;
        }
        arrived = false;
        if (!rules[O::FastHood] && !given) return;
        uint32_t table;
        uint16_t word;
        if (!bus.Read32(0x0051b2f4U, &table) || !table || !bus.Read16(table + 0x6eU, &word)) return;
        const auto speed = int16_t(word);
        if (!given || speed != given) pace = speed;
        const auto wants = int16_t(rules[O::FastHood] && now == BunnyHood ? pace * 3 / 2 : pace);
        if (speed != wants) (void)bus.Write16(table + 0x6eU, uint16_t(wants));
        given = wants;
    }
};

} // namespace Oot3dA32Window::Randomizer::Timesavers
