// What a game's settings open. Most of it is a flag the game already keeps, set as
// each place loads. Three checks read something which also means other things, so
// they see the setting's answer only while they ask.
#pragma once
#include "oot3d_vr_randomizer_settings.h"

#include <cstdio>

namespace Oot3dA32Window::Randomizer {

namespace Gates {
namespace O = Settings;

constexpr uint32_t Save = 0x00587958U;
constexpr uint32_t EventFlags = Save + 0xeecU, InfoFlags = Save + 0xf10U, QuestItems = Save + 0xbcU;
enum Kept : uint32_t { SwitchFlags = 4, ClearFlags = 8, CollectFlags = 12, SpareFlags = 16 };
constexpr uint32_t SceneFlags(unsigned scene, Kept which) { return Save + 0xecU + 28U * scene + which; }
// Nothing in the game uses the fifth word of a scene's flags, and it is saved with
// the rest. The randomizer keeps its own there.
constexpr uint32_t OwnFlags = SceneFlags(0, SpareFlags);
constexpr uint32_t LentFountain = 1;
constexpr uint32_t Stones = 0x001c0000U, Emerald = 0x00040000U, Card = 0x00400000U, Medallions = 0x0000003fU;

template<class Bus>
bool Add(Bus& bus, uint32_t at, uint32_t bits) {
    uint32_t now;
    return bits && bus.Read32(at, &now) && (now & bits) != bits && bus.Write32(at, now | bits);
}
template<class Bus>
bool AddHalf(Bus& bus, uint32_t at, uint16_t bits) {
    uint16_t now;
    return bits && bus.Read16(at, &now) && (now & bits) != bits && bus.Write16(at, uint16_t(now | bits));
}

// Switches of the way to each boss. 3DS numbers, from the rooms of both quests.
constexpr uint32_t Bit(unsigned i) { return 1U << i; }
struct Shortcut { uint8_t Dungeon, Scene; uint32_t Switches, Master, Clear; };
constexpr Shortcut Ways[] = {
    {0, 0, Bit(5) | Bit(6) | Bit(16), 0, Bit(9)},
    {1, 1, Bit(7) | Bit(26), Bit(25), 0},
    {1, 18, Bit(1), 0, 0},
    {2, 2, Bit(29), 0, 0},
    {3, 3, Bit(27) | Bit(16) | Bit(17) | Bit(18), 0, 0},
    {4, 4, Bit(14), 0, 0},
    {6, 7, Bit(27) | Bit(29) | Bit(16), 0, 0},
    {7, 6, Bit(23) | Bit(9) | Bit(11) | Bit(12) | Bit(4), 0, 0},
};

// What Link has of the things which a goal counts
template<class Bus>
bool Reached(Bus& bus, const O::Goal& goal, uint32_t pieces = 0) {
    uint32_t quest;
    uint16_t tokens, health;
    if (!bus.Read32(QuestItems, &quest) || !bus.Read16(Save + 0xe8, &tokens) || !bus.Read16(Save + 0x42, &health)) return false;
    const auto has = [&](uint32_t which) { return unsigned(std::popcount(quest & which)); };
    switch (goal.What) {
    case O::Needs::Nothing: return true;
    case O::Needs::Stones: return has(Stones) >= goal.Count;
    case O::Needs::Medallions: return has(Medallions) >= goal.Count;
    case O::Needs::Rewards: return has(Stones | Medallions) >= goal.Count;
    case O::Needs::Tokens: return tokens >= goal.Count;
    case O::Needs::Hearts: return health / 16U >= goal.Count;
    case O::Needs::Triforces: return pieces >= goal.Count;
    default: return false;
    }
}

// The event flags of the trials in the order of Settings::TrialNames, and the one which
// takes down the tower's barrier. The game sets that itself after the last trial.
constexpr uint8_t TrialFlags[] = {0xbb, 0xbe, 0xbc, 0xbd, 0xad, 0xbf}, TowerFlag = 0xc3, BridgeFlag = 0x4d;

// Where magic beans grow, by the switch which says that one was planted
struct Soil { uint8_t Scene; uint32_t Switches; };
constexpr Soil Beans[] = {{0x53, Bit(3)}, {0x54, Bit(3)}, {0x55, Bit(9)}, {0x57, Bit(1)}, {0x5a, Bit(3)}, {0x5b, Bit(4) | Bit(18)},
                          {0x5c, Bit(24)}, {0x60, Bit(6)}, {0x61, Bit(3)}};
constexpr uint32_t PoePoints = Save + 0xed4U;

// Before the place is made from the save. Each flag stands for itself, so one which
// could not be written is set at the next place.
template<class Bus>
void OnLoad(Bus& bus, const O::Values& rules, uint32_t seed, bool mq) {
    if (rules.Empty()) return;
    unsigned changed = 0;
    const auto event = [&](unsigned word, uint16_t bits) { changed += AddHalf(bus, EventFlags + 2 * word, bits); };
    uint32_t age = 1, quest = 0, own = 0;
    uint16_t letter = 0, zora = 0;
    const bool known = bus.Read32(Save + 4, &age) && bus.Read32(QuestItems, &quest) && bus.Read32(OwnFlags, &own) &&
                       bus.Read16(EventFlags + 8, &letter) && bus.Read16(EventFlags + 6, &zora);
    if (!known) return;

    // Mido believes that he has seen the sword and the shield
    if (rules[O::OpenForest] == O::ForestOpen) event(0, 0x10);
    // With Zelda's letter the guard needs to be shown nothing. The mask shop opens too.
    if (rules[O::KakarikoGate] != O::GateClosed && (letter & 1)) changed += AddHalf(bus, InfoFlags + 14, 0x40);

    const auto door = rules[O::DoorOfTime];
    if (door == O::DoorOpen || (door == O::DoorStones && (quest & Stones) == Stones)) event(4, 0x800);

    const auto fountain = rules[O::ZoraFountain];
    if (fountain == O::FountainOpen) event(3, 8);
    else if (fountain == O::FountainAdult) {
        // Moved for the adult only, unless the child has brought the letter
        if (age == 0 && !(zora & 8)) {
            if (Add(bus, OwnFlags, LentFountain)) event(3, 8);
        } else if (age != 0 && (own & LentFountain) && bus.Write16(EventFlags + 6, uint16_t(zora & ~8U))) {
            (void)bus.Write32(OwnFlags, own & ~LentFountain);
            ++changed;
        }
    }

    const auto fortress = rules[O::GerudoFortress];
    if (fortress != O::FortressNative) {
        const bool open = fortress == O::FortressOpen;
        event(9, open ? 0xf : 0xe);
        changed += Add(bus, SceneFlags(12, SwitchFlags), open ? 0x000f01feU : 0x000d01dcU);
        changed += Add(bus, SceneFlags(12, CollectFlags), open ? 0x0000d400U : 0x0000c400U);
        if (open) changed += Add(bus, QuestItems, Card);
    }

    if (rules.Full()) {
        // Epona was won, and the mask shop's sales are done and paid for.
        if (rules[O::SkipRace]) event(1, 0x100);
        if (rules[O::MaskQuest]) event(8, 0xf000), changed += AddHalf(bus, Save + 0xf0e, 0x0f00);
        if (rules[O::PlantBeans])
            for (const auto& [scene, switches] : Beans) changed += Add(bus, SceneFlags(scene, SwitchFlags), switches);
        // Ruto has met Link, and waits where he put her down.
        if (rules[O::RutoReady] && !mq) changed += AddHalf(bus, InfoFlags + 40, 0x82);
        // The collector begins to count where so many are left to sell until his thousand points.
        const unsigned poes = O::CountsOf(rules, seed).Poes;
        uint32_t points;
        if (poes < 10 && bus.Read32(PoePoints, &points) && !points) changed += bus.Write32(PoePoints, 1000 - 100 * poes);
    }

    const auto goals = O::GoalsOf(rules, seed);
    const auto flag = [&](uint8_t which) { event(which >> 4, uint16_t(1U << (which & 15))); };
    if (goals.Bridge.What == O::Needs::Nothing) flag(BridgeFlag);
    for (unsigned i = 0; i < std::size(TrialFlags); ++i) if (!(goals.Trials & Bit(i))) flag(TrialFlags[i]);
    if (!goals.Trials) flag(TowerFlag);

    const unsigned ways = O::ShortcutMask(rules, seed, mq);
    for (const auto& way : Ways) {
        if (!(ways & Bit(way.Dungeon))) continue;
        changed += Add(bus, SceneFlags(way.Scene, SwitchFlags), way.Switches | (mq ? way.Master : 0));
        changed += Add(bus, SceneFlags(way.Scene, ClearFlags), way.Clear);
    }
    if (changed) std::fprintf(stderr, "TRIAEVUM_VR randomizer: %u setting flags applied\n", changed);
}

// A value which one check sees, put back as soon as it has.
class Loan {
    struct Word { uint32_t At, Mask, Old; };
    std::array<Word, 2> words{};
    unsigned count = 0;
public:
    template<class Bus>
    void Lend(Bus& bus, uint32_t at, uint32_t mask, uint32_t value) {
        uint32_t now;
        if (count == words.size() || !bus.Read32(at, &now) || (now & mask) == value || !bus.Write32(at, (now & ~mask) | value)) return;
        words[count++] = {at, mask, now & mask};
    }
    template<class Bus>
    void Lend(Bus& bus, uint32_t at, uint32_t bits) { Lend(bus, at, bits, bits); }
    template<class Bus>
    void Return(Bus& bus) {
        while (count) {
            const auto& word = words[--count];
            uint32_t now;
            if (bus.Read32(word.At, &now)) (void)bus.Write32(word.At, (now & ~word.Mask) | word.Old);
        }
    }
};
inline Loan Lent;

// EnKo_Init's test of the boy at the forest's exit, and where he stands aside
constexpr uint32_t ExitBoy = 0x003accf4U, ExitBoyMoved = 0x003acd28U;
// BgGateShutter_Init before it reads its two flags, and where it is open
constexpr uint32_t VillageGate = 0x0028a644U, VillageGateOpen = 0x0028a680U;
// The altar in the Temple of Time: whether its door is open, and the way out
constexpr uint32_t Altar = 0x00274978U, AltarLeaves = 0x00274a6cU;
// BgGjyoBridge_TriggerCutscene looks for two medallions and the Light Arrows, and its end
constexpr uint32_t Bridge = 0x003e7c94U, BridgeLeaves = 0x003e7d70U;
constexpr uint32_t Hooks[] = {ExitBoy, ExitBoyMoved, VillageGate, VillageGateOpen, Altar, AltarLeaves, Bridge, BridgeLeaves};

// Whether the altar answers the Song of Time
constexpr bool AltarListens(unsigned door, uint32_t quest, uint8_t ocarina) {
    const bool stones = (quest & Stones) == Stones, ofTime = ocarina == 8;
    switch (door) {
    case O::DoorSong: return true;
    case O::DoorOcarinaSong: return ofTime;
    case O::DoorStonesSong: return stones;
    case O::DoorNative: return stones && ofTime;
    default: return false;
    }
}

// Rules are those of the game being played, or null.
template<class Bus>
void Ask(Bus& bus, uint32_t pc, const O::Values* rules, uint32_t seed) {
    Lent.Return(bus);
    if (pc == ExitBoyMoved || pc == VillageGateOpen || pc == AltarLeaves || pc == BridgeLeaves) return;
    if (!rules || rules->Empty()) return;
    const auto& r = *rules;
    if (pc == ExitBoy && O::ForestOf(r) != O::ForestClosed) Lent.Lend(bus, QuestItems, Emerald);
    if (pc == VillageGate && r[O::KakarikoGate] == O::GateOpen) Lent.Lend(bus, InfoFlags + 12, 0x40U << 16);
    if (pc == Bridge) {
        const auto goal = O::GoalsOf(r, seed).Bridge;
        if (goal.What == O::Needs::Native) return;
        constexpr uint32_t two = 0x18U, slot = Save + 0x8c + 16, shift = 8U * (slot & 3U);
        const bool good = Reached(bus, goal);
        Lent.Lend(bus, QuestItems, two, good ? two : 0);
        if (good) Lent.Lend(bus, slot & ~3U, 0xffU << shift, 0x12U << shift);
    }
    if (pc == Altar) {
        uint32_t quest;
        uint8_t ocarina;
        if (bus.Read32(QuestItems, &quest) && bus.Read8(Save + 0x8c + 7, &ocarina) &&
            !AltarListens(r[O::DoorOfTime], quest, ocarina)) Lent.Lend(bus, EventFlags + 8, 0x800);
    }
}

} // namespace Gates
} // namespace Oot3dA32Window::Randomizer
