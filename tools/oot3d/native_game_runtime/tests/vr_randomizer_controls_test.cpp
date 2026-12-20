// The logic controls: the night's tokens, and main rules which the seed draws.
// vr_randomizer_controls_test [seeds]
#include "../oot3d_vr_randomizer_code.h"
#include "../oot3d_vr_randomizer_menu.h"
#include "../oot3d_vr_randomizer_plan.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <set>

using namespace Oot3dA32Window::Randomizer;
namespace O = Settings;

namespace {
void Seeds(const char* what, Layout l, unsigned seeds) {
    unsigned good = 0;
    for (uint32_t seed = 1; seed <= seeds; ++seed) {
        Placement items;
        if (!Logic::Accept(l, seed, items)) continue;
        ++good;
        // The code brings the same rules and items back.
        const auto code = ShareCode(l, seed);
        Layout back{l.Mq};
        uint32_t number = 0;
        Placement again;
        assert(!code.empty() && !ImportCode(code, number, back, again));
        assert(number == seed && again == items && back.Rules == l.Rules);
    }
    std::printf("%s, %s: %u of %u seeds.\n", what, l.Mq ? "Master Quest" : "Normal", good, seeds);
    assert(good * 4 >= seeds * 3);
}

void Drawn(bool mq, unsigned seeds) {
    auto l = Pages::NewGame(mq);
    l.Rules.Set(O::RandomRules, 1).Set(O::SmallKeys, 6);
    std::array<std::set<unsigned>, O::FieldCount> seen;
    unsigned tries = 0, good = 0;
    for (uint32_t seed = 1; seed <= 400; ++seed) {
        const auto a = Pages::Draw(l, seed), b = Pages::Draw(l, seed);
        assert(a.Rules == b.Rules && a.Pool == b.Pool && !a.Rules[O::RandomRules] && a.Rules[O::Reachable] == l.Rules[O::Reachable]);
        for (unsigned f = 0; f < O::FieldCount; ++f) if (!O::Rows[f].List()) seen[f].insert(a.Rules[O::Field(f)]);
        auto again = a;
        Pages::Settle(again);
        assert(again.Rules == a.Rules && again.Pool == a.Pool);
    }
    for (auto field : {O::OpenForest, O::KakarikoGate, O::SmallKeys, O::Shops, O::Pots, O::Interiors, O::Notes, O::DoorOfTime})
        assert(seen[field].size() == O::Rows[field].Count);
    assert(seen[O::Scrubs].size() == 2 && seen[O::Bridge].size() == 5 && seen[O::TriforceCount].size() == 1 && seen[O::EmptyMode].size() == 1);
    for (uint32_t seed = 1; seed <= seeds; ++seed)
        for (unsigned i = 0; i < 12; ++i) {
            ++tries;
            Placement items;
            if (!Logic::Accept(Pages::Draw(l, seed + i * 0x9e3779b1U), seed, items)) continue;
            ++good;
            break;
        }
    std::printf("Drawn rules, %s: %u of %u seeds in %u drawings.\n", mq ? "Master Quest" : "Normal", good, seeds, tries);
    assert(good == seeds);
}
} // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const unsigned seeds = argc > 1 ? unsigned(std::atoi(argv[1])) : 8;
    for (bool mq : {false, true}) {
        auto l = Pages::NewGame(mq);
        l.Rules.Set(O::NightTokens, 1).Set(O::Tokensanity, 3);
        Seeds("Night tokens", l, seeds);
        Drawn(mq, seeds);
    }
    std::puts("Logic controls passed.");
}
