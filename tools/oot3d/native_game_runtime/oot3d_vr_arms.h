// First person's arms (vr.cfg show_arms), with Link's whole body or without: each bent at the elbow from his shoulder to the hand
// that a controller holds, wherever that is as a picture is drawn. The hand itself is not moved. Matrices are 3x4 (rows,
// the place in column 3) in any one space with no scale of its own; an arm bone's first column runs along it, its second
// points where the elbow does, a hand bone's second runs from the wrist to the fingers.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "oot3d_vr_body.h"

namespace Oot3dVrArms {

// How the picture being drawn has them: not at all, from the whole body's sleeves, or by themselves (his body is not shown,
// and his chest and collars are posed for them alone)
enum class Shown : int { None = 0, WithBody, Alone };
inline std::atomic<Shown> gShown{Shown::None};

struct Arm {
    float Shoulder[3] = {};                         // the joint
    float Up[3] = {}, Ahead[3] = {}, Out[3] = {};   // his chest's directions, Out to this arm's side
    float Hand[12] = {};                            // the hand's bone, a proper turn times its size
    float Upper = 9.275F, Fore = 8.565F;            // the lengths of his arm's bones
};

struct Bones { float Upper[12], Fore[12], Sleeve[12]; };   // Sleeve: the upper arm's, for the sleeve round it

inline float Smooth(float v, float from, float to) {
    const float t = std::clamp((v - from) / (to - from), 0.0F, 1.0F);
    return t * t * (3.0F - 2.0F * t);
}

// Where the elbow points, square to `along` (from the shoulder to the hand): down and out with the hand ahead, back with it
// at the hip, ahead with it over a shoulder. Carried round the shoulder from one reach ahead, so that its one blind spot
// lies behind the back, and turned about the arm to where an elbow lies in the usual reaches.
inline void ElbowPoints(const Arm& arm, const float along[3], float pole[3]) {
    using namespace Oot3dVrBody::Detail;
    const float x = Dot(along, arm.Out), y = Dot(along, arm.Up), z = Dot(along, arm.Ahead);
    constexpr float kOut = 0.3011F, kAhead = 0.9536F;
    const float k = y / std::max(1.0F + kOut * x + kAhead * z, 0.02F);
    const float carried[3] = {k * (kOut + x), k * y - 1.0F, k * (kAhead + z)};
    const float beside[3] = {y * carried[2] - z * carried[1], z * carried[0] - x * carried[2], x * carried[1] - y * carried[0]};
    const float turn = 0.5571F - 0.0129F * x - 0.4101F * y - 0.0555F * z - 0.4909F * x * y + 0.4780F * y * z + 0.0371F * x * z;
    const float c = std::cos(turn), s = std::sin(turn);
    for (int i = 0; i < 3; ++i)
        pole[i] = (c * carried[0] + s * beside[0]) * arm.Out[i] + (c * carried[1] + s * beside[1]) * arm.Up[i] +
                  (c * carried[2] + s * beside[2]) * arm.Ahead[i];
    const float on = Dot(pole, along);
    for (int i = 0; i < 3; ++i) pole[i] -= along[i] * on;
}

inline bool Solve(const Arm& arm, Bones* out) {
    using namespace Oot3dVrBody::Detail;
    float wrist[3], along[3], fingers[3], across[3];
    Place(arm.Hand, wrist);
    for (int i = 0; i < 3; ++i) {
        along[i] = wrist[i] - arm.Shoulder[i];
        fingers[i] = arm.Hand[i * 4 + 1], across[i] = -arm.Hand[i * 4];
    }
    const float size = Normalize(fingers);
    float distance = Normalize(along);
    if (!(size > 1.0e-6F) || !(Normalize(across) > 1.0e-6F)) return false;
    if (!(distance > 0.05F)) {
        distance = 0.05F;
        for (int i = 0; i < 3; ++i) along[i] = -arm.Up[i];
    }
    // The player's arm may be longer than his, or folded shorter than his can be: his bones grow or shrink to it
    const float length = arm.Upper + arm.Fore;
    const float least = 0.36F * length, most = 0.985F * length;
    const float k = distance > most ? distance / most : distance < least ? std::max(distance / least, 0.35F) : 1.0F;
    const float a = arm.Upper * k, b = arm.Fore * k;

    float pole[3];
    ElbowPoints(arm, along, pole);
    if (Normalize(pole) < 1.0e-3F) return false;
    // ... swung round towards where the forearm would run straight into the hand
    {
        float to[3], side[3];
        for (int i = 0; i < 3; ++i) to[i] = -fingers[i];
        const float on = Dot(to, along);
        for (int i = 0; i < 3; ++i) to[i] -= along[i] * on;
        const float bent = Normalize(to);
        if (bent > 1.0e-3F) {
            Cross(pole, to, side);
            const float swing = std::atan2(Dot(side, along), Dot(pole, to));
            float turn[9], turned[3];
            Turn(along, 0.95F * std::sin(swing) * Smooth(bent, 0.0F, 0.6F), turn);
            Apply(turn, pole, turned);
            std::copy_n(turned, 3, pole);
        }
    }

    const float reach = std::min(distance, 0.9999F * (a + b));
    const float at = (a * a - b * b + reach * reach) / (2.0F * reach), off = std::sqrt(std::max(0.0F, a * a - at * at));
    float elbow[3], upper[3], fore[3], upperOut[3], foreOut[3], upperSide[3], foreSide[3];
    for (int i = 0; i < 3; ++i) elbow[i] = arm.Shoulder[i] + along[i] * at + pole[i] * off;
    for (int i = 0; i < 3; ++i) upper[i] = elbow[i] - arm.Shoulder[i], fore[i] = wrist[i] - elbow[i];
    const float upperIs = Normalize(upper), foreIs = Normalize(fore);
    if (!(upperIs > 1.0e-4F) || !(foreIs > 1.0e-4F)) return false;
    const float upperOn = Dot(pole, upper), foreOn = Dot(pole, fore);
    for (int i = 0; i < 3; ++i) upperOut[i] = pole[i] - upper[i] * upperOn, foreOut[i] = pole[i] - fore[i] * foreOn;
    (void)Normalize(upperOut), (void)Normalize(foreOut);
    // The hand's roll: half of it by the forearm, which the upper arm turns with (they would show through each other at the
    // elbow), a quarter by the sleeve; less and less as the hand comes to be upside down, where it could as well have
    // come round the other way, or its side in line with the arm
    float sleeveOut[3], sleeveSide[3];
    std::copy_n(upperOut, 3, sleeveOut);
    {
        float want[3], side[3];
        const float on = Dot(across, fore);
        for (int i = 0; i < 3; ++i) want[i] = across[i] - fore[i] * on;
        const float clear = Normalize(want);
        if (clear > 1.0e-3F) {
            Cross(foreOut, want, side);
            const float whole = std::atan2(Dot(side, fore), Dot(foreOut, want));
            const float roll = whole * (1.0F - Smooth(std::fabs(whole), 1.75F, 3.1F)) * Smooth(clear, 0.0F, 0.6F);
            const auto rolled = [](const float axis[3], float angle, float v[3]) {
                float turn[9], turned[3];
                Turn(axis, angle, turn);
                Apply(turn, v, turned);
                std::copy_n(turned, 3, v);
            };
            rolled(fore, 0.5F * roll, foreOut), rolled(upper, 0.5F * roll, upperOut), rolled(upper, 0.25F * roll, sleeveOut);
        }
    }
    Cross(upper, upperOut, upperSide), Cross(fore, foreOut, foreSide), Cross(upper, sleeveOut, sleeveSide);
    // As thick as the hand is large; the sleeve half as much slimmer as that makes his arm, and so clear of it
    const float thick = size, sleeve = 0.5F + 0.5F * size;
    for (int row = 0; row < 3; ++row) {
        float* u = out->Upper + row * 4;
        float* f = out->Fore + row * 4;
        float* s = out->Sleeve + row * 4;
        u[0] = upper[row] * upperIs / arm.Upper, u[1] = upperOut[row] * thick, u[2] = upperSide[row] * thick, u[3] = arm.Shoulder[row];
        s[0] = u[0], s[1] = sleeveOut[row] * sleeve, s[2] = sleeveSide[row] * sleeve, s[3] = u[3];
        f[0] = fore[row] * foreIs / arm.Fore, f[1] = foreOut[row] * thick, f[2] = foreSide[row] * thick, f[3] = elbow[row];
    }
    return true;
}

// The draws of his body's mesh with his arms in them, by their index counts, and which of their palettes' matrices are
// which bones' (-1: not among them; 0 his left arm's, 1 his right's). Two of the adult's have one count: Boots is the one
// with the texture of his boots. Torso: the matrices (a bit each) that the arms by themselves do without, all in his
// sleeves' draws but the sleeve's own.
struct Part {
    uint32_t Indices;
    bool Boots, Child;
    int8_t Chest, Collar[2], Upper[2], Fore[2], Hand[2];
    uint16_t Torso;
    bool Tunic() const { return Fore[0] < 0 && Fore[1] < 0; }   // His sleeves, not his arms
};
inline constexpr Part kParts[] = {
    {1161U, true, false, -1, {-1, -1}, {-1, 7}, {-1, 8}, {-1, 9}, 0U},
    {1161U, false, false, 0, {5, 1}, {6, 2}, {-1, -1}, {-1, -1}, 0x3FFU},
    {750U, false, false, 0, {1, -1}, {2, -1}, {6, -1}, {7, 9}, 0x02BU},
    {924U, false, true, 3, {0, 5}, {1, 6}, {-1, -1}, {-1, -1}, 0x3FFU},
    {357U, false, true, 3, {1, -1}, {2, -1}, {4, -1}, {5, -1}, 0x00BU},
    {666U, false, true, -1, {-1, -1}, {-1, 2}, {-1, 4}, {-1, 5}, 0U},
};
inline constexpr uint64_t kAdultBoots = 0x1E1F12567BB5EC19ULL;   // the texture of the adult's boots

// The draw of his tunic, both its sleeves in one. For the arms by themselves it is drawn once for each arm, with all but
// that sleeve drawn to a point in its shoulder: the second of them has this bit in its identity.
inline constexpr uint64_t kSecondSleeve = uint64_t{1} << 62U;
inline constexpr bool TunicDraw(uint32_t indices, uint64_t texture) { return indices == 924U || (indices == 1161U && texture != kAdultBoots); }

// Where a picture has him: the palette matrices (his rest pose's model units to the game camera's view) of his chest,
// his collar bones and his hands' bones, the hands as the game frames have them
struct Maps {
    bool Child = false;
    float Chest[12] = {}, Collar[2][12] = {}, Hand[2][12] = {};
};

// The palette matrices of his arms' bones, and of each hand mesh's forearm bone, on which its open wrist ends: a hand's
// mesh in the player's other hand is its mirror image, and so is its forearm. ForeBone: that bone's own matrix, for what
// is worn on the forearm.
struct Palettes {
    float Upper[2][12], Fore[2][12], Hand[2][12], Sleeve[2][12];
    float HandFore[2][12], HandForeBone[2][12];
    float Shoulder[2][3];
};

// His left arm at rest, game units: the shoulder's, the elbow's and the wrist's joints, and the hand's directions to the
// fingers and across it. The right one is its mirror image.
struct Rest { float Shoulder[3], Elbow[3], Wrist[3], Fingers[3], Across[3]; };
inline constexpr Rest kRest[2] = {{{6.1978F, 47.6049F, -1.2636F}, {12.7858F, 41.0767F, -1.2636F}, {18.8037F, 34.9944F, -0.8819F},
                                   {0.6796F, -0.7315F, 0.0550F}, {0.0807F, 0.0F, -0.9967F}},
                                  {{3.9666F, 29.3866F, -0.8087F}, {8.1829F, 25.2086F, -0.8087F}, {12.0344F, 21.3159F, -0.5644F},
                                   {0.7230F, -0.6887F, 0.0550F}, {0.0805F, 0.0049F, -0.9967F}}};
inline constexpr float kModelUnits = 100.0F;   // to a game unit

// A bone at rest: its length's direction, behind him, and across
inline void RestBone(const float from[3], const float to[3], float out[9]) {
    using namespace Oot3dVrBody::Detail;
    float along[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    (void)Normalize(along);
    float back[3] = {along[2] * along[0], along[2] * along[1], along[2] * along[2] - 1.0F}, across[3];
    (void)Normalize(back);
    Cross(along, back, across);
    for (int row = 0; row < 3; ++row) out[row * 3] = along[row], out[row * 3 + 1] = back[row], out[row * 3 + 2] = across[row];
}

// A bone's matrix as a palette has it: from the rest pose
inline void ToPalette(const float bone[12], const float rest[9], const float at[3], float out[12]) {
    for (int row = 0; row < 3; ++row) {
        const float* b = bone + row * 4;
        out[row * 4 + 3] = b[3];
        for (int column = 0; column < 3; ++column) {
            const float v = b[0] * rest[column * 3] + b[1] * rest[column * 3 + 1] + b[2] * rest[column * 3 + 2];
            out[row * 4 + column] = v / kModelUnits;
            out[row * 4 + 3] -= v * at[column];
        }
    }
}

// Both arms for a picture; `motion`: each hand's move since the game frame, in the camera's view (null: none)
inline bool Pose(const Maps& maps, const float* const motion[2], Palettes* out) {
    using namespace Oot3dVrBody::Detail;
    float hands[2][12];
    bool mirrored[2];
    for (int side = 0; side < 2; ++side) {
        const float* h = maps.Hand[side];
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 4; ++j) {
                const float* m = motion[side] != nullptr ? motion[side] + i * 4 : nullptr;
                hands[side][i * 4 + j] = m != nullptr ? m[0] * h[j] + m[1] * h[4 + j] + m[2] * h[8 + j] + (j == 3 ? m[3] : 0.0F) : h[i * 4 + j];
            }
        const float* a = hands[side];
        mirrored[side] = a[0] * (a[5] * a[10] - a[6] * a[9]) - a[1] * (a[4] * a[10] - a[6] * a[8]) + a[2] * (a[4] * a[9] - a[5] * a[8]) < 0.0F;
    }
    if (mirrored[0] != mirrored[1]) return false;
    const bool crossed = mirrored[0];   // Each hand's mesh in the player's other hand
    const Rest& rest = kRest[maps.Child ? 1 : 0];
    const auto apply = [](const float m[12], const float p[3], float scale, float place, float to[3]) {
        for (int row = 0; row < 3; ++row)
            to[row] = scale * (m[row * 4] * p[0] + m[row * 4 + 1] * p[1] + m[row * 4 + 2] * p[2]) + place * m[row * 4 + 3];
    };
    for (int arm = 0; arm < 2; ++arm) {
        const int side = crossed ? 1 - arm : arm;
        const float mirror = arm == 0 ? 1.0F : -1.0F;
        const auto own = [mirror](const float p[3], float to[3]) { to[0] = p[0] * mirror, to[1] = p[1], to[2] = p[2]; };
        float shoulder[3], elbow[3], wrist[3], fingers[3], across[3], length[3];
        own(rest.Shoulder, shoulder), own(rest.Elbow, elbow), own(rest.Wrist, wrist), own(rest.Fingers, fingers), own(rest.Across, across);
        float* hand = out->Hand[arm];
        std::copy_n(hands[side], 12, hand);
        if (crossed)
            for (int row = 0; row < 3; ++row) hand[row * 4] = -hand[row * 4];
        Arm goal;
        apply(maps.Collar[arm], shoulder, kModelUnits, 1.0F, goal.Shoulder);
        for (int row = 0; row < 3; ++row) {
            goal.Out[row] = maps.Chest[row * 4] * mirror, goal.Up[row] = maps.Chest[row * 4 + 1], goal.Ahead[row] = maps.Chest[row * 4 + 2];
        }
        if (!(Normalize(goal.Out) > 1.0e-6F) || !(Normalize(goal.Up) > 1.0e-6F) || !(Normalize(goal.Ahead) > 1.0e-6F)) return false;
        float at[3], to[3], over[3];
        apply(hand, wrist, kModelUnits, 1.0F, at), apply(hand, fingers, kModelUnits, 0.0F, to), apply(hand, across, kModelUnits, 0.0F, over);
        for (int row = 0; row < 3; ++row) goal.Hand[row * 4] = -over[row], goal.Hand[row * 4 + 1] = to[row], goal.Hand[row * 4 + 3] = at[row];
        for (int i = 0; i < 3; ++i) length[i] = elbow[i] - shoulder[i];
        goal.Upper = std::sqrt(Dot(length, length));
        for (int i = 0; i < 3; ++i) length[i] = wrist[i] - elbow[i];
        goal.Fore = std::sqrt(Dot(length, length));
        std::copy_n(goal.Shoulder, 3, out->Shoulder[arm]);
        Bones bones;
        if (!Solve(goal, &bones)) return false;
        float upperRest[9], foreRest[9];
        RestBone(shoulder, elbow, upperRest), RestBone(elbow, wrist, foreRest);
        ToPalette(bones.Upper, upperRest, shoulder, out->Upper[arm]);
        ToPalette(bones.Sleeve, upperRest, shoulder, out->Sleeve[arm]);
        ToPalette(bones.Fore, foreRest, elbow, out->Fore[arm]);
        std::copy_n(out->Fore[arm], 12, out->HandFore[side]);
        std::copy_n(bones.Fore, 12, out->HandForeBone[side]);
        for (int row = 0; row < 3; ++row) {
            if (crossed) out->HandFore[side][row * 4] = -out->HandFore[side][row * 4], out->HandForeBone[side][row * 4 + 2] = -out->HandForeBone[side][row * 4 + 2];
            for (int column = 0; column < 3; ++column) out->HandForeBone[side][row * 4 + column] /= kModelUnits;
        }
    }
    return true;
}

} // namespace Oot3dVrArms
