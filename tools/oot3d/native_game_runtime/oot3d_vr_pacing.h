#pragma once
// VR frame pacing: the presentation clock counted in the headset's picture slots, interpolation
// samples placed on the game's refresh timeline, and the pacing diagnostics (a line every 10 s,
// TRIAEVUM_VR_PACE_TRACE=1 a line per picture).
//
// The game runs its logic at 30 Hz (a new frame every second refresh of the 3DS's 60 Hz display);
// the headset shows 60 pictures a second (120 Hz with Application SpaceWarp). Every second picture
// is a blend between two game frames, so motion is smooth only when every picture's sample lies
// the same game time after the one before: the pictures are shown a fixed period apart.
//
// Header only and free of the renderer, so oot3d_vr_pacing_tests.cpp runs it natively
// (g++ -std=c++20 oot3d_vr_pacing_tests.cpp).
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <mutex>

namespace Oot3dNativeGame {

// The presentation clock of a VR picture stream. The presentation scheduler turns elapsed time into
// guest refreshes and interpolation samples. Measured on the game thread from one host frame's start
// to the next, that time jitters with the thread's own work and waits: a host frame that ran the
// game's update starts the next one late, which the render queue absorbs, while the headset still
// shows the pictures a fixed period apart. Each host frame makes one picture, so the clock advances
// one picture period a host frame, plus a period for each picture slot the render thread missed
// (Fast::Vr::MissedPictureSlots). It follows the wall clock only slowly (2% of the difference a
// frame), so it never drifts from real time; a difference over a quarter of a second (a load, a
// hold) is taken at once. Without slot counts (the fake headset, a pacer in time) a host frame is the
// measured mean interval, rounded to whole periods when within 0.15 of them (a PC that holds only
// half the rate: two), and a difference over 1.5 of those is taken in whole ones at once.
class VrPictureClock {
public:
  struct Step {
    double Elapsed = 0.0;      // seconds the presentation scheduler advances by
    double Error = 0.0;        // the wall clock minus this clock after the step (seconds)
    uint32_t SlotsAdded = 0U;  // missed picture slots taken in this step
    bool Resynchronised = false;
  };
  static constexpr double kFollow = 0.02;
  static constexpr double kResyncSeconds = 0.25;
  static constexpr double kCatchPeriods = 1.5;

  Step Advance(double wallElapsed, double period, uint64_t missedSlots, bool slotsKnown) {
    Step step;
    step.Elapsed = wallElapsed;
    if (!(period > 0.0) || !std::isfinite(wallElapsed) || wallElapsed < 0.0) {
      Reset();
      return step;
    }
    if (!mStarted || std::abs(period - mPeriod) > mPeriod * 0.01) {
      // The first frame, or a new picture rate: the phase starts afresh
      mStarted = true;
      mPeriod = period;
      mError = 0.0;
      mSlotsSeen = missedSlots;
      mMeanInterval = period;
      step.Resynchronised = true;
      return step;
    }
    const uint64_t newSlots = std::min<uint64_t>(missedSlots >= mSlotsSeen ? missedSlots - mSlotsSeen : 0U, 240U);
    mSlotsSeen = missedSlots;
    step.SlotsAdded = slotsKnown ? static_cast<uint32_t>(newSlots) : 0U;
    if (wallElapsed < kResyncSeconds) mMeanInterval += (wallElapsed - mMeanInterval) * 0.05;
    double unit = period;
    if (!slotsKnown) {
      // The nearest whole number of periods when the mean is within 0.15 of it, else the mean itself
      const double periods = std::clamp(mMeanInterval / period, 1.0, 8.0);
      unit = std::abs(periods - std::round(periods)) < 0.15 ? period * std::round(periods) : period * periods;
    }
    double elapsed = unit + period * static_cast<double>(step.SlotsAdded);
    double error = mError + wallElapsed - elapsed;
    if (std::abs(error) > kResyncSeconds) {
      elapsed += error;
      error = 0.0;
      step.Resynchronised = true;
    } else if (!slotsKnown && std::abs(error) > kCatchPeriods * unit) {
      const double whole = std::round(error / unit) * unit;
      elapsed += whole;
      error -= whole;
    }
    const double follow = error * kFollow;
    elapsed += follow;
    error -= follow;
    if (elapsed < 0.0) {
      error += elapsed;
      elapsed = 0.0;
    }
    mError = error;
    step.Elapsed = elapsed;
    step.Error = error;
    return step;
  }
  void Reset() {
    mStarted = false;
    mError = 0.0;
  }
  [[nodiscard]] double Error() const { return mError; }

private:
  bool mStarted = false;
  double mPeriod = 0.0;
  double mError = 0.0;
  double mMeanInterval = 0.0;
  uint64_t mSlotsSeen = 0U;
};

// Where between two game frames a picture samples. The game's frames are known by the guest refresh
// they completed in (r: refreshes run so far); a picture is presented at refresh position p (the
// refreshes run plus the scheduler's phase towards the next). The picture shows game time p - D, D
// the game's usual frame length in refreshes (2 at 30 Hz), between the previous frame and the latest:
// alpha = (p - D - r_previous) / (r_latest - r_previous). Pictures a fixed number of refreshes apart
// then sample a fixed game time apart (0.5 of a frame each at 60 pictures a second), whatever the
// phase between the picture clock and the game's update. The newest frame is shown without added
// delay (alpha below 0.5 at its first picture, 0 only when the phase is 0).
class VrSampleClock {
public:
  // A new game frame was selected for presentation in the host frame that had run `refresh`
  // refreshes. Frames selected together (the host fell behind) count one refresh apart.
  void NoteFrame(uint64_t refresh) {
    if (mHasLatest) {
      if (refresh <= mLatest) refresh = mLatest + 1U;
      const uint64_t length = refresh - mLatest;
      mPrevious = mLatest;
      mHasPrevious = true;
      mLengths[mLengthIndex++ % mLengths.size()] = static_cast<uint32_t>(std::min<uint64_t>(length, 15U));
      UpdateDelay();
    }
    mLatest = refresh;
    mHasLatest = true;
  }
  void Reset() {
    mHasPrevious = mHasLatest = false;
    mLengths.fill(0U);
    mLengthIndex = 0U;
    mDelay = 2U;
  }
  [[nodiscard]] bool Ready() const { return mHasPrevious && mHasLatest; }
  [[nodiscard]] float Alpha(double position) const {
    if (!Ready() || !std::isfinite(position)) return 1.0F;
    const double span = static_cast<double>(mLatest - mPrevious);
    const double sample = position - static_cast<double>(mDelay) - static_cast<double>(mPrevious);
    return static_cast<float>(std::clamp(sample / span, 0.0, 1.0));
  }
  // The game time a picture with this alpha shows, in refreshes
  [[nodiscard]] double SampleTime(float alpha) const {
    if (!Ready()) return mHasLatest ? static_cast<double>(mLatest) : 0.0;
    return static_cast<double>(mPrevious) + static_cast<double>(alpha) * static_cast<double>(mLatest - mPrevious);
  }
  [[nodiscard]] uint64_t Previous() const { return mPrevious; }
  [[nodiscard]] uint64_t Latest() const { return mLatest; }
  [[nodiscard]] uint32_t Delay() const { return mDelay; }

private:
  // The most common frame length of the last eight (ties: the longer), 1 to 6 refreshes
  void UpdateDelay() {
    std::array<uint32_t, 16> counts{};
    for (const uint32_t length : mLengths)
      if (length >= 1U && length <= 6U) ++counts[length];
    uint32_t best = mDelay, bestCount = 0U;
    for (uint32_t length = 1U; length <= 6U; ++length)
      if (counts[length] >= bestCount && counts[length] != 0U) best = length, bestCount = counts[length];
    // One odd frame does not move the delay: the usual length needs half the window
    if (bestCount >= 4U) mDelay = best;
  }
  uint64_t mPrevious = 0U, mLatest = 0U;
  bool mHasPrevious = false, mHasLatest = false;
  std::array<uint32_t, 8> mLengths{};
  uint32_t mLengthIndex = 0U;
  uint32_t mDelay = 2U;
};

// How many of the refreshes due one host frame runs before its picture. A host frame that fell behind has two or
// three due, and the game's update - every second refresh - is nearly all of their cost: run together they make this
// picture late too, which is as many refreshes due again, and the game stays at 20 to 30 pictures a second although
// its work would fit in 60. So while the refreshes left are few, one that does not fit in this picture's period waits
// for the next picture; the game may be kOneAPicture refreshes behind that way, and makes up for them, one more a
// picture, once it is ahead of the render thread again. Further behind, only a second update waits, and beyond
// kMostBehind nothing does: the game's sound would run dry.
class VrRefreshBatch {
public:
  static constexpr uint32_t kOneAPicture = 2U;
  static constexpr uint32_t kMostBehind = 4U;
  static constexpr double kPeriods = 1.5;   // what a second update may take the picture to, in picture periods
  // `ahead`: the host frame before waited for the render thread, so there are pictures ready to spare
  void Begin(bool ahead) {
    mAhead = ahead;
    mSpent = 0.0;
    mRan = mUpdates = 0U;
  }
  // A refresh ran: its seconds, and whether the game's update was in it
  void Ran(double seconds, bool updated) {
    mSpent += seconds;
    ++mRan;
    mLastUpdated = updated;
    if (updated) ++mUpdates, mUpdateSeconds = seconds;
    else mOtherSeconds = seconds;
  }
  // Before the next refresh; `due`: it and all the others not run yet
  [[nodiscard]] bool StopHere(uint32_t due, double period) const {
    if (due == 0U || due > kMostBehind || mRan == 0U || !(period > 0.0)) return false;
    if (due <= kOneAPicture)
      return !(mAhead && mRan == 1U) && mSpent + (mLastUpdated ? mOtherSeconds : mUpdateSeconds) > period;
    return mUpdates != 0U && !mLastUpdated && mSpent + mUpdateSeconds > kPeriods * period;
  }

private:
  double mSpent = 0.0;
  double mUpdateSeconds = 0.0, mOtherSeconds = 0.0;   // the latest update's, and the latest other refresh's
  uint32_t mRan = 0U, mUpdates = 0U;
  bool mLastUpdated = false, mAhead = false;
};

// The pacing diagnostics. Host frames are noted by the game thread, pictures by the render thread;
// the render thread prints the 10-second line.
class VrPacingMonitor {
public:
  // The game thread's stages of a host frame (seconds)
  enum Stage : int {
    kGameCode,       // the game's own code in its refreshes
    kDrawLists,      // the game's PICA command lists turned into draws
    kPictureHandOff, // the visual frame selected and handed to the render thread
    kFrameEnd,       // the UI's end and the frame-end hand-off (waits for the render queue)
    kFrameStart,     // input, UI start, the renderer frame's begin
    kAudio,          // DSP mixing and audio output
    kOther,          // the rest of the host frame
    kBetweenFrames,  // from the end of one host frame to the start of the next (window events)
    kStageCount
  };
  static constexpr const char* kStageNames[kStageCount] = {
      "game code", "draw lists", "picture hand-off", "frame end (render queue)", "frame start", "audio",
      "other host work", "between host frames"};
  // The render thread's stages of a picture (seconds)
  enum RenderStage : int { kRenderStart, kRenderPicture, kRenderEnd, kRenderOther, kRenderStageCount };
  static constexpr const char* kRenderStageNames[kRenderStageCount] = {
      "frame begin (GPU slot, image)", "the picture's draws", "submit", "other render work"};

  struct HostFrame {
    double Gap = 0.0;            // from the previous host frame's start
    double Period = 0.0;         // the picture period
    double WallElapsed = 0.0;    // what the scheduler would have been given (the gap)
    double ClockElapsed = 0.0;   // what it was given
    double ClockError = 0.0;
    uint32_t SlotsAdded = 0U;
    bool Resynchronised = false;
    std::array<double, kStageCount> Stages{};   // the previous host frame's stages (the gap's cause)
  };
  struct Picture {
    uint64_t Serial = 0U;
    int Kind = 0;                 // 0 the newest frame alone, 1 a new frame's first picture, 2 a repeat
    uint64_t Previous = 0U, Latest = 0U;
    float Alpha = 1.0F;
    double Position = 0.0;        // refresh position
    double SampleTime = 0.0;      // game time shown, in refreshes
    double ClockElapsed = 0.0;    // the host frame's clock step (seconds)
    double Period = 0.0;          // the picture period (seconds)
    uint64_t MissedSlots = 0U;    // the render thread's missed slots, counted since the start
    bool PacedByHeadset = false;  // false: the display interval is measured between pictures' ends
    uint64_t HeadsetFrame = 0U;
    int64_t DisplayTimeNs = 0;    // the headset's newest predicted display time at the picture's begin
    std::array<double, kRenderStageCount> Stages{};
    double Wait = 0.0;            // the headset (or pacer) wait after it
  };

  void NoteHostFrame(const HostFrame &frame) {
    std::scoped_lock lock(mMutex);
    ++mHostFrames;
    if (frame.SlotsAdded != 0U) mClockSlots += frame.SlotsAdded;
    if (frame.Resynchronised) ++mClockResyncs;
    mClockErrorSum += std::abs(frame.ClockError);
    mClockErrorNow = frame.ClockError;
    if (frame.Period > 0.0 && frame.Gap > 0.025 && frame.Gap > 1.6 * frame.Period && frame.Gap < 1.0) {
      ++mHostLate;
      for (size_t stage = 0; stage < mLateStages.size(); ++stage) mLateStages[stage] += frame.Stages[stage];
    }
    if (frame.Gap > mWorstHost.Gap && frame.Gap < 1.0) mWorstHost = frame;
    mWallStepDeviation += std::abs(frame.WallElapsed - frame.Period);
    mClockStepDeviation += std::abs(frame.ClockElapsed - frame.Period);
  }

  // Render thread: the picture's sample (from the visual frame's command)
  void BeginPicture(const Picture &picture) {
    mPending = picture;
    mHasPending = true;
  }
  [[nodiscard]] bool HasPendingPicture() const { return mHasPending; }
  Picture &PendingPicture() { return mPending; }

  // Render thread: the picture's stages, at its frame's end. Returns true when the 10-second line
  // was printed.
  bool EndPicture(std::array<double, kRenderStageCount> stages, double wait, bool trace) {
    const auto now = std::chrono::steady_clock::now();
    if (mSince == std::chrono::steady_clock::time_point{}) mSince = now;
    if (mHasPending) {
      Picture &p = mPending;
      if (p.SampleTime < 0.0) p.SampleTime = mHasLast ? mLast.SampleTime : 0.0;   // the last picture again
      p.Stages = stages;
      p.Wait = wait;
      double step = 0.0, expected = 0.0;
      // A held game (the menu) presents the same position again: not pacing
      const bool spaced = mHasLast && p.Period > 0.0 && p.Position != mLast.Position;
      if (spaced) {
        step = (p.SampleTime - mLast.SampleTime) * (1000.0 / 60.0);
        const uint64_t missed = p.MissedSlots >= mLast.MissedSlots ? p.MissedSlots - mLast.MissedSlots : 0U;
        expected = p.PacedByHeadset
                       ? p.Period * 1000.0 * (1.0 + static_cast<double>(std::min<uint64_t>(missed, 8U)))
                       : std::chrono::duration<double, std::milli>(now - mLastEnd).count();
        const double deviation = std::abs(step - expected);
        // A new game frame's discontinuity (a load, a cut) is not pacing
        if (deviation < 100.0) {
          ++mSpaced;
          mStepSum += step;
          mExpectedSum += expected;
          mDeviationSum += deviation;
          mDeviationMax = std::max(mDeviationMax, deviation);
          if (deviation > 2.0) ++mDeviationOver2;
        }
      }
      const int bin = std::clamp(static_cast<int>(std::lround(p.Alpha * 20.0F)), 0, 20);
      ++mAlphaBins[static_cast<size_t>(bin)];
      ++mPictures;
      double busy = 0.0;
      for (const double s : stages) busy += s;
      if (p.Period > 0.0 && busy > p.Period) ++mRenderLate;
      if (busy > mWorstRenderBusy) mWorstRenderBusy = busy, mWorstRender = p;
      if (trace)
        std::fprintf(stderr,
                     "TRIAEVUM_VR_PACE pic=%llu kind=%d frames=%llu..%llu alpha=%.3f pos=%.3f game_t=%.3f step_ms=%.2f "
                     "expected_ms=%.2f clock_ms=%.2f slots_missed=%llu headset_frame=%llu display_ns=%lld "
                     "render_ms begin=%.2f draws=%.2f submit=%.2f other=%.2f wait=%.2f\n",
                     static_cast<unsigned long long>(p.Serial), p.Kind, static_cast<unsigned long long>(p.Previous),
                     static_cast<unsigned long long>(p.Latest), p.Alpha, p.Position, p.SampleTime,
                     spaced ? step : 0.0, spaced ? expected : 0.0, p.ClockElapsed * 1000.0,
                     static_cast<unsigned long long>(p.MissedSlots), static_cast<unsigned long long>(p.HeadsetFrame),
                     static_cast<long long>(p.DisplayTimeNs), stages[kRenderStart] * 1000.0,
                     stages[kRenderPicture] * 1000.0, stages[kRenderEnd] * 1000.0, stages[kRenderOther] * 1000.0,
                     wait * 1000.0);
      mLast = p;
      mHasLast = true;
      mLastEnd = now;
      mHasPending = false;
    }
    const double elapsed = std::chrono::duration<double>(now - mSince).count();
    if (elapsed < 10.0) return false;
    Print(elapsed);
    mSince = now;
    return true;
  }

  // Render thread: a frame without a picture sample (a held game, the preparation screen) breaks
  // the spacing measure
  void Interrupt() { mHasLast = false; }

  void SetModes(bool pictureClock, bool sampleClock) {
    mPictureClockOn = pictureClock;
    mSampleClockOn = sampleClock;
  }

private:
  void Print(double elapsed) {
    HostFrame worstHost;
    std::array<double, kStageCount> lateStages{};
    uint64_t hostFrames = 0U, hostLate = 0U, clockSlots = 0U, clockResyncs = 0U;
    double clockErrorSum = 0.0, clockErrorNow = 0.0, wallDeviation = 0.0, clockDeviation = 0.0;
    {
      std::scoped_lock lock(mMutex);
      worstHost = mWorstHost;
      lateStages = mLateStages;
      mLateStages = {};
      hostFrames = mHostFrames, hostLate = mHostLate, clockSlots = mClockSlots, clockResyncs = mClockResyncs;
      clockErrorSum = mClockErrorSum, clockErrorNow = mClockErrorNow;
      wallDeviation = mWallStepDeviation, clockDeviation = mClockStepDeviation;
      mWorstHost = {};
      mHostFrames = mHostLate = mClockSlots = mClockResyncs = 0U;
      mClockErrorSum = mWallStepDeviation = mClockStepDeviation = 0.0;
    }
    // The two alphas most used
    int first = 0, second = -1;
    for (int bin = 1; bin <= 20; ++bin)
      if (mAlphaBins[static_cast<size_t>(bin)] > mAlphaBins[static_cast<size_t>(first)]) first = bin;
    for (int bin = 0; bin <= 20; ++bin)
      if (bin != first && mAlphaBins[static_cast<size_t>(bin)] != 0U &&
          (second < 0 || mAlphaBins[static_cast<size_t>(bin)] > mAlphaBins[static_cast<size_t>(second)]))
        second = bin;
    const auto share = [&](int bin) {
      return bin >= 0 && mPictures != 0U ? 100.0 * static_cast<double>(mAlphaBins[static_cast<size_t>(bin)]) / mPictures
                                         : 0.0;
    };
    int hostStage = 0;
    for (int stage = 1; stage < kStageCount; ++stage)
      if (worstHost.Stages[static_cast<size_t>(stage)] > worstHost.Stages[static_cast<size_t>(hostStage)])
        hostStage = stage;
    int renderStage = 0;
    for (int stage = 1; stage < kRenderStageCount; ++stage)
      if (mWorstRender.Stages[static_cast<size_t>(stage)] > mWorstRender.Stages[static_cast<size_t>(renderStage)])
        renderStage = stage;
    std::fprintf(stderr,
                 "TRIAEVUM_VR pacing (%.0f s): %llu pictures; game time a picture %.2f ms on average against %.2f ms of "
                 "display, uneven by %.2f ms on average, %.2f ms at most, %llu pictures over 2 ms; alpha %.2f (%.0f%%) "
                 "and %.2f (%.0f%%) the most used; render thread: %llu pictures over their period, the longest %.1f ms "
                 "(%s %.1f ms), %llu picture slots missed; host frames: %llu started late (over 1.6 periods), the "
                 "longest gap %.1f ms (%s %.1f ms); clock steps off the period by %.2f ms on average (the wall "
                 "clock's %.2f), the wall clock %.2f ms ahead now (%.2f on average), %llu slots added, %llu resyncs; "
                 "picture clock %s, sample clock %s\n",
                 elapsed, static_cast<unsigned long long>(mPictures), mSpaced ? mStepSum / mSpaced : 0.0,
                 mSpaced ? mExpectedSum / mSpaced : 0.0, mSpaced ? mDeviationSum / mSpaced : 0.0, mDeviationMax,
                 static_cast<unsigned long long>(mDeviationOver2), first / 20.0, share(first),
                 second < 0 ? 0.0 : second / 20.0, share(second), static_cast<unsigned long long>(mRenderLate),
                 mWorstRenderBusy * 1000.0, kRenderStageNames[renderStage],
                 mWorstRender.Stages[static_cast<size_t>(renderStage)] * 1000.0,
                 static_cast<unsigned long long>(mHasLast && mLast.MissedSlots >= mSlotsAtStart
                                                     ? mLast.MissedSlots - mSlotsAtStart : 0U),
                 static_cast<unsigned long long>(hostLate), worstHost.Gap * 1000.0, kStageNames[hostStage],
                 worstHost.Stages[static_cast<size_t>(hostStage)] * 1000.0,
                 hostFrames ? clockDeviation * 1000.0 / hostFrames : 0.0,
                 hostFrames ? wallDeviation * 1000.0 / hostFrames : 0.0, clockErrorNow * 1000.0,
                 hostFrames ? clockErrorSum * 1000.0 / hostFrames : 0.0, static_cast<unsigned long long>(clockSlots),
                 static_cast<unsigned long long>(clockResyncs), mPictureClockOn ? "on" : "off",
                 mSampleClockOn ? "on" : "off");
    // Where the time of the late host frames went: the longest's stages, and all of them on average
    if (hostLate != 0U) {
      std::array<char, 512> parts{};
      size_t used = 0U;
      for (size_t stage = 0; stage < lateStages.size() && used < parts.size(); ++stage)
        used += static_cast<size_t>(std::max(0, std::snprintf(
            parts.data() + used, parts.size() - used, "%s %s %.1f / %.1f", stage != 0U ? "," : "", kStageNames[stage],
            worstHost.Stages[stage] * 1000.0, lateStages[stage] * 1000.0 / static_cast<double>(hostLate))));
      std::fprintf(stderr, "TRIAEVUM_VR late host frames, ms in the longest / on average:%s\n", parts.data());
    }
    mSlotsAtStart = mHasLast ? mLast.MissedSlots : mSlotsAtStart;
    mPictures = mSpaced = mDeviationOver2 = mRenderLate = 0U;
    mStepSum = mExpectedSum = mDeviationSum = mDeviationMax = mWorstRenderBusy = 0.0;
    mWorstRender = {};
    mAlphaBins.fill(0U);
  }

  std::mutex mMutex;   // the game thread's figures below
  uint64_t mHostFrames = 0U, mHostLate = 0U, mClockSlots = 0U, mClockResyncs = 0U;
  double mClockErrorSum = 0.0, mClockErrorNow = 0.0, mWallStepDeviation = 0.0, mClockStepDeviation = 0.0;
  HostFrame mWorstHost;
  std::array<double, kStageCount> mLateStages{};
  // The render thread's
  Picture mPending, mLast, mWorstRender;
  bool mHasPending = false, mHasLast = false;
  std::chrono::steady_clock::time_point mSince{}, mLastEnd{};
  uint64_t mPictures = 0U, mSpaced = 0U, mDeviationOver2 = 0U, mRenderLate = 0U, mSlotsAtStart = 0U;
  double mStepSum = 0.0, mExpectedSum = 0.0, mDeviationSum = 0.0, mDeviationMax = 0.0, mWorstRenderBusy = 0.0;
  std::array<uint64_t, 21> mAlphaBins{};
  bool mPictureClockOn = true, mSampleClockOn = true;
};

} // namespace Oot3dNativeGame
