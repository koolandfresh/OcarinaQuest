#pragma once
#include <cstdint>

namespace Oot3dA32Window::Randomizer::Starting {

// OQ12. Each progressive choice stores the number selected. Unused bits
// and unsupported levels are rejected on load, never silently clamped.
struct Field {
    unsigned shift, maximum;
    constexpr uint64_t Mask() const {
        return uint64_t(maximum > 15 ? 31 : maximum > 3 ? 15 : maximum > 1 ? 3 : 1) << shift;
    }
    constexpr unsigned Get(uint64_t value) const { return unsigned((value & Mask()) >> shift); }
    constexpr uint64_t Set(uint64_t value, unsigned count) const {
        return (value & ~Mask()) | (uint64_t(count) << shift);
    }
};
constexpr Field Hearts{0,17}, Sword{5,1}, TwoHanded{6,2}, Boots{8,1}, Magic{9,2},
                Strength{11,3}, Scale{13,2}, Wallet{15,2}, Defense{17,1},
                Sticks{18,2}, Nuts{20,2}, Bombs{22,3}, Bow{24,3}, Sling{26,3},
                Ocarina{28,2}, Chus{30,1}, Hook{31,2}, Boom{33,1}, Lens{34,1},
                Beans{35,1}, Hammer{36,1};
constexpr Field Items[] = {Sword, TwoHanded, Boots, Magic, Strength, Scale, Wallet, Defense,
                           Sticks, Nuts, Bombs, Bow, Sling, Ocarina, Chus, Hook, Boom, Lens, Beans, Hammer};
constexpr uint64_t All = [] {
    uint64_t mask = Hearts.Mask();
    for (auto item : Items) {
        if (item.Mask() & mask) return uint64_t(0);
        mask |= item.Mask();
    }
    return mask;
}();
static_assert(All == (uint64_t(1) << 37) - 1);
constexpr Field RandomEnabled{37,1}, RandomCount{38,10};
constexpr unsigned TypeShift = 42;
constexpr uint64_t TypeMask = 63ULL << TypeShift;
constexpr uint64_t RandomMask = RandomEnabled.Mask() | (15ULL << RandomCount.shift) | TypeMask;
constexpr const char* Types[] = {"Songs", "Bombchus", "Deku/Hylian Shields",
                                 "Deku Stick/Nut Upgrades", "Health Upgrades", "Junk Items"};
// OQ13 stores gameplay rules above the original 48 inventory bits.
// Zero always preserves native damage, including Master Quest.
constexpr unsigned DamageShift = 48;
constexpr uint64_t DamageMask = 7ULL << DamageShift;
constexpr uint64_t HeroMode = 1ULL << 51;
constexpr uint64_t GameplayMask = HeroMode | DamageMask;
constexpr const char* DamageLabels[] = {"Half", "Normal", "Double", "Quadruple", "OHKO"};
constexpr unsigned DamageIndex(uint64_t flags) {
    return (unsigned((flags & DamageMask) >> DamageShift) + 1) % 5;
}
constexpr uint64_t NextDamage(uint64_t flags) {
    return (flags & ~DamageMask) | (uint64_t(DamageIndex(flags)) << DamageShift);
}
constexpr bool Valid(uint64_t value) {
    if (((value & ~HeroMode) >> DamageShift) >= 5 || Hearts.Get(value) > Hearts.maximum ||
        ((value & RandomMask) && !RandomEnabled.Get(value)) || RandomCount.Get(value) > RandomCount.maximum) return false;
    for (auto item : Items) if (item.Get(value) > item.maximum) return false;
    return true;
}
constexpr unsigned Count(uint64_t value) {
    unsigned result = 0;
    for (auto item : Items) result += item.shift == TwoHanded.shift ? unsigned(item.Get(value) != 0) : item.Get(value);
    return result;
}
constexpr unsigned HeartCount(uint64_t value) { return 3 + Hearts.Get(value); }
constexpr unsigned Capacity(uint64_t value) {
    const unsigned level = Wallet.Get(value);
    return level == 2 ? 500 : level ? 200 : 99;
}
constexpr uint16_t Gear(uint64_t value) {
    return (Sword.Get(value) ? 1 : 0) | (TwoHanded.Get(value) ? 4 : 0) | (Boots.Get(value) ? 0x2000 : 0);
}

} // namespace Oot3dA32Window::Randomizer::Starting
