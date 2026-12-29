#pragma once
#include "motion.h"
#include "projection.h"
#include <cmath>
namespace mmvr {
// Small first-person reach aid for short swords; keep visible mesh, stick
// flame and native magic disk unchanged. Input/output are native world units.
inline float SwordCollisionLength(float bladeLength, float trackingScale, float hitboxPercent,
                                  bool magicExtended) {
    if (!std::isfinite(bladeLength) || bladeLength <= 0 || !std::isfinite(trackingScale) || trackingScale <= 0)
        return 0;
    const float assistance = magicExtended ? 0.f : std::min(bladeLength*.2f, 4.f*trackingScale);
    const float multiplier = std::isfinite(hitboxPercent) ? std::clamp(hitboxPercent,100.f,200.f)/100.f : 1.f;
    return (bladeLength+assistance)*multiplier;
}
class DoubleTap {
    double last = -100;

  public:
    void Reset() {
        last = -100;
    }
    bool Press(bool pressed, double now) {
        if (!pressed)
            return false;
        bool twice = now >= last && now - last <= .35;
        last = twice ? -100 : now;
        return twice;
    }
};
struct SwingTuning {
    float speed = .9f, distance = .12f, resetSpeed = .25f;
    double cooldown = .25;
    bool singleStroke = false;
};
// Input is tracking-space metres. Camera motion cannot create a swing.
class SwingGate {
    MotionHistory history;
    MotionPoint last{}, strokeStart{};
    uint64_t epoch = 0;
    bool have = false;
    double lastSwing = -100, movingSince = -1;
    unsigned movingSamples = 0;
    bool spent = false;
    MotionPoint strokeDirection{};

  public:
    void Reset() {
        history.Reset();
        have = false;
        movingSince = -1;
        movingSamples = 0;
        speed = 0;
        spent = false;
    }
    // A loaded world keeps its cooldown, but old controller samples must not
    // bridge across a restart and create a synthetic swing.
    void Rebase(double previousClock, double now, uint64_t generation) {
        Reset();epoch=generation;
        lastSwing=std::isfinite(previousClock)&&std::isfinite(now)?now+(lastSwing-previousClock):-100;
    }
    float speed = 0;
    unsigned serial = 0;
    bool Update(MotionPoint point, uint64_t generation, bool valid, const SwingTuning& tuning) {
        if (!valid || !std::isfinite(point.time) || !std::isfinite(point.x) || !std::isfinite(point.y) ||
            !std::isfinite(point.z)) {
            Reset();
            return false;
        }
        if (have && epoch == generation && point.time == last.time)
            return false;
        // A new tracking clock cannot inherit a cooldown from a later timestamp.
        if (point.time < lastSwing)
            lastSwing = -100;
        float delta = have ? std::sqrt(SQ_DISTANCE(point, last)) : 0;
        if (epoch != generation || (have && (point.time <= last.time || point.time - last.time > .15 || delta > .5f))) {
            Reset();
            delta = 0;
        }
        epoch = generation;
        if (!have)
            strokeStart = point;
        const float stepSpeed = have && point.time > last.time ? delta / float(point.time - last.time) : 0.f;
        history.Push(point, generation);
        auto v = history.Velocity();
        speed = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        // A stroke needs real displacement and several moving samples, never an
        // animation or a compulsory rest. Continuous/reversing swings rearm on cooldown.
        if (speed < std::min(tuning.resetSpeed, tuning.speed * .5f)) {
            strokeStart = point;
            movingSince = -1;
            movingSamples = 0;
            spent = false;
        } else if (stepSpeed >= tuning.speed * .5f) {
            if (movingSince < 0)
                movingSince = point.time;
            ++movingSamples;
        }
        float travel = std::sqrt(SQ_DISTANCE(point, strokeStart));
        last = point;
        have = true;
        if (spent && tuning.singleStroke) {
            float dot = (point.x - strokeStart.x) * strokeDirection.x + (point.y - strokeStart.y) * strokeDirection.y +
                        (point.z - strokeStart.z) * strokeDirection.z;
            if (dot < 0 && travel >= .08f)
                spent = false;
        }
        if ((!tuning.singleStroke || !spent) && movingSamples >= 3 && movingSince >= 0 &&
            point.time - movingSince >= .025 && stepSpeed >= tuning.speed * .5f && speed >= tuning.speed &&
            travel >= tuning.distance && point.time - lastSwing >= tuning.cooldown) {
            strokeDirection = { 0, point.x - strokeStart.x, point.y - strokeStart.y, point.z - strokeStart.z };
            spent = true;
            strokeStart = point;
            movingSince = -1;
            movingSamples = 0;
            lastSwing = point.time;
            ++serial;
            return true;
        }
        return false;
    }

  private:
    static float SQ_DISTANCE(const MotionPoint& a, const MotionPoint& b) {
        return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z);
    }
};
// OoT3D measures grip movement for swings. Majora's Mask VR uses the blade tip.
// SwingGate above watches the blade's tip, where a 20 degree turn of the wrist is 28 cm of travel: a waggle
// counted as a swing. Here the grip must itself move: a swing is legal by time above a speed and good by the
// distance travelled (Until You Fall's rule). The tip may add to both - a share of what it does beyond the
// hand - but can never open a window alone: the hand must make `handFloor` of the speed and of the distance.
// One swing a stroke: the stroke is over when the hand slows under `endSpeed` or turns back against it; the
// caller's hit window ends there too, and no new swing begins while that window is still open.
// Input is tracking-space metres. Camera motion cannot create a swing. With the head's place given (`body`), a hand
// carried along by the player - a step, a lean, a duck - is no swing either: to begin one, the hand must also make the
// speed and the distance relative to the head. The lesser of the two counts, so that a look round (the head moves, the
// hand rests) begins none.
struct HandSwingTuning {
    float speed = 1.3f;       // m/s the swing must reach (the hand's, plus the tip's share)
    double time = .04;        // ... and hold for this long
    float distance = .20f;    // metres travelled in the stroke (the hand's, plus the tip's share)
    float endSpeed = .3f;     // the hand slower than this: the stroke is over
    float handFloor = .6f;    // the share of `speed` and of `distance` the hand must make by itself
    float tipShare = .25f;    // how much of the tip's speed and travel beyond the hand's is added
    double cooldown = .25;    // seconds from one swing's start to the next
};
class HandSwingGate {
    MotionHistory handHistory, tipHistory, bodyHistory;
    MotionPoint last{}, strokeHand{}, strokeTip{}, strokeBody{};
    uint64_t epoch = 0;
    bool have = false, spent = false, haveBody = false;
    double lastSwing = -100, movingSince = -1;
    float direction[3] = {};

    static float Distance(const MotionPoint& a, const MotionPoint& b) {
        return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
    }

  public:
    float handSpeed = 0, tipSpeed = 0;   // m/s, now
    float speed = 0;                     // the swing's: the hand's plus the tip's share
    float handTravel = 0, travel = 0;    // metres in this stroke: the hand's own, and with the tip's share
    float ownSpeed = 0, ownTravel = 0;   // the hand's, or what is left of it relative to the head if that is less
    bool over = true;                    // the stroke is over now (the hand slow, or turned back)
    bool ended = true;                   // ... the last swing's stroke has been over since it began: its window ends
    unsigned serial = 0;
    double swingBegan = -100;            // when the last swing's stroke began (the hand left its rest, or turned)
    void Reset() {
        handHistory.Reset();
        tipHistory.Reset();
        bodyHistory.Reset();
        have = spent = haveBody = false;
        movingSince = -1;
        handSpeed = tipSpeed = speed = handTravel = travel = ownSpeed = ownTravel = 0;
        ended = true;
        over = true;
    }
    void Rebase(double previousClock, double now, uint64_t generation) {
        Reset();
        epoch = generation;
        lastSwing = std::isfinite(previousClock) && std::isfinite(now) ? now + (lastSwing - previousClock) : -100;
    }
    // True once as a swing begins. windowOpen: the caller's hit window of the last swing is still open. body: the
    // head's place at the hand's time, none when it is not known.
    bool Update(MotionPoint hand, MotionPoint tip, uint64_t generation, bool valid, bool windowOpen,
                const HandSwingTuning& tuning, const MotionPoint* body = nullptr) {
        if (!valid || !std::isfinite(hand.time) || !std::isfinite(hand.x) || !std::isfinite(hand.y) ||
            !std::isfinite(hand.z) || !std::isfinite(tip.x) || !std::isfinite(tip.y) || !std::isfinite(tip.z)) {
            Reset();
            return false;
        }
        tip.time = hand.time;
        if (have && epoch == generation && hand.time == last.time)
            return false;
        if (hand.time < lastSwing)
            lastSwing = -100;
        if (epoch != generation ||
            (have && (hand.time <= last.time || hand.time - last.time > .15 || Distance(hand, last) > .5f)))
            Reset();
        epoch = generation;
        if (!have)
            strokeHand = hand, strokeTip = tip;
        // The head: not known, it counts as resting. Found or found again in mid-stroke, it is measured from there.
        MotionPoint head{};
        if (body != nullptr && std::isfinite(body->x) && std::isfinite(body->y) && std::isfinite(body->z)) {
            head = *body;
            head.time = hand.time;
            if (!haveBody)
                bodyHistory.Reset(), strokeBody = head;
            haveBody = true;
            bodyHistory.Push(head, generation);
        } else {
            haveBody = false;
        }
        handHistory.Push(hand, generation);
        tipHistory.Push(tip, generation);
        const auto vh = handHistory.Velocity(), vt = tipHistory.Velocity();
        handSpeed = std::sqrt(vh[0] * vh[0] + vh[1] * vh[1] + vh[2] * vh[2]);
        tipSpeed = std::sqrt(vt[0] * vt[0] + vt[1] * vt[1] + vt[2] * vt[2]);
        ownSpeed = handSpeed;
        if (haveBody) {
            const auto vb = bodyHistory.Velocity();
            const float x = vh[0] - vb[0], y = vh[1] - vb[1], z = vh[2] - vb[2];
            ownSpeed = std::min(handSpeed, std::sqrt(x * x + y * y + z * z));
        }
        speed = ownSpeed + tuning.tipShare * std::max(0.f, tipSpeed - handSpeed);
        last = hand;
        have = true;
        // The stroke: over when the hand is slow, or (a swing made) goes back against it
        const bool slow = handSpeed < tuning.endSpeed;
        const bool back = spent && vh[0] * direction[0] + vh[1] * direction[1] + vh[2] * direction[2] < 0;
        over = slow || back;
        if (over) {
            ended = true;
            strokeHand = hand, strokeTip = tip, strokeBody = head;
            movingSince = -1;
            spent = false;
        } else if (ownSpeed >= tuning.handFloor * tuning.speed && speed >= tuning.speed) {
            if (movingSince < 0)
                movingSince = hand.time;
        } else {
            movingSince = -1;
        }
        handTravel = Distance(hand, strokeHand);
        ownTravel = handTravel;
        if (haveBody) {
            const float x = hand.x - strokeHand.x - (head.x - strokeBody.x), y = hand.y - strokeHand.y - (head.y - strokeBody.y),
                        z = hand.z - strokeHand.z - (head.z - strokeBody.z);
            ownTravel = std::min(handTravel, std::sqrt(x * x + y * y + z * z));
        }
        travel = ownTravel + tuning.tipShare * std::max(0.f, Distance(tip, strokeTip) - handTravel);
        if (!spent && !windowOpen && movingSince >= 0 && hand.time - movingSince >= tuning.time &&
            ownTravel >= tuning.handFloor * tuning.distance && travel >= tuning.distance &&
            hand.time - lastSwing >= tuning.cooldown) {
            const float length = std::max(handTravel, 1e-6f);
            direction[0] = (hand.x - strokeHand.x) / length;
            direction[1] = (hand.y - strokeHand.y) / length;
            direction[2] = (hand.z - strokeHand.z) / length;
            spent = true;
            swingBegan = strokeHand.time;
            ended = false;
            strokeHand = hand, strokeTip = tip, strokeBody = head;
            movingSince = -1;
            lastSwing = hand.time;
            ++serial;
            return true;
        }
        return false;
    }
};
class ContactPose {
    Matrix safe{};
    bool have = false;

  public:
    void Reset() {
        have = false;
    }
    Matrix Resolve(const Matrix& desired, bool blocked, float maximumOffset) {
        if (!blocked) {
            safe = desired;
            have = true;
            return desired;
        }
        if (!have)
            return {};
        float x = desired.m[3][0] - safe.m[3][0], y = desired.m[3][1] - safe.m[3][1],
              z = desired.m[3][2] - safe.m[3][2];
        if (!std::isfinite(maximumOffset) || x * x + y * y + z * z > maximumOffset * maximumOffset)
            return {};
        return safe;
    }
};
class ContactWindow {
    double from = 0, until = -1;
    bool consumed = true;

  public:
    void Cancel() {
        consumed = true;
        until = -1;
    }
    void Arm(double now, double duration) {
        from = now;
        until = now + std::clamp(duration, .05, .6);
        consumed = false;
    }
    bool Active(double now) const {
        return !consumed && std::isfinite(now) && now <= until && now >= from;
    }
    void Contact() {
        consumed = true;
    }
    void Rebase(double previousClock,double now) {
        if(!std::isfinite(now)||!Active(previousClock)){Cancel();return;}
        from=now+(from-previousClock);until=now+(until-previousClock);
    }
};
template <class T, class Count> void RemoveQueued(T** queue, Count& count, T* first, T* second = nullptr) {
    Count write = 0;
    auto old = count;
    for (Count i = 0; i < old; ++i)
        if (queue[i] != first && queue[i] != second)
            queue[write++] = queue[i];
    count = write;
    while (write < old)
        queue[write++] = nullptr;
}
struct CombatDiagnostics {
    bool active = false, blocked = false;
    float speed = 0, reach = 0;
    unsigned swings = 0;
};
CombatDiagnostics& GetCombatDiagnostics() noexcept;
} // namespace mmvr
