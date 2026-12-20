#pragma once
// Other melodies for the Ocarina's songs, drawn from the seed. The game keeps each song
// twice: the buttons it is played with, and the notes as they sound. All of its code
// reads these two tables, and so does the songs' page, so changing them is enough.
#include "oot3d_vr_randomizer_plan.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Oot3dA32Window::Randomizer::Melodies {

namespace O = Settings;

// Buttons as the tables number them: A, down, right, left, up
using Tune = std::vector<uint8_t>;
constexpr uint32_t Buttons = 0x0054c222U;       // Nine bytes a song: how many, then up to eight
constexpr uint32_t Sounds = 0x0054b5f2U;        // Twenty notes of eight bytes a song
constexpr uint32_t FrogNotes = 0x0054c8b0U;     // The frogs' last song, fourteen buttons
constexpr unsigned Songs = 12, FirstTop = 6, FrogCount = 14;
// In the tables' order. The warp songs come first.
constexpr const char* Names[Songs] = {
    "Minuet of Forest", "Bolero of Fire", "Serenade of Water", "Requiem of Spirit", "Nocturne of Shadow", "Prelude of Light",
    "Saria's Song", "Epona's Song", "Zelda's Lullaby", "Sun's Song", "Song of Time", "Song of Storms"
};
constexpr const char* ButtonNames[] = {"A", "down", "right", "left", "up"};
constexpr uint8_t Native[Songs][9] = {
    {6, 0, 4, 3, 2, 3, 2}, {8, 1, 0, 1, 0, 2, 1, 2, 1}, {5, 0, 1, 2, 2, 3}, {6, 0, 1, 0, 2, 1, 0}, {7, 3, 2, 2, 0, 3, 2, 1},
    {6, 4, 2, 4, 2, 3, 4}, {6, 1, 2, 3, 1, 2, 3}, {6, 4, 3, 2, 4, 3, 2}, {6, 3, 4, 2, 3, 4, 2}, {6, 2, 1, 4, 2, 1, 4},
    {6, 2, 0, 1, 2, 0, 1}, {6, 0, 1, 4, 0, 1, 4}
};

struct Set {
    std::array<Tune, Songs> Of{};       // Empty where the game's own stays
    Tune Frogs;
    bool Any() const {
        return !Frogs.empty() || std::any_of(Of.begin(), Of.end(), [](const Tune& tune) { return !tune.empty(); });
    }
};

inline Tune NativeTune(unsigned song) { return {Native[song] + 1, Native[song] + 1 + Native[song][0]}; }

// The game listens all the time. A song with another one inside could never be finished.
inline bool Holds(const Tune& tune, const Tune& other) {
    return std::search(tune.begin(), tune.end(), other.begin(), other.end()) != tune.end();
}

inline Set Draw(const O::Values& rules, uint32_t seed) {
    Set set;
    if (!rules.Full() || !rules.Chosen(O::Melodies)) return set;
    Logic::Dice dice{uint64_t(seed) << 8 ^ 0x6f636172696e61ULL};
    const bool top = rules.Has(O::Melodies, 0), warp = rules.Has(O::Melodies, 1);
    std::vector<Tune> taken;
    for (unsigned song = 0; song < Songs; ++song) if (!(song < FirstTop ? warp : top)) taken.push_back(NativeTune(song));
    for (unsigned n = 0; n < Songs; ++n) {
        const unsigned song = (n + FirstTop) % Songs;       // The short ones first
        if (!(song < FirstTop ? warp : top)) continue;
        const auto native = NativeTune(song);
        Tune notes{0, 1, 2, 3, 4};
        // Where each note has to be found, a song needs the same ones as ever. The
        // rules of the world count on that.
        if (rules[O::Notes]) {
            notes = native;
            std::sort(notes.begin(), notes.end());
            notes.erase(std::unique(notes.begin(), notes.end()), notes.end());
        }
        for (;;) {
            Tune tune;
            if (song < FirstTop) {
                const unsigned length = 5 + dice.Below(4);
                for (unsigned i = 0; i < length; ++i) tune.push_back(notes[dice.Below(unsigned(notes.size()))]);
            } else {
                // Three notes, and the same again
                for (unsigned i = 0; i < 3; ++i) tune.push_back(notes[dice.Below(unsigned(notes.size()))]);
                for (unsigned i = 0; i < 3; ++i) tune.push_back(tune[i]);
            }
            auto kinds = tune;
            std::sort(kinds.begin(), kinds.end());
            kinds.erase(std::unique(kinds.begin(), kinds.end()), kinds.end());
            if (kinds.size() < (rules[O::Notes] ? notes.size() : 2U) || tune == native) continue;
            if (std::any_of(taken.begin(), taken.end(), [&](const Tune& other) { return Holds(tune, other) || Holds(other, tune); })) continue;
            taken.push_back(tune);
            set.Of[song] = std::move(tune);
            break;
        }
    }
    if (rules.Has(O::Melodies, 2)) {
        // The frogs' own has no up in it, and the world's rules know that.
        do {
            set.Frogs.clear();
            for (unsigned i = 0; i < FrogCount; ++i) set.Frogs.push_back(uint8_t(dice.Below(4)));
        } while ([&] { for (uint8_t b = 0; b < 4; ++b) if (std::find(set.Frogs.begin(), set.Frogs.end(), b) == set.Frogs.end()) return true; return false; }());
    }
    return set;
}

inline std::string Written(const Tune& tune) {
    std::string text;
    for (const auto button : tune) text += (text.empty() ? "" : " ") + std::string(ButtonNames[button]);
    return text;
}

// Puts a set into the game's tables, and back what was there before
class Player {
    static constexpr unsigned SongBytes = 160;
    std::vector<uint8_t> buttons, sounds, frogs;        // The game's own

    template<class Bus>
    static bool Copy(Bus& bus, uint32_t from, unsigned size, std::vector<uint8_t>& to) {
        to.resize(size);
        for (unsigned i = 0; i < size; ++i) if (!bus.Read8(from + i, &to[i])) return to.clear(), false;
        return true;
    }
    template<class Bus>
    static void Put(Bus& bus, uint32_t at, const uint8_t* from, unsigned size) {
        for (unsigned i = 0; i < size; ++i) (void)bus.Write8(at + i, from[i]);
    }

public:
    bool Active() const { return !buttons.empty(); }

    template<class Bus>
    void Stop(Bus& bus) {
        if (!Active()) return;
        Put(bus, Buttons, buttons.data(), unsigned(buttons.size()));
        Put(bus, Sounds, sounds.data(), unsigned(sounds.size()));
        Put(bus, FrogNotes, frogs.data(), unsigned(frogs.size()));
        buttons.clear(), sounds.clear(), frogs.clear();
    }
    template<class Bus>
    bool Start(Bus& bus, const Set& set) {
        Stop(bus);
        if (!set.Any()) return true;
        if (!Copy(bus, Buttons, Songs * 9, buttons) || !Copy(bus, Sounds, Songs * SongBytes, sounds) || !Copy(bus, FrogNotes, FrogCount, frogs)) {
            buttons.clear();
            return false;
        }
        constexpr uint8_t pitch[] = {2, 5, 9, 11, 14};
        for (unsigned song = 0; song < Songs; ++song) {
            const auto& tune = set.Of[song];
            if (tune.empty()) continue;
            std::array<uint8_t, 9> row{uint8_t(tune.size())};
            std::copy(tune.begin(), tune.end(), row.begin() + 1);
            Put(bus, Buttons + song * 9, row.data(), 9);
            std::array<uint8_t, SongBytes> notes{};
            for (unsigned i = 0; i <= tune.size(); ++i) {
                const bool end = i == tune.size();
                // The last note rings, and so does the end of the first half.
                const unsigned length = end ? 0 : i + 1 == tune.size() ? 96 : tune.size() == 6 && i == 2 ? 45 : 22;
                // How loud, and the rest, as the song's own first note has it
                std::copy_n(sounds.begin() + song * SongBytes, 8, notes.begin() + i * 8);
                notes[i * 8] = end ? 0xff : pitch[tune[i]];
                notes[i * 8 + 2] = uint8_t(length), notes[i * 8 + 3] = 0;
            }
            Put(bus, Sounds + song * SongBytes, notes.data(), SongBytes);
        }
        if (!set.Frogs.empty()) Put(bus, FrogNotes, set.Frogs.data(), FrogCount);
        return true;
    }
};

} // namespace Oot3dA32Window::Randomizer::Melodies
