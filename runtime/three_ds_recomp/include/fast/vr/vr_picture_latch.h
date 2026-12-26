#pragma once
// How many headset frames after its submit an eyes' picture is shown (PictureDue in gfx_vulkan_openxr.cpp).
// Kept apart from the OpenXR code so that it can be run on its own (tests/vr_picture_latch_tests.cpp).
//
// The number is what the GPU's time on a picture needs, with a fifth and 2 ms to spare and the time between the
// frame's start and the submit: at least 2 and at most the picture's share of frames, or a little more where the
// picture is submitted before the headset's wait. Each change of it shows one picture longer or shorter, so it
// rises at once, but falls only once fewer frames have been enough, with time to spare, for a while.
//
// In pairs (a picture every second frame, the runtime making the others): the headset's frames come two at a time,
// an odd number is shown as the even one above it, and every change repeats or drops a whole picture. The number
// then moves by two and settles for longer.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Fast::Vr {

class PictureLatch {
  public:
    static constexpr float kSpareMs = 1.5F, kPairSpareMs = 3.0F;
    static constexpr double kSettleSeconds = 3.0, kPairSettleSeconds = 10.0;

    // `gpuMs`: the GPU's time on a picture (0: not known yet); `afterMs`: from the frame's start to the submit;
    // `share`: a picture's own headset frames; `most`: the largest number allowed
    uint32_t Update(double now, float gpuMs, float afterMs, float periodMs, uint32_t share, uint32_t most,
                    bool pairs) noexcept {
        const uint32_t cap = pairs ? share + 2U : most;
        const auto needs = [&](float spare) {
            auto count = static_cast<uint32_t>(std::clamp(
                std::ceil((gpuMs * 1.2F + 2.0F + afterMs + spare) / periodMs), 2.0F, static_cast<float>(cap)));
            if (pairs) count = std::min(count + (count & 1U), cap);
            return count;
        };
        if (gpuMs <= 0.0F) {
            mFrames = share;
            mSettling = false;
        } else if (needs(0.0F) > mFrames) {
            mFrames = needs(0.0F);
            mSettling = false;
        } else if (const uint32_t fewer = needs(pairs ? kPairSpareMs : kSpareMs); fewer < mFrames) {
            if (!mSettling) {
                mSettling = true;
                mFewerSince = now;
            } else if (now - mFewerSince >= (pairs ? kPairSettleSeconds : kSettleSeconds)) {
                mFrames = fewer;
                mSettling = false;
            }
        } else {
            mSettling = false;
        }
        mFrames = std::min(mFrames, cap);
        return mFrames;
    }

    [[nodiscard]] uint32_t Frames() const noexcept { return mFrames; }

  private:
    uint32_t mFrames = 2U;
    double mFewerSince = 0.0;
    bool mSettling = false;
};

} // namespace Fast::Vr
