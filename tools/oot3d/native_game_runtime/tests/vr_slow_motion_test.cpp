#include "../oot3d_vr_slow_motion.h"
#include <cassert>
#include <cstdio>

using Oot3dA32Window::SlowMotion::Clock;
int main() {
    for (int hz : {30, 45, 60, 72, 90, 120}) {
        Clock c;
        int magic = 48, player = 0, enemy = 0, taps = 0;
        for (int i = 0; i < hz * 4; ++i) {
            auto delta = c.Update(2000 + i * 1000 / hz, true, !i, magic);
            magic -= delta.cost;
            taps += delta.pulse > 0;
            c.BeginTick();
            player += !c.Hold(2, 4);
            enemy += !c.Hold(5, 0);
            assert(c.Hold(5, 0) == c.Hold(9, 4) && c.Hold(5, 0) == c.Hold(1, 0));
            for (unsigned cat : {0, 2, 3, 6, 7, 8, 10, 11})
                assert(!c.Hold(cat, 0));
        }
        assert(c.active && player == hz * 4 && enemy == hz && magic == 32 && taps == 10);
        assert(!c.Update(6000, true, true, magic).cost && !c.active && !c.Hold(5, 4));
        c.Update(6200, true, false, magic);
        assert(c.haze == 0);
    }
    Clock c;
    assert(!c.Update(0, true, true, 0).cost && !c.active);
    assert(!c.Update(0, false, true, 48).cost && !c.active);
    assert(c.Update(100, true, true, 4).cost == 1 && c.active);
    assert(c.Update(850, true, false, 3).cost == 3 && !c.active);
    c.Update(1000, true, true, 96);
    assert(!c.Update(1010, false, false, 95).cost && !c.active && !c.haze);
    c.Update(1400, true, true, 95);
    assert(!c.Update(8000, true, false, 94).cost && !c.active);
    std::puts("Quarter-speed actor cadence, magic, cancellation and heartbeat timing passed.");
}
