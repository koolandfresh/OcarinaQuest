#pragma once

#include "oot3d_vr_randomizer_plan.h"

#include <cstdio>
#include <string>
#include <string_view>

namespace Oot3dA32Window::Randomizer {

// One keypad for both quests. Version 1 carries the quest, the six-digit
// seed, seven digits of rule bits and a Luhn check digit. No save metadata.
constexpr unsigned CodeDigits = 16;
// Version 2 uses two more bank digits (2/3) for the high rule bit.
// Keep the same keypad length and every OQ1–5 code byte-for-byte.
// Prefixes 3 and 4 carry bits 24 and 25, keeping the same keypad.
// Each pair of bank digits carries one Normal/MQ pair.
// Prefixes 5 and 6 add species mixing without reinterpreting an existing code.
static_assert(MaxSeed < 1000000 && OQ8Options < (1U << 27));
// Prefix 7 carries a full rule word and location mask. Prefix 8 adds
// starting inventory. Older codes stay short.
constexpr unsigned ExtendedDigits = 24, InventoryDigits = 32, LoadoutDigits = 48;
static_assert(StarterMask < 100000000U);
// 06 and 07 are Normal and Master Quest with the settings of _settings.h. Two
// digits count the groups which follow, so these codes grow with what is chosen.
constexpr bool OpenCode(std::string_view digits) {
    return digits.size() > 1 && digits[0] == '0' && (digits[1] == '6' || digits[1] == '7');
}
constexpr unsigned CodeLength(std::string_view digits) {
    if (OpenCode(digits) && digits.size() >= 4) return 12 + 4 * ((digits[2] - '0') * 10U + unsigned(digits[3] - '0'));
    return digits.empty() ? CodeDigits : digits.front() == '0' ? LoadoutDigits : (digits.front() == '8' || digits.front() == '9') ? InventoryDigits :
           digits.front() == '7' ? ExtendedDigits : CodeDigits;
}
constexpr unsigned CodeVersion(unsigned pool) {
    if (pool & EnemySpecies) return (pool & CrossDoors) ? 6 : 5;
    return (pool & CrossDoors) ? 4 : (pool & RegionalStart) ? 3 : pool > OQ5Options ? 2 : 1;
}

inline char CodeCheckDigit(std::string_view payload) {
    unsigned sum = 0;
    bool twice = true;
    for (auto it = payload.rbegin(); it != payload.rend(); ++it) {
        const unsigned digit = (*it - '0') * (twice ? 2 : 1);
        sum += digit > 9 ? digit - 9 : digit;
        twice = !twice;
    }
    return char('0' + (10 - sum % 10) % 10);
}

// All of a game's choices as one row of bits: the pool, its exclusions, the two
// words of starting items and the settings. Cut into words of 13 bits, each a
// group of four digits. One word says which of the next 13 words are there, and
// the first word says the same for those. Only what differs from a new game's
// defaults is in there. A change to those defaults needs a new version digit.
namespace Wire {
constexpr unsigned Word = 13, Head = 1 + 6 + 4, Legacy = Word * Word;
constexpr unsigned Words = Word + (Settings::MaxBits + Word - 1) / Word;
constexpr unsigned Blocks = (Words + Word - 1) / Word;
// The last bit of the first word: a count and that many excluded locations at the end
constexpr unsigned Excludes = 1U << (Word - 1);
static_assert(Blocks < Word && Settings::Marks::Size < (1U << Word) && 31 + 16 + 30 + 52 <= Legacy);
using Packed = std::array<uint16_t, Blocks * Word>;

// Calls part(value, width) for each of the fixed fields in turn.
template<class Part>
constexpr void Fields(Layout& world, Part&& part) {
    uint64_t pool = world.Pool, excluded = world.Excluded, starter = world.Starter;
    part(pool, 31);
    part(excluded, 16);
    part(starter, 30);
    part(world.Extras, 52);
    world.Pool = unsigned(pool), world.Excluded = unsigned(excluded), world.Starter = unsigned(starter);
}
inline Packed Pack(Layout world) {
    Packed out{};
    const auto put = [&](unsigned at, bool on) { if (on) out[at / Word] |= uint16_t(1U << (at % Word)); };
    unsigned at = 0;
    Fields(world, [&](uint64_t& value, unsigned width) {
        for (unsigned i = 0; i < width; ++i) put(at++, (value >> i) & 1);
    });
    for (unsigned i = 0; i < Settings::UsedBits; ++i) put(Legacy + i, world.Rules.Bits(i, 1));
    return out;
}
inline void Compare(Packed& words, bool mq) {
    const auto base = Pack(NewGame(mq));
    for (unsigned i = 0; i < words.size(); ++i) words[i] ^= base[i];
}
// False if a bit has no meaning.
inline bool Unpack(const Packed& in, Layout& world) {
    const auto bit = [&](unsigned at) { return uint64_t(in[at / Word] >> (at % Word)) & 1U; };
    unsigned at = 0;
    Fields(world, [&](uint64_t& value, unsigned width) {
        value = 0;
        for (unsigned i = 0; i < width; ++i) value |= bit(at++) << i;
    });
    for (; at < Legacy; ++at) if (bit(at)) return false;
    world.Rules = {};
    for (unsigned i = 0; Legacy + i < in.size() * Word; ++i) {
        if (!bit(Legacy + i)) continue;
        if (i >= Settings::MaxBits) return false;
        world.Rules.Put(i, 1, 1);
    }
    return Settings::Valid(world.Rules);
}
} // namespace Wire

// The digits after the head: presence words and the words which are not empty.
inline std::string OpenShareCode(const Layout& world, uint32_t seed) {
    auto words = Wire::Pack(world);
    Wire::Compare(words, world.Mq);
    std::string body;
    unsigned top = 0, groups = 1;
    const auto add = [&](unsigned word) {
        char digits[16];
        std::snprintf(digits, sizeof(digits), "%04u", word);
        body += digits;
        ++groups;
    };
    for (unsigned block = 0; block < Wire::Blocks; ++block) {
        unsigned present = 0;
        for (unsigned i = 0; i < Wire::Word; ++i) present |= unsigned(words[block * Wire::Word + i] != 0) << i;
        if (!present) continue;
        top |= 1U << block;
        add(present);
        for (unsigned i = 0; i < Wire::Word; ++i)
            if (present & (1U << i)) add(words[block * Wire::Word + i]);
    }
    if (const unsigned shut = world.Shut.Count()) {
        top |= Wire::Excludes;
        add(shut);
        for (unsigned i = 0; i < Settings::Marks::Size; ++i) if (world.Shut.Has(i)) add(i + 1);
    }
    // Too many choices for a code
    if (groups > 99) return {};
    char head[32];
    std::snprintf(head, sizeof(head), "0%u%02u1%06u%04u", 6 + unsigned(world.Mq), groups, unsigned(seed), top);
    body.insert(0, head);
    return body + CodeCheckDigit(body);
}

// Read the digits of such a code without judging its rules.
inline const char* ReadOpenCode(std::string_view digits, Layout& world, uint32_t& seed) {
    constexpr const char* bad = "Invalid rules for this code version.";
    unsigned at = 4;
    const auto number = [&](unsigned width) {
        unsigned value = 0;
        while (width--) value = value * 10 + unsigned(digits[at++] - '0');
        return value;
    };
    if (number(1) != 1) return "This code is for another version.";
    seed = number(6);
    bool short_ = false;
    const auto word = [&]() -> unsigned {
        if (at + 4 >= digits.size()) { short_ = true; return 0; }
        const unsigned value = number(4);
        // A word holds 13 bits and an empty one is left out.
        if (!value || value >= (1U << Wire::Word)) short_ = true;
        return value;
    };
    Wire::Packed words{};
    // Alone, the first word can be empty: the defaults.
    const bool defaults = digits.size() == 16 && digits.substr(at, 4) == "0000";
    const unsigned top = defaults ? number(4) : word();
    if (short_ || ((top & ~Wire::Excludes) >> Wire::Blocks)) return bad;
    for (unsigned block = 0; block < Wire::Blocks; ++block) {
        if (!(top & (1U << block))) continue;
        const unsigned present = word();
        for (unsigned i = 0; i < Wire::Word; ++i)
            if (present & (1U << i)) words[block * Wire::Word + i] = uint16_t(word());
    }
    if (top & Wire::Excludes)
        for (unsigned left = word(), last = 0; left && !short_; --left) {
            const unsigned place = word();
            if (place <= last || place > Settings::Marks::Size) return bad;
            world.Shut.Set((last = place) - 1);
        }
    if (short_ || at + 1 != digits.size()) return bad;
    Wire::Compare(words, world.Mq);
    if (!Wire::Unpack(words, world)) return "This build does not support those rules.";
    return world.Rules.Empty() ? bad : nullptr;
}

inline std::string ShareCode(Layout world, uint32_t seed) {
    if (!seed || seed > MaxSeed || !ValidOptions(world.Pool)) return {};
    if (world.Excluded & ~Excludable(world) || !OneGenerator(world)) return {};
    char payload[64];
    if (!ValidSettings(world.Pool, world.Starter)) return {};
    if (!world.Rules.Empty())
        return Settings::Valid(world.Rules) && Starting::Valid(world.Extras) ? OpenShareCode(world, seed) : std::string();
    // Prefix 0 is reserved for OQ12. Keep earlier codes byte-for-byte.
    if (world.Extras) {
        if (!Starting::Valid(world.Extras)) return {};
        constexpr uint64_t radix = 100000000000000ULL;
        const auto inventory = world.Extras & ~Starting::GameplayMask;
        // The 48-digit wire format has a spare top bit in its pool word.
        static_assert(!(PlayableOptions & 0x80000000U));
        const unsigned wirePool = world.Pool | ((world.Extras & Starting::HeroMode) ? 0x80000000U : 0U);
        const unsigned bank = unsigned(world.Mq) + 2 * unsigned(inventory / radix);
        // Ten decimal digits hold all 30 starting flags plus the damage setting.
        static_assert(SettingsMask == (1U << 30) - 1);
        const auto settings = world.Starter | (((world.Extras & Starting::DamageMask) >> Starting::DamageShift) << 30);
        std::snprintf(payload, sizeof(payload), "0%u%06u%010u%05u%010llu%014llu", bank,
                      unsigned(seed), wirePool, world.Excluded, static_cast<unsigned long long>(settings),
                      static_cast<unsigned long long>(inventory % radix));
        return std::string(payload) + CodeCheckDigit(payload);
    }
    if (world.Starter & ~StarterMask) {
        // Prefix 9 keeps the keypad at 32 digits. Two bank values per
        // layout encode max rupees. The remaining 43 bits fit 13 digits.
        static_assert(Layout{true}.MainSize() <= 14 && Layout{false}.MainSize() <= 14);
        const auto flags = (uint64_t(world.Starter & ~MaxRupees) << 14) | world.Excluded;
        const unsigned bank = unsigned(world.Mq) | (world.Starter & MaxRupees ? 2U : 0U);
        std::snprintf(payload, sizeof(payload), "9%u%06u%010u%013llu", bank,
                      unsigned(seed), world.Pool, static_cast<unsigned long long>(flags));
        return std::string(payload) + CodeCheckDigit(payload);
    }
    if (world.Starter) {
        std::snprintf(payload, sizeof(payload), "8%u%06u%010u%05u%08u", unsigned(world.Mq),
                      unsigned(seed), world.Pool, world.Excluded, world.Starter);
        return std::string(payload) + CodeCheckDigit(payload);
    }
    if (world.Excluded || (world.Pool & TimeMask)) {
        std::snprintf(payload, sizeof(payload), "7%u%06u%010u%05u", unsigned(world.Mq), unsigned(seed), world.Pool, world.Excluded);
        return std::string(payload) + CodeCheckDigit(payload);
    }
    const unsigned version = CodeVersion(world.Pool);
    const unsigned bank = unsigned(world.Mq) + 2 * ((world.Pool >> 23) & 3U);
    std::snprintf(payload, sizeof(payload), "%u%u%06u%07u", version, bank, unsigned(seed), world.Pool & 0x7fffffU);
    return std::string(payload) + CodeCheckDigit(payload);
}

inline std::string GroupCode(std::string_view digits) {
    std::string text;
    for (unsigned i = 0; i < CodeLength(digits); ++i) {
        if (i && i % 4 == 0) text += "  ";
        text += i < digits.size() ? digits[i] : '-';
    }
    return text;
}

constexpr const char* UnusableCode = "This seed and these rules cannot be used together.";

// Read the code of any game, also one which a new game no longer accepts. Rules.Mq
// is the quest which it has to be for. Return a player-facing reason for rejection.
// Only change the current selection after checking the entire code.
inline const char* ReadCode(std::string_view digits, uint32_t& seed, Layout& rules) {
    const bool mq = rules.Mq;
    if (digits.size() != CodeLength(digits) || digits.find_first_not_of("0123456789") != std::string_view::npos)
        return "Enter all digits.";
    if (CodeCheckDigit(digits.substr(0, digits.size() - 1)) != digits.back())
        return "Check the digits and try again.";
    if (OpenCode(digits)) {
        Layout read{digits[1] == '7'};
        uint32_t candidate = 0;
        if (read.Mq != mq) return mq ? "Use this code in Normal." : "Use this code in Master Quest.";
        if (const char* error = ReadOpenCode(digits, read, candidate)) return error;
        if (!ValidOptions(read.Pool) || !Starting::Valid(read.Extras) || !ValidSettings(read.Pool, read.Starter))
            return "This build does not support those rules.";
        Rewards test{};
        Layout playable = read;
        // Placing a full pool takes a while. That is left to whoever plays it.
        if (read.Rules.Full() ? !Playable(playable, candidate) : !Generate(read, candidate, test)) return UnusableCode;
        seed = candidate, rules = read;
        return nullptr;
    }
    const bool longCode = digits[0] == '0';
    const unsigned bank = digits[1] - '0';
    const bool extended = longCode || digits[0] >= '7';
    const bool packed = digits[0] == '9';
    if (bank > (longCode ? 5U : packed ? 3U : extended || digits[0] == '1' ? 1U : digits[0] == '2' ? 3U : 7U)) return "Unknown quest layout.";
    if (bool(bank & 1) != mq)
        return mq ? "Use this code in Normal." : "Use this code in Master Quest.";
    const auto number = [](std::string_view field) {
        uint64_t value = 0;
        for (char c : field) value = value * 10 + unsigned(c - '0');
        return value;
    };
    const unsigned candidate = unsigned(number(digits.substr(2, 6)));
    const auto low = number(digits.substr(8, extended ? 10 : 7));
    const auto flags = packed ? number(digits.substr(18, 13)) : 0;
    if (flags >= (1ULL << 43)) return "Invalid settings.";
    const unsigned excluded = packed ? unsigned(flags & 0x3fffU) : extended ? unsigned(number(digits.substr(18, 5))) : 0U;
    if (low > UINT32_MAX || (!extended && low >= (1U << 23))) return "Invalid rules for this code version.";
    const unsigned pool = longCode ? unsigned(low) & 0x7fffffffU : extended ? unsigned(low) : unsigned(low) | ((bank >> 1) << 23) |
                          (digits[0] == '4' || digits[0] == '6' ? CrossDoors : 0U) |
                          (digits[0] >= '5' ? EnemySpecies : 0U);
    const auto items = longCode ? (bank >> 1) * 100000000000000ULL + number(digits.substr(33, 14)) : 0;
    const auto grants = longCode ? number(digits.substr(23, 10)) : 0;
    const auto extras = items | ((grants >> 30) << Starting::DamageShift) |
                        (longCode && (low & 0x80000000U) ? Starting::HeroMode : 0);
    if ((grants >> 30) >= 5) return "Invalid damage multiplier.";
    if (longCode && (!extras || (items >> Starting::DamageShift) || !Starting::Valid(extras)))
        return "Invalid starting equipment.";
    const unsigned starter = longCode ? unsigned(grants & SettingsMask) : packed ? unsigned(flags >> 14) | (bank & 2 ? MaxRupees : 0U) :
                             digits[0] == '8' ? unsigned(number(digits.substr(23, 8))) : 0U;
    const unsigned expected = longCode ? 0 : (starter & ~StarterMask) ? 9 : starter ? 8 : (excluded || (pool & TimeMask)) ? 7 : CodeVersion(pool);
    if (unsigned(digits[0] - '0') != expected)
        return "Invalid rules for this code version.";
    if (!ValidOptions(pool)) return "This build does not support those rules.";
    Rewards test{};
    const Layout read{mq, pool, excluded, starter, extras};
    if (!Progression::Validate(read, candidate, test)) return UnusableCode;
    seed = candidate, rules = read;
    return nullptr;
}
// The same for a caller which cannot hold every rule. It has to refuse the others.
inline const char* ReadCode(std::string_view digits, bool mq, uint32_t& seed, unsigned& pool,
                            unsigned* exclusions = nullptr, unsigned* inventory = nullptr, uint64_t* loadout = nullptr,
                            Settings::Values* settings = nullptr) {
    Layout read{mq};
    uint32_t candidate = 0;
    if (const char* error = ReadCode(digits, candidate, read)) return error;
    if ((read.Excluded && !exclusions) || (read.Starter && !inventory) || (read.Extras && !loadout) ||
        (!read.Rules.Empty() && !settings) || !read.Shut.Empty()) return "This build does not support those rules.";
    if (exclusions) *exclusions = read.Excluded;
    if (inventory) *inventory = read.Starter;
    if (loadout) *loadout = read.Extras;
    if (settings) *settings = read.Rules;
    seed = candidate, pool = read.Pool;
    return nullptr;
}

// The same for a new game, which has to be proved as well. The full pool's items are
// placed on the way.
inline const char* ImportCode(std::string_view digits, uint32_t& seed, Layout& rules, Placement& items) {
    Layout read{rules.Mq};
    uint32_t candidate = 0;
    if (const char* error = ReadCode(digits, candidate, read)) return error;
    Placement placed;
    if (!Logic::Accept(read, candidate, placed)) return UnusableCode;
    seed = candidate, rules = read, items = std::move(placed);
    return nullptr;
}

} // namespace Oot3dA32Window::Randomizer
