#pragma once

#include "fast/vr/vr_head.h"

#include <algorithm>
#include <cmath>

namespace Oot3dVr {

// Filter the pose shared by the weapon, reticle and projectile. Keep full
// range of motion and converge to the real hand when it is held still.
struct AimFilter {
    Fast::Vr::HandSample previous{};
    int weapon = 0;

    void apply(Fast::Vr::HandSample& hand, int item, float sensitivity, bool latched) {
        if (!item || !latched || !hand.Valid || !(sensitivity < 100.0F)) {
            weapon = 0;
            return;
        }
        const double dt = hand.Time - previous.Time;
        if (weapon == item && dt >= 0.0 && dt < 0.10) {
            const float tau = 0.0008F * (100.0F - std::max(sensitivity, 25.0F));
            const float weight = 1.0F - std::exp(-static_cast<float>(dt) / tau);
            steady(hand.Grip, previous.Grip, weight);
            if (hand.AimValid && previous.AimValid) steady(hand.Aim, previous.Aim, weight);
        }
        previous = hand;
        weapon = item;
    }

private:
    static void steady(Fast::Vr::Pose& pose, const Fast::Vr::Pose& old, float weight) {
        float dot = 0.0F, distance2 = 0.0F;
        for (int i = 0; i < 4; ++i) dot += pose.Orientation[i] * old.Orientation[i];
        for (int i = 0; i < 3; ++i) {
            const float d = pose.Position[i] - old.Position[i];
            distance2 += d * d;
        }
        // Ease the filter out for deliberate swings, recentres and large reaches.
        const float catchUp = std::clamp(std::max(distance2 / 0.01F, (1.0F - std::abs(dot)) * 100.0F), 0.0F, 1.0F);
        const float keep = (1.0F - weight) * (1.0F - catchUp);
        if (!(keep > 0.0F)) return;
        float q[4], length2 = 0.0F;
        for (int i = 0; i < 4; ++i) {
            q[i] = (1.0F - keep) * pose.Orientation[i] + std::copysign(keep, dot) * old.Orientation[i];
            length2 += q[i] * q[i];
        }
        if (!(length2 > 0.0F)) return;
        const float inverse = 1.0F / std::sqrt(length2);
        for (int i = 0; i < 4; ++i) pose.Orientation[i] = q[i] * inverse;
        for (int i = 0; i < 3; ++i) pose.Position[i] += keep * (old.Position[i] - pose.Position[i]);
    }
};

} // namespace Oot3dVr
