#pragma once
// When a standalone headset's CPU boost is asked for (vr.cfg cpu_level = boost). The headset gives its fastest
// CPU speed for a limited time only - on the Quest 3 about 45 s in one go and a fifth of the app's time - and an
// app that keeps asking past that runs at the ordinary speed until it lets go of the boost. So the boost is asked
// for while the game's or the render thread is short of time, in any area, and let go once both have room again.
// Kept apart from the OpenXR code so that it can be run on its own (tests/vr_cpu_boost_tests.cpp).
//
// The time it may take is saved up: kPerSecond of every second, kCapSeconds at most. kReserveSeconds of it are kept
// for heavy moments, those whose pictures need clearly more than their time. Everything else - a thread nearly out of
// time or a little over it, an area that is still loading, the ordinary play after a heavy moment - leaves them.
// How much is needed is told by the work on a picture: once a thread is behind, it is busy all of the time however
// far behind it is.
//
// While the GPU itself needs all of a picture's time, a faster CPU brings no more pictures unless the thread is
// slower still: the boost is then asked for only for a thread that stays behind, and let go as soon as it would
// keep up with the GPU at the ordinary speed.
#include <algorithm>
#include <cstdint>

namespace Fast::Vr {

class CpuBoostControl {
  public:
    enum class State : uint8_t {
        Starting,   // the session's first seconds: the game's own start
        Held,       // a menu, or the headset away: the game does not run
        Arriving,   // the first seconds of an area
        Play,
    };
    static constexpr double kCapSeconds = 25.0;
    static constexpr double kFirstSeconds = 20.0;
    static constexpr double kPerSecond = 0.15;
    static constexpr double kReserveSeconds = 8.0;
    static constexpr double kLeastToStart = 3.0;
    static constexpr double kLeastOn = 1.5;    // the headset also counts how often it is asked
    static constexpr double kLeastOff = 1.0;
    static constexpr double kRoomFor = 1.0;
    // The busier thread's share of its time at work: short of time, falling behind, and - at the boosted
    // speed, about a quarter faster - room enough to do without
    static constexpr float kShort = 0.92F;
    static constexpr float kBehind = 0.97F;
    static constexpr float kRoom = 0.70F;
    // While the GPU is the limit: room enough at the boosted speed, and how long a thread has been behind
    static constexpr float kRoomBesideGpu = 0.80F;
    static constexpr double kBehindFor = 0.15;
    // A heavy moment: the work on a picture at the ordinary speed, as a share of a picture's time, and how long the
    // reserve stays open after it. kFaster: the boosted speed against the ordinary one
    static constexpr float kHeavy = 1.15F;
    static constexpr double kHeavyLasts = 1.0;
    static constexpr float kFaster = 1.23F;
    // The GPU's share of a picture's time from which it is taken for the limit
    static constexpr float kGpuFull = 0.90F;

    // Called about once a headset frame; `load`: the busier thread's share of its time at work, `work`: its work on a
    // picture as a share of a picture's time, `gpu`: the GPU's. True: the boost is wanted now.
    bool Update(double now, State state, float load, float work, float gpu = 0.0F) noexcept {
        const double step = mStarted ? std::clamp(now - mLast, 0.0, 1.0) : 0.0;
        mStarted = true;
        mLast = now;
        mCredit = std::clamp(mCredit + step * kPerSecond - (mOn ? step : 0.0), 0.0, kCapSeconds);
        if (state == State::Held) load = 0.0F;
        const bool gpuFull = state == State::Play && gpu >= kGpuFull;
        const bool behind = state == State::Play && load >= kBehind;
        if (!behind) mBehindSince = now;
        if (state == State::Play && work * (mOn ? kFaster : 1.0F) >= kHeavy) mHeavyAt = now;
        const double keep = now - mHeavyAt <= kHeavyLasts ? 0.0 : kReserveSeconds;
        const bool wanted = state == State::Starting ||
                            (gpuFull ? behind && now - mBehindSince >= kBehindFor : load >= kShort);
        if (!mOn) {
            if (!wanted || now - mOffAt < kLeastOff || mCredit < keep + kLeastToStart) return false;
            mOn = true;
            mOnAt = mRoomSince = now;
            return true;
        }
        if (state == State::Starting || load >= (gpuFull ? kRoomBesideGpu : kRoom)) mRoomSince = now;
        if (mCredit <= keep || (now - mRoomSince >= kRoomFor && now - mOnAt >= kLeastOn)) {
            mOn = false;
            mOffAt = now;
        }
        return mOn;
    }

    [[nodiscard]] bool On() const noexcept { return mOn; }
    [[nodiscard]] double Credit() const noexcept { return mCredit; }
    // Seconds since it was last turned on
    [[nodiscard]] double OnFor() const noexcept { return mLast - mOnAt; }

  private:
    double mCredit = kFirstSeconds;
    double mLast = 0.0, mOnAt = 0.0, mOffAt = -1.0e9, mRoomSince = 0.0, mBehindSince = 0.0, mHeavyAt = -1.0e9;
    bool mStarted = false, mOn = false;
};

// The share of its time one thread spent at work over its last few frames
class ThreadLoadWindow {
  public:
    static constexpr uint32_t kFrames = 6U;
    // Seconds at work, and since the frame before
    float Note(double busy, double gap) noexcept {
        if (!(gap > 0.0)) return Load();
        const uint32_t slot = mNext++ % kFrames;
        mGap[slot] = gap;
        mBusy[slot] = std::clamp(busy, 0.0, gap);
        return Load();
    }
    // Seconds at work a frame, on average
    [[nodiscard]] float Work() const noexcept {
        if (mNext < kFrames) return 0.0F;
        double busy = 0.0;
        for (const double each : mBusy) busy += each;
        return static_cast<float>(busy / kFrames);
    }
    [[nodiscard]] float Load() const noexcept {
        if (mNext < kFrames) return 0.0F;
        double busy = 0.0, gap = 0.0;
        for (uint32_t slot = 0; slot < kFrames; ++slot) busy += mBusy[slot], gap += mGap[slot];
        return gap > 0.0 ? static_cast<float>(busy / gap) : 0.0F;
    }

  private:
    double mBusy[kFrames] = {}, mGap[kFrames] = {};
    uint32_t mNext = 0U;
};

} // namespace Fast::Vr
