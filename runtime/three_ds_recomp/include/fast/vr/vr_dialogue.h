#pragma once

// The game's dialogue in first person: its lettering in a bubble of VR's own, standing in the room by whoever
// speaks instead of on the panel ahead. The page is still drawn by the game into the HUD's picture, without its box;
// that part of the picture is shown over the bubble and left out of the panel. Mathematics only, no dependencies.
//
// Space: LOCAL, metres, y up, -z ahead. Yaw is positive to the right, pitch positive upwards (radians).

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Fast::Vr {

// A page as it is in one HUD picture, on the game's top screen (400 x 240, y down): x, y, width, height
struct DialoguePage {
    bool Shown = false;
    float Bubble[4] = {};
    float Image[4] = {};   // The bubble and what reaches over its edge (the mark that waits for A)
    bool OnPanel = false;  // Not in a bubble (Shown false): the game's own box on the panel, all of it inside Image
    bool Fine = false;     // Also laid, larger, into the HUD image's lower strip (free of the wheels): shown from there
    bool Wood = false;     // A sign's: the picture has the game's wooden boards behind the letters, in the bubble's place
};

// How much of what is behind the bubble its background hides, 0 .. 1, at the player's setting (dialogue_opacity): evenly
// spaced to the eye, 0.83 at the default 0.8
inline float DialogueBackground(float setting) { return std::pow(std::clamp(setting, 0.0F, 1.0F), 0.835F); }

// Where the bubble goes by a speaker: as the player chose, or always the one or the other
enum class DialogueSide : uint8_t { Chosen, Above, InFront };

// Who speaks, as the game has it now
struct DialogueSpeaker {
    uint32_t Talk = 0;     // Another number: another conversation
    bool Known = false;    // False: nobody to stand by (a narration, a cutscene)
    float Face[3] = {};    // The middle of its head
    float Crown = 0.30F, Brow = 0.10F, Chin = 0.28F;   // Its hair's or hat's top and its brow over that, its chin under it
    float Size = 1.0F;     // Against a grown person's
    DialogueSide Side = DialogueSide::Chosen;
    bool Counter = false;  // It stands behind a counter: what is in front of it must be before that as well
};

struct DialoguePose {
    float Position[3] = {};
    float Orientation[4] = {0.0F, 0.0F, 0.0F, 1.0F};
    float Yaw = 0.0F, Pitch = 0.0F;
    float Distance = 1.6F;   // To size it by, so that its letters are as easy to read far away as near: steady while the head only sways
};

class DialoguePlacer {
public:
    static constexpr float kDegree = 3.14159265F / 180.0F;
    static constexpr float kGap = 1.5F * kDegree;
    static constexpr float kAboveComfort = 25.0F * kDegree;      // Higher only to keep clear of a face
    static constexpr float kAboveMost = 36.0F * kDegree;         // Higher still: below the face instead
    static constexpr float kAboveLeast = -25.0F * kDegree;
    // It stands as far away as the speaker does: nearer than somebody large and far, it would hang in the air before
    // them. Beyond the last of these the eyes tell no difference
    static constexpr float kAboveNear = 1.25F, kFar = 20.0F;
    static constexpr float kFarFrom = 2.5F, kFarFull = 4.0F;     // The hair of someone this far away is kept clear as well
    static constexpr float kFrontPitch = -10.0F * kDegree, kFrontLeast = -38.0F * kDegree;
    static constexpr float kFrontNear = 0.8F, kFrontAhead = 0.35F, kFrontCounter = 2.2F;
    static constexpr float kFrontChest = 0.5F;   // No further than this under the chin of someone far away or high up
    static constexpr float kNobodyTop = -12.0F * kDegree, kNobodyDistance = 1.6F, kNobodyAway = 38.0F * kDegree;
    // Its own movement, from one place to another, a second at most
    static constexpr float kGlideTurn = 80.0F * kDegree, kGlideWalk = 1.5F;
    // It stands still in the room to be read: people nod, bow and sway while they talk, and it moves only as far as
    // that takes. Out of the way of the face at once; back only once the face has kept clear for a while
    static constexpr float kSway = 0.22F;      // To the side, metres
    static constexpr float kClearFor = 2.5F;   // Seconds
    static constexpr float kStill = 0.03F;
    // Nor does it move with the player's head: turning, nodding and leaning carry the eyes about this far (metres, to
    // the side and up), and it answers only to a step or a crouch beyond that
    static constexpr float kStandSide = 0.20F, kStandUp = 0.13F;
    // A speaker the player is not looking at when the talk begins: the bubble waits with its outer edges this near the
    // middle of the view until it has been seen, then goes to its place
    static constexpr float kViewSide = 38.0F * kDegree, kViewUp = 36.0F * kDegree, kViewDown = 36.0F * kDegree;
    static constexpr float kSeenSide = 28.0F * kDegree;   // With its middle this near, even the widest counts as seen

    // `half`: the bubble's half width and height at one metre. `inFront`, the player's choice: at a comfortable height
    // in front of the speaker, under the face where it would be over it; else above the head.
    DialoguePose Update(const DialogueSpeaker& speaker, const float eye[3], const float head[4], const float half[2],
                        bool inFront, float seconds) {
        if (speaker.Known && speaker.Side != DialogueSide::Chosen) inFront = speaker.Side == DialogueSide::InFront;
        const bool fresh = !mPlaced || speaker.Talk != mTalk || speaker.Known != mKnown || inFront != mInFront;
        mPlaced = true, mTalk = speaker.Talk, mKnown = speaker.Known, mInFront = inFront;
        if (fresh) mSeen = false;
        const float forward[3] = {0.0F, 0.0F, -1.0F};
        float look[3], moved = 0.0F;
        Turn(head, forward, look);
        if (speaker.Known)
            for (int axis = 0; axis < 3; ++axis) moved = std::max(moved, std::fabs(speaker.Face[axis] - mFace[axis]));
        const bool jump = fresh || moved > 0.6F;
        Stand(eye, jump, seconds);
        float yaw, pitch, distance;
        if (!speaker.Known) {
            // Ahead, its upper edge under the faces of those who stand there; it comes along once the view has turned
            // well away from it
            if (std::fabs(look[1]) < 0.94F || fresh) {
                const float facing = std::atan2(look[0], -look[2]);
                if (fresh) mYaw = facing, mComing = false;
                const float off = Wrap(mYaw - facing);
                if (std::fabs(off) > kNobodyAway) mComing = true;
                else if (std::fabs(off) < 3.0F * kDegree) mComing = false;
                if (mComing) mYaw = facing + off * (1.0F - Share(seconds, 0.2F));
            }
            const float tall = std::atan(half[1]);
            yaw = mYaw, pitch = std::max(kNobodyTop - tall, std::max(kFrontLeast, tall - kViewDown)), distance = kNobodyDistance;
        } else {
            const float follow = jump ? 1.0F : Share(seconds, 0.08F);
            for (int axis = 0; axis < 3; ++axis) mFace[axis] += (speaker.Face[axis] - mFace[axis]) * follow;
            if (jump) mStand[0] = mFace[0], mStand[1] = mFace[2];
            const float aside[2] = {mFace[0] - mStand[0], mFace[2] - mStand[1]};
            if (const float off = std::hypot(aside[0], aside[1]), room = kSway * std::clamp(speaker.Size, 0.6F, 2.0F); off > room)
                for (int axis = 0; axis < 2; ++axis) mStand[axis] += aside[axis] * ((off - room) / off) * Share(seconds, 0.2F);
            const float to[3] = {mFace[0] - mEye[0], mFace[1] - mEye[1], mFace[2] - mEye[2]};
            const float level = std::max(0.05F, std::hypot(to[0], to[2]));
            const float tall = std::atan(half[1]);
            const auto up = [&](float metres) { return std::atan2(to[1] + metres, level); };
            float wanted = 0.0F, away = 0.0F;
            // Above the head: over the hair, or lower to stay comfortable, but never over the face
            const float clear = up(speaker.Brow) + kGap + tall;
            const bool below = mBelow, over = mOver;
            const float most = std::min(kAboveMost, kViewUp - tall);   // As high as the view leaves it
            if (jump) mBelow = clear > most;
            else if (clear > most + 1.5F * kDegree) mBelow = true;
            else if (clear < most - 6.0F * kDegree) mBelow = false;   // Seldom: to change sides is to cross the face
            float higher = 1.0F;   // Which way is out of the face's way: up, or down
            if (!inFront && !mBelow) {
                const float comfort = kAboveComfort + (kAboveMost - kAboveComfort) * std::clamp((level - kFarFrom) / (kFarFull - kFarFrom), 0.0F, 1.0F);
                wanted = std::max(std::min(up(speaker.Crown) + kGap + tall, std::max(comfort, clear)), kAboveLeast);
                away = std::clamp(std::hypot(level, to[1]) - 0.15F, kAboveNear, kFar);
            } else {
                const float large = std::max(1.0F, speaker.Size);
                wanted = std::clamp(up(-speaker.Chin - kFrontChest * large), kFrontPitch, kAboveComfort);
                const float least = std::max(kFrontLeast, tall - kViewDown);   // As low as a level view shows whole
                const float chin = up(-speaker.Chin) - kGap, brow = up(speaker.Brow) + kGap;
                // Under the chin; over the head of someone small and close, whose chin is too low for that
                const float under = chin - tall, above = brow + tall;
                mUnderFor = under < least ? 0.0F : mUnderFor + std::clamp(seconds, 0.0F, 0.25F);
                mOver = above < kAboveComfort && (under < least || (!jump && mOver && mUnderFor < kClearFor));
                if (mOver) wanted = std::max(wanted, above);
                else wanted = std::max(std::min(wanted, under), least), higher = -1.0F;
                away = std::clamp((level - std::min(kFrontAhead * large, std::max(kFrontAhead, 0.25F * level))) / std::max(0.5F, std::cos(wanted)), kFrontNear, speaker.Counter ? kFrontCounter : kFar);
            }
            wanted = mHeight.Keep(wanted, higher, jump || below != mBelow || over != mOver, seconds);
            away = mNear.Keep(away, -1.0F, jump, seconds);
            const float settle = jump ? 1.0F : Share(seconds, 0.12F);
            const float turn = jump ? 10.0F : kGlideTurn * std::clamp(seconds, 0.0F, 0.1F);
            const float walk = jump ? 100.0F : kGlideWalk * Reach(mDistance) * std::clamp(seconds, 0.0F, 0.1F);
            mPitch += std::clamp((wanted - mPitch) * settle, -turn, turn);
            mDistance += std::clamp((away - mDistance) * settle, -walk, walk);
            yaw = std::atan2(mStand[0] - mEye[0], mEye[2] - mStand[1]), pitch = mPitch, distance = mDistance;
        }
        // Where it stands in the room
        const float direction[3] = {std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw)};
        float step[3], gap = 0.0F;
        for (int axis = 0; axis < 3; ++axis) {
            step[axis] = mEye[axis] + direction[axis] * distance - mAt[axis];
            gap += step[axis] * step[axis];
        }
        gap = std::sqrt(gap);
        gap /= Reach(distance);
        const float share = fresh || gap > 0.8F ? 1.0F : gap > kStill ? (gap - kStill) / gap * Share(seconds, 0.08F) : 0.0F;
        for (int axis = 0; axis < 3; ++axis) mAt[axis] += step[axis] * share;
        if (fresh) mWait[0] = mWait[1] = mWait[2] = 0.0F;
        if (!mSeen) mSeen = !Wait(eye, head, half, fresh);
        if (mSeen)
            for (float& part : mWait) part *= 1.0F - Share(seconds, 0.15F);
        DialoguePose out;
        out.Distance = distance;
        float shown[3], reach = 0.0F;
        for (int axis = 0; axis < 3; ++axis) {
            out.Position[axis] = mAt[axis] + mWait[axis];
            shown[axis] = out.Position[axis] - mEye[axis];
            reach += shown[axis] * shown[axis];
        }
        reach = std::max(0.05F, std::sqrt(reach));
        out.Yaw = std::atan2(shown[0], -shown[2]);
        out.Pitch = std::asin(std::clamp(shown[1] / reach, -1.0F, 1.0F));
        // Upright, facing where the player stands
        const float sy = std::sin(-out.Yaw * 0.5F), cy = std::cos(-out.Yaw * 0.5F);
        const float sp = std::sin(out.Pitch * 0.5F), cp = std::cos(out.Pitch * 0.5F);
        out.Orientation[0] = cy * sp, out.Orientation[1] = sy * cp;
        out.Orientation[2] = -sy * sp, out.Orientation[3] = cy * cp;
        return out;
    }

    void Reset() { mPlaced = false; }

private:
    // Where the eyes are taken to be: they are followed only as far as the player really moves
    void Stand(const float eye[3], bool jump, float seconds) {
        const float moved[3] = {eye[0] - mEye[0], eye[1] - mEye[1], eye[2] - mEye[2]};
        const float room = std::hypot(moved[0] / kStandSide, moved[1] / kStandUp, moved[2] / kStandSide);
        const float share = jump || room > 6.0F ? 1.0F : room > 1.0F ? (room - 1.0F) / room * Share(seconds, 0.25F) : 0.0F;
        for (int axis = 0; axis < 3; ++axis) mEye[axis] += moved[axis] * share;
    }
    // Whether the bubble is still to be seen: its place is out of the view, and it waits at the edge (mWait)
    bool Wait(const float eye[3], const float head[4], const float half[2], bool fresh) {
        float direction[3], reach = 0.0F, seen[3];
        for (int axis = 0; axis < 3; ++axis) direction[axis] = mAt[axis] - eye[axis], reach += direction[axis] * direction[axis];
        reach = std::max(0.3F, std::sqrt(reach));
        const float back[4] = {-head[0], -head[1], -head[2], head[3]};
        Turn(back, direction, seen);
        float side = std::atan2(seen[0], -seen[2]);
        const float height = std::asin(std::clamp(seen[1] / reach, -1.0F, 1.0F));
        const float across = std::atan(half[0]), tall = std::atan(half[1]);
        if (std::fabs(side) < std::max(kViewSide - 0.5F * across, kSeenSide) && height > -kViewDown && height < kViewUp) return false;
        // Right behind the player it stays on the side it was on
        if (!fresh && std::fabs(side) > 150.0F * kDegree && side * mSide < 0.0F) side = -side;
        mSide = side;
        const float wide = std::max(4.0F * kDegree, kViewSide - across);
        const float inSide = std::clamp(side, -wide, wide);
        const float inHeight = std::clamp(height, -std::max(4.0F * kDegree, kViewDown - tall), std::max(4.0F * kDegree, kViewUp - tall));
        const float kept[3] = {std::cos(inHeight) * std::sin(inSide), std::sin(inHeight), -std::cos(inHeight) * std::cos(inSide)};
        float shown[3];
        Turn(head, kept, shown);
        for (int axis = 0; axis < 3; ++axis) mWait[axis] = eye[axis] + shown[axis] * reach - mAt[axis];
        return true;
    }
    // The value furthest out of the way (`out`: 1 the largest, -1 the smallest) of the last while
    struct Kept {
        float Value = 0.0F, Furthest = 0.0F, Seconds = 0.0F;
        float Keep(float value, float out, bool fresh, float seconds) {
            if (fresh || (value - Value) * out > 0.0F) {
                Value = Furthest = value, Seconds = 0.0F;
            } else {
                Furthest = out > 0.0F ? std::max(Furthest, value) : std::min(Furthest, value);
                Seconds += std::clamp(seconds, 0.0F, 0.25F);
                if (Seconds > kClearFor) Value = Furthest, Furthest = value, Seconds = 0.0F;
            }
            return Value;
        }
    };
    // A movement far away is as small to the eye as one so many times shorter near by
    static float Reach(float distance) { return std::max(1.0F, distance / 2.5F); }
    static float Share(float seconds, float settle) {
        return 1.0F - std::exp(-std::clamp(seconds, 0.0F, 0.25F) / settle);
    }
    static float Wrap(float angle) { return std::remainder(angle, 360.0F * kDegree); }
    static void Turn(const float q[4], const float v[3], float out[3]) {
        const float t[3] = {2.0F * (q[1] * v[2] - q[2] * v[1]), 2.0F * (q[2] * v[0] - q[0] * v[2]),
                            2.0F * (q[0] * v[1] - q[1] * v[0])};
        out[0] = v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]);
        out[1] = v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]);
        out[2] = v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]);
    }

    bool mPlaced = false, mKnown = false, mInFront = false, mBelow = false, mOver = false, mSeen = false, mComing = false;
    Kept mHeight, mNear;
    uint32_t mTalk = 0;
    float mUnderFor = 0.0F;
    float mEye[3] = {}, mStand[2] = {}, mAt[3] = {}, mWait[3] = {};
    float mFace[3] = {}, mYaw = 0.0F, mPitch = 0.0F, mDistance = 1.6F, mSide = 0.0F;
};

} // namespace Fast::Vr
