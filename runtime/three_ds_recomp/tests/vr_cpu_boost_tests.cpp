// Tests of fast/vr/vr_cpu_boost.h: g++ -std=c++20 -I../include vr_cpu_boost_tests.cpp && ./a.out
#include "fast/vr/vr_cpu_boost.h"

#include <cmath>
#include <cstdio>
#include <functional>

using Fast::Vr::CpuBoostControl;
using Fast::Vr::ThreadLoadWindow;
using State = CpuBoostControl::State;

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) {
        ++failures;
        std::printf("FAILED: %s\n", what);
    }
}

struct Run {
    double On = 0.0, LongestOn = 0.0, FirstOn = -1.0;
    int Starts = 0;
};
// The control asked 60 times a second for `seconds`; `demand`: the load at the ordinary speed (boosted, a quarter less)
Run Play(CpuBoostControl& control, double from, double seconds, const std::function<float(double)>& demand,
         State state = State::Play, float gpu = 0.0F) {
    Run run;
    double onSince = -1.0;
    const double step = 1.0 / 60.0;
    for (int k = 0; k * step < seconds; ++k) {
        const double at = k * step;
        const float work = demand(at) / (control.On() ? 1.23F : 1.0F);
        const bool was = control.On(), on = control.Update(from + at, state, std::min(1.0F, work), work, gpu);
        if (on && !was) {
            ++run.Starts;
            onSince = at;
            if (run.FirstOn < 0.0) run.FirstOn = at;
        }
        if (on) run.On += step, run.LongestOn = std::max(run.LongestOn, at - onSince);
    }
    return run;
}
} // namespace

int main() {
    {   // A quiet area never asks for it
        CpuBoostControl control;
        const Run run = Play(control, 0.0, 120.0, [](double) { return 0.80F; });
        Check(run.Starts == 0, "no boost with room to spare");
    }
    {   // A short heavy moment: at once, and let go once it is over
        CpuBoostControl control;
        const Run run = Play(control, 0.0, 60.0, [](double at) { return at >= 30.0 && at < 32.5 ? 1.25F : 0.78F; });
        Check(run.Starts == 1 && run.FirstOn - 30.0 < 0.02, "asked for at the heavy moment's first frame");
        Check(run.On > 2.5 && run.On < 4.5, "kept through it and let go about a second later");
    }
    {   // An area that is always short of time: the headset's limits hold
        CpuBoostControl control;
        const Run run = Play(control, 0.0, 600.0, [](double) { return 1.05F; });
        Check(run.LongestOn < 45.0, "never 45 s in one go");
        Check(run.On < 0.20 * 600.0, "under a fifth of the time");
        std::printf("always short of time, 10 min: boosted %.0f s in %d goes, the longest %.1f s\n", run.On, run.Starts,
                    run.LongestOn);
        const Run later = Play(control, 600.0, 600.0, [](double) { return 1.05F; });
        Check(later.On < 0.16 * 600.0, "and stays there");
        Check(later.Starts < 40, "not asked for again and again");
    }
    {   // Nearly out of time, not falling behind: a reserve is kept for the moments that do
        CpuBoostControl control;
        const Run nearly = Play(control, 0.0, 120.0, [](double) { return 0.94F; });
        Check(control.Credit() >= CpuBoostControl::kReserveSeconds - 0.1, "the reserve is kept");
        const Run behind = Play(control, 120.0, 3.0, [](double) { return 1.2F; });
        Check(nearly.Starts > 0 && behind.On > 2.0, "and is there for a heavy moment");
    }
    {   // A heavy moment, long ordinary play that is nearly out of time, then another: the reserve is there for it
        CpuBoostControl control;
        const auto demand = [](double at) {
            return at < 2.0 ? 1.7F : at < 40.0 ? 1.02F : 1.7F;
        };
        const Run first = Play(control, 0.0, 40.0, demand);
        Check(first.On > 10.0, "the ordinary play has its share");
        Check(control.Credit() >= CpuBoostControl::kReserveSeconds - 0.1, "but not the reserve behind a heavy moment");
        const Run second = Play(control, 40.0, 3.0, [&](double at) { return demand(40.0 + at); });
        Check(second.On > 2.9 && second.Starts <= 1, "the second heavy moment has it from its first frames");
    }
    {   // The GPU is the limit: none for a thread that keeps up with it, whatever its peaks
        CpuBoostControl control;
        const Run nearly = Play(control, 0.0, 60.0, [](double) { return 0.94F; }, State::Play, 1.1F);
        Check(nearly.Starts == 0, "no boost beside a full GPU for a thread with a little room");
        const Run peaks = Play(control, 60.0, 60.0, [](double at) { return std::fmod(at, 1.0) < 0.1 ? 1.1F : 0.85F; },
                               State::Play, 1.1F);
        Check(peaks.Starts == 0, "nor for a peak now and then");
        const Run same = Play(control, 120.0, 60.0, [](double at) { return std::fmod(at, 1.0) < 0.1 ? 1.1F : 0.85F; });
        Check(same.Starts > 0, "which it has with the GPU at ease");
    }
    {   // The GPU is the limit and the thread is slower still: at once, and only for as long
        CpuBoostControl control;
        const Run run = Play(control, 0.0, 60.0, [](double at) { return at >= 30.0 && at < 32.5 ? 1.25F : 0.85F; },
                             State::Play, 1.2F);
        Check(run.Starts == 1 && run.FirstOn - 30.0 < 0.2, "a thread that stays behind has it beside a full GPU");
        Check(run.On > 2.4 && run.On < 3.8, "and lets go of it sooner");
    }
    {   // Boosted when the GPU becomes the limit: let go, though the thread would be short beside an idle GPU
        CpuBoostControl control;
        (void)Play(control, 0.0, 2.0, [](double) { return 0.95F; });
        Check(control.On(), "short of time beside an idle GPU");
        (void)Play(control, 2.0, 1.2, [](double) { return 0.95F; }, State::Play, 1.1F);
        Check(!control.On(), "let go once the GPU is the limit");
    }
    {   // Menus and loads
        CpuBoostControl control;
        Check(Play(control, 0.0, 20.0, [](double) { return 1.0F; }, State::Held).Starts == 0, "none under a menu");
        CpuBoostControl loading;
        (void)Play(loading, 0.0, 60.0, [](double) { return 1.0F; }, State::Arriving);
        Check(loading.Credit() >= CpuBoostControl::kReserveSeconds - 0.1, "loads leave the reserve");
        CpuBoostControl starting;
        const Run start = Play(starting, 0.0, 15.0, [](double) { return 0.0F; }, State::Starting);
        Check(start.FirstOn >= 0.0 && start.FirstOn < 0.1 && start.On > 11.0, "the game's start has it");
        Check(starting.Credit() >= CpuBoostControl::kReserveSeconds - 0.1, "within the same reserve");
        Check(Play(starting, 15.0, 3.0, [](double) { return 1.0F; }, State::Held).On < 1.6, "let go in a menu");
    }
    {   // The load of a thread
        ThreadLoadWindow window;
        for (int k = 0; k < 5; ++k) Check(window.Note(0.016, 0.016) == 0.0F, "nothing said before the window is full");
        Check(window.Note(0.016, 0.016) == 1.0F, "all of the time at work");
        for (int k = 0; k < 6; ++k) (void)window.Note(k % 2 == 0 ? 0.021 : 0.005, 1.0 / 60.0 + (k % 2 == 0 ? 0.005 : -0.005));
        Check(window.Load() > 0.75F && window.Load() < 0.80F, "an update every second frame counts by the pair");
        Check(std::abs(window.Work() - 0.013F) < 0.0005F, "and its work on a frame, on average");
        (void)window.Note(-1.0, 0.016);
        (void)window.Note(0.5, 0.0);
        Check(window.Load() >= 0.0F && window.Load() <= 1.0F, "odd times stay in range");
    }
    std::printf(failures == 0 ? "vr_cpu_boost_tests: all passed\n" : "vr_cpu_boost_tests: %d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
