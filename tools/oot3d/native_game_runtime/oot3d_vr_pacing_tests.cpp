// Tests of oot3d_vr_pacing.h, run natively: g++ -std=c++20 -O2 oot3d_vr_pacing_tests.cpp && ./a.out
// The simulation feeds a copy of the presentation scheduler's arithmetic (oot3d_native_frame_rate.cpp:
// a 60 Hz refresh phase, a 30 Hz visual sample phase, at most two refreshes a host frame) with host
// frames that start a jittered time after the headset's 60 Hz picture slots, as the game thread does.
#include "oot3d_vr_pacing.h"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using Oot3dNativeGame::VrPictureClock;
using Oot3dNativeGame::VrSampleClock;

namespace {
int failures = 0;
void Check(bool ok, const char *what) {
  if (!ok) {
    ++failures;
    std::printf("FAILED: %s\n", what);
  }
}

// The scheduler's arithmetic for one host frame (PreserveBoundedDebt, batch 2, debt 8)
struct Scheduler {
  double Guest = 0.0, Visual = 0.0;
  bool Started = false;
  uint32_t Due = 0U;
  double Alpha = 0.0;
  void Advance(double elapsed) {
    if (!Started) {
      Started = true;
      Due = 1U;
      Alpha = 1.0;
      return;
    }
    Guest += elapsed * 60.0;
    Visual += elapsed * 30.0;
    const uint32_t elapsedRefreshes = static_cast<uint32_t>(std::floor(Guest + 1e-9));
    Due = std::min(elapsedRefreshes, 2U);
    Guest -= Due;
    if (std::floor(Guest + 1e-9) > 8.0) Guest -= std::floor(Guest + 1e-9) - 8.0;
    Guest = std::max(0.0, Guest);
    const uint32_t elapsedSamples = static_cast<uint32_t>(std::floor(Visual + 1e-9));
    if (elapsedSamples != 0U) Visual = std::clamp(Visual - elapsedSamples, 0.0, 1.0);
    Alpha = elapsedSamples != 0U ? 1.0 : Visual;
  }
};

struct Result {
  double MeanDeviationMs = 0.0, MaxDeviationMs = 0.0, MeanStepMs = 0.0;
  int Over2 = 0, Pictures = 0;
};

// pictures at 60 a second; `lateShare` of host frames start 10-25 ms late (absorbed by the render
// queue: the next one starts on time again); the game updates on even (or odd) refreshes
Result Simulate(bool pictureClock, bool sampleClock, double lateShare, int parity, double startPhase, uint32_t seed,
                double rate = 60.0) {
  std::mt19937 random(seed);
  std::normal_distribution<double> small(0.0, 0.0006);
  std::uniform_real_distribution<double> unit(0.0, 1.0);
  const double period = 1.0 / rate;
  Scheduler scheduler;
  scheduler.Guest = startPhase;
  scheduler.Visual = startPhase * 0.5;
  VrPictureClock clock;
  VrSampleClock samples;
  uint64_t refreshes = 0U;
  double lastStart = 0.0, lastSample = -1.0;
  bool haveLast = false;
  Result result;
  double deviationSum = 0.0, stepSum = 0.0;
  bool hasPrevious = false, hasLatest = false;
  uint64_t previous = 0U, latest = 0U;
  for (int k = 0; k < 6000; ++k) {
    double start = k * period + 0.004 + small(random);
    if (unit(random) < lateShare) start += 0.010 + 0.015 * unit(random);
    if (k != 0) start = std::max(start, lastStart + 0.002);   // a host frame takes some time
    const double wall = k == 0 ? 0.0 : start - lastStart;
    lastStart = start;
    const double elapsed = pictureClock && k != 0 ? clock.Advance(wall, period, 0U, true).Elapsed : wall;
    scheduler.Advance(elapsed);
    bool newFrame = false;
    uint64_t frameRefresh = 0U;   // the refresh the frame completed in (the game thread notes it)
    for (uint32_t i = 0; i < scheduler.Due; ++i) {
      ++refreshes;
      if (static_cast<int>(refreshes % 2U) == parity) newFrame = true, frameRefresh = refreshes;
    }
    const double position = static_cast<double>(refreshes) + scheduler.Guest;
    if (newFrame) {
      samples.NoteFrame(frameRefresh);
      if (hasLatest) previous = latest, hasPrevious = true;
      latest = frameRefresh;
      hasLatest = true;
    }
    if (!hasPrevious) continue;
    float alpha = 0.0F;
    if (sampleClock) alpha = samples.Alpha(position);
    else alpha = newFrame ? 0.0F : static_cast<float>(scheduler.Alpha);
    const double sample = static_cast<double>(previous) + alpha * static_cast<double>(latest - previous);
    if (haveLast && k > 600) {
      const double stepMs = (sample - lastSample) * 1000.0 / 60.0;
      const double deviation = std::abs(stepMs - period * 1000.0);
      deviationSum += deviation;
      stepSum += stepMs;
      result.MaxDeviationMs = std::max(result.MaxDeviationMs, deviation);
      result.Over2 += deviation > 2.0 ? 1 : 0;
      ++result.Pictures;
    }
    lastSample = sample;
    haveLast = true;
  }
  result.MeanDeviationMs = deviationSum / result.Pictures;
  result.MeanStepMs = stepSum / result.Pictures;
  return result;
}

void Report(const char *name, const Result &r) {
  std::printf("%-44s step %.2f ms, uneven %.2f ms mean, %.2f max, %d of %d over 2 ms\n", name, r.MeanStepMs,
              r.MeanDeviationMs, r.MaxDeviationMs, r.Over2, r.Pictures);
}
} // namespace

int main() {
  // The sample clock: 30 Hz game, pictures a refresh apart, any phase: even samples
  {
    VrSampleClock clock;
    clock.NoteFrame(10);
    clock.NoteFrame(12);
    Check(std::abs(clock.Alpha(12.0) - 0.0F) < 1e-6F, "alpha 0 at the new frame's refresh, phase 0");
    Check(std::abs(clock.Alpha(13.0) - 0.5F) < 1e-6F, "alpha 0.5 a refresh later");
    Check(std::abs(clock.Alpha(12.6) - 0.3F) < 1e-6F, "alpha follows the phase");
    Check(clock.Alpha(20.0) == 1.0F && clock.Alpha(0.0) == 0.0F, "alpha clamped");
    // A late frame (3 refreshes) keeps the delay of the usual 2
    for (uint64_t r = 14; r <= 30; r += 2) clock.NoteFrame(r);
    clock.NoteFrame(33);
    Check(clock.Delay() == 2U, "one late frame does not move the delay");
    Check(std::abs(clock.Alpha(33.0) - 1.0F / 3.0F) < 1e-6F, "a late frame's span is its own");
    // 20 Hz game (3 refreshes a frame)
    for (uint64_t r = 36; r <= 60; r += 3) clock.NoteFrame(r);
    Check(clock.Delay() == 3U, "a 20 Hz game delays three refreshes");
    // Frames selected together
    VrSampleClock together;
    together.NoteFrame(5);
    together.NoteFrame(5);
    Check(together.Latest() == 6U && together.Previous() == 5U, "frames together count a refresh apart");
  }
  // The picture clock
  {
    VrPictureClock clock;
    const double p = 1.0 / 60.0;
    (void)clock.Advance(p, p, 0U, true);
    auto step = clock.Advance(p + 0.010, p, 0U, true);
    Check(std::abs(step.Elapsed - (p + 0.0002)) < 1e-9, "a late start moves the clock 2% of its lateness");
    step = clock.Advance(p - 0.010, p, 0U, true);
    Check(std::abs(clock.Error()) < 0.0005, "an early start after a late one: back on the period");
    step = clock.Advance(3.0 * p, p, 2U, true);
    Check(step.SlotsAdded == 2U && std::abs(step.Elapsed - 3.0 * p) < 1e-4, "missed slots add periods");
    step = clock.Advance(0.5, p, 2U, true);
    Check(step.Resynchronised && std::abs(step.Elapsed - 0.5) < 1e-3, "a stall is taken at once");
    VrPictureClock fake;
    (void)fake.Advance(p, p, 0U, false);
    step = fake.Advance(3.0 * p, p, 0U, false);
    Check(std::abs(step.Elapsed - 3.0 * p) < 0.001, "without slot counts two periods late are caught up");
    // The fake headset at half its rate (a PC that holds 30 of 60): steps of two periods, not 1-1-2
    VrPictureClock half;
    (void)half.Advance(p, p, 0U, false);
    for (int i = 0; i < 200; ++i) (void)half.Advance(2.0 * p, p, 0U, false);
    int even = 0;
    for (int i = 0; i < 100; ++i) even += std::abs(half.Advance(2.0 * p + (i % 2 ? 0.003 : -0.003), p, 0U, false).Elapsed - 2.0 * p) < 0.001 ? 1 : 0;
    Check(even == 100, "a fake headset at half its rate steps two periods a picture");
    // No drift: a wall clock 0.1% slower than the picture period
    VrPictureClock drift;
    double total = 0.0, wallTotal = 0.0;
    for (int i = 0; i < 100000; ++i) {
      const double wall = p * 1.001;
      total += drift.Advance(wall, p, 0U, true).Elapsed;
      wallTotal += wall;
    }
    Check(std::abs(total - wallTotal) < 0.01, "the clock follows the wall clock without drift");
  }
  // The simulation: old and new
  int checked = 0;
  for (const double late : {0.0, 0.05}) {
    for (const int parity : {0, 1}) {
      for (const double phase : {0.0, 0.3, 0.7}) {
        char name[128];
        std::snprintf(name, sizeof name, "late %.0f%%, parity %d, phase %.1f:", late * 100.0, parity, phase);
        const Result old = Simulate(false, false, late, parity, phase, 7U);
        const Result sampleOnly = Simulate(false, true, late, parity, phase, 7U);
        const Result both = Simulate(true, true, late, parity, phase, 7U);
        std::printf("%s\n", name);
        Report("  wall clock + scheduler alpha (old)", old);
        Report("  wall clock + sample clock", sampleOnly);
        Report("  picture clock + sample clock (new)", both);
        Check(both.MeanDeviationMs < 0.5 && both.Over2 == 0, "new: evenly spaced");
        Check(both.MeanDeviationMs <= old.MeanDeviationMs + 1e-9, "new no worse than old");
        ++checked;
      }
    }
  }
  // Slower paced rates (even pacing: 45 on 90 Hz, 40 on 120 Hz): refreshes no longer fall one a picture
  for (const double rate : {45.0, 40.0}) {
    for (const double late : {0.0, 0.05}) {
      char name[128];
      std::snprintf(name, sizeof name, "%.0f pictures a second, late %.0f%%:", rate, late * 100.0);
      const Result old = Simulate(false, false, late, 0, 0.3, 11U, rate);
      const Result both = Simulate(true, true, late, 0, 0.3, 11U, rate);
      std::printf("%s\n", name);
      Report("  wall clock + scheduler alpha (old)", old);
      Report("  picture clock + sample clock (new)", both);
      Check(both.MeanDeviationMs < 0.5 && both.Over2 == 0, "new: evenly spaced at a slower rate");
      ++checked;
    }
  }
  std::printf("%d simulations; %s\n", checked, failures == 0 ? "all tests passed" : "FAILURES");
  return failures == 0 ? 0 : 1;
}
