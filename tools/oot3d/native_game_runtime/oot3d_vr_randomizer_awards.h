// What a check hands over once Link collects it. The game still shows the item,
// stores it and sets the check's own flag. These rules only choose which of its
// get-item entries to use, from the inventory at that moment. Nothing is stored
// in the save or beside it, so a reload or a copied file cannot repeat or lose an
// award.
#pragma once
#include "oot3d_vr_randomizer_locations.h"

namespace Oot3dA32Window::Randomizer {

// Get-item IDs 1 to 0x7b are the game's own. These follow them and depend on
// what Link owns. Never renumber them, and never pass one to the game.
enum Reward : uint8_t {
    ProgressiveHookshot = 0x80, ProgressiveStrength, ProgressiveBombBag, ProgressiveBow, ProgressiveSlingshot,
    ProgressiveWallet, ProgressiveScale, ProgressiveSticks, ProgressiveNuts, ProgressiveOcarina, RewardEnd
};
constexpr uint8_t LastNativeReward = 0x7b, BlueRupee = 0x4d, NoAward = 0;

// The parts of the save which decide an award.
struct Inventory {
    uint8_t Items[24];
    uint32_t Upgrades;
    uint16_t HealthCapacity;

    constexpr unsigned Upgrade(unsigned shift, unsigned mask = 7) const { return (Upgrades >> shift) & mask; }
    // Bottles fill slots 18 to 21. 0x14 is an empty one.
    constexpr bool BottleSlot(uint8_t wanted) const {
        for (unsigned slot = 18; slot < 22; ++slot) if (Items[slot] == wanted) return true;
        return false;
    }
};

struct Upgrade {
    uint8_t Reward, Levels[3];
    constexpr unsigned Count() const { return Levels[2] ? 3 : 2; }
};
constexpr Upgrade Upgrades[] = {
    {ProgressiveHookshot, {0x08, 0x09}}, {ProgressiveStrength, {0x54, 0x35, 0x36}},
    {ProgressiveBombBag, {0x32, 0x33, 0x34}}, {ProgressiveBow, {0x04, 0x30, 0x31}},
    {ProgressiveSlingshot, {0x05, 0x60, 0x7b}}, {ProgressiveWallet, {0x45, 0x46}},
    {ProgressiveScale, {0x37, 0x38}}, {ProgressiveSticks, {0x77, 0x78}},
    {ProgressiveNuts, {0x79, 0x7a}}, {ProgressiveOcarina, {0x3b, 0x0c}}
};
static_assert(std::size(Upgrades) == RewardEnd - ProgressiveHookshot);

// How many steps of an upgrade Link has.
constexpr unsigned Owned(const Inventory& save, uint8_t upgrade) {
    switch (upgrade) {
    case ProgressiveHookshot: return save.Items[9] == 0x0b ? 2 : save.Items[9] == 0x0a;
    case ProgressiveStrength: return save.Upgrade(6);
    case ProgressiveBombBag: return save.Upgrade(3);
    case ProgressiveBow: return save.Upgrade(0);
    case ProgressiveSlingshot: return save.Upgrade(14);
    case ProgressiveWallet: return save.Upgrade(12, 3);
    case ProgressiveScale: return save.Upgrade(9);
    // The first stick or nut brings the smallest capacity with it.
    case ProgressiveSticks: return save.Upgrade(17) > 1 ? save.Upgrade(17) - 1 : 0;
    case ProgressiveNuts: return save.Upgrade(20) > 1 ? save.Upgrade(20) - 1 : 0;
    case ProgressiveOcarina: return save.Items[7] == 8 ? 2 : save.Items[7] == 7;
    default: return 0;
    }
}

// The get-item ID to hand over for a reward. NoAward means that Link has no room
// for it now. The check then has to stay uncollected until he does.
constexpr uint8_t Resolve(const Inventory& save, uint8_t reward) {
    for (const auto& upgrade : Upgrades) {
        const unsigned owned = std::min(Owned(save, upgrade.Reward), upgrade.Count());
        // One copy too many hands over the best one again and refills it.
        if (reward == upgrade.Reward) return upgrade.Levels[std::min(owned, upgrade.Count() - 1)];
        for (unsigned i = 0; i < upgrade.Count(); ++i)
            // The game stores a lesser item over a better one. Only the first
            // bow and bomb bag leave an upgraded capacity alone.
            if (reward == upgrade.Levels[i] && owned > i + 1 && reward != 0x04 && reward != 0x32)
                return upgrade.Levels[owned - 1];
    }
    switch (reward) {
    // Ammunition before its weapon is worth a blue rupee, as in the game's chests.
    case 0x49: case 0x4a: case 0x4b: return save.Upgrade(0) ? reward : BlueRupee;
    case 0x01: case 0x65: case 0x66: case 0x67: case 0x68: return save.Upgrade(3) ? reward : BlueRupee;
    case 0x3c: case 0x69: return save.Upgrade(14) ? reward : BlueRupee;
    // With no space left these would replace the first bottle. A refill with no
    // bottle to go in would do the same, or bring a free bottle with it.
    case 0x0f: case 0x14: case 0x15: return save.BottleSlot(0xff) ? reward : NoAward;
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x50:
    case 0x6c: case 0x6d: case 0x6e: case 0x6f: case 0x70:
        return save.BottleSlot(0x14) ? reward : BlueRupee;
    // Twenty hearts are all that the game can hold.
    case 0x3d: case 0x3e: case 0x4f: case 0x76: return save.HealthCapacity < 0x140 ? reward : BlueRupee;
    default: return reward <= LastNativeReward ? reward : NoAward;
    }
}

// Which check an actor's get-item offer belongs to. The flag is the one which
// the actor sets once its item is taken. Gifts are not matched here: several
// depend on the actor and on what Link owns, so each needs its own rule.
constexpr uint16_t ChestActor = 0x0a, ItemActor = 0x15, BossHeartActor = 0x5f, ScrubActor = 0x11a, CowActor = 0x1c6;
constexpr const Location* Identify(bool mq, uint16_t scene, uint16_t actor, uint16_t flag, int offered) {
    if (scene > 0xff || flag > 0xff) return nullptr;
    if (actor == ChestActor) return offered < 0 ? FindLocation(mq, scene, flag) : nullptr;
    if (offered <= 0) return nullptr;
    if (actor == ItemActor) return flag ? FindLocation(mq, scene, flag, FreestandingSource) : nullptr;
    return actor == BossHeartActor ? FindLocation(mq, scene, offered, BossHeartSource) : nullptr;
}

} // namespace Oot3dA32Window::Randomizer
