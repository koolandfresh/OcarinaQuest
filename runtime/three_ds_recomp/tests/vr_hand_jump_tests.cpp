// Tests of fast/vr/vr_hand_jump.h: g++ -std=c++20 -I../include vr_hand_jump_tests.cpp && ./a.out
#include "fast/vr/vr_hand_jump.h"

#include <cstdio>

using Fast::Vr::HandJump;

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) {
        ++failures;
        std::printf("FAILED: %s\n", what);
    }
}

// A stroke of `metres` and `degrees` in `seconds`, eased in and out, seen `rate` times a second from time 10
void Stroke(HandJump& hand, float metres, float degrees, double seconds, double rate) {
    for (int k = 0; k <= static_cast<int>(seconds * rate) + 5; ++k) {
        const double u = std::min(1.0, k / rate / seconds), s = u * u * (3.0 - 2.0 * u);
        const float position[3] = {static_cast<float>(metres * s), 0.0F, 0.0F};
        const double half = degrees * s * 0.5 / 57.29578;
        const float turn[4] = {static_cast<float>(std::sin(half)), 0.0F, 0.0F, static_cast<float>(std::cos(half))};
        hand.Add(position, turn, 10.0 + k / rate);
    }
}
} // namespace

int main() {
    constexpr float kLevel[4] = {0.0F, 0.0F, 0.0F, 1.0F};
    for (const double rate : {72.0, 90.0, 120.0}) {
        HandJump swing, hard;
        Stroke(swing, 0.9F, 150.0F, 0.15, rate);   // 9 m/s and 1500 degrees a second at its fastest
        Check(!swing.Since(0.0), "a fast swing is no jump");
        Stroke(hard, 1.5F, 180.0F, 0.12, rate);    // 19 m/s, 2250 degrees a second
        Check(!hard.Since(0.0), "nor is a harder one than an arm's");
    }
    {
        // Found again 70 cm away a frame later: what was seen before it is from before the jump, what comes after is not
        HandJump hand;
        const float a[3] = {0.0F, 0.0F, 0.0F}, b[3] = {0.7F, 0.0F, 0.0F};
        for (int k = 0; k < 10; ++k) hand.Add(a, kLevel, 1.0 + k / 90.0);
        Check(!hand.Since(0.0), "still: no jump");
        const double found = 1.0 + 10 / 90.0;
        hand.Add(b, kLevel, found);
        Check(hand.Since(1.05), "found elsewhere: a jump since the poses before it");
        Check(!hand.Since(found), "none since the pose it was found at");
        for (int k = 11; k < 20; ++k) hand.Add(b, kLevel, 1.0 + k / 90.0);
        Check(hand.Since(1.05) && !hand.Since(found), "the jump's time stays");
    }
    {
        // Lost for two seconds and found elsewhere; the origin turned about (a recentre)
        HandJump lost, turned;
        const float a[3] = {0.0F, 0.0F, 0.0F}, b[3] = {0.0F, 1.4F, 0.0F}, about[4] = {0.0F, 1.0F, 0.0F, 0.0F};
        lost.Add(a, kLevel, 1.0), lost.Add(b, kLevel, 3.0);
        Check(lost.Since(1.0), "lost a while and found elsewhere: a jump");
        turned.Add(a, kLevel, 1.0), turned.Add(a, about, 1.0 + 1.0 / 90.0);
        Check(turned.Since(1.0), "turned about at once: a jump");
    }
    {
        // A headset frame missed in a fast swing; the same pose given again; the same turn with its other sign
        HandJump hand;
        const float a[3] = {0.0F, 0.0F, 0.0F}, b[3] = {0.35F, 0.0F, 0.0F}, other[4] = {0.0F, 0.0F, 0.0F, -1.0F};
        hand.Add(a, kLevel, 1.0), hand.Add(b, kLevel, 1.0 + 3.0 / 90.0);
        Check(!hand.Since(0.0), "frames missed in a swing: no jump");
        hand.Add(a, kLevel, 1.0 + 3.0 / 90.0);
        Check(!hand.Since(0.0), "a pose of the same time is not taken");
        hand.Add(b, other, 1.0 + 4.0 / 90.0);
        Check(!hand.Since(0.0), "the same turn written the other way: no jump");
    }
    std::printf(failures == 0 ? "all passed\n" : "%d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
