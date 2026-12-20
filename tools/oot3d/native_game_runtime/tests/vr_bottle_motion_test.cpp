#include "../mmvr/combat.h"
#include "../mmvr/bottle_gesture.h"
#include <cassert>
#include <cstdio>

using namespace mmvr;
int main() {
    for (int hz : {60, 72, 90, 120}) for (int hand : {-1, 1}) {
        for (double speed : {0.0, 0.05, 0.24, 0.30, 0.40, 0.50}) {
            BottleUseGesture g;
            g.Update(0, 1, true, false, true, false, 1, {});
            int pours = 0;
            for (int i = 1; i < hz; ++i) {
                double t = double(i) / hz;
                double travel = std::clamp(t - .2, 0., .14) - std::clamp(t - .34, 0., .14);
                auto p = g.Update(t, 1, true, false, true, false, -.8F, {float(hand * speed * travel), 0, 0});
                pours += p == BottleGestureAction::Pour;
            }
            assert(pours == (speed >= .24 ? 1 : 0));
        }
        for (bool deliberate : {false, true}) {
            BottleUseGesture sip, unarmed;
            SwingGate scoop;
            int drinks = 0, swings = 0;
            for (int i=0; i<hz; ++i) {
                const double t = double(i) / hz;
                bool near = i && t < (deliberate ? .22 : .12);
                drinks += sip.Update(t, 1, true, true, false, near, 1, {}) == BottleGestureAction::Drink;
                assert(unarmed.Update(t, 1, true, true, false, true, 1, {}) == BottleGestureAction::None);
                float x = float(hand * (deliberate ? .35 : .09) * std::clamp(t - .2, 0., .18));
                swings += scoop.Update({t,x,0,0}, 1, true, {.30F,.035F,.15F,.35,false});
            }
            assert(drinks == int(deliberate) && swings == int(deliberate));
        }
    }
    std::puts("Sip, scoop and pour, both hands at 60/72/90/120 Hz passed.");
}
