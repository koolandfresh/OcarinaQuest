#pragma once
// Even pacing's judgement (Settings::AdaptiveRate), once a second on the headset thread: the whole
// share of the headset's rate the pictures are paced to (1: every frame; 2, 3, 4: every second,
// third, fourth - 90 Hz: 45, 30, 22.5; 120 Hz: 60, 40, 30), so every picture is shown equally long.
// Kept apart from the OpenXR code so that it can be run on its own (tests/vr_even_pacing_tests.cpp).
//
// The rules, for a GPU that sits near the line between two rates:
// - A rate that did not hold is remembered by what the GPU spent on a picture then, and is tried again
// only once the GPU spends clearly less (the memory fades slowly, so a mistaken one cannot stay for
// ever); the room must also last three seconds running, not be one second's dip. Otherwise a faster
// rate is tried again and again and given up within seconds each time.
// - Too few pictures must last two seconds running, and a second whose shortfall is one long wait (a
// pipeline made, a slow game step: under the quarter second that counts as a stall) is a hitch, not
// the steady rate.
// - A fall goes straight to the rate the GPU's time allows (no second or two at a rate it cannot
// keep on the way down).
#include <algorithm>
#include <array>
#include <cstdint>

namespace Fast::Vr {

struct EvenPacingSecond {
    double Now = 0.0;                 // seconds on a steady clock
    double Share = 0.0;               // the share of the headset's frames that had a new picture
    double MissedShare = 0.0;         // the share of its refreshes missed
    double LongestGapSeconds = 0.0;   // the longest wait for a new picture in the second
    float GpuMs = 0.0F;               // the GPU's time on a picture's drawing, smoothed (0: not known)
    float RenderIdleShare = 0.0F;     // the share of a picture's frames the render thread waited
    uint32_t HeadsetHz = 90U;
    uint32_t CappedFrames = 1U;       // headset frames a picture by the frame cap alone
    // Dynamic resolution: a picture's GPU time at the smallest size allowed (0: none - the GPU's time as it
    // is). A faster rate is tried against this: resolution is given for the rate. And while the eyes can
    // still be drawn smaller, late frames are resolution's to mend, not a slower rate's.
    float RoomGpuMs = 0.0F;
    bool ResolutionCanGive = false;
    bool AfterSceneChange = false;    // the seconds after a load or warp
    bool PaceOnMissed = true;
    bool PaceOnGpu = true;
};

enum class EvenPacingEvent : uint8_t { None, SceneChange, Stall, Down, Up, NoTry };

struct EvenPacingResult {
    EvenPacingEvent Event = EvenPacingEvent::None;
    uint32_t Divisor = 1U;      // after the judgement
    bool Late = false;          // Down: by the headset's missed refreshes (else by the pictures' share)
    float AllowedMs = 0.0F;     // NoTry: what the GPU's time on a picture must come under
    float FasterMs = 0.0F;      // NoTry: the faster rate's time for a picture
    bool Remembered = false;    // NoTry: held back by a try that did not hold
};

class EvenPacing {
  public:
    static constexpr uint32_t kMaxDivisor = 4U;
    // A remembered rate is tried again once the GPU spends this much less than when it failed
    static constexpr float kClearlyLessMs = 1.0F;
    // And the memory fades by this much a minute
    static constexpr float kFadeMsPerMinute = 0.05F;

    [[nodiscard]] uint32_t Divisor() const noexcept { return mDivisor; }
    void Reset() noexcept { *this = EvenPacing{}; }

    // What a picture's GPU time may be for `divisor` headset frames a picture to be tried: the frames'
    // time with a fifth to spare and 1.5 ms (the headset's own copies and its compositor share the
    // GPU), and under what it spent when that rate last failed.
    [[nodiscard]] float AllowedMs(uint32_t divisor, uint32_t headsetHz, double now, bool* remembered = nullptr) const noexcept {
        const float frameMs = 1000.0F * static_cast<float>(divisor) / static_cast<float>(std::max(headsetHz, 1U));
        float allowed = (frameMs - 1.5F) / 1.2F;
        if (remembered != nullptr) *remembered = false;
        if (divisor < mFailedAtMs.size() && mFailedAtMs[divisor] > 0.0F) {
            const float faded = mFailedAtMs[divisor] - kClearlyLessMs +
                                kFadeMsPerMinute * static_cast<float>(std::max(0.0, now - mFailedAt[divisor]) / 60.0);
            if (faded < allowed) {
                allowed = faded;
                if (remembered != nullptr) *remembered = true;
            }
        }
        return allowed;
    }

    EvenPacingResult Judge(const EvenPacingSecond& in) noexcept {
        EvenPacingResult out;
        out.Divisor = mDivisor;
        const uint32_t hz = std::max(in.HeadsetHz, 1U);
        const bool stalled = in.LongestGapSeconds >= 0.25;
        const auto forget = [&] { mLowSeconds = mLateSeconds = mRoomSeconds = 0U; };
        // A load or warp and the seconds after it: not the steady rate
        if (in.AfterSceneChange) {
            forget();
            if (in.Share < 0.85 / mDivisor || stalled) out.Event = EvenPacingEvent::SceneChange;
            return out;
        }
        // A stall (a load, pipelines made, the menu) is judged by neither way, nor the two seconds after
        if (stalled) mAfterStall = 2U;
        else if (mAfterStall != 0U) {
            --mAfterStall;
            forget();
            return out;
        }
        if (in.Share < 0.3 / mDivisor || stalled) {
            forget();
            if (stalled && in.Share >= 0.3 / mDivisor) out.Event = EvenPacingEvent::Stall;
            return out;
        }
        const double since = in.Now - mChanged;
        const float gpuMs = in.RoomGpuMs > 0.0F ? in.RoomGpuMs : in.GpuMs;
        const uint32_t frames = std::max(in.CappedFrames, mDivisor);
        const double interval = static_cast<double>(frames) / hz;
        // One long wait in an otherwise steady second: a hitch (a pipeline made, a slow game step)
        const bool hitch = in.LongestGapSeconds >= std::max(0.1, 2.5 * interval);
        mLateSeconds = in.PaceOnMissed && in.MissedShare > 0.04 && !in.ResolutionCanGive ? mLateSeconds + 1U : 0U;
        const bool late = mLateSeconds >= 2U;
        const bool low = in.Share < 0.85 / mDivisor;
        if (!low) mLowSeconds = 0U;
        else if (!hitch) ++mLowSeconds;
        const bool tooFew = mLowSeconds >= 2U;
        if (mDivisor < kMaxDivisor && (tooFew || late) && since > 2.0) {
            // What the GPU spent when this rate did not hold. Late frames are the GPU's doing; too few
            // pictures only if the GPU was busy for at least half of a picture's time (else the
            // game's own threads were short, which a GPU figure must not remember).
            const float at = mTried && mTriedGpuMs > 0.0F && gpuMs > 0.0F ? std::min(mTriedGpuMs, gpuMs)
                             : gpuMs > 0.0F ? gpuMs : mTriedGpuMs;
            const bool gpuBusy = at >= 500.0F * static_cast<float>(interval);
            if (at > 0.0F && (late || (mTried && since < 20.0 && gpuBusy))) {
                float& failed = mFailedAtMs[mDivisor];
                failed = failed > 0.0F ? std::min(failed, at) : at;
                mFailedAt[mDivisor] = in.Now;
            }
            // A step back that did not hold: wait longer before the next
            mRetryAfter = since < 20.0 ? std::min(mRetryAfter * 2.0, late ? 180.0 : 30.0) : 8.0;
            if (late) mRetryAfter = std::max(mRetryAfter, 30.0);
            forget();
            mTried = false;
            ++mDivisor;
            // Straight to a rate the GPU's time allows
            while (in.PaceOnGpu && gpuMs > 0.0F && mDivisor < kMaxDivisor &&
                   gpuMs > AllowedMs(mDivisor, hz, in.Now))
                ++mDivisor;
            mChanged = in.Now;
            out.Event = EvenPacingEvent::Down;
            out.Divisor = mDivisor;
            out.Late = late;
            return out;
        }
        if (mDivisor > 1U && since > mRetryAfter &&
            in.RenderIdleShare > 1.0F - 0.9F * static_cast<float>(mDivisor - 1U) / static_cast<float>(mDivisor)) {
            const uint32_t faster = mDivisor - 1U;
            bool remembered = false;
            const float allowed = AllowedMs(faster, hz, in.Now, &remembered);
            if (in.PaceOnGpu && gpuMs > 0.0F && gpuMs > allowed) {
                mRoomSeconds = 0U;
                out.Event = EvenPacingEvent::NoTry;
                out.AllowedMs = allowed;
                out.FasterMs = 1000.0F * static_cast<float>(faster) / static_cast<float>(hz);
                out.Remembered = remembered;
                return out;
            }
            // The room must last (the GPU's figure dips for a second in passing)
            if (++mRoomSeconds < 3U) return out;
            mRoomSeconds = 0U;
            mLowSeconds = mLateSeconds = 0U;
            mDivisor = faster;
            mChanged = in.Now;
            mTried = true;
            mTriedGpuMs = gpuMs;
            out.Event = EvenPacingEvent::Up;
            out.Divisor = mDivisor;
            return out;
        }
        mRoomSeconds = 0U;
        return out;
    }

  private:
    uint32_t mDivisor = 1U;
    double mChanged = -1.0e9;        // when the divisor last changed
    double mRetryAfter = 8.0;        // seconds before a step back is tried
    uint32_t mLowSeconds = 0U, mLateSeconds = 0U, mRoomSeconds = 0U, mAfterStall = 0U;
    bool mTried = false;             // the last change was a step back to a faster rate
    float mTriedGpuMs = 0.0F;        // what the GPU spent on a picture when it was tried
    // By divisor: what the GPU spent when that rate did not hold (0: nothing remembered), and when
    std::array<float, kMaxDivisor + 1U> mFailedAtMs{};
    std::array<double, kMaxDivisor + 1U> mFailedAt{};
};

} // namespace Fast::Vr
