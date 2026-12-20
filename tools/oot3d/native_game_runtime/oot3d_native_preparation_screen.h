#pragma once

#include "fast/renderer3ds/pica_program_preparation.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace Oot3dNativeGame {

// What the preparation screen shows at a moment, in words and numbers: drawn in VR's pause panel's stone
// (Oot3dA32Window::BuildVrPreparationPresentation), or plainly by ImGui when the stone is not available.
struct PreparationView {
    std::string Title;      // "Preparing OcarinaQuest", "Compiling shaders", ...
    std::string Subtitle;   // One line under the title: what is happening and that it happens once
    std::string Step;       // The bar's label
    float Fraction = 0.0F;  // The bar, 0..1
    bool Indeterminate = false;   // No count is known yet: the bar shows motion instead of an amount
    size_t Done = 0, Total = 0;   // "Done of Total" (Total 0: no count shown)
    double SecondsLeft = -1.0;    // The estimate from the measured rate (negative: not measured yet)
    bool Long = false;            // A compilation of minutes: the notes below the bar are shown
    std::vector<std::string> Notes;
};

// Initial preparation, shown in place of the game. First the guest waits
// (its clock does not run) until the renderer's startup preparation is ready:
// the always-available program parts and the upscaler feature of the last run.
// Then the first frames render under the screen until they run within budget,
// so the remaining first-use costs (an upscaler feature for new parameters,
// the first scene's grass placements) are paid before gameplay is shown.
// Last (VR), the screen stays up - the game's frames running under it, as the first frames - while the
// pipelines of the recipe lists are made ahead of play: they can only be made once the first frames have
// shown which vertex programs the session draws with. With the driver's cache warm that is seconds; on a
// first start (an empty cache: a new installation, a driver update) every shader is compiled, which takes
// minutes and is shown as a first-time process with its progress, so that no play is spent on it.
class NativePreparationScreen {
  public:
    using Clock = std::chrono::steady_clock;
    enum class Phase : uint8_t { Programs, FirstFrames, Shaders, Done };
    // The shaders' wait ends once nothing has been made for this long (the thread looks for work four times a
    // second), and never lasts longer than the limit.
    static constexpr double kShadersIdleSeconds = 1.0;
    static constexpr double kShadersLimitSeconds = 30.0 * 60.0;
    // The driver compiled this many itself: a first start, told as one.
    static constexpr size_t kFirstTimeCompiled = 12U;

    // A frame within budget, and how many in a row end the first frames.
    static constexpr double kSteadyFrameMilliseconds = 100.0;
    static constexpr uint32_t kSteadyFrames = 10U;
    // The first frames never hold the screen longer than this.
    static constexpr double kFirstFramesLimitSeconds = 30.0;

    explicit NativePreparationScreen(Clock::time_point start) noexcept
        : mStart(start) {}

    // Before a host frame: true while the guest must wait.
    bool HoldsGuest(const Fast::Renderer3ds::PicaPreparationStatus& status,
                    Clock::time_point now) noexcept {
        mPipelinesStarted = status.PipelinesStarted;
        if (mPhase == Phase::Shaders) {
            if (status.PipelinesBusy) mShadersIdleSince = now;
            NoteShadersRate(status, now);
            mFirstTime = mFirstTime || status.PipelinesCompiled >= kFirstTimeCompiled;
            mShadersSeconds = Seconds(mShadersStart, now);
            if ((!status.PipelinesStarted || Seconds(mShadersIdleSince, now) >= kShadersIdleSeconds ||
                 mShadersSeconds >= kShadersLimitSeconds) &&
                mShadersSeconds >= mShadersAtLeastSeconds) {
                mPhase = Phase::Done;
            }
            // Not this hold: a frame held here submits no picture to a headset, which would keep showing the
            // game's last one and look hung. The window's own hold of the game - the one a menu and VR's pause
            // use, whose frames are shown - holds it in this phase.
            return false;
        }
        if (mPhase != Phase::Programs) return false;
        if (!mHoldStarted) {
            mHoldStart = now;
            mHoldStarted = true;
        }
        mParts = status.Parts;
        if (!status.Ready()) return true;
        mPhase = Phase::FirstFrames;
        mStartupSeconds = Seconds(mStart, now);
        mWaitSeconds = Seconds(mHoldStart, now);
        mFirstFramesStart = now;
        return false;
    }

    // After a completed host frame of the guest.
    void ObserveFrame(double milliseconds, Clock::time_point now) noexcept {
        if (mPhase != Phase::FirstFrames) return;
        ++mFirstFrames;
        mSteadyFrames = milliseconds < kSteadyFrameMilliseconds ? mSteadyFrames + 1U : 0U;
        mFirstFramesSeconds = Seconds(mFirstFramesStart, now);
        if (mSteadyFrames >= kSteadyFrames || mFirstFramesSeconds >= kFirstFramesLimitSeconds) {
            mPhase = mPipelinesStarted ? Phase::Shaders : Phase::Done;
            mShadersStart = mShadersIdleSince = now;
        }
    }

    // Tests: the shaders' wait lasts at least this long, so that the screen can be seen with a warm cache
    void SetShadersAtLeast(double seconds) noexcept { mShadersAtLeastSeconds = seconds; }

    [[nodiscard]] Phase CurrentPhase() const noexcept { return mPhase; }
    [[nodiscard]] bool CoversFrame() const noexcept { return mPhase != Phase::Done; }
    [[nodiscard]] bool Done() const noexcept { return mPhase == Phase::Done; }
    // Once, when the preparation has ended (after a frame or a wait): its summary is due.
    [[nodiscard]] bool TakeEnded() noexcept {
        if (mPhase != Phase::Done || mEndReported) return false;
        mEndReported = true;
        return true;
    }
    // From the start of the preparation to the guest's first frame, and the
    // part of it the host loop held the guest.
    [[nodiscard]] double StartupSeconds() const noexcept { return mStartupSeconds; }
    [[nodiscard]] double WaitSeconds() const noexcept { return mWaitSeconds; }
    [[nodiscard]] double FirstFramesSeconds() const noexcept { return mFirstFramesSeconds; }
    [[nodiscard]] uint32_t FirstFrames() const noexcept { return mFirstFrames; }
    [[nodiscard]] size_t Parts() const noexcept { return mParts; }
    [[nodiscard]] uint32_t SteadyFrames() const noexcept { return mSteadyFrames; }
    [[nodiscard]] double ShadersSeconds() const noexcept { return mShadersSeconds; }
    [[nodiscard]] bool FirstTime() const noexcept { return mFirstTime; }

    // The screen's words and numbers for this frame
    [[nodiscard]] PreparationView Describe(const Fast::Renderer3ds::PicaPreparationStatus& status) const {
        return DescribePhase(mPhase, status, mFirstTime || status.PipelinesCompiled >= kFirstTimeCompiled, mRate);
    }
    // For any phase: `firstTime` many shaders compiled by the driver, `rate` the shaders made a second (0: not
    // measured)
    [[nodiscard]] static PreparationView DescribePhase(Phase phase, const Fast::Renderer3ds::PicaPreparationStatus& status,
                                                       bool firstTime, double rate);
    // The plain screen, drawn by ImGui over everything else of this frame: the fallback when the stone is not
    // available
    void Draw(const Fast::Renderer3ds::PicaPreparationStatus& status) const;

    // The shaders' rate is measured from this many seconds after the first one is made (the first ones are the
    // slowest while the driver warms up), and an estimate is shown once it covers this many
    static constexpr double kRateSettleSeconds = 3.0;
    static constexpr size_t kRateMinimumShaders = 20U;

  private:
    void NoteShadersRate(const Fast::Renderer3ds::PicaPreparationStatus& status, Clock::time_point now) noexcept {
        if (status.PipelinesTotal == 0U || status.PipelinesDone == 0U) return;
        if (!mRateStarted) {
            mRateStarted = true;
            mRateStart = now;
            mRateDone = status.PipelinesDone;
            return;
        }
        // A new batch counts from 0 again: measured afresh
        if (status.PipelinesDone < mRateDone) {
            mRateStart = now;
            mRateDone = status.PipelinesDone;
            mRate = 0.0;
            return;
        }
        const double seconds = Seconds(mRateStart, now);
        const size_t made = status.PipelinesDone - mRateDone;
        if (seconds >= kRateSettleSeconds && made >= kRateMinimumShaders) mRate = static_cast<double>(made) / seconds;
    }

    static double Seconds(Clock::time_point from, Clock::time_point to) noexcept {
        return std::chrono::duration<double>(to - from).count();
    }

    Clock::time_point mStart;
    Clock::time_point mHoldStart{};
    Clock::time_point mFirstFramesStart{};
    Clock::time_point mShadersStart{}, mShadersIdleSince{};
    bool mPipelinesStarted = false, mFirstTime = false;
    double mShadersSeconds = 0.0, mShadersAtLeastSeconds = 0.0;
    bool mRateStarted = false;
    Clock::time_point mRateStart{};
    size_t mRateDone = 0;
    double mRate = 0.0;   // Shaders a second; 0 until measured
    bool mHoldStarted = false, mEndReported = false;
    Phase mPhase = Phase::Programs;
    size_t mParts = 0;
    uint32_t mFirstFrames = 0;
    uint32_t mSteadyFrames = 0;
    double mStartupSeconds = 0.0;
    double mWaitSeconds = 0.0;
    double mFirstFramesSeconds = 0.0;
};

} // namespace Oot3dNativeGame
