// Tests of fast/vr/vr_picture_latch.h: g++ -std=c++20 -I../include vr_picture_latch_tests.cpp && ./a.out
#include "fast/vr/vr_picture_latch.h"

#include <cstdio>
#include <functional>

using Fast::Vr::PictureLatch;

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) {
        ++failures;
        std::printf("FAILED: %s\n", what);
    }
}
constexpr float kPeriod120 = 1000.0F / 120.0F, kPeriod90 = 1000.0F / 90.0F;

// Asked 60 times a second; returns how often the number changed
int Play(PictureLatch& latch, double from, double seconds, const std::function<float(double)>& gpu, float after,
         float period, uint32_t share, uint32_t most, bool pairs) {
    int changes = 0;
    for (int k = 0; k < static_cast<int>(seconds * 60.0); ++k) {
        const uint32_t before = latch.Frames();
        if (latch.Update(from + k / 60.0, gpu(k / 60.0), after, period, share, most, pairs) != before) ++changes;
        if (pairs) Check((latch.Frames() & 1U) == 0U, "pairs: an even number of frames");
    }
    return changes;
}
} // namespace

int main() {
    const auto steady = [](float ms) { return [ms](double) { return ms; }; };
    // A light room: the GPU's time swings by a millisecond or two around the line between two and three frames
    const auto swinging = [](double at) { return 8.0F + 1.2F * static_cast<float>(std::sin(at * 1.3)); };
    {
        PictureLatch latch;
        const int changes = Play(latch, 0.0, 60.0, swinging, 5.0F, kPeriod120, 2U, 3U, true);
        Check(changes == 1 && latch.Frames() == 4U, "pairs: one step up, then steady");
    }
    {   // Room enough for good: down once, after the settling time
        PictureLatch latch;
        (void)Play(latch, 0.0, 5.0, steady(12.0F), 5.0F, kPeriod120, 2U, 3U, true);
        Check(latch.Frames() == 4U, "pairs: a heavy picture has four frames");
        Check(Play(latch, 5.0, 9.0, steady(5.0F), 5.0F, kPeriod120, 2U, 3U, true) == 0, "pairs: not down at once");
        Check(Play(latch, 14.0, 5.0, steady(5.0F), 5.0F, kPeriod120, 2U, 3U, true) == 1 && latch.Frames() == 2U,
              "pairs: down once it has stayed light");
        Check(Play(latch, 19.0, 0.1, steady(12.0F), 5.0F, kPeriod120, 2U, 3U, true) == 1 && latch.Frames() == 4U,
              "pairs: up at once");
    }
    {   // Without pairs: the limit moves with the submit's place in the frame, the settling is the short one
        PictureLatch latch;
        (void)Play(latch, 0.0, 1.0, steady(16.0F), 2.0F, kPeriod90, 2U, 3U, false);
        Check(latch.Frames() == 3U, "90 Hz: three frames for a 16 ms picture");
        Check(Play(latch, 1.0, 2.0, steady(9.0F), 2.0F, kPeriod90, 2U, 3U, false) == 0, "90 Hz: not down at once");
        Check(Play(latch, 3.0, 2.0, steady(9.0F), 2.0F, kPeriod90, 2U, 3U, false) == 1 && latch.Frames() == 2U,
              "90 Hz: down after three seconds");
        (void)Play(latch, 5.0, 1.0, steady(16.0F), 2.0F, kPeriod90, 2U, 3U, false);
        (void)Play(latch, 6.0, 0.1, steady(16.0F), 0.0F, kPeriod90, 2U, 2U, false);
        Check(latch.Frames() == 2U, "90 Hz: never over the limit");
    }
    {   // No GPU time known: the picture's own share
        PictureLatch latch;
        (void)Play(latch, 0.0, 1.0, steady(0.0F), 0.0F, kPeriod120, 2U, 4U, false);
        Check(latch.Frames() == 2U, "the share while nothing is measured");
    }
    std::printf(failures == 0 ? "vr_picture_latch_tests: all passed\n" : "vr_picture_latch_tests: %d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
