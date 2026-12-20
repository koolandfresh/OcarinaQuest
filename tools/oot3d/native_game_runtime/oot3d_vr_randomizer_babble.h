#pragma once

// Text Shuffle: the game's messages say one another's words. Only the words change places. What
// a message is, who asks for it and what comes after it stay as they were.

#include "oot3d_vr_randomizer_plan.h"

#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace Oot3dA32Window::Randomizer::Babble {

// The messages' file as the game holds it: each entry has its number, its box and where its words
// are in each language.
inline constexpr uint32_t Context = 0x005c1878U, Archive = Context + 0x20U, Entries = Context + 0x24U, Language = Context + 0xf3cU;
inline constexpr uint32_t EntrySize = 96, MostEntries = 4096, MostWords = 8192;

// How many bytes follow a control code
constexpr unsigned Follows(uint8_t code) {
    switch (code) {
    case 0x02: case 0x06: case 0x08: case 0x0a: case 0x0f: case 0x10: case 0x18: case 0x1d: case 0x23: case 0x24: case 0x26: return 1;
    case 0x03: return 2;
    case 0x11: case 0x25: return 3;
    case 0x1a: return 4;
    case 0x0e: return 5;
    case 0x1b: return 6;
    default: return 0;
    }
}
// What a code does to the conversation. 0: it is only about how the words look or sound.
// Messages which ask, wait or close by themselves change places only with others which do the same.
inline constexpr uint32_t Stays = ~0U;
constexpr uint32_t Does(uint8_t code) {
    switch (code) {
    case 0x01: case 0x04: case 0x05: case 0x06: case 0x0e: case 0x0f: case 0x1c: case 0x1d: case 0x1e: case 0x23: case 0x24: return 0;
    case 0x02: case 0x07: case 0x0b: case 0x19: case 0x1a: case 0x1b: return 1U << code;
    // Those which lead to another message, take a tune or show a number keep their own words.
    default: return Stays;
    }
}
// Hints, counts and prices, which change how the game is played
constexpr bool Important(uint32_t id) {
    constexpr uint16_t Single[] = {0x1b1, 0x22e, 0x344, 0x2053, 0x3063, 0x4003, 0x4004, 0x5003, 0x5036, 0x7040, 0x7088, 0x70cc, 0x70f5,
                                   0x10a0, 0x10a1, 0x10a2, 0x10ca, 0x10cb, 0x10cc, 0x10cd, 0x10ce, 0x10cf, 0x10dc, 0x10dd};
    for (const auto one : Single) if (id == one) return true;
    return (id > 0x400 && id <= 0x420) || (id >= 0x25 && id <= 0x27) || (id >= 0x88d && id <= 0x892);
}

class Mixed {
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> becomes;      // Message -> the other's number and place in the file
    uint32_t seed = 0;
    unsigned how = 0;

    template<class Bus>
    static uint32_t Doing(Bus& bus, uint32_t at, uint32_t length) {
        uint32_t does = 0;
        if (length > MostWords) return Stays;
        for (uint32_t i = 0; i + 1 < length;) {
            uint8_t c = 0;
            if (!bus.Read8(at + i, &c)) return Stays;
            if (c != 0x7f) { ++i; continue; }
            if (!bus.Read8(at + i + 1, &c)) return Stays;
            if (!c) break;
            const uint32_t one = Does(c);
            if (one == Stays) return Stays;
            does |= one, i += 2 + Follows(c);
        }
        return does;
    }
    template<class Bus>
    void Make(Bus& bus) {
        uint32_t file = 0, entries = 0, count = 0, slot = 0;
        if (!bus.Read32(Archive, &file) || !file || !bus.Read32(Entries, &entries) || !entries || !bus.Read32(file + 8, &count) ||
            !count || count > MostEntries || !bus.Read32(Language, &slot) || slot > 9) return;
        std::map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> alike;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t id = 0, at = 0, length = 0;
            const uint32_t entry = entries + i * EntrySize;
            if (!bus.Read32(entry, &id) || !bus.Read32(entry + 16 + slot * 8, &at) || !bus.Read32(entry + 20 + slot * 8, &length)) return;
            // One more lap, which the cows' race goes by
            if (!at || !length || id == 0x208d || (how == Settings::TextsButImportant && Important(id))) continue;
            if (const uint32_t does = Doing(bus, file + at, length); does != Stays) alike[does].push_back({id, i});
        }
        Logic::Dice dice{seed * 0x9e3779b97f4a7c15ULL ^ 0x7e87ULL};
        for (const auto& [does, group] : alike) {
            auto mixed = group;
            for (size_t n = mixed.size(); n > 1; --n) std::swap(mixed[n - 1], mixed[dice.Next() % n]);
            for (size_t n = 0; n < group.size(); ++n) becomes[group[n].first] = mixed[n];
        }
    }

public:
    void Forget() { *this = {}; }
    size_t Size() const { return becomes.size(); }

    // The message whose words this one has. 0: its own.
    template<class Bus>
    uint32_t Of(Bus& bus, uint32_t id, uint32_t of, unsigned which) {
        if (becomes.empty() || seed != of || how != which) {
            becomes.clear(), seed = of, how = which;
            Make(bus);
        }
        const auto found = becomes.find(id);
        return found == becomes.end() || found->second.first == id ? 0 : found->second.first;
    }
    // Where those words are
    template<class Bus>
    bool Words(Bus& bus, uint32_t id, uint32_t& text, uint32_t& length) const {
        uint32_t file = 0, entries = 0, slot = 0, at = 0, size = 0;
        const auto found = becomes.find(id);
        if (found == becomes.end() || !bus.Read32(Archive, &file) || !file || !bus.Read32(Entries, &entries) || !bus.Read32(Language, &slot) ||
            slot > 9) return false;
        const uint32_t entry = entries + found->second.second * EntrySize;
        uint32_t there = 0;
        if (!bus.Read32(entry, &there) || there != found->second.first || !bus.Read32(entry + 16 + slot * 8, &at) ||
            !bus.Read32(entry + 20 + slot * 8, &size) || !at || !size) return false;
        return text = file + at, length = size, true;
    }
};

} // namespace Oot3dA32Window::Randomizer::Babble
