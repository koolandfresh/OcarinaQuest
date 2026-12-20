// Settings together. Every choice of every setting alone makes a game in both quests, and
// so do random mixes of many. vr_randomizer_mix_test [mixes] [first]
#include "../oot3d_vr_randomizer_plan.h"
#include "../oot3d_vr_randomizer_menu.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
using namespace Oot3dA32Window::Randomizer;
namespace O = Settings;

namespace {

struct Case { Layout Rules; uint32_t Seed; std::string Name; bool Single; };

// A setting which draws all others is another matter, and so is the pool of the early chests.
bool Left(O::Field f) { return f == O::RandomRules || f == O::Generation; }

void Change(O::Values& v, O::Field f, unsigned k) {
    if (O::Rows[f].List()) v.Switch(f, k, !v.Has(f, k));
    else v.Set(f, k);
}

} // namespace

int main(int argc, char** argv) {
    const unsigned mixes = argc > 1 ? unsigned(std::atoi(argv[1])) : 240, first = argc > 2 ? unsigned(std::atoi(argv[2])) : 1;
    std::vector<Case> cases;
    for (unsigned f = 0; f < O::FieldCount; ++f) {
        const auto field = O::Field(f);
        if (Left(field)) continue;
        // Of a long range the ends and the middle say enough.
        const unsigned count = O::Rows[f].Count;
        for (unsigned k = 0; k < count; ++k) {
            if (count > 8 && k && k != count / 2 && k != count - 1) continue;
            for (const bool mq : {false, true}) {
                Layout l{mq, 0};
                l.Rules = O::Defaults();
                Change(l.Rules, field, k);
                Pages::Settle(l);
                if (O::Valid(l.Rules)) cases.push_back({l, 1 + f, std::string(O::Rows[f].Id) + " #" + std::to_string(k), true});
            }
        }
    }
    const auto singles = cases.size();
    for (unsigned n = 0; n < mixes; ++n) {
        Logic::Dice dice{0x6d69780000ULL + first + n};
        Layout l{n % 2 != 0, 0};
        l.Rules = O::Defaults();
        std::string name;
        for (unsigned f = 0; f < O::FieldCount; ++f) {
            if (Left(O::Field(f)) || dice.Below(4)) continue;
            const unsigned k = dice.Below(O::Rows[f].Count);
            Change(l.Rules, O::Field(f), k);
        }
        Pages::Settle(l);
        if (!O::Valid(l.Rules)) continue;
        for (unsigned f = 0; f < O::FieldCount; ++f)
            if (!O::Rows[f].List() && l.Rules[O::Field(f)] != O::Defaults()[O::Field(f)])
                name += std::string(name.empty() ? "" : ";") + O::Rows[f].Id + "=" + O::Shown(l.Rules, O::Field(f));
        cases.push_back({l, first + n, name, false});
    }
    std::atomic<unsigned> next = 0, bad = 0, lost = 0, wrong = 0;
    std::mutex lock;
    std::vector<std::thread> workers;
    for (unsigned i = 0; i < std::min(8U, std::max(1U, std::thread::hardware_concurrency())); ++i)
        workers.emplace_back([&] {
            for (unsigned at; (at = next++) < cases.size();) {
                const auto& c = cases[at];
                Placement items;
                const bool good = Logic::Accept(c.Rules, c.Seed, items);
                // As stored and read back, it can still be won.
                if (good && !Logic::Search(Logic::Restore(c.Rules, c.Seed, items)).Won()) {
                    ++wrong;
                    std::printf("CANNOT BE WON: seed %u %s\n", c.Seed, c.Name.c_str());
                }
                if (good) continue;
                ++(c.Single ? bad : lost);
                const std::lock_guard held(lock);
                std::printf("%s seed %u %s: %s\n", c.Single ? "ALONE" : "mix", c.Seed, c.Rules.Mq ? "MQ" : "Normal", c.Name.c_str());
            }
        });
    for (auto& worker : workers) worker.join();
    std::printf("%zu settings alone, %u without a game. %zu mixes, %u without a game.\n", singles, unsigned(bad), cases.size() - singles, unsigned(lost));
    // A mix can ask for more than there is room for. The menu then says so.
    if (bad || wrong || lost * 10 > cases.size() - singles) return 1;
    std::puts("Mixes passed.");
}
