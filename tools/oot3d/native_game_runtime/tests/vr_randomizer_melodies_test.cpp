// The Ocarina's other melodies: every seed's can all be played, keep to the notes which
// the world's rules count on, and leave the game's tables as they were.
#undef NDEBUG
#include "../oot3d_vr_randomizer_melodies.h"
#include <cassert>
#include <cstdio>
#include <map>
#include <set>
using namespace Oot3dA32Window::Randomizer;
namespace O = Settings;

namespace {
struct Bus {
    std::map<uint32_t, uint8_t> Bytes;
    bool Read8(uint32_t at, uint8_t* to) { return *to = Bytes[at], true; }
    bool Write8(uint32_t at, uint8_t value) { return Bytes[at] = value, true; }
};
// What the game hears: the first song of the table which the last notes make up
int Heard(const Melodies::Set& set, const Melodies::Tune& played) {
    for (unsigned n = 1; n <= played.size(); ++n)
        for (unsigned song = 0; song < Melodies::Songs; ++song) {
            const auto tune = set.Of[song].empty() ? Melodies::NativeTune(song) : set.Of[song];
            if (tune.size() <= n && std::equal(tune.begin(), tune.end(), played.begin() + (n - tune.size()))) return n == played.size() ? int(song) : -2;
        }
    return -1;
}
}

int main() {
    unsigned drawn = 0;
    for (unsigned choice = 0; choice < 16; ++choice)
        for (uint32_t seed = 1; seed <= 2000; ++seed) {
            auto rules = O::Defaults();
            for (unsigned k = 0; k < 3; ++k) rules.Switch(O::Melodies, k, choice >> k & 1);
            rules.Set(O::Notes, choice >> 3);
            const auto set = Melodies::Draw(rules, seed);
            assert(set.Any() == ((choice & 7) != 0) && set.Frogs.empty() == !(choice & 4));
            for (unsigned song = 0; song < Melodies::Songs; ++song) {
                const auto& tune = set.Of[song];
                const auto native = Melodies::NativeTune(song);
                assert(tune.empty() == !(choice & (song < Melodies::FirstTop ? 2U : 1U)));
                assert(Heard(set, tune.empty() ? native : tune) == int(song));
                if (tune.empty()) continue;
                assert(tune != native && tune.size() >= 5 && tune.size() <= 8);
                if (choice & 8) assert(std::set(tune.begin(), tune.end()) == std::set(native.begin(), native.end()));
                ++drawn;
            }
            assert(std::all_of(set.Frogs.begin(), set.Frogs.end(), [](uint8_t b) { return b < 4; }));
        }
    // Into the tables and out again
    Bus bus;
    for (unsigned song = 0; song < Melodies::Songs; ++song) {
        for (unsigned i = 0; i < 9; ++i) bus.Bytes[Melodies::Buttons + song * 9 + i] = Melodies::Native[song][i];
        for (unsigned i = 0; i < 160; ++i) bus.Bytes[Melodies::Sounds + song * 160 + i] = uint8_t(song * 7 + i);
    }
    for (unsigned i = 0; i < Melodies::FrogCount; ++i) bus.Bytes[Melodies::FrogNotes + i] = uint8_t(i & 3);
    const auto before = bus.Bytes;
    auto rules = O::Defaults();
    for (unsigned k = 0; k < 3; ++k) rules.Switch(O::Melodies, k, true);
    Melodies::Player player;
    for (uint32_t seed = 1; seed < 50; ++seed) {
        const auto set = Melodies::Draw(rules, seed);
        assert(player.Start(bus, set) && player.Active() && bus.Bytes.size() == before.size());
        constexpr uint8_t pitch[] = {2, 5, 9, 11, 14};
        for (unsigned song = 0; song < Melodies::Songs; ++song) {
            const auto& tune = set.Of[song];
            assert(bus.Bytes[Melodies::Buttons + song * 9] == tune.size());
            for (unsigned i = 0; i < tune.size(); ++i) {
                const auto at = Melodies::Sounds + song * 160 + i * 8;
                assert(bus.Bytes[Melodies::Buttons + song * 9 + 1 + i] == tune[i] && bus.Bytes[at] == pitch[tune[i]] && bus.Bytes[at + 2] &&
                       bus.Bytes[at + 4] == uint8_t(song * 7 + 4));
            }
            const auto end = Melodies::Sounds + song * 160 + unsigned(tune.size()) * 8;
            assert(bus.Bytes[end] == 0xff && !bus.Bytes[end + 2] && !bus.Bytes[end + 3]);
        }
    }
    player.Stop(bus);
    assert(bus.Bytes == before && !player.Active());
    assert(player.Start(bus, {}) && bus.Bytes == before);
    std::printf("Melodies passed: %u drawn.\n", drawn);
}
