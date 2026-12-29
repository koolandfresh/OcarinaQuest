// First person's whole body (vr.cfg show_body): Link's own animated bones, posed under the player's head.
// The spine runs from his hips to the player's neck, so he leans as they do and sinks as they duck. His boots stay where
// the game's animation (and room-scale's steps) put them, and each leg bends between hip and ankle. His head and his arms
// are drawn to points at the neck and the shoulders: the eyes are where his head would be, and the hands are the
// player's, placed by their controllers. Bones are 3x4 world matrices (rows, the place in column 3), their columns as long
// as his model's scale (0.01). A bone's first column runs along it, the chest's second faces ahead.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>

namespace Oot3dVrBody {

enum Bone : int {
    kRoot = 0, kWaist = 1, kPelvis = 2, kThighA = 3, kShinA = 4, kFootA = 5, kThighB = 6, kShinB = 7, kFootB = 8,
    kBelly = 9, kChest = 10, kNeck = 11, kHat = 12, kCollarL = 13, kArmL = 14, kForearmL = 15, kHandL = 16,
    kCollarR = 17, kArmR = 18, kForearmR = 19, kHandR = 20, kBoneCount = 21
};

struct Goal {
    float Neck[3] = {};       // where the player's neck puts his, world
    float Ahead[3] = {};      // his heading, level
    float Steps[2][3] = {};   // room-scale's move of each boot
    float Ground = 0.0F;      // the height of the ground under him
    bool Child = false;
    float Upright = 0.75F;    // how much of the animation's turn of his chest from his heading is taken out (all but 20 degrees)
    float HipsBack = 0.0F;    // his hips this far behind where the animation has them, game units: clear of the view of his boots
    // His neck and his sleeves are closed by drawing what is beyond them to a point this far out, game units: further in,
    // it would turn the skin round it inside out. The sleeves' is lower than the shoulder, as an arm hangs.
    float NeckOut = 1.0F, SleeveOut = 1.5F, SleeveDown = 4.0F;
};

// His left collar bone at rest, on his chest: its place, its length's direction and its second column, each along the
// chest, ahead and to his left, and how long it is. The right one is its mirror image.
struct Collar { float At[3], Along[3], Second[3], Length; };
inline constexpr Collar kCollars[2] = {{{4.848F, 0.397F, 1.965F}, {0.0944F, -0.2785F, 0.9558F}, {0.9471F, 0.3209F, 0.0F}, 4.429F},
                                       {{2.515F, 0.303F, 1.257F}, {0.1049F, -0.2747F, 0.9558F}, {0.9879F, 0.1394F, -0.0683F}, 2.835F}};

inline std::atomic<bool> gShown{false};   // Posed for the picture being drawn: the renderer's PlayerTunicDraw

// Why there is no pose
enum class Miss : int { None = 0, Lying, Far, Low };

namespace Detail {
inline float Dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline void Cross(const float a[3], const float b[3], float out[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1], out[1] = a[2] * b[0] - a[0] * b[2], out[2] = a[0] * b[1] - a[1] * b[0];
}
inline float Normalize(float v[3]) {
    const float length = std::sqrt(Dot(v, v));
    if (length > 1.0e-6F)
        for (int i = 0; i < 3; ++i) v[i] /= length;
    return length;
}
inline void Place(const float m[12], float out[3]) { out[0] = m[3], out[1] = m[7], out[2] = m[11]; }
// The turn by `angle` about a unit axis
inline void Turn(const float axis[3], float angle, float r[9]) {
    const float c = std::cos(angle), s = std::sin(angle), t = 1.0F - c, x = axis[0], y = axis[1], z = axis[2];
    r[0] = t * x * x + c, r[1] = t * x * y - s * z, r[2] = t * x * z + s * y;
    r[3] = t * x * y + s * z, r[4] = t * y * y + c, r[5] = t * y * z - s * x;
    r[6] = t * x * z - s * y, r[7] = t * y * z + s * x, r[8] = t * z * z + c;
}
// The least turn that takes one unit direction to another
inline void TurnTo(const float from[3], const float to[3], float r[9]) {
    float axis[3];
    Cross(from, to, axis);
    const float s = Normalize(axis), c = Dot(from, to);
    if (s < 1.0e-5F) axis[0] = 1.0F, axis[1] = axis[2] = 0.0F;   // Alike (opposite never comes up: a spine, a leg)
    Turn(axis, s < 1.0e-5F ? 0.0F : std::atan2(s, c), r);
}
inline void Apply(const float r[9], const float v[3], float out[3]) {
    const float x = v[0], y = v[1], z = v[2];
    for (int i = 0; i < 3; ++i) out[i] = r[i * 3] * x + r[i * 3 + 1] * y + r[i * 3 + 2] * z;
}
// A bone turned about `pivot`, which goes to `to`
inline void Carry(float m[12], const float r[9], const float pivot[3], const float to[3]) {
    for (int column = 0; column < 4; ++column) {
        float v[3] = {m[column], m[4 + column], m[8 + column]}, out[3];
        if (column == 3)
            for (int i = 0; i < 3; ++i) v[i] -= pivot[i];
        Apply(r, v, out);
        for (int i = 0; i < 3; ++i) m[i * 4 + column] = out[i] + (column == 3 ? to[i] : 0.0F);
    }
}
// A true point: anything larger would draw a hair from the shoulder to the wrist, a point of its own
inline void Collapse(float m[12], const float at[3]) {
    for (int i = 0; i < 12; ++i) m[i] = i % 4 == 3 ? at[i / 4] : 0.0F;
}
} // namespace Detail

inline float ModelScale(const float bones[][12]) {
    const float* chest = bones[kChest];
    return std::max(std::sqrt(chest[0] * chest[0] + chest[4] * chest[4] + chest[8] * chest[8]), 1.0e-6F);
}

// The collars at rest on his chest as it is: the arms' animation twists them, which this close shows the lining of his
// tunic through its lapels and sleeves. The upper arms are drawn to points at the shoulders.
inline void PoseCollars(float bones[][12], const Goal& goal) {
    using namespace Detail;
    const Collar& rest = kCollars[goal.Child ? 1 : 0];
    const float unit = 1.0F / ModelScale(bones);   // a game unit along a bone
    for (int arm = 0; arm < 2; ++arm) {
        const float mirror[3] = {1.0F, 1.0F, arm == 0 ? 1.0F : -1.0F};
        float at[3], columns[3][3], collar[12], shoulder[3];
        for (int i = 0; i < 3; ++i) at[i] = rest.At[i] * mirror[i], columns[0][i] = rest.Along[i] * mirror[i], columns[1][i] = rest.Second[i] * mirror[i];
        Cross(columns[0], columns[1], columns[2]);
        const float* chest = bones[kChest];
        for (int row = 0; row < 3; ++row) {
            const float* axes = chest + row * 4;
            for (int column = 0; column < 3; ++column) collar[row * 4 + column] = Dot(axes, columns[column]);
            collar[row * 4 + 3] = axes[3] + Dot(axes, at) * unit;
            shoulder[row] = collar[row * 4 + 3] + (collar[row * 4] * (rest.Length + goal.SleeveOut) - axes[0] * goal.SleeveDown) * unit;
        }
        std::copy_n(collar, 12, bones[arm == 0 ? kCollarL : kCollarR]);
        Collapse(bones[arm == 0 ? kArmL : kArmR], shoulder);
    }
}

// His chest under the player's neck and his collars on it, and nothing else of him: what his arms hang from without his
// body, whatever he does. As upright as the whole body has it with the player standing.
inline void PoseShoulders(float bones[][12], const Goal& goal) {
    using namespace Detail;
    const float ahead = goal.Child ? 0.073F : 0.122F, height = goal.Child ? 6.63F : 9.80F;   // the lean's sine, the neck over the chest's joint
    const float up = std::sqrt(1.0F - ahead * ahead);
    const float along[3] = {goal.Ahead[0] * ahead, up, goal.Ahead[2] * ahead}, face[3] = {goal.Ahead[0] * up, -ahead, goal.Ahead[2] * up};
    const float scale = ModelScale(bones);
    float side[3];
    Cross(along, face, side);
    for (int row = 0; row < 3; ++row) {
        float* axes = bones[kChest] + row * 4;
        axes[0] = along[row] * scale, axes[1] = face[row] * scale, axes[2] = side[row] * scale, axes[3] = goal.Neck[row] - along[row] * height;
    }
    PoseCollars(bones, goal);
}

// Poses bones[0 .. kBoneCount) for the goal. The forearms and the hands are left alone. A miss, with the bones as they
// were, when the pose is no standing one: he lies or tumbles (thrown down, a roll, crawling), the player's neck is too
// far from over his feet, or so low that the body would be in the view.
inline Miss Pose(float bones[][12], const Goal& goal) {
    using namespace Detail;
    float hips[3], neck[3], spine[3];
    Place(bones[kWaist], hips);
    Place(bones[kNeck], neck);
    for (int i = 0; i < 3; ++i) spine[i] = neck[i] - hips[i];
    const float length = Normalize(spine);
    if (!(length > 1.0F) || spine[1] < 0.35F) return Miss::Lying;
    // His hips keep their place over the ground, as far under the player's neck as his spine is long
    float lean[3] = {goal.Neck[0] - hips[0] + goal.Ahead[0] * goal.HipsBack, 0.0F,
                     goal.Neck[2] - hips[2] + goal.Ahead[2] * goal.HipsBack};
    const float across = Dot(lean, lean);
    if (!(across < 0.85F * length * length)) return Miss::Far;
    lean[1] = std::sqrt(length * length - across);
    (void)Normalize(lean);

    // The legs as animated, the boots where they are to stand
    static constexpr int kLegs[2][3] = {{kThighA, kShinA, kFootA}, {kThighB, kShinB, kFootB}};
    float hip[2][3], knee[2][3], ankle[2][3], stand[2][3], upper[2], lower[2];
    for (int leg = 0; leg < 2; ++leg) {
        Place(bones[kLegs[leg][0]], hip[leg]);
        Place(bones[kLegs[leg][1]], knee[leg]);
        Place(bones[kLegs[leg][2]], ankle[leg]);
        float a[3], b[3];
        for (int i = 0; i < 3; ++i) {
            a[i] = knee[leg][i] - hip[leg][i], b[i] = ankle[leg][i] - knee[leg][i];
            stand[leg][i] = ankle[leg][i] + goal.Steps[leg][i];
        }
        upper[leg] = std::sqrt(Dot(a, a)), lower[leg] = std::sqrt(Dot(b, b));
        if (!(upper[leg] > 0.5F) || !(lower[leg] > 0.5F)) return Miss::Lying;
    }

    // The spine turned to the player's neck, and his chest's turn from his heading (a fighter's stance) mostly taken out
    float turn[9];
    TurnTo(spine, lean, turn);
    const float face[3] = {bones[kChest][1], bones[kChest][5], bones[kChest][9]};
    float ahead[3];
    Apply(turn, face, ahead);
    const float along = Dot(ahead, lean), wantAlong = Dot(goal.Ahead, lean);
    float is[3], want[3], side[3];
    for (int i = 0; i < 3; ++i) is[i] = ahead[i] - lean[i] * along, want[i] = goal.Ahead[i] - lean[i] * wantAlong;
    if (Normalize(is) > 1.0e-3F && Normalize(want) > 0.3F) {
        Cross(is, want, side);
        const float off = std::atan2(Dot(side, lean), Dot(is, want));
        const float angle = off - std::clamp(off * (1.0F - goal.Upright), -0.35F, 0.35F);
        float twist[9], both[9];
        Turn(lean, angle, twist);
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 3; ++column)
                both[row * 3 + column] = twist[row * 3] * turn[column] + twist[row * 3 + 1] * turn[3 + column] + twist[row * 3 + 2] * turn[6 + column];
        std::copy_n(both, 9, turn);
    }
    float to[3];
    for (int i = 0; i < 3; ++i) to[i] = goal.Neck[i] - lean[i] * length;

    // No higher than both legs reach the ground, no lower than a deep crouch
    const int grounded = stand[0][1] <= stand[1][1] ? 0 : 1;
    float top = to[1];
    float hipAt[2][3];
    for (const int leg : {grounded, 1 - grounded}) {
        const float from[3] = {hip[leg][0] - hips[0], hip[leg][1] - hips[1], hip[leg][2] - hips[2]};
        Apply(turn, from, hipAt[leg]);   // From the hips' middle
        const float x = to[0] + hipAt[leg][0] - stand[leg][0], z = to[2] + hipAt[leg][2] - stand[leg][2];
        const float full = 0.998F * (upper[leg] + lower[leg]);
        float apart = x * x + z * z;
        // A stride's boot off the ground comes in to where the leg reaches it, sooner than the hips sink to it
        const float off = std::clamp((stand[leg][1] - stand[grounded][1]) / (0.1F * full) - 0.2F, 0.0F, 1.0F);
        const float high = std::clamp(top + hipAt[leg][1] - stand[leg][1], 0.0F, 0.95F * full);
        const float reach = full * full - high * high;
        if (off > 0.0F && apart > reach) {
            const float in = 1.0F + (std::sqrt(reach / apart) - 1.0F) * off;
            stand[leg][0] = to[0] + hipAt[leg][0] - x * in, stand[leg][2] = to[2] + hipAt[leg][2] - z * in;
            apart *= in * in;
        }
        if (apart >= 0.9F * full * full) return Miss::Far;
        top = std::min(top, stand[leg][1] + std::sqrt(full * full - apart) - hipAt[leg][1]);
    }
    to[1] = top;
    // (over his ankle as he stands: a run lifts a boot nearly to the hip, and both at times)
    const float ankleAt = std::min(stand[grounded][1], goal.Ground + (goal.Child ? 3.9F : 5.8F));
    if (to[1] + hipAt[grounded][1] - ankleAt < 0.30F * (upper[grounded] + lower[grounded])) return Miss::Low;

    float neckAt[3];
    {
        const float from[3] = {neck[0] - hips[0] + spine[0] * goal.NeckOut, neck[1] - hips[1] + spine[1] * goal.NeckOut,
                               neck[2] - hips[2] + spine[2] * goal.NeckOut};
        Apply(turn, from, neckAt);
        for (int i = 0; i < 3; ++i) neckAt[i] += to[i];
    }
    for (const int id : {kRoot, kWaist, kPelvis, kBelly, kChest}) Carry(bones[id], turn, hips, to);
    Collapse(bones[kNeck], neckAt), Collapse(bones[kHat], neckAt);
    PoseCollars(bones, goal);

    // Each leg from its hip to its boot, the knee bent the way the animation bends it, and ahead
    for (int leg = 0; leg < 2; ++leg) {
        float at[3], down[3], was[3];
        for (int i = 0; i < 3; ++i) {
            at[i] = to[i] + hipAt[leg][i];
            down[i] = stand[leg][i] - at[i], was[i] = ankle[leg][i] - hip[leg][i];
        }
        const float a = upper[leg], b = lower[leg];
        const float apart = std::clamp(Normalize(down), std::fabs(a - b) + 0.01F, 0.999F * (a + b));
        (void)Normalize(was);
        float bend[3];
        {
            const float to_knee[3] = {knee[leg][0] - hip[leg][0], knee[leg][1] - hip[leg][1], knee[leg][2] - hip[leg][2]};
            const float on = Dot(to_knee, was);
            for (int i = 0; i < 3; ++i) bend[i] = to_knee[i] - was[i] * on + goal.Ahead[i];
            const float off = Dot(bend, down);
            for (int i = 0; i < 3; ++i) bend[i] -= down[i] * off;
            if (Normalize(bend) < 1.0e-3F) std::copy_n(goal.Ahead, 3, bend);
        }
        const float on = (a * a - b * b + apart * apart) / (2.0F * apart), out = std::sqrt(std::max(0.0F, a * a - on * on));
        float kneeAt[3], thigh[3], shin[3], oldThigh[3], oldShin[3], r[9];
        for (int i = 0; i < 3; ++i) {
            kneeAt[i] = at[i] + down[i] * on + bend[i] * out;
            thigh[i] = kneeAt[i] - at[i], shin[i] = at[i] + down[i] * apart - kneeAt[i];
            oldThigh[i] = knee[leg][i] - hip[leg][i], oldShin[i] = ankle[leg][i] - knee[leg][i];
        }
        (void)Normalize(thigh), (void)Normalize(shin), (void)Normalize(oldThigh), (void)Normalize(oldShin);
        TurnTo(oldThigh, thigh, r);
        Carry(bones[kLegs[leg][0]], r, hip[leg], at);
        TurnTo(oldShin, shin, r);
        Carry(bones[kLegs[leg][1]], r, knee[leg], kneeAt);
        for (int i = 0; i < 3; ++i) bones[kLegs[leg][2]][i * 4 + 3] = stand[leg][i];
    }
    return Miss::None;
}

} // namespace Oot3dVrBody
