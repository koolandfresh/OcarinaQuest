#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

// Physical measurements stay in OpenXR LOCAL metres, before any world mirror. The
// game receives ordinary buttons and stick values and retains its own simulation.
namespace Oot3dA32Window::Fishing {
struct Point {
    float x = 0, y = 0, z = 0;
    Point operator-(Point b) const { return {x - b.x, y - b.y, z - b.z}; }
    float Dot(Point b) const { return x * b.x + y * b.y + z * b.z; }
    float Square() const { return Dot(*this); }
};

struct Sample {
    Point rod, crank, right, up, forward;
    double time = 0;
    bool left = false, reverse = false, crankValid = false;
    float trigger = 0, grip = 0;
};

struct Commands {
    bool cast = false, twitch = false, reel = false, fast = false, pull = false;
};

struct Winding {
    double moved = 0;
    float travel = 0, speed = 0;
    bool engaged = false, fast = false;

    bool Step(const Sample& old, const Sample& now, float dt) {
        // A small circle beside the dominant hand. The handle at the top travels
        // towards the tip, down, back and up. Either arm may be dominant.
        auto plane = [](const Sample& s, float& x, float& y) {
            const Point delta = s.crank - s.rod;
            const float side = delta.Dot(s.right) * (s.left ? 1.0F : -1.0F);
            x = delta.Dot(s.forward) - 0.06F;
            y = delta.Dot(s.up) + 0.04F;
            const float r2 = x * x + y * y;
            return s.crankValid && s.grip >= 0.45F && side >= 0.035F && side <= 0.38F &&
                   r2 >= 0.012F * 0.012F && r2 <= 0.20F * 0.20F;
        };
        float x, y, u, v;
        if (!plane(old, x, y) || !plane(now, u, v)) return false;
        const float radius = std::sqrt(u * u + v * v);
        const float angle = std::atan2(u * y - x * v, u * x + v * y) * (now.reverse ? -1.0F : 1.0F);
        if (angle < -0.025F || angle > std::min(1.4F, dt * 38.0F + 0.14F)) return false;
        // Reject rod-only motion and a shared translation. Count only the part the
        // winding hand actually travelled in the same direction around the axle.
        const Point step = now.crank - old.crank;
        const float tangent = (step.Dot(now.forward) * v - step.Dot(now.up) * u) *
                              (now.reverse ? -1.0F : 1.0F) / radius;
        if (angle > 0.004F && tangent > 0.0002F && tangent > 0.35F * angle * radius) {
            const float progress = std::min(angle, tangent / radius);
            const float rate = progress / dt;
            speed += (rate - speed) * std::min(1.0F, dt * 15.0F);
            moved = now.time;
            travel += progress;
            if (travel >= 0.16F && speed >= 0.8F) engaged = true;
            fast = engaged && speed >= (fast ? 3.77F : 4.71F);
        } else if (now.time - moved >= 0.075) return false;
        return true;
    }
};

struct Gestures {
    Sample previous;
    Winding wind;
    Commands output;
    bool valid = false, triggerReady = false, crankReady = false, casting = false;
    int phase = -1;
    Point castAxis, twitchBase;
    float back = 0, highest = 0, liftBase = 0, peak = 0;
    double swept = 0, pulseEnd = 0, lastLift = 0, lastTwitch = 0;
    bool pulling = false, braced = false;
    float supportDistance = 0;

    // The free hand can brace the butt or the foregrip. Keep some slack once
    // attached, but let the player slide back to wind without a second click.
    void Support(const Sample& s) {
        const Point delta = s.crank - s.rod;
        const float along = delta.Dot(s.forward);
        const float width = braced ? 0.21F : 0.14F;
        const bool rear = along < 0;
        const bool inReach = rear ? along <= (braced ? -0.07F : -0.10F) && along >= (braced ? -0.34F : -0.28F)
                                  : along >= (braced ? 0.14F : 0.18F) && along <= (braced ? 0.48F : 0.38F);
        braced = inReach && crankReady && s.crankValid && s.grip >= (braced ? 0.25F : 0.45F) &&
                 delta.Square() - along * along <= width * width;
        supportDistance = rear ? -0.14F : std::clamp(along, 0.25F, 0.28F);
    }

    void Clear() { *this = {}; }

    Commands Step(const Sample& s, int next, bool hooked, bool ready) {
        const float dt = static_cast<float>(s.time - previous.time);
        if (valid && dt == 0 && next == phase && s.left == previous.left && s.reverse == previous.reverse) {
            if (!s.crankValid || s.grip < 0.45F || (phase == 4 && !hooked)) {
                output.reel = output.fast = false;
                wind = {};
                if (!s.crankValid) crankReady = false;
            }
            if (!s.crankValid || s.grip < 0.25F) braced = false;
            return output;
        }
        if (!valid || dt <= 0 || dt > 0.11F || s.left != previous.left ||
            s.reverse != previous.reverse || (s.rod - previous.rod).Square() > 0.18F * 0.18F) {
            Clear();
            valid = true;
            phase = next;
            liftBase = s.rod.y + 0.17F * s.forward.y;
            twitchBase = s.forward;
            previous = s;
            return {};
        }
        if (phase != next) {
            phase = next;
            pulseEnd = 0;
            wind = {};
            casting = pulling = triggerReady = false;
            liftBase = s.rod.y + 0.17F * s.forward.y;
            twitchBase = s.forward;
            previous = s;
        }
        output = {};
        if (s.trigger <= 0.23F && !casting) triggerReady = true;
        if (!s.crankValid) crankReady = false;
        else if (s.grip < 0.24F) crankReady = true;
        if (!wind.engaged) Support(s);
        if (phase == 0 && ready) {
            if (triggerReady && s.trigger >= 0.55F && !casting) {
                casting = true;
                triggerReady = false;
                castAxis = {s.forward.x, 0, s.forward.z};
                const float span = std::sqrt(castAxis.Square());
                if (span > 0.01F) castAxis = {castAxis.x / span, 0, castAxis.z / span};
                back = castAxis.Dot(s.rod);
                highest = s.forward.y;
                swept = -1;
            }
            if (casting) {
                const float front = castAxis.Dot(s.rod);
                back = std::min(back, front);
                highest = std::max(highest, s.forward.y);
                if ((front - back >= 0.025F && front > castAxis.Dot(previous.rod)) ||
                    (highest - s.forward.y >= 0.08F && previous.forward.y > s.forward.y)) swept = s.time;
                if (s.trigger <= 0.23F) {
                    if (s.time - swept <= 0.55) pulseEnd = s.time + 0.11;
                    casting = false;
                }
            }
            output.cast = s.time < pulseEnd;
        } else {
            casting = false;
            if (phase == 0) pulseEnd = 0;
        }
        if (phase == 3) {
            // A deliberate lateral tip flick with the trigger down is a B tap.
            // Measure sideways travel from the rod's horizontal bearing so turning
            // in the room does not change the gesture. Ignore straight up or down.
            const float side = twitchBase.x * s.forward.z - twitchBase.z * s.forward.x;
            const float span2 = twitchBase.x * twitchBase.x + twitchBase.z * twitchBase.z;
            if (s.trigger < 0.55F || span2 < 0.01F) twitchBase = s.forward;
            else if (triggerReady && side * side >= 0.14F * 0.14F * span2 &&
                     s.time - lastTwitch > 0.25) {
                pulseEnd = s.time + 0.065;
                lastTwitch = s.time;
                twitchBase = s.forward;
            }
            output.twitch = s.time < pulseEnd;
        }
        if (phase == 4) {
            // Begin a fresh lift on the bite. Never arm an A edge just because a
            // bite arrived while the player was winding. The game times the strike.
            const float lift = s.rod.y + 0.17F * s.forward.y;
            // Follow a slow drift up. A sharp lift still crosses the threshold
            // immediately, with no time-window boundary to swallow it.
            if (!pulling) liftBase = std::min(liftBase, lift);
            if (!pulling && lift - liftBase > 0.045F) {
                pulling = true;
                lastLift = s.time;
                peak = lift;
            }
            if (!pulling) liftBase += (lift - liftBase) * dt * 2.5F;
            if (pulling) peak = std::max(peak, lift);
            if (pulling && (lift - liftBase < 0.018F || peak - lift > 0.030F) && s.time - lastLift > 0.065) {
                pulling = false;
                liftBase = lift;
            }
            output.pull = pulling;
        }
        if ((phase == 3 || (phase == 4 && hooked)) && crankReady && !braced && wind.Step(previous, s, dt)) {
            output.reel = wind.engaged;
            output.fast = wind.fast && phase == 3;
        } else wind = {};
        previous = s;
        return output;
    }
};
} // namespace Oot3dA32Window::Fishing
