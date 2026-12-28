#pragma once
// A controller lost and found again, told from a fast swing by its poses from one headset frame to the next: a swing
// goes from place to place, however fast; a controller found again is somewhere else at once.
// Kept apart from the OpenXR code so that it can be run on its own (tests/vr_hand_jump_tests.cpp).
#include <algorithm>
#include <cmath>
#include <limits>

namespace Fast::Vr {

class HandJump {
  public:
    // Faster than any hand: metres and degrees a second, and the least that counts between two poses close in time
    static constexpr float kSpeed = 25.0F, kTurnSpeed = 4000.0F;
    static constexpr float kLeast = 0.25F, kLeastTurn = 60.0F;
    static constexpr double kLongest = 0.05;   // Seconds between two poses: a longer gap allows no more than this one

    // Each valid pose of the controller in turn, with its time in seconds
    void Add(const float position[3], const float orientation[4], double time) noexcept {
        if (mHave && !(time > mTime)) return;
        if (mHave) {
            const auto dt = static_cast<float>(std::min(time - mTime, kLongest));
            float moved = 0.0F, dot = 0.0F;
            for (int axis = 0; axis < 3; ++axis) {
                const float d = position[axis] - mPosition[axis];
                moved += d * d;
            }
            for (int axis = 0; axis < 4; ++axis) dot += orientation[axis] * mOrientation[axis];
            const float turned = 2.0F * std::acos(std::min(1.0F, std::fabs(dot))) * 57.29578F;
            if (std::sqrt(moved) > std::max(kLeast, kSpeed * dt) || turned > std::max(kLeastTurn, kTurnSpeed * dt)) mJumped = time;
        }
        std::copy_n(position, 3, mPosition);
        std::copy_n(orientation, 4, mOrientation);
        mTime = time, mHave = true;
    }

    // Whether it has jumped since a pose of that time
    [[nodiscard]] bool Since(double time) const noexcept { return time < mJumped; }

  private:
    float mPosition[3] = {}, mOrientation[4] = {0.0F, 0.0F, 0.0F, 1.0F};
    double mTime = 0.0, mJumped = -std::numeric_limits<double>::infinity();
    bool mHave = false;
};

} // namespace Fast::Vr
