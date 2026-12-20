// Even pacing's judgement (fast/vr/vr_even_pacing.h) against patterns seen on the Quest: a GPU time
// that hovers on a rate's limit, one-second hitches, stalls, a lighter and a heavier place.
#include "fast/vr/vr_even_pacing.h"

#include <cmath>
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace Fast::Vr;

// A headset whose GPU keeps a rate while a picture's GPU time is at most `holds` of the picture's
// time (measured: 45 a second on 90 Hz holds at 13.3 ms and does not at 17; 40 on 120 Hz holds to 15.5).
struct World {
    uint32_t Hz = 90U;
    double Holds = 0.66;
    EvenPacing Pacing;
    double Now = 100.0;
    uint32_t Ups = 0U, Downs = 0U, NoTries = 0U;
    double SecondsAt[EvenPacing::kMaxDivisor + 1U] = {};

    EvenPacingResult Step(float gpuMs, double shareFactor = 1.0, double gap = -1.0, double missedOverride = -1.0) {
        const uint32_t divisor = Pacing.Divisor();
        const double interval = 1000.0 * divisor / Hz;
        const bool holds = gpuMs <= Holds * interval;
        EvenPacingSecond second;
        second.Now = Now;
        second.HeadsetHz = Hz;
        second.GpuMs = gpuMs;
        second.RenderIdleShare = 0.8F;
        // Too busy for the rate: the pictures are still made, the headset's own frames come late; far too
        // busy: a picture takes a frame more
        second.Share = (holds || gpuMs <= interval ? 1.0 / divisor : 1.0 / (divisor + 1U)) * shareFactor;
        second.MissedShare = missedOverride >= 0.0 ? missedOverride : holds ? 0.0 : 0.08;
        second.LongestGapSeconds = gap >= 0.0 ? gap : interval / 1000.0 * (holds ? 1.0 : 1.4);
        const auto result = Pacing.Judge(second);
        SecondsAt[divisor] += 1.0;
        Ups += result.Event == EvenPacingEvent::Up ? 1U : 0U;
        Downs += result.Event == EvenPacingEvent::Down ? 1U : 0U;
        NoTries += result.Event == EvenPacingEvent::NoTry ? 1U : 0U;
        Now += 1.0;
        return result;
    }
};

void Require(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}
} // namespace

int main() {
    try {
        // 1. 42 minutes at 90 Hz, the GPU between 16 and 18 ms a picture: no repeated tries at 45 a second
        //    and no falls to 22.
        {
            World world;
            for (int second = 0; second < 42 * 60; ++second) {
                const float gpu = 17.0F + 1.0F * static_cast<float>(std::sin(second / 14.0)) +
                                  0.3F * static_cast<float>(std::sin(second * 1.7));
                world.Step(gpu);
            }
            std::printf("hovering 16-18 ms, 42 min at 90 Hz: %u tries at a faster rate, %u steps down; seconds at "
                        "90/45/30/22: %.0f / %.0f / %.0f / %.0f\n",
                        world.Ups, world.Downs, world.SecondsAt[1], world.SecondsAt[2], world.SecondsAt[3], world.SecondsAt[4]);
            Require(world.Pacing.Divisor() == 3U, "hovering GPU: settles at a third of 90 Hz");
            Require(world.Ups <= 4U, "hovering GPU: at most a few tries at 45 in 42 minutes");
            Require(world.SecondsAt[4] == 0.0, "hovering GPU: never a quarter of the rate");
            Require(world.SecondsAt[3] > 42 * 60 * 0.97, "hovering GPU: at 30 a second nearly throughout");
        }
        // 2. One short second in thirty (a pipeline made: five pictures missing, one wait of 0.2 s) at a
        //    rate that otherwise holds: no step down.
        {
            World world;
            for (int second = 0; second < 30; ++second) world.Step(17.0F);
            Require(world.Pacing.Divisor() == 3U, "hitches: starts at a third");
            const uint32_t downs = world.Downs;
            for (int second = 0; second < 600; ++second) {
                if (second % 30 == 29) world.Step(17.0F, 0.83, 0.2);
                else world.Step(17.0F);
            }
            Require(world.Downs == downs && world.Pacing.Divisor() == 3U, "hitches: a one-second hitch is not a slower rate");
            // ...nor is a second a few pictures short with no long wait, on its own
            world.Step(17.0F, 0.83);
            world.Step(17.0F);
            Require(world.Pacing.Divisor() == 3U, "one short second alone is not a slower rate");
            // Too few pictures two seconds running, evenly spread: the rate is not kept
            world.Step(17.0F, 0.8);
            world.Step(17.0F, 0.8);
            Require(world.Pacing.Divisor() == 4U, "two short seconds running: a slower rate");
        }
        // 3. A stall, and the two seconds after it, are not judged
        {
            World world;
            for (int second = 0; second < 30; ++second) world.Step(17.0F);
            const uint32_t downs = world.Downs;
            Require(world.Step(17.0F, 0.6, 0.45).Event == EvenPacingEvent::Stall, "a 0.45 s wait is a stall");
            world.Step(17.0F, 0.7);
            world.Step(17.0F, 0.7);
            world.Step(17.0F);
            Require(world.Downs == downs, "a stall and its two seconds: not judged");
        }
        // 4. A lighter place (12 ms) lets 45 back in - after the room has lasted - and it holds; the
        //    heavier place after it (17 ms) drops to 30 once and does not try again at once.
        {
            World world;
            for (int second = 0; second < 60; ++second) world.Step(17.0F);
            Require(world.Pacing.Divisor() == 3U, "light and heavy: starts at a third");
            const uint32_t ups = world.Ups;
            for (int second = 0; second < 120; ++second) world.Step(12.0F);
            Require(world.Pacing.Divisor() == 2U && world.Ups == ups + 1U, "12 ms: 45 a second, in one step");
            const uint32_t downs = world.Downs;
            for (int second = 0; second < 300; ++second) world.Step(17.0F);
            Require(world.Pacing.Divisor() == 3U && world.Downs == downs + 1U, "17 ms again: back to 30, once");
            Require(world.Ups == ups + 1U, "17 ms again: no further try at 45");
        }
        // 5. Straight to the rate the GPU's time allows: 19 ms on 90 Hz goes from every frame to a third
        //    (45 allows 17.25 ms); 14.4 ms on 120 Hz from every frame to a third as well (60 allows 12.6).
        {
            World world;
            EvenPacingResult result;
            for (int second = 0; second < 6 && world.Pacing.Divisor() == 1U; ++second) result = world.Step(19.0F);
            Require(result.Event == EvenPacingEvent::Down && result.Divisor == 3U, "19 ms at 90 Hz: straight to 30");
            World fast;
            fast.Hz = 120U;
            for (int second = 0; second < 6 && fast.Pacing.Divisor() == 1U; ++second) result = fast.Step(14.4F);
            Require(result.Event == EvenPacingEvent::Down && result.Divisor == 3U, "14.4 ms at 120 Hz: straight to 40");
            for (int second = 0; second < 600; ++second) fast.Step(14.4F);
            Require(fast.Pacing.Divisor() == 3U && fast.Ups == 0U, "14.4 ms at 120 Hz: stays at 40, no try at 60");
        }
        // 6. The memory of a rate that did not hold fades: at a steady 16.5 ms (a room test of 17.25 alone
        //    would let it try at once, again and again) the next try comes minutes later, not seconds.
        {
            World world;
            for (int second = 0; second < 30; ++second) world.Step(16.5F);
            Require(world.Pacing.Divisor() == 3U, "16.5 ms: 45 does not hold");
            const uint32_t ups = world.Ups;
            int firstTry = -1;
            for (int second = 0; second < 3600 && firstTry < 0; ++second) {
                world.Step(16.5F);
                if (world.Ups != ups) firstTry = second;
            }
            std::printf("steady 16.5 ms after 45 failed: the next try after %d s\n", firstTry);
            Require(firstTry < 0 || firstTry > 600, "a rate that failed is not tried again for minutes at the same GPU time");
        }
        // 7. The game's own threads short of pictures while the GPU idles (6 ms): a slower rate, but no GPU
        //    figure remembered - when the pictures come again, the faster rate is tried in seconds.
        {
            World world;
            for (int second = 0; second < 20; ++second) world.Step(6.0F);
            Require(world.Pacing.Divisor() == 1U, "6 ms: every frame");
            world.Step(6.0F, 0.7);
            world.Step(6.0F, 0.7);
            world.Step(6.0F, 0.7);
            Require(world.Pacing.Divisor() == 2U, "the game short of pictures: half the rate");
            int back = -1;
            for (int second = 0; second < 120 && back < 0; ++second) {
                world.Step(6.0F);
                if (world.Pacing.Divisor() == 1U) back = second;
            }
            Require(back >= 0 && back < 30, "the game keeps up again: the full rate within half a minute");
        }
        std::cout << "vr_even_pacing_tests: ok\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "vr_even_pacing_tests: FAILED: " << exception.what() << '\n';
        return 1;
    }
}
