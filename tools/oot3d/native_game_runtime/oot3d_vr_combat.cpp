// Combat and items in VR first person, following Majora's Mask VR (see oot3d_vr_combat.h).
#include "oot3d_vr_randomizer_handover.h"
#include "oot3d_vr_arms.h"
#include "oot3d_vr_body.h"
#include "oot3d_vr_combat.h"

#include "fast/vr/vr_head.h"
#include "oot3d_vr_aim_filter.h"
#include "mmvr/bottle_gesture.h"
#include "mmvr/bow_draw.h"
#include "mmvr/combat.h"
#include "mmvr/spin_attack.h"
#include "oot3d_game_language.h"
#include "oot3d_game_sounds.h"
#include "oot3d_vr_camera.h"
#include "oot3d_vr_fishing.h"
#include "oot3d_vr_input.h"
#include "oot3d_vr_item_get.h"
#include "oot3d_vr_pause.h"
#include "oot3d_vr_rooms.h"
#include "oot3d_vr_sound.h"
#include "oot3d_vr_test_sizes.h"
#include "oot3d_vr_trials.h"
#include "oot3d_vr_wheel.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <string>
#include <vector>

namespace Oot3dA32Window {
namespace {

// The controllers, with the right trigger let go while the right hand is at the wrist screen (its touches are not
// swings, throws, draws or grabs).
bool CombatControls(Fast::Vr::ControllerState *out) {
  if (!Fast::Vr::LatestControllers(out)) return false;
  if (VrHandAtWrist()) out->RightTrigger = 0.0F;
  // With both hands down at the feet, the triggers belong to the boots gesture (oot3d_vr_input.cpp).
  if (VrBootsGestureActive()) out->LeftTrigger = out->RightTrigger = 0.0F;
  // The item wheel's squeeze and pick use nothing: the dominant trigger counts again once let go (oot3d_vr_wheel.cpp).
  if (VrWheelHoldsTrigger()) (Fast::Vr::DominantHand() == Fast::Vr::kRightHand ? out->RightTrigger : out->LeftTrigger) = 0.0F;
  return true;
}

constexpr float kDegrees = 3.14159265358979323846F / 180.0F;

// Majora's Mask VR's row-vector pose matrix (projection.h PoseMatrix): row i is the rotated axis i.
mmvr::Matrix PoseRows(const float q[4], const float t[3]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    mmvr::Matrix out{{{1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0},
                      {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0},
                      {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0},
                      {t[0], t[1], t[2], 1}}};
    return out;
}

mmvr::Matrix AxisRotation(int axis, float angle) {
    float q[4] = {0.0F, 0.0F, 0.0F, std::cos(angle * 0.5F)};
    q[axis] = std::sin(angle * 0.5F);
    const float zero[3] = {};
    return PoseRows(q, zero);
}

// Link is a child (the save's age, kept by ApplyVrCombatHook): his hands' size is child Link's setting.
std::atomic<bool> gChildHands{false};

// vr.cfg hand_scale for adult Link, or hand_scale_child (the menu's "Adult / Child hand and item size").
// TRIAEVUM_VR_TEST_HAND_SCALE (and _CHILD for child Link) overrides it for tests.
float HandScaleNow() {
    static const float test = [] {
        const char* value = std::getenv("TRIAEVUM_VR_TEST_HAND_SCALE");
        return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
    }();
    static const float testChild = [] {
        const char* value = std::getenv("TRIAEVUM_VR_TEST_HAND_SCALE_CHILD");
        return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
    }();
    const auto& settings = Fast::Vr::CurrentSettings();
    const bool child = gChildHands.load(std::memory_order_relaxed);
    const float given = child ? (testChild > 0.0F ? testChild : settings.HandScaleChild)
                              : (test > 0.0F ? test : settings.HandScale);
    return std::clamp(given, 0.5F, 1.5F);
}

// Majora's Mask VR's HandCalibration with its defaults (pitch -85, yaw -5, roll 15 degrees, hand
// size 1, 3 cm up), for a mesh authored for Link's `nativeHand` (0 left, 1 right) held by
// `controller` (ModelHandCalibration: the thumb axis reflected when they differ). Model units
// (x 0.01) to grip-space game units (40 a metre).
mmvr::Matrix HandCalibration(int nativeHand, int controller) {
    const mmvr::Matrix trim = mmvr::Multiply(mmvr::Multiply(AxisRotation(0, -85.0F * kDegrees), AxisRotation(1, -5.0F * kDegrees)),
                                             AxisRotation(2, 15.0F * kDegrees));
    const mmvr::Matrix modelToGrip{{{0, 1, 0, 0}, {0, 0, -1, 0}, {-1, 0, 0, 0}, {0, 0, 0, 1}}};
    mmvr::Matrix result = mmvr::Multiply(modelToGrip, trim);
    // vr.cfg hand_scale / hand_scale_child (the menu's hand and item sizes) scales the hands and all they hold.
    const float size = 0.01F * HandScaleNow();
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) result.m[row][col] *= size;
    result.m[3][0] = 0.0F;
    result.m[3][1] = 0.03F * 40.0F;
    result.m[3][2] = 0.0F;
    if (controller != nativeHand)
        for (int col = 0; col < 3; ++col) result.m[2][col] = -result.m[2][col];
    return result;
}

// The left-authored sword mesh in `controller`.
mmvr::Matrix SwordHandCalibration(int controller) { return HandCalibration(0, controller); }


// The child's Hylian Shield in his off hand: his back's mesh of it (on his sheath's bone) at the controller, with the
// hand's calibration turned and moved so that it faces out from the fist as a shield held by its grip.
// TRIAEVUM_VR_CHILD_SHIELD="bone,rx,ry,rz,x,y,z,scale" (degrees, centimetres) overrides it for tests.
struct ChildShield {
    int Bone = 21;
    // Held as the adult holds his own Hylian Shield (the game only straps it to the child's back): its length along the
    // forearm, its point to the elbow, its back against the fist, and its strap's handle running level through the curl
    // of the fingers, through the middle of the fist's depth. Move is in centimetres in the controller's axes, set at
    // the child hand size 0.7. Scale 1.5 makes it half as big again as the adult's, so that it is impractical for the
    // child to use; the scaling is about the bone, not the strap, which Move makes up for.
    float Turn[3] = {0.0F, 0.0F, 322.0F}, Move[3] = {-2.0F, 18.0F, -3.0F}, Scale = 1.5F;
};
const ChildShield& ChildShieldPlace() {
    static const ChildShield placed = [] {
        ChildShield out;
        if (const char* value = std::getenv("TRIAEVUM_VR_CHILD_SHIELD"))
            (void)std::sscanf(value, "%d,%f,%f,%f,%f,%f,%f,%f", &out.Bone, &out.Turn[0], &out.Turn[1], &out.Turn[2], &out.Move[0],
                              &out.Move[1], &out.Move[2], &out.Scale);
        out.Bone = std::clamp(out.Bone, 0, 24);
        return out;
    }();
    return placed;
}
mmvr::Matrix ChildShieldCalibration(int controller) {
    ChildShield placed = ChildShieldPlace();
    // Tests: TRIAEVUM_VR_CHILD_SHIELD_SWEEP=1 tries ten turns, three seconds each, and logs which.
    if (static const bool sweep = std::getenv("TRIAEVUM_VR_CHILD_SHIELD_SWEEP") != nullptr; sweep) {
        static constexpr float kTurns[10][3] = {{0, 0, 0},  {45, 0, 0}, {-45, 0, 0}, {0, 45, 0}, {0, -45, 0},
                                                {0, 0, 45}, {0, 0, -45}, {90, 0, 0},  {0, 90, 0}, {0, 0, 90}};
        static double start = -1.0;
        static int last = -1;
        Fast::Vr::HandSample clock;
        if (Fast::Vr::LatestHand(controller, &clock) && clock.Valid) {
            if (start < 0.0) start = clock.Time;
            const int index = static_cast<int>((clock.Time - start) / 3.0) % 10;
            if (index != last) {
                last = index;
                std::fprintf(stderr, "TRIAEVUM_VR child shield sweep %d (%g %g %g) from %.1f s\n", index, kTurns[index][0], kTurns[index][1],
                             kTurns[index][2], clock.Time);
            }
            for (int axis = 0; axis < 3; ++axis) placed.Turn[axis] += kTurns[index][axis];
        }
    }
    const mmvr::Matrix turn = mmvr::Multiply(mmvr::Multiply(AxisRotation(0, placed.Turn[0] * kDegrees), AxisRotation(1, placed.Turn[1] * kDegrees)),
                                             AxisRotation(2, placed.Turn[2] * kDegrees));
    // From his back to his hand: the game's own step between the two, its shield matrix on the sheath's bone at
    // 0x4C2A88 - half a turn about z and (630, 100, 30) in the model's units.
    mmvr::Matrix back = AxisRotation(2, 180.0F * kDegrees);
    back.m[3][0] = 630.0F, back.m[3][1] = 100.0F, back.m[3][2] = 30.0F;
    mmvr::Matrix result = mmvr::Multiply(mmvr::Multiply(turn, back), HandCalibration(1, controller));
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) result.m[row][col] *= placed.Scale;
    // Move is in centimetres at hand size 0.7 and grows with the hand, as the shield's own step from the hand above and
    // the fist already do; otherwise the grip would slide round the fist as the menu's child hand size changes.
    const float handGrowth = HandScaleNow() / 0.7F;
    for (int axis = 0; axis < 3; ++axis) result.m[3][axis] += placed.Move[axis] * handGrowth * 0.01F * 40.0F;
    return result;
}
// Majora's Mask VR's RigidBowModel (bow_aim.h) at its defaults (yaw -8, pitch -90 degrees): Link's bow hand (his
// right-hand mesh) fixed to the controller's grip without the hand's trim, so the bow and its shot (the model's +Y)
// follow the controller alone. The calibrated hand's scale, chirality and 3 cm offset are kept.
mmvr::Matrix BowCalibration(int controller) {
    const mmvr::Matrix hand = HandCalibration(1, controller);
    const mmvr::Matrix trim = mmvr::Multiply(AxisRotation(0, -90.0F * kDegrees), AxisRotation(1, -8.0F * kDegrees));
    const mmvr::Matrix local{{{0, 1, 0, 0}, {0, 0, -1, 0}, {-1, 0, 0, 0}, {0, 0, 0, 1}}};
    mmvr::Matrix result = mmvr::Multiply(local, trim);
    const float determinant = (hand.m[0][1] * hand.m[1][2] - hand.m[0][2] * hand.m[1][1]) * hand.m[2][0] +
                              (hand.m[0][2] * hand.m[1][0] - hand.m[0][0] * hand.m[1][2]) * hand.m[2][1] +
                              (hand.m[0][0] * hand.m[1][1] - hand.m[0][1] * hand.m[1][0]) * hand.m[2][2];
    for (int row = 0; row < 3; ++row) {
        float scale = std::sqrt(hand.m[row][0] * hand.m[row][0] + hand.m[row][1] * hand.m[row][1] +
                                hand.m[row][2] * hand.m[row][2]);
        if (row == 2 && determinant < 0.0F) scale = -scale;
        for (int col = 0; col < 3; ++col) result.m[row][col] *= scale;
    }
    for (int col = 0; col < 4; ++col) result.m[3][col] = hand.m[3][col];
    return result;
}

// OoT3D's bow model is laid out unlike Majora's Mask VR's (whose string lies along -Y behind the grip, the shot +Y):
// its string is turned about the limbs (model X), so on Majora's Mask VR's calibration the arrow (on its line, BowAim)
// would cross the bow instead of running from the string through the grip. The bow hand's mesh is turned back by that
// angle (about 34 degrees), so bow, string and arrow sit as in Majora's Mask VR; the aim stays Majora's Mask VR's.
// TRIAEVUM_VR_BOW_MESH_TURN=<degrees> overrides it for tests.
mmvr::Matrix BowMeshCalibration(int controller) {
    static const float turn = [] {
        const char* value = std::getenv("TRIAEVUM_VR_BOW_MESH_TURN");
        return value != nullptr ? static_cast<float>(std::strtod(value, nullptr)) : 34.0F;
    }();
    return mmvr::Multiply(AxisRotation(0, turn * kDegrees), BowCalibration(controller));
}

void ModelPoint(const mmvr::Matrix& m, float x, float y, float z, float out[3]) {
    for (int col = 0; col < 3; ++col) out[col] = (x * m.m[0][col] + y * m.m[1][col] + z * m.m[2][col] + m.m[3][col]) / 40.0F;
}

struct CombatState {
    mmvr::SwingGate Gate;              // The blade tip's gate (Majora's Mask VR's): the hammer's blow, the tip's speed, traces
    mmvr::HandSwingGate HandGate;      // The hand's gate: what counts as a swing of a sword or the stick
    double WindowFrom = -1.0;          // when the open window began (the hand samples' clock)
    double StrokeBegin = -1.0;         // When that swing's stroke began: the hand left its rest or turned (same clock)
    mmvr::SpinAttack Spin;
    mmvr::ContactWindow Window;
    double LastTime = -1.0;
    uint64_t Epoch = 1;
    std::deque<VrBladeSample> Blade;   // the window's blade samples, world space
    VrSwingState State;
    bool Active = false;
    int Kind = 0;                      // the last swing: 0 vertical, 1 horizontal, 2 stab
    double HammerPendingUntil = -1.0;  // the Megaton Hammer's blow found going over the top: waiting for it to turn down
    uint32_t JumpPlayer = 0U;
    unsigned SwingAtTakeoff = 0U;
    bool Grounded = false, LockedJump = false;
    double HammerSideAt = -1.0;        // a level hammer stroke, for the Fire Temple totems only
    double HammerReachUntil = -1.0;    // The blow coming down: its head reaches the floor for the game's ground shake
    double HammerStruckAt = -1.0;      // The floor was struck then (the blow ends there; the lift after it is no new blow)
    int ChargeFelt = 0;                // the charge's steps felt
    bool ShieldInHand = false;         // the off hand's grip holds the shield (its colliders follow it)
    bool BigShield = false;            // The Hylian Shield in a child's hand (no sword with it)
    bool ShieldNeedsRelease = false;   // after a script, wait for a new off-hand squeeze
    bool ShieldGripHeld = false;
    int ShieldGripHand = -1;
    bool SwordForced = false;          // the sword's colliders opened by a swing's window
    uint32_t SwordPlay = 0U, SwordPlayer = 0U;   // owner of those three active sweep records
    unsigned HitSerial = 0;            // the swing a hit was felt for
    bool LastSwordHit = false, LastShieldBlock = false;
    // The swing's force: the sword hand's own speed (the grip, in tracking space - not the tip, which a flick of the
    // wrist moves fast), and its peak over the swing's window.
    struct HandPoint { double Time; float At[3]; };
    std::deque<HandPoint> HandTrail;   // the last 60 ms of the grip
    float HandSpeed = 0.0F;            // metres a second, now
    float HandPeak = 0.0F;             // Its peak since the window opened
    int Force = 1;                     // The swing's force: 0 a flick (weaker), 1 a swing, 2 a full blow (the game's strong hit)
};
CombatState gCombat;

// The force's bounds, as the hand's peak speed in m/s: under the first a flick, from the second a full blow.
// TRIAEVUM_VR_SWORD_FORCE="weak,strong" overrides them.
void SwordForceBounds(float* weak, float* strong) {
    static float bounds[2] = {-1.0F, -1.0F};
    if (bounds[0] < 0.0F) {
        bounds[0] = 1.0F;
        bounds[1] = 2.4F;
        if (const char* text = std::getenv("TRIAEVUM_VR_SWORD_FORCE"))
            (void)std::sscanf(text, "%f,%f", &bounds[0], &bounds[1]);
    }
    *weak = bounds[0];
    *strong = bounds[1];
}

// A swing counts by the hand (mmvr/combat.h HandSwingGate), not by the blade's tip: a gate on the tip alone (Majora's
// Mask VR's 1.2 m/s over 28 cm, which at the tip of a 0.8 m blade is a 20 degree turn of the wrist) takes a waggle for
// a swing. The grip itself must move: `Speed` m/s held for `Time` seconds and `Distance` metres of travel in the
// stroke. The tip may add a `TipShare` of its speed and travel beyond the hand's, but cannot open a window alone: the
// hand must make `HandFloor` of both by itself. The window ends when the stroke does (the hand under `EndSpeed`, or
// turned back), never before `WindowMin` (the game needs two drawn frames to make its first hit quad) nor after
// `WindowMax`. No new swing begins while it is open, nor within `Cooldown` of the last one's start, so the cooldown is
// never shorter than the window. A hand the player only carries along (a step in the room, a lean, a duck) makes no swing:
// speed and distance must also be there relative to the head (`Body`). The three strengths (SwordForceBounds) apply to
// the hand. The Biggoron Sword in one hand is judged where its weight lets it follow, which asks for a longer stroke by
// itself. The Megaton Hammer keeps its own deliberate blow on its head's travel (2.2 m/s over 45 cm, tuned for the
// ground shake), with a floor for the hand (`HammerHand` m/s) so that no wrist alone swings it either.
// Environment switches (read once; metres, seconds, m/s):
//   TRIAEVUM_VR_SWING_GATE=tip          the tip gate and its fixed 0.45 s window (for comparisons)
//   TRIAEVUM_VR_SWING_BODY=0            the player's own movement counts as the hand's
//   TRIAEVUM_VR_SWING_SPEED=1.3         TRIAEVUM_VR_SWING_TIME=0.04        TRIAEVUM_VR_SWING_DISTANCE=0.20
//   TRIAEVUM_VR_SWING_END_SPEED=0.3     TRIAEVUM_VR_SWING_HAND_FLOOR=0.6   TRIAEVUM_VR_SWING_TIP_SHARE=0.25
//   TRIAEVUM_VR_SWING_COOLDOWN=0.25     TRIAEVUM_VR_SWING_WINDOW_MIN=0.15  TRIAEVUM_VR_SWING_WINDOW_MAX=0.6
struct SwingRules {
    bool Hand = true, Body = true;
    float Speed = 1.3F, Distance = 0.20F, EndSpeed = 0.3F, HandFloor = 0.6F, TipShare = 0.25F;
    float HammerHand = 0.6F;
    double Time = 0.04, Cooldown = 0.25, WindowMin = 0.15, WindowMax = 0.6;
};
const SwingRules& SwingRulesNow() {
    static const SwingRules rules = [] {
        SwingRules r;
        const auto number = [](const char* name, double low, double high, double fallback) {
            const char* value = std::getenv(name);
            return value != nullptr ? std::clamp(std::strtod(value, nullptr), low, high) : fallback;
        };
        if (const char* gate = std::getenv("TRIAEVUM_VR_SWING_GATE")) r.Hand = gate[0] != 't';
        if (const char* body = std::getenv("TRIAEVUM_VR_SWING_BODY")) r.Body = body[0] != '0';
        r.Speed = static_cast<float>(number("TRIAEVUM_VR_SWING_SPEED", 0.1, 10.0, r.Speed));
        r.Time = number("TRIAEVUM_VR_SWING_TIME", 0.0, 0.5, r.Time);
        r.Distance = static_cast<float>(number("TRIAEVUM_VR_SWING_DISTANCE", 0.0, 2.0, r.Distance));
        r.EndSpeed = static_cast<float>(number("TRIAEVUM_VR_SWING_END_SPEED", 0.0, 5.0, r.EndSpeed));
        r.HandFloor = static_cast<float>(number("TRIAEVUM_VR_SWING_HAND_FLOOR", 0.0, 1.0, r.HandFloor));
        r.TipShare = static_cast<float>(number("TRIAEVUM_VR_SWING_TIP_SHARE", 0.0, 1.0, r.TipShare));
        r.Cooldown = number("TRIAEVUM_VR_SWING_COOLDOWN", 0.0, 2.0, r.Cooldown);
        r.WindowMin = number("TRIAEVUM_VR_SWING_WINDOW_MIN", 0.05, 0.6, r.WindowMin);
        r.WindowMax = number("TRIAEVUM_VR_SWING_WINDOW_MAX", 0.05, 0.6, r.WindowMax);
        r.WindowMax = std::max(r.WindowMax, r.WindowMin);
        return r;
    }();
    return rules;
}

template <class... Args>
void Trace(const char* format, Args... args) {
    static const bool trace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
    if (trace) std::fprintf(stderr, format, args...);
}

} // namespace

VrBladeGeometry VrSwordBlade(float tipModelX) {
    const mmvr::Matrix calibration = SwordHandCalibration(Fast::Vr::DominantHand());
    VrBladeGeometry blade;
    // Majora's Mask VR's blade points in the hand model: base (350, 230), tip (length, 230).
    ModelPoint(calibration, 350.0F, 230.0F, 0.0F, blade.Base);
    ModelPoint(calibration, tipModelX, 230.0F, 0.0F, blade.Tip);
    return blade;
}

VrSwingState VrSwing() { return gCombat.State; }

namespace {

// Fields of OoT3D's Player actor.
constexpr uint32_t kPlayPlayer = 0x20ACU;
constexpr uint32_t kActorScaleY = 0x58U;
// Link's upper-body action (player+0x2210) with the boomerang in hand: waiting, being raised for a throw, aimed.
constexpr uint32_t kPlayerUpperAction = 0x2210U;
constexpr uint32_t kBoomerangWaiting = 0x00208F18U, kBoomerangRaised = 0x0021FA90U, kBoomerangAimed = 0x00299C0CU;
constexpr uint32_t kPlayerHeldItemAction = 0x1A9U;   // 3 Master, 4 Kokiri, 5 Giant's, 6 stick, 7 hammer, 16/17 hookshot
constexpr uint32_t kPlayerModelHandle = 0x27CU;
constexpr uint32_t kPlayerMeleeAnimation = 0x2226U;
constexpr uint32_t kPlayerMeleeState = 0x2227U;
constexpr uint32_t kPlayerMeleeInfo = 0x22A4U;      // 3 x 0x34: active, tip, prevTip, base, prevBase
constexpr uint32_t kPlayerSwordQuads[4] = {0x1368U, 0x13E8U, 0x1468U, 0x14E8U};
constexpr uint32_t kPlayerSwordSpheres = 0x1608U;   // 3 x 0x50
constexpr uint32_t kPlayerShieldAcFlags = 0x1579U;
constexpr uint32_t kSaveLinkAge = 0x00587958U + 0x04U;
// The sword's damage flags (0x53C04C, column 0): Master, Kokiri, Giant's, stick, hammer.
constexpr uint32_t kSwordDamage[5] = {0x200U, 0x100U, 0x400U, 0x2U, 0x40U};

// Their jump attacks' damage flags (0x53C04C, column 1: the strong hits).
constexpr uint32_t kJumpDamage[5] = {0x08000000U, 0x02000000U, 0x04000000U, 0x08000000U, 0x40000000U};

void EndSwordSweep(oot3d::recomp::a32::MemoryBus& memory, uint32_t player) {
    (void)memory.Write8(player + kPlayerMeleeState, 0U);
    for (uint32_t info = 0; info < 3U; ++info) (void)memory.Write32(player + kPlayerMeleeInfo + info * 0x34U, 0U);
}

bool ShieldGripPressed(int dominant) {
    auto& c = gCombat;
    Fast::Vr::ControllerState controls;
    if (!CombatControls(&controls)) {
        c.ShieldGripHeld = false;
        return false;
    }
    // Match the input layer's squeeze/release thresholds. A relaxed overhead
    // grip should keep the shield up until the player actually lets go.
    const int hand = 1 - dominant;
    const float grip = dominant == Fast::Vr::kRightHand ? controls.LeftGrip : controls.RightGrip;
    if (hand != c.ShieldGripHand || c.ShieldNeedsRelease) c.ShieldGripHeld = false;
    c.ShieldGripHand = hand;
    if (grip < 0.25F) c.ShieldNeedsRelease = false;
    c.ShieldGripHeld = !c.ShieldNeedsRelease && (grip > 0.65F || (c.ShieldGripHeld && grip >= 0.25F));
    return c.ShieldGripHeld;
}

bool ReadMatrix(oot3d::recomp::a32::MemoryBus& memory, uint32_t address, float m[12]) {
    for (int i = 0; i < 12; ++i) {
        uint32_t word = 0;
        if (!memory.Read32(address + static_cast<uint32_t>(i) * 4U, &word)) return false;
        m[i] = std::bit_cast<float>(word);
        if (!std::isfinite(m[i])) return false;
    }
    return true;
}

bool WriteMatrix(oot3d::recomp::a32::MemoryBus& memory, uint32_t address, const float m[12]) {
    for (int i = 0; i < 12; ++i)
        if (!memory.Write32(address + static_cast<uint32_t>(i) * 4U, std::bit_cast<uint32_t>(m[i]))) return false;
    return true;
}

// 3x4 affine matrices (row-major, translation in column 3): a * b.
void Multiply34(const float a[12], const float b[12], float out[12]) {
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
            float v = a[r * 4 + 0] * b[0 * 4 + c] + a[r * 4 + 1] * b[1 * 4 + c] + a[r * 4 + 2] * b[2 * 4 + c];
            if (c == 3) v += a[r * 4 + 3];
            out[r * 4 + c] = v;
        }
    }
}

bool Inverse34(const float m[12], float out[12]) {
    const float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
    const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (!std::isfinite(det) || std::fabs(det) < 1.0e-12F) return false;
    const float inv[9] = {(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det,
                          (f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det,
                          (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det};
    for (int r = 0; r < 3; ++r) {
        for (int col = 0; col < 3; ++col) out[r * 4 + col] = inv[r * 3 + col];
        out[r * 4 + 3] = -(inv[r * 3 + 0] * m[3] + inv[r * 3 + 1] * m[7] + inv[r * 3 + 2] * m[11]);
    }
    return true;
}

// The Biggoron Sword's weight (Majora's Mask VR has no two-handed weapon): one hand can only drag it along, and a
// second hand on the grip frees it. With a single hand it follows a lagging copy of the hand
// (0.15 s) that sags 30 degrees, and a swing - judged on that copy - needs a longer, faster stroke and recovers slower
// (its damage is the game's). The other hand on it (within 25 cm of the sword hand, its grip held) takes the weight
// off, eased over a fifth of a second. Its shield is never in the hand (the game's own rule with the Biggoron Sword or
// the Giant's Knife equipped).
struct HeavySword {
    bool Valid = false, TwoHanded = false;
    bool Hammer = false;   // the Megaton Hammer, not the Biggoron Sword
    int Hand = -1;
    double Time = 0.0;
    float Weight = 0.0F;   // 0 two hands (or none) .. 1 one hand
    float Position[3] = {};
    float Orientation[4] = {0.0F, 0.0F, 0.0F, 1.0F};
    float Head[3] = {};    // The head's place, lagging as the grip does: a step carries both alike
    // Both hands on it: where the other hand holds the hilt (tracking space) - a hand's width below the sword hand
    // along it, toward the pommel.
    bool AnchorValid = false;
    float Anchor[3] = {};
    float Axis[3] = {0.0F, -1.0F, 0.0F};   // The hilt's line there, toward the pommel (tracking space)
};
HeavySword gHeavy;
constexpr float kSecondHandBelow = 0.10F;   // metres along the hilt below the sword hand
bool gBiggoronEquipped = false;   // The save's sword is the Biggoron Sword or the Giant's Knife

void QuatMultiply(const float a[4], const float b[4], float out[4]) {
    out[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    out[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    out[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    out[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

// One sample of the sword hand, in time order: the lagging, sagging pose replaces its grip.
void HeavySwordUpdate(Fast::Vr::HandSample* sample) {
    auto& h = gHeavy;
    if (!sample->Valid) return;
    const auto& grip = sample->Grip;
    const double dt = h.Valid ? std::clamp(sample->Time - h.Time, 0.0, 0.1) : 0.0;
    h.Time = sample->Time;
    if (!h.Valid) {
        for (int axis = 0; axis < 3; ++axis) h.Position[axis] = grip.Position[axis], h.Head[axis] = sample->Head[axis];
        for (int axis = 0; axis < 4; ++axis) h.Orientation[axis] = grip.Orientation[axis];
        h.Valid = true;
    }
    const float tau = 0.02F + 0.13F * h.Weight;
    const float k = dt > 0.0 ? 1.0F - std::exp(-static_cast<float>(dt) / tau) : 1.0F;
    for (int axis = 0; axis < 3; ++axis) h.Position[axis] += (grip.Position[axis] - h.Position[axis]) * k;
    for (int axis = 0; axis < 3; ++axis) sample->Head[axis] = h.Head[axis] += (sample->Head[axis] - h.Head[axis]) * k;
    float dot = 0.0F;
    for (int axis = 0; axis < 4; ++axis) dot += h.Orientation[axis] * grip.Orientation[axis];
    const float sign = dot < 0.0F ? -1.0F : 1.0F;
    float length = 0.0F;
    for (int axis = 0; axis < 4; ++axis) {
        h.Orientation[axis] += (sign * grip.Orientation[axis] - h.Orientation[axis]) * k;
        length += h.Orientation[axis] * h.Orientation[axis];
    }
    length = std::sqrt(length);
    if (length > 1.0e-6F)
        for (float& axis : h.Orientation) axis /= length;
    // The sag: the grip's forward (the blade's) pitched down about its own x.
    const float droop = -0.52F * h.Weight * 0.5F;   // Half of 30 degrees: a quaternion's half angle
    const float pitch[4] = {std::sin(droop), 0.0F, 0.0F, std::cos(droop)};
    float sagging[4];
    QuatMultiply(h.Orientation, pitch, sagging);
    for (int axis = 0; axis < 3; ++axis) sample->Grip.Position[axis] = h.Position[axis];
    for (int axis = 0; axis < 4; ++axis) sample->Grip.Orientation[axis] = sagging[axis];
}

// One sample of each hand for a whole game frame (latched in UpdateVrCombat, before the game's update and draw): the
// bow's mesh, the arrow on it, the string's pull and the slingshot's seed are all posed from it, as Majora's Mask VR
// poses the arrow from the bow it draws (BowArrowPose). If each read the newest sample at its own moment, a moving bow
// would leave its arrow behind.
Fast::Vr::HandSample gFrameHands[2];
bool gFrameHandsLatched[2] = {false, false};
int gFrameHandsSteadied[2] = {0, 0};   // the item each hand aims, its sample steadied for it (Oot3dVr::AimFilter); 0 none
bool FrameHand(int controller, Fast::Vr::HandSample* sample) {
    if (controller >= 0 && controller < 2 && gFrameHandsLatched[controller]) {
        *sample = gFrameHands[controller];
        return true;
    }
    return Fast::Vr::LatestHand(controller, sample);
}
void TestSwordHand(Fast::Vr::HandSample* sample);   // Tests: TRIAEVUM_VR_TEST_SWORD_HAND
void LatchFrameHands() {
    for (int controller = 0; controller < 2; ++controller)
        gFrameHandsLatched[controller] = Fast::Vr::LatestHand(controller, &gFrameHands[controller]);
    if (const int sword = Fast::Vr::DominantHand(); sword >= 0 && sword < 2 && gFrameHandsLatched[sword]) TestSwordHand(&gFrameHands[sword]);
}

// A hand mesh of Link's at a controller, in the world: a Majora's Mask VR calibration (the hand's, or the bow's) on the
// controller's grip pose, through first person's body frame (it keeps the model's 0.01 scale).
bool HandTarget(const mmvr::Matrix& calibration, int controller, float target[12]) {
    Fast::Vr::HandSample sample;
    if (!FrameHand(controller, &sample) || !sample.Valid) return false;
    // The Biggoron Sword in both hands: the other hand on its hilt, with its own turn.
    if (gHeavy.TwoHanded && gHeavy.AnchorValid && controller != gHeavy.Hand) {
        for (int axis = 0; axis < 3; ++axis) sample.Grip.Position[axis] = gHeavy.Anchor[axis];
        // It is turned half a turn about the hilt, so the hand comes round the far side of the grip from where its own
        // turn puts it. TRIAEVUM_VR_SECOND_HAND_TURN=<degrees> overrides the turn.
        static const float turnDegrees = [] {
            const char* value = std::getenv("TRIAEVUM_VR_SECOND_HAND_TURN");
            return value != nullptr ? static_cast<float>(std::strtod(value, nullptr)) : 180.0F;
        }();
        const float half = turnDegrees * 3.14159265F / 360.0F;
        const float about[4] = {gHeavy.Axis[0] * std::sin(half), gHeavy.Axis[1] * std::sin(half), gHeavy.Axis[2] * std::sin(half),
                                std::cos(half)};
        float turned[4];
        QuatMultiply(about, sample.Grip.Orientation, turned);
        for (int axis = 0; axis < 4; ++axis) sample.Grip.Orientation[axis] = turned[axis];
        // The second hand mirrors the holding hand and sits lower on the grip (the Megaton
        // Hammer and the Biggoron Sword alike). The two hand meshes and their calibrations are each other's mirror, so
        // the holding hand's own turn (its weighted pose, as below) given to the other hand is that image: round the
        // handle from the other side. The hand's wrist is put straight below the holding hand's along the handle: the
        // difference of the two calibrations' offsets, which would stand its mesh off to the side, is taken out here.
        // TRIAEVUM_VR_HAMMER_HAND_OWN=1 keeps its own controller's turn instead. TRIAEVUM_VR_SECOND_HAND_SHIFT="x,y,z"
        // adds metres in the holding hand's own axes, for tuning.
        static const bool ownTurn = std::getenv("TRIAEVUM_VR_HAMMER_HAND_OWN") != nullptr;
        if (gHeavy.Valid && !ownTurn) {
            const float droop = -0.52F * gHeavy.Weight * 0.5F;
            const float pitch[4] = {std::sin(droop), 0.0F, 0.0F, std::cos(droop)};
            QuatMultiply(gHeavy.Orientation, pitch, sample.Grip.Orientation);
            struct Shift {
                float At[3] = {0.0F, 0.0F, 0.0F};
            };
            static const Shift shift = [] {
                Shift out;
                if (const char* value = std::getenv("TRIAEVUM_VR_SECOND_HAND_SHIFT"); value != nullptr)
                    (void)std::sscanf(value, "%f,%f,%f", &out.At[0], &out.At[1], &out.At[2]);
                return out;
            }();
            const mmvr::Matrix holding = SwordHandCalibration(gHeavy.Hand);
            const float local[3] = {(holding.m[3][0] - calibration.m[3][0]) / 40.0F + shift.At[0],
                                    (holding.m[3][1] - calibration.m[3][1]) / 40.0F + shift.At[1],
                                    (holding.m[3][2] - calibration.m[3][2]) / 40.0F + shift.At[2]};
            float across[3];
            Fast::Vr::Rotate(sample.Grip.Orientation, local, across);
            for (int axis = 0; axis < 3; ++axis) sample.Grip.Position[axis] += across[axis];
        }
    }
    // The Biggoron Sword's hand: its weighted pose, as the last combat update left it.
    if (gHeavy.Valid && controller == gHeavy.Hand) {
        const float droop = -0.52F * gHeavy.Weight * 0.5F;
        const float pitch[4] = {std::sin(droop), 0.0F, 0.0F, std::cos(droop)};
        for (int axis = 0; axis < 3; ++axis) sample.Grip.Position[axis] = gHeavy.Position[axis];
        QuatMultiply(gHeavy.Orientation, pitch, sample.Grip.Orientation);
    }
    // Manual reeling with the stick pulled back pitches the pole around the
    // tracked fist. Leave the calibrated wrist position unchanged. No assistance
    // from physical winding, no adjustment to native hook or landing checks.
    const auto& fishing = Fishing::session;
    const float* rotation = sample.Grip.Orientation;
    float supported[4];
    if (fishing.active && fishing.gestures.braced && controller == Fast::Vr::DominantHand()) {
        // Turn the pole towards the support hand, retaining the wrist's roll.
        // Use the same pair of tracking samples as the grip test.
        const auto& hands = fishing.gestures.previous;
        const auto to = fishing.gestures.supportDistance < 0 ? hands.rod - hands.crank : hands.crank - hands.rod;
        const auto from = hands.forward;
        const float length = std::sqrt(to.Square());
        const float dot = from.Dot(to);
        if (dot > 0.01F) {
            const float k = 1.0F / std::sqrt(2.0F * length * (length + dot));
            const float turn[4] = {(from.y * to.z - from.z * to.y) * k, (from.z * to.x - from.x * to.z) * k,
                                   (from.x * to.y - from.y * to.x) * k, (length + dot) * k};
            QuatMultiply(turn, rotation, supported);
            rotation = supported;
        }
    }
    float lifted[4];
    if (fishing.buttonLift > 0 && fishing.active && fishing.phase == 4 && fishing.hooked &&
        controller == Fast::Vr::DominantHand()) {
        const float forward[3] = {0, 0, -1};
        float aim[3];
        Fast::Vr::Rotate(rotation, forward, aim);
        const float horizontal = std::hypot(aim[0], aim[2]);
        if (horizontal > 0.001F) {
            constexpr float up = 72.0F * 3.14159265F / 180.0F;
            const float half = 0.5F * fishing.buttonLift * std::clamp(up - std::atan2(aim[1], horizontal), 0.0F, up);
            const float k = std::sin(half) / horizontal;
            const float pitch[4] = {-aim[2] * k, 0, aim[0] * k, std::cos(half)};
            QuatMultiply(pitch, rotation, lifted);
            rotation = lifted;
        }
    }
    for (int axis = 0; axis < 3; ++axis) {
        const float local[3] = {calibration.m[axis][0], calibration.m[axis][1], calibration.m[axis][2]};
        float grip[3], world[3];
        Fast::Vr::Rotate(rotation, local, grip);
        if (!VrTrackingDirectionToWorld(grip, world)) return false;
        target[0 * 4 + axis] = world[0], target[1 * 4 + axis] = world[1], target[2 * 4 + axis] = world[2];
    }
    const float offset[3] = {calibration.m[3][0] / 40.0F, calibration.m[3][1] / 40.0F, calibration.m[3][2] / 40.0F};
    float turned[3], point[3], world[3];
    Fast::Vr::Rotate(sample.Grip.Orientation, offset, turned);
    for (int axis = 0; axis < 3; ++axis) point[axis] = sample.Grip.Position[axis] + turned[axis];
    if (!VrTrackingPointToWorld(point, world)) return false;
    target[3] = world[0], target[7] = world[1], target[11] = world[2];
    return true;
}

// The second hand on the Megaton Hammer's and the Biggoron Sword's handle grips the handle below the holding hand, as
// its mirror image. The two hand models do not hold a handle at the same place in their bones' own axes, so placing it
// from the controller's side (the holding hand's grip pose moved 10 cm along the hilt, with the other hand's
// calibration) leaves the fist a fist's width beside the handle. It is placed in the holding hand's bone space instead,
// from that bone's matrix as drawn this frame (it cannot drift from it; no late re-pose touches it), by the game's own
// two-handed hold: where Link's animations put his right hand's bone against his left's while he holds either weapon
// (TRIAEVUM_VR_COMBAT_TRACE prints it: "second hand: the game's own"; the same for both weapons, steady to about 25
// model units as he breathes). That is a turn of some 18 degrees from the holding hand's bone, 400 units down the
// handle (toward the pommel: -x), 45 toward the handle (y) and 280 across (-z).
// TRIAEVUM_VR_SECOND_HAND_MOVE="x,y,z" adds model units in the holding bone's axes, for tuning.
// TRIAEVUM_VR_SECOND_HAND_OLD=1 places the hand from the controller's side instead.
float gHoldingHand[12] = {};
float gGameHolding[12] = {};      // the holding hand's bone as the game posed it this frame
bool gGameHoldingValid = false;
bool gHoldingHandValid = false;
bool SecondHandOnHandle(const float holding[12], float out[12]) {
    static const bool old = std::getenv("TRIAEVUM_VR_SECOND_HAND_OLD") != nullptr;
    if (old) return false;
    struct Rel {
        float M[12];
    };
    static const Rel rel = [] {
        // The measured axes of the other hand's bone in the holding hand's (made orthonormal again) and its place.
        float x[3] = {0.987F, 0.047F, 0.155F}, y[3] = {-0.085F, 0.961F, 0.262F}, z[3];
        const auto normalise = [](float v[3]) {
            const float length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            for (int i = 0; i < 3; ++i) v[i] /= length;
        };
        normalise(x);
        const float along = x[0] * y[0] + x[1] * y[1] + x[2] * y[2];
        for (int i = 0; i < 3; ++i) y[i] -= along * x[i];
        normalise(y);
        z[0] = x[1] * y[2] - x[2] * y[1], z[1] = x[2] * y[0] - x[0] * y[2], z[2] = x[0] * y[1] - x[1] * y[0];
        float move[3] = {-400.0F, 45.0F, -280.0F}, more[3] = {};
        if (const char* value = std::getenv("TRIAEVUM_VR_SECOND_HAND_MOVE"))
            (void)std::sscanf(value, "%f,%f,%f", &more[0], &more[1], &more[2]);
        Rel r;
        for (int row = 0; row < 3; ++row) {
            r.M[row * 4 + 0] = x[row], r.M[row * 4 + 1] = y[row], r.M[row * 4 + 2] = z[row];
            r.M[row * 4 + 3] = move[row] + more[row];
        }
        return r;
    }();
    Multiply34(holding, rel.M, out);
    for (int i = 0; i < 12; ++i)
        if (!std::isfinite(out[i])) return false;
    return true;
}

// Late hands (fast/vr/vr_head.h DrawnHand): each hand bone as this frame placed it - 0 the left-hand bone (16), 1 the
// right (20) - with where it is in the world, for the frame's draws (MarkVrHandDraws, at the frame's capture) and each
// picture's late look.
Fast::Vr::DrawnHands gHandFrame;
// The last frames of them published, after his last bone, the newest first: the draws of his model captured from then
// on carry them.
std::shared_ptr<const Fast::Vr::DrawnHandFrames> gHandFramePublished;
void PublishHandFrame() {
    Fast::Vr::DrawnHandFrames next;
    if (gHandFramePublished != nullptr)
        for (int age = 1; age < Fast::Vr::DrawnHandFrames::kCount; ++age) next.Frames[age] = gHandFramePublished->Frames[age - 1];
    next.Frames[0] = gHandFrame;
    if (!gHandFrame.Placed[0] && !gHandFrame.Placed[1]) next.Frames[0].CameraValid = false;
    bool any = false;
    for (const auto& frame : next.Frames) any = any || frame.CameraValid;
    if (any) gHandFramePublished = std::make_shared<const Fast::Vr::DrawnHandFrames>(next);
    else gHandFramePublished.reset();
}

// Moves a hand bone (and its forearm with it) to the controller (or, given holdAt, to that point in
// the world with the controller's turn). side 0 / 1: the hand bone's record for late hands (gHandFrame)
// when the controller's pose alone placed it. placedSide (side when not given): the hand bone's side as placed in
// first person's body frame whatever placed it - the samples between game frames keep it as both frames have it
// (DrawnHands::Placed).
// poseLate: a whole pose given that is the controller's own shifted (the sword kept off the shield in the other hand):
// its hand is still recorded for the late re-pose, the shift being kept up per picture (ShieldLateHandsFilter).
void PlaceHand(oot3d::recomp::a32::MemoryBus& memory, uint32_t handMatrix, const mmvr::Matrix& calibration,
               int controller, const float* holdAt = nullptr, int side = -1, const float* pose = nullptr,
               int placedSide = -2, bool poseLate = false) {
    float current[12], target[12], inverse[12], delta[12], forearm[12], moved[12];
    if (!ReadMatrix(memory, handMatrix, current) || !HandTarget(calibration, controller, target) ||
        !Inverse34(current, inverse))
        return;
    // A whole pose is given (the sword stopped or knocked back: the physical sword): treated as holdAt, with no late
    // re-pose.
    if (pose != nullptr) {
        for (int i = 0; i < 12; ++i) target[i] = pose[i];
        if (holdAt == nullptr && !poseLate) holdAt = pose + 0;   // Only to keep the late hands off it, below
    }
    if (holdAt != nullptr && pose == nullptr) target[3] = holdAt[0], target[7] = holdAt[1], target[11] = holdAt[2];
    const bool late = holdAt == nullptr;
    (void)WriteMatrix(memory, handMatrix, target);
    if (placedSide == -2) placedSide = side;
    if (placedSide >= 0 && placedSide < 2) {
        gHandFrame.Placed[placedSide] = true;
        gHandFrame.World[placedSide][0] = target[3], gHandFrame.World[placedSide][1] = target[7];
        gHandFrame.World[placedSide][2] = target[11];
    }
    // Not recorded for the Biggoron Sword's hands (its weighted pose, or the other hand on its hilt) nor for a hand
    // held elsewhere: those are not where the controller alone puts them.
    Fast::Vr::HandSample sample;
    if (side >= 0 && side < 2 && late && !(gHeavy.Valid && controller == gHeavy.Hand) &&
        !(gHeavy.TwoHanded && gHeavy.AnchorValid) && FrameHand(controller, &sample) && sample.Valid) {
        auto& hand = gHandFrame.Hands[side];
        hand.Controller = controller;
        hand.Time = sample.Time;
        hand.Steadied = controller >= 0 && controller < 2 ? gFrameHandsSteadied[controller] : 0;
        const float offset[3] = {calibration.m[3][0] / 40.0F, calibration.m[3][1] / 40.0F, calibration.m[3][2] / 40.0F};
        float turned[3];
        Fast::Vr::Rotate(sample.Grip.Orientation, offset, turned);
        for (int axis = 0; axis < 4; ++axis) hand.Orientation[axis] = sample.Grip.Orientation[axis];
        for (int axis = 0; axis < 3; ++axis) {
            hand.Offset[axis] = offset[axis];
            hand.Origin[axis] = sample.Grip.Position[axis] + turned[axis];
        }
        gHandFrame.World[side][0] = target[3], gHandFrame.World[side][1] = target[7], gHandFrame.World[side][2] = target[11];
        hand.Valid = true;
    }
    // The forearm (the bone before): the hand skin is skinned to both.
    Multiply34(target, inverse, delta);
    if (ReadMatrix(memory, handMatrix - 0x30U, forearm)) {
        Multiply34(delta, forearm, moved);
        (void)WriteMatrix(memory, handMatrix - 0x30U, moved);
    }
}

// Only the hands and what they hold stay visible (the game picks which hand pose). The game's own first-person aim
// (bow, slingshot, hookshot) shows arm meshes skinned from the shoulder (adult 28, the right arm; 26, the left sleeve;
// child 20, the slingshot arm): those are hidden, and its hand meshes (adult 27 the left hand, 30 the bow hand, 34 the
// hookshot hand) are kept.
// Link's feet in first person, with the boots he wears: his body is one mesh (adult 45, child 24), so it stays shown
// and every bone of his but the shins and the feet (4, 5 and 7, 8) and the hands' and the held things' own (15, 16, 19
// and up) is shrunk to a point at a knee after his last bone's draw callback. What is left of the body is his boots up
// to the knees. TRIAEVUM_VR_FEET=0 shows no body at all.
bool FeetShown() {
    static const bool on = [] {
        const char* value = std::getenv("TRIAEVUM_VR_FEET");
        return value == nullptr || value[0] != '0';
    }();
    return on;
}

// What is shown of Link besides his boots and hands, after his last bone's draw callback: his whole body (vr.cfg show_body)
// posed under the player's head (oot3d_vr_body.h), and what his arms (show_arms) hang from. `steps` is room-scale's move of
// each boot. His body is not shown while he climbs (`flags`, his stateFlags1), hangs, swims or rides, where the view does
// not stand on his feet; in no standing pose of his (a roll, a crawl, thrown down); and with the player crouched too low
// for it. His arms are then shown by themselves, as they are without the body: only his chest's and collars' bones are written.
struct VrBodyShown { bool Body = false, Shoulders = false; };
VrBodyShown PoseVrBody(oot3d::recomp::a32::MemoryBus& memory, uint32_t player, uint32_t flags, uint32_t bones, const float steps[2][3],
                       bool wantBody, bool wantArms) {
    constexpr uint32_t kNotOnHisFeet = 0x200000U | 0x2000U | 0x4000U | 0x8000000U | 0x800000U;
    constexpr float kEyesOverNeck = 7.8F;                      // Both ages': his standing eyes over his neck, game units
    constexpr float kNeckBelow = 0.10F, kNeckBehind = 0.08F;   // The player's own neck from between their eyes, metres
    static int wait = 0;                                       // Draws left with the boots alone, so that a limit does not flicker
    static int landing = 0;                                    // Draws left for him to come to stand under the view
    static bool backwards = false;
    static const bool trace = std::getenv("TRIAEVUM_VR_BODY_TRACE") != nullptr;
    static unsigned traced = 0U;
    static int lastMiss = 0;
    bool report = trace && traced++ % 15U == 0U;
    if (wait > 0) --wait;
    Fast::Vr::HeadState head;
    uint16_t yawBits = 0U;
    uint32_t place[3];
    if ((!wantBody && !wantArms) || !Fast::Vr::LatestHead(&head) || !memory.Read16(player + 0xBEU, &yawBits)) return {};
    for (uint32_t axis = 0; axis < 3U; ++axis)
        if (!memory.Read32(player + 0x28U + axis * 4U, &place[axis])) return {};

    Oot3dVrBody::Goal goal;
    // His neck under the player's: theirs turns with the head about itself, his is further down by his own measure
    const float neckFromEyes[3] = {0.0F, -kNeckBelow, kNeckBehind};
    float turned[3], neck[3], under[3], eyes[3], below[3];
    Fast::Vr::Rotate(head.Head.Orientation, neckFromEyes, turned);
    for (int axis = 0; axis < 3; ++axis) {
        neck[axis] = head.Head.Position[axis] + turned[axis];
        under[axis] = head.Head.Position[axis] - (axis == 1 ? kNeckBelow : 0.0F);
    }
    if (!VrTrackingPointToWorld(neck, goal.Neck) || !VrTrackingPointToWorld(head.Head.Position, eyes) ||
        !VrTrackingPointToWorld(under, below))
        return {};
    goal.Neck[1] -= kEyesOverNeck - (eyes[1] - below[1]);
    // The heading of the head, also looking straight down (its top points ahead then)
    const float ahead[3] = {0.0F, 0.0F, -1.0F}, up[3] = {0.0F, 1.0F, 0.0F};
    float forward[3], top[3], forwardWorld[3], topWorld[3];
    Fast::Vr::Rotate(head.Head.Orientation, ahead, forward);
    Fast::Vr::Rotate(head.Head.Orientation, up, top);
    if (!VrTrackingDirectionToWorld(forward, forwardWorld) || !VrTrackingDirectionToWorld(top, topWorld)) return {};
    goal.Ahead[0] = forwardWorld[0] - topWorld[0] * forwardWorld[1];
    goal.Ahead[2] = forwardWorld[2] - topWorld[2] * forwardWorld[1];
    if (Oot3dVrBody::Detail::Normalize(goal.Ahead) < 1.0e-3F) return {};
    for (int leg = 0; leg < 2; ++leg) std::copy_n(steps[leg], 3, goal.Steps[leg]);
    // A player who looks down bends over: his chest stands back a little and his hips more, or the chest would hide his
    // legs and his boots from eyes this close to it
    goal.Child = gChildHands.load(std::memory_order_relaxed);
    goal.Ground = std::bit_cast<float>(place[1]);
    const float back = goal.Child ? 2.8F : 4.0F;
    goal.HipsBack = goal.Child ? 4.4F : 6.5F;
    if (goal.Child) goal.NeckOut = 2.0F, goal.SleeveOut = 1.0F, goal.SleeveDown = 2.6F;
    goal.Neck[0] -= goal.Ahead[0] * back, goal.Neck[2] -= goal.Ahead[2] * back;

    float pose[Oot3dVrBody::kBoneCount][12];
    const auto shoulders = [&]() -> VrBodyShown {
        if (!wantArms || !ReadMatrix(memory, bones + static_cast<uint32_t>(Oot3dVrBody::kChest) * 0x30U, pose[Oot3dVrBody::kChest])) return {};
        Oot3dVrBody::PoseShoulders(pose, goal);
        for (const auto id : {Oot3dVrBody::kChest, Oot3dVrBody::kCollarL, Oot3dVrBody::kCollarR})
            (void)WriteMatrix(memory, bones + static_cast<uint32_t>(id) * 0x30U, pose[id]);
        return {false, true};
    };
    if ((flags & kNotOnHisFeet) != 0U) landing = 60;
    if (!wantBody || (flags & kNotOnHisFeet) != 0U) return shoulders();
    for (uint32_t id = 0; id < static_cast<uint32_t>(Oot3dVrBody::kBoneCount); ++id)
        if (!ReadMatrix(memory, bones + id * 0x30U, pose[id])) return {};
    // Walking backwards the game turns him round to face where he goes: his body stays the player's way, legs and all
    // (a sidestep, a quarter turn, is his own)
    constexpr float kPi = 3.14159265F;
    const float facing = static_cast<float>(static_cast<int16_t>(yawBits)) * kPi / 32768.0F;
    const float off = std::remainder(facing - std::atan2(goal.Ahead[0], goal.Ahead[2]), 2.0F * kPi);
    backwards = std::fabs(off) > (backwards ? 1.65F : 1.9F);
    if (backwards) {
        const float link[3] = {std::bit_cast<float>(place[0]), 0.0F, std::bit_cast<float>(place[2])};
        float round[9];
        Oot3dVrBody::Detail::Turn(up, kPi, round);
        for (int id = 0; id < Oot3dVrBody::kBoneCount; ++id)
            if (id != Oot3dVrBody::kForearmL && id != Oot3dVrBody::kHandL && id != Oot3dVrBody::kForearmR && id != Oot3dVrBody::kHandR)
                Oot3dVrBody::Detail::Carry(pose[id], round, link, link);
    }
    const float neckWas = pose[Oot3dVrBody::kNeck][7], hipsWas = pose[Oot3dVrBody::kWaist][7];
    const Oot3dVrBody::Miss miss = Oot3dVrBody::Pose(pose, goal);
    if (miss != Oot3dVrBody::Miss::None) wait = 10;
    // Pulled up onto a ledge at the end of a climb he lies far under the view, which is up there before him: his body is
    // back once he stands, his neck where the player's is or nearly
    if (landing > 0) {
        const float under = goal.Neck[1] - (pose[Oot3dVrBody::kNeck][7] - goal.NeckOut);
        landing = miss == Oot3dVrBody::Miss::None && under < 6.0F ? 0 : landing - 1;
    }
    report = report || (trace && static_cast<int>(miss) != lastMiss);
    lastMiss = static_cast<int>(miss);
    const bool shown = miss == Oot3dVrBody::Miss::None && wait == 0 && landing == 0;
    if (report)
        std::fprintf(stderr,
                     "TRIAEVUM_VR body: %s (miss %d), he faces %.0f degrees off the head%s; over his place: the eyes %.1f, the neck "
                     "wanted %.1f and got %.1f (animated %.1f), the hips %.1f (animated %.1f); the neck %.1f %.1f across\n",
                     shown ? "whole" : "boots", static_cast<int>(miss), off * 180.0F / kPi, backwards ? " (turned round)" : "",
                     eyes[1] - std::bit_cast<float>(place[1]), goal.Neck[1] - std::bit_cast<float>(place[1]),
                     pose[Oot3dVrBody::kNeck][7] - goal.NeckOut - std::bit_cast<float>(place[1]), neckWas - std::bit_cast<float>(place[1]),
                     pose[Oot3dVrBody::kWaist][7] - std::bit_cast<float>(place[1]), hipsWas - std::bit_cast<float>(place[1]),
                     goal.Neck[0] - std::bit_cast<float>(place[0]), goal.Neck[2] - std::bit_cast<float>(place[2]));
    if (!shown) return shoulders();
    for (uint32_t id = 0; id < static_cast<uint32_t>(Oot3dVrBody::kBoneCount); ++id)
        if (id != static_cast<uint32_t>(Oot3dVrBody::kForearmL) && id != static_cast<uint32_t>(Oot3dVrBody::kHandL) &&
            id != static_cast<uint32_t>(Oot3dVrBody::kForearmR) && id != static_cast<uint32_t>(Oot3dVrBody::kHandR))
            (void)WriteMatrix(memory, bones + id * 0x30U, pose[id]);
    return {true, wantArms};
}

bool gPausedNow = false;   // The game is paused, as last seen at his draw: no boots body then
bool KeepVisible(bool child, uint32_t id) {
    if (FeetShown() && !gPausedNow && id == (child ? 24U : 45U)) return true;
    // Tests: TRIAEVUM_VR_TEST_KEEP="id,id,..." keeps those meshes too.
    static const uint64_t extra = [] {
        uint64_t mask = 0U;
        if (const char* text = std::getenv("TRIAEVUM_VR_TEST_KEEP"))
            for (const char* at = text; at != nullptr && *at != 0; at = std::strchr(at, ','), at = at != nullptr ? at + 1 : at)
                mask |= uint64_t{1} << (std::strtoul(at, nullptr, 10) & 63U);
        return mask;
    }();
    if (((extra >> (id & 63U)) & 1U) != 0U) return true;
    if (child) return id <= 8U || (id >= 16U && id <= 19U) || id == 22U || id == 23U;
    switch (id) {
    // The boots worn, seen at his feet when looking down: the Iron Boots 35 and 36, the Hover Boots 15 and 22, each
    // shown by the game only while worn. The Kokiri Boots are part of his body's one mesh, 0 / 2, and are not shown
    // separately.
    case 15: case 22: case 35: case 36:
    case 13: case 14: case 16: case 20: case 21: case 23: case 24: case 25: case 27: case 29: case 30: case 32:
    case 33: case 34: case 37: case 38: case 39: case 40: case 41: case 43:
        return true;
    default:
        return false;
    }
}

void Trace2(const char* text, uint32_t a, uint32_t b) {
    static const bool trace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
    if (trace) std::fprintf(stderr, "TRIAEVUM_VR %s %u %u\n", text, a, b);
}

} // namespace

// Majora's Mask VR's physical bow (its BowDraw) for the bow and the slingshot. It is in hand from the wheel (a tap of
// its button takes it out: no arrow, Link walks). Grabbing the string with the dominant trigger within 18 cm of its
// rest readies it as while Z-targeting (the game's Z and the button held: an arrow is nocked, Link stands). Drawing it
// back along the bow (10 cm at least, full at 45) and letting go shoots it, faster the further it was drawn (EnArrow's
// 150 x (0.35 + 0.65 x the draw)). Let go short (or with another item taken), it is put away with its button still held
// (the arrow with it, nothing shot) and taken out again empty.
enum class BowPhase { Idle, TakeOut, Drawing, Firing, Cancel };
struct BowPhysics {
    mmvr::BowDraw Draw;
    BowPhase Phase = BowPhase::Idle;
    bool Owns = false, Hold = false, WantZ = false, FullFelt = false, StowRequested = false, Released = false;
    int Slot = -1;
    double PhaseUntil = -1.0, NextTakeOut = -1.0;
    double Start = 0.0;        // The traces' time origin
    float Power = -1.0F;       // the last shot's draw, for its speed
    double PowerTime = -1.0;
};
BowPhysics gBow;

// The boomerang's throw: the dominant hand's motion as its trigger lets go (its line, in the world; thrown between
// frames, ApplyVrThrow).
struct BoomerangThrow {
    bool TriggerHeld = false;
    float Direction[3] = {};
    float Speed = 0.0F;   // The hand's speed, metres a second (traces)
    double Time = -1.0;   // When it was asked for
};
BoomerangThrow gBoomerang;
BoomerangThrow gNut;   // a Deku Nut's throw, the same way (its line and when it was asked for)

// What a hand lets go of (a bomb or a Bombchu from the wheel, anything lifted): let go between frames by the game's own
// release, at once, not by a button and Link's throw or put-down first (ApplyVrThrow).
struct HandRelease {
    uint32_t Actor = 0U;       // Link's held actor
    float Velocity[3] = {};    // the hand's throw, world units a second (nothing: a drop)
    float Speed = 0.0F;        // The same in metres a second
    int Hand = -1;
    bool Chu = false;          // a Bombchu put down on the floor (gChu: where and which way)
    double At = -1.0;
};
HandRelease gRelease;

// A bomb thrown by hand and in its first flight: it falls as a real thing would at the player's scale
// (Settings::ThrowGravity), until it touches the ground or a wall.
struct ThrownFlight {
    uint32_t Actor = 0U;
    double Until = -1.0;
};
ThrownFlight gFlight;

// Anything else Link lifted, thrown or dropped by hand and in its first flight: it follows the hand's throw under a
// real fall, as a bomb does (HandFlightStep), until it touches the ground, a wall, a ceiling or water.
struct HandFlight {
    uint32_t Actor = 0U;
    uint32_t Id = 0U;
    float Start[3] = {};      // where it left the hand (the world)
    float Velocity[3] = {};   // the throw, world units a second
    int Updates = 0;          // its own updates since
    double Until = -1.0;
};
HandFlight gHandFlight;

// The sword's charge as the game shows it: the game's magic spin actor (EnMThunder, 0x57) is spawned when the
// charge begins, in its charging state. It draws the glow on the blade and the sparkles and plays the hum from Link's
// own charge (stateFlags1 0x1000 "charging", the amount at player+0x2240). It is never told to spin.
// Link is never in the game's charge action in VR, and his update clears the charging bit each time, so both are
// written as his action returns (kPlayerActionReturn).
struct SpinGlow {
    bool Active = false;    // charging: the bit and the amount kept on Link
    bool Spawn = false;     // the actor to spawn (VrTakeSpinCharge)
    bool Dirty = false;     // Link's charge amount was written here: back to 0 when done (the bow's string shares it)
    float Charge = 0.0F;    // The game's amount for this charge (0..1: glow from 0.1, the great spin from 0.85)
    float Written = 0.0F;
    int Sword = 0;
} gSpinGlow;

// Bombs, Deku Nuts and Bombchus thrown by hand (the boomerang's way: the trigger held, a throw, let go).
struct Throwables {
    bool Owns = false, Hold = false, TriggerHeld = false;
    int Slot = -1;
    uint8_t Item = 0xFFU;
    double TapUntil = -1.0, DeferUntil = -1.0;
    float Velocity[3] = {};    // the throw, world units a second
    float Speed = 0.0F;        // The same in metres a second
    uint32_t Carried = 0U;     // the bomb or Bombchu in hand (EnBom / EnBomChu with Link its parent)
    bool InHand = false;       // ... and Link holds it now (UpdateThrowables)
    bool ShoulderPress = false;   // the trigger pressed with the hand over the shoulder: the draw's, not a take-out
};
Throwables gThrow;
int gBowlingSlot = -1;   // In a bowling round, the slot the trigger uses whatever is chosen on the wheel (UpdateThrowables)

// The Bombchu put down by hand: the floor below the hand (VrSetBombchuPlace), and the one let go.
struct BombchuPlace {
    bool Valid = false, Felt = false;
    float Point[3] = {};
    double Time = -1.0;
    // Let go: where it runs from and its heading; stage 1 the game's release, 2 moved there.
    uint32_t Chu = 0U;
    int Stage = 0;
    float Start[3] = {};
    int16_t Yaw = 0;
    double When = -1.0;
};
BombchuPlace gChu;
uint32_t gChuTraced = 0U;   // Tests: the Bombchu last put down, and how many of its updates are still traced
int gChuTraceLeft = 0;

// Lifting by hand: an empty hand's trigger at a pot, a rock, a bomb flower, a crate, a cucco or a bush lifts it (Link
// turned to it, the game's own lift with A: it is held between his hands, which are the controllers). Letting that
// trigger go during a throw throws it (A, then the hand's velocity on it).
struct CarryByHand {
    int Hand = -1;               // the hand holding it (its trigger)
    uint32_t Target = 0U;        // being lifted
    uint32_t Carried = 0U;       // held (Link's heldActor)
    double TapFrom = -1.0, TapUntil = -1.0, LiftUntil = -1.0;
    bool TriggerHeld[2] = {};
    uint32_t Thrown = 0U;        // let go of, for its throw
    float Velocity[3] = {};
    double ThrowTime = -1.0;
};
CarryByHand gCarry;
// The trigger as the game's A where A would lift or grab (the game's own tests decide): the Pick up the game offers
// (Link's interact actor +0x12B0 with no item to get, +0x12AC 0), and the push/pull grab of a block's face (Link's
// stateFlags2 bit 0, set by the game's wall interaction at 0x15FD74 while he faces a pushable wall: then A held grabs,
// as the game's Golden Gauntlets pillar is lifted). From any side: Link is turned to the thing the hand reaches (his
// shape yaw, as the game's own approach would leave him) until the game offers it.
struct GrabByTrigger {
    int Hand = -1;               // the hand whose trigger it is
    bool Native = false;         // the target is lifted by the game's lift (A) once the game offers it
    bool Tapped = false;         // ... and A has been tapped for it
    bool Wall = false;           // turned to a pushable wall's face, waiting for the game's grab
    double WallUntil = -1.0;
    bool HoldA = false;          // A held for the game's grab while the trigger is
    uint32_t OfferSeen = 0U;     // traces: the last offer told
};
GrabByTrigger gGrab;
std::atomic<bool> gGrabHoldA{false};
std::atomic<bool> gGrabNear{false};
// The object to put in Link's hands at once (ApplyVrCarryAttach, between frames), and until when.
uint32_t gCarryAttach = 0U;
double gCarryAttachUntil = -1.0;

uint32_t gFlags1 = 0U, gFlags2 = 0U;   // Link's stateFlags1 and 2 (the game thread's latest)
// Princess Ruto in Link's arms (the game's carry: stateFlags1 0x800, his held actor +0x1224 is 0x00A1), and the door in
// front of him (his door type +0x12A4: 0 none, 1 a hinged door, 2 a sliding one), as of the game thread's latest frame
std::atomic<bool> gRutoCarried{false};
std::atomic<uint8_t> gDoorType{0U};

// Majora's Mask VR's blocked swing (VrSetSwordBlocked, between frames): a wall between the head and the blade's base
// (the sword hand is held at its last pose clear of it, up to 20 cm), or the base further than 1.1 m from the head.
bool gSwordWalled = false, gSwordFar = false;
// The sword stopped: the blade is in a wall (VrSetSwordWall), and until when it is held where a blow bounced off a
// shield or armour (the game's AT_BOUNCED on the sword's colliders).
bool gSwordInWall = false;
double gSwordStopUntil = -1.0;
// The physical sword: the drawn sword cannot pass through walls or the player's own shield. It keeps its last clear
// pose (place and turn) while the controller's blade is in a wall or the shield in the other hand, and a blow that
// strikes something hard is knocked back against its travel, then eased back to the hand over about a third of a
// second. The knock is a rebound off hard things only - by the hand's speed and the surface's angle, up to a maximum,
// shown as a turn of the blade about the grip - with the game's own clink and sparks. Flesh is a felt hit with no
// rebound (SwordFeel).
bool gSwordInShield = false;
bool gSwordInBody = false;
struct BodyCylinder;
// The bodies the blade meets, so that the sword does not pass through enemies: the game's own body colliders this frame
// - the collision context's OC list (play + 0x5C78, the layout of the N64 game's: its count +0x1C4, 50 colliders from
// +0x1C8), their cylinders (shape 1: radius +0x40, height +0x42, y shift +0x44, the place +0x46, whole units) - not
// Link's, not what he carries.
double Now();

struct BodyCylinder {
    uint32_t Actor = 0U;
    float X = 0.0F, Z = 0.0F, Bottom = 0.0F, Top = 0.0F, Radius = 0.0F;
};
std::vector<BodyCylinder> gBodies;      // This frame's bodies (the sword hand's placement reads them)
float gShieldQuad[4][3] = {};           // The quad of the shield in the other hand (the last frame's)
bool gShieldQuadValid = false;
bool gBodiesPassable = false;           // A swing's window is open: bodies let the blade in (the game's hit is made there)
// The bodies the blade is in now, having gone in while they let it (a swing; a target hit and not yet left): they stay
// open to it until it has come out. They never turn solid again mid-swing with the blade inside, which would shove the
// drawn sword out sideways for the hand to pull it back in. A body the blow bounced off is not among them: that one is
// hard.
std::vector<uint32_t> gBladeInside;
bool SwordContactHolds(uint32_t actor);
bool SwordContactHard(uint32_t actor);
bool BodyLetsBladeIn(uint32_t actor) {
    if (SwordContactHard(actor)) return false;
    return gBodiesPassable || SwordContactHolds(actor) ||
           std::find(gBladeInside.begin(), gBladeInside.end(), actor) != gBladeInside.end();
}

void CacheBodies(oot3d::recomp::a32::MemoryBus& memory, uint32_t play, uint32_t player) {
    constexpr uint32_t kContext = 0x5C78U, kOcCount = 0x1C0U, kOcList = 0x1C4U;   // The 3DS's context: these lie 4 bytes before the N64 layout's
    gBodies.clear();
    int32_t count = 0;
    if (play == 0U || !memory.Read32(play + kContext + kOcCount, reinterpret_cast<uint32_t*>(&count))) return;
    static double toldAt = -100.0;
    static int toldCount = -1;
    const bool tell = (count != toldCount && Now() - toldAt > 5.0) || toldCount < 0;
    if (count <= 0 || count > 50) {
        if (tell) {
            toldAt = Now(), toldCount = count;
            std::fprintf(stderr, "TRIAEVUM_VR bodies for the sword: the OC list's count reads %d (none used)\n", count);
            static const bool probe = std::getenv("TRIAEVUM_VR_BODY_PROBE") != nullptr;
            if (probe) {
                // Tests: the context's words, to find its lists.
                for (uint32_t at = 0U; at < 0x600U; at += 4U) {
                    uint32_t word = 0U;
                    (void)memory.Read32(play + kContext + at, &word);
                    if (word != 0U) std::fprintf(stderr, "TRIAEVUM_VR ctx+0x%03X = 0x%08X\n", at, word);
                }
            }
        }
        return;
    }
    uint32_t carried = 0U;
    (void)memory.Read32(player + 0x1224U, &carried);   // Link's heldActor
    for (int32_t index = 0; index < count; ++index) {
        uint32_t collider = 0U, actor = 0U;
        uint8_t shape = 0xFFU;
        if (!memory.Read32(play + kContext + kOcList + static_cast<uint32_t>(index) * 4U, &collider) || collider == 0U ||
            !memory.Read32(collider, &actor) || actor == player || actor == 0U || actor == carried ||
            !memory.Read8(collider + 0x15U, &shape) || shape != 1U)
            continue;
        // The 3DS's cylinder is in floats: radius +0x40, height +0x44, y shift +0x48, the place +0x4C.
        float dim[6] = {};
        bool read = true;
        for (int i = 0; i < 6 && read; ++i) {
            uint32_t word = 0U;
            read = memory.Read32(collider + 0x40U + static_cast<uint32_t>(i) * 4U, &word);
            dim[i] = std::bit_cast<float>(word);
            read = read && std::isfinite(dim[i]);
        }
        if (!read) continue;
        BodyCylinder body;
        body.Actor = actor;
        body.Radius = dim[0];
        const float height = dim[1];
        body.Bottom = dim[4] + dim[2];
        body.Top = body.Bottom + height;
        body.X = dim[3];
        body.Z = dim[5];
        if (body.Radius <= 0.0F || height <= 0.0F || body.Radius > 2000.0F) continue;
        gBodies.push_back(body);
    }
    if (tell) {
        toldAt = Now(), toldCount = count;
        if (gBodies.empty()) {
            std::fprintf(stderr, "TRIAEVUM_VR bodies for the sword: %d colliders in the OC list, no cylinders\n", count);
            static const bool probe = std::getenv("TRIAEVUM_VR_BODY_PROBE") != nullptr;
            for (int32_t index = 0; probe && index < std::min(count, 4); ++index) {
                // Tests: a few colliders' first words, to find their shape and size.
                uint32_t collider = 0U;
                (void)memory.Read32(play + kContext + kOcList + static_cast<uint32_t>(index) * 4U, &collider);
                std::fprintf(stderr, "TRIAEVUM_VR collider %d at 0x%08X:", index, collider);
                for (uint32_t at = 0U; at < 0x60U; at += 4U) {
                    uint32_t word = 0U;
                    (void)memory.Read32(collider + at, &word);
                    std::fprintf(stderr, " %08X", word);
                }
                std::fprintf(stderr, "\n");
            }
        } else {
            const auto& b = gBodies.front();
            uint16_t id = 0U;
            (void)memory.Read16(b.Actor, &id);
            std::fprintf(stderr, "TRIAEVUM_VR bodies for the sword: %d colliders in the OC list, %zu cylinders; the first actor 0x%04X, "
                                 "radius %.0f, %.0f to %.0f high, at %.0f %.0f\n",
                         count, gBodies.size(), id, b.Radius, b.Bottom, b.Top, b.X, b.Z);
        }
    }
}

// The blade (base -> tip) through a body. push: the level push that puts its deepest point just outside (world units).
bool BladeHitsBody(const float base[3], const float tip[3], float push[3]) {
    float deepest = 0.0F;
    bool hit = false;
    push[0] = push[1] = push[2] = 0.0F;
    const float margin = 0.015F * std::max(1.0F, Fast::Vr::UnitsPerMetre());
    for (const auto& body : gBodies) {
        if (BodyLetsBladeIn(body.Actor)) continue;
        for (int step = 0; step <= 10; ++step) {
            const float t = static_cast<float>(step) / 10.0F;
            const float p[3] = {base[0] + (tip[0] - base[0]) * t, base[1] + (tip[1] - base[1]) * t, base[2] + (tip[2] - base[2]) * t};
            if (p[1] < body.Bottom || p[1] > body.Top) continue;
            const float dx = p[0] - body.X, dz = p[2] - body.Z;
            const float distance = std::sqrt(dx * dx + dz * dz);
            if (distance >= body.Radius) continue;
            hit = true;
            const float depth = body.Radius + margin - distance;
            if (depth > deepest) {
                deepest = depth;
                const float nx = distance > 0.001F ? dx / distance : 1.0F, nz = distance > 0.001F ? dz / distance : 0.0F;
                push[0] = nx * depth, push[2] = nz * depth;
            }
        }
    }
    return hit;
}

bool BladeHitsShield(const float base[3], const float tip[3]) {
    if (!gShieldQuadValid) return false;
    const auto crosses = [&](const float* a, const float* b, const float* cc) {
        // Moller-Trumbore, for the segment base -> tip.
        float e1[3], e2[3], dir[3], p[3], s[3], qv[3];
        for (int i = 0; i < 3; ++i) e1[i] = b[i] - a[i], e2[i] = cc[i] - a[i], dir[i] = tip[i] - base[i];
        p[0] = dir[1] * e2[2] - dir[2] * e2[1], p[1] = dir[2] * e2[0] - dir[0] * e2[2], p[2] = dir[0] * e2[1] - dir[1] * e2[0];
        const float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
        if (std::fabs(det) < 1e-6F) return false;
        for (int i = 0; i < 3; ++i) s[i] = base[i] - a[i];
        const float u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) / det;
        if (u < 0.0F || u > 1.0F) return false;
        qv[0] = s[1] * e1[2] - s[2] * e1[1], qv[1] = s[2] * e1[0] - s[0] * e1[2], qv[2] = s[0] * e1[1] - s[1] * e1[0];
        const float v = (dir[0] * qv[0] + dir[1] * qv[1] + dir[2] * qv[2]) / det;
        if (v < 0.0F || u + v > 1.0F) return false;
        const float t = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) / det;
        return t >= 0.0F && t <= 1.0F;
    };
    return crosses(gShieldQuad[0], gShieldQuad[1], gShieldQuad[3]) || crosses(gShieldQuad[0], gShieldQuad[3], gShieldQuad[2]);
}

// The sword's solved place (VrSolveSword, each frame in the camera's update): the drawn sword's offset from the
// controller's (world units; its turn is always the controller's).
float gSwordOffset[3] = {};
bool gSwordOffsetShieldOnly = true;   // gSwordOffset is none, or only the shift that keeps it off the shield (VrSolveSword)
float gLastBladeBase[3] = {};
bool gHaveLastBlade = false;
double gSolvedAt = -1.0, gBlockedSince = -1.0, gLooseUntil = -1.0;
bool gSwordGhost = false;   // Let go (too far behind, or held too long): it passes through, until the controller's blade is clear

// ---------------------------------------------------------------------------------------------------------------
// Feel. The blade stops at hard surfaces and bounces off them (walls, props, shields, an enemy's guard); flesh is a
// felt hit only, with no rebound.
// - Rebound, off hard things only: sized by the hand's speed (its peak in the swing, with the tip's share - the swing
// gate's own measure) times how square the blow was (the blade's travel against the surface's facing: a square blow
// comes straight back off it, a glancing one hardly leaves it and skids on with the hand). It is shown as a turn of the
// blade about the grip - the tip moves, the fist hardly - `DegPerSpeed` degrees for each m/s, at most `MaxDeg`; only
// the part of the kick along the blade itself (a stab) is a shift back, `CmPerSpeed` cm for each m/s, at most `MaxCm`.
// Out in 15 ms, back within 0.3 s. The surface's facing: a wall's own (its polygon's normal, the one blade line test a
// frame); the face of the shield in the other hand; for an enemy's shield or guard (the game's bounce flag) the
// direction from the target's middle to the blade.
// - Clink and sparks: at a wall the game's own, by the surface's material, as its sword-against-scenery code (0x2B9C64)
// makes them: a wooden surface its chips and knock, a soft one (vines) the soft thud and its sparks, anything else the
// hard clink and its sparks; none on the surface kind the game makes none on. The sound is one game call and the sparks
// the next frame's (one call a frame, between frames: VrTakeSwordClink, made in oot3d_vr_camera.cpp's sword block). The
// shield in the other hand has its own ring and sparks (wood: chips). Enemy shields and guards need nothing here: the
// game's collision pass (CollisionCheck_HitEffects 0x31A604) makes their sparks and sound itself when the sword's quads
// hit something hard. A wall is struck by a swing (its window open) or by a blade whose tip comes at it at `ClinkSpeed`
// m/s or more.
// - Haptics: a 10 ms tick at once; then, a moment later, a pulse - off hard things sized by the hand's speed, on flesh
// by the swing's strength (0.10 / 0.18 / 0.28 s for a flick, a swing, a full blow, times `HitPulse`).
// - The wall pivot: a blade that got into the known surface by a turn of the wrist - the hand still in front of it - is
// turned back about the grip until its tip lies on the surface (a centimetre off it). It is exactly the controller's
// pose again as soon as the blade is clear: nothing is added in free air.
// Environment switches (read once):
//   TRIAEVUM_VR_SWORD_REBOUND="<deg per m/s>,<max deg>,<cm per m/s>,<max cm>"   default 5,15,1.2,4
//   TRIAEVUM_VR_SWORD_PIVOT=0          no turn at walls (the blade passes when turned in)
//   TRIAEVUM_VR_SWORD_CLINK=0          no clink or sparks from VR
//   TRIAEVUM_VR_SWORD_CLINK_SPEED=<m/s> the tip's speed at a wall that clinks without a swing (default 1.5)
//   TRIAEVUM_VR_SWORD_HIT_PULSE=<x>    the flesh pulse's length, times this (default 1; 0: the tick only)
struct FeelRules {
    float DegPerSpeed = 5.0F, MaxDeg = 15.0F, CmPerSpeed = 1.2F, MaxCm = 4.0F;
    bool Pivot = true, Clink = true;
    float ClinkSpeed = 1.5F, HitPulse = 1.0F;
};
const FeelRules& FeelRulesNow() {
    static const FeelRules rules = [] {
        FeelRules r;
        if (const char* v = std::getenv("TRIAEVUM_VR_SWORD_REBOUND"))
            (void)std::sscanf(v, "%f,%f,%f,%f", &r.DegPerSpeed, &r.MaxDeg, &r.CmPerSpeed, &r.MaxCm);
        if (const char* v = std::getenv("TRIAEVUM_VR_SWORD_PIVOT")) r.Pivot = v[0] != '0';
        if (const char* v = std::getenv("TRIAEVUM_VR_SWORD_CLINK")) r.Clink = v[0] != '0';
        if (const char* v = std::getenv("TRIAEVUM_VR_SWORD_CLINK_SPEED")) r.ClinkSpeed = std::clamp(std::strtof(v, nullptr), 0.0F, 20.0F);
        if (const char* v = std::getenv("TRIAEVUM_VR_SWORD_HIT_PULSE")) r.HitPulse = std::clamp(std::strtof(v, nullptr), 0.0F, 3.0F);
        r.MaxDeg = std::clamp(r.MaxDeg, 0.0F, 45.0F), r.MaxCm = std::clamp(r.MaxCm, 0.0F, 15.0F);
        return r;
    }();
    return rules;
}
// The drawn sword's turn about the grip (world, a quaternion; none in free air): the solver's pivot at a wall.
float gSwordTurn[4] = {0.0F, 0.0F, 0.0F, 1.0F};
bool gSwordTurned = false;
VrSwordWall gSwordWall;            // The level's surface the blade met this frame (VrSetSwordWall)
uint8_t gShieldKind = 0U;          // the shield held (RegisterShield: 1 the Deku Shield, wood)
std::deque<VrSwordClink> gSwordClinks;   // the game's effects asked for, one a frame (VrTakeSwordClink)
struct HapticFollow {
    double At = -1.0;
    int Hand = 0;
    float Strength = 0.0F, Seconds = 0.0F;
    bool GuardEcho = false;
};
HapticFollow gHapticFollow;        // the pulse after a hit's tick (PumpSwordHaptics)

struct SwordRebound {
    double Start = -1.0;
    float Offset[3] = {};   // world units, at its fullest
    float Axis[3] = {};     // the turn about the grip (world), and its angle at its fullest, radians
    float Angle = 0.0F;
};
SwordRebound gRebound;
void StartSwordRebound(const float* normal, bool swing);
bool SwordReboundNow(float offset[3], float turn[4]);
void SwordStruck(const char* what, const float* normal, const float* point, int material);
void SwordHitFelt(bool hard);

// A process override takes precedence over the active file. Only
// the exact value 1 enables a supplied override.
int CombatOverride(const char* name) {
    const char* value = std::getenv(name);
    return value ? (value[0] == '1' && value[1] == 0 ? 1 : 0) : -1;
}

bool ContactHapticsEnabled() {
    static const int forced = CombatOverride("TRIAEVUM_VR_CONTACT_HAPTICS");
    return forced < 0 ? Fast::Vr::CurrentSettings().ContactHaptics : forced == 1;
}

// Only confirmed sword contacts use the alternate pattern. Walls,
// the shield hand and the original rebound stay native.
void SwordContactFelt(bool hard, uint8_t action) {
    if (action < 3U || action > 5U || !ContactHapticsEnabled()) return SwordHitFelt(hard);
    const int hand = Fast::Vr::DominantHand();
    gHapticFollow = {};
    if (hard) {
        // The backend merges requests within a frame. Keep the two taps apart.
        Fast::Vr::HapticPulse(hand, 1.0F, 0.024F);
        gHapticFollow = {Now() + 0.085, hand, 0.72F, 0.028F, true};
    } else {
        const int force = std::clamp(gCombat.Force, 0, 2);
        const float duration = (0.070F + 0.025F * force) * FeelRulesNow().HitPulse;
        Fast::Vr::HapticPulse(hand, 0.40F + 0.15F * force, std::max(0.010F, duration));
    }
    Trace("TRIAEVUM_VR sword contact feedback: swing %u hand %d %s\n", gCombat.State.Serial, hand,
          hard ? "guard double" : "hit single");
}
bool BladeTravel(float velocity[3], float along[3]);
void PumpSwordHaptics();
// ---------------------------------------------------------------------------------------------------------------

// Climbing by hand (Majora's Mask VR's trigger climbing, through the game's own ladder, vine and ledge climb): a
// trigger held is a grab; the grabbing hands' motion, against the body, is the stick (a pull down climbs up, sideways
// moves the other way), held a moment between pulls.
struct ClimbByHand {
    bool Active = false, Grabbed[2] = {};
    float Stick[2] = {};
    double HoldUntil = -1.0;
    bool EverGrabbed = false;   // a hand has held on since the climb began
    double DropAt = -1.0;       // both let go: off the wall then (the game's A)
};
ClimbByHand gClimb;
// A climb is started by a hand's grab (ApplyVrClimbGrab, between frames): what each hand reaches, a ladder or vine wall
// poly, and the trigger's edge.
struct ClimbReach {
    bool Valid = false;
    uint32_t Poly = 0U, Flags = 0U;
    uint8_t BgId = 0U;
    float Normal[3] = {}, Plane = 0.0F, Distance = 0.0F;
    double Time = -1.0;
};
ClimbReach gClimbReach[2];
// A ladder, its top or a vine Link walks into (the game's own climb start, declined): its wall, since when and when
// last (ApplyVrClimbGrab starts the climb itself if no hand does).
struct ClimbWalkIn {
    uint32_t Poly = 0U, Flags = 0U;
    uint8_t BgId = 0U;
    double Since = -1.0, Last = -1.0;
};
ClimbWalkIn gWalkIn;
bool gClimbArmed[2] = {};
unsigned gClimbRay[2] = {};
double gClimbTapUntil = -1.0;

// Diving where the head looks; an empty bottle's swing; the sword over the shoulder.
double gDiveTapUntil = -1.0, gDiveNext = -1.0;
struct BottleSwing {
    int CatchSlot = -1;
    unsigned CatchPick = 0;
    bool Owns = false, ShowGlass = false;
    bool ByTrigger = false;   // Filled, and used by the item trigger (vr.cfg bottle_trigger)
    int Slot = -1;
    double TapUntil = -1.0, Next = -1.0;
};
BottleSwing gBottle;
bool gAtShoulder = false, gShoulderTrigger = false;
// The sword drawn from the shoulder over something else in hand: that is put away first, then the sword is drawn
// (UpdateShoulder).
struct SwordDraw {
    bool Pending = false, Emptied = false;
    bool LetGo = false;   // a lit bomb or Bombchu being let go first; the wheel's choice cleared once it has
    double Since = 0.0;
    uint32_t Player = 0U;
} gSwordDraw;
// Keep the requested item separate from gHolsterBow until the native
// empty-hands operation (which stows the current bow) has finished.
struct BowDraw {
    bool Pending = false, LetGo = false;
    uint8_t Item = 0U;
    double Since = 0.0;
    uint32_t Player = 0U;
} gBowDraw;
bool gLinkChild = false;      // Link is a child, as last seen in first person (UpdateShoulder)
bool gOffAtShoulder = false;   // the bow hand over its own shoulder, where its trigger is the bow's (UpdateShoulder)
// The bow (adult: 0x03) or the slingshot (child: 0x06) taken from over the other shoulder (UpdateShoulder): in hand
// with no item wheel slot (kHolsterSlot, no button), taken out by the game's own use of it (Player_UseItem,
// gHolsterUse) until the wheel chooses something or it is put away.
constexpr int kHolsterSlot = 4;
constexpr int kGallerySlot = 5;  // The gallery equips Link itself, with no wheel button.
constexpr uint32_t kGalleryStatus = 0x5C74U;
// The Bombchu Bowling Alley. In a paid round the game gives a Bombchu for whichever item button is pressed, whatever is
// on it (0x2C3970). Items I and II are read from the lower screen's HUD, which is off there: X or Y it has to be.
constexpr int kBowlingScene = 0x4B;
constexpr uint32_t kBowlingStatus = 0x5C75U;
constexpr int kBowlingSlot = 0;   // The slot whose button is pressed (X)

// The paid child gallery uses action 8 even with the slingshot mesh.
// Match the game's age-based seed selection for the hand pose and draw.
bool UsesSlingBand(uint8_t held, int slot) {
    return held == 15U || (slot == kGallerySlot && held == 8U && gLinkChild);
}

// The gallery stores one more than the number of shots left. Player's
// release (0x3362FC) decrements it and changes 1 to -15 on the final shot.
int GalleryShots(oot3d::recomp::a32::MemoryBus& memory, uint32_t play) {
    uint8_t status = 0U;
    if (!play || VrCurrentScene(memory) != 0x42 || !memory.Read8(play + kGalleryStatus, &status)) return 0;
    return std::max(0, static_cast<int>(static_cast<int8_t>(status)) - 1);
}
// The Bombchus of a paid bowling round still to be taken out; -1 once the last one has been, 0 with no round on.
int BowlingRound(oot3d::recomp::a32::MemoryBus& memory) {
    uint32_t play = 0U;
    uint8_t status = 0U;
    if (VrCurrentScene(memory) != kBowlingScene || !memory.Read32(0x005043E0U, &play) || play == 0U ||
        !memory.Read8(play + kBowlingStatus, &status))
        return 0;
    return static_cast<int8_t>(status);
}
constexpr float kArrowBeside = 2.5F;     // The arrow's line beside the bow, world units (BowAim)
// The adult bow's string (link_v2.cmb mesh 107, on bone 23): its bend vertex in the bone's frame (its ends at x +-1483,
// y 0).
constexpr float kStringBendX = 707.588F, kStringBendY = -1032.4401F;
constexpr float kArrowNockBehind = 10.0F;
// The front of the arrow's feathers (its vanes' start) behind its origin, world units (arrow_model.cmb: -440 model
// units at the game's 0.01): the bowstring crosses the arrow there, not at the nock, with the hand and the arrow where
// they are.
constexpr float kArrowFeathersBehind = 4.40F;
// Held, the arrow is lengthened along itself by about the full draw (21.97) over its nock-to-arrowhead-base length
// (19.10), so that the head's base rests on the bow's grip at the full draw.
constexpr float kArrowLength = 1.25F;   // The held arrow's lengthening along itself
uint8_t gHolsterBow = 0U, gHolsterUse = 0xFFU;
int gHolsterTries = 0;

bool Carriable(uint16_t id) {
    switch (id) {
    case 0x0111U: case 0x014EU: case 0x004CU: case 0x0019U: case 0x0110U: case 0x0125U: case 0x0010U:
        return true;   // Pots, rocks, bomb flowers, cuccos, small crates, bushes (not the big crates), bombs
    default:
        return false;
    }
}

// The game's Z-targeting for the aimed items (VrZPress): the game thread's latest view of it.
struct ZEmulation {
    bool Ours = false;           // Turned on here for an item (the Switch option: to be turned off)
    double PulseUntil = -1.0, NextPulse = -1.0;
    double WantUntil = -1.0;     // wanted a moment longer (a hookshot fires as its button lets go)
};
ZEmulation gZ;
bool gTargeting = false, gZHold = false;
// Link's speed (actor speedXZ +0x6C), the game thread's latest.
float gLinkSpeed = 0.0F;
constexpr uint32_t kPlayerReleaseProjectile = 0x00336288U;
bool gHookInHand = false;   // a hookshot out with its hook in hand (heldActor), not fired
bool gHookFire = false;     // its trigger pressed: fire it (ApplyVrBowArrow, between frames)
uint8_t gSlotItems[4] = {0xFFU, 0xFFU, 0xFFU, 0xFFU};
bool gSlotOff[4] = {};      // the game has that slot's button off here (its state 0xFF at 0x588EC8)
uint8_t gHeldAction = 0U;

// One charge belongs to the first sword contact in AT order. The later damage
// pass walks receivers in a different order and can visit several body parts.
struct ChargedStrike {
    uint32_t Receiver = 0, Element = 0;
    int Tier = 0;
    void ClearHit() { Receiver = Element = 0; Tier = 0; }
    int HeldTier() const {
        const auto& spin = gCombat.Spin;
        return !spin.held ? 0 : spin.charge >= 0.99F ? 2 : spin.charge >= 0.33F ? 1 : 0;
    }
    void Cancel() {
        gCombat.Spin.Reset();   // Requires a release before the next press.
        gCombat.State.SpinCharge = 0.0F;
        gCombat.ChargeFelt = 0;
        gSpinGlow.Active = gSpinGlow.Spawn = false;
    }
} gStrike;

// Carry the rounding error in quarters of a point for each living target.
// The native damage field is a byte. Round cumulative damage to nearest.
struct ChargeRemainder {
    uint16_t Id = 0;
    uint8_t Health = 0;
    int Quarters = 0;
};
std::map<uint32_t, ChargeRemainder> gChargeRemainders;

bool SpendChargeMagic(oot3d::recomp::a32::MemoryBus& memory) {
    // EnMThunder reserves its cost in state 4. Commit that reservation just
    // as its release does, without setting the spin flag or creating a ring.
    constexpr uint32_t magicState = 0x00587958U + 0x1580U;
    uint16_t status = 0;
    if (!gSpinGlow.Active || !memory.Read16(magicState, &status) || status != 4U) return false;
    uint32_t play = 0, actor = 0;
    if (!memory.Read32(0x005043E0U, &play) || !play || !memory.Read32(play + 0x20D4U, &actor)) return false;
    for (int guard = 0; actor && guard < 64; ++guard) {
        uint16_t id = 0;
        uint8_t reserved = 0;
        if (memory.Read16(actor, &id) && id == 0x57U && memory.Read8(actor + 0x236U, &reserved) && reserved)
            return memory.Write16(magicState, 1U);
        if (!memory.Read32(actor + 0x130U, &actor)) break;
    }
    return false;
}

void ChargeContact(oot3d::recomp::a32::GuestState& state, oot3d::recomp::a32::MemoryBus& memory) {
    const int tier = gStrike.HeldTier();
    if (!tier || !gCombat.SwordForced || gHeldAction < 3U || gHeldAction > 5U) return;
    // CollisionCheck_SetATvsAC: r1 is the attacking collider. Only Link's
    // sword quads and the sword sphere set can spend this charge.
    uint32_t player = 0, play = 0;
    if (!memory.Read32(0x005043E0U, &play) || !play || !memory.Read32(play + kPlayPlayer, &player) || !player) return;
    const uint32_t offset = state.r[1] - player;
    if (offset != 0x1368U && offset != 0x13E8U && offset != 0x1468U && offset != 0x14E8U && offset != 0x15E8U) return;
    uint32_t receiver = 0, element = 0;
    if (!memory.Read32(state.r[13], &receiver) || !receiver || !memory.Read32(state.r[13] + 4U, &element) || !element) return;
    const bool paid = SpendChargeMagic(memory);
    gStrike.Cancel();
    gStrike.Receiver = receiver;
    gStrike.Element = element;
    gStrike.Tier = paid ? tier : 0;
    Trace("TRIAEVUM_VR Charge Attack: contact tier %d, magic %d, receiver %08X\n", tier, int(paid), receiver);
}

void ChargeDamage(oot3d::recomp::a32::GuestState& state, oot3d::recomp::a32::MemoryBus& memory) {
    if (!gStrike.Tier || state.r[2] != gStrike.Receiver || state.r[3] != gStrike.Element) return;
    const int tier = gStrike.Tier;
    gStrike.ClearHit();
    // At the join of the direct and table paths s0 is this hit's damage.
    // Leave the effect byte, immunity and any earlier damage untouched.
    uint32_t actor = 0, source = 0, player = 0, play = 0;
    uint8_t flags = 0, hp = 0, prior = 0;
    uint16_t id = 0;
    const float amount = std::bit_cast<float>(state.vfp[0]);
    if (!(amount > 0.0F && amount <= 255.0F) || !memory.Read8(state.r[2] + 0x11U, &flags) || (flags & 4U) ||
        !memory.Read32(state.r[2], &actor) || !actor || !memory.Read16(actor, &id) ||
        !memory.Read8(actor + 0xB7U, &hp) || !memory.Read8(actor + 0xB8U, &prior) ||
        !memory.Read32(state.r[3] + 0x1CU, &source) || !source || !memory.Read32(source, &source) ||
        !memory.Read32(0x005043E0U, &play) || !play || !memory.Read32(play + kPlayPlayer, &player) || source != player) return;
    if (id == 0x113) KnightCharge(actor, tier);
    auto& remainder = gChargeRemainders[actor];
    if (id != remainder.Id || hp > remainder.Health) remainder = {};
    const int quarters = static_cast<int>(amount) * (tier == 2 ? 7 : 5) + remainder.Quarters;
    const int damage = std::min((quarters + 2) / 4, 255 - int(prior));
    remainder = {id, hp, quarters - damage * 4};
    if (!hp || damage + prior >= hp || !remainder.Quarters) gChargeRemainders.erase(actor);
    state.vfp[0] = std::bit_cast<uint32_t>(static_cast<float>(damage));
    std::fprintf(stderr, "TRIAEVUM_VR Charge Attack: tier %d actor %04X damage %.0f -> %d\n", tier, id, double(amount), damage);
}


double Now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------------------------------------------------------
// One hit per target per contact: a swing cuts on through a body, and the hand feels each target once for each
// contact.
// The game's collision pass has no memory: while a swing's window is open the sword's quads are tested against every
// target every frame, so a blade left in a Gossip Stone, a crystal switch or an enemy whose hurt state has ended would
// hit it again and again. Each target the sword hits is therefore remembered (the quads' victim, read with their hit
// flags at Link's update) and cannot be hit again by Link's melee weapon until the real blade has been clear of all its
// shapes for the rule's time (0.2 s) since the hit and a new swing has begun. Other targets are still hit by the same
// swing (the sword's quads take the nearest target that is not remembered: a sweep cuts a row of grass). "Clear" is
// computed here, with no game call: the blade's line (every hand sample since the last look) against the target's own
// shapes as the game lists them that frame, within the margin; a target that lists none (an enemy in its hurt state) by
// its place and the reach its shapes last had.
// The repeat is stopped with no game call and no new hook: just before the game tests its attacks (the block at
// 0x2E4008, the shield's hook) every collider of a remembered target in the "can be hit" list has Link's melee damage
// kinds taken out of what it answers to (its bumper's damage flags: a cylinder's or quad's at +0x20, each sphere's and
// triangle's at its +0x08). The game's own pair tests then pass it over for the sword - and for the sword alone:
// arrows, bombs and the rest carry other kinds - with no hit, no bounce and no spark. The flags are put back at the
// block after the test (0x2E401C; again at Link's update and before the next test, should that block not run). Masking
// the damage kinds rather than the whole collider needs only the two blocks already hooked for the shield.
// TRIAEVUM_VR_SWORD_HOOK_PROBE=1 counts the entries of the per-attack block 0x460588 and of the pair tests, as a
// diagnostic.
// Environment switches (read once):
//   TRIAEVUM_VR_SWORD_ONE_HIT=0        the rule off (a hit every frame - for comparisons)
//   TRIAEVUM_VR_SWORD_CLEAR_S=<s>      how long the blade must have been clear of a target (default 0.2)
//   TRIAEVUM_VR_SWORD_CLEAR_MARGIN=<m> how near its shapes still counts as touching, metres (default 0.05)
bool SegmentHitsTriangle(const float from[3], const float to[3], const float a[3], const float b[3], const float c[3]);
namespace {
struct SwordRules {
    bool OneHit = true;
    double Clear = 0.2;
    float Margin = 0.05F;
};
const SwordRules& Rules() {
    static const SwordRules rules = [] {
        SwordRules r;
        if (const char* v = std::getenv("TRIAEVUM_VR_SWORD_ONE_HIT")) r.OneHit = v[0] != '0';
        if (const char* v = std::getenv("TRIAEVUM_VR_SWORD_CLEAR_S")) r.Clear = std::clamp(std::strtod(v, nullptr), 0.0, 5.0);
        if (const char* v = std::getenv("TRIAEVUM_VR_SWORD_CLEAR_MARGIN"))
            r.Margin = std::clamp(std::strtof(v, nullptr), 0.0F, 1.0F);
        return r;
    }();
    return rules;
}

// Link's melee damage kinds (the game's table 0x53C04C and its spins'): the slashes, spins and jump attacks of the
// three swords, the Deku Stick's, the hammer's swing and jump.
constexpr uint32_t kMeleeDamageKinds = 0x00000002U | 0x00000040U | 0x00000100U | 0x00000200U | 0x00000400U | 0x00400000U |
                                       0x00800000U | 0x01000000U | 0x02000000U | 0x04000000U | 0x08000000U | 0x40000000U;

struct SwordContact {
    uint32_t Actor = 0U;
    uint16_t Id = 0U;
    unsigned Serial = 0U;     // the swing that hit it
    double HitAt = 0.0;       // When it was hit
    double TouchedAt = 0.0;   // the real blade last at its shapes
    double ShapesAt = 0.0;    // its shapes last found in the collision lists
    float Reach = 0.0F;       // the furthest of its shapes from its place, last seen (while it lists none: a hurt enemy)
    bool Hard = false;        // the blow bounced off it (a shield, armour, a guard)
    bool Left = false;        // the blade has been clear of it for the rule's time since the hit
    double TouchedSample = -1.0e30;   // The blade sample's time then (the hand samples' clock)
    bool Pre = false;         // not hit: the blade was at it when a swing's stroke began (that swing cannot strike it)
    bool Fresh = false;       // a swing has begun that may strike it again (looked at once, as each swing begins)
    int Blocked = 0;          // Traces: frames it was kept from the sword
};
std::vector<SwordContact> gSwordContacts;
double gSweepNotBefore = -1.0;   // the blade samples' time of the last blow struck (a bounce, a wall, the shield)
unsigned gPreContactSerial = ~0U;   // the swing whose start was last looked at for things the blade was already at
// TRIAEVUM_VR_SWORD_STROKE_RULE=0 turns the stroke rules off, for comparisons: a swing may then strike what its stroke
// began at or inside, its first shapes sweep back whatever the hand did, and the shapes are the whole sweep.
bool StrokeRule() {
    static const bool on = [] {
        const char* value = std::getenv("TRIAEVUM_VR_SWORD_STROKE_RULE");
        return value == nullptr || value[0] != '0';
    }();
    return on;
}
struct MaskedBumper {
    uint32_t Address = 0U, Value = 0U;
};
std::vector<MaskedBumper> gSwordMasked;
double gContactsCheckedTo = -1.0;   // The blade samples tested so far (their own clock)
unsigned gAttackCheckCalls = 0U, gAttackCheckReturns = 0U;   // Traces: the two blocks seen

SwordContact* FindSwordContact(uint32_t actor) {
    for (auto& contact : gSwordContacts)
        if (contact.Actor == actor) return &contact;
    return nullptr;
}

// Geometry (world units): the least distance between two segments, and from a segment to a triangle.
float Dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
float SegmentSegmentDistance(const float p1[3], const float q1[3], const float p2[3], const float q2[3]) {
    float d1[3], d2[3], r[3];
    for (int i = 0; i < 3; ++i) d1[i] = q1[i] - p1[i], d2[i] = q2[i] - p2[i], r[i] = p1[i] - p2[i];
    const float a = Dot3(d1, d1), e = Dot3(d2, d2), f = Dot3(d2, r);
    float s = 0.0F, t = 0.0F;
    if (a <= 1.0e-9F && e <= 1.0e-9F) {
    } else if (a <= 1.0e-9F) {
        t = std::clamp(f / e, 0.0F, 1.0F);
    } else {
        const float c = Dot3(d1, r);
        if (e <= 1.0e-9F) {
            s = std::clamp(-c / a, 0.0F, 1.0F);
        } else {
            const float b = Dot3(d1, d2), denominator = a * e - b * b;
            if (denominator > 1.0e-9F) s = std::clamp((b * f - c * e) / denominator, 0.0F, 1.0F);
            t = (b * s + f) / e;
            if (t < 0.0F) t = 0.0F, s = std::clamp(-c / a, 0.0F, 1.0F);
            else if (t > 1.0F) t = 1.0F, s = std::clamp((b - c) / a, 0.0F, 1.0F);
        }
    }
    float d[3];
    for (int i = 0; i < 3; ++i) d[i] = (p1[i] + d1[i] * s) - (p2[i] + d2[i] * t);
    return std::sqrt(Dot3(d, d));
}
float PointTriangleDistance(const float p[3], const float a[3], const float b[3], const float c[3]) {
    // Ericson's closest point on a triangle.
    float ab[3], ac[3], ap[3], bp[3], cp[3], closest[3];
    for (int i = 0; i < 3; ++i) ab[i] = b[i] - a[i], ac[i] = c[i] - a[i], ap[i] = p[i] - a[i], bp[i] = p[i] - b[i], cp[i] = p[i] - c[i];
    const float d1 = Dot3(ab, ap), d2 = Dot3(ac, ap), d3 = Dot3(ab, bp), d4 = Dot3(ac, bp), d5 = Dot3(ab, cp), d6 = Dot3(ac, cp);
    const float vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
    if (d1 <= 0.0F && d2 <= 0.0F) {
        for (int i = 0; i < 3; ++i) closest[i] = a[i];
    } else if (d3 >= 0.0F && d4 <= d3) {
        for (int i = 0; i < 3; ++i) closest[i] = b[i];
    } else if (vc <= 0.0F && d1 >= 0.0F && d3 <= 0.0F) {
        const float v = d1 / (d1 - d3);
        for (int i = 0; i < 3; ++i) closest[i] = a[i] + ab[i] * v;
    } else if (d6 >= 0.0F && d5 <= d6) {
        for (int i = 0; i < 3; ++i) closest[i] = c[i];
    } else if (vb <= 0.0F && d2 >= 0.0F && d6 <= 0.0F) {
        const float w = d2 / (d2 - d6);
        for (int i = 0; i < 3; ++i) closest[i] = a[i] + ac[i] * w;
    } else if (va <= 0.0F && (d4 - d3) >= 0.0F && (d5 - d6) >= 0.0F) {
        const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        for (int i = 0; i < 3; ++i) closest[i] = b[i] + (c[i] - b[i]) * w;
    } else {
        const float sum = va + vb + vc;
        const float v = std::fabs(sum) > 1.0e-12F ? vb / sum : 0.0F, w = std::fabs(sum) > 1.0e-12F ? vc / sum : 0.0F;
        for (int i = 0; i < 3; ++i) closest[i] = a[i] + ab[i] * v + ac[i] * w;
    }
    float d[3];
    for (int i = 0; i < 3; ++i) d[i] = p[i] - closest[i];
    return std::sqrt(Dot3(d, d));
}
float SegmentTriangleDistance(const float p[3], const float q[3], const float a[3], const float b[3], const float c[3]) {
    if (SegmentHitsTriangle(p, q, a, b, c)) return 0.0F;
    return std::min({SegmentSegmentDistance(p, q, a, b), SegmentSegmentDistance(p, q, b, c), SegmentSegmentDistance(p, q, c, a),
                     PointTriangleDistance(p, a, b, c), PointTriangleDistance(q, a, b, c)});
}

bool ReadFloats(oot3d::recomp::a32::MemoryBus& memory, uint32_t address, float* out, int count) {
    for (int i = 0; i < count; ++i) {
        uint32_t word = 0U;
        if (!memory.Read32(address + static_cast<uint32_t>(i) * 4U, &word)) return false;
        out[i] = std::bit_cast<float>(word);
        if (!std::isfinite(out[i])) return false;
    }
    return true;
}

// A collider's shapes (the 3DS's layouts, read in the pair tests 0x39F694, 0x3A4960, 0x39FB30, 0x39F910: shape byte
// +0x15 - 0 a set of spheres {count +0x18, elements +0x1C, 0x50 each, the sphere in the world at +0x38: x y z r}, 1 a
// cylinder {radius +0x40, height +0x44, y shift +0x48, place +0x4C}, 2 triangles {count +0x18, elements +0x1C, 0x5C
// each, corners +0x28}, 3 a quad {corners +0x40}): the least distance from the blade (base to tip) to them, and their
// furthest reach from `centre` (the actor's place).
bool ColliderDistance(oot3d::recomp::a32::MemoryBus& memory, uint32_t collider, const float base[3], const float tip[3],
                      const float centre[3], float* distance, float* reach) {
    uint8_t shape = 0xFFU;
    if (!memory.Read8(collider + 0x15U, &shape)) return false;
    const auto reachOf = [&](const float point[3], float radius) {
        const float d[3] = {point[0] - centre[0], point[1] - centre[1], point[2] - centre[2]};
        *reach = std::max(*reach, std::sqrt(Dot3(d, d)) + radius);
    };
    bool any = false;
    if (shape == 1U) {
        float dim[6];
        if (!ReadFloats(memory, collider + 0x40U, dim, 6) || dim[0] <= 0.0F || dim[1] <= 0.0F) return false;
        const float low[3] = {dim[3], dim[4] + dim[2], dim[5]}, high[3] = {dim[3], dim[4] + dim[2] + dim[1], dim[5]};
        *distance = std::min(*distance, std::max(0.0F, SegmentSegmentDistance(base, tip, low, high) - dim[0]));
        reachOf(low, dim[0]), reachOf(high, dim[0]);
        any = true;
    } else if (shape == 0U || shape == 2U) {
        uint32_t count = 0U, elements = 0U;
        if (!memory.Read32(collider + 0x18U, &count) || !memory.Read32(collider + 0x1CU, &elements) || elements == 0U ||
            count == 0U || count > 64U)
            return false;
        for (uint32_t index = 0; index < count; ++index) {
            if (shape == 0U) {
                float sphere[4];
                if (!ReadFloats(memory, elements + index * 0x50U + 0x38U, sphere, 4) || sphere[3] <= 0.0F) continue;
                *distance = std::min(*distance, std::max(0.0F, SegmentSegmentDistance(base, tip, sphere, sphere) - sphere[3]));
                reachOf(sphere, sphere[3]);
            } else {
                float corners[9];
                if (!ReadFloats(memory, elements + index * 0x5CU + 0x28U, corners, 9)) continue;
                *distance = std::min(*distance, SegmentTriangleDistance(base, tip, corners, corners + 3, corners + 6));
                reachOf(corners, 0.0F), reachOf(corners + 3, 0.0F), reachOf(corners + 6, 0.0F);
            }
            any = true;
        }
    } else if (shape == 3U) {
        float corners[12];
        if (!ReadFloats(memory, collider + 0x40U, corners, 12)) return false;
        *distance = std::min({*distance, SegmentTriangleDistance(base, tip, corners, corners + 3, corners + 9),
                              SegmentTriangleDistance(base, tip, corners, corners + 9, corners + 6)});
        for (int corner = 0; corner < 4; ++corner) reachOf(corners + corner * 3, 0.0F);
        any = true;
    }
    return any;
}

// The Fire Temple totem's action (0x3E771C)
// checks AC_HIT, the side that was hit and melee animation 22/23. Feed
// it a single contact, leaving movement, falling, sound and switches to it.
void CheckHammerTotem(oot3d::recomp::a32::MemoryBus& memory, uint32_t play) {
    auto& c = gCombat;
    if (c.HammerSideAt < 0.0) return;
    if (gHeldAction != 7U || c.LastTime - c.HammerSideAt > 0.24 || !c.Active ||
        (gFlags1 & 0x20000000U) != 0U || VrCurrentScene(memory) != 4) {
        c.HammerSideAt = -1.0;
        return;
    }
    if (c.Blade.size() < 2) return;
    uint32_t player = 0U;
    uint16_t count = 0U;
    const uint32_t ctx = play + 0x5C78U;
    if (!memory.Read32(play + kPlayPlayer, &player) || !player || !memory.Read16(ctx + 0xCCU, &count) || count > 60U) return;
    float nearest = 0.10F * Fast::Vr::UnitsPerMetre(); // allow for the head's thickness
    uint32_t hit = 0U, triangle = 0U;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t col = 0U, actor = 0U, elements = 0U, n = 0U;
        uint16_t id = 0U;
        if (!memory.Read32(ctx + 0xD0U + i * 4U, &col) || !col || !memory.Read32(col, &actor) || !actor ||
            col != actor + 0x1C4U || !memory.Read16(actor, &id) || id != 0x40U ||
            !memory.Read32(col + 0x18U, &n) || n != 4U || !memory.Read32(col + 0x1CU, &elements) || !elements) continue;
        for (uint32_t j = 0; j < n; ++j) {
            const uint32_t face = elements + j * 0x5CU;
            float p[9];
            if (!ReadFloats(memory, face + 0x28U, p, 9)) continue;
            // Face normals in the horizontal plane, including rotated blocks.
            const float nx = p[5] - p[2], nz = p[0] - p[3];
            const float mx = p[8] - p[2], mz = p[0] - p[6];
            const float x = nx * (p[7] - p[1]) - mx * (p[4] - p[1]);
            const float z = nz * (p[7] - p[1]) - mz * (p[4] - p[1]);
            const float len = std::hypot(x, z);
            if (len < 0.01F) continue;
            for (size_t k = 1; k < c.Blade.size(); ++k) {
                const auto& a = c.Blade[k - 1];
                const auto& b = c.Blade[k];
                if (!a.HitValid || !b.HitValid || a.Time < c.HammerSideAt - 0.15 || b.Time <= a.Time) continue;
                const float dx = b.Tip[0] - a.Tip[0], dz = b.Tip[2] - a.Tip[2];
                const float across = (dx * x + dz * z) / len;
                if (std::abs(across) < 1.2F * Fast::Vr::UnitsPerMetre() * (b.Time - a.Time) ||
                    across * ((a.Tip[0] - p[0]) * x + (a.Tip[2] - p[2]) * z) >= 0.0F) continue;
                const float gap = SegmentTriangleDistance(a.Tip, b.Tip, p, p + 3, p + 6);
                if (gap < nearest) nearest = gap, hit = col, triangle = face;
            }
        }
    }
    const auto& tip = c.Blade.back().Tip;
    Trace("TRIAEVUM_VR hammer sweep %.1f %.1f %.1f, %u colliders, contact %08X\n", tip[0], tip[1], tip[2], count, hit);
    if (!hit) return;
    uint8_t ac = 0U, elem = 0U;
    if (!memory.Read8(hit + 0x11U, &ac) || !memory.Read8(triangle + 0x16U, &elem)) return;
    (void)memory.Write8(player + kPlayerMeleeAnimation, 22U);
    (void)memory.Write8(triangle + 0x16U, elem | 2U);
    (void)memory.Write8(hit + 0x11U, ac | 2U);
    c.HammerSideAt = c.HammerPendingUntil = -1.0;
    Fast::Vr::HapticPulse(Fast::Vr::DominantHand(), 0.6F);
    std::fprintf(stderr, "TRIAEVUM_VR Fire Temple: sideways hammer contact on totem %08X\n", hit - 0x1C4U);
}

// Takes the masks off again (at the block after the attacks' test, and wherever the next one would trip over them).
void RestoreSwordMasks(oot3d::recomp::a32::MemoryBus& memory) {
    for (const auto& masked : gSwordMasked) (void)memory.Write32(masked.Address, masked.Value);
    gSwordMasked.clear();
}

// The sword's hits of the last collision check (Link's update, their flags still set): each quad that hit names its
// victim (+0x04). A victim not yet remembered is this contact's hit: `fresh` counts them, `hard` those that bounced the
// blade.
void NoteSwordHits(oot3d::recomp::a32::MemoryBus& memory, uint32_t player, bool bounced, int* fresh, int* hard) {
    const double now = Now();
    for (uint32_t quad : {0x1368U, 0x13E8U, 0x1468U, 0x14E8U}) {
        uint8_t flags = 0U;
        uint32_t victim = 0U;
        if (!memory.Read8(player + quad + 0x10U, &flags) || (flags & 0x02U) == 0U || !memory.Read32(player + quad + 0x04U, &victim) ||
            victim == 0U || victim == player)
            continue;
        uint16_t id = 0xFFFFU;
        (void)memory.Read16(victim, &id);
        const bool quadBounced = (flags & 0x04U) != 0U;
        auto* contact = FindSwordContact(victim);
        if (contact == nullptr) {
            if (gSwordContacts.size() >= 32U) gSwordContacts.erase(gSwordContacts.begin());
            gSwordContacts.push_back({});
            contact = &gSwordContacts.back();
            contact->Actor = victim, contact->Id = id;
            contact->Reach = 20.0F;
            ++*fresh;
            if (quadBounced || bounced) ++*hard;
            Trace("TRIAEVUM_VR sword contact: swing %u hit actor 0x%04X (0x%08X)%s - remembered\n", gCombat.State.Serial, id, victim,
                  quadBounced ? ", a hard hit" : "");
        } else if (!Rules().OneHit) {
            ++*fresh;
            Trace("TRIAEVUM_VR sword contact: swing %u hit actor 0x%04X (0x%08X) again (the rule is off)\n", gCombat.State.Serial, id,
                  victim);
        } else {
            // The frame of the hit itself can report it twice (a second quad), as can a hit made in the same check the
            // mask was first laid for: neither is a repeat that was let through.
            Trace("TRIAEVUM_VR sword contact: actor 0x%04X (0x%08X) reported again by another quad\n", id, victim);
        }
        contact->Serial = gCombat.State.Serial;
        contact->HitAt = contact->TouchedAt = contact->ShapesAt = now;
        contact->Hard = contact->Hard || quadBounced;
    }
}

// Just before the attacks are tested: which remembered targets the real blade still touches (their shapes in the
// collision check's "can be hit" and "bodies" lists against the blade's samples since the last look), which have been
// left (clear for the rule's time and a new swing begun: forgotten), and the rest kept from the sword for this test.
void UpdateSwordContacts(oot3d::recomp::a32::MemoryBus& memory, uint32_t play) {
    RestoreSwordMasks(memory);
    ++gAttackCheckCalls;
    const bool newStroke = StrokeRule() && gCombat.State.Serial != gPreContactSerial && gCombat.State.WindowOpen;
    if (gSwordContacts.empty() && !newStroke) return;
    const auto& rules = Rules();
    const auto& c = gCombat;
    const double now = Now();
    const float margin = rules.Margin * std::max(1.0F, Fast::Vr::UnitsPerMetre());
    const uint32_t ctx = play + 0x5C78U;
    uint16_t acCount = 0U;
    uint32_t ocCount = 0U;
    (void)memory.Read16(ctx + 0xCCU, &acCount);
    (void)memory.Read32(ctx + 0x1C0U, &ocCount);
    if (acCount > 60U) acCount = 0U;
    if (ocCount > 50U) ocCount = 0U;
    std::vector<uint32_t> hittable(acCount), bodies(ocCount);
    for (uint32_t index = 0; index < acCount; ++index) (void)memory.Read32(ctx + 0xD0U + index * 4U, &hittable[index]);
    for (uint32_t index = 0; index < ocCount; ++index) (void)memory.Read32(ctx + 0x1C4U + index * 4U, &bodies[index]);
    // The blade's samples not yet looked at; the latest always.
    std::vector<const VrBladeSample*> blades;
    for (const auto& sample : c.Blade)
        if (sample.Time > gContactsCheckedTo) blades.push_back(&sample);
    if (blades.empty() && !c.Blade.empty()) blades.push_back(&c.Blade.back());
    if (!c.Blade.empty()) gContactsCheckedTo = c.Blade.back().Time;
    // A swing just begun: whatever the blade was at when its stroke began is remembered as if hit, so that swing cannot
    // strike it. A return stroke, or a blade passing back out through the thing it is already inside, never strikes:
    // nothing further happens until the real blade has come fully out of the thing and a new deliberate swing is made
    // into it. The blade at that time is its sample nearest the stroke's start, or the oldest kept if the stroke began
    // before them.
    if (newStroke) {
        gPreContactSerial = c.State.Serial;
        const VrBladeSample* began = c.Blade.empty() ? nullptr : &c.Blade.front();
        for (const auto& sample : c.Blade)
            if (sample.Time <= c.StrokeBegin + 1.0e-6) began = &sample;
        // What was hit before is free to be hit again by this swing only if the blade had been clear of it for the
        // rule's time and was clear of it as this stroke began - so not by the pull back out of it, nor by a stroke
        // begun at it, however long ago the blow was.
        for (auto& contact : gSwordContacts) {
            float centre[3], nearest = std::numeric_limits<float>::infinity(), reach = 0.0F;
            bool shapes = false;
            if (began == nullptr || !ReadFloats(memory, contact.Actor + 0x28U, centre, 3)) continue;
            for (const auto* list : {&hittable, &bodies})
                for (const uint32_t collider : *list) {
                    uint32_t owner = 0U;
                    if (collider != 0U && memory.Read32(collider, &owner) && owner == contact.Actor &&
                        ColliderDistance(memory, collider, began->Base, began->Tip, centre, &nearest, &reach))
                        shapes = true;
                }
            const bool at = shapes ? nearest <= margin
                                   : SegmentSegmentDistance(began->Base, began->Tip, centre, centre) <= contact.Reach + margin;
            contact.Fresh = contact.Left && !at && contact.Serial != c.State.Serial;
            if (!contact.Fresh)
                Trace("TRIAEVUM_VR sword contact: swing %u cannot strike actor 0x%04X: %s\n", c.State.Serial, contact.Id,
                      at ? "its stroke began with the blade at it" : "the blade had not been clear of it long enough");
        }
        for (const uint32_t collider : hittable) {
            uint32_t owner = 0U, player = 0U;
            float centre[3], distance = std::numeric_limits<float>::infinity(), reach = 0.0F;
            if (began == nullptr || collider == 0U || !memory.Read32(collider, &owner) || owner == 0U ||
                !memory.Read32(play + kPlayPlayer, &player) || owner == player || FindSwordContact(owner) != nullptr ||
                !ReadFloats(memory, owner + 0x28U, centre, 3) ||
                !ColliderDistance(memory, collider, began->Base, began->Tip, centre, &distance, &reach) || distance > margin)
                continue;
            if (gSwordContacts.size() >= 32U) gSwordContacts.erase(gSwordContacts.begin());
            SwordContact contact;
            contact.Actor = owner;
            (void)memory.Read16(owner, &contact.Id);
            contact.Serial = c.State.Serial;
            contact.HitAt = contact.TouchedAt = contact.ShapesAt = now;
            contact.TouchedSample = c.Blade.back().Time;
            contact.Reach = std::clamp(reach, 5.0F, 400.0F);
            contact.Pre = true;
            gSwordContacts.push_back(contact);
            Trace("TRIAEVUM_VR sword contact: swing %u began with the blade at actor 0x%04X (0x%08X): it cannot strike it\n",
                  c.State.Serial, contact.Id, owner);
        }
    }
    for (auto contact = gSwordContacts.begin(); contact != gSwordContacts.end();) {
        // Still that actor: its id, and an update function (the game's own "alive" test, +0x13C).
        uint16_t id = 0xFFFFU;
        uint32_t update = 0U;
        const bool alive = memory.Read16(contact->Actor, &id) && id == contact->Id && memory.Read32(contact->Actor + 0x13CU, &update) &&
                           update != 0U;
        float centre[3] = {};
        bool touching = false, shapes = false;
        if (alive && ReadFloats(memory, contact->Actor + 0x28U, centre, 3)) {
            float nearest = std::numeric_limits<float>::infinity(), reach = 0.0F;
            for (const auto* list : {&hittable, &bodies})
                for (const uint32_t collider : *list) {
                    uint32_t owner = 0U;
                    if (collider == 0U || !memory.Read32(collider, &owner) || owner != contact->Actor) continue;
                    for (const auto* blade : blades) {
                        float distance = std::numeric_limits<float>::infinity();
                        if (ColliderDistance(memory, collider, blade->Base, blade->Tip, centre, &distance, &reach)) {
                            shapes = true;
                            nearest = std::min(nearest, distance);
                        }
                    }
                }
            if (shapes) {
                contact->ShapesAt = now;
                contact->Reach = std::clamp(reach, 5.0F, 400.0F);
                touching = nearest <= margin;
            } else {
                // None listed (an enemy in its hurt state lists none): its place and the reach its shapes last had.
                for (const auto* blade : blades)
                    touching = touching || SegmentSegmentDistance(blade->Base, blade->Tip, centre, centre) <= contact->Reach + margin;
            }
        }
        if (touching) contact->TouchedAt = now, contact->TouchedSample = c.Blade.empty() ? c.LastTime : c.Blade.back().Time;
        // TRIAEVUM_VR_COMBAT_TRACE: a remembered target's state, twice a second.
        if (static double told = -1.0; now - told > 0.5) {
            told = now;
            Trace("TRIAEVUM_VR sword contact: actor 0x%04X held %.2f s: %s, the blade %s (its reach %.1f units, margin %.1f), "
                  "swing %u (hit by %u)\n",
                  contact->Id, now - contact->HitAt, shapes ? "its shapes listed" : "no shapes listed",
                  touching ? "at it" : "clear of it", contact->Reach, margin, c.State.Serial, contact->Serial);
        }
        // Left: clear for that long at some time since the hit. It is noted then, not asked again at the new swing's
        // start: by the time a swing counts, its stroke is often at the target already.
        if (now - contact->TouchedAt >= rules.Clear) contact->Left = true;
        const bool left = contact->Left;
        // A new swing: one whose stroke began after the blade last touched it - not a stroke begun inside it or at it
        // (the pull back out).
        const bool newSwing = c.State.Serial != contact->Serial && (!StrokeRule() || contact->Fresh);
        // Forgotten when gone, or left and a new swing begun; or, as a safety, when nothing of it has been listed for 3
        // s and the blade is away.
        if (!alive || (left && newSwing) || (left && now - contact->ShapesAt > 3.0)) {
            Trace("TRIAEVUM_VR sword contact: actor 0x%04X (0x%08X) %s after %.2f s (kept from the sword in %d checks)\n", contact->Id,
                  contact->Actor, !alive ? "is gone" : "left: it can be hit again", now - contact->HitAt, contact->Blocked);
            contact = gSwordContacts.erase(contact);
            continue;
        }
        if (rules.OneHit) {
            bool masked = false;
            const auto mask = [&](uint32_t address) {
                uint32_t kinds = 0U;
                if (!memory.Read32(address, &kinds) || (kinds & kMeleeDamageKinds) == 0U) return;
                gSwordMasked.push_back({address, kinds});
                (void)memory.Write32(address, kinds & ~kMeleeDamageKinds);
                masked = true;
            };
            for (const uint32_t collider : hittable) {
                uint32_t owner = 0U;
                uint8_t shape = 0xFFU;
                if (collider == 0U || !memory.Read32(collider, &owner) || owner != contact->Actor ||
                    !memory.Read8(collider + 0x15U, &shape))
                    continue;
                if (shape == 1U || shape == 3U) {
                    mask(collider + 0x20U);
                } else if (shape == 0U || shape == 2U) {
                    uint32_t count = 0U, elements = 0U;
                    if (!memory.Read32(collider + 0x18U, &count) || !memory.Read32(collider + 0x1CU, &elements) || elements == 0U ||
                        count > 64U)
                        continue;
                    for (uint32_t index = 0; index < count; ++index) mask(elements + index * (shape == 0U ? 0x50U : 0x5CU) + 0x08U);
                }
            }
            if (masked) ++contact->Blocked;
        }
        ++contact;
    }
}

} // namespace

// A body the blade may pass into (VrSolveSword): one it has hit and not yet left. It never turns solid again
// mid-contact.
bool SwordContactHolds(uint32_t actor) {
    const auto* contact = FindSwordContact(actor);
    return contact != nullptr && !contact->Hard && !contact->Left && !contact->Pre;
}
bool SwordContactHard(uint32_t actor) {
    const auto* contact = FindSwordContact(actor);
    return contact != nullptr && contact->Hard;
}

// ---------------------------------------------------------------------------------------------------------------
// Only the blade hits: no hit shape of the sword reaches back over its guard, grip or the hand. Each sword's blade - where
// it leaves the guard and where its tip is, in the hand bone's model units along +X - is measured at start-up from
// Link's own models in the player's RomFS image (BuildVrSwordBlades): of the meshes shown for that sword and rigid on the
// sword hand's bone, the one reaching furthest is the blade; the furthest any of the others (the hand, the grip, the
// guard) reaches is where the blade begins. Indexed 0 the Master Sword, 1 the Kokiri Sword, 2 the Giant's Knife or
// Biggoron Sword, 3 the Giant's Knife broken. Nothing of the measures is kept in the source.
// Environment switch (read once):
//   TRIAEVUM_VR_SWORD_HILT=1    the hit shapes from the hand on (the hilt and guard hit too): comparisons
struct SwordBladeSpan {
    float Start = 0.0F;   // where the blade leaves the guard
    float Tip = 0.0F;     // the blade mesh's tip
};
SwordBladeSpan gSwordBlades[4];
std::atomic<bool> gSwordBladeReady[4] = {};
bool gBrokenKnifeShown = false;        // The game shows the broken Giant's Knife in the hand (visibility 38, not 37)
uint32_t gSwordHandMatrixAt = 0U;     // The sword hand's bone's world matrix as drawn (Link's post-limb draw, bone 16)
float gHitLineAid = 0.0F;             // The hit lines' reach past the tip (model units), as last made
bool HiltHits() {
    static const bool on = [] {
        const char* v = std::getenv("TRIAEVUM_VR_SWORD_HILT");
        return v != nullptr && v[0] == '1';
    }();
    return on;
}
// The held sword's blade in model units: where it begins, and the tip the hit shapes reach for - the game's own length
// (4000 the Master Sword, 3000 the Kokiri Sword, 5500 the Giant's Knife and Biggoron Sword), but the broken knife's own
// stub. A blade not measured begins a fifth of its length out, past any guard.
void HeldBladeSpan(uint8_t held, float* start, float* tip) {
    const int which = held == 3U ? 0 : held == 4U ? 1 : held == 5U ? (gBrokenKnifeShown ? 3 : 2) : -1;
    *tip = held == 3U ? 4000.0F : held == 5U ? 5500.0F : 3000.0F;
    *start = 0.0F;
    if (which < 0) return;
    if (gSwordBladeReady[which].load()) {
        if (which == 3) *tip = gSwordBlades[3].Tip;
        *start = gSwordBlades[which].Start;
    } else {
        *start = 0.2F * *tip;
    }
    if (HiltHits()) *start = 0.0F;
}
// The game's own sword quads, wherever they are left as the game made them (its own attacks - the Biggoron Sword's jump
// attack in both hands - or a frame the shapes below are not placed): each is a line swept between two frames, from
// the hand to past the tip. The hand's end of each line is moved along it to where the blade begins: the share of the
// line that lies behind the blade's start, found on the line nearer the sword hand's bone as drawn (its hand end at
// the bone's own x = 0), cuts both. `present`: the quads in the attack list.
void TrimGameSwordQuads(oot3d::recomp::a32::MemoryBus& memory, uint32_t player, const bool present[4]) {
    constexpr uint32_t kQuads[4] = {0x1368U, 0x13E8U, 0x1468U, 0x14E8U};
    float m[12];
    if (HiltHits() || gSwordHandMatrixAt == 0U || gHeldAction < 3U || gHeldAction > 5U || !ReadMatrix(memory, gSwordHandMatrixAt, m)) return;
    float start = 0.0F, tip = 0.0F;
    HeldBladeSpan(gHeldAction, &start, &tip);
    const float axis[3] = {m[0], m[4], m[8]}, origin[3] = {m[3], m[7], m[11]};
    const float axis2 = Dot3(axis, axis);
    if (start <= 0.0F || axis2 < 1.0e-12F) return;
    const auto modelX = [&](const float p[3]) {
        const float d[3] = {p[0] - origin[0], p[1] - origin[1], p[2] - origin[2]};
        return Dot3(d, axis) / axis2;
    };
    for (int quad = 0; quad < 4; ++quad) {
        if (!present[quad]) continue;
        const uint32_t address = player + kQuads[quad];
        float p[4][3];
        if (!ReadFloats(memory, address + 0x40U, &p[0][0], 12)) continue;
        // The two lines: a-b and c-d; each line's hand end is the one nearer the bone's origin along its x.
        float x[4];
        for (int corner = 0; corner < 4; ++corner) x[corner] = modelX(p[corner]);
        const int handEnd[2] = {x[0] <= x[1] ? 0 : 1, x[2] <= x[3] ? 2 : 3};
        const int line = std::fabs(x[handEnd[0]]) <= std::fabs(x[handEnd[1]]) ? 0 : 1;
        const int h = handEnd[line], t = h ^ 1;
        if (x[t] - x[h] < 1.0F) continue;
        const float share = std::clamp((start - x[h]) / (x[t] - x[h]), 0.0F, 0.9F);
        if (share <= 0.0F) continue;
        for (int l = 0; l < 2; ++l) {
            const int hand = handEnd[l], other = hand ^ 1;
            for (int a = 0; a < 3; ++a) p[hand][a] += (p[other][a] - p[hand][a]) * share;
            for (int a = 0; a < 3; ++a) (void)memory.Write32(address + 0x40U + static_cast<uint32_t>(hand * 12 + a * 4), std::bit_cast<uint32_t>(p[hand][a]));
        }
        for (int a = 0; a < 3; ++a) {
            const auto mid = [](float u, float v) { return static_cast<uint16_t>(static_cast<int16_t>((u + v) * 0.5F)); };
            (void)memory.Write16(address + 0x70U + static_cast<uint32_t>(a) * 2U, mid(p[2][a], p[3][a]));
            (void)memory.Write16(address + 0x76U + static_cast<uint32_t>(a) * 2U, mid(p[0][a], p[1][a]));
        }
        static unsigned told = 0U;
        if (told++ < 8U)
            Trace("TRIAEVUM_VR sword quads (the game's own): quad %d's hand ends moved %.0f%% of the way out, to the blade's start "
                  "(model x %.0f; the line from %.0f to %.0f)\n", quad, share * 100.0F, start, x[h], x[t]);
    }
}
// ---------------------------------------------------------------------------------------------------------------
// Hit shapes on the real blade, swept from the start of the swing. The game's two sword quads are an X round the blade
// - lines from (0, 1400, -1000) to (L + 1200, -400, 1000) and (0, -400, 1000) to (L + 1200, 1400, -1000) in the hand
// bone's units, each swept from its place a frame before: up to 27 cm beside the blade and 24 cm past its tip at hand
// size 0.8, which is generous on a flat screen but in VR cuts things beside the blade. The game also makes them only
// from the second drawn frame of a swing's window, from that frame's blade, so a fast swing would be past its target
// before the first quad exists.
// Just before the attacks are tested (the block at 0x2E4008, with the shield), the corners of whichever of the four
// sword quads the game has put in its attack list are overwritten (Collider_SetQuadVertices' layout, 0x35479C, as the
// game's own 0x4C74DC fills them: a +0x40, b +0x4C the newer line; c +0x58, d +0x64 the older; the two s16 midpoints
// +0x70 of c and d, +0x76 of a and b) with the same X shrunk to hug the blade - round the blade's own line (y = 400:
// the game's sMeleeWeapon points, 0x5A53C4) by `Hug` each way, past the tip by the reach aid (Majora's Mask VR's: a
// fifth of the blade, at most `Reach`) - swept between the hand's own samples: the first pair of quads from the middle
// of the time since the last test to now, the second pair (the game's "frame before" quads, when it has listed them)
// the half before that; on a swing's first quads, from `Back` seconds before. A crossed pair still sweeps an area on a
// stab, which a single line along the blade would not.
// Swords only: the Deku Stick and the Megaton Hammer keep the game's quads.
// Environment switches (read once):
//   TRIAEVUM_VR_SWORD_QUADS=game        the game's own quads (for comparisons; cut back to the blade like the jump attack's)
//   TRIAEVUM_VR_SWORD_HUG=<metres>      the lines' reach to each side of the blade's line (default 0.03)
//   TRIAEVUM_VR_SWORD_REACH_AID=<m>     the most the lines reach past the tip (default 0.10)
//   TRIAEVUM_VR_SWORD_SWEEP_BACK=<s>    how far back a swing's first quads sweep (default 0.18, the samples kept)
struct HugRules {
    bool Blade = true;
    float Hug = 0.03F, Reach = 0.10F;
    double Back = 0.18;
};
const HugRules& HugRulesNow() {
    static const HugRules rules = [] {
        HugRules r;
        if (const char* v = std::getenv("TRIAEVUM_VR_SWORD_QUADS")) r.Blade = v[0] != 'g';
        if (const char* v = std::getenv("TRIAEVUM_VR_SWORD_HUG")) r.Hug = std::clamp(std::strtof(v, nullptr), 0.0F, 0.5F);
        if (const char* v = std::getenv("TRIAEVUM_VR_SWORD_REACH_AID")) r.Reach = std::clamp(std::strtof(v, nullptr), 0.0F, 0.5F);
        if (const char* v = std::getenv("TRIAEVUM_VR_SWORD_SWEEP_BACK")) r.Back = std::clamp(std::strtod(v, nullptr), 0.0, 0.18);
        return r;
    }();
    return rules;
}
double gQuadsTo = -1.0;          // the blade sample the quads were last swept to (the hand samples' clock)
unsigned gQuadsSerial = ~0U;     // The swing they were swept in
unsigned gQuadsTraced = ~0U;

// TRIAEVUM_VR_COMBAT_TRACE: what of Link's (and the magic spin's, actor 0x57) is in the attack list while a sword is
// out - each collider's place on its owner and shape (0 spheres, 1 cylinder, 2 triangles, 3 quad) - when it changes.
void TraceSwordAttackers(oot3d::recomp::a32::MemoryBus& memory, uint32_t ctx, uint32_t player, uint16_t count) {
    static const bool trace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
    if (!trace) return;
    static std::string last;
    std::string now;
    for (uint16_t index = 0; index < count; ++index) {
        uint32_t collider = 0U, owner = 0U;
        uint16_t ownerId = 0xFFFFU;
        uint8_t shape = 0xFFU;
        if (!memory.Read32(ctx + 4U + index * 4U, &collider) || collider == 0U || !memory.Read32(collider, &owner) || owner == 0U) continue;
        (void)memory.Read16(owner, &ownerId);
        if (owner != player && ownerId != 0x57U) continue;
        (void)memory.Read8(collider + 0x15U, &shape);
        char text[96];
        std::snprintf(text, sizeof text, " %s+0x%X(shape %u)", owner == player ? "Link" : "spin", collider - owner, shape);
        if (ownerId == 0x57U && shape == 1U) {
            float dims[2] = {};
            if (ReadFloats(memory, collider + 0x40U, dims, 2))
                std::snprintf(text + std::strlen(text), sizeof text - std::strlen(text), "[r %.0f h %.0f]", dims[0], dims[1]);
        }
        now += text;
        // Link's spheres (a joint-sphere collider: count +0x18, elements +0x1C, 0x50 each - the model sphere's centre
        // +0x28 and radius +0x34, the world's +0x38 and +0x44, the bone +0x4C): where they are on the sword hand's bone.
        static double spheresTold = -1.0;
        if (owner == player && shape == 0U && Now() - spheresTold > 0.5) {
            spheresTold = Now();
            uint32_t elements = 0U, number = 0U;
            float m[12];
            const bool bone = gSwordHandMatrixAt != 0U && ReadMatrix(memory, gSwordHandMatrixAt, m);
            if (memory.Read32(collider + 0x18U, &number) && memory.Read32(collider + 0x1CU, &elements) && number <= 8U)
                for (uint32_t e = 0; e < number; ++e) {
                    const uint32_t at = elements + e * 0x50U;
                    float model[4] = {}, world[4] = {}, x = 0.0F;
                    uint32_t dmg = 0U;
                    uint8_t limb = 0U, flags = 0U;
                    (void)ReadFloats(memory, at + 0x28U, model, 4);
                    (void)ReadFloats(memory, at + 0x38U, world, 4);
                    (void)memory.Read32(at, &dmg);
                    (void)memory.Read8(at + 0x15U, &flags);
                    (void)memory.Read8(at + 0x4CU, &limb);
                    if (bone) {
                        const float axis[3] = {m[0], m[4], m[8]}, d[3] = {world[0] - m[3], world[1] - m[7], world[2] - m[11]};
                        x = Dot3(d, axis) / std::max(1.0e-12F, Dot3(axis, axis));
                    }
                    Trace("TRIAEVUM_VR Link's attack spheres: %u of %u, bone %u, model (%.0f %.0f %.0f) r %.0f, world (%.1f %.1f %.1f) r %.1f; "
                          "on the sword hand's bone at x %.0f; damage 0x%08X flags 0x%02X\n",
                          e, number, limb, model[0], model[1], model[2], model[3], world[0], world[1], world[2], world[3], x, dmg, flags);
                }
        }
    }
    if (now != last) {
        last = now;
        Trace("TRIAEVUM_VR attack list (Link's, the spin's):%s\n", now.empty() ? " none" : now.c_str());
    }
}

// Link's attack spheres (a joint-sphere collider at +0x15E8, three elements): the game puts them in the attack list
// with the sword's quads, from the drawn hand - one round the tip and one past it (12.5 units across each way) and one
// round the hand itself (22.5) - so the hand, the grip and the air round the tip all hit. With a sword in hand they are
// taken out of this test's attack list (it is made afresh each frame): the quads on the blade alone hit.
//   TRIAEVUM_VR_SWORD_SPHERES=1     the game's spheres kept (comparisons)
void DropSwordSpheres(oot3d::recomp::a32::MemoryBus& memory, uint32_t ctx, uint32_t player) {
    static const bool keep = [] {
        const char* v = std::getenv("TRIAEVUM_VR_SWORD_SPHERES");
        return v != nullptr && v[0] == '1';
    }();
    uint16_t count = 0U;
    if (keep || HiltHits() || gHeldAction < 3U || gHeldAction > 5U || !memory.Read16(ctx, &count) || count > 50U) return;
    uint16_t kept = 0U;
    bool dropped = false;
    for (uint16_t index = 0; index < count; ++index) {
        uint32_t collider = 0U;
        if (!memory.Read32(ctx + 4U + index * 4U, &collider)) return;
        if (collider == player + 0x15E8U) {
            dropped = true;
            continue;
        }
        if (kept != index) (void)memory.Write32(ctx + 4U + kept * 4U, collider);
        ++kept;
    }
    if (!dropped) return;
    (void)memory.Write16(ctx, kept);
    static unsigned told = 0U;
    if (told++ < 3U) Trace("TRIAEVUM_VR Link's attack spheres taken out of the attack list (%u attackers left): the blade alone hits\n", kept);
}

// TRIAEVUM_VR_COMBAT_TRACE: a hit made by Link's attack spheres (+0x15E8; its hit flag +0x10 & 2, each element's
// victim +0x24 of its 0x50) in the test just run.
void TraceSwordSphereHits(oot3d::recomp::a32::MemoryBus& memory, uint32_t play) {
    static const bool trace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
    uint32_t player = 0U, elements = 0U, number = 0U, victim = 0U;
    uint8_t atFlags = 0U;
    if (!trace || !memory.Read32(play + kPlayPlayer, &player) || player == 0U || !memory.Read8(player + 0x15E8U + 0x10U, &atFlags) ||
        (atFlags & 0x02U) == 0U)
        return;
    (void)memory.Read32(player + 0x15E8U + 0x04U, &victim);
    uint16_t id = 0xFFFFU;
    if (victim != 0U) (void)memory.Read16(victim, &id);
    std::string which;
    if (memory.Read32(player + 0x15E8U + 0x18U, &number) && memory.Read32(player + 0x15E8U + 0x1CU, &elements) && number <= 8U)
        for (uint32_t e = 0; e < number; ++e) {
            uint8_t flags = 0U;
            (void)memory.Read8(elements + e * 0x50U + 0x16U, &flags);
            which += " " + std::to_string(e) + ":" + std::to_string(flags);
        }
    Trace("TRIAEVUM_VR Link's attack spheres hit actor 0x%04X (0x%08X), flags 0x%02X; elements' hit bytes%s\n", id, victim, atFlags, which.c_str());
}

// TRIAEVUM_VR_COMBAT_TRACE, once a swing: where the sword quads' corners lie along the sword hand's bone as drawn
// (model x; the drawn hand is the controller's, a few units from the line the quads are made on).
void TraceQuadHandEnds(oot3d::recomp::a32::MemoryBus& memory, uint32_t player, const bool present[4], unsigned serial) {
    static const bool trace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
    static unsigned told = ~0U;
    float m[12];
    if (!trace || told == serial || gSwordHandMatrixAt == 0U || !ReadMatrix(memory, gSwordHandMatrixAt, m)) return;
    told = serial;
    const float axis[3] = {m[0], m[4], m[8]};
    const float axis2 = std::max(1.0e-12F, Dot3(axis, axis));
    float low = std::numeric_limits<float>::infinity(), high = -low;
    for (int quad = 0; quad < 4; ++quad) {
        float p[4][3];
        if (!present[quad] || !ReadFloats(memory, player + kPlayerSwordQuads[quad] + 0x40U, &p[0][0], 12)) continue;
        for (int corner = 0; corner < 4; ++corner) {
            const float d[3] = {p[corner][0] - m[3], p[corner][1] - m[7], p[corner][2] - m[11]};
            const float x = Dot3(d, axis) / axis2;
            low = std::min(low, x), high = std::max(high, x);
        }
    }
    float start = 0.0F, tip = 0.0F;
    HeldBladeSpan(gHeldAction, &start, &tip);
    Trace("TRIAEVUM_VR sword quads, swing %u: their corners along the drawn hand's bone from model x %.0f to %.0f (the blade from %.0f; "
          "the hilt and hand 0 to %.0f)\n", serial, low, high, start, start);
}

void PlaceSwordQuads(oot3d::recomp::a32::MemoryBus& memory, uint32_t play, uint32_t player) {
    constexpr uint32_t kQuads[4] = {0x1368U, 0x13E8U, 0x1468U, 0x14E8U};
    const auto& rules = HugRulesNow();
    const auto& c = gCombat;
    if (gHeldAction < 3U || gHeldAction > 5U) return;
    const uint32_t ctx = play + 0x5C78U;
    uint16_t count = 0U;
    if (!memory.Read16(ctx, &count) || count > 50U) return;
    bool present[4] = {};
    int listed = 0;
    for (uint16_t index = 0; index < count; ++index) {
        uint32_t collider = 0U;
        if (!memory.Read32(ctx + 4U + index * 4U, &collider)) continue;
        for (int quad = 0; quad < 4; ++quad)
            if (collider == player + kQuads[quad] && !present[quad]) present[quad] = true, ++listed;
    }
    TraceSwordAttackers(memory, ctx, player, count);
    DropSwordSpheres(memory, ctx, player);
    if (listed == 0) return;
    // The game's own quads, not placed here: their hilt ends cut back to the blade.
    if (!rules.Blade || !c.SwordForced || c.Blade.size() < 2U || !c.Blade.back().HitValid) {
        TrimGameSwordQuads(memory, player, present);
        return;
    }
    const double t1 = c.Blade.back().Time;
    const bool going = gQuadsSerial == c.State.Serial && t1 > gQuadsTo && t1 - gQuadsTo < 0.15;
    // The sweep does not reach back before the last blow struck: a swing begun straight after one would otherwise sweep
    // its first shapes from where the blade had been, at the thing just struck, and hit it with the blade already away.
    // Nor does it reach back before the swing's own stroke began: its first shapes would otherwise sweep `Back` seconds
    // whatever the hand had done then, over a thing the blade had just come out of.
    const double t0 = std::max({going ? gQuadsTo : t1 - rules.Back, c.Blade.front().Time, gSweepNotBefore, going || !StrokeRule() ? -1.0e30 : c.StrokeBegin});
    gQuadsTo = t1, gQuadsSerial = c.State.Serial;
    // Where the sweep first comes to something it can hit (a local look at the "can be hit" list's shapes, the
    // remembered targets left out): the shapes are then only the blade's last step to there, not the whole sweep. The
    // game puts a hit's sparks at the middle of the attacking quad, so they are at the blade where it met the thing;
    // the rest of the sweep is the next test's.
    const VrBladeSample *touchFrom = nullptr, *touchTo = nullptr;
    {
        const float nearUnits = (rules.Hug + 0.02F) * std::max(1.0F, Fast::Vr::UnitsPerMetre());
        uint16_t acCount = 0U;
        (void)memory.Read16(ctx + 0xCCU, &acCount);
        std::vector<uint32_t> targets;
        for (uint32_t index = 0; index < std::min<uint32_t>(acCount, 60U); ++index) {
            uint32_t collider = 0U, owner = 0U;
            if (memory.Read32(ctx + 0xD0U + index * 4U, &collider) && collider != 0U && memory.Read32(collider, &owner) && owner != 0U &&
                owner != player && FindSwordContact(owner) == nullptr)
                targets.push_back(collider);
        }
        // First where a line is in the thing itself; failing that, where one comes within reach of it.
        for (int pass = 0; pass < 2 && touchTo == nullptr; ++pass) {
        const float within = pass == 0 ? 0.25F : nearUnits;
        const VrBladeSample* previous = nullptr;
        const float nowhere[3] = {};
        for (const auto& sample : c.Blade) {
            if (touchTo != nullptr || targets.empty()) break;
            // From the sweep's start on (past it when the last test's shapes ended there), and not once it would fall a
            // tenth of a second behind the hand. A swing's first shapes look over their whole sweep: one flat shape
            // between its ends would miss a quick blow in and out again inside it.
            if ((going ? sample.Time > t0 + 1.0e-6 && sample.Time > t1 - 0.1 : sample.Time >= t0 - 1.0e-6) && sample.HitValid) {
                for (const uint32_t collider : targets) {
                    float distance = std::numeric_limits<float>::infinity(), reach = 0.0F;
                    for (int line = 0; line < 2; ++line)
                        (void)ColliderDistance(memory, collider, sample.Hit[line][0], sample.Hit[line][1], nowhere, &distance, &reach);
                    if (distance <= within) {
                        touchTo = &sample;
                        touchFrom = previous != nullptr && previous->HitValid ? previous : &sample;
                        Trace("TRIAEVUM_VR sword quads: swing %u meets a thing %.0f ms back (%s, %.1f units from it; the sweep from %.0f ms back%s): the shapes are that step\n",
                              c.State.Serial, (t1 - sample.Time) * 1000.0, pass == 0 ? "in it" : "within reach", distance, (t1 - t0) * 1000.0,
                              touchFrom == touchTo ? ", no earlier sample" : "");
                        break;
                    }
                }
            }
            previous = &sample;
        }
        }
        if (!StrokeRule()) touchTo = touchFrom = nullptr;
        if (touchTo != nullptr) gQuadsTo = touchTo->Time;
    }
    const bool earlier = present[2] || present[3];
    const double tm = earlier ? 0.5 * (t0 + t1) : t0;
    const auto at = [&](double time) -> const VrBladeSample& {   // The last sample at or before that time
        const VrBladeSample* best = &c.Blade.front();
        for (const auto& sample : c.Blade) {
            if (sample.Time > time + 1.0e-6) break;
            best = &sample;
        }
        return *best;
    };
    const VrBladeSample &s0 = at(t0), &sm = at(tm), &s1 = c.Blade.back();
    const auto write = [&](int quad, int line, const VrBladeSample& from, const VrBladeSample& to) {
        if (!present[quad] || !from.HitValid || !to.HitValid) return;
        const uint32_t address = player + kQuads[quad];
        const float* corners[4] = {to.Hit[line][0], to.Hit[line][1], from.Hit[line][0], from.Hit[line][1]};   // a, b, c, d
        float p[4][3];
        for (int corner = 0; corner < 4; ++corner)
            for (int axis = 0; axis < 3; ++axis) {
                p[corner][axis] = corners[corner][axis] + gSwordOffset[axis];   // Where the drawn sword is held
                (void)memory.Write32(address + 0x40U + static_cast<uint32_t>(corner * 12 + axis * 4), std::bit_cast<uint32_t>(p[corner][axis]));
            }
        for (int axis = 0; axis < 3; ++axis) {
            const auto mid = [](float a, float b) { return static_cast<uint16_t>(static_cast<int16_t>((a + b) * 0.5F)); };
            (void)memory.Write16(address + 0x70U + static_cast<uint32_t>(axis) * 2U, mid(p[2][axis], p[3][axis]));
            (void)memory.Write16(address + 0x76U + static_cast<uint32_t>(axis) * 2U, mid(p[0][axis], p[1][axis]));
        }
    };
    // TRIAEVUM_VR_COMBAT_TRACE, once a swing: what was listed and swept, and the game's own blade (its
    // meleeWeaponInfo[0], tip +0x22A8 and base +0x22C0, from the drawn hand) against the middle of these lines: how far
    // the game's tip and base lie from it, as a check that the line is where the game's blade is.
    if (gQuadsTraced != c.State.Serial) {
        gQuadsTraced = c.State.Serial;
        float gameTip[3] = {}, gameBase[3] = {}, hilt[3], tip[3], game[4][3];
        const bool have = ReadFloats(memory, player + 0x22A8U, gameTip, 3) && ReadFloats(memory, player + 0x22C0U, gameBase, 3) &&
                          ReadFloats(memory, player + 0x1368U + 0x40U, &game[0][0], 12);
        for (int axis = 0; axis < 3; ++axis)
            hilt[axis] = 0.5F * (s1.Hit[0][0][axis] + s1.Hit[1][0][axis]), tip[axis] = 0.5F * (s1.Hit[0][1][axis] + s1.Hit[1][1][axis]);
        const float d[3] = {s1.Hit[0][1][0] - s0.Hit[0][1][0], s1.Hit[0][1][1] - s0.Hit[0][1][1], s1.Hit[0][1][2] - s0.Hit[0][1][2]};
        Trace("TRIAEVUM_VR sword quads on the blade: swing %u, %d of the sword's quads in the attack list (%s), swept over %.0f ms "
              "(%s), the tip's travel in it %.1f units; the game's tip %.1f and base %.1f units from our line; the game's own "
              "first quad was %.1f units wide at the tip\n",
              c.State.Serial, listed, earlier ? "with the frame-before pair" : "the first pair only", (t1 - t0) * 1000.0,
              going ? "since the last test" : "from before the swing", std::sqrt(Dot3(d, d)),
              have ? SegmentSegmentDistance(hilt, tip, gameTip, gameTip) : -1.0F,
              have ? SegmentSegmentDistance(hilt, tip, gameBase, gameBase) : -1.0F,
              have ? SegmentSegmentDistance(game[1], game[1], game[3], game[3]) : -1.0F);
    }
    if (touchTo != nullptr) {
        for (int quad = 0; quad < 4; ++quad) write(quad, quad & 1, *touchFrom, *touchTo);
        TraceQuadHandEnds(memory, player, present, c.State.Serial);
        return;
    }
    write(0, 0, sm, s1), write(1, 1, sm, s1);
    write(2, 0, s0, sm), write(3, 1, s0, sm);
    TraceQuadHandEnds(memory, player, present, c.State.Serial);
}
// ---------------------------------------------------------------------------------------------------------------
// Tests of the sword on the PC (the fake hands' patterns are few and live in the renderer):
// TRIAEVUM_VR_TEST_SWORD_HAND=<pattern>[@<seconds>] - from then on (the fake hands' clock) the sword hand's samples are
// re-made here, for the swing gate and the drawn hand alike, on top of whatever the fake hand does (use it with
// TRIAEVUM_VR_FAKE_HANDS=still):
//   waggle[:<hz>:<degrees>]   the wrist alone: the grip in place, turned to and fro about an axis across the blade
//                             (3 Hz, 25 degrees each way: the tip of a Master Sword at over 6 m/s, the hand at none)
//   push[:<metres>:<m/s>]     the hand pushed slowly ahead and drawn back (0.35 m at 0.2 m/s)
//   hitback[:<reach m>:<back m>] a blow 0.3 m to the left in 0.08 s, back out 0.15 m, a third of a second's rest there,
//                             a slow drift back in to the blow's end (half a second), a rest there,
//                             then a swing at 4 m/s away to the right; every 2.5 s
//   sweep[:<m/s>:<metres>]    the whole hand swept side to side at a steady speed, half a second's rest at each end
//                             (1.5 m/s over 0.5 m) - the gate's thresholds from either side
//   stab[:<back m>:<m/s>]     the hand drawn back along the blade's line, pushed on along it to 0.3 m beyond its own
//                             place, a second's rest, and back (0.9 m back, 0.4 m/s) - a slow push into the shield
//   cross[:<way>:<m/s>]       the sword moved through the shield in the other hand along a path set in the shield's
//                             own frame (TestSwordThroughShield), to and fro with half a second's rest at each end (0.3
//                             m/s): way 1 the blade upright and leaning ahead, swept sideways from beside the rim across
//                             the back of the shield and out past the far rim; 2 a stab at the back's middle; 3 a stab at
//                             the front's; 4 the blade laid flat along the back, pushed in through the shield; 5 the blade
//                             slanted, pushed in at the back
bool TestSwordThroughShield(Fast::Vr::HandSample* sample, int way, float speed, double time);
// The sword against the shield in the other hand, at the draw (ShieldHoldSolve's meeting kept to): is it held there,
// and the shift that keeps the sword about to be drawn (its hand bone's matrix) out of the shield about to be drawn.
bool VrShieldHoldActive();
// The sword and the shield as this frame placed them, for each picture's re-pose of the hands (ShieldLateHandsFilter).
void FillShieldPair(Fast::Vr::DrawnHands* frame);
void ShieldLateHandsFilter(const Fast::Vr::AppliedView& view, float motion[2][12], bool valid[2]);
void FakeSwordHandTest(int hand, Fast::Vr::HandSample* sample);
// TRIAEVUM_VR_SHIELD_LATE=0 (tests): no per-picture hold - the sword held at the shield is drawn at the frame's place,
// not re-posed late
bool ShieldLateOn() {
    static const bool on = [] {
        const char* v = std::getenv("TRIAEVUM_VR_SHIELD_LATE");
        return v == nullptr || v[0] != '0';
    }();
    return on;
}
bool VrDrawnSwordOutOfShield(const float* hand, const float* shieldBone, float extra[3]);
// The sword hand's shift this frame, when it is only the one that keeps it off the shield (its hand still re-posed late,
// ShieldLateHandsFilter); none otherwise.
bool gSwordShiftLate = false;
float gSwordShiftNow[3] = {};

namespace {
void TestSwordHand(Fast::Vr::HandSample* sample) {
    struct Pattern {
        int Kind = 0;   // 1 waggle, 2 push, 3 sweep, 4 hitback
        float A = 0.0F, B = 0.0F;
        double From = 0.0;
    };
    static const Pattern pattern = [] {
        Pattern p;
        const char* text = std::getenv("TRIAEVUM_VR_TEST_SWORD_HAND");
        if (text == nullptr) return p;
        std::string value = text;
        if (const size_t at = value.find('@'); at != std::string::npos) {
            p.From = std::strtod(value.c_str() + at + 1U, nullptr);
            value.resize(at);
        }
        if (value.rfind("waggle", 0) == 0) p.Kind = 1, p.A = 3.0F, p.B = 25.0F;
        else if (value.rfind("push", 0) == 0) p.Kind = 2, p.A = 0.35F, p.B = 0.2F;
        else if (value.rfind("sweep", 0) == 0) p.Kind = 3, p.A = 1.5F, p.B = 0.5F;
        else if (value.rfind("hitback", 0) == 0) p.Kind = 4, p.A = 0.30F, p.B = 0.15F;
        else if (value.rfind("stab", 0) == 0) p.Kind = 5, p.A = 0.9F, p.B = 0.4F;
        else if (value.rfind("cross", 0) == 0) p.Kind = 6, p.A = 1.0F, p.B = 0.3F;
        if (const size_t colon = value.find(':'); colon != std::string::npos)
            (void)std::sscanf(value.c_str() + colon + 1U, "%f:%f", &p.A, &p.B);
        return p;
    }();
    // TRIAEVUM_VR_TEST_SWORD_HAND_DOWN=<metres>[@<seconds>]: the sword hand that much lower (from then on), whatever
    // its pattern. The fake hands swing at chest height, over a pot's or a bush's head.
    static double downFrom = 0.0;
    static const float down = [] {
        const char* value = std::getenv("TRIAEVUM_VR_TEST_SWORD_HAND_DOWN");
        if (value == nullptr) return 0.0F;
        if (const char* at = std::strchr(value, '@')) downFrom = std::strtod(at + 1, nullptr);
        return std::strtof(value, nullptr);
    }();
    if (sample->Valid && sample->Time >= downFrom) sample->Grip.Position[1] -= down;
    // TRIAEVUM_VR_TEST_SWORD_HAND_TURN="<pitch>,<yaw>,<roll>[@<seconds>]": the sword hand's grip turned so, in degrees
    // about its own x, y and z in that order (the blade held up or across, to view the hands on it).
    struct Turn {
        float Q[4] = {0.0F, 0.0F, 0.0F, 1.0F};
        double From = 0.0;
        bool On = false;
    };
    // A second turn after a ';' takes over from its own time: two views in one run.
    static const std::array<Turn, 2> turns = [] {
        std::array<Turn, 2> out;
        const char* value = std::getenv("TRIAEVUM_VR_TEST_SWORD_HAND_TURN");
        for (int which = 0; which < 2 && value != nullptr; ++which) {
            float degrees[3] = {};
            if (std::sscanf(value, "%f,%f,%f", &degrees[0], &degrees[1], &degrees[2]) < 1) break;
            const char* next = std::strchr(value, ';');
            if (const char* at = std::strchr(value, '@'); at != nullptr && (next == nullptr || at < next))
                out[which].From = std::strtod(at + 1, nullptr);
            for (int axis = 0; axis < 3; ++axis) {
                const float half = 0.5F * degrees[axis] * 0.0174532925F;
                float step[4] = {0.0F, 0.0F, 0.0F, std::cos(half)}, both[4];
                step[axis] = std::sin(half);
                QuatMultiply(out[which].Q, step, both);
                for (int i = 0; i < 4; ++i) out[which].Q[i] = both[i];
            }
            out[which].On = true;
            value = next != nullptr ? next + 1 : nullptr;
        }
        return out;
    }();
    const Turn& turn = turns[1].On && sample->Time >= turns[1].From ? turns[1] : turns[0];
    if (turn.On && sample->Valid && sample->Time >= turn.From) {
        float turned[4];
        QuatMultiply(sample->Grip.Orientation, turn.Q, turned);
        for (int i = 0; i < 4; ++i) sample->Grip.Orientation[i] = turned[i];
    }
    if (pattern.Kind == 0 || !sample->Valid || sample->Time < pattern.From) return;
    const double t = sample->Time - pattern.From;
    const auto triangle = [](double time, double travelSeconds, double rest) {
        // 0 -> 1 over travelSeconds, a rest, back, a rest.
        const double phase = std::fmod(time, 2.0 * (travelSeconds + rest));
        if (phase < travelSeconds) return phase / travelSeconds;
        if (phase < travelSeconds + rest) return 1.0;
        if (phase < 2.0 * travelSeconds + rest) return 1.0 - (phase - travelSeconds - rest) / travelSeconds;
        return 0.0;
    };
    if (pattern.Kind == 6) {
        (void)TestSwordThroughShield(sample, static_cast<int>(pattern.A), pattern.B, t);
        return;
    }
    if (pattern.Kind == 5) {
        // stab[:<back m>:<m/s>]: the hand drawn back along the blade's own line, pushed on along it to 0.3 m beyond
        // where the fake hand holds it, a rest, and back (0.9 m back at 0.4 m/s) - a slow push into what is ahead.
        const VrBladeGeometry blade = VrSwordBlade(4000.0F);
        float d[3] = {blade.Tip[0] - blade.Base[0], blade.Tip[1] - blade.Base[1], blade.Tip[2] - blade.Base[2]};
        const float length = std::sqrt(Dot3(d, d));
        if (length < 1.0e-6F) return;
        const float travel = pattern.A + 0.3F;
        const float along = -pattern.A + travel * static_cast<float>(triangle(t, travel / std::max(0.01F, pattern.B), 1.0));
        const float local[3] = {d[0] / length * along, d[1] / length * along, d[2] / length * along};
        float world[3];
        Fast::Vr::Rotate(sample->Grip.Orientation, local, world);
        for (int i = 0; i < 3; ++i) sample->Grip.Position[i] += world[i];
        return;
    }
    if (pattern.Kind == 4) {
        // hitback: a blow to the left and straight back out, a rest beside the thing, then a swing away from it.
        const double phase = std::fmod(t, 2.5);
        const auto ramp = [&](double from, double to, float a, float b) {
            const double u = std::clamp((phase - from) / (to - from), 0.0, 1.0);
            return a + (b - a) * static_cast<float>(u);
        };
        const float x = phase < 0.08 ? ramp(0.0, 0.08, 0.35F, 0.35F - pattern.A)
                        : phase < 0.14 ? ramp(0.08, 0.14, 0.35F - pattern.A, 0.35F - pattern.A + pattern.B)
                        : phase < 0.50 ? 0.35F - pattern.A + pattern.B
                        : phase < 1.00 ? ramp(0.50, 1.00, 0.35F - pattern.A + pattern.B, 0.35F - pattern.A)
                        : phase < 1.20 ? 0.35F - pattern.A
                        : phase < 1.30 ? ramp(1.20, 1.30, 0.35F - pattern.A, 0.75F)
                                       : ramp(1.30, 2.3, 0.75F, 0.35F);
        const float local[3] = {x - 0.22F, 0.0F, 0.0F};
        float world[3];
        Fast::Vr::Rotate(sample->Grip.Orientation, local, world);
        for (int i = 0; i < 3; ++i) sample->Grip.Position[i] += world[i];
        return;
    }
    if (pattern.Kind == 1) {
        const VrBladeGeometry blade = VrSwordBlade(4000.0F);
        const float d[3] = {blade.Tip[0] - blade.Base[0], blade.Tip[1] - blade.Base[1], blade.Tip[2] - blade.Base[2]};
        float axis[3] = {0.0F, d[2], -d[1]};   // The blade's line x the grip's x
        float length = std::sqrt(Dot3(axis, axis));
        if (length < 0.2F * std::sqrt(Dot3(d, d))) axis[0] = -d[2], axis[1] = 0.0F, axis[2] = d[0], length = std::sqrt(Dot3(axis, axis));
        if (length < 1.0e-6F) return;
        const float half = 0.5F * pattern.B * 0.0174532925F * static_cast<float>(std::sin(t * 6.28318530718 * pattern.A));
        const float turn[4] = {axis[0] / length * std::sin(half), axis[1] / length * std::sin(half), axis[2] / length * std::sin(half),
                               std::cos(half)};
        float turned[4];
        QuatMultiply(sample->Grip.Orientation, turn, turned);
        for (int i = 0; i < 4; ++i) sample->Grip.Orientation[i] = turned[i];
    } else {
        const bool push = pattern.Kind == 2;
        const float span = push ? pattern.A : pattern.B, speed = std::max(0.01F, push ? pattern.B : pattern.A);
        const float k = static_cast<float>(triangle(t, span / speed, push ? 0.3 : 0.5));
        const float local[3] = {push ? 0.0F : span * (0.5F - k), 0.0F, push ? -span * k : 0.0F};
        float world[3];
        Fast::Vr::Rotate(sample->Grip.Orientation, local, world);
        for (int i = 0; i < 3; ++i) sample->Grip.Position[i] += world[i];
    }
}

} // namespace

// TRIAEVUM_VR_TEST_SWORD_AT="<actor id hex>:<ahead>:<right>:<nth>:<after seconds>": from that time on (the fake hands'
// clock) Link stands, held there every frame, `ahead` units before the nth nearest actor of that id (0 the nearest),
// along the view's heading, `right` units to its right - a target put under the fake hands' swings (memory writes
// only). With TRIAEVUM_VR_COMBAT_TRACE the target's place against the blade is printed once a second.
void TestSwordAt(oot3d::recomp::a32::MemoryBus& memory, uint32_t play, uint32_t player) {
    struct Want {
        bool On = false;
        unsigned Id = 0U;
        float Ahead = 30.0F, Right = 0.0F, After = 30.0F;
        int Nth = 0;
    };
    static const Want want = [] {
        Want w;
        const char* text = std::getenv("TRIAEVUM_VR_TEST_SWORD_AT");
        w.On = text != nullptr && std::sscanf(text, "%x:%f:%f:%d:%f", &w.Id, &w.Ahead, &w.Right, &w.Nth, &w.After) >= 1;
        return w;
    }();
    static uint32_t target = 0U;
    static float stand[3] = {};
    static uint16_t standYaw = 0U;
    static double told = -1.0;
    Fast::Vr::HandSample clock;
    if (!want.On || play == 0U || player == 0U || !Fast::Vr::LatestHand(Fast::Vr::DominantHand(), &clock) || clock.Time < want.After)
        return;
    float link[3];
    if (!ReadFloats(memory, player + 0x28U, link, 3)) return;
    if (target == 0U) {
        std::vector<std::pair<float, uint32_t>> found;
        for (uint32_t category = 0; category < 12U; ++category) {
            uint32_t actor = 0U;
            if (!memory.Read32(play + 0x208CU + 0x0CU + category * 8U + 4U, &actor)) continue;
            for (int guard = 0; actor != 0U && guard < 256; ++guard) {
                uint16_t id = 0U;
                uint32_t next = 0U;
                float at[3];
                if (!memory.Read16(actor, &id) || !memory.Read32(actor + 0x130U, &next) || !ReadFloats(memory, actor + 0x28U, at, 3)) break;
                if (id == want.Id && actor != player) found.emplace_back(std::hypot(at[0] - link[0], at[2] - link[2]), actor);
                actor = next;
            }
        }
        std::sort(found.begin(), found.end());
        static bool counted = false;
        if (!counted) {
            // Once: how many there are, and every kind of actor in the area with its count, to pick targets.
            counted = true;
            std::fprintf(stderr, "TRIAEVUM_VR test sword: %zu actors of id 0x%04X in the area\n", found.size(), want.Id);
            std::map<uint16_t, int> kinds;
            for (uint32_t category = 0; category < 12U; ++category) {
                uint32_t actor = 0U;
                if (!memory.Read32(play + 0x208CU + 0x0CU + category * 8U + 4U, &actor)) continue;
                for (int guard = 0; actor != 0U && guard < 256; ++guard) {
                    uint16_t id = 0U;
                    uint32_t next = 0U;
                    if (!memory.Read16(actor, &id) || !memory.Read32(actor + 0x130U, &next)) break;
                    ++kinds[id];
                    actor = next;
                }
            }
            std::string text;
            char item[24];
            for (const auto& [id, count] : kinds) std::snprintf(item, sizeof(item), " %X:%d", id, count), text += item;
            std::fprintf(stderr, "TRIAEVUM_VR test sword: the area's actors (id:count):%s\n", text.c_str());
        }
        if (static_cast<size_t>(want.Nth) >= found.size()) return;
        target = found[static_cast<size_t>(want.Nth)].second;
        float at[3], heading = 0.0F;
        if (!ReadFloats(memory, target + 0x28U, at, 3) || !VrBodyHeading(&heading)) {
            target = 0U;
            return;
        }
        const float dx = std::sin(heading), dz = std::cos(heading);
        stand[0] = at[0] - dx * want.Ahead + dz * want.Right, stand[2] = at[2] - dz * want.Ahead - dx * want.Right;
        stand[1] = std::fabs(at[1] - link[1]) < 25.0F ? link[1] : at[1];
        standYaw = static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::atan2(dx, dz) * 32768.0F / 3.14159265358979F)));
        std::fprintf(stderr, "TRIAEVUM_VR test sword: Link held at %.1f %.1f %.1f, %.0f units before actor 0x%04X (0x%08X) at %.1f %.1f %.1f\n",
                     stand[0], stand[1], stand[2], want.Ahead, want.Id, target, at[0], at[1], at[2]);
        // Its neighbours of the same kind, ahead of and to the right of it along the view (a row to sweep), and its
        // cylinders in the collision lists.
        for (size_t index = 0; index < found.size() && index < 8U; ++index) {
            float other[3];
            if (found[index].second == target || !ReadFloats(memory, found[index].second + 0x28U, other, 3)) continue;
            std::fprintf(stderr, "TRIAEVUM_VR test sword: another at %.1f ahead, %.1f right, %.1f up of the target\n",
                         (other[0] - at[0]) * dx + (other[2] - at[2]) * dz, (other[0] - at[0]) * -dz + (other[2] - at[2]) * dx,
                         other[1] - at[1]);
        }
        for (const uint32_t list : {0xCCU, 0x1C0U}) {
            uint32_t count = 0U;
            (void)memory.Read32(play + 0x5C78U + list, &count);
            count = list == 0xCCU ? (count & 0xFFFFU) : count;
            for (uint32_t index = 0; index < std::min<uint32_t>(count, 60U); ++index) {
                uint32_t collider = 0U, owner = 0U;
                uint8_t shape = 0xFFU;
                float dim[6];
                if (memory.Read32(play + 0x5C78U + list + 4U + index * 4U, &collider) && collider != 0U && memory.Read32(collider, &owner) &&
                    owner == target && memory.Read8(collider + 0x15U, &shape) && shape == 1U && ReadFloats(memory, collider + 0x40U, dim, 6))
                    std::fprintf(stderr, "TRIAEVUM_VR test sword: its cylinder in the %s list: radius %.1f, %.1f to %.1f high, at %.1f %.1f\n",
                                 list == 0xCCU ? "can-be-hit" : "bodies", dim[0], dim[4] + dim[2], dim[4] + dim[2] + dim[1], dim[3], dim[5]);
            }
        }
    }
    for (uint32_t base : {0x28U, 0x108U})
        for (int axis = 0; axis < 3; ++axis)
            if (axis != 1 || std::fabs(link[1] - stand[1]) > 40.0F)
                (void)memory.Write32(player + base + static_cast<uint32_t>(axis) * 4U, std::bit_cast<uint32_t>(stand[axis]));
    (void)memory.Write16(player + 0x36U, standYaw);
    (void)memory.Write16(player + 0xBEU, standYaw);
    static const bool trace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
    if (trace && Now() - told > 1.0 && !gCombat.Blade.empty()) {
        told = Now();
        const auto& blade = gCombat.Blade.back();
        float at[3] = {};
        uint16_t id = 0U;
        (void)memory.Read16(target, &id);
        (void)ReadFloats(memory, target + 0x28U, at, 3);
        std::fprintf(stderr, "TRIAEVUM_VR test sword: target 0x%04X at %.1f %.1f %.1f; blade base %.1f %.1f %.1f tip %.1f %.1f %.1f; "
                             "Link %.1f %.1f %.1f\n",
                     id, at[0], at[1], at[2], blade.Base[0], blade.Base[1], blade.Base[2], blade.Tip[0], blade.Tip[1], blade.Tip[2],
                     link[0], link[1], link[2]);
        // Its shapes of every kind, the second and third time: they are listed only once Link stands by it.
        static int shapesTold = 0;
        if (++shapesTold == 2 || shapesTold == 3)
            for (const uint32_t list : {0x00U, 0xCCU, 0x1C0U}) {
                uint32_t count = 0U;
                (void)memory.Read32(play + 0x5C78U + list, &count);
                count = list == 0x1C0U ? count : (count & 0xFFFFU);
                for (uint32_t index = 0; index < std::min<uint32_t>(count, 60U); ++index) {
                    uint32_t collider = 0U, owner = 0U, words[8] = {};
                    uint8_t shape = 0xFFU, flags[4] = {};
                    if (!memory.Read32(play + 0x5C78U + list + 4U + index * 4U, &collider) || collider == 0U ||
                        !memory.Read32(collider, &owner) || owner != target || !memory.Read8(collider + 0x15U, &shape))
                        continue;
                    for (int i = 0; i < 4; ++i) (void)memory.Read8(collider + 0x10U + static_cast<uint32_t>(i), &flags[i]);
                    for (int i = 0; i < 8; ++i) (void)memory.Read32(collider + 0x40U + static_cast<uint32_t>(i) * 4U, &words[i]);
                    std::fprintf(stderr, "TRIAEVUM_VR test sword: its collider in the %s list: shape %u, flags %02X %02X %02X %02X, "
                                         "+0x40: %.1f %.1f %.1f %.1f %.1f %.1f %.1f %.1f\n",
                                 list == 0U ? "attacks" : list == 0xCCU ? "can-be-hit" : "bodies", shape, flags[0], flags[1], flags[2],
                                 flags[3], std::bit_cast<float>(words[0]), std::bit_cast<float>(words[1]), std::bit_cast<float>(words[2]),
                                 std::bit_cast<float>(words[3]), std::bit_cast<float>(words[4]), std::bit_cast<float>(words[5]),
                                 std::bit_cast<float>(words[6]), std::bit_cast<float>(words[7]));
                }
            }
    }
    // While a swing's window is open: how near the target's can-be-hit shape the hit lines come (the blade), and how
    // near the part of their line between the hand (model x 0) and the blade's start comes (the hilt) - units, 0 = in it.
    if (trace && gCombat.State.WindowOpen && !gCombat.Blade.empty() && gCombat.Blade.back().HitValid && gHeldAction >= 3U && gHeldAction <= 5U) {
        uint32_t count = 0U, collider = 0U;
        (void)memory.Read32(play + 0x5C78U + 0xCCU, &count);
        for (uint32_t index = 0; index < std::min<uint32_t>(count & 0xFFFFU, 60U) && collider == 0U; ++index) {
            uint32_t c = 0U, owner = 0U;
            if (memory.Read32(play + 0x5C78U + 0xD0U + index * 4U, &c) && c != 0U && memory.Read32(c, &owner) && owner == target) collider = c;
        }
        float start = 0.0F, tip = 0.0F;
        HeldBladeSpan(gHeldAction, &start, &tip);
        const auto& s = gCombat.Blade.back();
        if (collider != 0U) {
            const float nowhere[3] = {};
            float blade = std::numeric_limits<float>::infinity(), hilt = blade, reach = 0.0F;
            for (int line = 0; line < 2; ++line) {
                (void)ColliderDistance(memory, collider, s.Hit[line][0], s.Hit[line][1], nowhere, &blade, &reach);
                // The line's x runs from `start` (its first end) to the tip with its reach aid: x = 0 lies behind it.
                const float span = tip + gHitLineAid - start;
                float hand[3];
                for (int a = 0; a < 3; ++a) hand[a] = s.Hit[line][0][a] - (s.Hit[line][1][a] - s.Hit[line][0][a]) * (span > 1.0F ? start / span : 0.0F);
                (void)ColliderDistance(memory, collider, hand, s.Hit[line][0], nowhere, &hilt, &reach);
            }
            std::fprintf(stderr, "TRIAEVUM_VR test sword: swing %u, the target's shape %.2f units from the hit lines (the blade from x %.0f), "
                                 "%.2f from the hilt's stretch (x 0 to %.0f)\n",
                         gCombat.State.Serial, blade, start, hilt, start);
        }
    }
}
// ---------------------------------------------------------------------------------------------------------------

// The slingshot's mesh, as the bow's (BowMeshCalibration): turned about its handle so that its fork faces the shot (the
// grip's -Y, Majora's Mask VR's bow layout); on the plain calibration the fork stands a good way round from it.
// TRIAEVUM_VR_SLING_MESH_TURN=<degrees> overrides it for tests.
mmvr::Matrix SlingMeshCalibration(int controller) {
    // Tests: TRIAEVUM_VR_SLING_MESH="<turn about the handle>,<lean, about model z>,<lean about y>,<order 0|1>".
    struct Turns {
        float Turn = 0.0F, LeanZ = 0.0F, LeanY = 0.0F;
        int Order = 0;
    };
    static const Turns turns = [] {
        Turns out;
        if (const char* value = std::getenv("TRIAEVUM_VR_SLING_MESH"))
            (void)std::sscanf(value, "%f,%f,%f,%d", &out.Turn, &out.LeanZ, &out.LeanY, &out.Order);
        else if (const char* turn = std::getenv("TRIAEVUM_VR_SLING_MESH_TURN"))
            out.Turn = static_cast<float>(std::strtod(turn, nullptr));
        return out;
    }();
    const mmvr::Matrix lean = mmvr::Multiply(AxisRotation(2, turns.LeanZ * kDegrees), AxisRotation(1, turns.LeanY * kDegrees));
    const mmvr::Matrix turn = AxisRotation(0, turns.Turn * kDegrees);
    return mmvr::Multiply(turns.Order == 0 ? mmvr::Multiply(turn, lean) : mmvr::Multiply(lean, turn), BowCalibration(controller));
}

// The middle of the slingshot's fork, between its prongs' tips where the band's pouch rests (world space): the point
// the player sights through. The line of the two grips passes a hand's height under the fork, so the seed is aimed
// through this point instead. From the grip, in the grip's own axes (x to the right, -y the shot, -z up the handle), it
// lies 1.34 units right (as held in the left controller: mirrored in the right), 1.9 ahead and 4.7 up - game units, the
// model's own size whatever the world's scale. TRIAEVUM_VR_SLING_FORK="x,y,z" overrides them for tests.
bool SlingFork(float fork[3]) {
    static const std::array<float, 3> local = [] {
        std::array<float, 3> out{1.34F, -1.9F, -4.7F};
        if (const char* value = std::getenv("TRIAEVUM_VR_SLING_FORK"))
            (void)std::sscanf(value, "%f,%f,%f", &out[0], &out[1], &out[2]);
        return out;
    }();
    const int hand = 1 - Fast::Vr::DominantHand();
    Fast::Vr::HandSample sample;
    if (!FrameHand(hand, &sample) || !sample.Valid) return false;
    const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
    // In the right controller the mesh is not the left's mirror image (its trim turns the same way in both): worked
    // back through the calibration, the fork's middle is there.
    static const bool given = std::getenv("TRIAEVUM_VR_SLING_FORK") != nullptr;
    const std::array<float, 3> held = hand == Fast::Vr::kLeftHand ? local
                                      : given ? std::array<float, 3>{-local[0], local[1], local[2]} : std::array<float, 3>{0.01F, -1.9F, -4.89F};
    const float offset[3] = {held[0] / units, held[1] / units, held[2] / units};
    float turned[3], point[3];
    Fast::Vr::Rotate(sample.Grip.Orientation, offset, turned);
    for (int axis = 0; axis < 3; ++axis) point[axis] = sample.Grip.Position[axis] + turned[axis];
    if (!VrTrackingPointToWorld(point, fork)) return false;
    static const bool trace = std::getenv("TRIAEVUM_VR_SLING_TRACE") != nullptr;
    static double next = 0.0;
    if (trace && Now() >= next) {
        next = Now() + 1.0;
        float grip[3] = {};
        (void)VrTrackingPointToWorld(sample.Grip.Position, grip);
        std::fprintf(stderr, "TRIAEVUM_VR sling: grip %.2f %.2f %.2f, fork's middle %.2f %.2f %.2f (%.1f units a metre)\n", grip[0], grip[1],
                     grip[2], fork[0], fork[1], fork[2], units);
    }
    return true;
}

// The bow's aim, as Majora's Mask VR's (Bow.cpp UpdateBow): the bow model in the bow hand (the off controller); the
// string's rest, (-35, -395, 0) in it, and its +Y, the shot's line.
bool BowAim(float anchor[3], float direction[3], bool beside = true) {
    const int bowHand = 1 - Fast::Vr::DominantHand();
    float bow[12];
    if (!HandTarget(BowCalibration(bowHand), bowHand, bow)) return false;
    for (int r = 0; r < 3; ++r) anchor[r] = bow[r * 4 + 0] * -35.0F + bow[r * 4 + 1] * -395.0F + bow[r * 4 + 3];
    const float length = std::sqrt(bow[1] * bow[1] + bow[5] * bow[5] + bow[9] * bow[9]);
    if (!(length > 0.0F)) return false;
    for (int r = 0; r < 3; ++r) direction[r] = bow[r * 4 + 1] / length;
    // The arrow lies beside the bow, on the drawing hand's side of the grip: its line is moved across the bow (the
    // bow's z, away from its limbs and the arrow's line) by kArrowBeside world units, towards the string hand; the aim,
    // the shot and the reticle move with it. TRIAEVUM_VR_ARROW_BESIDE=<units> overrides it for tests.
    const bool besideArrow = beside;
    static const float besideUnits = [] {
        const char* value = std::getenv("TRIAEVUM_VR_ARROW_BESIDE");
        return value != nullptr ? static_cast<float>(std::strtod(value, nullptr)) : kArrowBeside;
    }();
    float across[3] = {bow[2], bow[6], bow[10]};
    const float acrossLength = std::sqrt(across[0] * across[0] + across[1] * across[1] + across[2] * across[2]);
    // "Right" is the head's right for a bow in the left hand; the left when left-handed.
    Fast::Vr::HeadState head;
    float rightWorld[3];
    if (besideArrow && besideUnits != 0.0F && acrossLength > 0.0F && Fast::Vr::LatestHead(&head)) {
        const float rightLocal[3] = {1.0F, 0.0F, 0.0F};
        float rightTracking[3];
        Fast::Vr::Rotate(head.Head.Orientation, rightLocal, rightTracking);
        if (VrTrackingDirectionToWorld(rightTracking, rightWorld)) {
            const float toward = rightWorld[0] * across[0] + rightWorld[1] * across[1] + rightWorld[2] * across[2];
            const float sign = (toward < 0.0F ? -1.0F : 1.0F) * (Fast::Vr::CurrentSettings().LeftHanded ? -1.0F : 1.0F);
            for (int r = 0; r < 3; ++r) anchor[r] += across[r] / acrossLength * besideUnits * sign;
        }
    }
    return true;
}

// The slingshot's band (Majora's Mask VR has no slingshot; this one is forgiving): the dominant trigger pulled (or
// already held) with that hand within 30 cm of the slingshot's hand takes it. Drawn away in any direction (the hands'
// distance, full at 40 cm) and let go with the hands at least 12 cm apart and 4 cm further than where it was taken, it
// shoots along the hands' line (from the band hand through the slingshot). The seed is in the band hand meanwhile.
constexpr float kSlingGrabMetres = 0.30F, kSlingMinimumMetres = 0.12F, kSlingDrawnMetres = 0.04F,
                kSlingFullMetres = 0.40F;
struct SlingBand {
    float GrabMetres = 0.0F;
    double LastShot = -100.0;
    bool LineValid = false;      // the last shot's line (world): the seed leaves along it
    float From[3] = {}, Direction[3] = {};
    double LineTime = -1.0;
};
SlingBand gSling;

// The band hand and the slingshot hand (world), and the line from one through the other.
bool SlingHands(float band[3], float fork[3], float direction[3]) {
    const int dominant = Fast::Vr::DominantHand();
    Fast::Vr::HandSample bandHand, forkHand;
    if (!FrameHand(dominant, &bandHand) || !bandHand.Valid || !FrameHand(1 - dominant, &forkHand) ||
        !forkHand.Valid || !VrTrackingPointToWorld(bandHand.Grip.Position, band) ||
        !SlingFork(fork))   // The fork's middle, not the hand under it
        return false;
    const float d[3] = {fork[0] - band[0], fork[1] - band[1], fork[2] - band[2]};
    const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    float anchor[3];
    if (length < 1.0F) return BowAim(anchor, direction);   // The hands together: along the slingshot
    for (int axis = 0; axis < 3; ++axis) direction[axis] = d[axis] / length;
    return true;
}

// One band sample (the hands' distance, metres): true when it is let go to shoot.
bool UpdateSlingBand(mmvr::BowDraw& draw, double now, float trigger, float metres) {
    if (!draw.drawing) {
        if (trigger > 0.65F && metres <= kSlingGrabMetres && now - gSling.LastShot >= 0.3) {
            draw.drawing = true;
            gSling.GrabMetres = metres;
        }
    } else if (trigger < 0.25F) {
        draw.drawing = false;
        draw.pull = std::clamp(metres / kSlingFullMetres, 0.0F, 1.0F);
        const bool fire = metres >= kSlingMinimumMetres && metres - gSling.GrabMetres >= kSlingDrawnMetres;
        if (fire) gSling.LastShot = now;
        return fire;
    } else if (metres > 1.2F) {
        draw.Cancel();   // The hand has gone: let go of it
        return false;
    }
    if (draw.drawing) draw.pull = std::clamp(metres / kSlingFullMetres, 0.0F, 1.0F);
    return false;
}

// The bow's line as its string was let go (from the string's rest, along the bow): the shot's line.
struct BowShotLine {
    bool Valid = false;
    double Time = -1.0;
    float From[3] = {}, Direction[3] = {};
};
BowShotLine gBowShot;

// The bow's (or the slingshot's) shots left, as the game's nock reads them: a minigame's count, else the play state's,
// else the item's inventory count (-1 unknown).
int BowAmmo(oot3d::recomp::a32::MemoryBus& memory, uint32_t play) {
    if (gBow.Slot == kGallerySlot) return GalleryShots(memory, play);
    uint16_t minigame = 0U;
    uint32_t age = 0U;
    if (play == 0U || !memory.Read16(0x00588E58U + 0x94U, &minigame) || !memory.Read32(0x00587958U + 4U, &age))
        return -1;
    if (minigame == 1U) {
        uint16_t count = 0U;
        return memory.Read16(play + 0x2E1CU, &count) ? static_cast<int16_t>(count) : -1;
    }
    uint8_t count = 0U, slot = 0U;
    (void)memory.Read8(play + 0x5C74U, &count);
    int ammo = static_cast<int8_t>(count);
    const uint32_t item = age != 0U ? 6U : 3U;
    if (ammo == 0 && memory.Read8(0x0053CC44U + item, &slot) && memory.Read8(0x005879FEU + slot, &count))
        ammo = static_cast<int8_t>(count);
    return ammo;
}


// The count the reticle shows: one less as soon as a shot leaves, so that the counter visibly drops at once, until the
// game's own count catches up (a frame or two, as the arrow or seed is spawned), for at most a second.
int gAmmoAfterShot = -1;
double gAmmoShotAt = -1.0;
void NoteBowShot(oot3d::recomp::a32::MemoryBus& memory, uint32_t play) {
    const int ammo = BowAmmo(memory, play);
    if (ammo > 0) gAmmoAfterShot = ammo - 1, gAmmoShotAt = Now();
}
int ShownAmmo(oot3d::recomp::a32::MemoryBus& memory, uint32_t play) {
    const int ammo = BowAmmo(memory, play);
    if (gAmmoShotAt >= 0.0 && Now() - gAmmoShotAt < 1.0 && ammo > gAmmoAfterShot) return gAmmoAfterShot;
    gAmmoShotAt = -1.0;
    return ammo;
}
// An arrow (or seed) of Link's on the bow, as Majora's Mask VR's: held, on the bow's line with its nock where the
// string hand pulls it to (ArrowPose: the arrow's origin 20 units ahead of the nock); shot, from the string's rest
// along the bow (where the reticle shows). A seed (its params 9) is in the band hand, and is shot along the hands' line
// as it was let go.
bool PoseArrow(oot3d::recomp::a32::MemoryBus& memory, uint32_t arrow, bool held) {
    float anchor[3], d[3];
    uint16_t params = 0U;
    float from[3];
    if (memory.Read16(arrow + 0x1CU, &params) && params == 9U) {
        float band[3], fork[3];
        if (!held && gSling.LineValid && Now() - gSling.LineTime < 1.0) {
            for (int axis = 0; axis < 3; ++axis) from[axis] = gSling.From[axis], d[axis] = gSling.Direction[axis];
        } else if (SlingHands(band, fork, d)) {
            // A little ahead of the hand, in its fingers; on the slingshot until the band is taken.
            const float* at = gBow.Draw.drawing ? band : fork;
            for (int axis = 0; axis < 3; ++axis) from[axis] = at[axis] + d[axis] * 1.5F;
        } else {
            return false;
        }
    } else if (!held && gBowShot.Valid && Now() - gBowShot.Time < 1.0) {
        // Shot: along the line the bow had as the string was let go (Majora's Mask VR saves it then; the game flies the
        // arrow a frame later, the hands moving on).
        for (int axis = 0; axis < 3; ++axis) from[axis] = gBowShot.From[axis], d[axis] = gBowShot.Direction[axis];
    } else {
        if (!BowAim(anchor, d)) return false;
        for (int axis = 0; axis < 3; ++axis) from[axis] = anchor[axis];
        if (held) {
            float pull = 0.0F, hand[3];
            Fast::Vr::HandSample draw;
            if (gBow.Draw.drawing && FrameHand(Fast::Vr::DominantHand(), &draw) && draw.Valid &&
                VrTrackingPointToWorld(draw.Grip.Position, hand))
                pull = std::clamp((anchor[0] - hand[0]) * d[0] + (anchor[1] - hand[1]) * d[1] +
                                      (anchor[2] - hand[2]) * d[2],
                                  0.0F, 21.97F);
            // Its base on the nock: the arrow model's nock end is 10 units behind its origin (zelda_keep.zar
            // arrow_model.cmb, 1000 model units at the game's 0.01). Majora's Mask VR's 20 is for its own arrow and
            // would leave the base 10 units ahead of the string.
            for (int axis = 0; axis < 3; ++axis) from[axis] += d[axis] * (kArrowNockBehind * kArrowLength - pull);
        }
    }
    constexpr float kToBinary = 32768.0F / 3.14159265358979F;
    const int16_t yaw = static_cast<int16_t>(std::lround(std::atan2(d[0], d[2]) * kToBinary));
    const int16_t pitch = static_cast<int16_t>(std::lround(std::atan2(-d[1], std::hypot(d[0], d[2])) * kToBinary));
    for (int axis = 0; axis < 3; ++axis)
        (void)memory.Write32(arrow + 0x28U + static_cast<uint32_t>(axis) * 4U, std::bit_cast<uint32_t>(from[axis]));
    // The arrow is lengthened for VR's scale while on the string, so that the arrowhead's base rests on the bow's grip
    // at the full draw: its scale along its length (z) is kArrowLength times its others; once shot, it is back to the
    // game's own.
    if (params != 9U) {
        uint32_t scaleBits = 0U;
        if (memory.Read32(arrow + 0x54U, &scaleBits)) {
            const float scale = std::bit_cast<float>(scaleBits);
            (void)memory.Write32(arrow + 0x5CU, std::bit_cast<uint32_t>(held ? scale * kArrowLength : scale));
        }
    }
    for (uint32_t rot : {0x34U, 0xBCU}) {
        (void)memory.Write16(arrow + rot, static_cast<uint16_t>(pitch));
        (void)memory.Write16(arrow + rot + 2U, static_cast<uint16_t>(yaw));
        (void)memory.Write16(arrow + rot + 4U, 0U);
    }
    return true;
}

uint32_t gHeldArrow = 0U;   // The arrow Link holds (heldActor while it is an EnArrow of his)

// The physical bow's own arrow (as Majora's Mask VR's: no native aim, which would stand Link still): the draw asks,
// ApplyVrBowArrow does it between frames with the game's own pieces (the nock's checks and spawn, its release for the
// shot and the ammo).
enum class ArrowRequest { None, Nock, Shoot, Remove };
ArrowRequest gArrowRequest = ArrowRequest::None;
uint32_t gOwnArrow = 0U;
int gOwnArrowType = -1;      // its EnArrow type: 3..5 fire, ice, light (their magic spent as it is shot)
// The bow's arrows changed by a short squeeze of the dominant grip (UpdateBowPhysics): the bow's item with them (0x03
// plain, 0x38 fire, 0x39 ice, 0x3A light), used between frames (ApplyVrBowArrow).
uint8_t gArrowSwap = 0U;
// The game changes Link's held action a few frames afterwards: until then the arrow taken off waits, and a new one is
// put on once his held action is the new arrows' (8 plain .. 11 light), if still drawing.
int gSwapAction = -1;
double gSwapUntil = 0.0;
bool gSwapRenock = false;
bool gNockWaits = false;     // a magic arrow due on the drawn string as soon as the magic meter has settled
bool gArrowBuzz = false;     // the game's error sound is due: not enough magic for the arrows asked for (ApplyVrBowArrow)

bool BowItem(uint8_t item) { return item == 0x03U || item == 0x06U || (item >= 0x38U && item <= 0x3AU); }

// The bow's arrows (0 plain, 1 fire, 2 ice, 3 light) put on it: its item in the save (0x587958+0x8C slot 3), on its item
// buttons and from over the shoulder, then used between frames (ApplyVrBowArrow). With `renock`, one of them goes on the
// string once they are in hand, if it is still drawn.
constexpr uint8_t kBowItems[4] = {0x03U, 0x38U, 0x39U, 0x3AU};
void PutBowArrows(oot3d::recomp::a32::MemoryBus& memory, int kind, bool renock) {
    const uint8_t item = kBowItems[kind];
    (void)memory.Write8(0x00587958U + 0x8CU + 3U, item);
    for (uint32_t button = 1U; button <= 4U; ++button) {
        uint8_t on = 0U;
        if (memory.Read8(0x00587958U + 0x80U + button, &on) && on != 0x06U && BowItem(on))
            (void)memory.Write8(0x00587958U + 0x80U + button, item);
    }
    if (gHolsterBow != 0U) gHolsterBow = item;
    gArrowSwap = item;
    gSwapAction = 8 + kind;
    gSwapUntil = Now() + 1.5;
    gSwapRenock = renock;
}

// Whether there is magic for the bow's arrows of a kind (1 fire, 2 ice, 3 light), as the game's Magic_RequestChange
// (0x3318BC) has it: the magic meter owned (save +0x4E) and the magic (+0x47) at least their cost (0x53A099). Wait: there
// is enough, once the meter has settled from what was last spent or given (its state +0x1580, 0 when still; magic on its
// way up or down ends at +0x1588). The Lens of Truth (state 7) keeps the magic to itself while it is on.
enum class ArrowMagic { Ready, Wait, Short };
ArrowMagic MagicForArrows(oot3d::recomp::a32::MemoryBus& memory, int kind) {
    uint8_t cost = 0U, meter = 0U, magicBits = 0U;
    uint16_t state = 0U, targetBits = 0U;
    if (kind < 1 || kind > 3 || !memory.Read8(0x0053A099U + static_cast<uint32_t>(kind - 1), &cost) ||
        !memory.Read8(0x00587958U + 0x4EU, &meter) || !memory.Read8(0x00587958U + 0x47U, &magicBits) ||
        !memory.Read16(0x00587958U + 0x1580U, &state) || !memory.Read16(0x00587958U + 0x1588U, &targetBits) || meter == 0U ||
        state == 7U)
        return ArrowMagic::Short;
    if (state == 8U || state == 9U) return ArrowMagic::Wait;   // The meter filling as a file begins
    const bool moving = state == 1U || state == 2U || state == 4U || state == 6U || state == 10U;
    const int magic = moving ? static_cast<int16_t>(targetBits) : static_cast<int8_t>(magicBits);
    if (magic < static_cast<int>(cost)) return ArrowMagic::Short;
    return state == 0U ? ArrowMagic::Ready : ArrowMagic::Wait;
}

// The VR-nocked arrow still on the string: an EnArrow (id 0x16) whose parent is Link.
bool OwnArrowHeld(oot3d::recomp::a32::MemoryBus& memory, uint32_t player) {
    uint32_t id = 0U, parent = 0U;
    return gOwnArrow != 0U && player != 0U && memory.Read32(gOwnArrow, &id) && (id & 0xFFFFU) == 0x16U &&
           memory.Read32(gOwnArrow + 0x124U, &parent) && parent == player;
}

// What goes with Link's hands without being on their bones, for the late re-pose (Fast::Vr::DrawnHands), at his last bone:
// the Deku Stick on that bone (`last`, its matrix), the string on the one before it, the arrow or seed on it with a magic
// arrow's glow, the hookshot's hook in the hand, and once fired its chain, which the game draws from the hook to
// player + 0x1240. False while he carries a thing drawn apart from his model that has no hand of its own here (a bomb, a
// pot): his hands stay as the frame has them.
bool NoteHandThings(oot3d::recomp::a32::MemoryBus& memory, uint32_t player, uint8_t held, uint32_t last) {
    static uint32_t hook = 0U;   // the hookshot's, known from the hand: fired, it is held no longer
    auto& frame = gHandFrame;
    const bool hookshot = held == 16U || held == 17U;
    if (!hookshot) hook = 0U;
    float bone[12];
    // The game puts the stick's bone on the left hand's (16) in this very callback, after this: at this place of it
    uint8_t action = 0U;
    if (memory.Read8(player + 0x1ACU, &action) && action == 6U && ReadMatrix(memory, last - 8U * 0x30U, bone)) {
        constexpr float kStickInHand[3] = {-428.26F, 267.2F, -33.82F};   // 0x4C204C, 0x4C2048, 0x4C2044
        for (int row = 0; row < 3; ++row)
            frame.Stick[row] = bone[row * 4] * kStickInHand[0] + bone[row * 4 + 1] * kStickInHand[1] +
                               bone[row * 4 + 2] * kStickInHand[2] + bone[row * 4 + 3];
        frame.StickValid = true;
    }
    if (held >= 8U && held <= 15U && ReadMatrix(memory, last - 0x30U, bone) && bone[0] * bone[0] + bone[4] * bone[4] + bone[8] * bone[8] > 1.0e-12F) {
        for (int axis = 0; axis < 3; ++axis) frame.String[axis] = bone[axis * 4 + 3];
        frame.StringValid = true;
    }
    uint32_t actor = 0U, id = 0U;
    if (!memory.Read32(player + 0x1224U, &actor)) return false;
    // The arrow put on the string here is a child of his, not always what the game has him holding
    if (actor == 0U && OwnArrowHeld(memory, player)) actor = gOwnArrow;
    if (actor != 0U) {
        uint16_t params = 0U;
        if (!memory.Read32(actor, &id)) return false;
        id &= 0xFFFFU;
        if (id == 0x66U) {
            hook = actor;
            frame.Things[0] = {actor, 1};
            return true;
        }
        if (id != 0x16U || !memory.Read16(actor + 0x1CU, &params) || params == 10U) return false;
        const int side = params == 9U && gBow.Draw.drawing ? 0 : 1;   // A seed is in the band hand while drawn (PoseArrow)
        frame.Things[0] = {actor, side};
        uint32_t glow = 0U;
        if (memory.Read32(actor + 0x128U, &glow) && glow != 0U && memory.Read32(glow, &id) && (id & 0xFFFFU) >= 0x10AU &&
            (id & 0xFFFFU) <= 0x10CU)
            frame.Things[1] = {glow, side};
        return true;
    }
    if (hook != 0U && memory.Read32(hook, &id) && (id & 0xFFFFU) == 0x66U) {
        bool known = true;
        for (uint32_t axis = 0; axis < 3U; ++axis) {
            uint32_t at = 0U, end = 0U;
            known = known && memory.Read32(hook + 0x28U + axis * 4U, &at) && memory.Read32(player + 0x1240U + axis * 4U, &end);
            frame.ChainHook[axis] = std::bit_cast<float>(at), frame.ChainHand[axis] = std::bit_cast<float>(end);
            known = known && std::isfinite(frame.ChainHook[axis]) && std::isfinite(frame.ChainHand[axis]);
        }
        frame.ChainValid = known;
        if (known) frame.Things[0] = {hook, Fast::Vr::kChainMotion};
    }
    return true;
}

// Aim smoothing for each picture's late grip (Fast::Vr::SetLateGripFilter, render thread): the filter the frame's own
// went through, so that the weapon and its marker settle where the shot will go.
void SteadyLateGrip(const Fast::Vr::DrawnHand& hand, Fast::Vr::Pose* grip) {
    static Oot3dVr::AimFilter filter[2];
    if (hand.Controller < 0 || hand.Controller > 1) return;
    Fast::Vr::HandSample sample;
    sample.Valid = true;
    sample.Grip = *grip;
    sample.Time = Now();
    filter[hand.Controller].apply(sample, hand.Steadied, 100.0F - Fast::Vr::CurrentSettings().AimSmoothing, true);
    *grip = sample.Grip;
}

// The bow's reticle (Majora's Mask VR's, on by default): the game's hookshot reticle along the bow. For his bow hand's
// post-limb draw, Link holds the longshot (its reach): that bone's hookshot code draws the reticle along the hand's +Y,
// the bow's shot, until his next bone draws.
uint32_t gReticlePlayer = 0U;
uint8_t gReticleItem = 0U;
float gAimHand[12] = {};      // the right-hand bone's world matrix, last drawn (ApplyVrAimMarker)
double gAimHandAt = -1.0;
Fast::Vr::HandSample gAimHandGrip;   // the dominant hand's sample that placed it (the hookshot's hand)
bool gAimOurs = false;        // The VR aim marker is shown: the game's own reticle is held back

void EndBowReticle(oot3d::recomp::a32::MemoryBus& memory) {
    if (gReticlePlayer == 0U) return;
    (void)memory.Write8(gReticlePlayer + kPlayerHeldItemAction, gReticleItem);
    gReticlePlayer = 0U;
}

// The shield in the hand: its quad from the game's own corners (0x53CA6C, the right hand's model space) on the hand's
// matrix, as Link is drawn; queued for the collision check just before it tests the attacks (QueueShield,
// kAttackCheckCall).
double gShieldPlacedAt = -1.0;
// The off hand's bone as the shield was last placed on it (RegisterShield): model units to the world.
float gShieldBone[12] = {};
uint8_t gShieldBoneKind = 0U;
bool gShieldBoneChild = false;
// Tests (CheckDrawnSwordAtShield): the sword hand's bone and the shield's as both were drawn in one frame.
float gDrawnSwordHand[12] = {};
float gDrawnShieldBone[12] = {};
uint8_t gDrawnShieldKind = 0U;
bool gDrawnPairChecked = true;
// The shield's matrix as the hand holds it (RegisterShield), put back where the game would read it. Link's own draw
// sets his shield's matrix again after the hand's (the shield on his back, from his sheath's limb; a rock rebounded
// along that matrix would go on through him), so it is rewritten before the attacks are tested (the rocks and nuts
// rebound in the actors' update after them) and as each later actor is drawn (the Mirror Shield's light beams).
float gShieldMatrix[12] = {};
uint32_t gShieldMatrixPlayer = 0U;
// Its centre in the world, and its reach from there (half its longer side): the beams are tested against it.
float gShieldCentre[3] = {};
float gShieldReach = 0.0F;
void WriteShieldMatrix(oot3d::recomp::a32::MemoryBus& memory, uint32_t player) {
    if (player == 0U || player != gShieldMatrixPlayer || !gCombat.ShieldInHand || gShieldPlacedAt < 0.0 ||
        Now() - gShieldPlacedAt > 0.25)
        return;
    for (int word = 0; word < 12; ++word)
        (void)memory.Write32(player + kPlayerShieldMatrix + static_cast<uint32_t>(word) * 4U,
                             std::bit_cast<uint32_t>(gShieldMatrix[word]));
}
void RegisterShield(oot3d::recomp::a32::MemoryBus& memory, uint32_t play, uint32_t player, uint32_t handMatrix) {
    (void)play;
    constexpr float kCorners[4][3] = {{-4500.0F, -3000.0F, -850.0F}, {1500.0F, -3000.0F, -850.0F},
                                      {-4500.0F, 3000.0F, -850.0F}, {1500.0F, 3000.0F, -850.0F}};
    constexpr uint32_t kShield = 0x1568U;
    float m[12];
    if (!ReadMatrix(memory, handMatrix, m)) return;
    const uint32_t quad = player + kShield;
    float corners[4][3];
    for (int corner = 0; corner < 4; ++corner) {
        for (int r = 0; r < 3; ++r)
            corners[corner][r] = m[r * 4 + 0] * kCorners[corner][0] + m[r * 4 + 1] * kCorners[corner][1] +
                                 m[r * 4 + 2] * kCorners[corner][2] + m[r * 4 + 3];
        for (int axis = 0; axis < 3; ++axis)
            (void)memory.Write32(quad + 0x40U + static_cast<uint32_t>(corner * 12 + axis * 4),
                                 std::bit_cast<uint32_t>(corners[corner][axis]));
    }
    // Collider_SetQuadVertices' midpoints: dc (corners 3, 2) and ba (1, 0), whole units.
    for (int axis = 0; axis < 3; ++axis) {
        const auto mid = [](float a, float b) { return static_cast<uint16_t>(static_cast<int16_t>((a + b) * 0.5F)); };
        (void)memory.Write16(quad + 0x70U + static_cast<uint32_t>(axis) * 2U, mid(corners[3][axis], corners[2][axis]));
        (void)memory.Write16(quad + 0x76U + static_cast<uint32_t>(axis) * 2U, mid(corners[1][axis], corners[0][axis]));
    }
    // The shield's collision type for the one held (0x53C938: Deku wood, the others metal).
    uint8_t shieldKind = 0U;
    (void)memory.Read8(player + 0x1A6U, &shieldKind);
    constexpr uint8_t kShieldColType[4] = {9U, 11U, 9U, 9U};
    gShieldKind = shieldKind & 3U;   // The sword against it: a wooden shield's knock, a metal one's ring (SwordStruck)
    (void)memory.Write8(quad + 0x14U, kShieldColType[shieldKind & 3U]);
    // The shield's matrix (player+0x243C, 3x4): what the game sends a rock or a nut back along (Matrix_MtxFToYXZRotS's
    // yaw of its z axis, plus half a turn: during the game's guard its z faces back at Link) and what the Mirror Shield
    // reflects light off. Its z is the quad's face turned back towards Link (the face points away from his middle,
    // between his feet and head), y as near the world's up as the face allows; the hand's scale and place. The hand's
    // own matrix would send a rebounded rock on through Link.
    {
        float feet[3] = {}, head[3] = {};
        bool known = true;
        for (int axis = 0; axis < 3; ++axis) {
            uint32_t a = 0U, b = 0U;
            known = known && memory.Read32(player + 0x28U + static_cast<uint32_t>(axis) * 4U, &a) &&
                    memory.Read32(player + 0x3CU + static_cast<uint32_t>(axis) * 4U, &b);
            feet[axis] = std::bit_cast<float>(a), head[axis] = std::bit_cast<float>(b);
        }
        const auto sub = [](const float a[3], const float b[3], float out[3]) {
            for (int axis = 0; axis < 3; ++axis) out[axis] = a[axis] - b[axis];
        };
        const auto cross = [](const float u[3], const float v[3], float out[3]) {
            out[0] = u[1] * v[2] - u[2] * v[1], out[1] = u[2] * v[0] - u[0] * v[2], out[2] = u[0] * v[1] - u[1] * v[0];
        };
        const auto dot = [](const float u[3], const float v[3]) { return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]; };
        const auto normalise = [&](float v[3]) {
            const float length = std::sqrt(dot(v, v));
            if (!(length > 1.0e-6F)) return false;
            for (int axis = 0; axis < 3; ++axis) v[axis] /= length;
            return true;
        };
        float e1[3], e2[3], face[3], centre[3], middle[3], away[3];
        sub(corners[1], corners[0], e1);
        sub(corners[2], corners[0], e2);
        gShieldReach = 0.5F * std::max(std::sqrt(dot(e1, e1)), std::sqrt(dot(e2, e2)));
        cross(e1, e2, face);
        for (int axis = 0; axis < 3; ++axis) {
            centre[axis] = (corners[0][axis] + corners[3][axis]) * 0.5F;
            gShieldCentre[axis] = centre[axis];
            middle[axis] = (feet[axis] + head[axis]) * 0.5F;
        }
        sub(centre, middle, away);
        const float scale = std::sqrt(m[0] * m[0] + m[4] * m[4] + m[8] * m[8]);
        if (known && normalise(face) && scale > 0.0F) {
            if (dot(face, away) < 0.0F)
                for (float &axis : face) axis = -axis;
            float z[3] = {-face[0], -face[1], -face[2]}, y[3] = {0.0F, 1.0F, 0.0F}, x[3];
            const float along = dot(y, z);
            for (int axis = 0; axis < 3; ++axis) y[axis] -= along * z[axis];
            if (!normalise(y)) y[0] = 0.0F, y[1] = 0.0F, y[2] = 1.0F;
            cross(y, z, x);
            for (int r = 0; r < 3; ++r) {
                gShieldMatrix[r * 4 + 0] = x[r] * scale, gShieldMatrix[r * 4 + 1] = y[r] * scale;
                gShieldMatrix[r * 4 + 2] = z[r] * scale, gShieldMatrix[r * 4 + 3] = m[r * 4 + 3];
            }
            gShieldMatrixPlayer = player;
            WriteShieldMatrix(memory, player);
        }
    }
    // The bone itself, for the sword against the shield's own shape (ShieldBodyNow).
    for (int i = 0; i < 12; ++i) gShieldBone[i] = m[i];
    gShieldBoneKind = shieldKind & 3U;
    gShieldBoneChild = gChildHands.load(std::memory_order_relaxed);
    gShieldPlacedAt = Now();
    if (gHoldingHandValid && !(gShieldBoneChild && gShieldBoneKind != 1U)) {
        for (int i = 0; i < 12; ++i) gDrawnSwordHand[i] = gHoldingHand[i], gDrawnShieldBone[i] = m[i];
        gDrawnShieldKind = gShieldBoneKind;
        gDrawnPairChecked = false;
    }
}

// Majora's Mask VR's QueuePhysicalCombat: the shield placed in the hand (this frame's or the last, RegisterShield)
// joins the collision check just before it tests the attacks - as what is hit only (CollisionCheck_SetAC; its hard flag
// bounces what hits it: the Deku and Hylian Shields send an Octorok's rock back along the shield's facing, the Mirror
// Shield breaks it, the game's own rules), ahead of Link's body (MMVR_PrioritizeAC). Added as he is drawn it would
// never be hit: a rock touching the shield would break on him.
void QueueShield(oot3d::recomp::a32::MemoryBus& memory, uint32_t play) {
    constexpr uint32_t kShield = 0x1568U;
    uint32_t player = 0U;
    if (play == 0U || !memory.Read32(play + kPlayPlayer, &player) || player == 0U) return;
    const uint32_t quad = player + kShield;
    // The collision check's lists (play+0x5C78): AT count s16 +0, list +4 (50); AC count +0xCC, list +0xD0 (60). Not
    // while frame advance or the AC lock holds.
    const uint32_t ctx = play + 0x5C78U;
    uint32_t frameAdvance = 0U;
    uint16_t sac = 0U, acCount = 0U;
    if (!memory.Read32(play + 0xA90U, &frameAdvance) || frameAdvance != 0U || !memory.Read16(ctx + 2U, &sac) ||
        (sac & 1U) != 0U || !memory.Read16(ctx + 0xCCU, &acCount) || acCount > 60U)
        return;
    // Not if it is in the list already (the game's own guard registers it).
    std::vector<uint32_t> list(acCount);
    for (uint16_t index = 0; index < acCount; ++index) (void)memory.Read32(ctx + 0xD0U + index * 4U, &list[index]);
    if (std::find(list.begin(), list.end(), quad) != list.end()) return;
    const bool placed = gCombat.ShieldInHand && gShieldPlacedAt >= 0.0 && Now() - gShieldPlacedAt < 0.25;
    if (!placed || acCount >= 60U) return;
    WriteShieldMatrix(memory, player);
    uint8_t flags = 0U;
    // SetAC's reset: no hit yet.
    if (memory.Read8(quad + 0x11U, &flags)) (void)memory.Write8(quad + 0x11U, flags & ~0x82U);
    (void)memory.Write32(quad + 0x08U, 0U);
    (void)memory.Write32(quad + 0x34U, 0U);
    (void)memory.Write32(quad + 0x3CU, 0U);
    if (memory.Read8(quad + 0x2EU, &flags)) (void)memory.Write8(quad + 0x2EU, flags & ~0x02U);
    // Inserted ahead of the first of Link's own colliders (his body).
    size_t at = list.size();
    for (size_t index = 0; index < list.size(); ++index) {
        uint32_t owner = 0U;
        if (list[index] != 0U && memory.Read32(list[index], &owner) && owner == player) {
            at = index;
            break;
        }
    }
    list.insert(list.begin() + static_cast<std::ptrdiff_t>(at), quad);
    for (size_t index = 0; index < list.size(); ++index) (void)memory.Write32(ctx + 0xD0U + static_cast<uint32_t>(index) * 4U, list[index]);
    (void)memory.Write16(ctx + 0xCCU, static_cast<uint16_t>(list.size()));
}

// TRIAEVUM_VR_COMBAT_TRACE: after the attacks are tested, the shield's hit, and what each attack that hit something hit
// (a few, for the projectiles at the shield).
void TraceAttackCheck(oot3d::recomp::a32::MemoryBus& memory, uint32_t play) {
    static const bool trace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
    if (!trace || !gCombat.ShieldInHand || play == 0U) return;
    uint32_t player = 0U;
    if (!memory.Read32(play + kPlayPlayer, &player) || player == 0U) return;
    const uint32_t ctx = play + 0x5C78U, quad = player + 0x1568U;
    uint16_t atCount = 0U;
    uint8_t shieldAc = 0U;
    (void)memory.Read8(quad + 0x11U, &shieldAc);
    if (!memory.Read16(ctx, &atCount)) return;
    static uint32_t logged = 0U;
    for (uint16_t index = 0; index < std::min<uint16_t>(atCount, 50U) && logged < 60U; ++index) {
        uint32_t collider = 0U, owner = 0U, ownerId = 0U, hit = 0U, hitId = 0U, element = 0U;
        uint8_t atFlags = 0U;
        if (!memory.Read32(ctx + 4U + index * 4U, &collider) || collider == 0U || !memory.Read8(collider + 0x10U, &atFlags) ||
            (atFlags & 0x02U) == 0U || !memory.Read32(collider, &owner) || owner == player)
            continue;
        (void)memory.Read32(owner, &ownerId);
        (void)memory.Read32(collider + 0x04U, &hit);
        if (hit != 0U) (void)memory.Read32(hit, &hitId);
        (void)memory.Read32(collider + 0x30U, &element);   // A cylinder's or a quad's element: atHit
        ++logged;
        std::fprintf(stderr,
                     "TRIAEVUM_VR attack by actor 0x%04X hit actor 0x%04X (collider 0x%08X%s), its flags 0x%02X; the shield's 0x%02X\n",
                     ownerId & 0xFFFFU, hitId & 0xFFFFU, element, element == quad ? ": the shield" : "", atFlags, shieldAc);
    }
}

// Whether the segment from-to passes through the triangle a, b, c (Moller-Trumbore).
bool SegmentHitsTriangle(const float from[3], const float to[3], const float a[3], const float b[3], const float c[3]) {
    const auto cross = [](const float u[3], const float v[3], float out[3]) {
        out[0] = u[1] * v[2] - u[2] * v[1];
        out[1] = u[2] * v[0] - u[0] * v[2];
        out[2] = u[0] * v[1] - u[1] * v[0];
    };
    const auto dot = [](const float u[3], const float v[3]) { return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]; };
    float d[3], e1[3], e2[3], t[3], p[3], q[3];
    for (int axis = 0; axis < 3; ++axis) {
        d[axis] = to[axis] - from[axis];
        e1[axis] = b[axis] - a[axis];
        e2[axis] = c[axis] - a[axis];
        t[axis] = from[axis] - a[axis];
    }
    cross(d, e2, p);
    const float det = dot(e1, p);
    if (std::fabs(det) < 1.0e-6F) return false;
    const float inverse = 1.0F / det;
    const float u = dot(t, p) * inverse;
    if (u < 0.0F || u > 1.0F) return false;
    cross(t, e1, q);
    const float v = dot(d, q) * inverse;
    if (v < 0.0F || u + v > 1.0F) return false;
    const float s = dot(e2, q) * inverse;
    return s >= 0.0F && s <= 1.0F;
}

// Majora's Mask VR's MMVR_ShieldIntercepted: a hit on the shield in the hand blocks only if the attack came through it
// - the line from the attacker (its focus, backed off 30 units so a projectile at the shield starts in front of it) to
// Link's middle passes through the shield (its quad as registered, 3 cm larger all round). An attacker's cylinder (a
// body's push) counts on the touch alone. The shield's collider: ac (the attacker) +0x08, acHit (its AT collider)
// +0x34.
bool ShieldIntercepted(oot3d::recomp::a32::MemoryBus& memory, uint32_t player) {
    constexpr uint32_t kShield = 0x1568U;
    uint32_t attacker = 0U, atCollider = 0U;
    if (!memory.Read32(player + kShield + 0x08U, &attacker) || attacker == 0U) return true;   // Unknown: the game's answer stands
    uint8_t shape = 0xFFU;
    if (memory.Read32(player + kShield + 0x34U, &atCollider) && atCollider != 0U &&
        memory.Read8(atCollider + 0x15U, &shape) && shape == 1U)
        return true;
    const auto readVec = [&](uint32_t address, float out[3]) {
        for (int axis = 0; axis < 3; ++axis) {
            uint32_t bits = 0U;
            if (!memory.Read32(address + static_cast<uint32_t>(axis) * 4U, &bits)) return false;
            out[axis] = std::bit_cast<float>(bits);
        }
        return true;
    };
    float from[3], feet[3], head[3], corners[4][3];
    if (!readVec(attacker + 0x3CU, from) || !readVec(player + 0x28U, feet) || !readVec(player + 0x3CU, head)) return true;
    for (int corner = 0; corner < 4; ++corner)
        if (!readVec(player + kShield + 0x40U + static_cast<uint32_t>(corner) * 12U, corners[corner])) return true;
    const float to[3] = {(feet[0] + head[0]) * 0.5F, (feet[1] + head[1]) * 0.5F, (feet[2] + head[2]) * 0.5F};
    float back[3] = {from[0] - to[0], from[1] - to[1], from[2] - to[2]};
    const float length = std::sqrt(back[0] * back[0] + back[1] * back[1] + back[2] * back[2]);
    if (length > 0.01F)
        for (int axis = 0; axis < 3; ++axis) from[axis] += back[axis] / length * 30.0F;
    // Majora's Mask VR's 3 cm margin: 1.2 units out from the middle.
    float centre[3] = {};
    for (const auto& corner : corners)
        for (int axis = 0; axis < 3; ++axis) centre[axis] += corner[axis] * 0.25F;
    for (auto& corner : corners) {
        const float d[3] = {corner[0] - centre[0], corner[1] - centre[1], corner[2] - centre[2]};
        const float reach = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (reach > 0.01F)
            for (int axis = 0; axis < 3; ++axis) corner[axis] += d[axis] / reach * 1.2F;
    }
    const bool through = SegmentHitsTriangle(from, to, corners[0], corners[1], corners[2]) ||
                         SegmentHitsTriangle(from, to, corners[1], corners[3], corners[2]);
    uint32_t id = 0U;
    (void)memory.Read32(attacker, &id);
    Trace("TRIAEVUM_VR shield touched by actor 0x%04X: %s\n", id & 0xFFFFU,
          through ? "blocked (it came through the shield)" : "not blocked (not through the shield)");
    return through;
}

// The Trials' own follow-through after a block. The normal block and reaction are the game's.
// The collision pass runs before player update, then EnTest selects its recoil later that frame.
// Check the result at the next player update, before the enemy moves and tests the room again.
struct TrialBlock {
    uint32_t Enemy = 0U, Player = 0U;
    double At = 0.0;
    float Reach = 0.0F;
};

float ShieldAdvance(int side, float dx, float dz) {
    Fast::Vr::HandSample end;
    if (!Fast::Vr::LatestHand(side, &end) || !end.Valid) return 0.0F;
    Fast::Vr::HandSample samples[Fast::Vr::kHandHistory];
    const size_t count = Fast::Vr::HandHistory(side, end.Time - 0.135, samples, Fast::Vr::kHandHistory);
    float best = 0.0F;
    // Measure a fresh physical advance towards the enemy. The avatar's step and a stick turn
    // do not move the controller in tracking space. Reject discontinuities and lateral swipes.
    double newer = end.Time;
    for (size_t i = count; i > 0; --i) {
        const auto &start = samples[i - 1];
        if (start.Time > end.Time) continue;
        if (!start.Valid || newer - start.Time > 0.045) break;
        newer = start.Time;
        const float seconds = static_cast<float>(end.Time - start.Time);
        if (seconds < 0.05F) continue;
        float local[3], world[3];
        for (int k = 0; k < 3; ++k) local[k] = end.Grip.Position[k] - start.Grip.Position[k];
        const float travel = std::hypot(local[0], local[1], local[2]);
        if (!(travel >= 0.055F && travel < 3.0F * seconds) || !VrTrackingDirectionToWorld(local, world)) continue;
        const float projected = world[0] * dx + world[2] * dz;
        if (projected >= 0.75F * travel && projected >= 0.6F * seconds) best = std::max(best, projected);
    }
    return best;
}

struct KnightShieldKick {
    double At = -1;
    float X = 0, Z = 0;
} gKnightKick;

bool KnightShieldPose(int controller, float pose[12]) {
    const double age = Now() - gKnightKick.At;
    if (age < 0 || age >= 0.18 || !HandTarget(HandCalibration(1, controller), controller, pose)) return false;
    // A brief displacement of the hand and shield together, never the camera.
    const float t = static_cast<float>(age / 0.18);
    const float kick = Fast::Vr::UnitsPerMetre() * (1-t) * (1-t);
    pose[3] += kick * gKnightKick.X;
    pose[11] += kick * gKnightKick.Z;
    return true;
}

// The original axe bypasses a shield. Only for the knight, test the live
// spear against the two triangles of the player's tracked shield before AT.
void CheckKnightContact(oot3d::recomp::a32::MemoryBus &m, uint32_t play, uint32_t player, uint32_t knight) {
    const uint32_t ctx = play + 0x5C78, spear = knight + 0xE8C;
    uint16_t count = 0;
    if (!m.Read16(ctx, &count) || count > 50) return;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t at = 0, owner = 0;
        if (!m.Read32(ctx + 4 + 4*i, &at) || at != spear || !m.Read32(at, &owner) || owner != knight) continue;
        float shield[4][3], blade[4][3];
        for (uint32_t j = 0; j < 4; ++j)
            if (!ReadFloats(m, player + 0x15A8 + 12*j, shield[j], 3) ||
                !ReadFloats(m, spear + 0x40 + 12*j, blade[j], 3)) return;
        float distance = 999;
        for (int edge : {0, 2}) {
            distance = std::min({distance,
                SegmentTriangleDistance(blade[edge], blade[edge+1], shield[0], shield[1], shield[2]),
                SegmentTriangleDistance(blade[edge], blade[edge+1], shield[1], shield[3], shield[2])});
        }
        Trace("TRIAEVUM_VR knight contact: distance %.1f\n", distance);
        // Include the rim and allow for movement between collision samples.
        if (distance > 7.0F) return;
        float enemy[3], link[3];
        if (!ReadFloats(m, knight + 0x28, enemy, 3) || !ReadFloats(m, player + 0x28, link, 3)) return;
        const float dx = enemy[0]-link[0], dz = enemy[2]-link[2], range = std::hypot(dx, dz);
        if (!(range > 1 && range < 175)) return;
        // Consume just this swing. Preserve the order of the remaining attacks.
        for (uint32_t j = i + 1; j < count; ++j) {
            uint32_t next = 0;
            if (!m.Read32(ctx + 4 + 4*j, &next) || !m.Write32(ctx + 4*j, next)) return;
        }
        if (!m.Write16(ctx, count - 1)) return;
        const int side = 1 - Fast::Vr::DominantHand();
        // How far the guard sits to the knight's side, in the same basis
        // as his lateral movement. Sample once at contact, before recoil.
        const float coverage = ((gShieldCentre[0]-link[0])*dz - (gShieldCentre[2]-link[2])*dx) / range;
        const bool parry = KnightShield(knight, ShieldAdvance(side, dx/range, dz/range), coverage);
        const float kick = (parry ? -0.045F : -0.075F) / range;
        gKnightKick = {Now(), kick*dx, kick*dz};
        Fast::Vr::HapticPulse(side, parry ? 1.0F : 0.85F, parry ? 0.135F : 0.085F);
        // Use the game's shield ring on the next safe guest call. Avoid
        // spawning a full-sized spark burst right in front of the headset.
        VrSwordClink ring{};
        ring.Call = 7;
        for (int axis = 0; axis < 3; ++axis) ring.Point[axis] = gShieldCentre[axis];
        gSwordClinks.push_front(ring);
        return;
    }
}

void CheckKnightShield(oot3d::recomp::a32::MemoryBus &m, uint32_t play) {
    uint32_t player = 0;
    if (!m.Read32(play + kPlayPlayer, &player) || !player) return;
    const bool raised = gCombat.ShieldInHand && gShieldMatrixPlayer == player &&
                        gShieldPlacedAt >= 0 && Now() - gShieldPlacedAt < 0.15;
    // Each contact can remove one AT entry. Re-read the shortened list for the other spear.
    for (unsigned i = 0; i < 2; ++i)
        if (uint32_t knight = KnightAttacker(i, player, raised)) CheckKnightContact(m, play, player, knight);
}

void TrialShieldBlock(oot3d::recomp::a32::MemoryBus &memory, uint32_t player, bool contact, int side) {
    static const int forced = CombatOverride("TRIAEVUM_VR_TRIAL_SHIELD_RECOIL");
    static const bool trace = std::getenv("TRIAEVUM_VR_TRIAL_SHIELD_TRACE") != nullptr;
    static TrialBlock pending{};
    if (!contact && !pending.Enemy) return;
    const bool enabled = forced < 0 ? Fast::Vr::CurrentSettings().TrialShieldRecoil : forced == 1;
    if (!enabled && !trace) {
        pending = {};
        return;
    }
    static double last = -1.0;
    const TrialBlock check = pending;
    pending = {};
    if (!VrTrialsHoldRooms() || VrCurrentScene(memory) != 72 ||
        !gCombat.ShieldInHand || VrStoryCutscene() || VrGamePausePage() >= 0 ||
        gShieldMatrixPlayer != player || Now() - gShieldPlacedAt > 0.15) return;
    const double now = Now();
    auto live = [&](uint32_t enemy, float *x, float *z) {
        uint32_t id = 0U, update = 0U;
        uint16_t params = 0U;
        uint8_t health = 0U;
        auto position = [&](uint32_t actor, uint32_t off) {
            uint32_t bits = 0U;
            return memory.Read32(actor + off, &bits) ? std::bit_cast<float>(bits) : NAN;
        };
        if (!enemy || !memory.Read32(enemy, &id) || (id & 0xFFFFFFU) != 0x050002U ||
            !memory.Read16(enemy + 0x1CU, &params) || params != 2U ||
            !memory.Read32(enemy + 0x13CU, &update) || update != 0x0012E2D0U ||
            !memory.Read8(enemy + 0xB7U, &health) || !health) return false;
        *x = position(enemy, 0x28U) - position(player, 0x28U);
        *z = position(enemy, 0x30U) - position(player, 0x30U);
        const float distance = std::hypot(*x, *z);
        if (!(distance > 1.0F && distance < 180.0F)) return false;
        *x /= distance;
        *z /= distance;
        return true;
    };
    float dx = 0.0F, dz = 0.0F;
    if (check.Enemy && check.Player == player && now - check.At <= 0.12 && live(check.Enemy, &dx, &dz)) {
        const uint32_t enemy = check.Enemy;
        uint32_t action = 0U, xb = 0U, zb = 0U;
        uint16_t floor = 0U;
        uint8_t state = 0U;
        const bool recoil = memory.Read8(enemy + 0x1C4CU, &state) && memory.Read32(enemy + 0x1C50U, &action) &&
            memory.Read16(enemy + 0x90U, &floor) && state == 0x13U && action == 0x002A6968U && (floor & 9U) == 1U;
        if (trace) std::fprintf(stderr, "TRIAEVUM_VR trial block: reaction %02X action %08X floor %04X reach %.3f m\n",
                                state, action, floor, check.Reach);
        if (enabled && recoil && check.Reach >= 0.055F && now - last > 0.65 &&
            memory.Read32(enemy + 0xA4U, &xb) && memory.Read32(enemy + 0xACU, &zb)) {
            // Add once to the game's collision displacement. It is cleared after Actor_Update.
            // Preserve existing separation, decline competing pushes and leave position and health alone.
            const float x = std::bit_cast<float>(xb), z = std::bit_cast<float>(zb);
            if (std::hypot(x, z) < 1.0F && memory.Write32(enemy + 0xA4U, std::bit_cast<uint32_t>(x + 8.0F * dx))) {
                if (memory.Write32(enemy + 0xACU, std::bit_cast<uint32_t>(z + 8.0F * dz))) {
                    last = now;
                    std::fprintf(stderr, "TRIAEVUM_VR trial block: Stalfos %08X one impulse %.2f %.2f\n", enemy, dx * 8.0F, dz * 8.0F);
                } else (void)memory.Write32(enemy + 0xA4U, xb);
            }
        }
    }
    if (!contact) return;
    uint32_t enemy = 0U, attack = 0U, owner = 0U;
    uint8_t flags = 0U;
    if (!memory.Read32(player + 0x1570U, &enemy) || !live(enemy, &dx, &dz) ||
        !memory.Read32(player + 0x159CU, &attack) || attack != enemy + 0x1CE8U ||
        !memory.Read32(attack, &owner) || owner != enemy || !memory.Read8(attack + 0x10U, &flags) ||
        (flags & 0x06U) != 0x06U) return;
    pending = {enemy, player, now, ShieldAdvance(side, dx, dz)};
    if (trace) std::fprintf(stderr, "TRIAEVUM_VR trial block: contact %08X flags %02X reach %.3f m\n", enemy, flags, pending.Reach);
}

// What Link carries, in the hand holding it (the hand that took it; a bomb or a Bombchu from the wheel in the sword
// hand), at the palm (HeldPointAtHand): placed as it is drawn, after the game put it over his head (his post-limb
// draw), so its collision follows the hand too.
// How far a bomb's or a Bombchu's origin lies below the palm, in units; below 0 for anything else.
float HeldDrop(uint32_t id) {
    switch (id & 0xFFFFU) {
    case 0x0010U: return 4.0F;    // a bomb
    case 0x004CU: return 4.0F;    // a bomb flower's bomb (a bomb, held as one)
    case 0x00DAU: return 2.0F;    // a Bombchu
    default: return -1.0F;
    }
}

// The model bounds of the things Link lifts, in model units (the vertices of each model in the player's ROM: the bomb
// zelda_keep bom_body_model, the Bombchu bom_chu_model, the bomb flower's bomb zelda_bombf bm_flower_model, the pot
// zelda_tsubo tubo2_model, the rocks zelda_field_keep obj_isi01_model and obj_ginbure_model, the small crate
// zelda_dangeon_keep kibako_model, the bush zelda_field_keep grass05_model, the cucco zelda_nw chicken), times the
// actor's own scale (+0x54..0x5C) in the world: the lowest and highest point above its origin and its widest reach
// across from it.
struct HeldShape {
    float Bottom = 0.0F, Top = 0.0F, Across = 0.0F;
};
// Held at the game's own size, not shrunk: a big rock and a cucco. Each is held with
// its middle its reach (units, at its own size) beyond the palm on the line from the eyes, its origin its drop below.
bool TestSizeShrinks(uint32_t id, uint16_t params);
bool GameSizeHeld(uint32_t id, uint16_t params, float* reach = nullptr, float* drop = nullptr) {
    if (TestSizeShrinks(id, params)) return false;   // The Testing page's size below the game's: shrunk as the others
    switch (id & 0xFFFFU) {
    case 0x014EU:
        if ((params & 0xFU) != 1U) return false;
        if (reach != nullptr) *reach = 40.0F;
        if (drop != nullptr) *drop = 9.0F;
        return true;
    case 0x0019U:
        if (reach != nullptr) *reach = 8.0F;
        if (drop != nullptr) *drop = 8.0F;
        return true;
    default: return false;
    }
}

bool HeldModelShape(uint32_t id, uint16_t params, HeldShape* shape) {
    if (GameSizeHeld(id, params)) return false;
    switch (id & 0xFFFFU) {
    case 0x0111U: *shape = {-2.0F, 160.0F, 87.0F}; return true;                  // a pot
    case 0x014EU:                                                                // a rock (a big one)
        *shape = (params & 0xFU) == 1U ? HeldShape{-111.0F, 124.0F, 130.0F} : HeldShape{-97.0F, 95.0F, 95.0F};
        return true;
    case 0x0110U: *shape = {0.0F, 200.0F, 100.0F}; return true;                  // a small crate
    case 0x0125U: *shape = {-9.0F, 74.0F, 92.0F}; return true;                   // a bush
    case 0x0019U: *shape = {0.0F, 2619.0F, 2034.0F}; return true;                // a cucco
    case 0x0010U: *shape = {-931.0F, 1067.0F, 791.0F}; return true;              // a bomb
    case 0x00DAU: *shape = {0.0F, 1422.0F, 1673.0F}; return true;                // a Bombchu
    case 0x004CU: *shape = {-815.0F, 2287.0F, 1077.0F}; return true;             // a bomb flower's bomb
    default: return false;
    }
}

// Held, the explosives - a bomb, a Bombchu, a bomb flower's bomb - are drawn at kExplosiveHeld of the game's size. A
// bomb (bom_body_model, 1998 units high at its scale of 0.01) is 20 units at the game's size: anything else lifted is
// held at kHandHeldSize, its largest measure that of a bomb in the hand (never larger than the game's own).
constexpr float kExplosiveHeld = 0.85F;
constexpr float kHandHeldSize = 20.0F * kExplosiveHeld;
bool Explosive(uint32_t id) {
    const uint32_t kind = id & 0xFFFFU;
    return kind == 0x0010U || kind == 0x00DAU || kind == 0x004CU;
}

#if OOT3D_VR_TESTING_TAB
// The size per carried thing (oot3d_vr_test_sizes.h), a share of the game's size: the Developer page's sliders,
// kept in vr_test_sizes.cfg next to vr.cfg. Unset: the kind's default (VrTestSizeDefault).
namespace {
constexpr const char* kTestSizeKeys[] = {"small_rock", "big_boulder", "bush", "pot", "small_crate",
                                         "cucco", "bomb", "bombchu", "bomb_flower_bomb",
                                         "ruto_ahead", "ruto_clear", "ruto_seat"};
constexpr int kTestSizeKinds = static_cast<int>(VrTestSizeKind::Count);
static_assert(sizeof(kTestSizeKeys) / sizeof(kTestSizeKeys[0]) == kTestSizeKinds);
std::array<std::atomic<float>, kTestSizeKinds> gTestSize{};
std::array<std::atomic<bool>, kTestSizeKinds> gTestSet{};   // false: unset, its default
// A kind's range: a size 0.2 .. 1.0; Ruto's ahead 0 .. 0.6 m, clear 0.1 .. 0.6 m, seat 0 .. 1 of her height
void TestSizeRange(int kind, float* low, float* high) {
    switch (static_cast<VrTestSizeKind>(kind)) {
    case VrTestSizeKind::RutoAhead: *low = 0.0F, *high = 0.6F; return;
    case VrTestSizeKind::RutoClear: *low = 0.1F, *high = 0.6F; return;
    case VrTestSizeKind::RutoSeat: *low = 0.0F, *high = 1.0F; return;
    default: *low = 0.2F, *high = 1.0F; return;
    }
}
std::mutex gTestSizeLock;
std::atomic<bool> gTestSizeLoaded{false};

std::filesystem::path TestSizePath() {
    const std::string settings = Fast::Vr::SettingsPath();
    if (settings.empty()) return {};
    return std::filesystem::path(settings).parent_path() / "vr_test_sizes.cfg";
}

// Read once, as soon as vr.cfg's place is known.
void LoadTestSizes() {
    if (gTestSizeLoaded.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(gTestSizeLock);
    if (gTestSizeLoaded.load(std::memory_order_relaxed)) return;
    const auto path = TestSizePath();
    if (path.empty()) return;
    int read = 0;
    if (std::FILE* file = std::fopen(path.string().c_str(), "r")) {
        char line[256];
        while (std::fgets(line, sizeof(line), file) != nullptr) {
            std::string text(line);
            if (const auto hash = text.find('#'); hash != std::string::npos) text.resize(hash);
            const auto equals = text.find('=');
            if (equals == std::string::npos) continue;
            std::string key;
            for (const char c : text.substr(0, equals))
                if (c != ' ' && c != '\t') key.push_back(c);
            const float value = std::strtof(text.c_str() + equals + 1, nullptr);
            for (int kind = 0; kind < kTestSizeKinds; ++kind)
                if (key == kTestSizeKeys[kind] && std::isfinite(value)) {
                    float low = 0.0F, high = 0.0F;
                    TestSizeRange(kind, &low, &high);
                    gTestSize[kind].store(std::clamp(value, low, high), std::memory_order_relaxed);
                    gTestSet[kind].store(true, std::memory_order_relaxed);
                    ++read;
                }
        }
        std::fclose(file);
    }
    std::fprintf(stderr, "TRIAEVUM_VR test sizes: %d set in %s\n", read, path.string().c_str());
    for (int kind = 0; kind < kTestSizeKinds; ++kind)
        if (const float value = gTestSize[kind].load(std::memory_order_relaxed); gTestSet[kind].load(std::memory_order_relaxed))
            std::fprintf(stderr, "TRIAEVUM_VR test size %s = %.3f (from the file)\n", kTestSizeKeys[kind], static_cast<double>(value));
    gTestSizeLoaded.store(true, std::memory_order_release);
}

bool SaveTestSizes() {
    const auto path = TestSizePath();
    if (path.empty()) return false;
    std::FILE* file = std::fopen(path.string().c_str(), "w");
    if (file == nullptr) return false;
    std::fprintf(file, "# Development only (the VR menu's Testing page): the size of each carried thing while held and\n"
                       "# thrown, a share of the game's own size (0.2 .. 1.0). A kind not listed has its usual size.\n");
    for (int kind = 0; kind < kTestSizeKinds; ++kind)
        if (const float value = gTestSize[kind].load(std::memory_order_relaxed); gTestSet[kind].load(std::memory_order_relaxed))
            std::fprintf(file, "%s = %.3f\n", kTestSizeKeys[kind], static_cast<double>(value));
    return std::fclose(file) == 0;
}

bool TestSizeKindOf(uint32_t id, uint16_t params, VrTestSizeKind* kind) {
    switch (id & 0xFFFFU) {
    case 0x014EU: *kind = (params & 0xFU) == 1U ? VrTestSizeKind::BigBoulder : VrTestSizeKind::SmallRock; return true;
    case 0x0125U: *kind = VrTestSizeKind::Bush; return true;
    case 0x0111U: *kind = VrTestSizeKind::Pot; return true;
    case 0x0110U: *kind = VrTestSizeKind::Crate; return true;
    case 0x0019U: *kind = VrTestSizeKind::Cucco; return true;
    case 0x0010U: *kind = VrTestSizeKind::Bomb; return true;
    case 0x00DAU: *kind = VrTestSizeKind::Bombchu; return true;
    case 0x004CU: *kind = VrTestSizeKind::BombFlowerBomb; return true;
    default: return false;
    }
}

} // namespace

// The defaults: a kind not set in the file has these.
float VrTestSizeDefault(VrTestSizeKind kind) {
    switch (kind) {
    case VrTestSizeKind::SmallRock: return 0.70F;
    case VrTestSizeKind::BigBoulder: return 0.75F;
    case VrTestSizeKind::Bush: return 0.50F;
    case VrTestSizeKind::Pot: return 0.45F;
    case VrTestSizeKind::Crate: return 0.50F;
    case VrTestSizeKind::Cucco: return 0.85F;
    case VrTestSizeKind::Bomb:
    case VrTestSizeKind::Bombchu:
    case VrTestSizeKind::BombFlowerBomb: return kExplosiveHeld;
    case VrTestSizeKind::RutoAhead: return 0.0F;
    case VrTestSizeKind::RutoClear: return 0.19F;
    case VrTestSizeKind::RutoSeat: return 0.10F;
    default: return 1.0F;
    }
}

float VrTestSize(VrTestSizeKind kind, bool* isDefault) {
    LoadTestSizes();
    const int index = static_cast<int>(kind);
    const bool set = index >= 0 && index < kTestSizeKinds && gTestSet[index].load(std::memory_order_relaxed);
    if (isDefault != nullptr) *isDefault = !set;
    return set ? gTestSize[index].load(std::memory_order_relaxed) : VrTestSizeDefault(kind);
}

bool SetVrTestSize(VrTestSizeKind kind, float share, bool toDefault) {
    LoadTestSizes();
    const int index = static_cast<int>(kind);
    if (index < 0 || index >= kTestSizeKinds) return false;
    std::lock_guard<std::mutex> lock(gTestSizeLock);
    float low = 0.0F, high = 0.0F;
    TestSizeRange(index, &low, &high);
    const float value = toDefault ? VrTestSizeDefault(kind) : std::clamp(share, low, high);
    gTestSize[index].store(value, std::memory_order_relaxed);
    gTestSet[index].store(!toDefault, std::memory_order_relaxed);
    const bool saved = SaveTestSizes();
    if (toDefault) std::fprintf(stderr, "TRIAEVUM_VR test size %s = default%s\n", kTestSizeKeys[index], saved ? "" : " (not saved)");
    else std::fprintf(stderr, "TRIAEVUM_VR test size %s = %.3f%s\n", kTestSizeKeys[index], static_cast<double>(value), saved ? "" : " (not saved)");
    return saved;
}

// A big boulder or a cucco with a size below the game's: shrunk as the other things.
bool TestSizeShrinks(uint32_t id, uint16_t params) {
    VrTestSizeKind kind;
    return TestSizeKindOf(id, params, &kind) && VrTestSize(kind) < 1.0F;
}
// The share for a thing of a kind the Developer page lists: the one set there, else that kind's default
// (VrTestSizeDefault); false: no such kind, its usual size.
bool TestSizeShare(uint32_t id, uint16_t params, float* share) {
    VrTestSizeKind kind;
    if (!TestSizeKindOf(id, params, &kind)) return false;
    *share = VrTestSize(kind);
    return true;
}
#else
bool TestSizeShrinks(uint32_t, uint16_t) { return false; }
bool TestSizeShare(uint32_t, uint16_t, float*) { return false; }
#endif

// Things shrunk to the hand-held size (HeldShrink), with the scale the game gave them, until it is theirs again
// (HeldSizeRestore): while in the hand and in the flight that follows a throw or a drop, back to the game's once it
// is let go and has come to rest (touching the ground, a wall or water) or 3 s after it left the hand.
struct ShrunkThing {
    uint32_t Actor = 0U, Id = 0U;
    float Game[3] = {};      // the game's scale
    float Written[3] = {};   // the scale written here
    double LetGo = -1.0;     // when it was first seen out of the hand
};
std::array<ShrunkThing, 6> gShrunk{};

bool ReadScale(oot3d::recomp::a32::MemoryBus& memory, uint32_t actor, float scale[3]) {
    for (uint32_t axis = 0; axis < 3U; ++axis) {
        uint32_t bits = 0U;
        if (!memory.Read32(actor + 0x54U + axis * 4U, &bits)) return false;
        scale[axis] = std::bit_cast<float>(bits);
    }
    return true;
}

// A thing in Link's hand at the hand-held size: an explosive at kExplosiveHeld of its scale, anything else at its scale
// times kHandHeldSize over its largest measure (never larger than the game's). Fills the shape as now scaled (units
// above its origin, across) and the factor. False: not one of these.
bool HeldShrink(oot3d::recomp::a32::MemoryBus& memory, uint32_t actor, uint32_t id, uint16_t params, HeldShape* scaled,
                float* shrunkBy = nullptr) {
    HeldShape model;
    float now[3];
    if (actor == 0U || !HeldModelShape(id, params, &model) || !ReadScale(memory, actor, now)) return false;
    ShrunkThing* entry = nullptr;
    for (auto& thing : gShrunk)
        if (thing.Actor == actor && thing.Id == (id & 0xFFFFU)) entry = &thing;
    // The game's scale: the one it had when first held, unless the game has written its own since.
    const bool ours = entry != nullptr && now[0] == entry->Written[0] && now[1] == entry->Written[1] && now[2] == entry->Written[2];
    if (entry == nullptr) {
        entry = &gShrunk[0];
        for (auto& thing : gShrunk)
            if (thing.Actor == 0U) { entry = &thing; break; }
        if (entry->Actor != 0U)   // All in use: the one let go longest ago gives way
            for (auto& thing : gShrunk)
                if (thing.LetGo >= 0.0 && (entry->LetGo < 0.0 || thing.LetGo < entry->LetGo)) entry = &thing;
        *entry = {};
        entry->Actor = actor, entry->Id = id & 0xFFFFU;
    }
    if (!ours)
        for (int axis = 0; axis < 3; ++axis) entry->Game[axis] = now[axis];
    entry->LetGo = -1.0;
    const float height = (model.Top - model.Bottom) * std::fabs(entry->Game[1]);
    const float across = 2.0F * model.Across * std::max(std::fabs(entry->Game[0]), std::fabs(entry->Game[2]));
    const float largest = std::max(height, across);
    float factor = Explosive(id) ? kExplosiveHeld : largest > kHandHeldSize ? kHandHeldSize / largest : 1.0F;
    if (float share = 1.0F; TestSizeShare(id, params, &share)) factor = share;   // The Testing page's size
    if (ours && entry->Written[0] != entry->Game[0] * factor)
        std::fprintf(stderr, "TRIAEVUM_VR carried 0x%04X resized in the hand: x%.3f\n", id & 0xFFFFU, static_cast<double>(factor));
    if (shrunkBy != nullptr) *shrunkBy = factor;
    for (uint32_t axis = 0; axis < 3U; ++axis) {
        entry->Written[axis] = entry->Game[axis] * factor;
        (void)memory.Write32(actor + 0x54U + axis * 4U, std::bit_cast<uint32_t>(entry->Written[axis]));
    }
    // Drawn raised by the actor's shape offset (+0xC4, model units at its scale), as the game draws it
    uint32_t lift = 0U;
    const float raised = memory.Read32(actor + 0xC4U, &lift) && std::isfinite(std::bit_cast<float>(lift)) ? std::bit_cast<float>(lift) : 0.0F;
    scaled->Bottom = (model.Bottom + raised) * entry->Written[1];
    scaled->Top = (model.Top + raised) * entry->Written[1];
    scaled->Across = model.Across * std::max(std::fabs(entry->Written[0]), std::fabs(entry->Written[2]));
    static const bool trace = std::getenv("TRIAEVUM_VR_CARRY_TRACE") != nullptr;
    if (static uint32_t traced = 0U; trace && (traced++ % 120U) == 0U)
        std::fprintf(stderr, "TRIAEVUM_VR carried 0x%04X at hand-held size: game scale %.4f %.4f %.4f (%.1f units high, %.1f across), "
                     "x%.3f, shape offset %.0f\n", id & 0xFFFFU, entry->Game[0], entry->Game[1], entry->Game[2], height, across, factor, raised);
    return true;
}

// A shrunk thing given back the game's scale once it is out of the hand and done with its flight: at its own update's
// entry or its draw's, so that it is alive. Only while it still has the scale written here (else the game has set its
// own, or the place is another thing's now).
void HeldSizeRestore(oot3d::recomp::a32::MemoryBus& memory, uint32_t actor) {
    for (auto& thing : gShrunk) {
        if (thing.Actor != actor || actor == 0U) continue;
        uint32_t word = 0U, parent = 1U;
        uint16_t touching = 0U;
        float now[3];
        if (!memory.Read32(actor, &word) || (word & 0xFFFFU) != thing.Id || !ReadScale(memory, actor, now) ||
            now[0] != thing.Written[0] || now[1] != thing.Written[1] || now[2] != thing.Written[2]) {
            thing = {};
            return;
        }
        if (!memory.Read32(actor + 0x124U, &parent) || parent != 0U) return;   // Held still
        if (thing.LetGo < 0.0) thing.LetGo = Now();
        if (Explosive(thing.Id)) return;   // Spent where it lands: as it was held
        if (gHandFlight.Actor == actor || gCarry.Thrown == actor) return;      // On its way
        const bool resting = memory.Read16(actor + 0x90U, &touching) && (touching & 0x003BU) != 0U;
        if (!resting && Now() - thing.LetGo < 3.0) return;
        for (uint32_t axis = 0; axis < 3U; ++axis)
            (void)memory.Write32(actor + 0x54U + axis * 4U, std::bit_cast<uint32_t>(thing.Game[axis]));
        Trace("TRIAEVUM_VR carried 0x%04X back at the game's size (scale %.4f)\n", thing.Id, thing.Game[0]);
        thing = {};
        return;
    }
}

// Where a thing Link carries has its origin, held in a hand (world space; its collision follows it). An explosive as
// ever, at its smaller size (HeldShrink): its middle in the palm. Anything else lifted is shrunk to a bomb's size in the
// hand (HeldShrink) and stands in the palm on its base: its lowest point kPalmBelowGrip below the hand's grip, its middle over it.
// Its origin is kept above floorY (Link's feet; NaN: anywhere). Returns false for anything not held in the hand.
constexpr float kPalmBelowGrip = 0.04F;   // Metres: the palm, under the controller's grip
bool HeldPointAtHand(oot3d::recomp::a32::MemoryBus& memory, uint32_t actor, uint32_t id, uint16_t params, int hand,
                     float at[3], float floorY = std::numeric_limits<float>::quiet_NaN()) {
    float gameReach = 0.0F, gameDrop = 0.0F;
    if (GameSizeHeld(id, params, &gameReach, &gameDrop)) {
        // Shrunk a moment ago (a size below the game's on the Testing page, since set back): the game's scale again
        for (auto& thing : gShrunk) {
            float now[3];
            if (actor == 0U || thing.Actor != actor || thing.Id != (id & 0xFFFFU) || !ReadScale(memory, actor, now)) continue;
            if (now[0] == thing.Written[0] && now[1] == thing.Written[1] && now[2] == thing.Written[2])
                for (uint32_t axis = 0; axis < 3U; ++axis)
                    (void)memory.Write32(actor + 0x54U + axis * 4U, std::bit_cast<uint32_t>(thing.Game[axis]));
            thing = {};
        }
        // At the game's size: its middle its reach beyond the palm from the eyes, kept its reach and 15 cm from them.
        Fast::Vr::HandSample held;
        if (!Fast::Vr::LatestHand(hand, &held) || !held.Valid) return false;
        const auto& grip = held.Grip;
        float middle[3] = {grip.Position[0], grip.Position[1], grip.Position[2]};
        const float reach = gameReach / std::max(1.0F, Fast::Vr::UnitsPerMetre());   // Metres
        Fast::Vr::HeadState head;
        if (Fast::Vr::LatestHead(&head)) {
            const float* eye = head.Head.Position;
            float d[3] = {grip.Position[0] - eye[0], grip.Position[1] - eye[1], grip.Position[2] - eye[2]};
            float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (length < 1.0e-3F) {   // The palm is at the eyes: out ahead of them
                const float back[3] = {0.0F, 0.0F, -1.0F};
                Fast::Vr::Rotate(head.Head.Orientation, back, d);
                length = 1.0F;
            }
            const float out = std::max(length + reach, reach + 0.15F);
            for (int axis = 0; axis < 3; ++axis) middle[axis] = eye[axis] + d[axis] / length * out;
        }
        if (!VrTrackingPointToWorld(middle, at)) return false;
        at[1] -= gameDrop;
        if (std::isfinite(floorY) && at[1] < floorY) at[1] = floorY;
        return true;
    }
    const float drop = HeldDrop(id);
    HeldShape shape;
    float factor = 1.0F;
    const bool shrunk = HeldShrink(memory, actor, id, params, &shape, &factor);
    Fast::Vr::HandSample sample;
    if ((drop < 0.0F && !shrunk) || !Fast::Vr::LatestHand(hand, &sample) || !sample.Valid) return false;
    if (!VrTrackingPointToWorld(sample.Grip.Position, at)) return false;
    if (drop >= 0.0F) at[1] -= drop * factor;
    else at[1] -= kPalmBelowGrip * std::max(1.0F, Fast::Vr::UnitsPerMetre()) + shape.Bottom;
    if (std::isfinite(floorY) && at[1] < floorY) at[1] = floorY;
    return true;
}

// Princess Ruto (0x00A1), carried by the game's own lift (A) with both hands, at her real size. Her seat (kRutoSeat
// model units up her model, at her own scale) is at the middle of the two grips, carried kRutoAhead further out from
// the eyes than the hands (level: the way from the eyes to the hands, the head's facing when the hands are over the
// head); she faces away from the player across the line between the hands (the head's facing chooses which way, and
// stands in when the hands are together), rolled as that line tilts. However the hands move she never passes through
// the player: her whole model (kRutoModel: the room it takes in her carried pose, around her origin, along her own
// axes) is kept kRutoClear from the line down from the eyes to the floor (the head, and the body under it), pushed
// further out the same level way as far as it needs. So with the hands at the chest she is before the eyes; raised
// over the head, or out to a side, she goes there, out of the way of the view. Placed as she is drawn, after the game
// has put her over Link's head; everything else of the carry is the game's.
// The defaults below; the Testing page can set each.
constexpr float kRutoSeat = 0.0F;       // Model units up from her origin, held at the hands: her origin, near her lowest point
constexpr float kRutoAhead = 0.15F;     // Metres further out than the hands
constexpr float kRutoClear = 0.30F;     // Metres from the line down from the eyes, at least
constexpr float kRutoHeight = 2840.0F;  // Her carried pose's top, model units up from her origin (the seat slider's 1.0)
float RutoSeat() {
#if OOT3D_VR_TESTING_TAB
    return VrTestSize(VrTestSizeKind::RutoSeat) * kRutoHeight;
#else
    return kRutoSeat;
#endif
}
float RutoAhead() {
#if OOT3D_VR_TESTING_TAB
    return VrTestSize(VrTestSizeKind::RutoAhead);
#else
    return kRutoAhead;
#endif
}
float RutoClear() {
#if OOT3D_VR_TESTING_TAB
    return VrTestSize(VrTestSizeKind::RutoClear);
#else
    return kRutoClear;
#endif
}
// Her carried pose's extent around her origin, model units along her axes: x (her side), y (up), z (her front) - her
// drawn vertices measured in the carry (-1180..1120, -420..2840, -1560..1320), and 1.5 units more every way
constexpr float kRutoModel[2][3] = {{-1350.0F, -600.0F, -1700.0F}, {1350.0F, 3000.0F, 1500.0F}};
struct RutoHold {
    float Eye[3] = {};      // The eyes (world)
    float Pushed = 0.0F;    // Metres pushed out beyond the hands' place to clear the player
    float Clear = 0.0F;     // Metres from her model's room to the line down from the eyes
    float FromEyes = 0.0F;  // Metres from her model's room to the eyes
};
namespace {
// How far a point (in a box's own frame) is from that box
float FromBox(const float p[3], const float low[3], const float high[3]) {
    float sum = 0.0F;
    for (int axis = 0; axis < 3; ++axis) {
        const float d = p[axis] < low[axis] ? low[axis] - p[axis] : p[axis] > high[axis] ? p[axis] - high[axis] : 0.0F;
        sum += d * d;
    }
    return std::sqrt(sum);
}
// How far the segment a..b (in a box's own frame) comes to that box: the distance along it is convex, so a ternary search
float SegmentFromBox(const float a[3], const float b[3], const float low[3], const float high[3]) {
    const auto at = [&](float t) {
        const float p[3] = {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
        return FromBox(p, low, high);
    };
    float from = 0.0F, to = 1.0F;
    for (int step = 0; step < 40; ++step) {
        const float m1 = from + (to - from) / 3.0F, m2 = to - (to - from) / 3.0F;
        if (at(m1) <= at(m2)) to = m2;
        else from = m1;
    }
    return std::min({at(0.0F), at(1.0F), at((from + to) * 0.5F)});
}
} // namespace
bool RutoAtHands(oot3d::recomp::a32::MemoryBus& memory, uint32_t actor, float at[3], int16_t* yaw, int16_t* roll,
                 RutoHold* hold = nullptr) {
    Fast::Vr::HandSample left, right;
    Fast::Vr::HeadState head;
    float l[3], r[3], scale[3], eye[3];
    if (!Fast::Vr::LatestHand(Fast::Vr::kLeftHand, &left) || !left.Valid || !Fast::Vr::LatestHand(Fast::Vr::kRightHand, &right) ||
        !right.Valid || !Fast::Vr::LatestHead(&head) || !VrTrackingPointToWorld(left.Grip.Position, l) ||
        !VrTrackingPointToWorld(right.Grip.Position, r) || !VrTrackingPointToWorld(head.Head.Position, eye) ||
        !ReadScale(memory, actor, scale))
        return false;
    const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
    const float back[3] = {0.0F, 0.0F, -1.0F};
    float look[3], ahead[3];
    Fast::Vr::Rotate(head.Head.Orientation, back, look);
    if (!VrTrackingDirectionToWorld(look, ahead)) return false;
    float facing[2] = {ahead[0], ahead[2]};
    const float facingLength = std::hypot(facing[0], facing[1]);
    if (facingLength < 1.0e-4F) return false;
    facing[0] /= facingLength, facing[1] /= facingLength;
    const float across[3] = {r[0] - l[0], r[1] - l[1], r[2] - l[2]};
    const float level = std::hypot(across[0], across[2]);
    float forward[2] = {facing[0], facing[1]};
    if (level > 0.05F * units) {   // The hands at least 5 cm apart across
        forward[0] = across[2] / level, forward[1] = -across[0] / level;
        if (forward[0] * facing[0] + forward[1] * facing[1] < 0.0F) forward[0] = -forward[0], forward[1] = -forward[1];
    }
    constexpr float kToBinary = 32768.0F / 3.14159265358979F;
    *yaw = static_cast<int16_t>(std::lround(std::atan2(forward[0], forward[1]) * kToBinary));
    *roll = level > 1.0e-3F ? static_cast<int16_t>(std::lround(std::atan2(across[1], level) * kToBinary)) : 0;
    // The level way out: from the eyes to the hands, turning to the head's facing as the hands come over the head
    const float middle[3] = {(l[0] + r[0]) * 0.5F, (l[1] + r[1]) * 0.5F, (l[2] + r[2]) * 0.5F};
    float out[2] = {middle[0] - eye[0], middle[2] - eye[2]};
    const float reach = std::hypot(out[0], out[1]);
    const float share = std::clamp(reach / (0.15F * units), 0.0F, 1.0F);   // The hands' share of the way
    if (reach > 1.0e-4F) out[0] /= reach, out[1] /= reach;
    out[0] = out[0] * share + facing[0] * (1.0F - share), out[1] = out[1] * share + facing[1] * (1.0F - share);
    if (const float length = std::hypot(out[0], out[1]); length > 1.0e-4F) out[0] /= length, out[1] /= length;
    else out[0] = facing[0], out[1] = facing[1];
    // Her model's room in her own frame (the game draws her turned by yaw, then the roll before it: Ry Rz) and the line
    // down from the eyes in that frame, for each place tried
    const float sy = static_cast<float>(*yaw) / kToBinary, sr = static_cast<float>(*roll) / kToBinary;
    const float cy = std::cos(sy), syn = std::sin(sy), cr = std::cos(sr), srn = std::sin(sr);
    // Rows of R = Ry(yaw) Rz(roll): world = R local
    const float rot[3][3] = {{cy * cr, -cy * srn, syn}, {srn, cr, 0.0F}, {-syn * cr, syn * srn, cy}};
    float low[3], high[3];
    for (int axis = 0; axis < 3; ++axis) {
        low[axis] = kRutoModel[0][axis] * std::fabs(scale[axis]);
        high[axis] = kRutoModel[1][axis] * std::fabs(scale[axis]);
    }
    const float clear = RutoClear() * units;
    const auto toLocal = [&](const float origin[3], const float p[3], float local[3]) {   // R^T (p - origin)
        const float d[3] = {p[0] - origin[0], p[1] - origin[1], p[2] - origin[2]};
        for (int i = 0; i < 3; ++i) local[i] = rot[0][i] * d[0] + rot[1][i] * d[1] + rot[2][i] * d[2];
    };
    const float floorBelow[3] = {eye[0], eye[1] - 3.0F * units, eye[2]};
    float origin[3];
    float clearance = 0.0F, pushed = 0.0F;
    for (int step = 0; step <= 300; ++step) {   // Out in 1 cm steps, 3 m at most
        pushed = static_cast<float>(step) * 0.01F;
        const float outward = (RutoAhead() + pushed) * units;
        origin[0] = middle[0] + out[0] * outward;
        origin[1] = middle[1] - RutoSeat() * std::fabs(scale[1]);
        origin[2] = middle[2] + out[1] * outward;
        float a[3], b[3];
        toLocal(origin, eye, a);
        toLocal(origin, floorBelow, b);
        clearance = SegmentFromBox(a, b, low, high);
        if (clearance >= clear) break;
    }
    for (int axis = 0; axis < 3; ++axis) at[axis] = origin[axis];
    if (hold != nullptr) {
        float a[3];
        toLocal(origin, eye, a);
        std::copy(eye, eye + 3, hold->Eye);
        hold->Pushed = pushed;
        hold->Clear = clearance / units;
        hold->FromEyes = FromBox(a, low, high) / units;
    }
    return true;
}

// The way a Bombchu in a hand will run when it is put down (the game's yaw): the way the hand points (its knuckles: the
// hand mesh's +Y, the hookshot's line), on the floor. A hand reaching down to the floor points mostly down: what is
// left of its line on the floor is small and falls anywhere, behind the player as readily as ahead. So the steeper it
// points, the more the head's facing counts instead: under 45 degrees from level the hand alone, straight down the
// facing alone (the hand's share is the square of its level part over 0.7).
bool ChuHeading(int hand, int16_t* yaw) {
    float pose[12];
    if (!HandTarget(HandCalibration(1, hand), hand, pose)) return false;
    const float length = std::sqrt(pose[1] * pose[1] + pose[5] * pose[5] + pose[9] * pose[9]);
    if (!(length > 1.0e-6F)) return false;
    float x = pose[1] / length, z = pose[9] / length;
    const float level = std::hypot(x, z);
    Fast::Vr::HeadState head;
    if (level < 0.7F && Fast::Vr::LatestHead(&head)) {
        const float back[3] = {0.0F, 0.0F, -1.0F};
        float look[3], ahead[3];
        Fast::Vr::Rotate(head.Head.Orientation, back, look);
        look[1] = 0.0F;   // The way the head faces, level
        if (VrTrackingDirectionToWorld(look, ahead)) {
            const float facing = std::hypot(ahead[0], ahead[2]);
            const float share = (level / 0.7F) * (level / 0.7F);   // The hand's share
            if (facing > 1.0e-3F) {
                const float handX = level > 1.0e-4F ? x / level : 0.0F, handZ = level > 1.0e-4F ? z / level : 0.0F;
                x = handX * share + ahead[0] / facing * (1.0F - share);
                z = handZ * share + ahead[2] / facing * (1.0F - share);
                if (std::hypot(x, z) < 0.05F) x = ahead[0] / facing, z = ahead[2] / facing;   // The two cancel each other: the facing alone
            }
        }
    }
    if (std::hypot(x, z) < 1.0e-3F) return false;
    constexpr float kToBinary = 32768.0F / 3.14159265358979F;
    *yaw = static_cast<int16_t>(std::lround(std::atan2(x, z) * kToBinary));
    return true;
}

// Whether an actor stands within 80 units of Link, across (Princess Ruto as the game lifts her)
bool RutoBesideLink(oot3d::recomp::a32::MemoryBus& memory, uint32_t player, uint32_t actor) {
    uint32_t a[2] = {}, b[2] = {};
    if (!memory.Read32(player + 0x28U, &a[0]) || !memory.Read32(player + 0x30U, &a[1]) || !memory.Read32(actor + 0x28U, &b[0]) ||
        !memory.Read32(actor + 0x30U, &b[1]))
        return false;
    return std::hypot(std::bit_cast<float>(a[0]) - std::bit_cast<float>(b[0]), std::bit_cast<float>(a[1]) - std::bit_cast<float>(b[1])) < 80.0F;
}

void PlaceHeldActorAtHand(uint32_t play, uint32_t actor, oot3d::recomp::a32::MemoryBus& memory) {
    HeldSizeRestore(memory, actor);   // Out of the hand and at rest: the game's size again
    float matrix[4];
    // TRIAEVUM_VR_CARRY_TRACE=1: for Princess Ruto, why she is not placed, at each change (tests)
    if (static const bool whyTrace = std::getenv("TRIAEVUM_VR_CARRY_TRACE") != nullptr; whyTrace && play != 0U && actor != 0U) {
        uint32_t id = 0U, player = 0U, held = 0U, flags1 = 0U, parent = 0U;
        if (memory.Read32(actor, &id) && (id & 0xFFFFU) == 0x00A1U && memory.Read32(play + kPlayPlayer, &player) && player != 0U) {
            (void)memory.Read32(player + 0x1224U, &held);
            (void)memory.Read32(player + 0x1710U, &flags1);
            (void)memory.Read32(actor + 0x124U, &parent);
            const bool lifting = held == 0U && (flags1 & 0x800U) != 0U && RutoBesideLink(memory, player, actor);
            const uint32_t why = (VrFirstPersonStick(matrix) ? 0U : 1U) | (Fast::Vr::GameCinema() ? 2U : 0U) | (held == actor || lifting ? 0U : 4U) |
                                 ((flags1 & 0x800U) != 0U ? 0U : 8U);
            static uint32_t lastWhy = 0xFFFFFFFFU;
            if (why != lastWhy)
                std::fprintf(stderr, "TRIAEVUM_VR Ruto drawn: %s (first person %d, cinema %d, Link holds 0x%08X, her parent 0x%08X, "
                             "stateFlags1 0x%08X%s)\n", why == 0U ? "placed at the hands" : "left where the game puts her",
                             (why & 1U) == 0U, (why & 2U) != 0U, held, parent, flags1, lifting ? ", being lifted" : "");
            lastWhy = why;
        }
    }
    // TRIAEVUM_VR_RUTO_DOOR_TRACE=1: her action, parent and Link's hold at each game frame they change (tests)
    if (static const bool frameTrace = std::getenv("TRIAEVUM_VR_RUTO_DOOR_TRACE") != nullptr; frameTrace && play != 0U && actor != 0U) {
        uint32_t id = 0U, player = 0U;
        if (memory.Read32(actor, &id) && (id & 0xFFFFU) == 0x00A1U && memory.Read32(play + kPlayPlayer, &player) && player != 0U) {
            uint32_t state[4] = {};
            (void)memory.Read32(actor + 0xBBCU, &state[0]);
            (void)memory.Read32(actor + 0x124U, &state[1]);
            (void)memory.Read32(player + 0x1224U, &state[2]);
            (void)memory.Read32(player + 0x1710U, &state[3]);
            static uint32_t last[4] = {};
            if (!std::equal(state, state + 4, last)) {
                std::copy(state, state + 4, last);
                std::fprintf(stderr, "TRIAEVUM_VR ruto frame: action %u parent 0x%08X held 0x%08X sf1 0x%08X\n", state[0], state[1], state[2], state[3]);
            }
        }
    }
    if (!VrFirstPersonStick(matrix) || Fast::Vr::GameCinema() || play == 0U || actor == 0U) return;
    uint32_t player = 0U, held = 0U, flags1 = 0U, id = 0U;
    if (!memory.Read32(play + kPlayPlayer, &player) || player == 0U || !memory.Read32(player + 0x1224U, &held) ||
        !memory.Read32(player + 0x1710U, &flags1) || (flags1 & 0x800U) == 0U || !memory.Read32(actor, &id))
        return;
    // Princess Ruto while the game is still lifting her (carrying set, his held actor not yet; she is within 80 units of
    // him): at the hands already, not over his head on the way up
    const bool rutoLifting = held == 0U && (id & 0xFFFFU) == 0x00A1U && RutoBesideLink(memory, player, actor);
    if (held != actor && !rutoLifting) return;
    if ((id & 0xFFFFU) == 0x00A1U) {   // Princess Ruto: in both hands
        float at[3];
        int16_t yaw = 0, roll = 0;
        RutoHold hold;
        if (!RutoAtHands(memory, actor, at, &yaw, &roll, &hold)) return;
        for (uint32_t axis = 0; axis < 3U; ++axis)
            (void)memory.Write32(actor + 0x28U + axis * 4U, std::bit_cast<uint32_t>(at[axis]));
        (void)memory.Write16(actor + 0xBCU, 0U);
        (void)memory.Write16(actor + 0xBEU, static_cast<uint16_t>(yaw));
        (void)memory.Write16(actor + 0xC0U, static_cast<uint16_t>(roll));
        static const bool rutoTrace = std::getenv("TRIAEVUM_VR_CARRY_TRACE") != nullptr;
        // ... TRIAEVUM_VR_CARRY_TRACE=1: where she is held, every frame
        if (rutoTrace) {
            uint32_t feet = 0U;
            (void)memory.Read32(player + 0x2CU, &feet);
            std::fprintf(stderr, "TRIAEVUM_VR Ruto in both hands: origin %.1f %.1f %.1f (%.0f above Link's feet), eyes %.1f %.1f %.1f, "
                         "yaw 0x%04X, roll %d; pushed out %.2f m, her model's room %.3f m from the eyes, %.3f m from the line "
                         "down from them\n",
                         at[0], at[1], at[2], at[1] - std::bit_cast<float>(feet), hold.Eye[0], hold.Eye[1], hold.Eye[2],
                         static_cast<uint16_t>(yaw), roll, hold.Pushed, hold.FromEyes, hold.Clear);
        }
        return;
    }
    const int hand = gCarry.Hand >= 0 && gCarry.Carried == actor ? gCarry.Hand : Fast::Vr::DominantHand();
    float at[3];
    uint16_t params = 0U;
    uint32_t feet = 0U;
    (void)memory.Read16(actor + 0x1CU, &params);
    const float floorY = memory.Read32(player + 0x2CU, &feet) ? std::bit_cast<float>(feet)
                                                               : std::numeric_limits<float>::quiet_NaN();
    if (!HeldPointAtHand(memory, actor, id, params, hand, at, floorY)) return;
    // TRIAEVUM_VR_CARRY_TRACE=1: where it is held, now and then.
    static const bool carryTrace = std::getenv("TRIAEVUM_VR_CARRY_TRACE") != nullptr;
    if (static uint32_t placed = 0U; carryTrace && (placed++ % 60U) == 0U) {
        Fast::Vr::HandSample sample;
        float palm[3] = {};
        if (Fast::Vr::LatestHand(hand, &sample) && sample.Valid) (void)VrTrackingPointToWorld(sample.Grip.Position, palm);
        float scale[3] = {};
        (void)ReadScale(memory, actor, scale);
        std::fprintf(stderr, "TRIAEVUM_VR carried 0x%04X: origin %.0f %.0f %.0f, palm %.0f %.0f %.0f, scale %.4f, %.0f units a metre\n",
                     id & 0xFFFFU, at[0], at[1], at[2], palm[0], palm[1], palm[2], scale[0], Fast::Vr::UnitsPerMetre());
    }
    for (int axis = 0; axis < 3; ++axis)
        (void)memory.Write32(actor + 0x28U + static_cast<uint32_t>(axis) * 4U, std::bit_cast<uint32_t>(at[axis]));
    // A Bombchu is turned the way it will run (ChuHeading), so the hand shows it.
    int16_t heading = 0;
    if ((id & 0xFFFFU) == 0x00DAU && ChuHeading(hand, &heading)) (void)memory.Write16(actor + 0xBEU, static_cast<uint16_t>(heading));
}

// A bomb thrown by hand, in its first flight (gFlight): its fall is made a real thing's at the player's scale - 9.81
// m/s2 times Settings::ThrowGravity - in place of the game's own (720 units/s2: two to three times that at Link's size,
// so that a throw at the hand's own speed would drop at the player's feet). The game adds an actor's gravity (+0x70; a
// bomb's is set to -1.2 anew by each update of its own) times a third of its update rate to its speed down (+0x64,
// units a thirtieth of a second) each update - 600 units/s2 for a gravity of 1 at any rate: the difference is added
// here, before the bomb's update. The flight is over once it touches the ground or a wall (the game's bounce and roll
// from there), is caught again or is gone, or after 3 s. Only a bomb: the other things Link lifts move by code of their
// own (a rock's steps are half as long again, its gravity whole each update); HandFlightStep flies them.
void FlightStep(oot3d::recomp::a32::MemoryBus& memory, uint32_t actor) {
    auto& f = gFlight;
    if (actor == 0U || actor != f.Actor) return;
    const float scale = Fast::Vr::CurrentSettings().ThrowGravity;
    uint32_t word = 0U, parent = 1U, gravityBits = 0U, speedBits = 0U, rates = 0U;
    uint16_t touching = 0U, rate = 2U;
    if (Now() > f.Until || !(scale > 0.0F) || !memory.Read32(actor, &word) || (word & 0xFFFFU) != 0x0010U ||
        !memory.Read32(actor + 0x124U, &parent) || parent != 0U || !memory.Read16(actor + 0x90U, &touching) ||
        (touching & 0x000BU) != 0U || !memory.Read32(actor + 0x70U, &gravityBits) || !memory.Read32(actor + 0x64U, &speedBits)) {
        uint32_t x = 0U, y = 0U, z = 0U;
        (void)memory.Read32(actor + 0x28U, &x), (void)memory.Read32(actor + 0x2CU, &y), (void)memory.Read32(actor + 0x30U, &z);
        Trace("TRIAEVUM_VR flight over after %.2f s at %.0f %.0f %.0f (touching 0x%04X)\n", Now() - (f.Until - 3.0),
              std::bit_cast<float>(x), std::bit_cast<float>(y), std::bit_cast<float>(z), touching);
        f = {};
        return;
    }
    if (memory.Read32(0x0051B2F4U, &rates) && rates != 0U) (void)memory.Read16(rates + 0x110U, &rate);
    const float perUpdate = static_cast<float>(std::clamp<int>(static_cast<int16_t>(rate), 1, 3)) / 3.0F;
    const float wanted = -9.81F * std::max(1.0F, Fast::Vr::UnitsPerMetre()) * scale / 600.0F;
    const float speed = std::bit_cast<float>(speedBits) + (wanted - std::bit_cast<float>(gravityBits)) * perUpdate;
    (void)memory.Write32(actor + 0x64U, std::bit_cast<uint32_t>(speed));
    // In the air the game also slows it - 0.08 off its speed across, times the same share of its update rate, each
    // update: a quarter of a long throw's speed gone in a second. That is given back, so it lands where the throw sends
    // it.
    uint32_t acrossBits = 0U;
    if (memory.Read32(actor + 0x6CU, &acrossBits) && std::bit_cast<float>(acrossBits) > 0.08F)
        (void)memory.Write32(actor + 0x6CU, std::bit_cast<uint32_t>(std::bit_cast<float>(acrossBits) + 0.08F * perUpdate));
    static const bool trace = std::getenv("TRIAEVUM_VR_THROW_TRACE") != nullptr;   // Tests: its path, every update
    if (trace) {
        uint32_t x = 0U, y = 0U, z = 0U;
        (void)memory.Read32(actor + 0x28U, &x), (void)memory.Read32(actor + 0x2CU, &y), (void)memory.Read32(actor + 0x30U, &z);
        std::fprintf(stderr, "TRIAEVUM_VR flight %.3f s: at %.1f %.1f %.1f, up %.2f (its gravity %.2f, wanted %.2f)\n",
                     Now() - (f.Until - 3.0), std::bit_cast<float>(x), std::bit_cast<float>(y), std::bit_cast<float>(z), speed,
                     std::bit_cast<float>(gravityBits), wanted);
    }
}

// A thing other than a bomb thrown or dropped by hand (gHandFlight): its first flight is the hand's throw under a real
// fall at the player's scale (9.81 m/s2 times Settings::ThrowGravity), as a bomb's is, so that every thrown thing
// answers to the hand alike. Each of them moves by code of its own (a rock's steps half as long again and its gravity
// whole each update, a bush slowed by the air, a pot or a crate at the game's gravity - two to three times a real one
// at Link's size), so they are not corrected one by one: at each of its updates (its entry) it is put where the throw
// has it by then and given the throw's speed there (+0x60..0x68 and its speed across +0x6C along its yaw +0x36, units a
// thirtieth of a second: both kinds of motion read one or the other), and its own update moves it on one step and tests
// the ground and walls along it as ever. The flight is over once it has touched the ground, a wall, a ceiling or water
// (bgCheckFlags +0x90: its own landing, breaking or bounce from there), is caught again or gone, or after 3 s.
void HandFlightStep(oot3d::recomp::a32::MemoryBus& memory, uint32_t actor) {
    auto& f = gHandFlight;
    if (actor == 0U || actor != f.Actor) return;
    uint32_t word = 0U, parent = 1U;
    uint16_t touching = 0U;
    const bool over = Now() > f.Until || !memory.Read32(actor, &word) || (word & 0xFFFFU) != f.Id ||
                      !memory.Read32(actor + 0x124U, &parent) || parent != 0U || !memory.Read16(actor + 0x90U, &touching) ||
                      (f.Updates > 0 && (touching & 0x003BU) != 0U);
    if (over) {
        uint32_t x = 0U, y = 0U, z = 0U;
        (void)memory.Read32(actor + 0x28U, &x), (void)memory.Read32(actor + 0x2CU, &y), (void)memory.Read32(actor + 0x30U, &z);
        Trace("TRIAEVUM_VR hand flight of 0x%04X over after %d updates at %.0f %.0f %.0f (touching 0x%04X)\n", f.Id, f.Updates,
              std::bit_cast<float>(x), std::bit_cast<float>(y), std::bit_cast<float>(z), touching);
        f = {};
        return;
    }
    const float t = static_cast<float>(f.Updates++) / 30.0F;   // Its own update moves it on to the next
    const float fall = -9.81F * std::max(1.0F, Fast::Vr::UnitsPerMetre()) * std::max(0.0F, Fast::Vr::CurrentSettings().ThrowGravity);
    const float at[3] = {f.Start[0] + f.Velocity[0] * t, f.Start[1] + f.Velocity[1] * t + 0.5F * fall * t * t,
                         f.Start[2] + f.Velocity[2] * t};
    const float v[3] = {f.Velocity[0], f.Velocity[1] + fall * t, f.Velocity[2]};
    for (uint32_t axis = 0; axis < 3U; ++axis) {
        (void)memory.Write32(actor + 0x28U + axis * 4U, std::bit_cast<uint32_t>(at[axis]));
        (void)memory.Write32(actor + 0x60U + axis * 4U, std::bit_cast<uint32_t>(v[axis] / 30.0F));
    }
    const float across = std::hypot(v[0], v[2]);
    (void)memory.Write32(actor + 0x6CU, std::bit_cast<uint32_t>(across / 30.0F));
    if (across > 1.0F) {
        constexpr float kToBinary = 32768.0F / 3.14159265358979F;
        (void)memory.Write16(actor + 0x36U, static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::atan2(v[0], v[2]) * kToBinary))));
    }
    static const bool trace = std::getenv("TRIAEVUM_VR_THROW_TRACE") != nullptr;   // Tests: its path, every update
    if (trace)
        std::fprintf(stderr, "TRIAEVUM_VR hand flight of 0x%04X, update %d: at %.1f %.1f %.1f, up %.1f units/s (touching 0x%04X)\n",
                     f.Id, f.Updates, at[0], at[1], at[2], v[1], touching);
}

// The start of a hand flight (HandFlightStep) for a thing let go by hand: from where it is, with the throw (world units
// a second; null: dropped). Not for a bomb (FlightStep) nor a Bombchu (its own run).
void StartHandFlight(oot3d::recomp::a32::MemoryBus& memory, uint32_t actor, const float velocity[3]) {
    uint32_t id = 0U, bits[3] = {};
    if (!(Fast::Vr::CurrentSettings().ThrowGravity > 0.0F) || !memory.Read32(actor, &id) || !memory.Read32(actor + 0x28U, &bits[0]) ||
        !memory.Read32(actor + 0x2CU, &bits[1]) || !memory.Read32(actor + 0x30U, &bits[2]))
        return;
    switch (id & 0xFFFFU) {
    case 0x004CU: case 0x014EU: case 0x0111U: case 0x0110U: case 0x0125U: case 0x0019U: break;
    default: return;
    }
    auto& f = gHandFlight;
    f = {};
    f.Actor = actor;
    f.Id = id & 0xFFFFU;
    for (int axis = 0; axis < 3; ++axis) {
        f.Start[axis] = std::bit_cast<float>(bits[axis]);
        f.Velocity[axis] = velocity != nullptr ? velocity[axis] : 0.0F;
    }
    f.Until = Now() + 3.0;
}

// The game's two yes/no tests answered for first person where they return (block hooks at their call sites' returns):
// the whole-program module does not offer a guest patch at every call - least of all at a small leaf function
// (Health_IsCritical's is offered at 3 to 7 of 12 to 14 calls; Player_MirrorShieldInHand is one too) - while the block
// after a call is notified each time. Both are pure tests (no stores), so their answer can be replaced after the fact.
// The first: the Mirror Shield raised by hand (its grip), not the game's own "in his hand".
bool MirrorShieldRaised(uint32_t play, oot3d::recomp::a32::MemoryBus& memory) {
    uint32_t player = 0U;
    uint8_t shieldBits = 0U;
    const bool raised = gCombat.ShieldInHand && play != 0U && memory.Read32(play + kPlayPlayer, &player) &&
                        player != 0U && memory.Read8(player + 0x1A6U, &shieldBits) &&
                        static_cast<int8_t>(shieldBits) == 3;
    static bool lastRaised = false;
    if (raised != lastRaised) {
        lastRaised = raised;
        Trace("TRIAEVUM_VR the Mirror Shield %s light (the grip)\n", raised ? "reflects" : "no longer reflects");
    }
    return raised;
}

// The second: the hookshot's reticle when it is ready to fire (stateFlags1 0x8 and +0x2218, the game's own test), or
// the bow's (Link "holds the longshot" for it), unless the play state's +0x2147 holds it back; the game's wants the
// Z-target or the first-person aim as well.
bool ReticleShown(uint32_t player, uint32_t play, oot3d::recomp::a32::MemoryBus& memory) {
    uint32_t flags = 0U;
    uint16_t ready = 0U;
    uint8_t held = 1U;
    const bool show = memory.Read8(play + 0x2147U, &held) && held == 0U &&
                      (gReticlePlayer == player ||
                       (memory.Read32(player + 0x1710U, &flags) && (flags & 0x8U) != 0U &&
                        memory.Read16(player + 0x2218U, &ready) && ready != 0U));
    static bool reported = false;
    if (show && !reported) {
        reported = true;
        std::fprintf(stderr, "TRIAEVUM_VR the game's reticle shown (%s)\n", gReticlePlayer == player ? "bow" : "hookshot");
    }
    return show;
}

// Twinrova's guard test around her action (kTwinrovaActionCall/Return): Link's stateFlags1, right hand and facing are
// set as the game's guard has them - the shield up (0x400000), the shield in the right hand (10), Link facing where the
// shield faces - while the Mirror Shield is raised by hand. They are put back as the action returns (or at the next
// call, should a return be missed).
struct TwinrovaGuard {
    bool Applied = false;
    uint32_t Player = 0U, Flags = 0U;
    uint8_t RightHand = 0U;
    uint16_t Yaw = 0U;
    bool TurnedToSister = false;   // The shield's front is towards the sister: Link faces her
} gTwinrovaGuard;
void RestoreTwinrovaGuard(oot3d::recomp::a32::MemoryBus& memory) {
    if (!gTwinrovaGuard.Applied) return;
    gTwinrovaGuard.Applied = false;
    const uint32_t player = gTwinrovaGuard.Player;
    uint32_t flags = 0U;
    // Only the guard bit is put back: the action may have changed the others.
    if (memory.Read32(player + 0x1710U, &flags))
        (void)memory.Write32(player + 0x1710U, (flags & ~0x400000U) | (gTwinrovaGuard.Flags & 0x400000U));
    (void)memory.Write8(player + 0x1B5U, gTwinrovaGuard.RightHand);
    (void)memory.Write16(player + 0xBEU, gTwinrovaGuard.Yaw);
}
void ApplyTwinrovaGuard(oot3d::recomp::a32::MemoryBus& memory, uint32_t sister) {
    RestoreTwinrovaGuard(memory);
    uint32_t game = 0U, player = 0U, flags = 0U;
    uint8_t rightHand = 0U;
    uint16_t yaw = 0U;
    if (!memory.Read32(0x005043E0U, &game) || game == 0U || !MirrorShieldRaised(game, memory) ||
        !memory.Read32(game + kPlayPlayer, &player) || player == 0U || player != gShieldMatrixPlayer ||
        !memory.Read32(player + 0x1710U, &flags) || !memory.Read8(player + 0x1B5U, &rightHand) ||
        !memory.Read16(player + 0xBEU, &yaw))
        return;
    // The shield's outward face: the matrix's z is its face turned back towards Link.
    float face[3] = {-gShieldMatrix[2], -gShieldMatrix[6], -gShieldMatrix[10]};
    const float fx = face[0], fz = face[2];
    if (!(std::abs(fx) + std::abs(fz) > 1.0e-4F)) return;
    const float facing = std::atan2(fx, fz);   // OoT yaw: 0 faces +z
    gTwinrovaGuard = {true, player, flags, rightHand, yaw};
    (void)memory.Write32(player + 0x1710U, flags | 0x400000U);
    (void)memory.Write8(player + 0x1B5U, 10U);
    // Link's facing for the beam's facing test (|Link - the sister + half a turn| under 45 degrees): in first person
    // the shield in the hand is what faces the beam, not his body. So while the shield's front points at the sister
    // whose action this is (within 70 degrees, from the shield's centre to her), he faces her squarely; otherwise he
    // faces where the shield faces. Whether the beam strikes the shield is then the shield's own test (kTwBeamLocal).
    // Z-targeting needs nothing more: the shield turned to her is enough.
    uint16_t sisterYaw = 0U;
    float toSister[3] = {};
    bool known = sister != 0U && memory.Read16(sister + 0xBEU, &sisterYaw);
    float sisterAt[3] = {};
    for (int axis = 0; axis < 3; ++axis) {
        uint32_t bits = 0U;
        known = known && memory.Read32(sister + 0x28U + 4U * static_cast<uint32_t>(axis), &bits);
        sisterAt[axis] = std::bit_cast<float>(bits);
    }
    // Tests: TRIAEVUM_VR_TW_TEST_SHIELD=1 holds the shield up before Link's chest, 30 units out, its front at the
    // sister whose action it is, so the beam's stop and the rebound can be seen without aiming a real hand.
    static const bool testShield = std::getenv("TRIAEVUM_VR_TW_TEST_SHIELD") != nullptr;
    if (testShield && known) {
        float linkAt[3] = {};
        for (int axis = 0; axis < 3; ++axis) {
            uint32_t bits = 0U;
            (void)memory.Read32(player + 0x28U + 4U * static_cast<uint32_t>(axis), &bits);
            linkAt[axis] = std::bit_cast<float>(bits);
        }
        linkAt[1] += 45.0F;
        float out[3] = {sisterAt[0] - linkAt[0], sisterAt[1] - linkAt[1], sisterAt[2] - linkAt[2]};
        const float outLength = std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
        if (outLength > 1.0F) {
            for (float& v : out) v /= outLength;
            const float scale = std::sqrt(gShieldMatrix[0] * gShieldMatrix[0] + gShieldMatrix[4] * gShieldMatrix[4] +
                                          gShieldMatrix[8] * gShieldMatrix[8]);
            // TRIAEVUM_VR_TW_TEST_SHIELD=other: its face (the rebound's way) is turned at the other sister, so the shot
            // should strike her; otherwise back at the one shooting.
            static const bool atOther = std::strcmp(std::getenv("TRIAEVUM_VR_TW_TEST_SHIELD"), "other") == 0;
            static uint32_t sisters[2] = {};
            if (sisters[0] != sister && sisters[1] != sister) (sisters[0] == 0U ? sisters[0] : sisters[1]) = sister;
            const uint32_t other = sisters[0] == sister ? sisters[1] : sisters[0];
            float aim[3] = {out[0], out[1], out[2]};
            if (atOther && other != 0U) {
                float otherAt[3] = {};
                for (int axis = 0; axis < 3; ++axis) {
                    uint32_t bits = 0U;
                    (void)memory.Read32(other + 0x28U + 4U * static_cast<uint32_t>(axis), &bits);
                    otherAt[axis] = std::bit_cast<float>(bits) - (linkAt[axis] + out[axis] * 30.0F);
                }
                const float l = std::sqrt(otherAt[0] * otherAt[0] + otherAt[1] * otherAt[1] + otherAt[2] * otherAt[2]);
                if (l > 1.0F) for (int axis = 0; axis < 3; ++axis) aim[axis] = otherAt[axis] / l;
            }
            float z[3] = {-aim[0], -aim[1], -aim[2]}, y[3] = {0.0F, 1.0F, 0.0F}, x[3];
            const float along = y[1] * z[1];
            for (int axis = 0; axis < 3; ++axis) y[axis] -= along * z[axis];
            const float yLength = std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
            for (float& v : y) v /= std::max(yLength, 1.0e-6F);
            x[0] = y[1] * z[2] - y[2] * z[1], x[1] = y[2] * z[0] - y[0] * z[2], x[2] = y[0] * z[1] - y[1] * z[0];
            for (int r = 0; r < 3; ++r) {
                gShieldCentre[r] = linkAt[r] + out[r] * 30.0F;
                gShieldMatrix[r * 4 + 0] = x[r] * scale, gShieldMatrix[r * 4 + 1] = y[r] * scale;
                gShieldMatrix[r * 4 + 2] = z[r] * scale, gShieldMatrix[r * 4 + 3] = gShieldCentre[r];
            }
            for (int axis = 0; axis < 3; ++axis) face[axis] = out[axis];
            WriteShieldMatrix(memory, player);
        }
    }
    for (int axis = 0; axis < 3; ++axis) toSister[axis] = sisterAt[axis] - gShieldCentre[axis];
    const float faceLength = std::sqrt(face[0] * face[0] + face[1] * face[1] + face[2] * face[2]);
    const float sisterLength = std::sqrt(toSister[0] * toSister[0] + toSister[1] * toSister[1] + toSister[2] * toSister[2]);
    const bool turnedToHer = known && faceLength > 1.0e-6F && sisterLength > 1.0e-3F &&
                             (face[0] * toSister[0] + face[1] * toSister[1] + face[2] * toSister[2]) / (faceLength * sisterLength) >
                                 0.342F;
    gTwinrovaGuard.TurnedToSister = turnedToHer;
    (void)memory.Write16(player + 0xBEU,
                         turnedToHer ? static_cast<uint16_t>(sisterYaw + 0x8000U)
                                     : static_cast<uint16_t>(static_cast<int32_t>(std::lround(facing * 32768.0F / 3.14159265F)) & 0xFFFF));
    static bool told = false;
    if (!told) {
        told = true;
        std::fprintf(stderr, "TRIAEVUM_VR Twinrova's action sees the Mirror Shield raised by hand as Link's guard\n");
    }
}

// Ganondorf's floor tiles in first person (kGanonTileDepthTest / kGanonTileSideDepthTest): at a tile's depth test (the
// top's in the first pass, the sides' in the second) its depth (actor+0xF4) is made one that passes both (1.0: above
// the bar, -30 or -2000, and its bits below 0xC1F00000), and its own is kept to be put back as the loop goes on
// (kGanonTileNext / kGanonTileSideNext). TRIAEVUM_VR_GANON_TILE_CULL=1 keeps the game's tests (for comparisons); =hide
// makes the depth one that fails them (-1e9: no tile drawn, to show which surfaces are the tiles).
struct GanonTileSaved {
    uint32_t Tile = 0U, Depth = 0U;
};
GanonTileSaved gGanonTileTop, gGanonTileSide;
int gGanonTilesPassed = 0;   // TRIAEVUM_VR_ROOM_TRACE: tops that went on to be drawn in the last second
int gGanonTilesHiddenAll = 0;   // TRIAEVUM_VR_GANON_TILE_CULL=hideall: tops tested
int gGanonSideTests = 0, gGanonSidesPassed = 0;   // TRIAEVUM_VR_ROOM_TRACE: the second pass's tests and draws
void GanonTileDepth(oot3d::recomp::a32::MemoryBus& memory, uint32_t tile, GanonTileSaved& saved) {
    static const char* const cull = std::getenv("TRIAEVUM_VR_GANON_TILE_CULL");
    static const bool hide = cull != nullptr && std::strcmp(cull, "hide") == 0;
    saved.Tile = 0U;
    if ((cull != nullptr && !hide) || tile == 0U) return;
    uint32_t depth = 0U;
    if (!memory.Read32(tile + 0xF4U, &depth)) return;
    const float wanted = hide ? -1.0e9F : 1.0F;
    if (!hide && std::bit_cast<float>(depth) >= wanted) return;   // In front already: left as it is
    if (!memory.Write32(tile + 0xF4U, std::bit_cast<uint32_t>(wanted))) return;
    saved.Tile = tile, saved.Depth = depth;
}

// The child with the Hylian Shield up (the off grip holds it): too big for him, he walks at half speed. The game's
// stick-to-speed step (0x2BBBCC, from Player_GetMovementSpeedAndYaw: walking, running, the Z-target walks) ends by
// keeping the speed under a cap, player+0x226C. Where that cap is about to be read (kWalkSpeedCapRead) it is halved
// while the shield is up, and the game's own value is put back where the step returns (kWalkSpeedStepReturn,
// kWalkSpeedStepReturnB) - and from UpdateVrCombat should a step not return - so only that step sees it: his rolls,
// sidehops, jumps and ledges, which read the cap or set their speed themselves, are left as they are. Not while he swims,
// climbs or hangs (stateFlags1 0x08000000, 0x00200000, 0x00002000).
// TRIAEVUM_VR_BIG_SHIELD_SPEED=<share>: 0.1 to 1 (1: no change), default 0.5.
void BigShieldWalkCap(uint32_t player, oot3d::recomp::a32::MemoryBus& memory, bool atRead) {
    static const float share = [] {
        const char* value = std::getenv("TRIAEVUM_VR_BIG_SHIELD_SPEED");
        return value != nullptr ? std::clamp(static_cast<float>(std::atof(value)), 0.1F, 1.0F) : 0.5F;
    }();
    static float own = 0.0F, base = 0.0F;   // The cap as written here, and the game's own before it
    static uint32_t ownPlayer = 0U;
    if (player != ownPlayer) own = 0.0F, base = 0.0F, ownPlayer = player;
    uint32_t capBits = 0U, flags = 0U;
    if (!memory.Read32(player + 0x226CU, &capBits) || !memory.Read32(player + 0x1710U, &flags)) return;
    const float cap = std::bit_cast<float>(capBits);
    const bool ours = own != 0.0F && cap == own;
    if (!ours) base = cap;   // The game set its own cap since: that is the one to halve or keep
    const bool slow = gCombat.BigShield && share < 1.0F && (flags & 0x08202000U) == 0U && base > 0.0F;
    if (slow && atRead) {
        own = base * share;
        (void)memory.Write32(player + 0x226CU, std::bit_cast<uint32_t>(own));
    } else if (ours) {
        (void)memory.Write32(player + 0x226CU, std::bit_cast<uint32_t>(base));
        own = 0.0F;
    }
}

namespace {
// Only the game's own nonlethal reactions
// arrive here. A second sword stroke within 3 s slows that one playback.
// The next native animation installs its own rate. Never re-enter the action.
struct StalfosGuard {
    uint32_t Play = 0;
    uint64_t Epoch = 0;
    unsigned Serial = 0;
    uint8_t Health = 0;
    double Last = -1.0, RecoverUntil = -1.0;

    bool Hit(uint32_t play, uint64_t epoch, unsigned serial, uint8_t health, double now) {
        if (play != Play || epoch != Epoch || now < Last || health > Health) *this = {};
        if (Last >= 0.0 && (Serial == serial || now < RecoverUntil)) return false;
        const bool stagger = Last >= 0.0 && Last >= RecoverUntil && now - Last <= 3.0;
        Play = play;
        Epoch = epoch;
        Serial = serial;
        Health = health;
        Last = now;
        if (stagger) RecoverUntil = now + 4.0;
        return stagger;
    }
};

void StalfosPoise(oot3d::recomp::a32::MemoryBus& memory, uint32_t actor, uint32_t play, uint32_t animation) {
    static const int forced = CombatOverride("TRIAEVUM_VR_STALFOS_POISE");
    static std::map<uint32_t, StalfosGuard> guards;
    if (!(forced < 0 ? Fast::Vr::CurrentSettings().StalfosPoise : forced == 1)) {
        if (!guards.empty()) guards.clear();
        return;
    }
    const auto& c = gCombat;
    if (!actor || !play || !c.Active || c.LastTime < 0.0 ||
        gHeldAction < 3U || gHeldAction > 5U || Fast::Vr::GameCinema()) return;
    // Body cylinder: +8 attacker, +0x34 attacking collider. Exclude ranged
    // hits, shield contacts, unrelated damage and death animations.
    constexpr uint32_t body = 0x1C90U, skel = 0x1E0U;
    uint32_t player = 0, attacker = 0, collider = 0, clip = 0, speed = 0;
    uint16_t id = 0;
    uint8_t hp = 0, damage = 0;
    if (!memory.Read16(actor, &id) || id != 2U || !memory.Read32(play + kPlayPlayer, &player) || !player ||
        !memory.Read32(actor + body + 8U, &attacker) || attacker != player ||
        !memory.Read32(actor + body + 0x34U, &collider) ||
        std::find(std::begin(kPlayerSwordQuads), std::end(kPlayerSwordQuads), collider - player) == std::end(kPlayerSwordQuads) ||
        !memory.Read8(actor + 0xB7U, &hp) || !hp || !memory.Read8(actor + 0xB8U, &damage) || !damage ||
        !memory.Read32(actor + skel + 0x30U, &clip) || clip != animation ||
        !memory.Read32(actor + skel + 0x40U, &speed) || speed != std::bit_cast<uint32_t>(1.0F)) return;

    for (auto it = guards.begin(); it != guards.end();) {
        if (it->second.Play != play || it->second.Epoch != c.Epoch || c.LastTime - it->second.Last > 4.0)
            it = guards.erase(it);
        else ++it;
    }
    const bool stagger = guards[actor].Hit(play, c.Epoch, c.State.Serial, hp, c.LastTime);
    const bool changed = stagger && memory.Write32(actor + skel + 0x40U, std::bit_cast<uint32_t>(0.70F));
    Trace("TRIAEVUM_VR Stalfos poise: %08X swing %u hp %u damage %u clip %u rate %s\n",
          actor, c.State.Serial, unsigned(hp), unsigned(damage), clip, changed ? "0.70" : "1.00");
}
} // namespace

void ApplyVrCombatHook(uint32_t pc, oot3d::recomp::a32::GuestState& state, oot3d::recomp::a32::MemoryBus& memory) {
    if (pc == kStalfosHurt7 || pc == kStalfosHurt8)
        return StalfosPoise(memory, state.r[4], state.r[7], pc == kStalfosHurt7 ? 7U : 8U);
    {
        uint32_t age = 0U;
        if (memory.Read32(kSaveLinkAge, &age)) gChildHands.store(age != 0U, std::memory_order_relaxed);
        PumpSwordHaptics();   // The pulse after a hit's tick, when its moment has come
    }
    if (pc == kEnBombfUpdate || pc == kEnIshiUpdate || pc == kObjTsuboUpdate || pc == kObjKibakoUpdate || pc == kEnKusaUpdate ||
        pc == kEnNiwUpdate) {
        HandFlightStep(memory, state.r[0]);   // A thing thrown by hand flies as a bomb does
        HeldSizeRestore(memory, state.r[0]);
        return;
    }
    if (pc == kItemInUseB || pc == kItemInUseY || pc == kItemInUseX || pc == kItemInUseI || pc == kItemInUseII) {
        // The bow or slingshot drawn from over the shoulder needs no item button of its own. The game puts away an item
        // no button carries, which would take it out and away again and again. While it is the shoulder's, an enabled
        // button's test matches what is held (r0, the bow's or slingshot's action, 8 to 15). A button the game has
        // turned off is passed over before this test, so where it allows no items (the Temple of Time, shops) it is put
        // away as ever.
        if (gHolsterBow != 0U && gBow.Owns && gBow.Slot == kHolsterSlot && state.r[0] >= 8U && state.r[0] <= 15U &&
            state.r[1] != state.r[0]) {
            state.r[1] = state.r[0];
            static bool told = false;
            if (!told) {
                told = true;
                std::fprintf(stderr, "TRIAEVUM_VR the shoulder's bow kept out with no item button (action %u)\n", state.r[0]);
            }
        }
        return;
    }
    if (pc == kTwReflectButton || pc == kTwReflectButtonAfter) {
        // The reflected beam lasts, grows and is drawn only while the shield button (R) is held - the original's
        // BossTw_ShootBeam, CHECK_BTN_ALL(input->cur.button, BTN_R); released, the reflection is reset at once. In
        // first person the shield is raised by the grip and R is never pressed, so the shield would absorb the beam
        // (with its sparks and reflect sound) and reflect nothing. While the Mirror Shield in the hand is the guard, R
        // is set in the input word for this one test and put back in the next block.
        static uint32_t restoreAt = 0U, restoreWord = 0U;
        static bool pending = false;
        if (pc == kTwReflectButtonAfter) {
            if (pending) (void)memory.Write32(restoreAt, restoreWord);
            pending = false;
            return;
        }
        uint32_t word = 0U;
        if (gTwinrovaGuard.Applied && memory.Read32(state.r[4], &word) && (word & 0x100U) == 0U) {
            restoreAt = state.r[4], restoreWord = word, pending = true;
            (void)memory.Write32(state.r[4], word | 0x100U);
            static uint32_t held = 0U;
            static double lastLog = -1.0;
            ++held;
            if (Now() - lastLog > 1.0) {
                lastLog = Now();
                std::fprintf(stderr, "TRIAEVUM_VR tw rebound: the shield held as R for the reflected beam (%u frames)\n", held);
            }
        }
        return;
    }
    if (pc == kGanonTileDepthTest) {
        // Ganondorf's floor tiles are all drawn in first person (kGanonTileDepthTest, GanonTileDepth).
        // TRIAEVUM_VR_ROOM_TRACE counts, once a second, the tiles the game's test hides or would have hidden.
        static const bool gameCull = std::getenv("TRIAEVUM_VR_GANON_TILE_CULL") != nullptr;
        static const bool trace = std::getenv("TRIAEVUM_VR_ROOM_TRACE") != nullptr;
        // TRIAEVUM_VR_GANON_TILE_CULL=hideall: none drawn from the first, in cutscenes too (a test).
        static const bool hideAll = gameCull && std::strcmp(std::getenv("TRIAEVUM_VR_GANON_TILE_CULL"), "hideall") == 0;
        if (hideAll) {
            (void)memory.Write32(state.r[4] + 0xF4U, std::bit_cast<uint32_t>(-1.0e9F));
            ++gGanonTilesHiddenAll;
            return;
        }
        float stick[4];
        if (!VrFirstPersonStick(stick)) return;
        if (trace) {
            uint32_t depthBits = 0U;
            (void)memory.Read32(state.r[4] + 0xF4U, &depthBits);
            // The game's bar, s18: loaded before the first tile.
            const float bar = std::bit_cast<float>(state.vfp[18]);
            static int hidden = 0, seen = 0;
            static float nearest = 0.0F;
            static double last = 0.0;
            ++seen;
            if (!(std::bit_cast<float>(depthBits) > bar)) {
                ++hidden;
                nearest = std::min(nearest, std::bit_cast<float>(depthBits));
            }
            if (Now() - last > 1.0) {
                last = Now();
                std::fprintf(stderr, "TRIAEVUM_VR Ganondorf's floor: %d of %d tile draws %s by the game's depth test (bar %.0f, lowest %.0f); %d went on to be drawn\n",
                             hidden, seen, gameCull ? "hidden" : "kept that would be hidden", bar, nearest, gGanonTilesPassed);
                hidden = seen = gGanonTilesPassed = 0;
                nearest = 0.0F;
            }
            // Every 3 s, the tiles one by one: params, where, depth, the model - then how many, how many on the floor
            // (Ganondorf's blows break them away) and how many the game's test hides.
            static uint32_t listFirst = 0U;
            static int listed = 0, onFloor = 0, behind = 0;
            static double nextList = 0.0;
            const uint32_t tile = state.r[4];
            if (listFirst == 0U && Now() >= nextList) listFirst = tile, listed = onFloor = behind = 0, nextList = Now() + 3.0;
            if (listFirst != 0U) {
                if (tile == listFirst && listed > 0) {
                    // Where Link is: r6 is play + 0x2000 in the first pass, the player at play + 0x20AC.
                    uint32_t player = 0U, lx = 0U, ly = 0U, lz = 0U;
                    if (memory.Read32(state.r[6] + 0xACU, &player) && player != 0U)
                        (void)memory.Read32(player + 0x28U, &lx), (void)memory.Read32(player + 0x2CU, &ly), (void)memory.Read32(player + 0x30U, &lz);
                    std::fprintf(stderr, "TRIAEVUM_VR Ganondorf's floor tiles: %d, %d on the floor, %d behind the game's bar; Link at %.0f %.0f %.0f\n",
                                 listed, onFloor, behind, std::bit_cast<float>(lx), std::bit_cast<float>(ly), std::bit_cast<float>(lz));
                    listFirst = 0U;
                } else {
                    uint16_t params = 0U;
                    uint32_t x = 0U, y = 0U, z = 0U, model = 0U;
                    uint8_t turning = 0U;
                    (void)memory.Read16(tile + 0x1CU, &params);
                    (void)memory.Read32(tile + 0x28U, &x), (void)memory.Read32(tile + 0x2CU, &y), (void)memory.Read32(tile + 0x30U, &z);
                    (void)memory.Read8(tile + 0x1C2U, &turning);
                    (void)memory.Read32(tile + 0x1E4U, &model);
                    static const bool each = std::getenv("TRIAEVUM_VR_ROOM_TRACE")[0] == '2';
                    if (each)
                        std::fprintf(stderr, "TRIAEVUM_VR Ganondorf's floor tile %d: params 0x%X at %.0f %.0f %.0f, depth %.0f, turning %u, model 0x%X\n",
                                     listed, params, std::bit_cast<float>(x), std::bit_cast<float>(y), std::bit_cast<float>(z),
                                     std::bit_cast<float>(depthBits), turning, model);
                    if (std::fabs(std::bit_cast<float>(y)) < 1.0F) ++onFloor;
                    if (!(std::bit_cast<float>(depthBits) > bar)) ++behind;
                    if (++listed > 64) listFirst = 0U;
                }
            }
        }
        GanonTileDepth(memory, state.r[4], gGanonTileTop);
        return;
    }
    if (pc == kGanonTileSideDepthTest) {
        static const char* const cull = std::getenv("TRIAEVUM_VR_GANON_TILE_CULL");
        static const bool hideAll = cull != nullptr && std::strcmp(cull, "hideall") == 0;
        static const bool trace = std::getenv("TRIAEVUM_VR_ROOM_TRACE") != nullptr;
        ++gGanonSideTests;
        static double lastSaid = 0.0;
        if (trace && Now() - lastSaid > 1.0) {
            lastSaid = Now();
            std::fprintf(stderr, "TRIAEVUM_VR Ganondorf's floor, second pass: %d tile tests, %d sides drawn (tops tested %d)\n",
                         gGanonSideTests, gGanonSidesPassed, gGanonTilesHiddenAll);
            gGanonSideTests = gGanonSidesPassed = 0;
        }
        if (hideAll) {
            (void)memory.Write32(state.r[6] + 0xF4U, std::bit_cast<uint32_t>(-1.0e9F));
            return;
        }
        float stick[4];
        if (VrFirstPersonStick(stick)) GanonTileDepth(memory, state.r[6], gGanonTileSide);
        return;
    }
    if (pc == kGanonTileSidePassed) {
        ++gGanonSidesPassed;
        return;
    }
    if (pc == kGanonTilePassed) {
        ++gGanonTilesPassed;
        // hideall: any that got through, once a second.
        static double last = 0.0;
        if (gGanonTilesHiddenAll > 0 && Now() - last > 1.0) {
            last = Now();
            std::fprintf(stderr, "TRIAEVUM_VR Ganondorf's floor (hideall): a tile went on to be drawn (%d tested)\n", gGanonTilesHiddenAll);
        }
        return;
    }
    if (pc == kGanonTileNext || pc == kGanonTileSideNext) {
        // The tile's own depth is put back as the loop goes on: r4 the tile in the first pass, r6 in the second.
        GanonTileSaved& saved = pc == kGanonTileNext ? gGanonTileTop : gGanonTileSide;
        const uint32_t tile = pc == kGanonTileNext ? state.r[4] : state.r[6];
        if (saved.Tile != 0U && saved.Tile == tile) (void)memory.Write32(tile + 0xF4U, saved.Depth);
        saved.Tile = 0U;
        return;
    }
    if (pc == kSwordContactConfirmed) return ChargeContact(state, memory);
    if (pc == kSwordDamageResolved) return ChargeDamage(state, memory);
    if (pc == kPlayerActionReturn) {
        // The sword's charge on Link, each of his updates (gSpinGlow).
        auto& g = gSpinGlow;
        uint32_t play = 0U, link = 0U, flags1 = 0U;
        const uint32_t player = state.r[4];
        if ((!g.Active && !g.Dirty) || !memory.Read32(0x005043E0U, &play) || play == 0U ||
            !memory.Read32(play + kPlayPlayer, &link) || link != player || !memory.Read32(player + 0x1710U, &flags1))
            return;
        if (!g.Active) {
            (void)memory.Write32(player + 0x2240U, 0U);   // 0.0: the bow's string is this amount too
            g.Dirty = false;
            return;
        }
        // The amount rises through the game's 0.1 to 0.15 over an update at least: its hum's start is there.
        g.Written = g.Written < 0.15F ? std::min(g.Charge, g.Written + 0.04F) : g.Charge;
        (void)memory.Write32(player + 0x1710U, flags1 | 0x1000U);
        (void)memory.Write32(player + 0x2240U, std::bit_cast<uint32_t>(g.Written));
        g.Dirty = true;
        return;
    }
    if (pc == kShutterDrawCsReturn) {
        // A sliding door is always drawn in first person (kShutterDrawCsReturn): its view-yaw test is skipped.
        // TRIAEVUM_VR_SHUTTER_CULL=1 keeps the game's own test, for comparisons.
        static const bool gameCull = std::getenv("TRIAEVUM_VR_SHUTTER_CULL") != nullptr;
        float stick[4];
        // (and from the cutscene camera: the game's heading there is the camera's less the head's turn)
        if (!gameCull && (VrFirstPersonStick(stick) || VrCutsceneCamera()) && state.r[0] == 0U) {
            state.r[0] = 1U;
            // Traced: the doors the game's test would have hidden (r5 the door, r4 play: the view's eye +0x1B8/+0x1C0,
            // at +0x1C4/+0x1CC).
            static const bool trace = std::getenv("TRIAEVUM_VR_ROOM_TRACE") != nullptr;
            if (trace) {
                const auto f = [&](uint32_t address) {
                    uint32_t bits = 0U;
                    (void)memory.Read32(address, &bits);
                    return std::bit_cast<float>(bits);
                };
                const uint32_t door = state.r[5], play = state.r[4];
                const float ex = f(play + 0x1B8U), ez = f(play + 0x1C0U);
                const float toDoor = std::atan2(f(door + 0x28U) - ex, f(door + 0x30U) - ez);
                const float toAt = std::atan2(f(play + 0x1C4U) - ex, f(play + 0x1CCU) - ez);
                const float off = std::fabs(std::remainder(toDoor - toAt, 6.2831853F)) * 57.2958F;
                static int kept = 0, seen = 0;
                static double last = 0.0;
                ++seen;
                if (off > 90.0F) ++kept;
                if (Now() - last > 1.0) {
                    last = Now();
                    std::fprintf(stderr, "TRIAEVUM_VR doors: %d of %d sliding-door draws kept that the game would have hidden\n",
                                 kept, seen);
                    kept = seen = 0;
                }
            }
        }
        return;
    }
    if (pc == kGohmaLookTest) {
        // Gohma on the ceiling, waiting to be looked at (kGohmaLookTest): her projectedPos is the headset's view of her
        // - centred (0, 0, distance) while the eyes are within 30 degrees of her and 800 units, as the game's own
        // window (about its middle third) - so the game counts its 24 frames and starts the fight.
        const uint32_t goma = state.r[4];
        Fast::Vr::HeadState head;
        float eye[3], forward[3], local[3];
        const float back[3] = {0.0F, 0.0F, -1.0F};
        if (!Fast::Vr::LatestHead(&head) || !VrTrackingPointToWorld(head.Head.Position, eye)) return;
        Fast::Vr::Rotate(head.Head.Orientation, back, local);
        if (!VrTrackingDirectionToWorld(local, forward)) return;
        float at[3] = {}, d[3] = {};
        uint32_t bits = 0U;
        for (int axis = 0; axis < 3; ++axis) {
            if (!memory.Read32(goma + 0x38U + 4U * axis, &bits)) return;   // Her focus: her body
            at[axis] = std::bit_cast<float>(bits);
            d[axis] = at[axis] - eye[axis];
        }
        const float distance = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        const float forwardLength = std::sqrt(forward[0] * forward[0] + forward[1] * forward[1] + forward[2] * forward[2]);
        if (distance < 1.0F || forwardLength < 1.0e-4F) return;
        const float cosine = (d[0] * forward[0] + d[1] * forward[1] + d[2] * forward[2]) / (distance * forwardLength);
        const bool looking = cosine > 0.866F && distance < 1200.0F;   // 30 degrees; she hangs high over the room
        static bool wasLooking = false;
        if (looking != wasLooking) {
            wasLooking = looking;
            std::fprintf(stderr, "TRIAEVUM_VR Gohma: %s (%.0f degrees off, %.0f units)\n",
                         looking ? "looked at: the game counts it" : "not looked at", std::acos(std::clamp(cosine, -1.0F, 1.0F)) * 57.2958F,
                         distance);
        }
        if (!looking) return;
        const float projected[3] = {0.0F, 0.0F, std::clamp(distance * 0.6F, 1.0F, 799.0F)};
        for (int axis = 0; axis < 3; ++axis)
            (void)memory.Write32(goma + 0xECU + 4U * axis, std::bit_cast<uint32_t>(projected[axis]));
        return;
    }
    if (pc == kTwBeamLocal) {
        // The sisters' beam against the Mirror Shield in the hand: it rebounds as off a mirror, leaving from Link's
        // shield, and can be angled to strike the other sister. The game's near test takes a point in front of Link's
        // chest into the beam's frame (sp+0x4C: across under a width, up under a height, along past a start and within
        // the beam's length); in first person the shield is in the hand, not there. While it is raised as the guard,
        // the test is the shield's instead: its centre in the beam's frame, within the shield's reach of the beam's
        // line. Passed, the point is the shield's (sp+0x58: the beam then stops there - its length, sp+0x58's length -
        // and the rebound goes from it along the shield's facing, player+0x243C, written now); missed, it fails and the
        // beam goes on at Link.
        if (!gTwinrovaGuard.Applied) return;
        const uint32_t sp = state.r[13], sister = state.r[6];
        float origin[3] = {}, ax = 0.0F, ay = 0.0F, length = 0.0F, gameLocal[3] = {}, gameDiff[3] = {};
        uint32_t bits = 0U, limitBits = 0U;
        bool ok = memory.Read32(0x003D3F5CU, &limitBits);
        for (int axis = 0; axis < 3; ++axis) {
            ok = ok && memory.Read32(sister + 228U + 4U * axis, &bits), origin[axis] = std::bit_cast<float>(bits);
            ok = ok && memory.Read32(sp + 76U + 4U * axis, &bits), gameLocal[axis] = std::bit_cast<float>(bits);
            ok = ok && memory.Read32(sp + 88U + 4U * axis, &bits), gameDiff[axis] = std::bit_cast<float>(bits);
        }
        ok = ok && memory.Read32(sister + 368U, &bits), ax = std::bit_cast<float>(bits);
        ok = ok && memory.Read32(sister + 372U, &bits), ay = std::bit_cast<float>(bits);
        ok = ok && memory.Read32(sister + 388U, &bits), length = std::bit_cast<float>(bits);
        if (!ok) return;
        // The beam's frame: a turn about x and one about y, in the order and the senses that give the game's own point.
        // All eight are tried and the one matching it is kept.
        int variant = 0;
        const auto rotate = [&](int v, const float d[3], float out[3]) {
            const float a = (v & 1) ? -ax : ax, b = (v & 2) ? -ay : ay;
            const float cx = std::cos(a), sx = std::sin(a), cy = std::cos(b), sy = std::sin(b);
            const auto turnY = [&](const float in[3], float o[3]) { o[0] = cy * in[0] + sy * in[2], o[1] = in[1], o[2] = -sy * in[0] + cy * in[2]; };
            const auto turnX = [&](const float in[3], float o[3]) { o[0] = in[0], o[1] = cx * in[1] - sx * in[2], o[2] = sx * in[1] + cx * in[2]; };
            float mid[3];
            if (v & 4) turnX(d, mid), turnY(mid, out);
            else turnY(d, mid), turnX(mid, out);
        };
        float mismatch = 1.0e30F;
        for (int v = 0; v < 8; ++v) {
            float check[3];
            rotate(v, gameDiff, check);
            const float off = std::abs(check[0] - gameLocal[0]) + std::abs(check[1] - gameLocal[1]) + std::abs(check[2] - gameLocal[2]);
            if (off < mismatch) mismatch = off, variant = v;
        }
        const auto toBeam = [&](const float d[3], float out[3]) { rotate(variant, d, out); };
        const float start = std::bit_cast<float>(limitBits + 0x9C0000U + 0x3C0000U);
        const float shieldDiff[3] = {gShieldCentre[0] - origin[0], gShieldCentre[1] - origin[1], gShieldCentre[2] - origin[2]};
        float shield[3];
        toBeam(shieldDiff, shield);
        const float across = std::hypot(shield[0], shield[1]);
        const bool usable = mismatch < 2.0F && gShieldReach > 0.0F;   // The frame matches the game's; otherwise the game's own test stands
        const bool hit = usable && across < gShieldReach + 6.0F && shield[2] > start && shield[2] <= length + gShieldReach;
        if (usable) {
            const float local[3] = {hit ? 0.0F : 100000.0F, 0.0F, hit ? std::clamp(shield[2], start + 1.0F, std::max(length, start + 1.0F)) : 0.0F};
            for (int axis = 0; axis < 3; ++axis) {
                (void)memory.Write32(sp + 76U + 4U * axis, std::bit_cast<uint32_t>(local[axis]));
                if (hit) (void)memory.Write32(sp + 88U + 4U * axis, std::bit_cast<uint32_t>(shieldDiff[axis]));
            }
            if (hit) WriteShieldMatrix(memory, gTwinrovaGuard.Player);
        }
        static double lastLog = -1.0;
        static uint32_t hits = 0U, misses = 0U;
        ++(hit ? hits : misses);
        if (Now() - lastLog > 1.0) {
            lastLog = Now();
            std::fprintf(stderr, "TRIAEVUM_VR tw shield test: %s (frame %d, check %.1f off); the shield %.0f across the beam (reach %.0f), "
                                 "%.0f along (beam %.0f, from %.0f); the game's chest point %.0f %.0f %.0f; %u hits %u misses\n",
                         !usable ? "the game's own" : hit ? "the shield in the beam" : "the shield out of it", variant, mismatch, across,
                         gShieldReach, shield[2], length, start, gameLocal[0], gameLocal[1], gameLocal[2], hits, misses);
            hits = misses = 0U;
        }
        return;
    }
    if (pc == kTwBeamActive || pc == kTwBeamGuard || pc == kTwBeamFacing || pc == kTwBeamNear || pc == kTwBeamReflected ||
        pc == kTwBeamBlocked || pc == kTwBeamCharge || pc == kTwBeamTimer) {
        // The fight's log: how far the beams get through the reflection check, every 5 s - from the charge timer's end
        // (r0 0 at kTwBeamCharge) and the shot's timer (sister+0x1D0 at kTwBeamTimer, r9 = sister+0x100).
        static uint32_t counts[8] = {}, maxCharge = 0U, maxShot = 0U;
        static int minDiff = 99999;
        static auto since = std::chrono::steady_clock::now();
        const int index = pc == kTwBeamActive ? 0 : pc == kTwBeamGuard ? 1 : pc == kTwBeamFacing ? 2 : pc == kTwBeamNear ? 3
                        : pc == kTwBeamReflected ? 4 : pc == kTwBeamBlocked ? 5 : pc == kTwBeamCharge ? 6 : 7;
        ++counts[index];
        if (pc == kTwBeamCharge) maxCharge = std::max(maxCharge, state.r[0]);
        if (pc == kTwBeamTimer) {
            uint16_t shot = 0U;
            if (memory.Read16(state.r[9] + 0xD0U, &shot)) maxShot = std::max<uint32_t>(maxShot, shot);
        }
        if (pc == kTwBeamGuard) {
            // r4 Link, r5 the sister: the facing test |Link - sister + 0x8000| < 0x2000.
            uint16_t link = 0U, sister = 0U;
            if (memory.Read16(state.r[4] + 0xBEU, &link) && memory.Read16(state.r[5] + 0xBEU, &sister))
                minDiff = std::min(minDiff, std::abs(static_cast<int>(static_cast<int16_t>(link - sister + 0x8000U))));
        }
        if (const auto now = std::chrono::steady_clock::now(); now - since > std::chrono::seconds(5)) {
            std::fprintf(stderr, "TRIAEVUM_VR tw reflection check: charge %u (max timer %u), shot timer %u (max %u), active %u, "
                                 "guard %u (closest facing %.0f degrees off), facing %u, near %u, reflected %u, blocked %u\n",
                         counts[6], maxCharge, counts[7], maxShot, counts[0], counts[1],
                         minDiff == 99999 ? -1.0 : minDiff * 180.0 / 32768.0, counts[2], counts[3], counts[4], counts[5]);
            for (auto& count : counts) count = 0U;
            maxCharge = maxShot = 0U, minDiff = 99999, since = now;
        }
        return;
    }
    if (pc == kTwinrovaBeamChoice || pc == kTwinrovaBeamReflect) {
        static uint32_t choices = 0U, nonZero = 0U, reflects = 0U, lastValue = 0xFFFFFFFFU;
        static auto since = std::chrono::steady_clock::now();
        if (pc == kTwinrovaBeamChoice) {
            uint16_t value = 0U, id = 0U, otherId = 0U, yaw = 0U, linkYaw = 0U;
            uint32_t game = 0U, player = 0U, flags = 0U;
            (void)memory.Read16(state.r[6] + 0xD0U, &value);
            (void)memory.Read16(state.r[4], &id);
            (void)memory.Read16(state.r[6], &otherId);
            (void)memory.Read16(state.r[4] + 0xBEU, &yaw);
            if (memory.Read32(0x005043E0U, &game) && game != 0U && memory.Read32(game + kPlayPlayer, &player) && player != 0U) {
                (void)memory.Read16(player + 0xBEU, &linkYaw);
                (void)memory.Read32(player + 0x1710U, &flags);
            }
            ++choices;
            if (value != 0U) ++nonZero;
            if (value != lastValue) {
                lastValue = value;
                std::fprintf(stderr, "TRIAEVUM_VR tw beam choice: r4 0x%08X (id 0x%04X, yaw %d) r6 0x%08X (id 0x%04X) +0xD0 = %u; "
                                     "Link 0x%08X yaw %d flags1 0x%08X (guard applied %d)\n",
                             state.r[4], id, static_cast<int16_t>(yaw), state.r[6], otherId, value, player,
                             static_cast<int16_t>(linkYaw), flags, gTwinrovaGuard.Applied ? 1 : 0);
            }
        } else {
            ++reflects;
        }
        if (const auto now = std::chrono::steady_clock::now(); now - since > std::chrono::seconds(5)) {
            if (choices + reflects != 0U)
                std::fprintf(stderr, "TRIAEVUM_VR tw beam: %u choices (%u non-zero), %u reflections in 5 s\n", choices, nonZero, reflects);
            choices = nonZero = reflects = 0U, since = now;
        }
        return;
    }
    if (pc == kTwinrovaActionCall || pc == kTwinrovaActionReturn) {
        float stick[4];
        if (pc == kTwinrovaActionReturn || !VrFirstPersonStick(stick) || Fast::Vr::GameCinema()) RestoreTwinrovaGuard(memory);
        else ApplyTwinrovaGuard(memory, state.r[4]);   // r4: the sister whose action it is
        // The fight's record in the log, every 5 s while it goes on: the sisters' actions, those that saw the guard,
        // and the shield's facing against Link's own.
        static uint32_t actions = 0U, guarded = 0U, turned = 0U;
        static auto since = std::chrono::steady_clock::now();
        // Which action functions ran (this+0x1A4, r4 the sister) and for which sister (this+0x1C).
        static std::vector<std::pair<uint64_t, uint32_t>> ran;
        if (pc == kTwinrovaActionCall) {
            ++actions;
            if (gTwinrovaGuard.Applied) ++guarded, turned += gTwinrovaGuard.TurnedToSister ? 1U : 0U;
            uint32_t action = 0U;
            uint16_t params = 0U;
            (void)memory.Read32(state.r[4] + 0x1A4U, &action);
            (void)memory.Read16(state.r[4] + 0x1CU, &params);
            const uint64_t key = (static_cast<uint64_t>(params) << 32U) | action;
            auto found = std::find_if(ran.begin(), ran.end(), [&](const auto& entry) { return entry.first == key; });
            if (found == ran.end()) ran.push_back({key, 1U});
            else ++found->second;
        }
        if (const auto now = std::chrono::steady_clock::now(); now - since > std::chrono::seconds(5) && !ran.empty()) {
            std::string line = "TRIAEVUM_VR Twinrova actions run:";
            for (const auto& [key, count] : ran) {
                char text[48];
                std::snprintf(text, sizeof text, " %04X:%06X x%u", static_cast<unsigned>(key >> 32U),
                              static_cast<unsigned>(key & 0xFFFFFFFFU), count);
                line += text;
            }
            std::fprintf(stderr, "%s\n", line.c_str());
            ran.clear();
        }
        if (const auto now = std::chrono::steady_clock::now(); now - since > std::chrono::seconds(5)) {
            if (actions != 0U) {
                std::fprintf(stderr, "TRIAEVUM_VR Twinrova: %u actions in 5 s, %u with the Mirror Shield as Link's guard (%u turned to her) "
                                     "(shield raised %d, its facing %.0f degrees, Link's %.0f)\n",
                             actions, guarded, turned, gCombat.ShieldInHand ? 1 : 0,
                             std::atan2(-gShieldMatrix[2], -gShieldMatrix[10]) * 57.2958F,
                             static_cast<float>(static_cast<int16_t>(gTwinrovaGuard.Yaw)) * 180.0F / 32768.0F);
            }
            actions = guarded = turned = 0U, since = now;
        }
        return;
    }
    if (pc == kWalkSpeedCapRead) {
        if (state.r[5] != 0U) BigShieldWalkCap(state.r[5], memory, true);   // r5 the player
        return;
    }
    // No roll behind the child's Hylian Shield: where A's roll is chosen while he moves (kRollChoiceReturn,
    // kRollChoiceReturnB), the Z-target test's answer (r0) is given as "targeting", so that the roll - and the other
    // use the game makes of A there, standing - is passed over. Opening chests, doors, talking, lifting and
    // climbing are A's choices made before this one, and are kept.
    if (pc == kRollChoiceReturn || pc == kRollChoiceReturnB) {
        if (gCombat.BigShield && state.r[4] != 0U) {
            uint32_t input = 0U, pressed = 0U, mask = 0U;
            if (state.r[0] == 0U && memory.Read32(state.r[4] + 0x29C8U, &input) && input != 0U &&
                memory.Read32(input + 0x4U, &pressed) && memory.Read32(0x004FC650U, &mask) && (pressed & mask) != 0U)
                Trace("TRIAEVUM_VR no roll behind the child's Hylian Shield (A pressed, at 0x%06X)\n", pc);
            state.r[0] = 1U;
        }
        return;
    }
    if (pc == kWalkSpeedStepReturn || pc == kWalkSpeedStepReturnB) {
        if (state.r[4] != 0U) BigShieldWalkCap(state.r[4], memory, false);   // r4 the player
        return;
    }
    if (pc == kMirrorShieldTestReturn || pc == kReticleTestReturn) {
        float stick[4];
        if (!VrFirstPersonStick(stick) || Fast::Vr::GameCinema()) return;
        if (pc == kMirrorShieldTestReturn) {
            state.r[0] = MirrorShieldRaised(state.r[7], memory) ? 1U : 0U;   // r7 the play state
        } else if (gAimOurs) {
            state.r[0] = 0U;   // The VR aim marker is shown instead (ApplyVrAimMarker)
        } else if (Fast::Vr::CurrentSettings().AimReticle) {
            uint32_t play = 0U;   // r4 the player, the play state at sp+0x8C
            if (state.r[4] != 0U && memory.Read32(state.r[13] + 0x8CU, &play) && play != 0U)
                state.r[0] = ReticleShown(state.r[4], play, memory) ? 1U : 0U;
        }
        return;
    }
    if (pc == kActorDraw) {
        if (!VrStoryCutscene()) {
            PlaceHeldActorAtHand(state.r[0], state.r[1], memory);
            // Link's arrow on the bow is placed here too, as its draw begins (r1 the actor), so that it stays anchored to
            // the bow while Link moves: by its own draw function (kEnArrowDraw, below) the game has already taken the
            // actor's place for this frame, and the arrow would be drawn where the bow was a game frame before.
            if (uint32_t parent = 0U; state.r[1] != 0U && state.r[1] == gHeldArrow && memory.Read32(state.r[1] + 0x124U, &parent) &&
                                      parent != 0U)
                (void)PoseArrow(memory, state.r[1], true);
            if (gCombat.ShieldInHand && gShieldMatrixPlayer != 0U && state.r[1] != gShieldMatrixPlayer)
                WriteShieldMatrix(memory, gShieldMatrixPlayer);
        }
        // Navi (En_Elf 0x18, params 0) is kept off the eyes in first person: she hovers by Link's head, which is where
        // the player's eyes are. As her draw begins, a Navi nearer the head than this (level distance) is put out to it
        // along the line from the head to her - straight ahead of the head if she is right on it; her own flight brings
        // her back each update, this each draw. Away at a target she is left alone. vr.cfg has no row for it:
        // TRIAEVUM_VR_NAVI_DISTANCE metres (default 0.9; 0 off).
        if (const uint32_t actor = state.r[1]; actor != 0U) {
            static const float metres = [] {
                const char* value = std::getenv("TRIAEVUM_VR_NAVI_DISTANCE");
                return value != nullptr ? static_cast<float>(std::strtod(value, nullptr)) : 0.9F;
            }();
            uint16_t id = 0xFFFFU, params = 0xFFFFU;
            float stick[4], eye[3], forward[3];
            Fast::Vr::HeadState head;
            const bool known = memory.Read16(actor, &id);
            // Fire, Ice and Light draw from their parent EnArrow's position and shape
            // rotation. The effect can draw before EnArrow, while that pose is still
            // last frame's. Use the same latched hands and bow line for both draws.
            if (known && id >= 0x10AU && id <= 0x10CU && gHeldArrow && !VrStoryCutscene()) {
                uint32_t arrow = 0U, holder = 0U, child = 0U;
                if (memory.Read32(actor + 0x124U, &arrow) && arrow == gHeldArrow &&
                    memory.Read32(arrow + 0x128U, &child) && child == actor &&
                    memory.Read32(arrow + 0x124U, &holder) && holder != 0U)
                    (void)PoseArrow(memory, arrow, true);
            }
            uint32_t ownerUpdate = 0;
            if (known && id == 0xFEU && Fast::Vr::Active() &&
                (actor != Fishing::session.owner || state.r[0] != Fishing::session.play) &&
                memory.Read32(actor + 0x13CU, &ownerUpdate) && ownerUpdate == 0x003B5AE0U) {
                Fishing::session.owner = actor;
                Fishing::session.play = state.r[0];
            }
            if (known && id == 0xFEU && actor == Fishing::session.owner) {
                // The rod's two pieces behind the fist would run through a forearm that is shown: they are drawn with no
                // thickness then. The game's table of its pieces' thicknesses has 1 for both.
                const bool arms = Fishing::Active() && Oot3dVrArms::gShown.load(std::memory_order_relaxed) != Oot3dVrArms::Shown::None;
                for (const uint32_t piece : {0x00531A28U, 0x00531A2CU}) (void)memory.Write32(piece, std::bit_cast<uint32_t>(arms ? 0.0F : 1.0F));
            }
            if (Fishing::Active() && known && id == 0xFEU && actor == Fishing::session.owner &&
                state.r[0] == Fishing::session.play && gHoldingHandValid) {
                // Slide the reel clear of the knuckles. Start from the placed
                // fist every draw so repeat passes cannot accumulate the offset.
                // The game uses this socket for both the rod and its line tip.
                float socket[12];
                std::copy_n(gHoldingHand, 12, socket);
                for (int i = 0; i < 12; i += 4) socket[i + 3] += 120.0F * socket[i];
                (void)WriteMatrix(memory, Fishing::session.player + 0x240CU, socket);
            }
            if (metres > 0.0F && known && id == 0x18U && memory.Read16(actor + 0x1CU, &params) && params == 0U &&
                VrFirstPersonStick(stick) && !Fast::Vr::GameCinema() && Fast::Vr::LatestHead(&head) &&
                VrTrackingPointToWorld(head.Head.Position, eye)) {
                float at[3];
                bool ok = true;
                for (int axis = 0; axis < 3 && ok; ++axis) {
                    uint32_t bits = 0U;
                    ok = memory.Read32(actor + 0x28U + static_cast<uint32_t>(axis) * 4U, &bits);
                    at[axis] = std::bit_cast<float>(bits);
                }
                const float want = metres * std::max(1.0F, Fast::Vr::UnitsPerMetre());
                float dx = at[0] - eye[0], dz = at[2] - eye[2];
                float level = std::hypot(dx, dz);
                if (ok && level < want && std::fabs(at[1] - eye[1]) < want) {
                    if (level < 1.0F) {
                        // On the head itself: out along where the head looks, level.
                        const float ahead[3] = {0.0F, 0.0F, -1.0F};
                        float looking[3];
                        Fast::Vr::Rotate(head.Head.Orientation, ahead, looking);
                        if (VrTrackingDirectionToWorld(looking, forward) && std::hypot(forward[0], forward[2]) > 1.0e-3F)
                            dx = forward[0], dz = forward[2], level = std::hypot(dx, dz);
                    }
                    if (level > 1.0e-3F) {
                        (void)memory.Write32(actor + 0x28U, std::bit_cast<uint32_t>(eye[0] + dx / level * want));
                        (void)memory.Write32(actor + 0x30U, std::bit_cast<uint32_t>(eye[2] + dz / level * want));
                    }
                }
            }
        }
        return;
    }
    if (pc == kAttackCheckCall || pc == kAttackCheckReturn) {
        // The sword's remembered targets are given back what they answer to, whatever the view (UpdateSwordContacts).
        RestoreSwordMasks(memory);
        if (pc == kAttackCheckReturn) ++gAttackCheckReturns;
        else gStrike.ClearHit();   // A blocked contact may never reach the damage pass.
        // TRIAEVUM_VR_COMBAT_TRACE: that both blocks run, once they have 300 times. The one-hit rule depends on them.
        if (static bool told = false; !told && gAttackCheckReturns >= 300U) {
            told = true;
            Trace("TRIAEVUM_VR sword hooks: the block before the attacks' test seen %u times, the block after it %u times\n",
                  gAttackCheckCalls, gAttackCheckReturns);
        }
        float stick[4];
        if (!VrFirstPersonStick(stick) || Fast::Vr::GameCinema()) {
            if (pc == kAttackCheckCall) ++gAttackCheckCalls;
            gSwordContacts.clear();
            return;
        }
        if (pc == kAttackCheckCall) {
            QueueShield(memory, state.r[5]);   // r5 the play state
            if (VrKnightsActive()) CheckKnightShield(memory, state.r[5]);
            UpdateSwordContacts(memory, state.r[5]);
            if (uint32_t player = 0U; memory.Read32(state.r[5] + kPlayPlayer, &player) && player != 0U)
                PlaceSwordQuads(memory, state.r[5], player);   // The hit shapes on the real blade
        } else {
            CheckHammerTotem(memory, state.r[5]);
            TraceAttackCheck(memory, state.r[5]);
            TraceSwordSphereHits(memory, state.r[5]);
        }
        return;
    }
    if (pc == kSwordProbeAttackLoop || pc == kSwordProbeQuadVsSpheres || pc == kSwordProbeQuadVsCylinder ||
        pc == kSwordProbeQuadVsTris || pc == kSwordProbeQuadVsQuad) {
        // TRIAEVUM_VR_SWORD_HOOK_PROBE=1: the collision pass's per-attack block and the four quad pair tests' entries
        // are counted, with a line every 5 s.
        static unsigned loops = 0U, pairs[4] = {}, swordPairs = 0U;
        static double told = -1.0;
        if (pc == kSwordProbeAttackLoop) ++loops;
        else {
            ++pairs[pc == kSwordProbeQuadVsSpheres ? 0 : pc == kSwordProbeQuadVsCylinder ? 1 : pc == kSwordProbeQuadVsTris ? 2 : 3];
            uint32_t play = 0U, player = 0U;
            if (memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read32(play + kPlayPlayer, &player) && player != 0U &&
                state.r[2] >= player + 0x1368U && state.r[2] <= player + 0x14E8U)
                ++swordPairs;   // r2 the attacking shape: one of the sword's quads
        }
        if (Now() - told > 5.0) {
            told = Now();
            std::fprintf(stderr, "TRIAEVUM_VR sword hook probe: per-attack block 0x460588 %u times; pair tests' entries: quad v "
                                 "spheres %u, v cylinder %u, v triangles %u, v quad %u (%u with a sword quad in r2)\n",
                         loops, pairs[0], pairs[1], pairs[2], pairs[3], swordPairs);
        }
        return;
    }
    if (pc == kIdleCriticalReturn) {
        // First person: no idle fidget (it moves his head and hands). The answer is "not critical", and the loop count
        // is kept at the plain loop (player+0x1748: the fidget follows every other loop).
        float stick[4];
        if (!VrFirstPersonStick(stick) || Fast::Vr::GameCinema() || state.r[4] == 0U) return;
        state.r[0] = 0U;
        (void)memory.Write8(state.r[4] + 0x1748U, 0U);
        static bool reported = false;
        if (!reported) {
            reported = true;
            Trace("TRIAEVUM_VR Link's idle fidgets off (first person)%s\n", "");
        }
        return;
    }
    auto& c = gCombat;
    if (!(pc == kPlayerPostLimbDraw && state.r[1] == 20U)) EndBowReticle(memory);
    float matrix[4];
    if (!VrFirstPersonStick(matrix) || Fast::Vr::GameCinema()) {
        if (c.SwordForced) c.SwordForced = false;
        Fast::Vr::SetPlayerHands(0U, false);
        Fast::Vr::SetPlayerHoverGlow(0U);
        return;
    }
    const int dominant = Fast::Vr::DominantHand();
    if (pc == kCameraCheckValidMode) {
        if (state.r[14] == kItemAimCameraCheckReturn) {
            state.r[1] = 31U;   // A mode no setting has: not valid
            static bool reported = false;
            if (!reported) {
                reported = true;
                std::fprintf(stderr, "TRIAEVUM_VR the game's first-person item aim declined (first person)\n");
            }
        }
        return;
    }
    if (pc == kActorSetProjectileSpeed) {
        // An arrow (or a seed) shot by a physical draw: its speed follows the draw's strength.
        const uint32_t lr = state.r[14];
        if ((lr == 0x0010CEBCU || lr == 0x0010CE64U) && gBow.Power >= 0.0F && Now() - gBow.PowerTime < 1.0) {
            const float power = std::clamp(gBow.Power, 0.25F, 1.0F);
            const float speed = std::bit_cast<float>(state.vfp[0]);
            state.vfp[0] = std::bit_cast<uint32_t>(speed * (0.35F + 0.65F * power));
            Trace("TRIAEVUM_VR shot at %.0f units a frame (draw %.2f, native %.0f)%s\n",
                  speed * (0.35F + 0.65F * power), power, speed, "");
            gBow.Power = -1.0F;
        }
        return;
    }
    if (pc == kEnBoomInit) return;   // The boomerang is spawned with the hand's line already (ApplyVrThrow)
    if (pc == kEnBomUpdate || pc == kEnBomChuUpdate) {
        // A bomb or a Bombchu: in hand (Link its parent) it is noted (what the hand lets go of: ApplyVrThrow). A bomb
        // thrown by hand falls as a real one in its first flight (FlightStep); a Bombchu let go at the floor runs from
        // below the hand, the way it was turned.
        const uint32_t actor = state.r[0];
        if (pc == kEnBomUpdate) FlightStep(memory, actor);
        uint32_t parent = 0U, play = 0U, player = 0U;
        if (!memory.Read32(actor + 0x124U, &parent) || !memory.Read32(0x005043E0U, &play) || play == 0U ||
            !memory.Read32(play + kPlayPlayer, &player))
            return;
        if (parent == player && player != 0U) {
            gThrow.Carried = actor;
            return;
        }
        if (pc == kEnBomChuUpdate && actor == gChu.Chu && parent == 0U && Now() - gChu.When < 1.0) {
            if (gChu.Stage == 1) {
                // Its release (the game starts it at Link's feet along his heading): his heading is set to the hand's.
                (void)memory.Write16(player + 0x36U, static_cast<uint16_t>(gChu.Yaw));
                (void)memory.Write16(player + 0xBEU, static_cast<uint16_t>(gChu.Yaw));
                gChu.Stage = 2;
            } else if (gChu.Stage == 2) {
                // Running: from the floor below the hand.
                for (int axis = 0; axis < 3; ++axis)
                    (void)memory.Write32(actor + 0x28U + static_cast<uint32_t>(axis) * 4U, std::bit_cast<uint32_t>(gChu.Start[axis]));
                gChu.Stage = 0;
                gChu.Chu = 0U;
                gThrow.Carried = 0U;
                Trace("TRIAEVUM_VR Bombchu put down by hand at %.0f %.0f %.0f\n", gChu.Start[0], gChu.Start[1], gChu.Start[2]);
                gChuTraced = actor, gChuTraceLeft = 40;
            }
            return;
        }
        // Tests, TRIAEVUM_VR_THROW_TRACE: where the Bombchu put down runs, every tenth update.
        if (static const bool trace = std::getenv("TRIAEVUM_VR_THROW_TRACE") != nullptr;
            trace && pc == kEnBomChuUpdate && actor == gChuTraced && gChuTraceLeft > 0 && --gChuTraceLeft % 10 == 0) {
            uint32_t x = 0U, y = 0U, z = 0U;
            (void)memory.Read32(actor + 0x28U, &x), (void)memory.Read32(actor + 0x2CU, &y), (void)memory.Read32(actor + 0x30U, &z);
            std::fprintf(stderr, "TRIAEVUM_VR Bombchu running at %.0f %.0f %.0f\n", std::bit_cast<float>(x), std::bit_cast<float>(y),
                         std::bit_cast<float>(z));
        }
        if (actor == gThrow.Carried && parent == 0U) gThrow.Carried = 0U;   // Let go: no longer in hand
        return;
    }
    if (pc == kEnArrowDraw || pc == kEnArrowShoot) {
        // Link's arrow: held (its draw, its parent set) or leaving the bow (its shoot, parent gone).
        const uint32_t arrow = state.r[0];
        uint32_t parent = 0U;
        if (arrow == 0U || arrow != gHeldArrow || !memory.Read32(arrow + 0x124U, &parent)) return;
        if ((pc == kEnArrowDraw) == (parent != 0U) && PoseArrow(memory, arrow, pc == kEnArrowDraw) &&
            pc == kEnArrowShoot) {
            uint32_t heldDown = 0U, useHeld = 0U;
            (void)memory.Read32(0x0053A0CCU, &heldDown);
            (void)memory.Read32(0x0053A0C8U, &useHeld);
            Trace("TRIAEVUM_VR arrow fired along the bow at %.2f s (the button held %u, the game's held-down %u, use %u)\n",
                  Now() - gBow.Start, gBow.Hold ? 1U : 0U, heldDown, useHeld);
            gHeldArrow = 0U;
        }
        return;
    }
    if (pc == Oot3dNativeGame::kOot3dPlayerUpdateEntry) {
        // The last collision check's hits: the sword's (once a swing) and the shield's blocks.
        const uint32_t player = state.r[0];
        uint32_t idWord = 0U;
        if (!memory.Read32(player, &idWord) || (idWord & 0xFFFFU) != 0U || ((idWord >> 16U) & 0xFFU) != 2U) return;
        // The arrow (or seed) Link holds: heldActor while it is an EnArrow (id 0x16).
        uint32_t heldActor = 0U, heldId = 0U;
        uint16_t heldParams = 0U;
        if (memory.Read32(player + 0x1224U, &heldActor) && heldActor != 0U && memory.Read32(heldActor, &heldId) &&
            (heldId & 0xFFFFU) == 0x16U && memory.Read16(heldActor + 0x1CU, &heldParams) && heldParams != 10U)
            gHeldArrow = heldActor;
        // The boomerang only waits in the hand: the game raises it by itself as it comes out, as if its button were
        // held, and with no button held throws it at once unless Link stands idle. It is put back to waiting before
        // that, wherever he is going, as the game does for an idle Link (0x299D3C). The hand's throw is ApplyVrThrow's.
        uint32_t upperAction = 0U;
        if (memory.Read32(player + kPlayerUpperAction, &upperAction) &&
            (upperAction == kBoomerangRaised || upperAction == kBoomerangAimed)) {
            (void)memory.Write32(player + kPlayerUpperAction, kBoomerangWaiting);
            (void)memory.Write32(player + 0x2214U, 0U);   // Its blend, and the two counters the game clears with it
            (void)memory.Write16(player + 0x2218U, 0U);
            (void)memory.Write8(player + 0x221AU, 0U);
            Trace("TRIAEVUM_VR boomerang: the game's own throw called off, it waits in the hand%s\n", "");
        }
        bool swordHit = false;
        for (uint32_t quad : kPlayerSwordQuads) {
            uint8_t flags = 0U;
            swordHit = swordHit || (memory.Read8(player + quad + 0x10U, &flags) && (flags & 0x02U) != 0U);
        }
        // A blow that bounced off something hard (a Stalfos's or Lizalfos's shield, armour, the game's AT_BOUNCED): the
        // swing ends there - no hits through it - with a hard knock, the blade held where it struck for a moment.
        bool swordBounced = false;
        for (uint32_t quad : kPlayerSwordQuads) {
            uint8_t flags = 0U;
            swordBounced = swordBounced || (memory.Read8(player + quad + 0x10U, &flags) && (flags & 0x04U) != 0U);
        }
        // The masks of the last test are taken off, should its closing block not have run: nothing of Link's update
        // sees them.
        RestoreSwordMasks(memory);
        // One hit per target per contact (NoteSwordHits): the targets this check's hits name, those not yet remembered.
        int freshHits = 0, hardHits = 0;
        if (c.SwordForced && swordHit) NoteSwordHits(memory, player, swordBounced, &freshHits, &hardHits);
        // A hard hit always ends the swing for everything: no hits through a shield or a guard, a hard knock, the blade
        // held where it struck for a moment.
        if (c.SwordForced && swordBounced) {
            const bool first = c.HitSerial != c.State.Serial || hardHits > 0;
            c.HitSerial = c.State.Serial;
            c.Window.Cancel();
            gSweepNotBefore = c.LastTime;
            if (first) {
                gSwordStopUntil = Now() + 0.06;   // Brief: the blade is back in the hand at once
                SwordContactFelt(true, gHeldAction);
                // The rebound off it: its facing is taken as the direction from the hard target's middle (its focus
                // point) to the blade's nearest point. Its sparks and sound are the game's own, made in the collision
                // pass that set the bounce flag.
                float normal[3] = {};
                bool known = false;
                for (const auto& contact : gSwordContacts) {
                    float focus[3];
                    if (!contact.Hard || contact.Serial != c.State.Serial || c.Blade.empty() ||
                        !ReadFloats(memory, contact.Actor + 0x3CU, focus, 3))
                        continue;
                    const auto& blade = c.Blade.back();
                    const float d[3] = {blade.Tip[0] - blade.Base[0], blade.Tip[1] - blade.Base[1], blade.Tip[2] - blade.Base[2]};
                    const float toBase[3] = {blade.Base[0] - focus[0], blade.Base[1] - focus[1], blade.Base[2] - focus[2]};
                    const float t = Dot3(d, d) > 1.0e-6F ? std::clamp(-Dot3(toBase, d) / Dot3(d, d), 0.0F, 1.0F) : 1.0F;
                    for (int axis = 0; axis < 3; ++axis) normal[axis] = toBase[axis] + d[axis] * t;
                    known = Dot3(normal, normal) > 1.0F;
                    // The bounce is read a frame after the blow, the blade already further on: that direction and the
                    // blade's own travel turned back are mixed in equal parts, so a blow into the target comes back off
                    // it.
                    float v[3], along[3];
                    if (known && BladeTravel(v, along) && Dot3(v, v) > 1.0F) {
                        const float length = std::sqrt(Dot3(normal, normal)), speed = std::sqrt(Dot3(v, v));
                        for (int axis = 0; axis < 3; ++axis) normal[axis] = normal[axis] / length - v[axis] / speed;
                        known = Dot3(normal, normal) > 0.01F;
                    }
                    break;
                }
                StartSwordRebound(known ? normal : nullptr, true);
            }
            Trace2("sword bounced on swing: the swing ends", c.State.Serial, static_cast<uint32_t>(hardHits));
        } else if (c.SwordForced && swordHit && freshHits > 0) {
            // Felt once for each target's contact: a second target cut by the same swing is felt too. The blade passes
            // through flesh: a tick and a pulse by the swing's strength, no rebound.
            c.HitSerial = c.State.Serial;
            SwordContactFelt(false, gHeldAction);
            Trace2("sword hit on swing (force)", c.State.Serial, static_cast<uint32_t>(c.Force));
        }
        // TRIAEVUM_VR_COMBAT_TRACE: every check in which the sword's quads hit at all, with their victims. The count of
        // these per swing is the multi-hit measure.
        if (c.SwordForced && swordHit) {
            uint32_t victims[4] = {};
            uint8_t quadFlags[4] = {};
            for (int index = 0; index < 4; ++index) {
                (void)memory.Read8(player + kPlayerSwordQuads[index] + 0x10U, &quadFlags[index]);
                if ((quadFlags[index] & 0x02U) != 0U) (void)memory.Read32(player + kPlayerSwordQuads[index] + 0x04U, &victims[index]);
            }
            Trace("TRIAEVUM_VR sword hit frame: swing %u, quads' flags %02X %02X %02X %02X, victims 0x%08X 0x%08X 0x%08X 0x%08X, "
                  "%d new\n",
                  c.State.Serial, quadFlags[0], quadFlags[1], quadFlags[2], quadFlags[3], victims[0], victims[1], victims[2],
                  victims[3], freshHits);
        }
        // No first-person look or item aim in first person (Majora's Mask VR has neither; they lock Link in place):
        // should the game enter one anyway (0x1749: 1 look, 2 item aim), it is ended.
        uint8_t firstPersonMode = 0U;
        static const bool keepItemAim = std::getenv("TRIAEVUM_VR_KEEP_ITEM_AIM") != nullptr;   // Tests
        if (memory.Read8(player + 0x1749U, &firstPersonMode) &&
            (firstPersonMode == 1U || (firstPersonMode == 2U && !keepItemAim))) {
            (void)memory.Write8(player + 0x1749U, 0U);
            static unsigned reported = 0U;
            if (reported++ < 5U)
                std::fprintf(stderr, "TRIAEVUM_VR the game's first-person %s ended (first person)\n",
                             firstPersonMode == 1U ? "look" : "item aim");
        }
        static const bool bowTrace = std::getenv("TRIAEVUM_VR_BOW_TRACE") != nullptr;
        if (bowTrace && gBow.Owns) {
            uint32_t use = 0U, down = 0U, flags1 = 0U, upper = 0U, action = 0U;
            uint8_t gate = 0U, aimMode = 0U;
            (void)memory.Read32(0x0053A0C8U, &use);
            (void)memory.Read32(0x0053A0CCU, &down);
            (void)memory.Read32(player + 0x1710U, &flags1);
            (void)memory.Read8(player + 0x12A4U, &gate);
            (void)memory.Read8(player + 0x1749U, &aimMode);
            static std::string last;
            char text[160];
            std::snprintf(text, sizeof(text), "use %u down %u sf1 0x%08X gate %u aim %u hold %u", use, down, flags1, gate,
                          aimMode, gBow.Hold ? 1U : 0U);
            if (last != text) {
                last = text;
                std::fprintf(stderr, "TRIAEVUM_VR bow frame %.2f s: %s\n", Now() - gBow.Start, text);
            }
            (void)upper;
            (void)action;
        }
        if (gCarry.Thrown != 0U) {
            uint32_t parent = 1U;
            if (Now() - gCarry.ThrowTime > 1.0 || !memory.Read32(gCarry.Thrown + 0x124U, &parent)) {
                gCarry.Thrown = 0U;
            } else if (parent == 0U) {
                // As a bomb's: at most 10 m/s; a still hand drops it.
                float v[3] = {gCarry.Velocity[0], gCarry.Velocity[1], gCarry.Velocity[2]};
                const float speed = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                if (speed > 400.0F)
                    for (float& axis : v) axis *= 400.0F / speed;
                constexpr float kToBinary = 32768.0F / 3.14159265358979F;
                constexpr float kFramesPerSecond = 30.0F;
                const float across = std::hypot(v[0], v[2]);
                if (across > 1.0F)
                    (void)memory.Write16(gCarry.Thrown + 0x36U,
                                         static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::atan2(v[0], v[2]) * kToBinary))));
                (void)memory.Write32(gCarry.Thrown + 0x6CU, std::bit_cast<uint32_t>(across / kFramesPerSecond));
                (void)memory.Write32(gCarry.Thrown + 0x64U, std::bit_cast<uint32_t>(v[1] / kFramesPerSecond));
                StartHandFlight(memory, gCarry.Thrown, v);   // From Link's heave on, it flies as a bomb does
                Trace("TRIAEVUM_VR thrown by hand: %.0f units/s across, %.0f up\n", across, v[1]);
                gCarry.Thrown = 0U;
            }
        }
        uint8_t shield = 0U;
        bool blocked = memory.Read8(player + kPlayerShieldAcFlags, &shield) && (shield & 0x80U) != 0U;
        if (blocked && !ShieldIntercepted(memory, player)) {
            // Majora's Mask VR's MMVR_ShieldIntercepted: touched, but not come through the shield, so the body's hit
            // stands.
            (void)memory.Write8(player + kPlayerShieldAcFlags, static_cast<uint8_t>(shield & ~0x82U));
            blocked = false;
        }
        if (blocked && !c.LastShieldBlock) Fast::Vr::HapticPulse(1 - dominant, 0.45F);
        TrialShieldBlock(memory, player, blocked && !c.LastShieldBlock && (shield & 0x82U) == 0x82U, 1 - dominant);
        c.LastShieldBlock = blocked;
        return;
    }
    // Link's post-limb draw.
    const uint32_t play = state.r[0], bone = state.r[1], world = state.r[2], player = state.r[3];
    uint32_t playPlayer = 0U, scaleBits = 0U;
    if (!memory.Read32(play + kPlayPlayer, &playPlayer) || playPlayer != player ||
        !memory.Read32(player + kActorScaleY, &scaleBits) || !(std::bit_cast<float>(scaleBits) >= 0.0F))
        return;   // Another actor's, or the reflection's pass
    if (bone != 16U && bone != 20U && bone != 24U) return;
    if (bone == 24U) SettleVrSpellCrystal(memory, player);
    // The script chooses the visible meshes. In Link's POV only their poses follow the grips.
    // Stay out of the gameplay overrides below, including sword collision and aiming.
    if (VrStoryCutscene()) {
        const bool track = Fast::Vr::CurrentSettings().FirstPersonCutscenes && !VrCutsceneCamera();
        if (bone == 16U) {
            gHandFrame = {};
            gSwordShiftLate = false;
        }
        if (track && (bone == 16U || bone == 20U)) {
            const int side = bone == 16U ? 0 : 1;
            const int controller = side == 0 ? dominant : 1 - dominant;
            PlaceHand(memory, world, HandCalibration(side, controller), controller, nullptr, side);
        }
        if (bone == 20U) return;
        uint32_t handle = 0U, renderer = 0U, vis = 0U, count = 0U, age = 0U;
        if (!memory.Read32(player + kPlayerModelHandle, &handle) || handle == 0U ||
            !memory.Read32(handle + 0x14U, &renderer) || renderer == 0U || !memory.Read32(renderer + 0x6CU, &vis) ||
            vis == 0U || !memory.Read32(renderer + 0x68U, &count) || !memory.Read32(kSaveLinkAge, &age)) return;
        uint64_t shown = 0;
        for (uint32_t id = 0; id < std::min<uint32_t>(count, 64U); ++id) {
            if (!KeepVisible(age != 0U, id) || id == (age ? 24U : 45U)) {
                (void)memory.Write8(vis + id, 0U);
            } else {
                uint8_t on = 0U;
                if (memory.Read8(vis + id, &on) && on != 0U) shown |= uint64_t{1} << id;
            }
        }
        const bool placed = gHandFrame.Placed[0] || gHandFrame.Placed[1];
        Fast::Vr::SetPlayerHands(renderer, track && placed && dominant != 0);
        if (bone == 24U) {
            gHandFrame.CameraValid = track && placed && shown != 0U &&
                                     VrSubmittedView(gHandFrame.Eye, gHandFrame.At, gHandFrame.Up);
            PublishHandFrame();
        }
        static uint64_t previous = 0U;
        if (bone == 24U && shown != previous) {
            previous = shown;
            std::fprintf(stderr, "TRIAEVUM_VR cutscene hands: controllers %d/%d, mesh mask %016llX\n",
                         gHandFrame.Placed[0], gHandFrame.Placed[1], static_cast<unsigned long long>(shown));
        }
        return;
    }
    if (bone == 16U) gSwordHandMatrixAt = world;   // The game's own sword quads are cut back by it (TrimGameSwordQuads)
    // The right-hand bone's matrix as drawn (the bow's and the hookshot's hand): the aim marker's ray.
    if (bone == 24U && ReadMatrix(memory, world - 4U * 0x30U, gAimHand)) {
        gAimHandAt = Now();
        if (!FrameHand(dominant, &gAimHandGrip)) gAimHandGrip.Valid = false;
    }
    uint8_t held = 0U;
    (void)memory.Read8(player + kPlayerHeldItemAction, &held);
    // As in Majora's Mask VR: the hookshot (Link's right-hand mesh) is in the dominant hand and the other hand is the
    // off one; otherwise his left hand (the sword's) is the dominant one.
    const bool hookshot = held == 16U || held == 17U;
    const int leftController = hookshot ? 1 - dominant : dominant;
    const int rightController = hookshot ? dominant : 1 - dominant;
    if (bone == 16U || bone == 24U) {
        if (bone == 16U) gHandFrame = {}, gSwordShiftLate = false;   // This frame's hands: none placed yet
        if (bone == 16U) {
            // The physical sword (VrSolveSword): the bodies and the shield it meets are read here for the next solve;
            // the drawn sword is at the controller's turn, its place the solved one, knocked back by a blow.
            const float* hold = nullptr;
            const float* pose = nullptr;
            float target[12], placed[12];
            const bool melee = held >= 3U && held <= 7U;
            static const bool probe = std::getenv("TRIAEVUM_VR_BODY_PROBE") != nullptr;   // Tests: the bodies are read anyway
            if ((melee && held <= 5U) || probe) {
                CacheBodies(memory, play, player);
                // Bodies let the blade in for as long as a swing's window is open; ending that at the first hit would
                // turn the body solid round the blade still in it.
                gBodiesPassable = c.Window.Active(c.LastTime);
                gShieldQuadValid = c.ShieldInHand;
                for (int corner = 0; corner < 4 && gShieldQuadValid; ++corner)
                    for (int axis = 0; axis < 3 && gShieldQuadValid; ++axis) {
                        uint32_t word = 0U;
                        gShieldQuadValid = memory.Read32(player + 0x1568U + 0x40U + static_cast<uint32_t>(corner * 12 + axis * 4), &word);
                        gShieldQuad[corner][axis] = std::bit_cast<float>(word);
                    }
            } else {
                gBodies.clear();
                gShieldQuadValid = false;
            }
            if (melee && HandTarget(HandCalibration(0, leftController), leftController, target)) {
                // Its solved shift and its turn about the grip (the pivot at a wall, a rebound's kick): none of them in
                // free air, where the hand is the controller's own and re-posed late.
                float offset[3] = {gSwordOffset[0], gSwordOffset[1], gSwordOffset[2]}, knock[3], kick[4];
                float turn[4] = {gSwordTurn[0], gSwordTurn[1], gSwordTurn[2], gSwordTurn[3]};
                bool turned = gSwordTurned;
                bool shieldOnly = gSwordOffsetShieldOnly && !turned;
                if (SwordReboundNow(knock, kick)) {
                    shieldOnly = false;
                    for (int i = 0; i < 3; ++i) offset[i] += knock[i];
                    if (kick[3] < 0.9999999F) {
                        float both[4];
                        QuatMultiply(kick, turn, both);
                        for (int i = 0; i < 4; ++i) turn[i] = both[i];
                        turned = true;
                    }
                }
                // The sword as it is about to be drawn, against the shield as it will be drawn this frame (its hand's
                // place from the same samples): the solve's shift was worked out from the hands of a moment before. Any
                // of it that would be in the shield now is moved out the way the solve would (VrDrawnSwordOutOfShield).
                {
                    float drawn[12], shieldAt[12], extra[3];
                    for (int i = 0; i < 12; ++i) drawn[i] = target[i];
                    if (turned) {
                        for (int column = 0; column < 3; ++column) {
                            const float axis[3] = {target[0 * 4 + column], target[1 * 4 + column], target[2 * 4 + column]};
                            float rotated[3];
                            Fast::Vr::Rotate(turn, axis, rotated);
                            drawn[0 * 4 + column] = rotated[0], drawn[1 * 4 + column] = rotated[1], drawn[2 * 4 + column] = rotated[2];
                        }
                    }
                    drawn[3] += offset[0], drawn[7] += offset[1], drawn[11] += offset[2];
                    if (c.ShieldInHand && !hookshot && HandTarget(HandCalibration(1, rightController), rightController, shieldAt) &&
                        VrDrawnSwordOutOfShield(drawn, shieldAt, extra))
                        for (int i = 0; i < 3; ++i) offset[i] += extra[i];
                }
                if (offset[0] != 0.0F || offset[1] != 0.0F || offset[2] != 0.0F || turned) {
                    for (int i = 0; i < 12; ++i) placed[i] = target[i];
                    if (turned) {
                        // The hand bone's three axes are turned in the world, about its own origin: the fist stays.
                        for (int column = 0; column < 3; ++column) {
                            const float axis[3] = {target[0 * 4 + column], target[1 * 4 + column], target[2 * 4 + column]};
                            float rotated[3];
                            Fast::Vr::Rotate(turn, axis, rotated);
                            placed[0 * 4 + column] = rotated[0], placed[1 * 4 + column] = rotated[1], placed[2 * 4 + column] = rotated[2];
                        }
                    }
                    placed[3] += offset[0], placed[7] += offset[1], placed[11] += offset[2];
                    pose = placed;
                }
                gSwordShiftLate = shieldOnly;
                for (int i = 0; i < 3; ++i) gSwordShiftNow[i] = shieldOnly ? offset[i] : 0.0F;
            }
            // The drawing hand is on the arrow while the bow is drawn (as Majora's Mask VR's string hand, on the bow's
            // line at the draw): its grip at the arrow's nock, its turn the controller's.
            float onArrow[3];
            if (held >= 8U && held <= 11U && !UsesSlingBand(held, gBow.Slot) &&
                (gBow.Draw.drawing || OwnArrowHeld(memory, player)) && hold == nullptr) {
                float anchor[3], aim[3], hand[3], at[12];
                Fast::Vr::HandSample drawHand;
                if (BowAim(anchor, aim) && FrameHand(leftController, &drawHand) && drawHand.Valid &&
                    VrTrackingPointToWorld(drawHand.Grip.Position, hand) &&
                    HandTarget(HandCalibration(0, leftController), leftController, at)) {
                    const float pull = std::clamp((anchor[0] - hand[0]) * aim[0] + (anchor[1] - hand[1]) * aim[1] +
                                                      (anchor[2] - hand[2]) * aim[2], 0.0F, 21.97F);
                    // The mesh's place less the grip's: the same offset is kept, with the grip moved onto the nock.
                    for (int r = 0; r < 3; ++r) onArrow[r] = anchor[r] - aim[r] * pull + (at[r * 4 + 3] - hand[r]);
                    hold = onArrow;
                    gHandFrame.Together = true;
                }
            }
            gGameHoldingValid = ReadMatrix(memory, world, gGameHolding);   // The game's own pose of it, before it is placed at the controller
            // The rod uses this exact native hand matrix (+240C) to draw and export the line tip.
            // Sample the gripping hand with it instead of advancing the fist alone at presentation.
            PlaceHand(memory, world, HandCalibration(0, leftController), leftController, hold,
                      Fishing::Active() ? -1 : 0, pose, 0,
                      pose != nullptr && hold == nullptr && gSwordShiftLate && ShieldLateOn());
            // The hand as placed: the hammer's and the Biggoron Sword's second hand is put on the handle from it.
            gHoldingHandValid = (melee || Fishing::Active()) && ReadMatrix(memory, world, gHoldingHand);
        }
        // TRIAEVUM_VR_BONE_TRACE: where each of his bones is against his feet, once a second.
        if (static const bool boneTrace = std::getenv("TRIAEVUM_VR_BONE_TRACE") != nullptr; boneTrace && bone == 24U) {
            static double last = -1.0;
            uint32_t modelHandle = 0U, skeleton = 0U;
            float feet[3] = {};
            if (Now() - last > 1.0 && memory.Read32(player + kPlayerModelHandle, &modelHandle) && modelHandle != 0U &&
                memory.Read32(modelHandle + 4U, &skeleton) && skeleton != 0U) {
                last = Now();
                for (int axis = 0; axis < 3; ++axis) {
                    uint32_t bits = 0U;
                    (void)memory.Read32(player + 0x28U + static_cast<uint32_t>(axis) * 4U, &bits);
                    feet[axis] = std::bit_cast<float>(bits);
                }
                std::string line;
                for (uint32_t id = 0; id < 25U; ++id) {
                    float m[12];
                    if (!ReadMatrix(memory, world - (24U - id) * 0x30U, m)) continue;
                    char text[64];
                    std::snprintf(text, sizeof(text), " %u(%.0f %.0f %.0f)", id, m[3] - feet[0], m[7] - feet[1], m[11] - feet[2]);
                    line += text;
                }
                std::fprintf(stderr, "TRIAEVUM_VR bones:%s\n", line.c_str());
            }
        }
        // His model keeps only his hands and what they hold: after his sword hand and again after his last bone (the
        // game's first-person aim shows its meshes limb by limb, before each).
        uint32_t handle = 0U, renderer = 0U, vis = 0U, count = 0U, age = 0U;
        if (memory.Read32(player + kPlayerModelHandle, &handle) && handle != 0U &&
            memory.Read32(handle + 0x14U, &renderer) && renderer != 0U && memory.Read32(renderer + 0x6CU, &vis) &&
            vis != 0U && memory.Read32(renderer + 0x68U, &count) && memory.Read32(kSaveLinkAge, &age)) {
            // The broken Giant's Knife as the game shows it (its own mesh, 38, in place of 37): its blade is its stub.
            if (bone == 16U) {
                uint8_t whole = 0U, broken = 0U;
                gBrokenKnifeShown = age == 0U && count > 38U && memory.Read8(vis + 37U, &whole) && memory.Read8(vis + 38U, &broken) &&
                                    broken != 0U && whole == 0U;
            }
            // TRIAEVUM_VR_COMBAT_TRACE: the meshes the game itself shows, before any are hidden.
            static const bool gameTrace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
            if (gameTrace && bone == 16U) {
                static std::string lastGame;
                uint8_t on = 0U;
                std::string now = "shield " + std::to_string(memory.Read8(player + 0x1A6U, &on) ? on : 255U) + " of " +
                                  std::to_string(count) + ":";
                for (uint32_t id = 0; id < std::min<uint32_t>(count, 64U); ++id)
                    if (memory.Read8(vis + id, &on) && on != 0U) now += " " + std::to_string(id);
                if (now != lastGame) {
                    lastGame = now;
                    std::fprintf(stderr, "TRIAEVUM_VR the game's meshes: %s\n", now.c_str());
                }
            }
            // The child's Hylian Shield on his back, mesh 9, as the game shows it this frame.
            uint8_t backShield = 0U;
            if (age != 0U && count > 9U) (void)memory.Read8(vis + 9U, &backShield);
            // The child's first-person slingshot arm: his slingshot and its string are shown instead.
            uint8_t slingshotArm = 0U;
            if (age != 0U && count > 22U && memory.Read8(vis + 20U, &slingshotArm) && slingshotArm != 0U) {
                (void)memory.Write8(vis + 19U, 1U);
                (void)memory.Write8(vis + 22U, 1U);
            }
            // Tests: TRIAEVUM_VR_TEST_SHOW_ALL=1 hides none of them.
            static const bool showAll = std::getenv("TRIAEVUM_VR_TEST_SHOW_ALL") != nullptr;
            // The meshes of his head and neck as the game shows them this frame: his neck closes the whole body's collar
            const std::array<uint32_t, 2> headMeshes = age != 0U ? std::array<uint32_t, 2>{26U, 26U} : std::array<uint32_t, 2>{46U, 47U};
            static std::array<uint8_t, 2> headShown{};
            if (bone == 16U)
                for (std::size_t i = 0; i < headMeshes.size(); ++i)
                    if (headMeshes[i] >= count || !memory.Read8(vis + headMeshes[i], &headShown[i])) headShown[i] = 0U;
            for (uint32_t id = 0; id < std::min<uint32_t>(count, 64U) && !showAll; ++id)
                if (!KeepVisible(age != 0U, id)) (void)memory.Write8(vis + id, 0U);
            // The hands' open wrists are closed, so that the inside of the hands cannot be seen: each hand's skin ends
            // in a ring on its forearm's bone, and that bone shrunk to a point makes the ring a closed cap.
            // TRIAEVUM_VR_WRIST_CAPS=0 leaves them open.
            static const bool wristCaps = [] {
                const char* value = std::getenv("TRIAEVUM_VR_WRIST_CAPS");
                return value == nullptr || value[0] != '0';
            }();
            if (bone == 24U && wristCaps && !showAll) {
                const uint32_t bones = world - 24U * 0x30U;
                for (const uint32_t handBone : {16U, 20U}) {
                    float hand[12], forearm[12];
                    if (!ReadMatrix(memory, bones + handBone * 0x30U, hand) ||
                        !ReadMatrix(memory, bones + (handBone - 1U) * 0x30U, forearm))
                        continue;
                    float back[3] = {forearm[3] - hand[3], forearm[7] - hand[7], forearm[11] - hand[11]};
                    const float length = std::sqrt(back[0] * back[0] + back[1] * back[1] + back[2] * back[2]);
                    if (!(length > 0.01F)) continue;
                    // The point is at the wrist's joint itself: the ring closes flat across the hand's end (a point
                    // behind the wrist makes a pinched stump). TRIAEVUM_VR_WRIST_CAP_REACH puts it that far behind the
                    // joint, in model units, for tests.
                    static const float behind = [] {
                        const char* value = std::getenv("TRIAEVUM_VR_WRIST_CAP_REACH");
                        return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
                    }();
                    const float reach = std::clamp(behind, -length, length) / length;
                    const float point[12] = {0.0F, 0.0F, 0.0F, hand[3] + back[0] * reach, 0.0F, 0.0F, 0.0F, hand[7] + back[1] * reach,
                                             0.0F, 0.0F, 0.0F, hand[11] + back[2] * reach};
                    (void)WriteMatrix(memory, bones + (handBone - 1U) * 0x30U, point);
                }
            }
            // TRIAEVUM_VR_HAND_TRACE: his bones 13-24 as the game's camera sees them (view x right, y up, z back) with
            // their scale, to set against the palettes of the hands' draws.
            if (static const bool handTrace = std::getenv("TRIAEVUM_VR_HAND_TRACE") != nullptr; handTrace && bone == 24U) {
                static uint32_t frames = 0U;
                float eye[3], at[3], up[3];
                if (++frames % 30U == 1U && VrSubmittedView(eye, at, up)) {
                    float f[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]};
                    const auto normalize = [](float v[3]) {
                        const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                        if (l > 1.0e-6F) v[0] /= l, v[1] /= l, v[2] /= l;
                    };
                    normalize(f);
                    float r[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]};
                    normalize(r);
                    const float u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
                    const uint32_t bones = world - 24U * 0x30U;
                    std::string line = "TRIAEVUM_VR_HAND_BONES";
                    for (uint32_t id = 13U; id <= 24U; ++id) {
                        float m[12];
                        if (!ReadMatrix(memory, bones + id * 0x30U, m)) continue;
                        const float d[3] = {m[3] - eye[0], m[7] - eye[1], m[11] - eye[2]};
                        char text[96];
                        std::snprintf(text, sizeof(text), " %u(%.1f %.1f %.1f s %.3f)", id, d[0] * r[0] + d[1] * r[1] + d[2] * r[2],
                                      d[0] * u[0] + d[1] * u[1] + d[2] * u[2], -(d[0] * f[0] + d[1] * f[1] + d[2] * f[2]),
                                      std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]));
                        line += text;
                    }
                    std::fprintf(stderr, "%s\n", line.c_str());
                }
            }
            // Late hands: this frame's record of them for its draws - not while he carries a thing drawn apart from his
            // model (a bomb, a pot). An arrow or a seed, the hookshot's hook and its chain go with their hand
            // (NoteHandThings).
            if (bone == 24U) {
                if (!NoteHandThings(memory, player, held, world))
                    gHandFrame.Hands[0].Valid = gHandFrame.Hands[1].Valid = false;
                // Nor the child's hand under his Hylian Shield: the shield hangs on his sheath's bone, put at the hand
                // with its own offset, and would stay behind a moved fist.
                if (c.BigShield) gHandFrame.Hands[1].Valid = false;
                gHandFrame.CameraValid = VrSubmittedView(gHandFrame.Eye, gHandFrame.At, gHandFrame.Up);
                if (gHandFrame.CameraValid) FillShieldPair(&gHandFrame);
                // The spell in hand: its crystal, drawn after him, in his hand as it is placed this frame
                if (float hand[12]; gHandFrame.Placed[0] && ReadMatrix(memory, world - 8U * 0x30U, hand))
                    ShowVrSpellCrystal(memory, player, hand, gHandFrame.HandItem);
                PublishHandFrame();
            }
            // His body down to his boots (FeetShown), but not while the game is paused: with his bones collapsed to
            // points, the floor raycasts of the game's foot placement take seconds every frame and the pause screen
            // freezes.
            const auto paused = [&memory] {
                uint32_t state = 0U;
                if (memory.Read32(0x005043D4U + 0x14U, &state) && state != 0U) return true;
                for (const uint32_t page : {0x00504484U, 0x0050672CU, 0x00506CE8U})
                    if (memory.Read32(page, &state) && state != 0U) return true;
                return false;
            };
            if (bone == 24U) gPausedNow = paused();
            if (bone == 24U && FeetShown() && !showAll && !gPausedNow) {
                const uint32_t bones = world - 24U * 0x30U;
                // Room-scale's steps: each leg's shin and boot are moved to where its boot stands (planted while
                // room-scale walks him, then stepping ahead: VrRoomStepOffsets) - not while the game moves him itself
                // (the stick's walk is its own animation; a jump, a fall, a climb, a ledge, the horse, the water).
                constexpr uint32_t kGameMoves = 0x40000U | 0x80000U | 0x200000U | 0x800000U | 0x8000000U |
                                                0x2000U | 0x4000U;
                uint32_t speedBits = 0U;
                const bool settle = (gFlags1 & kGameMoves) != 0U ||
                                    (memory.Read32(player + 0x221CU, &speedBits) &&
                                     std::fabs(std::bit_cast<float>(speedBits)) > 0.5F);
                float steps[2][3] = {};
                const bool stepping = VrRoomStepOffsets(settle, steps);
                const auto settings = Fast::Vr::CurrentSettings();
                const VrBodyShown posed = PoseVrBody(memory, player, gFlags1, bones, steps, settings.ShowBody, settings.ShowArms);
                const bool body = posed.Body, armsAlone = posed.Shoulders && !body;
                Oot3dVrBody::gShown.store(body, std::memory_order_relaxed);
                Oot3dVrArms::gShown.store(!posed.Shoulders ? Oot3dVrArms::Shown::None
                                                           : body ? Oot3dVrArms::Shown::WithBody : Oot3dVrArms::Shown::Alone,
                                          std::memory_order_relaxed);
                for (std::size_t i = 0; body && i < headMeshes.size(); ++i)
                    if (headShown[i] != 0U) (void)memory.Write8(vis + headMeshes[i], 1U);
                // His boots follow the same scale setting as the hands and items: each leg's shin and foot are scaled
                // about the point on the ground under its foot.
                const float size = HandScaleNow();
                uint32_t groundBits = 0U;
                if (!body && size != 1.0F && memory.Read32(player + 0x2CU, &groundBits)) {
                    const float ground = std::bit_cast<float>(groundBits);
                    for (const uint32_t footBone : {5U, 8U}) {
                        float foot[12];
                        if (!ReadMatrix(memory, bones + footBone * 0x30U, foot)) continue;
                        const float pivot[3] = {foot[3], ground, foot[11]};
                        for (const uint32_t id : {footBone - 1U, footBone}) {
                            float part[12];
                            if (!ReadMatrix(memory, bones + id * 0x30U, part)) continue;
                            for (int row = 0; row < 3; ++row) {
                                for (int column = 0; column < 3; ++column) part[row * 4 + column] *= size;
                                part[row * 4 + 3] = pivot[row] + (part[row * 4 + 3] - pivot[row]) * size;
                            }
                            (void)WriteMatrix(memory, bones + id * 0x30U, part);
                        }
                    }
                }
                if (!body && stepping)
                    for (int leg = 0; leg < 2; ++leg)
                        for (const uint32_t id : {leg == 0 ? 4U : 7U, leg == 0 ? 5U : 8U}) {
                            float part[12];
                            if (!ReadMatrix(memory, bones + id * 0x30U, part)) continue;
                            part[3] += steps[leg][0], part[7] += steps[leg][1], part[11] += steps[leg][2];
                            (void)WriteMatrix(memory, bones + id * 0x30U, part);
                        }
                float knee[2][12];
                if (!body && ReadMatrix(memory, bones + 4U * 0x30U, knee[0]) && ReadMatrix(memory, bones + 7U * 0x30U, knee[1])) {
                    for (uint32_t id = 0; id < 19U; ++id) {
                        if (id == 4U || id == 5U || id == 7U || id == 8U || id == 15U || id == 16U) continue;
                        if (armsAlone && (id == 10U || id == 13U || id == 17U)) continue;
                        const float* at = knee[id == 6U ? 1 : 0];
                        const float point[12] = {0.0F, 0.0F, 0.0F, at[3], 0.0F, 0.0F, 0.0F, at[7], 0.0F, 0.0F, 0.0F, at[11]};
                        (void)WriteMatrix(memory, bones + id * 0x30U, point);
                    }
                }
            }
            // As in Majora's Mask VR, the shield is in the off hand only while its grip holds it (an open hand
            // otherwise): adult Hylian 23 / Mirror 39 for open hand 20, child Deku 5 for open hand 3. It is in the hand
            // while the grip holds it, if the hand is free (an open hand or a fist): no guard stance, and Link still
            // walks (the shield's colliders: the right hand's hook).
            const bool gripped = ShieldGripPressed(dominant);
            const bool child = age != 0U;
            uint8_t shown = 0U, shieldKind = 0U;
            (void)memory.Read8(player + 0x1A6U, &shieldKind);
            bool shieldShown = false;
            for (uint32_t id : child ? std::initializer_list<uint32_t>{5U} : std::initializer_list<uint32_t>{23U, 39U})
                if (id < count && memory.Read8(vis + id, &shown) && shown != 0U) {
                    (void)memory.Write8(vis + id, 0U);
                    shieldShown = true;
                }
            bool freeHand = shieldShown;
            for (uint32_t id : child ? std::initializer_list<uint32_t>{3U, 4U} : std::initializer_list<uint32_t>{20U, 21U})
                freeHand = freeHand || (id < count && memory.Read8(vis + id, &shown) && shown != 0U);
            const uint32_t shieldMesh = child ? (shieldKind == 1U ? 5U : shieldKind == 2U && backShield ? 9U : 0xFFU)
                                              : shieldKind == 2U ? 23U : shieldKind == 3U ? 39U : 0xFFU;
            // Never with the Biggoron Sword or the Giant's Knife equipped (the game's own rule; that grip holds the
            // sword with both hands instead, HeavySword), nor on horseback (the game's R does nothing there either),
            // nor with the Megaton Hammer in both hands (that grip holds the hammer).
            c.ShieldInHand = gripped && !hookshot && freeHand && shieldMesh < count && !gBiggoronEquipped &&
                             !(held == 7U && gHeavy.TwoHanded) &&
                             (gFlags1 & 0x800000U) == 0U && !(child && shieldMesh == 9U && held >= 3U && held <= 7U);
            // The child's Hylian Shield: too big for him, the game straps it to his back (mesh 9, on his sheath's
            // bone) and has him crouch under it, unable to move. Here the off grip holds it in his hand as the others,
            // large and cumbersome: that mesh is shown and its bone put at the hand (below, after his last bone), his
            // fist under it; his sword is put away and kept away while it is up (UpdateVrCombat).
            c.BigShield = c.ShieldInHand && child && shieldMesh == 9U;
            if (c.ShieldInHand) {
                for (uint32_t id : child ? std::initializer_list<uint32_t>{3U, 4U} : std::initializer_list<uint32_t>{20U, 21U})
                    (void)memory.Write8(vis + id, 0U);
                (void)memory.Write8(vis + shieldMesh, 1U);
                if (c.BigShield) (void)memory.Write8(vis + 4U, 1U);
            } else if (shieldShown) {
                (void)memory.Write8(vis + (child ? 3U : 20U), 1U);
            }
            // Keep the native bottle in the hand until a gesture or a change of selection.
            // Show the game's grip and glass during that idle period, without Player_UseItem
            // (which would immediately start a scoop and put the bottle away again).
            const uint32_t open = child ? 0U : 13U, grip = child ? 7U : 24U;
            if (gBottle.ShowGlass && held == 0U && !showAll && !gPausedNow && grip + 1 < count &&
                memory.Read8(vis + open, &shown) && shown != 0U) {
                (void)memory.Write8(vis + open, 0U);
                (void)memory.Write8(vis + grip, 1U);
                (void)memory.Write8(vis + grip + 1, 1U);
            }
            // His hand closed on the spell's crystal
            const uint32_t closed = VrSpellCrystalHeld() ? (child ? 1U : 14U) : 0xFFU;
            if (bone == 24U && closed < count && held == 0U && !showAll && !gPausedNow && memory.Read8(vis + open, &shown) &&
                shown != 0U) {
                (void)memory.Write8(vis + open, 0U);
                (void)memory.Write8(vis + closed, 1U);
            }
            Fast::Vr::SetPlayerHands(renderer, leftController != 0);
            // The Hover Boots' gold glow under his feet as he hovers: it is its own model, drawn with his and so hidden
            // with him. Its handle is kept in his actor at +0x28F8; with the boots worn (the save's equipment, bits
            // 12-15: 3) its draws stay in the eyes.
            uint16_t equipment = 0U;
            uint32_t glowHandle = 0U, glow = 0U;
            const bool hoverBoots = memory.Read16(0x00587958U + 0x8AU, &equipment) && (equipment >> 12 & 0xFU) == 3U;
            Fast::Vr::SetPlayerHoverGlow(hoverBoots && memory.Read32(player + 0x28F8U, &glowHandle) && glowHandle != 0U &&
                                                 memory.Read32(glowHandle + 0x14U, &glow)
                                             ? glow
                                             : 0U);
            // TRIAEVUM_VR_COMBAT_TRACE: the visible meshes, the item and the aim mode when they change.
            static const bool trace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
            if (trace && bone == 24U) {
                static std::string last;
                uint8_t aim = 0U, shown = 0U;
                (void)memory.Read8(player + 0x1749U, &aim);
                std::string now = "held " + std::to_string(held) + " aim " + std::to_string(aim) + " visible";
                for (uint32_t id = 0; id < std::min<uint32_t>(count, 64U); ++id)
                    if (memory.Read8(vis + id, &shown) && shown != 0U) now += " " + std::to_string(id);
                if (now != last) {
                    last = now;
                    std::fprintf(stderr, "TRIAEVUM_VR hands: %s\n", now.c_str());
                }
            }
        }
        // The child's Hylian Shield in his hand: his sheath's bone (the shield's mesh hangs on it) is put at the off
        // hand after his last bone. If his sword is out as the grip takes the shield, it is put away first.
        {
            static bool sheathing = false;
            const bool offGrip = ShieldGripPressed(dominant);
            uint32_t ageNow = 0U;
            uint8_t kind = 0U;
            const bool bigOwner = memory.Read32(kSaveLinkAge, &ageNow) && ageNow != 0U && memory.Read8(player + 0x1A6U, &kind) &&
                                  kind == 2U;
            if (bone == 24U && bigOwner && offGrip && !c.BigShield && held >= 3U && held <= 7U && !sheathing) {
                sheathing = true;
                VrRequestSwordToggle();   // Player_UseItem with nothing: the sword is put away
                Trace("TRIAEVUM_VR the child's Hylian Shield taken: his sword put away first%s\n", "");
            }
            if (!offGrip) sheathing = false;
            if (bone == 24U && c.BigShield) {
                float at[12];
                const ChildShield& placed = ChildShieldPlace();
                if (HandTarget(ChildShieldCalibration(rightController), rightController, at))
                    (void)WriteMatrix(memory, world - static_cast<uint32_t>(24 - placed.Bone) * 0x30U, at);
            }
        }
        // Tests: TRIAEVUM_VR_TEST_BONE="<bone>,<bone>,...": each in turn for 4 s, that bone of Link's is put at the off
        // hand, to show which of his meshes hang on it. The bones' matrices lie one after another.
        if (static const char* const testBones = std::getenv("TRIAEVUM_VR_TEST_BONE"); testBones != nullptr && bone == 24U) {
            static std::vector<int> list = [] {
                std::vector<int> out;
                for (const char* at = testBones; *at != '\0';) {
                    out.push_back(static_cast<int>(std::strtol(at, nullptr, 10)));
                    at = std::strchr(at, ',');
                    if (at == nullptr) break;
                    ++at;
                }
                return out;
            }();
            Fast::Vr::HandSample clock;
            static double start = -1.0;
            static int lastIndex = -1;
            if (!list.empty() && Fast::Vr::LatestHand(rightController, &clock) && clock.Valid) {
                if (start < 0.0) start = clock.Time;
                const int index = static_cast<int>((clock.Time - start) / 4.0) % static_cast<int>(list.size());
                const int target = list[static_cast<size_t>(index)];
                if (index != lastIndex) {
                    lastIndex = index;
                    std::fprintf(stderr, "TRIAEVUM_VR test bone %d at the off hand from %.1f s\n", target, clock.Time);
                }
                float at[12];
                if (target >= 0 && target <= 24 && HandTarget(HandCalibration(1, rightController), rightController, at))
                    (void)WriteMatrix(memory, world - static_cast<uint32_t>(24 - target) * 0x30U, at);
            }
        }
        // The bow's string is held at the arrow automatically, as Majora's Mask VR's BowStringPose: the bend in the
        // bowstring always meets the arrow. The string is the adult model's mesh 107 (link_v2.cmb), skinned to bone 23
        // alone, in that bone's frame: its ends at x = +-1483 on y = 0, its bend vertex at (kStringBendX,
        // kStringBendY); the game stretches the bone's y by the draw amount (zero at rest: straight). From the nock
        // until the shot or the arrow is taken off, the bone's origin and x are left as the game has them (the ends
        // stay on the bow's tips) and its y is set so the bend lands on the arrow: y = (target - origin - x
        // kStringBendX) / kStringBendY. The target is the arrow's rest point beside the bow less the draw along it, as
        // PoseArrow places the arrow.
        if (bone == 24U && held >= 8U && held <= 11U && !UsesSlingBand(held, gBow.Slot) &&
            (gBow.Draw.drawing || OwnArrowHeld(memory, player))) {
            float s[12], anchor[3], aim[3];
            const uint32_t at = world - 1U * 0x30U;   // Bone 23
            if (ReadMatrix(memory, at, s) && BowAim(anchor, aim)) {
                float pull = 0.0F;
                Fast::Vr::HandSample drawHand;
                float hand[3];
                if (gBow.Draw.drawing && FrameHand(Fast::Vr::DominantHand(), &drawHand) && drawHand.Valid &&
                    VrTrackingPointToWorld(drawHand.Grip.Position, hand))
                    pull = std::clamp((anchor[0] - hand[0]) * aim[0] + (anchor[1] - hand[1]) * aim[1] + (anchor[2] - hand[2]) * aim[2],
                                      0.0F, 21.97F);
                // At the front of the feathers, the arrow lengthened as PoseArrow has it: never ahead of the string's
                // line at rest (its bend vertex with the bone's y at zero), so the string is straight until the
                // feathers reach it.
                const float feathers = (kArrowNockBehind - kArrowFeathersBehind) * kArrowLength;
                float target[3], ahead = 0.0F;
                for (int r = 0; r < 3; ++r) {
                    target[r] = anchor[r] + aim[r] * (feathers - pull);
                    ahead += (target[r] - (s[r * 4 + 3] + s[r * 4 + 0] * kStringBendX)) * aim[r];
                }
                if (ahead > 0.0F)
                    for (int r = 0; r < 3; ++r) target[r] -= aim[r] * ahead;
                for (int r = 0; r < 3; ++r)
                    s[r * 4 + 1] = (target[r] - s[r * 4 + 3] - s[r * 4 + 0] * kStringBendX) / kStringBendY;
                (void)WriteMatrix(memory, at, s);
                static bool told = false;
                if (!told) {
                    told = true;
                    std::fprintf(stderr, "TRIAEVUM_VR the bow's string held at the front of the arrow's feathers (its model's bend %.1f, %.1f)\n",
                                 kStringBendX, kStringBendY);
                }
            }
        }
        if (bone == 24U) return;
        // The sword's colliders during a swing's window: the game builds them from this hand's matrix (the blade where
        // the controller is), with its own damage for the weapon held.
        const bool sword = held >= 3U && held <= 7U;
        if (c.State.WindowOpen && sword) {
            const uint32_t index = held == 6U ? 3U : held == 7U ? 4U : held == 3U ? 0U : held == 4U ? 1U : 2U;
            // As in Majora's Mask VR, a swing in the air has the game's strong (jump attack) damage.
            uint16_t bgCheck = 1U;
            uint32_t flags1 = 0U;
            const bool airborne = memory.Read16(player + 0x90U, &bgCheck) && (bgCheck & 1U) == 0U &&
                                  memory.Read32(player + 0x1710U, &flags1) && (flags1 & 0x08202000U) == 0U;
            // Keep the stroke strength for haptics only. A swing already
            // underway on the ground never acquires the jump bonus.
            const bool jumpAttack = airborne && (index > 2U ||
                (c.LockedJump && player == c.JumpPlayer && c.State.Serial != c.SwingAtTakeoff));
            float weakBound = 1.0F, strongBound = 2.4F;
            SwordForceBounds(&weakBound, &strongBound);
            const int force = index > 2U ? 1 : c.HandPeak >= strongBound ? 2 : c.HandPeak < weakBound ? 0 : 1;
            if (c.State.WindowOpen && force != c.Force) {
                Trace("TRIAEVUM_VR swing %u's force: %s (the hand's peak %.2f m/s)\n", c.State.Serial,
                      force == 2 ? "a full blow" : force == 0 ? "a flick" : "a swing", c.HandPeak);
            }
            c.Force = force;
            const uint32_t damage = jumpAttack ? kJumpDamage[index] : kSwordDamage[index];
            if (!c.SwordForced && index < 3U) {
                static bool logged[2] = {};
                if (!logged[jumpAttack]) {
                    logged[jumpAttack] = true;
                    std::fprintf(stderr, "TRIAEVUM_VR sword: %s damage (0x%X)\n", jumpAttack ? "locked jump" : "normal", damage);
                }
            }
            const uint8_t elementFlags = index == 3U ? 0x15U : 0x05U;   // The stick's flags: wood
            for (uint32_t quad : kPlayerSwordQuads) {
                (void)memory.Write32(player + quad + 0x18U, damage);
                (void)memory.Write8(player + quad + 0x2DU, elementFlags);
            }
            for (uint32_t sphere = 0; sphere < 3U; ++sphere) {
                (void)memory.Write32(player + kPlayerSwordSpheres + sphere * 0x50U, damage);
                (void)memory.Write8(player + kPlayerSwordSpheres + sphere * 0x50U + 0x15U, elementFlags);
            }
            // The attack's kind (the game's: vertical 0 forward slash, horizontal 4 right slash, stab 12), for enemies
            // that read it. In the air 18, the jump attack's finish.
            const uint8_t animation = jumpAttack   ? 18U
                                      : c.Kind == 2 ? 12U
                                      : c.Kind == 1 ? 4U
                                                    : 0U;
            (void)memory.Write8(player + kPlayerMeleeAnimation, animation);
            (void)memory.Write8(player + kPlayerMeleeState, 1U);
            if (!c.SwordForced) Trace2("sword colliders open, weapon damage", damage, animation);
            c.SwordPlay = play;
            c.SwordPlayer = player;
            c.SwordForced = true;
        } else if (c.SwordForced) {
            // The window closed: the colliders and their sweep end (the game's reset).
            EndSwordSweep(memory, player);
            c.SwordForced = false;
            Trace2("sword colliders closed", 0U, 0U);
        }
    } else {
        float recoilPose[12];
        // The bow (and the slingshot) as Majora's Mask VR's: rigid in the bow hand.
        const bool bow = held >= 8U && held <= 15U;
        // The string's stretch: the game draws the bow's string and the slingshot's band scaled by a draw amount of
        // Link's (+0x2240, 0 to 1). Only its own aim sets it, which first person never enters, so the draw's pull is
        // written here. The game runs a spring on it every update (+0x2244 its speed): it is held still while drawn,
        // and at the release given the game's own kick (-0.5) and left alone - its twang, settling to nothing.
        if (bow) {
            static bool drawn = false;
            static float pull = 0.0F;
            if (gBow.Draw.drawing) {
                pull = std::clamp(gBow.Draw.pull, 0.0F, 1.0F);
                (void)memory.Write32(player + 0x2240U, std::bit_cast<uint32_t>(pull));
                (void)memory.Write32(player + 0x2244U, std::bit_cast<uint32_t>(0.0F));
                drawn = true;
            } else if (drawn) {
                drawn = false;
                (void)memory.Write32(player + 0x2240U, std::bit_cast<uint32_t>(pull));
                (void)memory.Write32(player + 0x2244U, std::bit_cast<uint32_t>(-0.5F));
            }
        }
        // The bow's mesh is turned to Majora's Mask VR's layout (BowMeshCalibration); the slingshot's its own way.
        // The second hand on the Megaton Hammer's and the Biggoron Sword's handle (SecondHandOnHandle) is placed from
        // the holding hand's own bone as drawn this frame, not from its controller.
        float secondHand[12];
        // TRIAEVUM_VR_COMBAT_TRACE: the game's own second hand against its holding hand (its two-handed hold's pose,
        // the other hand's bone in the holding hand's bone space), every other second.
        if (static double told = -1.0; (held == 5U || held == 7U) && gGameHoldingValid && Now() - told > 2.0) {
            float game[12], inverse[12], rel[12];
            if (ReadMatrix(memory, world, game) && Inverse34(gGameHolding, inverse)) {
                told = Now();
                Multiply34(inverse, game, rel);
                Trace("TRIAEVUM_VR second hand: the game's own, in the holding hand's bone (held %u): x %.3f %.3f %.3f, y %.3f %.3f %.3f, z %.3f %.3f %.3f, at %.0f %.0f %.0f\n",
                      static_cast<unsigned>(held), rel[0], rel[4], rel[8], rel[1], rel[5], rel[9], rel[2], rel[6], rel[10], rel[3], rel[7], rel[11]);
            }
        }
        if (Fishing::Active() && Fishing::session.gestures.braced && gHoldingHandValid &&
            SecondHandOnHandle(gHoldingHand, secondHand)) {
            // Use the opposite fist's measured wrap around a handle. Replace
            // the sword offset in model units so both grips follow the hand
            // size slider and stay on the thick part of the handle.
            const float along = Fishing::session.gestures.supportDistance * 4000.0F;
            for (int i = 0; i < 12; i += 4) secondHand[i + 3] += (along + 400.0F) * gHoldingHand[i];
            PlaceHand(memory, world, HandCalibration(1, rightController), rightController, nullptr, -1, secondHand, 1);
        } else if (!bow && (held == 5U || held == 7U) && gHeavy.TwoHanded && gHoldingHandValid && SecondHandOnHandle(gHoldingHand, secondHand)) {
            PlaceHand(memory, world, HandCalibration(1, rightController), rightController, nullptr, -1, secondHand, 1);
        } else if (!bow && c.ShieldInHand && VrKnightsActive() && KnightShieldPose(rightController, recoilPose)) {
            PlaceHand(memory, world, HandCalibration(1, rightController), rightController, nullptr, 1, recoilPose, 1, true);
        } else
        PlaceHand(memory, world,
                  bow ? (UsesSlingBand(held, gBow.Slot) ? SlingMeshCalibration(rightController) : BowMeshCalibration(rightController))
                      : HandCalibration(1, rightController),
                  rightController, nullptr, 1);
        // Its matrix too: the light beams reflect off it (kPlayerMirrorShieldInHand) and the rocks and nuts rebound
        // along it.
        if (c.ShieldInHand) RegisterShield(memory, play, player, world);
        // The reticle along the adult's bow while an arrow is nocked (above), if his reticle's materials are loaded
        // (the hookshot code writes their colour).
        uint32_t age = 1U, heldActor = 0U, parent = 0U;
        bool materials = true;
        for (uint32_t offset : {0x290CU, 0x2910U, 0x2914U}) {
            uint32_t material = 0U, colour = 0U;
            materials = materials && memory.Read32(player + offset, &material) && material != 0U &&
                        memory.Read32(material + 0x0CU, &colour) && colour != 0U;
        }
        (void)heldActor;
        (void)parent;
        if (bow && held != 15U && materials && Fast::Vr::CurrentSettings().AimReticle && memory.Read32(kSaveLinkAge, &age) &&
            age == 0U && OwnArrowHeld(memory, player)) {
            gReticlePlayer = player;
            gReticleItem = held;
            (void)memory.Write8(player + kPlayerHeldItemAction, 17U);
        }
    }
}

bool VrClimbReachClaims(int hand);
// The dominant trigger is claimed by a grab: the hand at a ladder or vine (Majora's Mask VR's climbing comes before the
// item in hand).
bool VrCombatClaimsTrigger() { return VrClimbReachClaims(Fast::Vr::DominantHand()); }

namespace {
bool gSwordToggle = false;
bool gEmptyHands = false;
bool gShoulderGripClaimed = false;   // UpdateShoulder: the dominant grip is the holster's
} // namespace

void VrRequestSwordToggle() { gSwordToggle = true; }
bool VrHandOccupied() { return gHeldAction != 0U; }
bool VrSwordInHand() { return gHeldAction >= 3U && gHeldAction <= 5U; }   // The Master, Kokiri and Biggoron swords
bool VrRiding() { return (gFlags1 & 0x800000U) != 0U; }

// A door being opened, a chest, a cutscene's hold on Link (stateFlags1 0x20000000, the game's "no control": set when A
// opens a door, cleared when he has walked through and moves again). An item used during a door's opening breaks the
// transition and leaves the player in a room that is not drawn, so VR's own uses of items (Player_UseItem between
// frames, the item buttons, the wheels, the sword's and the bow's draw) all wait until it clears.
bool VrDoorBusy() {
    const bool busy = (gFlags1 & 0x20000000U) != 0U;
    static bool traced = false;
    if (busy != traced) {
        traced = busy;
        Trace("TRIAEVUM_VR items %s (the game's hold on Link, stateFlags1 0x%08X)\n", busy ? "held back" : "free again", gFlags1);
    }
    return busy;
}
bool VrRutoCarried() { return gRutoCarried.load(); }
bool VrHammerInHand() { return gHeldAction == 7U; }
bool VrDoorInFront() { return gDoorType.load() != 0U; }
bool VrLinkInTalk() { return (gFlags1 & (0x40U | 0x20000000U)) != 0U; }
bool VrBigShieldUp() { return gCombat.BigShield; }
bool VrWheelBlockedByPlayer() { return Fishing::Active() || (gFlags1 & 0x800U) != 0U || gClimb.Active || gShoulderGripClaimed; }
void VrRequestEmptyHands() { gEmptyHands = true; }
uint8_t VrSpellInHand() {
    // What he does with his hands or the game with him (stateFlags1): leaving, talking, dying, receiving, carrying,
    // hanging, climbing, riding, swimming, and a scene played with him, which a cast is
    constexpr uint32_t kBusy = 0x00000001U | 0x00000040U | 0x00000080U | 0x00000400U | 0x00000800U | 0x00002000U |
                               0x00004000U | 0x00200000U | 0x00800000U | 0x08000000U | 0x10000000U | 0x20000000U;
    const int slot = VrWheel().Selected;
    if (slot < 0 || slot > 3 || gSlotOff[slot] || gHeldAction != 0U || gPausedNow || (gFlags1 & kBusy) != 0U ||
        VrWheelContextBlocked() || VrWheelBlockedByPlayer())
        return 0xFFU;
    const uint8_t item = gSlotItems[slot];
    return item == 0x05U || item == 0x0DU || item == 0x13U ? item : static_cast<uint8_t>(0xFFU);
}
bool VrTakeEmptyHands() {
    // Consume the VR cutscene stow request without unequipping the rental
    // pole after a catch. The pond still ends the rental and takes its pole.
    return std::exchange(gEmptyHands, false) && !Fishing::session.preserveRod;
}

bool VrBowButton(int* slot, bool* hold) {
    if (slot != nullptr) *slot = gBow.Slot;
    if (hold != nullptr) *hold = gBow.Hold;
    return gBow.Owns;
}

bool VrBowWantsZ() { return gBow.Owns && gBow.WantZ; }

int VrUsedSlot() { return gBowlingSlot >= 0 ? gBowlingSlot : VrWheel().Selected; }

bool VrThrowButton(int* slot, bool* hold) {
    if (slot != nullptr) *slot = gThrow.Slot;
    if (hold != nullptr) *hold = gThrow.Hold;
    return gThrow.Owns;
}

bool VrClimbStick(float* x, float* y) {
    // While a hand climbs, the stick never does: Majora's Mask VR's direct climb zeroes it. On a ladder, vine or ledge
    // that no hand has grabbed (the game's own start) the stick is the game's, as in Majora's Mask VR's native climb,
    // so Link is never stuck on one.
    if (!gClimb.Active || !(gClimb.EverGrabbed || gClimb.Grabbed[0] || gClimb.Grabbed[1])) return false;
    *x = gClimb.Stick[0];
    *y = gClimb.Stick[1];
    return true;
}

bool VrDivePressA() { return Now() < gDiveTapUntil; }

bool VrBottleButton(int* slot, bool* hold) {
    if (slot != nullptr) *slot = gBottle.Slot;
    const bool tap = Now() < gBottle.TapUntil;
    if (hold != nullptr) *hold = tap;
    return gBottle.Owns && (tap || !gBottle.ByTrigger);   // Else the button is the item trigger's
}

bool VrHandAtShoulder() { return gAtShoulder; }
bool VrOffHandAtShoulder() { return gOffAtShoulder; }
bool VrLinkChild() { return gLinkChild; }
bool VrBowInHand() { return gBow.Owns; }
bool VrBowDrawing() { return gBow.Owns && gBow.Draw.drawing; }

void VrSetSwordBlocked(bool walled, bool outOfReach) {
    gSwordWalled = walled;
    gSwordFar = outOfReach;
}

// The blade's travel over its last 40 ms (world units a second): the tip's velocity, and the blade's line now.
bool BladeTravel(float velocity[3], float along[3]) {
    const auto& c = gCombat;
    if (c.Blade.size() < 2U) return false;
    const auto& last = c.Blade.back();
    const VrBladeSample* from = &c.Blade.front();
    for (auto at = c.Blade.rbegin(); at != c.Blade.rend(); ++at) {
        from = &*at;
        if (last.Time - at->Time >= 0.04) break;
    }
    const double span = last.Time - from->Time;
    if (span <= 1.0e-4) return false;
    float length = 0.0F;
    for (int axis = 0; axis < 3; ++axis) {
        velocity[axis] = (last.Tip[axis] - from->Tip[axis]) / static_cast<float>(span);
        along[axis] = last.Tip[axis] - last.Base[axis];
        length += along[axis] * along[axis];
    }
    length = std::sqrt(length);
    if (length <= 1.0e-4F) return false;
    // The tip's travel in the room, turned into the world as the body faces now. The samples' own places in the world
    // each took the body's frame of their moment, so a turn of the view, a step or a recentre between two of them would
    // be read as the tip's own speed.
    {
        float room[3], world[3];
        for (int axis = 0; axis < 3; ++axis) room[axis] = (last.TrackTip[axis] - from->TrackTip[axis]) / static_cast<float>(span);
        if (VrTrackingDirectionToWorld(room, world)) {
            const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
            const float turned = std::sqrt(Dot3(world, world)), given = std::sqrt(Dot3(room, room));
            const float scale = turned > 1.0e-6F ? given * units / turned : 0.0F;
            for (int axis = 0; axis < 3; ++axis) velocity[axis] = world[axis] * scale;
        }
    }
    for (int axis = 0; axis < 3; ++axis) along[axis] /= length;
    return true;
}

// A blow's rebound off something hard (FeelRules): by the hand's speed and how square the blow was to the surface
// (`normal`, world, facing the blade; if none is known, straight back against the blade's travel).
void StartSwordRebound(const float* normal, bool swing) {
    const auto& c = gCombat;
    const auto& rules = FeelRulesNow();
    float v[3], along[3], n[3];
    if (!BladeTravel(v, along)) return;
    const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
    const float tipSpeed = std::sqrt(Dot3(v, v));
    if (normal != nullptr && Dot3(normal, normal) > 0.25F) {
        const float length = std::sqrt(Dot3(normal, normal));
        for (int axis = 0; axis < 3; ++axis) n[axis] = normal[axis] / length;
    } else if (tipSpeed > 1.0e-3F) {
        for (int axis = 0; axis < 3; ++axis) n[axis] = -v[axis] / tipSpeed;
    } else {
        return;
    }
    // How square: the share of the travel that goes into the surface. A blade already moving off it gets a touch.
    const float square = tipSpeed > 1.0e-3F ? std::clamp(-Dot3(v, n) / tipSpeed, 0.0F, 1.0F) : 1.0F;
    // m/s: the hand's, with the tip's share; in a swing, its peak since the window opened.
    const float speed = std::max({swing ? c.HandPeak : 0.0F, c.HandSpeed, c.HandGate.speed});
    const float blow = speed * (0.25F + 0.75F * square);
    // The kick's part across the blade is a turn about the grip; its part along the blade is a shift back.
    const float lengthwise = Dot3(n, along);
    float across[3] = {n[0] - lengthwise * along[0], n[1] - lengthwise * along[1], n[2] - lengthwise * along[2]};
    const float acrossLength = std::sqrt(Dot3(across, across));
    gRebound.Angle = 0.0F;
    if (acrossLength > 0.1F) {
        for (float& axis : across) axis /= acrossLength;
        gRebound.Axis[0] = along[1] * across[2] - along[2] * across[1];
        gRebound.Axis[1] = along[2] * across[0] - along[0] * across[2];
        gRebound.Axis[2] = along[0] * across[1] - along[1] * across[0];
        gRebound.Angle = std::min(rules.DegPerSpeed * blow, rules.MaxDeg) * acrossLength * 0.0174532925F;
    }
    const float back = std::min(rules.CmPerSpeed * blow, rules.MaxCm) * 0.01F * units * std::fabs(lengthwise);
    for (int axis = 0; axis < 3; ++axis) gRebound.Offset[axis] = along[axis] * (lengthwise < 0.0F ? -back : back);
    gRebound.Start = Now();
    gLooseUntil = -1.0;   // No loose follow after it: the sword answers the hand at once
    Trace("TRIAEVUM_VR the sword rebounds: turned %.1f degrees about the grip, %.1f cm back along the blade (the hand %.2f m/s with "
          "the tip's share, the blow %.0f%% square to the surface, its facing %.2f %.2f %.2f%s)\n",
          gRebound.Angle * 57.29578F, back / units * 100.0F, speed, square * 100.0F, n[0], n[1], n[2],
          normal != nullptr ? "" : " - none known: against the travel");
}

// The rebound now (the shift, world units, and the turn about the grip), and whether one is still going.
bool SwordReboundNow(float offset[3], float turn[4]) {
    turn[0] = turn[1] = turn[2] = 0.0F, turn[3] = 1.0F;
    offset[0] = offset[1] = offset[2] = 0.0F;
    if (gRebound.Start < 0.0) return false;
    const double t = Now() - gRebound.Start;
    if (t > 0.12 || t < 0.0) {
        gRebound.Start = -1.0;
        return false;
    }
    // Out in 15 ms, then back with a half-life of about 20 ms: gone within a tenth of a second, so the sword is not
    // slow to come back to the hand.
    const float share = t < 0.015 ? std::sin(static_cast<float>(t / 0.015) * 1.5707964F)
                                  : std::exp(-static_cast<float>(t - 0.015) / 0.03F);
    for (int axis = 0; axis < 3; ++axis) offset[axis] = gRebound.Offset[axis] * share;
    const float half = 0.5F * gRebound.Angle * share;
    for (int axis = 0; axis < 3; ++axis) turn[axis] = gRebound.Axis[axis] * std::sin(half);
    turn[3] = std::cos(half);
    return true;
}

// A hit felt in the sword hand: a 10 ms tick at once, then a pulse a moment later (PumpSwordHaptics) - off something
// hard by the hand's speed, on flesh by the swing's strength.
void SwordHitFelt(bool hard) {
    const auto& c = gCombat;
    const int hand = Fast::Vr::DominantHand();
    Fast::Vr::HapticPulse(hand, hard ? 1.0F : 0.6F, 0.010F);
    gHapticFollow.GuardEcho = false;
    gHapticFollow.Hand = hand;
    gHapticFollow.At = Now() + 0.012;
    if (hard) {
        gHapticFollow.Strength = std::clamp(0.45F + 0.2F * std::max(c.HandPeak, c.HandGate.speed), 0.5F, 1.0F);
        gHapticFollow.Seconds = 0.07F;
    } else {
        gHapticFollow.Strength = c.Force == 2 ? 0.8F : c.Force == 0 ? 0.3F : 0.5F;
        gHapticFollow.Seconds = (c.Force == 2 ? 0.28F : c.Force == 0 ? 0.10F : 0.18F) * FeelRulesNow().HitPulse;
    }
}
void PumpSwordHaptics() {
    if (gHapticFollow.At < 0.0 || Now() < gHapticFollow.At) return;
    if (gHapticFollow.GuardEcho) {
        const auto echo = gHapticFollow;
        gHapticFollow = {};
        if (ContactHapticsEnabled() && gCombat.Active && !Fast::Vr::GameCinema() && echo.Hand == Fast::Vr::DominantHand() &&
            Now() - echo.At < 0.075 && gHeldAction >= 3U && gHeldAction <= 5U)
            Fast::Vr::HapticPulse(echo.Hand, echo.Strength, echo.Seconds);
        return;
    }
    gHapticFollow.At = -1.0;
    if (gHapticFollow.Seconds > 0.0F) Fast::Vr::HapticPulse(gHapticFollow.Hand, gHapticFollow.Strength, gHapticFollow.Seconds);
}

// The blade meeting something solid that is judged here (a wall, the shield in the other hand): a blow struck on it - a
// swing, or a blade whose tip came at it fast - ends there with the game's clink and sparks for what it is made of
// (`material`: the wall's sound kind, 10 wood, 11 soft, -1 none; 100 a metal shield, 101 a wooden one), a rebound off
// its facing and the hard hit's feel. A blade only laid against it gets a light knock.
void SwordStruck(const char* what, const float* normal, const float* point, int material) {
    auto& c = gCombat;
    const auto& rules = FeelRulesNow();
    const bool sword = gHeldAction >= 3U && gHeldAction <= 5U;
    const bool swing = c.Window.Active(c.LastTime);
    float v[3], along[3], toward = 0.0F;
    if (BladeTravel(v, along) && normal != nullptr) toward = -Dot3(v, normal) / std::max(1.0F, Fast::Vr::UnitsPerMetre());
    if (sword && (swing || toward >= rules.ClinkSpeed)) {
        if (swing && gStrike.HeldTier()) {
            gStrike.Cancel();
            Trace("TRIAEVUM_VR Charge Attack: spent against %s\n", what);
        }
        c.Window.Cancel();
        gSweepNotBefore = c.LastTime;
        SwordHitFelt(true);
        StartSwordRebound(normal, swing);
        // A soft floor makes no sound and no sparks at all. The game's sword only ever tests walls, so floors are
        // judged here, by the floor's sound kinds as the N64 game's: 0 earth, 1 sand, 4 and 5 water, 6 and 8 grass, 7
        // mire, 11 soft earth, 13 loose earth, 14 carpet.
        const bool softFloor = normal != nullptr && normal[1] > 0.7F &&
                               (material == 0 || material == 1 || (material >= 4 && material <= 8) || material == 11 ||
                                material == 13 || material == 14);
        // Shield contact retains rebound and haptics without playing a sound.
        if (rules.Clink && point != nullptr && material != -1 && material < 100 && !softFloor) {
            // The sound first, the sparks the frame after: one game call a frame.
            // The metal shield in the other hand: its ring only (7). The game's burst of sparks there (6) is a foot
            // from the eyes in VR, rays across the whole view: left out.
            const int calls[2] = {material == 10 || material == 101 ? 5 : material == 100 ? 7 : material == 11 || softFloor ? 2 : 1,
                                  material == 10 || material == 101 || material == 100 || softFloor ? 0 : material == 11 ? 4 : 3};
            for (const int call : calls) {
                if (call == 0 || gSwordClinks.size() >= 4U) continue;
                VrSwordClink clink;
                clink.Call = call;
                for (int axis = 0; axis < 3; ++axis) clink.Point[axis] = point[axis];
                gSwordClinks.push_back(clink);
            }
        }
        // Always in the log: a strike is rare, and the surface's kind is what diagnosing a wrong sound needs.
        std::fprintf(stderr, "TRIAEVUM_VR the sword struck %s (%s, the tip at it at %.2f m/s; material %d, facing %.2f %.2f %.2f, at %.1f %.1f %.1f): %s\n", what,
              swing ? "a swing: it ends there" : "no swing", toward, material, normal != nullptr ? normal[0] : 0.0F, normal != nullptr ? normal[1] : 0.0F, normal != nullptr ? normal[2] : 0.0F, point != nullptr ? point[0] : 0.0F, point != nullptr ? point[1] : 0.0F, point != nullptr ? point[2] : 0.0F,
              !rules.Clink || point == nullptr || material == -1 ? "no clink"
              : material == 10 || material == 101 ? "the game's wood chips and knock asked for"
              : material == 100 ? "the game's shield ring asked for (no sparks)"
              : softFloor ? "a soft floor (grass, earth, sand, water, carpet): no sound, no sparks"
              : material == 11 ? "the game's soft thud, then its sparks, asked for"
                               : "the game's hard clink, then its sparks, asked for");
    } else {
        Fast::Vr::HapticPulse(Fast::Vr::DominantHand(), 0.3F);
        Trace("TRIAEVUM_VR the blade is laid against %s (no swing, the tip at it at %.2f m/s): a light knock\n", what, toward);
    }
}

bool VrTakeSwordClink(VrSwordClink* clink) {
    if (gSwordClinks.empty() || clink == nullptr) return false;
    *clink = gSwordClinks.front();
    gSwordClinks.pop_front();
    return true;
}

// The shield in the other hand, solid to the sword for as long as the hand pushes at it. The shield is a flat quad with
// no thickness, and "the controller's blade crosses it this frame" is true only for a moment of a push: once the real
// blade is wholly behind the quad it crosses nothing, and a sword judged by that alone is put back on the hand - through
// the shield. So the meeting is remembered: the side of the face the sword was on when the blade first crossed it, kept
// until the controller's blade is back on that side or has left the shield's outline (round its rim). While it is kept
// the drawn sword is the controller's shifted straight out along the face's facing, just far enough that none of it
// (hand to tip) inside the outline is behind the face: it lies on the face, slides over it with the hand, and follows
// the shield as it moves. The face is the game's collider quad of the frame before (gShieldQuad).
//   TRIAEVUM_VR_SWORD_SHIELD_HOLD=0      no hold (tests: the meeting is still followed and traced, not applied)
//   TRIAEVUM_VR_SWORD_SHIELD_HOLD=<cm>   how far off the face the sword is kept (default 1)
// With the shield's own shape (ShieldHoldSolve) the meeting is one of two kinds, by where the sword was the frame
// before it met the shield: all of it on one side (the face's or the back's) - it is kept on that side, shifted out
// along the shield's facing; or across the shield's level beside it (the blade past the rim) - it is kept beside the
// rim, shifted across the shield's face until the place it passes the shield's level is outside the outline again.
struct ShieldHold {
    bool Active = false;
    bool Rim = false;                       // Held beside the rim (else on a side)
    float Side = 1.0F;                      // Which side of the face the sword is kept on (the sign along its facing)
    float RimFrom[2] = {};                  // Held beside the rim: where it last passed the shield's level (bone x, y)
    bool PrevUniform = false;               // The frame before: all of the sword (hand to tip) was on one side of it,
    float PrevSide = 1.0F;                  // and which
    bool PrevKnown = false;
    float PrevCross[2] = {};                // ... else where it passed the shield's level (bone x, y)
    double Since = -1.0;
    float Deepest = 0.0F;                   // The furthest the controller's blade has been behind the face (world units)
};
ShieldHold gShieldHold;
struct ShieldHoldRules {
    bool Apply = true;
    float MarginCm = 1.0F;
    bool Solid = true;   // TRIAEVUM_VR_SHIELD_SOLID=0 (tests): its front only, no meeting over its rim
};
const ShieldHoldRules& ShieldHoldRulesNow() {
    static const ShieldHoldRules rules = [] {
        ShieldHoldRules r;
        if (const char* v = std::getenv("TRIAEVUM_VR_SWORD_SHIELD_HOLD")) {
            const float value = std::strtof(v, nullptr);
            if (value <= 0.0F) r.Apply = false; else r.MarginCm = std::clamp(value, 0.1F, 10.0F);
        }
        if (const char* v = std::getenv("TRIAEVUM_VR_SHIELD_SOLID"); v != nullptr && v[0] == '0') r.Solid = false;
        return r;
    }();
    return rules;
}
// The shield's own shape, for the sword. The game's guard quad (gShieldQuad: 60 x 60 units, 8.5 in front of the hand)
// is far larger than any shield drawn - right for catching an enemy's blow, wrong for a blade laid on it: the sword
// would stop in thin air beside it. So each shield has a shape of its own, in the off hand bone's model units (its mesh
// is rigid on that bone): its convex outline seen face on, and a quadric through its front surface,
// z = Q0 + Q1 x + Q2 y + Q3 x^2 + Q4 y^2 + Q5 xy (within about a centimetre of the mesh; the handle behind it left
// out). Nothing of the shapes is kept here: they are worked out at start-up from the player's own game files
// (BuildVrShieldShapes: Link's models in the RomFS image), as the scenery, icons and fonts are. Indexed by the game's
// shield kind (player+0x1A6): 1 the Deku Shield (the child's), 2 the Hylian Shield, 3 the Mirror Shield (the adult's).
// The child's Hylian Shield has none: his sword is put away while it is up. A shield whose shape could not be made is
// judged by the guard quad.
// The shield is solid from its front to its back: the back is a plane through the back of its rim,
// z = B0 + B1 x + B2 y (the hollow behind the face, where the handle and the fist are, is taken as solid too - a blade
// laid across the back rests on the rim, and one pushed in from behind stops at the rim's level).
struct ShieldShape {
    int Count = 0;
    float Outline[32][2] = {};
    float Q[6] = {};
    float B[3] = {};
};
ShieldShape gShieldShapes[3];
std::atomic<bool> gShieldShapeReady[3] = {};

namespace {
// Little-endian reads of a file's bytes; anything out of range marks the whole read as failed.
struct ShieldBytes {
    const uint8_t* Data = nullptr;
    size_t Size = 0;
    bool Ok = true;
    bool Has(size_t at, size_t count) {
        if (at > Size || count > Size - at) Ok = false;
        return Ok;
    }
    uint32_t U8(size_t at) { return Has(at, 1) ? Data[at] : 0U; }
    uint32_t U16(size_t at) { return Has(at, 2) ? static_cast<uint32_t>(Data[at] | Data[at + 1] << 8) : 0U; }
    uint32_t U32(size_t at) {
        return Has(at, 4) ? static_cast<uint32_t>(Data[at]) | static_cast<uint32_t>(Data[at + 1]) << 8 |
                                static_cast<uint32_t>(Data[at + 2]) << 16 | static_cast<uint32_t>(Data[at + 3]) << 24
                          : 0U;
    }
    float F32(size_t at) { return std::bit_cast<float>(U32(at)); }
    bool Tag(size_t at, const char* tag) { return Has(at, 4) && std::memcmp(Data + at, tag, 4) == 0; }
};

// The triangles of a shield in one of Link's models: the meshes shown under `visibility` (the id the game shows and
// hides the shield in his hand by) that are rigid on the off hand's bone, 20 - the shield itself, not the fist that
// shares its id (that is skinned). `archive` is the model's ZAR file, `model` the end of the CMB's name in it.
// `bone` and `meshEnds` (the corner count after each mesh that gave any) serve the sword's measures as well.
bool ShieldTriangles(const std::vector<uint8_t>& archive, const char* model, uint32_t visibility, std::vector<std::array<float, 3>>* corners,
                     uint32_t bone = 20U, std::vector<size_t>* meshEnds = nullptr) {
    ShieldBytes zar{archive.data(), archive.size()};
    if (!zar.Tag(0, "ZAR\x01")) return false;
    const uint32_t files = zar.U16(0x0A), meta = zar.U32(0x10), dataSection = zar.U32(0x14);
    const size_t modelLength = std::strlen(model);
    ShieldBytes cmb;
    for (uint32_t index = 0; index < files && zar.Ok && cmb.Data == nullptr; ++index) {
        const uint32_t size = zar.U32(meta + index * 8U), nameAt = zar.U32(meta + index * 8U + 4U);
        size_t length = 0;
        while (zar.Has(nameAt + length, 1) && archive[nameAt + length] != 0U) ++length;
        if (!zar.Ok || length < modelLength || std::memcmp(archive.data() + nameAt + length - modelLength, model, modelLength) != 0) continue;
        const uint32_t at = zar.U32(dataSection + index * 4U);
        if (zar.Has(at, size)) cmb = ShieldBytes{archive.data() + at, size};
    }
    if (!zar.Ok || cmb.Data == nullptr || !cmb.Tag(0, "cmb ") || cmb.U32(0x08) != 6U) return false;
    const uint32_t sklm = cmb.U32(0x30), vatr = cmb.U32(0x38), indices = cmb.U32(0x3C);
    if (!cmb.Tag(sklm, "sklm") || !cmb.Tag(vatr, "vatr")) return false;
    const uint32_t mshs = sklm + cmb.U32(sklm + 0x08U), shp = sklm + cmb.U32(sklm + 0x0CU);
    if (!cmb.Tag(mshs, "mshs") || !cmb.Tag(shp, "shp ")) return false;
    const uint32_t meshCount = cmb.U32(mshs + 0x08U), shapeCount = cmb.U32(shp + 0x08U);
    const uint32_t positionsLength = cmb.U32(vatr + 0x0CU), positionsAt = cmb.U32(vatr + 0x10U);
    const auto typeSize = [](uint32_t type) { return type == 0x1400U || type == 0x1401U ? 1U : type == 0x1402U || type == 0x1403U ? 2U : 4U; };
    for (uint32_t mesh = 0; mesh < meshCount && cmb.Ok; ++mesh) {
        const uint32_t shape = cmb.U16(mshs + 0x10U + mesh * 4U);
        if (cmb.U8(mshs + 0x10U + mesh * 4U + 3U) != visibility || shape >= shapeCount) continue;
        const uint32_t sepd = shp + cmb.U16(shp + 0x10U + shape * 2U);
        if (!cmb.Tag(sepd, "sepd")) return false;
        // Its positions: a list of the model's vertex data (offset, scale, type; mode 0 = one for each vertex).
        const uint32_t flags = cmb.U16(sepd + 0x0AU), constant = cmb.U16(sepd + 0x106U), groups = cmb.U16(sepd + 0x08U);
        const uint32_t listAt = cmb.U32(sepd + 0x24U), listType = cmb.U16(sepd + 0x2CU), listMode = cmb.U16(sepd + 0x2EU);
        const float scale = cmb.F32(sepd + 0x28U);
        if ((flags & 1U) == 0U || (constant & 1U) != 0U || listMode != 0U || listType < 0x1400U || listType > 0x1406U) continue;
        const uint32_t size = typeSize(listType);
        const auto position = [&](uint32_t vertex, std::array<float, 3>* out) {
            for (uint32_t axis = 0; axis < 3U; ++axis) {
                const uint32_t relative = listAt + (vertex * 3U + axis) * size;
                if (relative + size > positionsLength) return false;
                const size_t at = static_cast<size_t>(vatr) + positionsAt + relative;
                float value = 0.0F;
                switch (listType) {
                case 0x1400U: value = static_cast<float>(static_cast<int8_t>(cmb.U8(at))); break;
                case 0x1401U: value = static_cast<float>(cmb.U8(at)); break;
                case 0x1402U: value = static_cast<float>(static_cast<int16_t>(cmb.U16(at))); break;
                case 0x1403U: value = static_cast<float>(cmb.U16(at)); break;
                case 0x1404U: value = static_cast<float>(static_cast<int32_t>(cmb.U32(at))); break;
                case 0x1405U: value = static_cast<float>(cmb.U32(at)); break;
                default: value = cmb.F32(at); break;
                }
                (*out)[axis] = value * scale;
            }
            return cmb.Ok;
        };
        for (uint32_t group = 0; group < groups && cmb.Ok; ++group) {
            const uint32_t prms = sepd + cmb.U16(sepd + 0x108U + group * 2U);
            if (!cmb.Tag(prms, "prms") || cmb.U32(prms + 0x08U) != 1U) return false;
            const uint32_t skinning = cmb.U16(prms + 0x0CU), bones = cmb.U16(prms + 0x0EU);
            const uint32_t boneAt = prms + cmb.U32(prms + 0x10U), prm = prms + cmb.U32(prms + 0x14U);
            if (skinning != 0U || bones != 1U || cmb.U16(boneAt) != bone) continue;
            if (!cmb.Tag(prm, "prm ")) return false;
            const uint32_t visible = cmb.U32(prm + 0x08U), mode = cmb.U32(prm + 0x0CU), type = cmb.U16(prm + 0x10U);
            const uint32_t count = cmb.U16(prm + 0x14U), first = cmb.U16(prm + 0x16U);
            if (visible == 0U || mode != 0U || count % 3U != 0U || (type != 0x1401U && type != 0x1403U && type != 0x1405U)) continue;
            for (uint32_t index = 0; index < count && cmb.Ok; ++index) {
                const size_t at = static_cast<size_t>(indices) + static_cast<size_t>(first + index) * typeSize(type);
                const uint32_t vertex = type == 0x1401U ? cmb.U8(at) : type == 0x1403U ? cmb.U16(at) : cmb.U32(at);
                std::array<float, 3> point{};
                if (!position(vertex, &point)) return false;
                corners->push_back(point);
            }
        }
        if (meshEnds != nullptr && corners->size() > (meshEnds->empty() ? 0U : meshEnds->back())) meshEnds->push_back(corners->size());
    }
    return cmb.Ok && !corners->empty() && corners->size() % 3U == 0U;
}

// The shape of a shield from its triangles (three corners each): the convex outline of its corners in x and y, and the
// quadric through its front. The front: the triangles sampled closely, the front-most sample (the lowest z) kept for
// each 100-unit cell of x and y; a least-squares quadric through those, six times over, each time leaving out the cells
// more than 60 units behind the last fit (the handle, the rim's back).
bool FitShieldShape(const std::vector<std::array<float, 3>>& corners, ShieldShape* shape, float* meanError, float* worstError) {
    // The outline: Andrew's monotone chain.
    std::vector<std::array<float, 2>> points;
    for (const auto& corner : corners) points.push_back({corner[0], corner[1]});
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    if (points.size() < 3U) return false;
    std::vector<std::array<float, 2>> hull(points.size() * 2U);
    size_t k = 0;
    const auto turn = [](const std::array<float, 2>& o, const std::array<float, 2>& a, const std::array<float, 2>& b) {
        return (static_cast<double>(a[0]) - o[0]) * (static_cast<double>(b[1]) - o[1]) - (static_cast<double>(a[1]) - o[1]) * (static_cast<double>(b[0]) - o[0]);
    };
    for (size_t i = 0; i < points.size(); ++i) {
        while (k >= 2U && turn(hull[k - 2U], hull[k - 1U], points[i]) <= 0.0) --k;
        hull[k++] = points[i];
    }
    for (size_t i = points.size() - 1U, lower = k + 1U; i > 0U; --i) {
        while (k >= lower && turn(hull[k - 2U], hull[k - 1U], points[i - 1U]) <= 0.0) --k;
        hull[k++] = points[i - 1U];
    }
    const size_t count = k - 1U;
    if (count < 3U || count > 32U) return false;
    shape->Count = static_cast<int>(count);
    for (size_t i = 0; i < count; ++i) shape->Outline[i][0] = hull[i][0], shape->Outline[i][1] = hull[i][1];
    // The front's cells.
    std::map<std::pair<int, int>, std::array<float, 3>> cells;
    for (size_t triangle = 0; triangle + 2U < corners.size(); triangle += 3U) {
        const auto& a = corners[triangle];
        const auto& b = corners[triangle + 1U];
        const auto& c = corners[triangle + 2U];
        for (int i = 0; i < 13; ++i) {
            const float u = static_cast<float>(i) / 12.0F;
            const int steps = std::max(2, static_cast<int>(13.0F * (1.0F - u)));
            for (int j = 0; j < steps; ++j) {
                const float v = (1.0F - u) * static_cast<float>(j) / static_cast<float>(steps - 1);
                std::array<float, 3> p;
                for (int axis = 0; axis < 3; ++axis) p[axis] = a[axis] + (b[axis] - a[axis]) * u + (c[axis] - a[axis]) * v;
                const std::pair<int, int> key{static_cast<int>(std::floor(p[0] / 100.0F)), static_cast<int>(std::floor(p[1] / 100.0F))};
                const auto found = cells.find(key);
                if (found == cells.end()) cells.emplace(key, p);
                else if (p[2] < found->second[2]) found->second = p;
            }
        }
    }
    if (cells.size() < 24U) return false;
    std::vector<std::array<float, 3>> front;
    for (const auto& cell : cells) front.push_back(cell.second);
    std::vector<char> keep(front.size(), 1);
    double q[6] = {};
    const auto terms = [](const std::array<float, 3>& p, double t[6]) {
        const double x = p[0], y = p[1];
        t[0] = 1.0, t[1] = x, t[2] = y, t[3] = x * x, t[4] = y * y, t[5] = x * y;
    };
    for (int round = 0; round < 6; ++round) {
        // The normal equations, x and y scaled to thousands so the sums stay in range; solved by elimination.
        double m[6][7] = {};
        size_t used = 0;
        for (size_t i = 0; i < front.size(); ++i) {
            if (keep[i] == 0) continue;
            ++used;
            double t[6];
            const std::array<float, 3> scaled{front[i][0] / 1000.0F, front[i][1] / 1000.0F, front[i][2]};
            terms(scaled, t);
            for (int r = 0; r < 6; ++r) {
                for (int col = 0; col < 6; ++col) m[r][col] += t[r] * t[col];
                m[r][6] += t[r] * front[i][2];
            }
        }
        if (used < 12U) return false;
        for (int col = 0; col < 6; ++col) {
            int pivot = col;
            for (int r = col + 1; r < 6; ++r)
                if (std::fabs(m[r][col]) > std::fabs(m[pivot][col])) pivot = r;
            if (std::fabs(m[pivot][col]) < 1.0e-9) return false;
            if (pivot != col)
                for (int j = 0; j < 7; ++j) std::swap(m[pivot][j], m[col][j]);
            for (int r = 0; r < 6; ++r) {
                if (r == col) continue;
                const double factor = m[r][col] / m[col][col];
                for (int j = col; j < 7; ++j) m[r][j] -= factor * m[col][j];
            }
        }
        const double scaledQ[6] = {m[0][6] / m[0][0], m[1][6] / m[1][1], m[2][6] / m[2][2], m[3][6] / m[3][3], m[4][6] / m[4][4], m[5][6] / m[5][5]};
        q[0] = scaledQ[0], q[1] = scaledQ[1] / 1.0e3, q[2] = scaledQ[2] / 1.0e3, q[3] = scaledQ[3] / 1.0e6, q[4] = scaledQ[4] / 1.0e6, q[5] = scaledQ[5] / 1.0e6;
        double sum = 0.0, worst = 0.0;
        size_t kept = 0;
        for (size_t i = 0; i < front.size(); ++i) {
            double t[6];
            terms(front[i], t);
            double fit = 0.0;
            for (int j = 0; j < 6; ++j) fit += q[j] * t[j];
            const double residual = front[i][2] - fit;
            keep[i] = residual < 60.0 ? 1 : 0;
            if (keep[i] != 0) sum += std::fabs(residual), worst = std::max(worst, std::fabs(residual)), ++kept;
        }
        *meanError = kept > 0U ? static_cast<float>(sum / static_cast<double>(kept)) : 0.0F;
        *worstError = static_cast<float>(worst);
    }
    for (int i = 0; i < 6; ++i) {
        if (!std::isfinite(q[i])) return false;
        shape->Q[i] = static_cast<float>(q[i]);
    }
    // The back: the corners near the outline (within 15% of the shield's smaller width of it), the back-most (the
    // highest z) kept for each 100-unit cell; a least-squares plane through those, moved back until none is behind it.
    float low[2] = {1.0e30F, 1.0e30F}, high[2] = {-1.0e30F, -1.0e30F};
    for (size_t i = 0; i < count; ++i)
        for (int axis = 0; axis < 2; ++axis) low[axis] = std::min(low[axis], hull[i][axis]), high[axis] = std::max(high[axis], hull[i][axis]);
    const float band = 0.15F * std::min(high[0] - low[0], high[1] - low[1]);
    std::map<std::pair<int, int>, std::array<float, 3>> rim;
    for (const auto& corner : corners) {
        float inside = 1.0e30F;
        for (size_t i = 0; i < count; ++i) {
            const auto& p0 = hull[i];
            const auto& p1 = hull[(i + 1U) % count];
            const float ex = p1[0] - p0[0], ey = p1[1] - p0[1], length = std::sqrt(ex * ex + ey * ey);
            if (length > 1.0e-6F) inside = std::min(inside, (ex * (corner[1] - p0[1]) - ey * (corner[0] - p0[0])) / length);
        }
        if (inside > band) continue;
        const std::pair<int, int> key{static_cast<int>(std::floor(corner[0] / 100.0F)), static_cast<int>(std::floor(corner[1] / 100.0F))};
        const auto found = rim.find(key);
        if (found == rim.end()) rim.emplace(key, corner);
        else if (corner[2] > found->second[2]) found->second = corner;
    }
    if (rim.size() < 6U) return false;
    double n[3][4] = {};
    for (const auto& cell : rim) {
        const double t[3] = {1.0, cell.second[0] / 1000.0, cell.second[1] / 1000.0};
        for (int r = 0; r < 3; ++r) {
            for (int col = 0; col < 3; ++col) n[r][col] += t[r] * t[col];
            n[r][3] += t[r] * cell.second[2];
        }
    }
    for (int col = 0; col < 3; ++col) {
        int pivot = col;
        for (int r = col + 1; r < 3; ++r)
            if (std::fabs(n[r][col]) > std::fabs(n[pivot][col])) pivot = r;
        if (std::fabs(n[pivot][col]) < 1.0e-9) return false;
        if (pivot != col)
            for (int j = 0; j < 4; ++j) std::swap(n[pivot][j], n[col][j]);
        for (int r = 0; r < 3; ++r) {
            if (r == col) continue;
            const double factor = n[r][col] / n[col][col];
            for (int j = col; j < 4; ++j) n[r][j] -= factor * n[col][j];
        }
    }
    double b[3] = {n[0][3] / n[0][0], n[1][3] / n[1][1] / 1.0e3, n[2][3] / n[2][2] / 1.0e3};
    double behind = 0.0;
    for (const auto& cell : rim) behind = std::max(behind, cell.second[2] - (b[0] + b[1] * cell.second[0] + b[2] * cell.second[1]));
    b[0] += behind;
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(b[i])) return false;
        shape->B[i] = static_cast<float>(b[i]);
    }
    return true;
}
} // namespace

// At start-up (oot3d_native_a32_window_setup.cpp), with the player's RomFS image: the three shields' shapes from Link's
// own models - the adult's (the Hylian Shield shown under visibility 23, the Mirror Shield under 39) and the child's
// (the Deku Shield under 5). One the files do not give is left unmade, said in the log, and judged by the guard quad.
//   TRIAEVUM_VR_SHIELD_SHAPES=0         none made (tests: the guard quad for all)
//   TRIAEVUM_VR_SHIELD_SHAPE_TRACE=1    each shape's outline and quadric printed (to compare two builds' shapes)
void BuildVrShieldShapes(const std::filesystem::path& romfs, uint64_t offset, uint64_t size) {
    struct Source {
        int Kind;
        const char* Name;
        const char* Archive[2];
        const char* Model;
        uint32_t Visibility;
    };
    static constexpr Source kSources[3] = {{1, "the Deku Shield", {"zelda_link_child_new.zar", "zelda_link_child_ultra.zar"}, "childlink_v2.cmb", 5U},
                                           {2, "the Hylian Shield", {"zelda_link_boy_new.zar", "zelda_link_boy_ultra.zar"}, "link_v2.cmb", 23U},
                                           {3, "the Mirror Shield", {"zelda_link_boy_new.zar", "zelda_link_boy_ultra.zar"}, "link_v2.cmb", 39U}};
    // Each picture's hands kept to the hold (ShieldLateHandsFilter); the fake hands' test motions on its late grips too
    Fast::Vr::SetLateHandsFilter(ShieldLateHandsFilter);
    Fast::Vr::SetLateGripFilter(SteadyLateGrip);
    Fast::Vr::SetFakeHandTest(FakeSwordHandTest);
    if (const char* off = std::getenv("TRIAEVUM_VR_SHIELD_SHAPES"); off != nullptr && off[0] == '0') {
        std::fprintf(stderr, "TRIAEVUM_VR shield shapes: none made (TRIAEVUM_VR_SHIELD_SHAPES=0): the sword is judged by the game's guard quad\n");
        return;
    }
    const bool trace = std::getenv("TRIAEVUM_VR_SHIELD_SHAPE_TRACE") != nullptr;
    std::map<std::string, std::vector<uint8_t>> archives;
    for (const auto& source : kSources) {
        bool made = false;
        std::string why = "its model's file is not in the game image";
        for (const char* name : source.Archive) {
            if (made) break;
            auto found = archives.find(name);
            if (found == archives.end())
                found = archives.emplace(name, Oot3dNativeGame::ReadOot3dRomFsFile(romfs, offset, size, "actor", name)).first;
            if (found->second.empty()) continue;
            std::vector<std::array<float, 3>> corners;
            ShieldShape shape;
            float mean = 0.0F, worst = 0.0F;
            if (!ShieldTriangles(found->second, source.Model, source.Visibility, &corners)) {
                why = "its mesh was not found in the model";
                continue;
            }
            if (!FitShieldShape(corners, &shape, &mean, &worst)) {
                why = "its mesh gave no shape";
                continue;
            }
            gShieldShapes[source.Kind - 1] = shape;
            gShieldShapeReady[source.Kind - 1].store(true);
            made = true;
            // Its depth, front to back: in the middle of the outline and at its corners (units).
            float middle[2] = {}, rimLeast = 1.0e30F, rimMost = -1.0e30F;
            const auto depth = [&](float x, float y) {
                const float* q = shape.Q;
                return (shape.B[0] + shape.B[1] * x + shape.B[2] * y) - (q[0] + q[1] * x + q[2] * y + q[3] * x * x + q[4] * y * y + q[5] * x * y);
            };
            for (int i = 0; i < shape.Count; ++i) {
                middle[0] += shape.Outline[i][0] / static_cast<float>(shape.Count), middle[1] += shape.Outline[i][1] / static_cast<float>(shape.Count);
                rimLeast = std::min(rimLeast, depth(shape.Outline[i][0], shape.Outline[i][1]));
                rimMost = std::max(rimMost, depth(shape.Outline[i][0], shape.Outline[i][1]));
            }
            std::fprintf(stderr, "TRIAEVUM_VR shield shapes: %s from %s (%zu triangles): an outline of %d points, its front fitted to %.2f units on average, %.2f at worst; "
                                 "front to back %.2f units in the middle, %.2f to %.2f at the rim\n",
                         source.Name, name, corners.size() / 3U, shape.Count, mean / 100.0F, worst / 100.0F, depth(middle[0], middle[1]) / 100.0F,
                         rimLeast / 100.0F, rimMost / 100.0F);
            if (trace) {
                std::string outline;
                char text[64];
                for (int i = 0; i < shape.Count; ++i) {
                    std::snprintf(text, sizeof text, "%s%.0f,%.0f", i == 0 ? "" : " ", shape.Outline[i][0], shape.Outline[i][1]);
                    outline += text;
                }
                std::fprintf(stderr, "TRIAEVUM_VR shield shape %d: quadric %.6g %.6g %.6g %.6g %.6g %.6g back %.6g %.6g %.6g outline %s\n", source.Kind,
                             shape.Q[0], shape.Q[1], shape.Q[2], shape.Q[3], shape.Q[4], shape.Q[5], shape.B[0], shape.B[1], shape.B[2], outline.c_str());
            }
        }
        if (!made)
            std::fprintf(stderr, "TRIAEVUM_VR shield shapes: %s has none (%s): the sword is judged against the game's guard quad for it\n", source.Name, why.c_str());
    }
}

// At start-up, beside the shields' shapes: each sword's blade (gSwordBlades) from Link's own models - the adult's Master
// Sword (visibility 16), Giant's Knife or Biggoron Sword (37) and broken Giant's Knife (38), the child's Kokiri Sword (2).
// Of the meshes shown under the sword's id that are rigid on the sword hand's bone (16), the one reaching furthest along
// +X is the blade; the furthest the others (the hand, the grip, the guard) reach is where the blade leaves the guard. One
// the files do not give is said in the log; its hit shapes then begin a fifth of the blade out (HeldBladeSpan).
//   TRIAEVUM_VR_SWORD_BLADES=0          none measured (tests)
void BuildVrSwordBlades(const std::filesystem::path& romfs, uint64_t offset, uint64_t size) {
    struct Source {
        int Index;
        const char* Name;
        const char* Archive[2];
        const char* Model;
        uint32_t Visibility;
    };
    static constexpr Source kSources[4] = {{0, "the Master Sword", {"zelda_link_boy_new.zar", "zelda_link_boy_ultra.zar"}, "link_v2.cmb", 16U},
                                           {1, "the Kokiri Sword", {"zelda_link_child_new.zar", "zelda_link_child_ultra.zar"}, "childlink_v2.cmb", 2U},
                                           {2, "the Biggoron Sword", {"zelda_link_boy_new.zar", "zelda_link_boy_ultra.zar"}, "link_v2.cmb", 37U},
                                           {3, "the broken Giant's Knife", {"zelda_link_boy_new.zar", "zelda_link_boy_ultra.zar"}, "link_v2.cmb", 38U}};
    if (const char* off = std::getenv("TRIAEVUM_VR_SWORD_BLADES"); off != nullptr && off[0] == '0') {
        std::fprintf(stderr, "TRIAEVUM_VR sword blades: none measured (TRIAEVUM_VR_SWORD_BLADES=0): hit shapes begin a fifth of the blade out\n");
        return;
    }
    std::map<std::string, std::vector<uint8_t>> archives;
    for (const auto& source : kSources) {
        bool made = false;
        std::string why = "its model's file is not in the game image";
        for (const char* name : source.Archive) {
            if (made) break;
            auto found = archives.find(name);
            if (found == archives.end())
                found = archives.emplace(name, Oot3dNativeGame::ReadOot3dRomFsFile(romfs, offset, size, "actor", name)).first;
            if (found->second.empty()) continue;
            std::vector<std::array<float, 3>> corners;
            std::vector<size_t> ends;
            if (!ShieldTriangles(found->second, source.Model, source.Visibility, &corners, 16U, &ends) || ends.size() < 2U) {
                why = "its meshes were not found in the model";
                continue;
            }
            // Each mesh's reach along x; the blade is the one reaching furthest.
            std::vector<std::pair<float, float>> reach;   // least, most
            size_t from = 0U;
            for (const size_t end : ends) {
                float low = std::numeric_limits<float>::infinity(), high = -low;
                for (size_t i = from; i < end; ++i) low = std::min(low, corners[i][0]), high = std::max(high, corners[i][0]);
                reach.emplace_back(low, high);
                from = end;
            }
            size_t bladeMesh = 0U;
            for (size_t i = 1; i < reach.size(); ++i)
                if (reach[i].second > reach[bladeMesh].second) bladeMesh = i;
            float hilt = -std::numeric_limits<float>::infinity();
            for (size_t i = 0; i < reach.size(); ++i)
                if (i != bladeMesh) hilt = std::max(hilt, reach[i].second);
            const float tip = reach[bladeMesh].second;
            const float start = std::clamp(hilt, reach[bladeMesh].first, tip);
            if (!std::isfinite(start) || !std::isfinite(tip) || tip - start < 200.0F) {
                why = "its meshes gave no blade";
                continue;
            }
            gSwordBlades[source.Index] = {start, tip};
            gSwordBladeReady[source.Index].store(true);
            made = true;
            std::fprintf(stderr, "TRIAEVUM_VR sword blades: %s from %s (%zu meshes on the hand): the blade from x %.0f (past the guard) to %.0f\n",
                         source.Name, name, reach.size(), start, tip);
        }
        if (!made)
            std::fprintf(stderr, "TRIAEVUM_VR sword blades: %s not measured (%s): its hit shapes begin a fifth of the blade out\n", source.Name, why.c_str());
    }
}

struct ShieldBody {
    const ShieldShape* Shape = nullptr;
    float M[12], Inverse[12];
    float Scale = 1.0F;                    // World units for one model unit
    float Low[2], High[2];                 // The outline's bounds
    float Winding = 1.0F;
};
// A shield's body from its bone's matrix (model units to the world) and its kind (1 to 3).
bool ShieldBodyFrom(const float* m, uint8_t kind, ShieldBody* b) {
    if (kind < 1U || kind > 3U || !gShieldShapeReady[kind - 1U].load()) return false;
    b->Shape = &gShieldShapes[kind - 1U];
    for (int i = 0; i < 12; ++i) b->M[i] = m[i];
    if (!Inverse34(b->M, b->Inverse)) return false;
    b->Scale = std::sqrt(b->M[2] * b->M[2] + b->M[6] * b->M[6] + b->M[10] * b->M[10]);
    if (!(b->Scale > 1.0e-6F)) return false;
    b->Low[0] = b->Low[1] = 1.0e30F, b->High[0] = b->High[1] = -1.0e30F;
    float area = 0.0F;
    for (int i = 0; i < b->Shape->Count; ++i) {
        const float* p = b->Shape->Outline[i];
        const float* q = b->Shape->Outline[(i + 1) % b->Shape->Count];
        for (int axis = 0; axis < 2; ++axis) b->Low[axis] = std::min(b->Low[axis], p[axis]), b->High[axis] = std::max(b->High[axis], p[axis]);
        area += p[0] * q[1] - q[0] * p[1];
    }
    b->Winding = area >= 0.0F ? 1.0F : -1.0F;
    return true;
}
bool ShieldBodyNow(ShieldBody* b) {
    if (!gShieldQuadValid || gShieldPlacedAt < 0.0 || Now() - gShieldPlacedAt > 0.25 || gShieldBoneKind < 1U || gShieldBoneKind > 3U ||
        (gShieldBoneChild && gShieldBoneKind != 1U))
        return false;
    if (!gShieldShapeReady[gShieldBoneKind - 1U].load()) {
        static bool told[3] = {};
        if (!told[gShieldBoneKind - 1U]) {
            told[gShieldBoneKind - 1U] = true;
            std::fprintf(stderr, "TRIAEVUM_VR the shield in the hand (kind %u) has no shape of its own: the sword is judged against the game's guard quad\n",
                         static_cast<unsigned>(gShieldBoneKind));
        }
        return false;
    }
    return ShieldBodyFrom(gShieldBone, gShieldBoneKind, b);
}
// How far a point (the bone's x, y) is inside the shield's outline, model units (less than 0 outside it).
float ShieldInside(const ShieldBody& body, float x, float y) {
    const auto& shape = *body.Shape;
    float inside = 1.0e30F;
    for (int i = 0; i < shape.Count; ++i) {
        const float* p0 = shape.Outline[i];
        const float* p1 = shape.Outline[(i + 1) % shape.Count];
        const float ex = p1[0] - p0[0], ey = p1[1] - p0[1], length = std::sqrt(ex * ex + ey * ey);
        if (length > 1.0e-6F) inside = std::min(inside, (ex * (y - p0[1]) - ey * (x - p0[0])) * body.Winding / length);
    }
    return inside;
}
// The shield's front and back at a point (the bone's x, y; beside the shield they are carried on level from its edge).
float ShieldFrontZ(const ShieldBody& body, float x, float y) {
    const float* q = body.Shape->Q;
    x = std::clamp(x, body.Low[0], body.High[0]), y = std::clamp(y, body.Low[1], body.High[1]);
    return q[0] + q[1] * x + q[2] * y + q[3] * x * x + q[4] * y * y + q[5] * x * y;
}
thread_local bool tShieldMeasuring = false;   // The crossing checks: always the whole shield
float ShieldBackZ(const ShieldBody& body, float x, float y) {
    const float* b = body.Shape->B;
    const float front = ShieldFrontZ(body, x, y);
    if (!ShieldHoldRulesNow().Solid && !tShieldMeasuring) return front;
    x = std::clamp(x, body.Low[0], body.High[0]), y = std::clamp(y, body.Low[1], body.High[1]);
    return std::max(front, b[0] + b[1] * x + b[2] * y);
}
// The facing of the shield's front (back: false) or back (true) there, towards its back, in the world (unit).
void ShieldFacing(const ShieldBody& body, float x, float y, bool back, float out[3]) {
    const float* q = body.Shape->Q;
    const float* b = body.Shape->B;
    x = std::clamp(x, body.Low[0], body.High[0]), y = std::clamp(y, body.Low[1], body.High[1]);
    const float n[3] = {back ? -b[1] : -(q[1] + 2.0F * q[3] * x + q[5] * y), back ? -b[2] : -(q[2] + 2.0F * q[4] * y + q[5] * x), 1.0F};
    float world[3];
    for (int r = 0; r < 3; ++r) world[r] = body.M[r * 4 + 0] * n[0] + body.M[r * 4 + 1] * n[1] + body.M[r * 4 + 2] * n[2];
    const float length = std::sqrt(Dot3(world, world));
    for (int r = 0; r < 3; ++r) out[r] = length > 1.0e-9F ? world[r] / length : 0.0F;
}
// One point of the sword's line against the shield.
struct ShieldPoint {
    bool In = false;            // Over the shield: inside its outline, seen along the bone's z (`rim` wider)
    float Inside = 0.0F;        // How far inside the outline (model units; less than 0 outside it)
    float X = 0.0F, Y = 0.0F;   // In the bone's x and y (model units)
    float Front = 0.0F;         // How far behind the front (world units; less than 0 in front of it)
    float Back = 0.0F;          // How far behind the back (less than 0: in front of it)
    float At[3] = {};           // In the world
    float Middle() const { return 0.5F * (Front + Back); }   // Less than 0: on the front's side of the shield's level
};
constexpr int kShieldSteps = 48;
using ShieldLine = std::array<ShieldPoint, kShieldSteps + 1>;
// The sword's line a -> b, shifted by `o`, at 49 points.
void ShieldSampleLine(const ShieldBody& body, const float* a, const float* b, const float* o, float rim, ShieldLine* out) {
    const float rimModel = rim / body.Scale;
    for (int step = 0; step <= kShieldSteps; ++step) {
        auto& point = (*out)[step];
        const float t = static_cast<float>(step) / static_cast<float>(kShieldSteps);
        for (int axis = 0; axis < 3; ++axis) point.At[axis] = a[axis] + (b[axis] - a[axis]) * t + o[axis];
        float l[3];
        for (int r = 0; r < 3; ++r)
            l[r] = body.Inverse[r * 4 + 0] * point.At[0] + body.Inverse[r * 4 + 1] * point.At[1] + body.Inverse[r * 4 + 2] * point.At[2] + body.Inverse[r * 4 + 3];
        point.X = l[0], point.Y = l[1];
        point.Inside = ShieldInside(body, l[0], l[1]);
        point.In = point.Inside >= -rimModel;
        point.Front = (l[2] - ShieldFrontZ(body, l[0], l[1])) * body.Scale;
        point.Back = (l[2] - ShieldBackZ(body, l[0], l[1])) * body.Scale;
    }
}
// Over the shield, the furthest any of the line is on the wrong side for `side` (-1 kept before the front, +1 behind the
// back), plus the margin: above 0, that far it must be shifted. `at`: which point (-1: none of it over the shield).
float ShieldFaceDepth(const ShieldLine& line, float side, float margin, int* at) {
    float depth = -1.0e30F;
    *at = -1;
    for (int i = 0; i <= kShieldSteps; ++i) {
        if (!line[i].In) continue;
        const float d = side < 0.0F ? line[i].Front + margin : margin - line[i].Back;
        if (d > depth) depth = d, *at = i;
    }
    return depth;
}
// Through the shield: some of the line over the shield is inside it (between its front and back), or the line passes
// from one side of it to the other between two points over it.
bool ShieldLineThrough(const ShieldLine& line) {
    for (int i = 0; i <= kShieldSteps; ++i) {
        if (!line[i].In) continue;
        if (line[i].Front > 0.0F && line[i].Back < 0.0F) return true;
        if (i > 0 && line[i - 1].In && (line[i - 1].Middle() < 0.0F) != (line[i].Middle() < 0.0F)) return true;
    }
    return false;
}
// Where the line passes the shield's level (half way between its front and back): its first change of side, put
// between those two points. With none, the point nearest that level. True if it passes it.
bool ShieldLineLevel(const ShieldLine& line, float xy[2], float world[3]) {
    for (int i = 1; i <= kShieldSteps; ++i) {
        const float m0 = line[i - 1].Middle(), m1 = line[i].Middle();
        if ((m0 < 0.0F) == (m1 < 0.0F)) continue;
        const float f = m0 / (m0 - m1);
        xy[0] = line[i - 1].X + (line[i].X - line[i - 1].X) * f, xy[1] = line[i - 1].Y + (line[i].Y - line[i - 1].Y) * f;
        for (int axis = 0; axis < 3; ++axis) world[axis] = line[i - 1].At[axis] + (line[i].At[axis] - line[i - 1].At[axis]) * f;
        return true;
    }
    int nearest = 0;
    for (int i = 1; i <= kShieldSteps; ++i)
        if (std::fabs(line[i].Middle()) < std::fabs(line[nearest].Middle())) nearest = i;
    xy[0] = line[nearest].X, xy[1] = line[nearest].Y;
    for (int axis = 0; axis < 3; ++axis) world[axis] = line[nearest].At[axis];
    return false;
}
float ShieldMargin(float units) { return ShieldHoldRulesNow().MarginCm * 0.01F * units; }
// Held beside the rim: the shift across the shield's face (in its bone's x and y) that puts the place where the sword
// passes the shield's level outside the outline by the margin, on the way towards `from` (where it last passed beside
// the shield). The point moved out is where it passes that level if that is over the shield, else the point of it
// furthest inside the outline that is inside the shield. Its surface is curved: a few rounds, along the same way.
// `level`, `at`, `normal`: where it then passes the level (bone x, y; the world) and the way it was pushed (the world).
bool ShieldRimShift(const ShieldBody& body, const float* grip, const float* tip, float margin, const float from[2], float push[3], float level[2],
                    float at[3], float normal[3]) {
    const auto& shape = *body.Shape;
    const float marginModel = margin / body.Scale;
    push[0] = push[1] = push[2] = 0.0F;
    float way[2] = {};
    bool haveWay = false;
    for (int round = 0; round < 6; ++round) {
        ShieldLine line;
        ShieldSampleLine(body, grip, tip, push, 0.0F, &line);
        float c[2], world[3];
        const bool passes = ShieldLineLevel(line, c, world);
        if (!passes || ShieldInside(body, c[0], c[1]) <= -marginModel) {
            int deepest = -1;
            for (int i = 0; i <= kShieldSteps; ++i)
                if (line[i].In && line[i].Front > 0.0F && line[i].Back < 0.0F && (deepest < 0 || line[i].Inside > line[deepest].Inside)) deepest = i;
            if (deepest < 0) break;   // Clear
            c[0] = line[deepest].X, c[1] = line[deepest].Y;
        }
        const float inside = ShieldInside(body, c[0], c[1]);
        if (inside <= -marginModel) break;
        if (!haveWay) {
            way[0] = from[0] - c[0], way[1] = from[1] - c[1];
            float length = std::sqrt(way[0] * way[0] + way[1] * way[1]);
            if (length < 1.0F) {
                // No way known: out over the nearest edge
                float best = 1.0e30F;
                for (int i = 0; i < shape.Count; ++i) {
                    const float* p0 = shape.Outline[i];
                    const float* p1 = shape.Outline[(i + 1) % shape.Count];
                    const float ex = p1[0] - p0[0], ey = p1[1] - p0[1], edge = std::sqrt(ex * ex + ey * ey);
                    if (edge < 1.0e-6F) continue;
                    const float d = (ex * (c[1] - p0[1]) - ey * (c[0] - p0[0])) * body.Winding / edge;
                    if (d < best) best = d, way[0] = ey * body.Winding / edge, way[1] = -ex * body.Winding / edge;
                }
                length = std::sqrt(way[0] * way[0] + way[1] * way[1]);
            }
            if (length < 1.0e-6F) return false;
            way[0] /= length, way[1] /= length;
            haveWay = true;
        }
        // Along `way` from c, the first edge it leaves by the margin.
        float exit = 1.0e30F;
        for (int i = 0; i < shape.Count; ++i) {
            const float* p0 = shape.Outline[i];
            const float* p1 = shape.Outline[(i + 1) % shape.Count];
            const float ex = p1[0] - p0[0], ey = p1[1] - p0[1], edge = std::sqrt(ex * ex + ey * ey);
            if (edge < 1.0e-6F) continue;
            const float outward = (ey * way[0] - ex * way[1]) * body.Winding / edge;
            if (outward <= 1.0e-6F) continue;
            const float d = (ex * (c[1] - p0[1]) - ey * (c[0] - p0[0])) * body.Winding / edge;
            exit = std::min(exit, (d + marginModel) / outward);
        }
        if (!(exit < 1.0e29F)) return false;
        exit = std::max(0.0F, exit) + 0.02F * marginModel + 0.5F;
        for (int r = 0; r < 3; ++r) push[r] += (body.M[r * 4 + 0] * way[0] + body.M[r * 4 + 1] * way[1]) * exit;
    }
    ShieldLine line;
    ShieldSampleLine(body, grip, tip, push, 0.0F, &line);
    (void)ShieldLineLevel(line, level, at);
    float world[3];
    for (int r = 0; r < 3; ++r) world[r] = body.M[r * 4 + 0] * way[0] + body.M[r * 4 + 1] * way[1];
    const float length = std::sqrt(Dot3(world, world));
    for (int r = 0; r < 3; ++r) normal[r] = length > 1.0e-9F ? world[r] / length : 0.0F;
    return haveWay && !ShieldLineThrough(line);
}
// Each solve, with the controller's sword (hand to tip): the meeting begun, kept or ended. True while the sword is held
// at the shield: `push` is then the shift that keeps it out of it, `at` and `normal` where and which way it faces the
// sword.
bool ShieldHoldSolve(const ShieldBody& body, const float* grip, const float* tip, float units, float push[3], float at[3], float normal[3]) {
    auto& h = gShieldHold;
    push[0] = push[1] = push[2] = 0.0F;
    const float zero[3] = {};
    const float margin = ShieldMargin(units);
    const double now = Now();
    ShieldLine line;
    ShieldSampleLine(body, grip, tip, zero, 0.0F, &line);
    const bool through = ShieldLineThrough(line);
    float level[2], levelAt[3];
    const bool passes = ShieldLineLevel(line, level, levelAt);
    if (!h.Active && through) {
        // Met: kept on the side it came from, or - if it came across the shield's level beside it, the blade past the
        // rim - kept beside the rim.
        h.Active = true;
        h.Since = now, h.Deepest = 0.0F;
        h.Rim = h.PrevKnown && !h.PrevUniform;
        if (h.Rim && !ShieldHoldRulesNow().Solid) {
            h.Active = false;   // Not solid: left to the crossing test
        } else if (h.Rim) {
            h.RimFrom[0] = h.PrevCross[0], h.RimFrom[1] = h.PrevCross[1];
            Trace("TRIAEVUM_VR the sword met the shield in the other hand (kind %u) over its rim: kept beside the rim\n",
                  static_cast<unsigned>(gShieldBoneKind));
        } else {
            h.Side = h.PrevKnown ? h.PrevSide : (line[0].Middle() < 0.0F ? -1.0F : 1.0F);
            int deepest = -1;
            const float depth = ShieldFaceDepth(line, h.Side, 0.0F, &deepest);
            Trace("TRIAEVUM_VR the sword met the shield in the other hand (kind %u): kept on its %s (the sword now %.1f cm into it)\n",
                  static_cast<unsigned>(gShieldBoneKind), h.Side < 0.0F ? "front" : "back", std::max(0.0F, depth) / units * 100.0F);
        }
    }
    bool held = false;
    if (h.Active && !h.Rim) {
        ShieldLine wide;
        ShieldSampleLine(body, grip, tip, zero, 0.02F * units, &wide);
        int deepest = -1;
        const float depth = ShieldFaceDepth(wide, h.Side, margin, &deepest);
        if (deepest >= 0 && depth > 0.0F) {
            held = true;
            h.Deepest = std::max(h.Deepest, depth);
            // Straight out along the bone's z: the front and back are heights over x and y, so the shift moves every
            // point's distance from them by exactly that much.
            for (int r = 0; r < 3; ++r) push[r] = h.Side * body.M[r * 4 + 2] / body.Scale * depth;
            float facing[3];
            ShieldFacing(body, wide[deepest].X, wide[deepest].Y, h.Side > 0.0F, facing);
            for (int r = 0; r < 3; ++r) at[r] = wide[deepest].At[r] + push[r], normal[r] = facing[r] * h.Side;
        } else {
            h.Active = false;
            Trace("TRIAEVUM_VR the sword is clear of the shield again (%s) after %.2f s: the controller's blade was at most %.1f cm into it%s\n",
                  deepest < 0 ? "past its rim" : "back on its side", now - h.Since, std::max(0.0F, h.Deepest - margin) / units * 100.0F,
                  ShieldHoldRulesNow().Apply ? ", the drawn sword never" : " (the old rule: not held)");
        }
    } else if (h.Active) {
        float shifted[2] = {}, shiftedAt[3] = {}, way[3] = {};
        if (!through) {
            h.Active = false;
            Trace("TRIAEVUM_VR the sword is clear of the shield's rim again after %.2f s: the controller's blade was kept up to %.1f cm across%s\n",
                  now - h.Since, h.Deepest / units * 100.0F, ShieldHoldRulesNow().Apply ? ", the drawn sword never through" : " (the old rule: not held)");
        } else if (ShieldRimShift(body, grip, tip, margin, h.RimFrom, push, shifted, shiftedAt, way)) {
            held = true;
            h.RimFrom[0] = shifted[0], h.RimFrom[1] = shifted[1];
            h.Deepest = std::max(h.Deepest, std::sqrt(Dot3(push, push)));
            for (int r = 0; r < 3; ++r) at[r] = shiftedAt[r], normal[r] = way[r];
        }
    }
    // The frame's line, for the next meeting: all of it on one side of the shield's level, or where it passed it.
    float lowest = 1.0e30F, highest = -1.0e30F;
    for (const auto& point : line) lowest = std::min(lowest, point.Middle()), highest = std::max(highest, point.Middle());
    h.PrevKnown = true;
    h.PrevUniform = lowest > 0.0F || highest < 0.0F;
    h.PrevSide = lowest > 0.0F ? 1.0F : -1.0F;
    if (passes) h.PrevCross[0] = level[0], h.PrevCross[1] = level[1];
    return held;
}
bool VrShieldHoldActive() { return gShieldHold.Active; }
bool VrDrawnSwordOutOfShield(const float* hand, const float* shieldBone, float extra[3]) {
    extra[0] = extra[1] = extra[2] = 0.0F;
    const auto& h = gShieldHold;
    if (!ShieldHoldRulesNow().Apply || !ShieldHoldRulesNow().Solid || gHeldAction < 3U || gHeldAction > 5U ||
        (gShieldBoneChild && gShieldBoneKind != 1U))
        return false;
    ShieldBody body;
    if (!ShieldBodyFrom(shieldBone, gShieldBoneKind, &body)) return false;
    const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
    // Half the solve's margin: the solve's own place is left alone, only what the hands' move since then would put
    // into the shield is moved out.
    const float margin = 0.5F * ShieldMargin(units);
    const float length = gHeldAction == 3U ? 4000.0F : gHeldAction == 5U ? 5500.0F : 3000.0F;
    float a[3], b[3];
    for (int r = 0; r < 3; ++r) {
        a[r] = hand[r * 4 + 1] * 230.0F + hand[r * 4 + 3];
        b[r] = hand[r * 4 + 0] * length + a[r];
    }
    const float zero[3] = {};
    ShieldLine line;
    ShieldSampleLine(body, a, b, zero, 0.0F, &line);
    bool onSide = false;
    float side = 1.0F;
    if (h.Active) {
        onSide = !h.Rim, side = h.Side;
    } else {
        // Not met yet in the solve: met as it would be
        if (!ShieldLineThrough(line)) return false;
        onSide = !h.PrevKnown || h.PrevUniform;
        side = h.PrevKnown ? h.PrevSide : (line[0].Middle() < 0.0F ? -1.0F : 1.0F);
    }
    if (onSide) {
        ShieldLine wide;
        ShieldSampleLine(body, a, b, zero, 0.02F * units, &wide);
        int deepest = -1;
        const float depth = ShieldFaceDepth(wide, side, margin, &deepest);
        if (deepest < 0 || depth <= 0.0F) return false;
        for (int r = 0; r < 3; ++r) extra[r] = side * body.M[r * 4 + 2] / body.Scale * depth;
        return true;
    }
    if (!ShieldLineThrough(line)) return false;
    float level[2], at[3], normal[3];
    if (!ShieldRimShift(body, a, b, margin, h.Active ? h.RimFrom : h.PrevCross, extra, level, at, normal)) {
        extra[0] = extra[1] = extra[2] = 0.0F;
        return false;
    }
    return true;
}
// Each picture re-poses the hands to where the controllers are as it is drawn (late hands): on the Quest that is about
// 120 ms after the game frame whose solve kept the sword off the shield. Re-posed on its own, the shield moves into a
// sword held still at the solve's place, and a sword in free air is drawn where the solve has not yet seen it - through
// the shield until the next frame's solve catches up. So the hold is applied again to each picture's hands: the sword
// as the controller has it now, against the shield as drawn now, kept on the side (or beside the rim) the frame's
// solve had it, and the sword hand's motion for that picture set to put it there. The frame's data is
// DrawnHands::Pair (FillShieldPair); the filter runs on the render thread (Fast::Vr::SetLateHandsFilter).
//   TRIAEVUM_VR_SHIELD_LATE=0     no filter (tests: the pictures' crossings are still counted, not mended)
//   TRIAEVUM_VR_SHIELD_CROSS_LOG=1  each picture's sword and shield as drawn are checked: crossings logged
namespace ShieldPair {
constexpr int kSword = 0, kShield = 12, kShift = 24, kKind = 27, kAction = 28, kState = 29, kSide = 30, kRimFrom = 31,
              kPrevKnown = 33, kPrevUniform = 34, kPrevSide = 35, kPrevCross = 36, kShiftLate = 38;
}
void FillShieldPair(Fast::Vr::DrawnHands* frame) {
    using namespace ShieldPair;
    auto& pair = frame->Pair;
    pair = {};
    const auto& h = gShieldHold;
    if (!ShieldHoldRulesNow().Apply || !gHoldingHandValid || gHeldAction < 3U || gHeldAction > 5U || !gCombat.ShieldInHand ||
        gShieldPlacedAt < 0.0 || Now() - gShieldPlacedAt > 0.03 || gShieldBoneKind < 1U || gShieldBoneKind > 3U ||
        (gShieldBoneChild && gShieldBoneKind != 1U) || !gShieldShapeReady[gShieldBoneKind - 1U].load())
        return;
    // The game camera's view (x right, y up, z back, from the eye), as the frame's draws have it (MarkVrHandDraws)
    float f[3] = {frame->At[0] - frame->Eye[0], frame->At[1] - frame->Eye[1], frame->At[2] - frame->Eye[2]};
    const float* up = frame->Up;
    float r[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]};
    const float fl = std::sqrt(Dot3(f, f)), rl = std::sqrt(Dot3(r, r));
    if (!(fl > 1.0e-6F) || !(rl > 1.0e-6F)) return;
    for (int i = 0; i < 3; ++i) f[i] /= fl, r[i] /= rl;
    const float u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
    const float* rows[3] = {r, u, f};
    const float sign[3] = {1.0F, 1.0F, -1.0F};
    const auto toView = [&](const float* w, float* v) {
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 3; ++column)
                v[row * 4 + column] = sign[row] * (rows[row][0] * w[column] + rows[row][1] * w[4 + column] + rows[row][2] * w[8 + column]);
            const float d[3] = {w[3] - frame->Eye[0], w[7] - frame->Eye[1], w[11] - frame->Eye[2]};
            v[row * 4 + 3] = sign[row] * Dot3(rows[row], d);
        }
    };
    toView(gHoldingHand, pair.Data + kSword);
    toView(gShieldBone, pair.Data + kShield);
    for (int row = 0; row < 3; ++row) pair.Data[kShift + row] = sign[row] * Dot3(rows[row], gSwordShiftNow);
    pair.Data[kKind] = static_cast<float>(gShieldBoneKind);
    pair.Data[kAction] = static_cast<float>(gHeldAction);
    pair.Data[kState] = h.Active ? (h.Rim ? 2.0F : 1.0F) : 0.0F;
    pair.Data[kSide] = h.Side;
    pair.Data[kRimFrom] = h.RimFrom[0], pair.Data[kRimFrom + 1] = h.RimFrom[1];
    pair.Data[kPrevKnown] = h.PrevKnown ? 1.0F : 0.0F;
    pair.Data[kPrevUniform] = h.PrevUniform ? 1.0F : 0.0F;
    pair.Data[kPrevSide] = h.PrevSide;
    pair.Data[kPrevCross] = h.PrevCross[0], pair.Data[kPrevCross + 1] = h.PrevCross[1];
    pair.Data[kShiftLate] = gSwordShiftLate ? 1.0F : 0.0F;
    pair.Valid = true;
}
// The sword's line (hand to tip) of a sword hand bone, its blade `length` model units along the bone's x.
void SwordLineOf(const float* hand, float length, float a[3], float b[3]) {
    for (int r = 0; r < 3; ++r) {
        a[r] = hand[r * 4 + 1] * 230.0F + hand[r * 4 + 3];
        b[r] = hand[r * 4 + 0] * length + a[r];
    }
}
// How far the sword's line is inside the shield (0: clear of it), world units.
float SwordInShield(const ShieldBody& body, const float* a, const float* b) {
    struct Measuring {
        Measuring() { tShieldMeasuring = true; }
        ~Measuring() { tShieldMeasuring = false; }
    } measuring;
    const float zero[3] = {};
    ShieldLine line;
    ShieldSampleLine(body, a, b, zero, 0.0F, &line);
    if (!ShieldLineThrough(line)) return 0.0F;
    float inside = 0.0F;
    for (const auto& point : line)
        if (point.In) inside = std::max(inside, std::min(point.Front, -point.Back));
    return std::max(inside, 0.001F);
}
void ShieldLateHandsFilter(const Fast::Vr::AppliedView& view, float motion[2][12], bool valid[2]) {
    using namespace ShieldPair;
    const int mode = ShieldLateOn() ? 1 : 0;
    static const bool crossLog = [] {
        const char* v = std::getenv("TRIAEVUM_VR_SHIELD_CROSS_LOG");
        return v != nullptr && v[0] != '0';
    }();
    if (!view.Pair.Valid) return;
    const float* d = view.Pair.Data;
    const uint8_t kind = static_cast<uint8_t>(d[kKind]);
    const uint8_t action = static_cast<uint8_t>(d[kAction]);
    const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
    const float length = action == 3U ? 4000.0F : action == 5U ? 5500.0F : 3000.0F;
    const float identity[12] = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F};
    const float* m0 = valid[0] ? motion[0] : identity;
    const float* m1 = valid[1] ? motion[1] : identity;
    // The shield as this picture draws it
    float shieldNow[12];
    Multiply34(m1, d + kShield, shieldNow);
    ShieldBody body;
    if (!ShieldBodyFrom(shieldNow, kind, &body)) return;
    // The sword as this picture would draw it, and the controller's own (the frame's shift taken off: it is worked out
    // again here)
    float swordDrawn[12], swordOwn[12];
    Multiply34(m0, d + kSword, swordDrawn);
    const bool shiftLate = d[kShiftLate] != 0.0F;
    for (int i = 0; i < 12; ++i) swordOwn[i] = swordDrawn[i];
    if (shiftLate)
        for (int r = 0; r < 3; ++r) swordOwn[r * 4 + 3] -= d[kShift + r];
    float a[3], b[3];
    SwordLineOf(swordOwn, length, a, b);
    const float margin = ShieldMargin(units);
    const float zero[3] = {};
    float push[3] = {};
    ShieldLine line;
    ShieldSampleLine(body, a, b, zero, 0.0F, &line);
    const int state = static_cast<int>(d[kState]);
    const bool through = ShieldLineThrough(line);
    bool rim = state == 2, onSide = state == 1;
    float side = d[kSide];
    float from[2] = {d[kRimFrom], d[kRimFrom + 1]};
    if (state == 0 && through) {
        // Met in this picture: as the solve would meet it, from where the frame had it
        if (d[kPrevKnown] != 0.0F && d[kPrevUniform] == 0.0F) rim = true, from[0] = d[kPrevCross], from[1] = d[kPrevCross + 1];
        else onSide = true, side = d[kPrevKnown] != 0.0F ? d[kPrevSide] : (line[0].Middle() < 0.0F ? -1.0F : 1.0F);
    }
    bool moved = false;
    if (onSide) {
        ShieldLine wide;
        ShieldSampleLine(body, a, b, zero, 0.02F * units, &wide);
        int deepest = -1;
        const float depth = ShieldFaceDepth(wide, side, margin, &deepest);
        if (deepest >= 0 && depth > 0.0F) {
            for (int r = 0; r < 3; ++r) push[r] = side * body.M[r * 4 + 2] / body.Scale * depth;
            moved = true;
        }
    } else if (rim && through) {
        float level[2], at[3], normal[3];
        moved = ShieldRimShift(body, a, b, margin, from, push, level, at, normal);
        if (!moved) push[0] = push[1] = push[2] = 0.0F;
    }
    // What is drawn: the controller's own sword plus this picture's push (or as worked out, the filter off)
    float shift[3];
    for (int r = 0; r < 3; ++r) shift[r] = (shiftLate ? -d[kShift + r] : 0.0F) + push[r];
    const float before = crossLog ? [&] {
        float pa[3], pb[3];
        SwordLineOf(swordDrawn, length, pa, pb);
        return SwordInShield(body, pa, pb);
    }() : 0.0F;
    if (mode != 0 && (shiftLate || moved)) {
        if (!valid[0]) {
            for (int i = 0; i < 12; ++i) motion[0][i] = identity[i];
            valid[0] = true;
        }
        for (int r = 0; r < 3; ++r) motion[0][r * 4 + 3] += shift[r];
    }
    if (!crossLog) return;
    // The pictures' count: how many had the sword through the shield as drawn, and how many would have had it
    // without this filter
    float finalHand[12];
    for (int i = 0; i < 12; ++i) finalHand[i] = swordDrawn[i];
    if (mode != 0 && (shiftLate || moved))
        for (int r = 0; r < 3; ++r) finalHand[r * 4 + 3] += shift[r];
    float fa[3], fb[3];
    SwordLineOf(finalHand, length, fa, fb);
    const float after = SwordInShield(body, fa, fb);
    static std::mutex lock;
    static unsigned pictures = 0U, unfiltered = 0U, drawn = 0U, mended = 0U;
    static float worstBefore = 0.0F, worstAfter = 0.0F;
    static double told = -1.0, toldCross = -1.0;
    std::scoped_lock guard(lock);
    ++pictures;
    if (before > 0.0F) ++unfiltered, worstBefore = std::max(worstBefore, before);
    if (after > 0.0F) ++drawn, worstAfter = std::max(worstAfter, after);
    if (mode != 0 && moved) ++mended;
    const double now = Now();
    if (after > 0.0F && now - toldCross > 0.1) {
        toldCross = now;
        Trace("TRIAEVUM_VR shield cross (picture): the sword as drawn is %.1f cm inside the shield as drawn (kind %u, frame %s)\n",
              after / units * 100.0F, static_cast<unsigned>(kind), state == 0 ? "not held" : state == 1 ? "held on a side" : "held at the rim");
    }
    if (now - told > 2.0) {
        told = now;
        Trace("TRIAEVUM_VR shield pictures: %u with the pair, %u with the sword through the shield as drawn (deepest %.1f cm); without the "
              "per-picture hold %u (deepest %.1f cm); %u pushed out\n",
              pictures, drawn, worstAfter / units * 100.0F, unfiltered, worstBefore / units * 100.0F, mended);
        pictures = unfiltered = drawn = mended = 0U, worstBefore = worstAfter = 0.0F;
    }
}
// Tests: the sword hand's scripted motions (TRIAEVUM_VR_TEST_SWORD_HAND) on the render thread's late grips too.
void FakeSwordHandTest(int hand, Fast::Vr::HandSample* sample) {
    if (hand == Fast::Vr::DominantHand()) TestSwordHand(sample);
}
// Tests: TRIAEVUM_VR_SHIELD_CROSS_LOG=1 - the sword as drawn against the shield as drawn, each frame both are placed in
// the hands (RegisterShield keeps the pair): every frame any of the drawn sword (hand to tip) is inside the shield or
// passes through it is logged, with a count every two seconds.
void CheckDrawnSwordAtShield(float units) {
    static const bool on = [] {
        const char* v = std::getenv("TRIAEVUM_VR_SHIELD_CROSS_LOG");
        return v != nullptr && v[0] != '0';
    }();
    static unsigned frames = 0U, through = 0U, held = 0U;
    static double told = -1.0;
    if (!on || gDrawnPairChecked) return;
    gDrawnPairChecked = true;
    tShieldMeasuring = true;
    struct Done {
        ~Done() { tShieldMeasuring = false; }
    } done;
    ShieldBody body;
    if (gHeldAction < 3U || gHeldAction > 5U || !ShieldBodyFrom(gDrawnShieldBone, gDrawnShieldKind, &body)) return;
    const float length = gHeldAction == 3U ? 4000.0F : gHeldAction == 5U ? 5500.0F : 3000.0F;
    float a[3], b[3];
    for (int r = 0; r < 3; ++r) {
        a[r] = gDrawnSwordHand[r * 4 + 1] * 230.0F + gDrawnSwordHand[r * 4 + 3];
        b[r] = gDrawnSwordHand[r * 4 + 0] * length + gDrawnSwordHand[r * 4 + 1] * 230.0F + gDrawnSwordHand[r * 4 + 3];
    }
    const float zero[3] = {};
    ShieldLine line;
    ShieldSampleLine(body, a, b, zero, 0.0F, &line);
    ++frames;
    if (gShieldHold.Active) ++held;
    if (ShieldLineThrough(line)) {
        ++through;
        float inside = 0.0F;
        for (const auto& point : line)
            if (point.In) inside = std::max(inside, std::min(point.Front, -point.Back));
        Trace("TRIAEVUM_VR shield cross: the drawn sword is through the drawn shield (kind %u): %.1f cm inside it%s\n",
              static_cast<unsigned>(gDrawnShieldKind), inside / units * 100.0F, gShieldHold.Active ? (gShieldHold.Rim ? " (held at the rim)" : " (held on a side)") : "");
    }
    if (Now() - told > 2.0) {
        told = Now();
        Trace("TRIAEVUM_VR shield cross: %u drawn frames, %u with the sword through the shield, %u held at it\n", frames, through, held);
    }
}
// Tests (TRIAEVUM_VR_TEST_SWORD_HAND=cross:<way>:<m/s>): the sword hand's sample re-made so the sword's line (its hand
// point and the blade's way) follows a path set in the frame of the shield in the other hand, as last drawn - in its bone's
// model units, about the middle of its outline. The blade keeps the hand's own roll.
bool TestSwordThroughShield(Fast::Vr::HandSample* sample, int way, float speed, double time) {
    ShieldBody body;
    if (gShieldPlacedAt < 0.0 || !ShieldBodyFrom(gShieldBone, gShieldBoneKind, &body)) {
        if (static double told = -1.0; Now() - told > 1.0) {
            told = Now();
            Trace("TRIAEVUM_VR test cross: no shield in the hand to move the sword through (placed %.2f s ago, kind %u)\n",
                  gShieldPlacedAt < 0.0 ? -1.0 : Now() - gShieldPlacedAt, static_cast<unsigned>(gShieldBoneKind));
        }
        return false;
    }
    const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
    const float length = gHeldAction == 3U ? 4000.0F : gHeldAction == 5U ? 5500.0F : 3000.0F;
    const VrBladeGeometry blade = VrSwordBlade(length);
    float d[3], grip[3];
    for (int i = 0; i < 3; ++i) d[i] = blade.Tip[i] - blade.Base[i];
    for (int i = 0; i < 3; ++i) grip[i] = blade.Base[i] - d[i] * (350.0F / (length - 350.0F));
    const float toTip[3] = {blade.Tip[0] - grip[0], blade.Tip[1] - grip[1], blade.Tip[2] - grip[2]};
    const float reach = std::sqrt(Dot3(toTip, toTip)) * units / body.Scale;   // Hand to tip, in the shield's model units
    const float bladeLength = std::sqrt(Dot3(d, d));
    if (!(bladeLength > 1.0e-6F)) return false;
    const float cx = 0.5F * (body.Low[0] + body.High[0]), cy = 0.5F * (body.Low[1] + body.High[1]);
    const float w = body.High[0] - body.Low[0], h = body.High[1] - body.Low[1];
    const float zf = ShieldFrontZ(body, cx, cy), zb = ShieldBackZ(body, cx, cy);
    float dir[3] = {0.0F, 0.0F, -1.0F}, from[3] = {cx, cy, zb + 1.05F * reach}, to[3] = {cx, cy, zb + 0.3F * reach};
    switch (way) {
    case 1:
        dir[0] = -0.3F, dir[1] = 1.0F, dir[2] = -0.8F;
        from[0] = cx + 0.9F * w, from[1] = cy - 0.45F * h, from[2] = zb + 0.25F * reach;
        to[0] = cx - 0.9F * w, to[1] = from[1], to[2] = from[2];
        break;
    case 3:
        dir[2] = 1.0F;
        from[2] = zf - 1.05F * reach, to[2] = zf - 0.3F * reach;
        break;
    case 4:
        dir[0] = 0.15F, dir[1] = 1.0F, dir[2] = 0.0F;
        from[0] = to[0] = cx - 0.1F * w, from[1] = to[1] = cy - 0.55F * h;
        from[2] = zb + 0.3F * w, to[2] = zf - 0.3F * w;
        break;
    case 5: {
        dir[0] = 0.5F, dir[1] = 0.5F, dir[2] = -0.7F;
        const float n = std::sqrt(Dot3(dir, dir));
        for (int i = 0; i < 3; ++i) from[i] = (i == 0 ? cx : i == 1 ? cy : zb + 0.15F * reach) - dir[i] / n * 0.5F * reach;
        for (int i = 0; i < 3; ++i) to[i] = (i == 0 ? cx : i == 1 ? cy : zf - 0.25F * reach) - dir[i] / n * 0.5F * reach;
        break;
    }
    default:
        break;
    }
    // To and fro at `speed`, half a second's rest at each end.
    const float span[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    const float metres = std::sqrt(Dot3(span, span)) * body.Scale / units;
    const double travel = std::max(0.05, static_cast<double>(metres / std::max(0.01F, speed)));
    const double phase = std::fmod(time, 2.0 * (travel + 0.5));
    const double u = phase < travel ? phase / travel : phase < travel + 0.5 ? 1.0 : phase < 2.0 * travel + 0.5 ? 1.0 - (phase - travel - 0.5) / travel : 0.0;
    float at[3];
    for (int i = 0; i < 3; ++i) at[i] = from[i] + span[i] * static_cast<float>(u);
    // To the world, then to the tracking space
    float gripWorld[3], dirWorld[3];
    for (int r = 0; r < 3; ++r) {
        gripWorld[r] = body.M[r * 4 + 0] * at[0] + body.M[r * 4 + 1] * at[1] + body.M[r * 4 + 2] * at[2] + body.M[r * 4 + 3];
        dirWorld[r] = body.M[r * 4 + 0] * dir[0] + body.M[r * 4 + 1] * dir[1] + body.M[r * 4 + 2] * dir[2];
    }
    const float dirLength = std::sqrt(Dot3(dirWorld, dirWorld));
    if (!(dirLength > 1.0e-9F)) return false;
    float ahead[3], gripTracking[3], aheadTracking[3], want[3];
    for (int r = 0; r < 3; ++r) ahead[r] = gripWorld[r] + dirWorld[r] / dirLength * 0.5F * units;
    if (!VrWorldPointToTracking(gripWorld, gripTracking) || !VrWorldPointToTracking(ahead, aheadTracking)) return false;
    for (int r = 0; r < 3; ++r) want[r] = aheadTracking[r] - gripTracking[r];
    const float wantLength = std::sqrt(Dot3(want, want));
    if (!(wantLength > 1.0e-6F)) return false;
    for (float& axis : want) axis /= wantLength;
    // The grip turned by the least turn that lays its blade along that way
    float now[3];
    const float local[3] = {d[0] / bladeLength, d[1] / bladeLength, d[2] / bladeLength};
    Fast::Vr::Rotate(sample->Grip.Orientation, local, now);
    float q[4] = {now[1] * want[2] - now[2] * want[1], now[2] * want[0] - now[0] * want[2], now[0] * want[1] - now[1] * want[0], 1.0F + Dot3(now, want)};
    if (q[3] < 1.0e-5F) q[0] = 0.0F, q[1] = 1.0F, q[2] = 0.0F, q[3] = 0.0F;
    const float qLength = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (float& value : q) value /= qLength;
    float turned[4];
    QuatMultiply(q, sample->Grip.Orientation, turned);
    for (int i = 0; i < 4; ++i) sample->Grip.Orientation[i] = turned[i];
    float gripTurned[3];
    Fast::Vr::Rotate(sample->Grip.Orientation, grip, gripTurned);
    for (int r = 0; r < 3; ++r) sample->Grip.Position[r] = gripTracking[r] - gripTurned[r];
    if (static double told = -1.0; Now() - told > 1.0) {
        told = Now();
        Trace("TRIAEVUM_VR test cross %d: at %.2f of its way, the sword's hand at %.1f %.1f %.1f (the shield's bone at %.1f %.1f %.1f), reach %.0f model units\n", way,
              u, gripWorld[0], gripWorld[1], gripWorld[2], body.M[3], body.M[7], body.M[11], reach);
    }
    return true;
}

void VrSolveSword(const std::function<bool(const float*, const float*)>& wallHit, const VrSwordWall& wall) {
    auto& c = gCombat;
    const double now = Now();
    PumpSwordHaptics();
    // No turn unless this solve finds one: in free air the sword is exactly the controller's.
    const bool wasTurned = gSwordTurned;
    gSwordTurned = false;
    gSwordOffsetShieldOnly = true;
    gSwordTurn[0] = gSwordTurn[1] = gSwordTurn[2] = 0.0F, gSwordTurn[3] = 1.0F;
    const auto reset = [&] {
        gSwordOffset[0] = gSwordOffset[1] = gSwordOffset[2] = 0.0F;
        gHaveLastBlade = false;
        gSwordGhost = false;
        gBlockedSince = -1.0;
        gSwordInShield = gSwordInBody = false;
        gBladeInside.clear();
        gShieldHold.Active = gShieldHold.PrevUniform = gShieldHold.PrevKnown = false;
    };
    CheckDrawnSwordAtShield(std::max(1.0F, Fast::Vr::UnitsPerMetre()));
    if (gHeldAction < 3U || gHeldAction > 5U || c.Blade.empty()) {
        reset();
        gSolvedAt = now;
        return;
    }
    const auto& blade = c.Blade.back();   // The controller's blade, world space
    const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
    const double dt = gSolvedAt < 0.0 ? 0.0 : std::clamp(now - gSolvedAt, 0.0, 0.1);
    gSolvedAt = now;
    // Where the drawn sword stood, against the controller now.
    float start[3];
    for (int i = 0; i < 3; ++i)
        start[i] = gSwordOffset[i] + (gHaveLastBlade ? gLastBladeBase[i] - blade.Base[i] : 0.0F);
    for (int i = 0; i < 3; ++i) gLastBladeBase[i] = blade.Base[i];
    gHaveLastBlade = true;
    // The shield in the other hand (ShieldHoldSolve): met, the sword stays on the side it came from, or beside the rim
    // it came over. The line judged runs from the hand - the blade's line carried back to the hand bone, its x = 0 - so
    // the fist stays out too.
    float swordGrip[3], shieldPush[3];
    {
        const float bladeUnits = gHeldAction == 3U ? 4000.0F : gHeldAction == 5U ? 5500.0F : 3000.0F;
        for (int i = 0; i < 3; ++i) swordGrip[i] = blade.Base[i] - (blade.Tip[i] - blade.Base[i]) * (350.0F / (bladeUnits - 350.0F));
    }
    // Judged against the shield's own shape (ShieldBody); with none known, or with the hold off, the game's guard quad.
    float shieldAt[3] = {}, shieldNormal[3] = {};
    ShieldBody shieldBody;
    const bool shieldShape = ShieldBodyNow(&shieldBody);
    if (!shieldShape) gShieldHold.Active = gShieldHold.PrevUniform = gShieldHold.PrevKnown = false;
    const bool shieldRule = shieldShape && ShieldHoldRulesNow().Apply;
    const bool shieldHeld = shieldShape && ShieldHoldSolve(shieldBody, swordGrip, blade.Tip, units, shieldPush, shieldAt, shieldNormal) && shieldRule;
    const bool shieldOnSide = shieldHeld && !gShieldHold.Rim;
    const auto blocked = [&](const float* o, int* what, float* push) {
        float base[3], tip[3], ignored[3];
        for (int i = 0; i < 3; ++i) base[i] = blade.Base[i] + o[i], tip[i] = blade.Tip[i] + o[i];
        if (shieldRule) {
            // Held on a side: not clear while any of it over the shield is past the kept side (2 mm of slack: the place
            // it is pushed to lies exactly at the margin). Otherwise: while any of it is inside the shield or passes
            // through it over the shield.
            ShieldLine probe;
            ShieldSampleLine(shieldBody, swordGrip, blade.Tip, o, shieldOnSide ? 0.02F * units : 0.0F, &probe);
            int deepest = -1;
            if (shieldOnSide ? ShieldFaceDepth(probe, gShieldHold.Side, ShieldMargin(units), &deepest) > 0.002F * units && deepest >= 0
                             : ShieldLineThrough(probe))
                return *what = 1, true;
        } else if (BladeHitsShield(base, tip)) {   // The hold off, or a shield with no shape known
            return *what = 1, true;
        }
        if (BladeHitsBody(base, tip, push != nullptr ? push : ignored)) return *what = 2, true;
        if (wallHit(base, tip)) return *what = 3, true;
        return *what = 0, false;
    };
    // The bodies the controller's blade is in while they let it in: kept open to it until it is out of them.
    {
        std::vector<uint32_t> inside;
        for (const auto& body : gBodies) {
            if (!BodyLetsBladeIn(body.Actor) || SwordContactHard(body.Actor)) continue;
            bool in = false;
            for (int step = 0; step <= 10 && !in; ++step) {
                const float t = static_cast<float>(step) / 10.0F;
                const float p[3] = {blade.Base[0] + (blade.Tip[0] - blade.Base[0]) * t, blade.Base[1] + (blade.Tip[1] - blade.Base[1]) * t,
                                    blade.Base[2] + (blade.Tip[2] - blade.Base[2]) * t};
                in = p[1] >= body.Bottom && p[1] <= body.Top && std::hypot(p[0] - body.X, p[2] - body.Z) < body.Radius;
            }
            if (in) inside.push_back(body.Actor);
        }
        gBladeInside.swap(inside);
    }
    const float zero[3] = {};
    int what = 0;
    const bool controllerBlocked = blocked(zero, &what, nullptr);
    // The touches: the shield (a swing ends there, knocked back) and a body (a light knock; a swing lands its hit
    // first).
    const bool inShield = controllerBlocked && what == 1, inBody = controllerBlocked && what == 2;
    // The shield is treated as the walls are: a swing strikes it only if its stroke began with the blade clear of it.
    static double shieldTouchedSample = -1.0e30;
    const bool shieldFresh = !StrokeRule() || !c.Window.Active(c.LastTime) || c.StrokeBegin > shieldTouchedSample;
    if (inShield) shieldTouchedSample = c.LastTime;
    if (inShield && !gSwordInShield && shieldFresh) {
        if (shieldRule) {
            // Where the blade meets the shield's own surface, and the surface's facing there towards the sword.
            if (shieldHeld) {
                SwordStruck("the shield in the other hand", shieldNormal, shieldAt, gShieldKind == 1U ? 101 : 100);
            } else {
                ShieldLine probe;
                ShieldSampleLine(shieldBody, swordGrip, blade.Tip, zero, 0.0F, &probe);
                float level[2], at[3], facing[3], towards[3];
                (void)ShieldLineLevel(probe, level, at);
                ShieldFacing(shieldBody, level[0], level[1], false, facing);
                const float d[3] = {swordGrip[0] - at[0], swordGrip[1] - at[1], swordGrip[2] - at[2]};
                for (int i = 0; i < 3; ++i) towards[i] = Dot3(d, facing) < 0.0F ? -facing[i] : facing[i];
                SwordStruck("the shield in the other hand", towards, at, gShieldKind == 1U ? 101 : 100);
            }
        } else {
            // The shield's face, turned to the blade's base; the point on the blade is the one nearest the shield's middle.
            float e1[3], e2[3], face[3], at[3], toBase[3], d[3];
            for (int i = 0; i < 3; ++i) {
                e1[i] = gShieldQuad[1][i] - gShieldQuad[0][i], e2[i] = gShieldQuad[2][i] - gShieldQuad[0][i];
                toBase[i] = blade.Base[i] - gShieldCentre[i], d[i] = blade.Tip[i] - blade.Base[i];
            }
            face[0] = e1[1] * e2[2] - e1[2] * e2[1], face[1] = e1[2] * e2[0] - e1[0] * e2[2], face[2] = e1[0] * e2[1] - e1[1] * e2[0];
            const float length = std::sqrt(Dot3(face, face));
            if (length > 1.0e-6F)
                for (float& axis : face) axis /= Dot3(face, toBase) < 0.0F ? -length : length;
            const float t = Dot3(d, d) > 1.0e-6F ? std::clamp(-Dot3(toBase, d) / Dot3(d, d), 0.0F, 1.0F) : 1.0F;
            for (int i = 0; i < 3; ++i) at[i] = blade.Base[i] + d[i] * t;
            SwordStruck("the shield in the other hand", length > 1.0e-6F ? face : nullptr, at, gShieldKind == 1U ? 101 : 100);
        }
    }
    if (inBody && !gSwordInBody) Fast::Vr::HapticPulse(Fast::Vr::DominantHand(), 0.3F);
    gSwordInShield = inShield, gSwordInBody = inBody;
    // The wall pivot (FeelRules): the blade in the known surface by a turn of the wrist - the hand itself still in
    // front of it - is turned back about the grip until its tip lies on the surface, a centimetre off it. The hand's
    // point is the blade's line carried back to the hand bone, its x = 0.
    if (controllerBlocked && what == 3 && wall.Known && FeelRulesNow().Pivot && !gSwordGhost) {
        const float bladeUnits = gHeldAction == 3U ? 4000.0F : gHeldAction == 5U ? 5500.0F : 3000.0F;
        const float margin = 0.01F * units;
        float grip[3], u[3];
        for (int i = 0; i < 3; ++i) grip[i] = blade.Base[i] - (blade.Tip[i] - blade.Base[i]) * (350.0F / (bladeUnits - 350.0F));
        for (int i = 0; i < 3; ++i) u[i] = blade.Tip[i] - grip[i];
        const float reach = std::sqrt(Dot3(u, u));
        const float toGrip[3] = {grip[0] - wall.Point[0], grip[1] - wall.Point[1], grip[2] - wall.Point[2]};
        const float toTip[3] = {blade.Tip[0] - wall.Point[0], blade.Tip[1] - wall.Point[1], blade.Tip[2] - wall.Point[2]};
        const float gripOff = Dot3(toGrip, wall.Normal), tipOff = Dot3(toTip, wall.Normal);
        if (reach > 1.0F && gripOff > margin && tipOff < margin) {
            for (float& axis : u) axis /= reach;
            const float into = Dot3(u, wall.Normal);
            float level[3] = {u[0] - into * wall.Normal[0], u[1] - into * wall.Normal[1], u[2] - into * wall.Normal[2]};
            const float levelLength = std::sqrt(Dot3(level, level));
            const float a = (margin - gripOff) / reach;   // The turned blade's share along the surface's facing
            if (levelLength > 0.05F && a > -1.0F) {
                const float b = std::sqrt(std::max(0.0F, 1.0F - a * a));
                float turned[3], axis[3];
                for (int i = 0; i < 3; ++i) turned[i] = a * wall.Normal[i] + b * level[i] / levelLength;
                axis[0] = u[1] * turned[2] - u[2] * turned[1], axis[1] = u[2] * turned[0] - u[0] * turned[2];
                axis[2] = u[0] * turned[1] - u[1] * turned[0];
                const float sine = std::sqrt(Dot3(axis, axis)), cosine = Dot3(u, turned);
                const float angle = std::atan2(sine, cosine);
                if (sine > 1.0e-5F && angle < 2.1F) {
                    const float half = 0.5F * angle;
                    const float q[4] = {axis[0] / sine * std::sin(half), axis[1] / sine * std::sin(half), axis[2] / sine * std::sin(half),
                                        std::cos(half)};
                    // The turned blade is tested against the shield and the surface: if it is not clear, the shift
                    // below is used instead.
                    float fromGrip[3], base[3], tip[3], rotated[3];
                    for (int i = 0; i < 3; ++i) fromGrip[i] = blade.Base[i] - grip[i];
                    Fast::Vr::Rotate(q, fromGrip, rotated);
                    for (int i = 0; i < 3; ++i) base[i] = grip[i] + rotated[i], tip[i] = grip[i] + turned[i] * reach;
                    if (!BladeHitsShield(base, tip) && !wallHit(base, tip)) {
                        for (int i = 0; i < 4; ++i) gSwordTurn[i] = q[i];
                        gSwordTurned = true;
                        gSwordOffsetShieldOnly = false;
                        gSwordOffset[0] = gSwordOffset[1] = gSwordOffset[2] = 0.0F;
                        gBlockedSince = -1.0;
                        static double told = -1.0;
                        if (!wasTurned || now - told > 1.0) {
                            told = now;
                            Trace("TRIAEVUM_VR the sword turned back at a wall: %.1f degrees about the grip, its tip on the surface "
                                  "(the controller's tip %.1f cm through it, the hand %.1f cm before it)\n",
                                  angle * 57.29578F, (margin - tipOff) / units * 100.0F, gripOff / units * 100.0F);
                        }
                        return;
                    }
                }
            }
        }
    }
    if (wasTurned && !controllerBlocked) Trace("TRIAEVUM_VR the sword is the controller's again (clear of the wall)%s\n", "");
    if (!controllerBlocked) gSwordGhost = false;
    if (gSwordGhost) {
        gSwordOffset[0] = gSwordOffset[1] = gSwordOffset[2] = 0.0F;
        gBlockedSince = -1.0;
        return;
    }
    // The drawn sword is held back only while the controller's blade is blocked. In free air it is exactly the
    // controller's, the late hands' re-pose included: a spring toward the controller there would give a pose every
    // frame, turn the late hands off and on, and jitter.
    if (!controllerBlocked) {
        gSwordOffset[0] = gSwordOffset[1] = gSwordOffset[2] = 0.0F;
        gBlockedSince = -1.0;
        return;
    }
    (void)dt;
    // Held at the shield, the place wanted is the controller's laid on its face; otherwise the controller's own.
    float want[3] = {shieldHeld ? shieldPush[0] : 0.0F, shieldHeld ? shieldPush[1] : 0.0F, shieldHeld ? shieldPush[2] : 0.0F}, out[3];
    int whatWant = 0;
    bool outIsWant = false;
    if (!blocked(want, &whatWant, nullptr)) {
        for (int i = 0; i < 3; ++i) out[i] = want[i];
        outIsWant = true;
    } else {
        int whatStart = 0;
        float push[3] = {};
        if (blocked(start, &whatStart, push)) {
            // Already in something (an enemy walked into it, or the blade turned into it): a body pushes it out;
            // otherwise it stays.
            float pushed[3] = {start[0] + push[0], start[1], start[2] + push[2]};
            int whatPushed = 0;
            const bool pushedClear = whatStart == 2 && !blocked(pushed, &whatPushed, nullptr);
            for (int i = 0; i < 3; ++i) out[i] = pushedClear ? pushed[i] : start[i];
        } else {
            float lo = 0.0F, hi = 1.0F;   // The start is clear and the wanted place blocked: the furthest clear point between
            for (int step = 0; step < 6; ++step) {
                const float mid = 0.5F * (lo + hi);
                float at[3];
                for (int i = 0; i < 3; ++i) at[i] = start[i] + (want[i] - start[i]) * mid;
                int whatMid = 0;
                if (blocked(at, &whatMid, nullptr)) hi = mid; else lo = mid;
            }
            for (int i = 0; i < 3; ++i) out[i] = start[i] + (want[i] - start[i]) * lo;
        }
    }
    // The sword is let go only as a safety: when the hand is half a metre beyond where the sword is held, it passes
    // through until the controller's blade is clear. Short of that it stays out of the wall and slides along it.
    const float gap = std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
    if (gap > 0.005F * units) {
        if (gBlockedSince < 0.0) gBlockedSince = now;
    } else {
        gBlockedSince = -1.0;
    }
    // Not at the shield in the other hand: there the sword stays on its side however far the hand goes on.
    if (gap > 0.5F * units && !shieldHeld) {
        Trace("TRIAEVUM_VR the sword let go (%.1f cm behind, %.2f s held)\n", gap / units * 100.0F,
              gBlockedSince >= 0.0 ? now - gBlockedSince : 0.0);
        gSwordGhost = controllerBlocked;
        out[0] = out[1] = out[2] = 0.0F;
        gBlockedSince = -1.0;
    }
    for (int i = 0; i < 3; ++i) gSwordOffset[i] = out[i];
    gSwordOffsetShieldOnly = (out[0] == 0.0F && out[1] == 0.0F && out[2] == 0.0F) || (shieldHeld && outIsWant);
    if (shieldHeld) {
        static double told = -1.0;
        if (now - told > 0.5) {
            told = now;
            const float asked = std::sqrt(Dot3(shieldPush, shieldPush));
            if (gShieldHold.Rim)
                Trace("TRIAEVUM_VR the sword is held beside the shield's rim: the drawn sword %.1f cm across from the controller's%s\n", gap / units * 100.0F,
                      std::fabs(gap - asked) > 0.002F * units ? " (not at the rim: something else is in the way)" : " (at the rim)");
            else
                Trace("TRIAEVUM_VR the sword is held at the shield: the controller's is %.1f cm into it, the drawn sword %.1f cm back from the controller's%s\n",
                      asked / units * 100.0F - ShieldHoldRulesNow().MarginCm, gap / units * 100.0F,
                      std::fabs(gap - asked) > 0.002F * units ? " (not on its side: something else is in the way)" : " (on its side)");
        }
    }
}

void VrSetSwordWall(const VrSwordWall& wall) {
    // As the blade goes in: a blow struck on it, or a blade laid against it (SwordStruck).
    // Tests: TRIAEVUM_VR_TEST_SWORD_MATERIAL=<kind> takes every surface for that kind (10 wood, 11 soft), so each of
    // the game's effects can be made at whatever wall is at hand.
    static const int testMaterial = [] {
        const char* value = std::getenv("TRIAEVUM_VR_TEST_SWORD_MATERIAL");
        return value != nullptr ? std::atoi(value) : -100;
    }();
    // One blow a meeting: the controller's blade, held back at a surface by the drawn sword, goes in and out of the
    // surface, and each going-in would strike it again, sparks and all. A new blow needs the blade to have been clear
    // of the surface - not in it, not behind its remembered face - for a quarter of a second.
    static double wallTouchedAt = -1.0;
    const double nowAt = Now();
    // A swing strikes it only if its stroke began with the blade clear of it: not the pull back out of it, nor a stroke
    // begun behind its face. With no swing (a blade whose tip alone comes at it fast) it needs half a second clear.
    static double wallTouchedSample = -1.0e30;
    const auto& c = gCombat;
    const bool swing = c.Window.Active(c.LastTime);
    const bool clearFirst = wallTouchedAt < 0.0 || nowAt - wallTouchedAt >= (swing ? 0.25 : 0.5);
    const bool fresh = !StrokeRule() || !swing || c.StrokeBegin > wallTouchedSample;
    if (wall.In && !gSwordInWall && clearFirst && fresh)
        SwordStruck("a wall", wall.Known ? wall.Normal : nullptr, wall.Known ? wall.Point : nullptr,
                    testMaterial != -100 ? testMaterial : wall.Material);
    else if (wall.In && !gSwordInWall)
        Trace("TRIAEVUM_VR the blade is in a wall again: no blow (%s)\n",
              !fresh ? "the swing's stroke began with the blade at it" : "not clear of it long enough since");
    if (wall.In || wall.Known) wallTouchedAt = nowAt, wallTouchedSample = c.LastTime;
    gSwordInWall = wall.In;
    gSwordWall = wall;
}

namespace {
unsigned gHammerStruck = ~0U;   // The blow (its swing's serial) that has struck the floor
}

bool VrHammerBlowFalling(float base[3], float tip[3]) {
    const auto& c = gCombat;
    float matrix[4];
    if (gHeldAction != 7U || !c.State.WindowOpen || c.LastTime >= c.HammerReachUntil || gHammerStruck == c.State.Serial ||
        c.Blade.empty() || !VrFirstPersonStick(matrix))
        return false;
    const auto& blade = c.Blade.back();
    for (int axis = 0; axis < 3; ++axis) base[axis] = blade.Base[axis], tip[axis] = blade.Tip[axis];
    return true;
}

void VrHammerStruck() {
    auto& c = gCombat;
    gHammerStruck = c.State.Serial;
    // The blow ends at the floor: its colliders stay open a moment longer (the head's last few centimetres down, what
    // lies on the floor), but not while the hand comes back up through it, and the lift is not a new blow. Otherwise
    // the strike would apply its attack twice.
    c.HammerStruckAt = c.LastTime;
    c.HammerReachUntil = -1.0;
    c.HammerPendingUntil = -1.0;
    if (c.Window.Active(c.LastTime)) c.Window.Arm(c.LastTime, 0.1);
    Fast::Vr::HapticPulse(Fast::Vr::kLeftHand, 0.8F, 0.12F);
    Fast::Vr::HapticPulse(Fast::Vr::kRightHand, 0.8F, 0.12F);
}

bool VrSwordBladeWorld(float base[3], float tip[3]) {
    float matrix[4];
    if (gHeldAction < 3U || gHeldAction > 7U || !VrFirstPersonStick(matrix) || gCombat.Blade.empty()) return false;
    const auto& blade = gCombat.Blade.back();
    for (int axis = 0; axis < 3; ++axis) base[axis] = blade.Base[axis], tip[axis] = blade.Tip[axis];
    return true;
}

bool VrCarryPressA() {
    const double now = Now();
    return (now >= gCarry.TapFrom && now < gCarry.TapUntil) || gGrabHoldA.load();
}

bool VrGrabNear() { return gGrabNear.load(); }

struct GrabCue {
    float Position[3]{}, Normal[3]{};
    bool Lift = false, Valid = false;
};
static GrabCue gGrabCue;

bool VrGrabCue(float position[3], float normal[3], bool& lift) {
    if (!gGrabCue.Valid) return false;
    std::copy_n(gGrabCue.Position, 3, position);
    std::copy_n(gGrabCue.Normal, 3, normal);
    lift = gGrabCue.Lift;
    return true;
}

bool VrBombchuInHand() { return gThrow.Owns && gThrow.Item == 0x09U && gThrow.Carried != 0U; }

void VrSetBombchuPlace(bool valid, const float point[3]) {
    gChu.Valid = valid;
    if (valid)
        for (int axis = 0; axis < 3; ++axis) gChu.Point[axis] = point[axis];
    gChu.Time = Now();
}

bool VrTakeSpinCharge(int* sword) {
    if (!gSpinGlow.Spawn) return false;
    gSpinGlow.Spawn = false;
    *sword = gSpinGlow.Sword;
    return true;
}

bool VrRemoveArrowBeforeStow() {
    VrBowStow();
    return gArrowRequest == ArrowRequest::Remove && gOwnArrow != 0U;
}

void VrBowStow() {
    // B puts it away: a draw ends without a shot.
    gBow.Draw.Cancel();
    gBow.Phase = BowPhase::Idle;
    gBow.Owns = false;
    gBow.Hold = false;
    gBow.WantZ = false;
    gHolsterBow = 0U;   // From over the shoulder: put away too
    if (gOwnArrow != 0U) gArrowRequest = ArrowRequest::Remove;
}

// Reuse the marker channel only when no weapon is aiming. Transform the face
// with the same world scale, heading and MQ reflection as its contact point.
static void MakeGrabMarker(Fast::Vr::AimMarker& marker) {
    float point[3], normal[3], tip[3], local[3];
    bool lift = false;
    if (!VrGrabCue(point, normal, lift)) return;
    for (int i = 0; i < 3; ++i) tip[i] = point[i] + 10.0F * normal[i];
    if (!VrWorldPointToTracking(point, marker.Position) || !VrWorldPointToTracking(tip, local)) return;
    float length2 = 0.0F;
    for (int i = 0; i < 3; ++i) {
        marker.Normal[i] = local[i] - marker.Position[i];
        length2 += marker.Normal[i] * marker.Normal[i];
    }
    if (!(length2 > 1e-8F) || !std::isfinite(length2)) return;
    const float inv = 1.0F / std::sqrt(length2);
    for (int i = 0; i < 3; ++i) {
        marker.Normal[i] *= inv;
        marker.Position[i] += marker.Normal[i] * 0.012F;
    }
    marker.Kind = lift ? Fast::Vr::AimMarker::Lift : Fast::Vr::AimMarker::Push;
    marker.Shown = true;
    static const bool trace = std::getenv("TRIAEVUM_VR_AIM_TRACE") != nullptr;
    static double lastTrace = -1.0;
    if (trace && Now() - lastTrace > 0.5) {
        lastTrace = Now();
        std::fprintf(stderr, "TRIAEVUM_VR grab marker %s at %.2f %.2f %.2f local %.3f %.3f %.3f face %.2f %.2f %.2f\n",
                     lift ? "lift" : "push", point[0], point[1], point[2], marker.Position[0], marker.Position[1],
                     marker.Position[2], marker.Normal[0], marker.Normal[1], marker.Normal[2]);
    }
}

// The aim marker: the bow's or the slingshot's reticle with its ammo, the hookshot's dot, at the point the
// game's own line test finds along the aiming hand (its model +Y, as the game's reticle and its shots: the right-hand
// bone that holds them), as far as the game's reticle looks (the hookshot's 0x4C299C, the longshot's - and the bow's -
// 0x4C29A0). The game's BgCheck_AnyLineTest (0x3393EC: the collision context play + 0xA98, the line's ends, the point
// hit, then on the stack the polygon hit, walls, floors, ceilings, one side, the bg id). vr.cfg aim_reticle (the
// bow's), hook_dot (no beam is drawn); TRIAEVUM_VR_AIM_TRACE=1 logs it.
void ApplyVrAimMarker(Oot3dNativeGame::NativeA32Process& process) {
    Fast::Vr::AimMarker marker;
    const auto done = [&] {
        gAimOurs = marker.Shown;
        Fast::Vr::SetAimMarker(marker);
    };
    if (VrStoryCutscene()) {
        gAimHandAt = -1.0;
        Fast::Vr::SetAimAmmo(-1);
        done();
        return;
    }
    const auto& settings = Fast::Vr::CurrentSettings();
    {
        // The count, drawn or not: the reticle fading after a shot shows it.
        uint32_t ammoPlay = 0U;
        Fast::Vr::SetAimAmmo(gBow.Owns && process.Memory().Read32(0x005043E0U, &ammoPlay) && ammoPlay != 0U
                                 ? ShownAmmo(process.Memory(), ammoPlay)
                                 : -1);
    }
    float stick[4];
    const bool hookshot = gHeldAction == 16U || gHeldAction == 17U;
    // The bow's or slingshot's marker shows only while an arrow or seed is drawn; at rest its line, the hands apart,
    // points anywhere.
    const bool bow = gBow.Owns && gBow.Draw.drawing;
    if (!hookshot && !bow) {
        gAimOurs = false;
        if (settings.HandThrow && settings.GrabCue && !gPausedNow && !VrPauseOpen() && !VrWheelShown() &&
            !VrLinkInTalk() && VrFirstPersonStick(stick) && !Fast::Vr::GameCinema())
            MakeGrabMarker(marker);
        Fast::Vr::SetAimMarker(marker);
        return;
    }
    if (!VrFirstPersonStick(stick) || Fast::Vr::GameCinema() || gAimHandAt < 0.0 ||
        Now() - gAimHandAt > 0.25 || (bow && !settings.AimReticle) || (hookshot && !settings.HookDot)) {
        done();
        return;
    }
    auto& memory = process.Memory();
    uint32_t play = 0U, rangeBits = 0U, age = 1U;
    if (!memory.Read32(0x005043E0U, &play) || play == 0U ||
        !memory.Read32(gHeldAction == 16U ? 0x004C299CU : 0x004C29A0U, &rangeBits)) {
        done();
        return;
    }
    // The game's reach is in the hand model's units, a hundredth of the world's: 386 and 776.
    const float range = std::clamp(std::bit_cast<float>(rangeBits) * 0.01F, 100.0F, 4000.0F);
    const float* m = gAimHand;
    float dir[3] = {m[1], m[5], m[9]};
    float from[3] = {m[3], m[7], m[11]};
    // The hookshot: from its tip, where the hook leaves (the hand bone's (100, 1640, 0), as it is posed), along the
    // bone's y, so the dot is where the hook will end up.
    if (hookshot)
        for (int r = 0; r < 3; ++r) from[r] = m[r * 4 + 0] * 100.0F + m[r * 4 + 1] * 1640.0F + m[r * 4 + 3];
    // The bow: the arrow flies along the bow's own line, from the string's rest, not along the hand bone's +Y, so the
    // reticle on that line is where the arrow will end up. The slingshot: along the hands' line from its fork.
    if (bow) {
        float anchor[3], d[3], band[3], fork[3];
        uint32_t ageNow = 1U;
        const bool adultNow = memory.Read32(0x00587958U + 0x04U, &ageNow) && ageNow == 0U;
        if (adultNow && BowAim(anchor, d))
            for (int axis = 0; axis < 3; ++axis) from[axis] = anchor[axis], dir[axis] = d[axis];
        else if (!adultNow && SlingHands(band, fork, d))
            for (int axis = 0; axis < 3; ++axis) from[axis] = fork[axis], dir[axis] = d[axis];
    }
    const float length = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (!(length > 1e-6F)) {
        done();
        return;
    }
    for (float& v : dir) v /= length;
    // The grips this line is from, for the marker to go on with each picture's weapon
    if (hookshot) {
        marker.Controllers[0] = Fast::Vr::DominantHand();
        marker.Grips[0] = gAimHandGrip.Grip;
        if (gAimHandGrip.Valid) marker.Follows = Fast::Vr::AimMarker::Aim::OneHand;
    } else {
        const int hand = Fast::Vr::DominantHand();
        Fast::Vr::HandSample weapon, string;
        float band[3], fork[3], d[3];
        if (FrameHand(1 - hand, &weapon) && weapon.Valid) {
            marker.Controllers[0] = 1 - hand, marker.Controllers[1] = hand;
            marker.Grips[0] = weapon.Grip;
            uint32_t ageNow = 1U;
            if (memory.Read32(0x00587958U + 0x04U, &ageNow) && ageNow == 0U) {
                marker.Follows = Fast::Vr::AimMarker::Aim::OneHand;
            } else if (FrameHand(hand, &string) && string.Valid && SlingHands(band, fork, d) &&
                       VrWorldPointToTracking(fork, marker.Ends[0]) && VrWorldPointToTracking(band, marker.Ends[1])) {
                marker.Grips[1] = string.Grip;
                marker.Follows = Fast::Vr::AimMarker::Aim::TwoHands;
            }
        }
    }
    const float to[3] = {from[0] + dir[0] * range, from[1] + dir[1] * range, from[2] + dir[2] * range};
    auto state = process.PrimaryThreadState();
    const uint32_t sp = (state.r[13] - 0x200U) & ~7U;
    const uint32_t posA = sp + 0x40U, posB = sp + 0x50U, result = sp + 0x60U, poly = sp + 0x70U, bgId = sp + 0x74U;
    bool ok = true;
    for (int axis = 0; axis < 3; ++axis) {
        ok = ok && memory.Write32(posA + 4U * axis, std::bit_cast<uint32_t>(from[axis])) &&
             memory.Write32(posB + 4U * axis, std::bit_cast<uint32_t>(to[axis])) &&
             memory.Write32(result + 4U * axis, std::bit_cast<uint32_t>(to[axis]));
    }
    ok = ok && memory.Write32(sp, poly) && memory.Write32(sp + 4U, 1U) && memory.Write32(sp + 8U, 1U) &&
         memory.Write32(sp + 0xCU, 1U) && memory.Write32(sp + 0x10U, 1U) && memory.Write32(sp + 0x14U, bgId) &&
         memory.Write32(poly, 0U) && memory.Write32(bgId, 0U);
    state.r[13] = sp;
    state.r[0] = play + 0xA98U, state.r[1] = posA, state.r[2] = posB, state.r[3] = result;
    std::string error;
    ok = ok && process.InvokeFunctionWithState(0x003393ECU, state, 0x60000000U, &error);
    const bool hit = ok && state.r[0] != 0U;
    float point[3] = {to[0], to[1], to[2]};
    if (hit)
        for (int axis = 0; axis < 3; ++axis) {
            uint32_t bits = 0U;
            if (memory.Read32(result + 4U * axis, &bits)) point[axis] = std::bit_cast<float>(bits);
        }
    marker.Hit = hit;
    marker.Kind = hookshot ? 1 : 0;
    if (!VrWorldPointToTracking(point, marker.Position)) {
        done();
        return;
    }
    if (hookshot) {
        // The dot only: no beam is drawn from the hand.
        // Shown only on what the hookshot can reach, as the game's own reticle tests it (Player_DrawHookshotReticle): a
        // surface it grabs (SurfaceType_IsHookshotSurface 0x314AA0 on the polygon the line test hit) or an actor in the
        // line before it (CollisionCheck_LineOC 0x3317AC, Link left out).
        bool reach = false;
        uint32_t polygon = 0U, bg = 0U;
        if (hit && memory.Read32(poly, &polygon) && polygon != 0U && memory.Read32(bgId, &bg)) {
            auto surface = process.PrimaryThreadState();
            surface.r[13] = sp;
            surface.r[0] = play + 0xA98U, surface.r[1] = polygon, surface.r[2] = bg;
            reach = process.InvokeFunctionWithState(0x00314AA0U, surface, 0x60000000U, &error) && surface.r[0] != 0U;
        }
        uint32_t player = 0U;
        if (!reach && memory.Read32(play + kPlayPlayer, &player) && player != 0U) {
            const uint32_t end = sp + 0x80U, exclude = sp + 0x90U;
            bool set = memory.Write32(exclude, player) && memory.Write32(sp, exclude) && memory.Write32(sp + 4U, 1U);
            for (int axis = 0; axis < 3; ++axis) set = set && memory.Write32(end + 4U * axis, std::bit_cast<uint32_t>(point[axis]));
            auto actors = process.PrimaryThreadState();
            actors.r[13] = sp;
            actors.r[0] = play, actors.r[1] = play + 0x5C78U, actors.r[2] = posA, actors.r[3] = end;
            reach = set && process.InvokeFunctionWithState(0x003317ACU, actors, 0x60000000U, &error) && actors.r[0] != 0U;
        }
        // Red on any surface within its reach (the hookshot's or the longshot's chain), yellow on what it grabs or an
        // actor it would hit (a target, an enemy); with nothing in reach, no dot.
        marker.Shown = settings.HookDot && (hit || reach);
        marker.Target = reach;
        marker.Beam = false;
    } else {
        // The ammo as the game's nock reads it: a minigame's count, else the play state's, else the item's count. The
        // save's slot alone can read 0.
        (void)age;
        marker.Ammo = ShownAmmo(memory, play);
        marker.Shown = true;
    }
    static const bool trace = std::getenv("TRIAEVUM_VR_AIM_TRACE") != nullptr;
    static double lastTrace = -1.0;
    if (trace && Now() - lastTrace > 1.0) {
        lastTrace = Now();
        std::fprintf(stderr, "TRIAEVUM_VR aim: %s from %.0f %.0f %.0f along %.2f %.2f %.2f (reach %.0f): %s at %.0f %.0f %.0f, ammo %d%s%s\n",
                     hookshot ? "hookshot" : "bow", from[0], from[1], from[2], dir[0], dir[1], dir[2], range,
                     hit ? "hits" : "nothing", point[0], point[1], point[2], marker.Ammo,
                     !hookshot ? "" : !marker.Shown ? ", no dot" : marker.Target ? ", yellow dot" : ", red dot",
                     ok ? "" : error.c_str());
    }
    done();
}

void ApplyVrBowArrow(Oot3dNativeGame::NativeA32Process& process) {
    const bool hookFire = std::exchange(gHookFire, false);
    ArrowRequest request = std::exchange(gArrowRequest, ArrowRequest::None);
    const uint8_t swap = std::exchange(gArrowSwap, static_cast<uint8_t>(0U));
    const bool buzz = std::exchange(gArrowBuzz, false);
    if (request == ArrowRequest::None && !hookFire && swap == 0U && !buzz) return;
    auto& memory = process.Memory();
    uint32_t play = 0U, player = 0U, flags1 = 0U;
    uint8_t kind = 0U;
    if (!memory.Read32(0x005043E0U, &play) || play == 0U || !memory.Read8(play + 0x100U, &kind) || kind != 3U ||
        !memory.Read32(play + kPlayPlayer, &player) || player == 0U || !memory.Read32(player + 0x1710U, &flags1))
        return;
    // A game function called between frames: r0-r3, s0-s2, then the stack's words.
    const auto call = [&](uint32_t function, std::initializer_list<uint32_t> registers, std::initializer_list<float> floats,
                          std::initializer_list<uint32_t> stack, uint32_t* result) {
        auto state = process.PrimaryThreadState();
        const uint32_t sp = (state.r[13] - 0x100U) & ~7U;
        state.r[13] = sp;
        size_t index = 0U;
        for (uint32_t value : registers) state.r[index++] = value;
        index = 0U;
        for (float value : floats) state.vfp[index++] = std::bit_cast<uint32_t>(value);
        uint32_t offset = 0U;
        for (uint32_t value : stack) {
            (void)memory.Write32(sp + offset, value);
            offset += 4U;
        }
        std::string error;
        const bool done = process.InvokeFunctionWithState(function, state, 0x60000000U, &error);
        if (!done) std::fprintf(stderr, "TRIAEVUM_VR bow: the game's 0x%08X failed: %s\n", function, error.c_str());
        if (result != nullptr) *result = done ? state.r[0] : 0U;
        return done;
    };
    // The game's own refusal, as for a spell without its magic (NA_SE_SY_ERROR, with the volume and pitch words it passes)
    const auto refuse = [&]() {
        (void)call(kAudioPlaySfx, {Oot3dNativeGame::GameSoundId::Error, 0U, 4U, 0x0054AC20U}, {}, {0x0054AC20U, 0x0054AC24U},
                   nullptr);
    };
    if (buzz) {
        refuse();
        if (request == ArrowRequest::None && !hookFire && swap == 0U) return;
    }
    if (hookFire) {
        // The hookshot is fired at once (Majora's Mask VR's MMVR_UseHookshot): the game's own release lets go of the
        // hook in hand (no ammo for it), which then shoots along its pose - the hand's.
        uint8_t held = 0U;
        uint32_t hook = 0U, id = 0U, released = 0U;
        if (memory.Read8(player + kPlayerHeldItemAction, &held) && (held == 16U || held == 17U) &&
            memory.Read32(player + 0x1224U, &hook) && hook != 0U && memory.Read32(hook, &id) && (id & 0xFFFFU) == 0x66U) {
            (void)call(kPlayerReleaseProjectile, {play, player}, {}, {}, &released);
            Trace("TRIAEVUM_VR hookshot: the game's release %s (speed %.1f)\n", released != 0U ? "fired it" : "did nothing",
                  gLinkSpeed);
        }
        if (request == ArrowRequest::None && swap == 0U) return;
    }
    // Taken off the string: gone (Actor_Kill), and no longer Link's.
    const auto removeArrow = [&]() {
        const uint32_t arrow = gOwnArrow;
        (void)call(0x00374428U, {arrow}, {}, {}, nullptr);
        for (uint32_t link : {0x128U, 0x1224U}) {
            uint32_t value = 0U;
            if (memory.Read32(player + link, &value) && value == arrow) (void)memory.Write32(player + link, 0U);
        }
        (void)memory.Write32(arrow + 0x124U, 0U);
        gOwnArrow = 0U;
        gOwnArrowType = -1;
        if (gHeldArrow == arrow) gHeldArrow = 0U;
    };
    if (swap != 0U) {
        // Other arrows (UpdateBowPhysics): the arrow on the string is taken off, the bow's item is used with them
        // (Player_UseItem 0x34D688: Link's held action, which gives an arrow its type), and a new arrow is put on in
        // its place.
        const bool had = OwnArrowHeld(memory, player);
        if (had) removeArrow();
        uint8_t before = 0U, after = 0U;
        (void)memory.Read8(player + kPlayerHeldItemAction, &before);
        (void)call(0x0034D688U, {play, player, swap}, {}, {}, nullptr);
        (void)memory.Read8(player + kPlayerHeldItemAction, &after);
        Trace("TRIAEVUM_VR bow: arrows 0x%02X put on (held action %u -> %u)%s\n", static_cast<unsigned>(swap), before, after,
              had ? ", the arrow on the string taken off" : "");
        if (request == ArrowRequest::None) return;
    }
    const bool gallery = gBow.Slot == kGallerySlot;
    if (gallery && request != ArrowRequest::Remove && !GalleryShots(memory, play)) {
        if (OwnArrowHeld(memory, player)) removeArrow();
        return;
    }
    if (request == ArrowRequest::Nock) {
        if (OwnArrowHeld(memory, player)) return;
        // The game's nock (0x33603C), without its aim: the item's sound; an arrow while there is ammo (a minigame's
        // count, or the bow's or the slingshot's); a magic arrow only with its magic there, else the plain arrows are
        // put back on the bow; spawned as Link's child.
        uint8_t heldBits = 0U;
        uint16_t minigame = 0U, sfxBits = 0U, yawBits = 0U;
        uint32_t age = 0U;
        if (!memory.Read8(player + kPlayerHeldItemAction, &heldBits) || !memory.Read16(player + 0x2248U, &sfxBits) ||
            !memory.Read32(0x00587958U + 4U, &age) || !memory.Read16(0x00588E58U + 0x94U, &minigame) ||
            !memory.Read16(player + 0xBEU, &yawBits))
            return;
        const int held = static_cast<int8_t>(heldBits), sfx = static_cast<int16_t>(sfxBits);
        const char* refused = nullptr;
        // The game's nock also wants its aim's item sound (+0x2248) set, which it is only while it aims: not required
        // here, the bow being out.
        const uint32_t item = age != 0U ? 6U : 3U;
        const int type = age != 0U ? 9 : (flags1 & 0x800000U) != 0U ? 1 : held - 6;
        int ammo = 0;
        if (gallery) {
            ammo = GalleryShots(memory, play);
        } else if (minigame == 1U) {
            uint16_t count = 0U;
            (void)memory.Read16(play + 0x2E1CU, &count);
            ammo = static_cast<int16_t>(count);
        } else {
            uint8_t count = 0U, slot = 0U;
            (void)memory.Read8(play + 0x5C74U, &count);
            ammo = static_cast<int8_t>(count);
            if (ammo == 0 && memory.Read8(0x0053CC44U + item, &slot) && memory.Read8(0x005879FEU + slot, &count))
                ammo = static_cast<int8_t>(count);
        }
        if (refused == nullptr && ammo <= 0) refused = "no ammo";
        // An arrow takes buffers from the game's graphics heap as it is made (EnArrow_Init). With that heap nearly
        // gone, the game's own VertexBuffer_UploadData reads through the null pointer it got and the game crashes (pc
        // 0x2C156C), so no arrow is put on then (ReadVrGraphicsHeap).
        VrGraphicsHeap heap;
        if (refused == nullptr && ReadVrGraphicsHeap(memory, &heap) && heap.Largest < 128U * 1024U) {
            refused = "the game's graphics memory nearly gone";
            static double lastSaid = -10.0;
            if (Now() - lastSaid > 5.0) {
                lastSaid = Now();
                std::fprintf(stderr,
                             "TRIAEVUM_VR bow: no arrow put on - the game's graphics heap has %.0f KB free (largest %.0f KB, "
                             "%u held)\n",
                             heap.FreeBytes / 1024.0, heap.Largest / 1024.0, heap.Live);
            }
        }
        if (refused != nullptr) {
            Trace("TRIAEVUM_VR bow: no arrow on the string (%s)\n", refused);
            return;
        }
        if (type >= 3 && type <= 5) {
            // Its magic is spent as it is shot (Majora's Mask VR's release), so one taken off or changed costs nothing.
            const ArrowMagic magic = MagicForArrows(memory, type - 2);
            if (magic == ArrowMagic::Short) {
                refuse();
                PutBowArrows(memory, 0, true);
                Trace("TRIAEVUM_VR bow: not enough magic for an arrow of type %d, plain arrows put back on\n", type);
                return;
            }
            if (magic == ArrowMagic::Wait) {
                gNockWaits = true;
                return;
            }
        }
        uint32_t sound = 0U;
        if (sfx > 0 && memory.Read32(0x0053C000U + static_cast<uint32_t>(sfx) * 4U, &sound))
            (void)call(0x0036F59CU, {player, sound}, {}, {}, nullptr);
        uint32_t position[3] = {};
        for (int axis = 0; axis < 3; ++axis) (void)memory.Read32(player + 0x28U + static_cast<uint32_t>(axis) * 4U, &position[axis]);
        uint32_t arrow = 0U;
        (void)call(0x0036AA20U, {play + 0x208CU, player, play, 0x16U},
                   {std::bit_cast<float>(position[0]), std::bit_cast<float>(position[1]), std::bit_cast<float>(position[2])},
                   {0U, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(yawBits))), 0U,
                    static_cast<uint32_t>(type)},
                   &arrow);
        if (arrow != 0U) gOwnArrow = gHeldArrow = arrow, gOwnArrowType = type;
        Trace("TRIAEVUM_VR bow: an arrow (type %d) on the string: 0x%08X (%d left)\n", type, arrow, ammo);
        return;
    }
    if (!OwnArrowHeld(memory, player)) {
        gOwnArrow = 0U;
        gOwnArrowType = -1;
        return;
    }
    if (request == ArrowRequest::Shoot) {
        // The game's release (0x336288: play, player) for Link's held arrow: the ammo, the shot's window (+0x247E) and
        // the arrow let go (EnArrow_Shoot then flies it along the bow). A magic arrow's magic is spent as it leaves
        // (the game's Magic_RequestChange 0x3318BC, at once).
        if (gOwnArrowType >= 3 && gOwnArrowType <= 5) {
            uint8_t cost = 0U;
            uint32_t granted = 0U;
            if (memory.Read8(0x0053A099U + static_cast<uint32_t>(gOwnArrowType - 3), &cost))
                (void)call(0x003318BCU, {play, cost, 0U}, {}, {}, &granted);
            Trace("TRIAEVUM_VR bow: the magic arrow's %u magic %s\n", static_cast<unsigned>(cost),
                  granted != 0U ? "spent" : "refused (shot anyway)");
        }
        (void)memory.Write32(player + 0x1224U, gOwnArrow);
        uint32_t released = 0U;
        const bool ok = call(kPlayerReleaseProjectile, {play, player}, {}, {}, &released);
        // Only gHeldArrow follows the projectile into EnArrow_Shoot. A released arrow is no longer
        // nocked and must not defer the next cutscene's stow for an unnecessary Actor_Kill.
        if (ok && released != 0U) gOwnArrow = 0U;
        if (gallery && released)
            std::fprintf(stderr, "TRIAEVUM_VR gallery: shot released, %d remaining\n", GalleryShots(memory, play));
        gOwnArrowType = -1;
        Trace("TRIAEVUM_VR bow: the game's release %s\n", released != 0U ? "shot it" : "did nothing");
        return;
    }
    removeArrow();
    Trace("TRIAEVUM_VR bow: the arrow taken off the string\n");
}

bool VrClimbPressA() { return Now() < gClimbTapUntil; }

// Majora's Mask VR's MMVR_AttachCarryActor for OoT3D: what the hand took is in Link's hands at once, as the game's own
// lift leaves it at its end (its frame-4 writes: heldActor, his child and its parent, the held yaw; carrying,
// stateFlags1 0x800; the carry's upper action 0x4BC634 and its pose, 213), with no lift. A sword or item in hand is put
// away first (Player_UseItem 0xFF), as the game's lift does.
// Tests: TRIAEVUM_VR_TEST_ROOM="<scene hex>:<room>:<seconds>": that long after the scene is first seen, that room is
// loaded as Link's (the game's Room_RequestNewRoom 0x33B6BC), wherever he is - a room deep in a dungeon reached without
// its passages (with TRIAEVUM_VR_TEST_PLACE to put him there).
void TestRoom(Oot3dNativeGame::NativeA32Process& process) {
    // ... "<scene>:<room>:<seconds>,<scene>:<room>:<seconds>...": each in turn, its time from the one before
    static const char* const text = std::getenv("TRIAEVUM_VR_TEST_ROOM");
    static int next = 0;
    static double seen = -1.0;
    if (text == nullptr) return;
    const char* entry = text;
    for (int skip = 0; skip < next && entry != nullptr; ++skip) {
        entry = std::strchr(entry, ',');
        if (entry != nullptr) ++entry;
    }
    unsigned scene = 0U, room = 0U;
    float delay = 0.0F;
    if (entry == nullptr || std::sscanf(entry, "%x:%u:%f", &scene, &room, &delay) != 3) return;
    auto& memory = process.Memory();
    uint32_t play = 0U;
    uint16_t current = 0xFFFFU;
    uint8_t kind = 0U;
    if (!memory.Read32(0x005043E0U, &play) || play == 0U || !memory.Read8(play + 0x100U, &kind) || kind != 3U ||
        !memory.Read16(play + 0x104U, &current) || current != scene)
        return;
    if (seen < 0.0) seen = Now();
    if (Now() - seen < delay) return;
    ++next;
    seen = Now();
    auto state = process.PrimaryThreadState();
    state.r[13] = (state.r[13] - 0x100U) & ~7U;
    state.r[0] = play, state.r[1] = play + 0x4C30U, state.r[2] = room;
    std::string error;
    const bool ok = process.InvokeFunctionWithState(0x0033B6BCU, state, 0x60000000U, &error);
    std::fprintf(stderr, "TRIAEVUM_VR test room: room %u of scene 0x%X asked for: %s %s\n", room, scene, ok ? "done" : "failed",
                 error.c_str());
}

void ApplyVrCarryAttach(Oot3dNativeGame::NativeA32Process& process) {
    if (gCarryAttach == 0U) return;
    if (Now() > gCarryAttachUntil) {
        gCarryAttach = 0U;
        return;
    }
    auto& memory = process.Memory();
    uint32_t play = 0U, player = 0U, flags1 = 0U, held = 0U, parent = 1U;
    uint8_t kind = 0U, heldAction = 0U;
    if (!memory.Read32(0x005043E0U, &play) || play == 0U || !memory.Read8(play + 0x100U, &kind) || kind != 3U ||
        !memory.Read32(play + kPlayPlayer, &player) || player == 0U || !memory.Read32(player + 0x1710U, &flags1) ||
        !memory.Read32(player + 0x1224U, &held) || !memory.Read8(player + kPlayerHeldItemAction, &heldAction) ||
        !memory.Read32(gCarryAttach + 0x124U, &parent))
        return;
    const uint32_t actor = gCarryAttach;
    if ((flags1 & 0x800U) != 0U || held != 0U || parent != 0U) {
        gCarryAttach = 0U;   // Carrying already, or someone else's
        return;
    }
    const auto base = process.PrimaryThreadState();
    const auto call = [&](uint32_t function, std::initializer_list<uint32_t> registers) {
        auto state = base;
        state.r[13] = (base.r[13] - 0x100U) & ~7U;
        size_t index = 0U;
        for (uint32_t value : registers) state.r[index++] = value;
        std::string error;
        const bool done = process.InvokeFunctionWithState(function, state, 0x60000000U, &error);
        if (!done) std::fprintf(stderr, "TRIAEVUM_VR carry: the game's 0x%08X failed: %s\n", function, error.c_str());
        return done;
    };
    if (static_cast<int8_t>(heldAction) > 1) {
        static double askedAt = -1.0;
        if (Now() - askedAt > 0.5) {
            askedAt = Now();
            (void)call(0x0034D688U, {play, player, 0xFFU});   // Put away first; attached once it is
        }
        return;
    }
    gCarryAttach = 0U;
    (void)memory.Write32(player + 0x12B0U, actor);   // The game's interact actor, as offered
    (void)memory.Write8(player + 0x12ACU, 0U);
    (void)memory.Write32(player + 0x1710U, flags1 | 0x800U);
    (void)memory.Write32(player + 0x1224U, actor);
    (void)memory.Write32(player + 0x128U, actor);
    (void)memory.Write32(actor + 0x124U, player);
    uint16_t actorBg = 0U;
    if (memory.Read16(actor + 0x90U, &actorBg)) (void)memory.Write16(actor + 0x90U, static_cast<uint16_t>(actorBg & 0xFF00U));
    (void)memory.Write16(player + 0x1236U, 0U);
    (void)call(0x0035D27CU, {player, 0x004BC634U});              // Player_SetUpperActionFunc: carrying
    (void)call(0x00359AA0U, {player + 0x1764U, play, 213U});     // Its upper body's pose
    uint32_t id = 0U;
    (void)memory.Read32(actor, &id);
    Trace("TRIAEVUM_VR actor 0x%04X put straight into Link's hands (no lift)\n", id & 0xFFFFU);
}

// What a hand lets go of, done between frames with the game's own pieces, at once (Majora's Mask VR's ReleaseThrowable
// and MMVR_NativeThrow): nothing of Link's comes between the hand's throw and the thing leaving it, so there is no
// delay.
// - A bomb or a thing lifted (gRelease): put where the hand is now (not through a wall: from Link's eyes to it), given
// the hand's throw as the game's own throw gives its own (its yaw +0x36, its speed across +0x6C and up +0x64, units a
// thirtieth of a second: 0x10F380 at the second frame of Link's throw, his speed + 8 and 12 - and standing still the
// game does not throw at all but puts down, 0x3CB1F8, four frames in), and let go by the game's release (0x36AEF0: the
// held actor detached, Link's hands his own again), with the throw's sound and his voice. A throw is the hand's own
// speed times Settings::ThrowGain plus Link's (the hand's is measured in the room), at most 10 m/s (Majora's Mask
// VR's); a bomb in its first flight falls as a real thing would (gFlight), and so does anything else lifted
// (gHandFlight).
// - A Bombchu put down: let go the same way; its update then starts it (the hooks: its heading, and the floor below the
// hand).
// - The boomerang (gBoomerang): spawned as the game's throw spawns it at its sixth frame (0x21FAEC: EnBoom 0x32 with
// Link's target its own, 30 frames out; thrown, stateFlags1 0x02000000; the shot window +0x247E; the sound and his
// voice) - from the hand, along its line.
void ApplyVrThrow(Oot3dNativeGame::NativeA32Process& process) {
    if (gRelease.Actor == 0U && gBoomerang.Time < 0.0 && gNut.Time < 0.0) return;
    const double now = Now();
    auto& memory = process.Memory();
    uint32_t play = 0U, player = 0U, flags1 = 0U;
    uint8_t kind = 0U;
    float stick[4];
    // Not while the game is paused (its own pause or VR's panel): a trigger let go there throws nothing.
    if (gPausedNow || VrPauseOpen()) {
        gRelease = {};
        gBoomerang.Time = gNut.Time = -1.0;
        return;
    }
    if (!VrFirstPersonStick(stick) || Fast::Vr::GameCinema() || !memory.Read32(0x005043E0U, &play) || play == 0U ||
        !memory.Read8(play + 0x100U, &kind) || kind != 3U || !memory.Read32(play + kPlayPlayer, &player) || player == 0U ||
        !memory.Read32(player + 0x1710U, &flags1)) {
        if (now - gRelease.At > 0.5) gRelease = {};
        if (now - gBoomerang.Time > 0.6) gBoomerang.Time = -1.0;
        gNut.Time = -1.0;
        return;
    }
    // A game function called between frames: r0-r3, s0-s2, then the stack's words.
    const auto call = [&](uint32_t function, std::initializer_list<uint32_t> registers, std::initializer_list<float> floats,
                          std::initializer_list<uint32_t> stack, uint32_t* result) {
        auto state = process.PrimaryThreadState();
        const uint32_t sp = (state.r[13] - 0x100U) & ~7U;
        state.r[13] = sp;
        size_t index = 0U;
        for (uint32_t value : registers) state.r[index++] = value;
        index = 0U;
        for (float value : floats) state.vfp[index++] = std::bit_cast<uint32_t>(value);
        uint32_t offset = 0U;
        for (uint32_t value : stack) {
            (void)memory.Write32(sp + offset, value);
            offset += 4U;
        }
        std::string error;
        const bool done = process.InvokeFunctionWithState(function, state, 0x60000000U, &error);
        if (!done) std::fprintf(stderr, "TRIAEVUM_VR throw: the game's 0x%08X failed: %s\n", function, error.c_str());
        if (result != nullptr) *result = done ? state.r[0] : 0U;
        return done;
    };
    // A point reached from Link's eyes: stopped 4 units short of a wall, floor or ceiling between (the game's line
    // test, as the aim marker's).
    const auto reach = [&](float to[3]) {
        uint32_t header = 0U, bits[3] = {};
        if (!memory.Read32(play + 0xA98U, &header) || header == 0U || !memory.Read32(player + 0x3CU, &bits[0]) ||
            !memory.Read32(player + 0x40U, &bits[1]) || !memory.Read32(player + 0x44U, &bits[2]))
            return;
        const float from[3] = {std::bit_cast<float>(bits[0]), std::bit_cast<float>(bits[1]), std::bit_cast<float>(bits[2])};
        auto state = process.PrimaryThreadState();
        const uint32_t sp = (state.r[13] - 0x200U) & ~7U;
        const uint32_t posA = sp + 0x40U, posB = sp + 0x50U, result = sp + 0x60U, poly = sp + 0x70U, bgId = sp + 0x74U;
        bool ok = true;
        for (uint32_t axis = 0; axis < 3U; ++axis)
            ok = ok && memory.Write32(posA + 4U * axis, std::bit_cast<uint32_t>(from[axis])) &&
                 memory.Write32(posB + 4U * axis, std::bit_cast<uint32_t>(to[axis])) &&
                 memory.Write32(result + 4U * axis, std::bit_cast<uint32_t>(to[axis]));
        ok = ok && memory.Write32(sp, poly) && memory.Write32(sp + 4U, 1U) && memory.Write32(sp + 8U, 1U) &&
             memory.Write32(sp + 0xCU, 1U) && memory.Write32(sp + 0x10U, 1U) && memory.Write32(sp + 0x14U, bgId) &&
             memory.Write32(poly, 0U) && memory.Write32(bgId, 0U);
        state.r[13] = sp;
        state.r[0] = play + 0xA98U, state.r[1] = posA, state.r[2] = posB, state.r[3] = result;
        std::string error;
        if (!ok || !process.InvokeFunctionWithState(0x003393ECU, state, 0x60000000U, &error) || state.r[0] == 0U) return;
        float hit[3] = {to[0], to[1], to[2]}, back[3], length = 0.0F;
        for (uint32_t axis = 0; axis < 3U; ++axis) {
            uint32_t value = 0U;
            if (memory.Read32(result + 4U * axis, &value)) hit[axis] = std::bit_cast<float>(value);
            back[axis] = from[axis] - hit[axis];
            length += back[axis] * back[axis];
        }
        length = std::sqrt(length);
        for (int axis = 0; axis < 3; ++axis) to[axis] = hit[axis] + (length > 1.0e-3F ? back[axis] / length * std::min(4.0F, length) : 0.0F);
        Trace("TRIAEVUM_VR throw: a wall between Link and the hand - let go %.0f units short of it\n", std::min(4.0F, length));
    };
    // Link's throwing voice (the game's: 0x10004EB and his age's own step).
    const auto voice = [&] {
        uint32_t age = 0U;
        uint16_t step = 0U;
        if (memory.Read32(player + 0x170CU, &age) && age != 0U && memory.Read16(age + 0xF4U, &step))
            (void)call(0x0036F59CU, {player, 0x010004EBU + step}, {}, {}, nullptr);
    };
    constexpr float kToBinary = 32768.0F / 3.14159265358979F;
    constexpr float kFramesPerSecond = 30.0F;
    if (gRelease.Actor != 0U) {
        const HandRelease request = std::exchange(gRelease, HandRelease{});
        uint32_t held = 0U, parent = 0U, id = 0U;
        if (now - request.At < 0.5 && memory.Read32(player + 0x1224U, &held) && held == request.Actor &&
            memory.Read32(held + 0x124U, &parent) && parent == player && memory.Read32(held, &id)) {
            float at[3] = {};
            uint16_t params = 0U;
            uint32_t feet = 0U;
            (void)memory.Read16(held + 0x1CU, &params);
            // Let go from where it was held: beyond the palm, from the eyes.
            const bool placed = !request.Chu && HeldPointAtHand(memory, held, id, params, request.Hand, at,
                                                                memory.Read32(player + 0x2CU, &feet)
                                                                    ? std::bit_cast<float>(feet)
                                                                    : std::numeric_limits<float>::quiet_NaN());
            if (placed) {
                reach(at);
                for (uint32_t base : {0x28U, 0x108U})
                    for (uint32_t axis = 0; axis < 3U; ++axis)
                        (void)memory.Write32(held + base + axis * 4U, std::bit_cast<uint32_t>(at[axis]));
            }
            float v[3] = {request.Velocity[0], request.Velocity[1], request.Velocity[2]};
            const bool thrown = !request.Chu && request.Speed >= 0.5F;
            if (thrown) {
                const float gain = std::clamp(Fast::Vr::CurrentSettings().ThrowGain, 0.5F, 2.0F);
                uint32_t linkX = 0U, linkZ = 0U;
                (void)memory.Read32(player + 0x60U, &linkX);
                (void)memory.Read32(player + 0x68U, &linkZ);
                v[0] = v[0] * gain + std::bit_cast<float>(linkX) * kFramesPerSecond;
                v[1] = v[1] * gain;
                v[2] = v[2] * gain + std::bit_cast<float>(linkZ) * kFramesPerSecond;
                const float cap = 10.0F * std::max(1.0F, Fast::Vr::UnitsPerMetre());
                const float speed = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                if (speed > cap)
                    for (float& axis : v) axis *= cap / speed;
            }
            if (!request.Chu) {
                const float across = std::hypot(v[0], v[2]);
                if (across > 1.0F)
                    (void)memory.Write16(held + 0x36U, static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::atan2(v[0], v[2]) * kToBinary))));
                (void)memory.Write32(held + 0x6CU, std::bit_cast<uint32_t>(across / kFramesPerSecond));
                (void)memory.Write32(held + 0x64U, std::bit_cast<uint32_t>(v[1] / kFramesPerSecond));
                // What it touched in the hand, and what pushed it there, are not its flight's: Majora's Mask VR clears
                // both.
                uint16_t touching = 0U;
                if (memory.Read16(held + 0x90U, &touching)) (void)memory.Write16(held + 0x90U, static_cast<uint16_t>(touching & 0xFF00U));
                for (uint32_t push : {0xA4U, 0xA8U, 0xACU}) (void)memory.Write32(held + push, 0U);
            }
            (void)call(0x0036AEF0U, {play, player}, {}, {}, nullptr);
            uint32_t after = held;
            const bool gone = memory.Read32(player + 0x1224U, &after) && after != held;
            if (gone && thrown && (id & 0xFFFFU) == 0x00A1U) {
                // Princess Ruto has no hand flight: her own update carries the throw on, as after Link's own throw.
                const float across = std::hypot(v[0], v[2]);
                if (across > 1.0F)
                    (void)memory.Write16(held + 0x36U, static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::atan2(v[0], v[2]) * kToBinary))));
                (void)memory.Write32(held + 0x6CU, std::bit_cast<uint32_t>(across / kFramesPerSecond));
                (void)memory.Write32(held + 0x64U, std::bit_cast<uint32_t>(v[1] / kFramesPerSecond));
            }
            if (gone && request.Chu) {
                gChu.Stage = 1;   // At its next update: Link's heading the hand's, then the floor below the hand
                gChu.When = now;
            } else if (gone) {
                (void)call(0x0036F59CU, {player, 0x0100003BU}, {}, {}, nullptr);   // The game's throw sound
                if (thrown) voice();
                // A bomb's first flight, thrown or dropped: FlightStep.
                if ((id & 0xFFFFU) == 0x0010U && Fast::Vr::CurrentSettings().ThrowGravity > 0.0F) {
                    gFlight.Actor = held;
                    gFlight.Until = now + 3.0;
                } else {
                    StartHandFlight(memory, held, v);   // Anything else lifted: the same, HandFlightStep
                }
            }
            if (gone) Fast::Vr::HapticPulse(request.Hand, 0.35F);   // As Majora's Mask VR's
            Trace("TRIAEVUM_VR actor 0x%04X %s by hand %.0f ms after the trigger let go: %.0f units/s across (yaw %.0f), %.0f up "
                  "(the hand %.1f m/s) from %.0f %.0f %.0f%s\n",
                  id & 0xFFFFU, !gone ? "NOT let go" : request.Chu ? "put down" : thrown ? "thrown" : "dropped",
                  (now - request.At) * 1000.0, std::hypot(v[0], v[2]), std::atan2(v[0], v[2]) * 57.2958, v[1], request.Speed, at[0],
                  at[1], at[2], placed ? "" : " (where the game held it)");
        } else {
            Trace("TRIAEVUM_VR nothing let go: actor 0x%08X is no longer in Link's hands\n", request.Actor);
        }
    }
    // Link is free to throw: not hanging, climbing, swimming, carrying, riding, hurt, talking, in a cutscene or dead.
    constexpr uint32_t kBusy = 0x3CA06CC1U;
    if (gNut.Time >= 0.0) {
        // A Deku Nut, as the game's own throw at its third frame (0x483B74: one nut less, 0x355830; EnArrow 0x16 with
        // params 10 from the hand, which flies along its own turn; Link's voice) - from the hand, along its throw.
        const double asked = std::exchange(gNut.Time, -1.0);
        const int hand = Fast::Vr::DominantHand();
        Fast::Vr::HandSample sample;
        uint8_t slot = 0U, count = 0U;
        float at[3] = {};
        const bool have = memory.Read8(0x0053CC44U + 0x01U, &slot) && memory.Read8(0x005879FEU + slot, &count) &&
                          static_cast<int8_t>(count) > 0;
        if (now - asked < 0.5 && have && (flags1 & kBusy) == 0U && Fast::Vr::LatestHand(hand, &sample) && sample.Valid &&
            VrTrackingPointToWorld(sample.Grip.Position, at)) {
            const float* d = gNut.Direction;
            const float pitch = std::clamp(std::atan2(-d[1], std::hypot(d[0], d[2])), -0.8F, 0.8F);
            const auto pitchBits = static_cast<int16_t>(std::lround(pitch * kToBinary));
            const auto yawBits = static_cast<int16_t>(std::lround(std::atan2(d[0], d[2]) * kToBinary));
            reach(at);
            uint32_t nut = 0U;
            (void)call(0x00355830U, {0x01U, 0xFFFFFFFFU}, {}, {}, nullptr);
            (void)call(0x003738D0U, {play + 0x208CU, play, 0x16U, static_cast<uint32_t>(static_cast<int32_t>(pitchBits))},
                       {at[0], at[1], at[2]}, {static_cast<uint32_t>(static_cast<int32_t>(yawBits)), 0U, 10U, 1U}, &nut);
            if (nut != 0U) {
                voice();
                Fast::Vr::HapticPulse(hand, 0.35F);
            }
            Trace("TRIAEVUM_VR Deku Nut thrown by hand %.0f ms after the trigger let go: %s (yaw %.0f, pitch %.0f degrees, the hand "
                  "%.1f m/s, %d left before)\n",
                  (now - asked) * 1000.0, nut != 0U ? "spawned" : "NOT spawned", std::atan2(d[0], d[2]) * 57.2958, pitch * 57.2958,
                  gNut.Speed, static_cast<int>(static_cast<int8_t>(count)));
        } else {
            Trace("TRIAEVUM_VR Deku Nut not thrown (%s)\n", !have ? "none left" : "Link is not free to throw");
        }
    }
    if (gBoomerang.Time >= 0.0) {
        // In hand, not out already, and Link free to throw. It is asked again for 0.6 s while it is being taken out.
        uint8_t heldAction = 0U;
        const bool inHand = memory.Read8(player + kPlayerHeldItemAction, &heldAction) && heldAction == 20U;
        if (now - gBoomerang.Time > 0.6 || (flags1 & 0x02000000U) != 0U) {
            gBoomerang.Time = -1.0;
        } else if (inHand && (flags1 & kBusy) == 0U) {
            const double asked = std::exchange(gBoomerang.Time, -1.0);
            const float* d = gBoomerang.Direction;
            const float pitch = std::clamp(std::atan2(-d[1], std::hypot(d[0], d[2])), -1.0F, 1.0F);
            const auto pitchBits = static_cast<int16_t>(std::lround(pitch * kToBinary));
            const auto yawBits = static_cast<int16_t>(std::lround(std::atan2(d[0], d[2]) * kToBinary));
            // From the hand; with no hand, from where the game's own throw starts it (30 units up).
            const int hand = Fast::Vr::DominantHand();
            Fast::Vr::HandSample sample;
            float at[3] = {};
            if (Fast::Vr::LatestHand(hand, &sample) && sample.Valid && VrTrackingPointToWorld(sample.Grip.Position, at)) {
                reach(at);
            } else {
                uint32_t bits[3] = {};
                for (uint32_t axis = 0; axis < 3U; ++axis) (void)memory.Read32(player + 0x28U + axis * 4U, &bits[axis]);
                at[0] = std::bit_cast<float>(bits[0]), at[1] = std::bit_cast<float>(bits[1]) + 30.0F, at[2] = std::bit_cast<float>(bits[2]);
            }
            uint32_t target = 0U, boomerang = 0U, rates = 0U;
            uint16_t rate = 2U;
            (void)memory.Read32(player + 0x16F8U, &target);
            (void)call(0x003738D0U,
                       {play + 0x208CU, play, 0x32U, static_cast<uint32_t>(static_cast<int32_t>(pitchBits))},
                       {at[0], at[1], at[2]},
                       {static_cast<uint32_t>(static_cast<int32_t>(yawBits)), 0U, (flags1 & 0x20000U) >> 17U, 1U}, &boomerang);
            if (boomerang != 0U) {
                uint32_t flagsNow = flags1;
                (void)memory.Read32(player + 0x1710U, &flagsNow);
                (void)memory.Write32(player + 0x171CU, boomerang);
                (void)memory.Write32(boomerang + 0x228U, target);
                (void)memory.Write8(boomerang + 0x26CU, 30U);
                (void)memory.Write32(player + 0x1710U, flagsNow | 0x02000000U);
                if (memory.Read32(0x0051B2F4U, &rates) && rates != 0U) (void)memory.Read16(rates + 0x110U, &rate);
                const int perSecond = std::clamp<int>(static_cast<int16_t>(rate), 1, 3);
                (void)memory.Write8(player + 0x247EU, static_cast<uint8_t>(12.0F / static_cast<float>(perSecond) + 0.5F));
                (void)call(0x0036F59CU, {player, 0x010000F7U}, {}, {}, nullptr);   // The game's boomerang sound
                voice();
                Fast::Vr::HapticPulse(hand, 0.35F);
            }
            Trace("TRIAEVUM_VR boomerang thrown by hand %.0f ms after the trigger let go: %s (yaw %.0f, pitch %.0f degrees, the hand "
                  "%.1f m/s%s) from %.0f %.0f %.0f\n",
                  (now - asked) * 1000.0, boomerang != 0U ? "spawned" : "NOT spawned", std::atan2(d[0], d[2]) * 57.2958,
                  pitch * 57.2958, gBoomerang.Speed, target != 0U ? ", towards Link's target" : "", at[0], at[1], at[2]);
        }
    }
}

bool VrClimbReachClaims(int hand) {
    if (hand != Fast::Vr::DominantHand() && gOffAtShoulder) return false;   // The bow's press
    return hand >= 0 && hand < 2 && gClimbReach[hand].Valid && Now() - gClimbReach[hand].Time <= 0.2;
}

// Majora's Mask VR's climbing start (VR/Climbing.cpp, RT/climbing.h): a hand's fresh trigger press (above 0.7, after it
// was let go below 0.25) with the hand within 30 cm (and 4 units) of a climbable wall - a ladder or vine surface (the
// wall flags 2, 4 or 8), its normal within 0.3 of level - grabs it: the game's own climb on that wall (TryStartClimb,
// its wall fields filled as the game's wall check would). The wall a hand reaches is found by eight level line tests
// from the hand, 30 cm long (the walls' front faces), two a frame.
void ApplyVrClimbGrab(Oot3dNativeGame::NativeA32Process& process) {
    ApplyVrCarryAttach(process);   // The other grab done between frames
    TestRoom(process);
    // What each hand reaches lasts 0.2 s (VrClimbReachClaims).
    float matrix[4];
    if (!Fast::Vr::CurrentSettings().HandClimb || !VrFirstPersonStick(matrix) || Fast::Vr::GameCinema()) return;
    auto& memory = process.Memory();
    uint32_t play = 0U, player = 0U, flags1 = 0U, header = 0U;
    uint8_t kind = 0U;
    if (!memory.Read32(0x005043E0U, &play) || play == 0U || !memory.Read8(play + 0x100U, &kind) || kind != 3U ||
        !memory.Read32(play + kPlayPlayer, &player) || player == 0U || !memory.Read32(player + 0x1710U, &flags1) ||
        !memory.Read32(play + 0xA98U, &header) || header == 0U)
        return;
    Fast::Vr::ControllerState controls;
    if (!CombatControls(&controls)) return;
    // Not on a wall or hanging from a ledge already, not carrying, not riding.
    const bool free = (flags1 & (0x00200000U | 0x00002000U | 0x00000800U | 0x00800000U)) == 0U;
    const auto base = process.PrimaryThreadState();
    const uint32_t sp = (base.r[13] - 0x100U) & ~7U;
    const uint32_t from = sp + 0x40U, to = sp + 0x50U, hit = sp + 0x60U, polyOut = sp + 0x70U, bgOut = sp + 0x74U;
    const auto call = [&](uint32_t function, std::initializer_list<uint32_t> registers, uint32_t* result) {
        auto state = base;
        state.r[13] = sp;
        size_t index = 0U;
        for (uint32_t value : registers) state.r[index++] = value;
        std::string error;
        const bool done = process.InvokeFunctionWithState(function, state, 0x60000000U, &error);
        if (!done) std::fprintf(stderr, "TRIAEVUM_VR climb: the game's 0x%08X failed: %s\n", function, error.c_str());
        if (result != nullptr) *result = done ? state.r[0] : 0U;
        return done;
    };
    const auto writeVec = [&](uint32_t address, const float v[3]) {
        for (int axis = 0; axis < 3; ++axis)
            (void)memory.Write32(address + static_cast<uint32_t>(axis) * 4U, std::bit_cast<uint32_t>(v[axis]));
    };
    float waist[3];
    for (int axis = 0; axis < 3; ++axis) {
        uint32_t bits = 0U;
        if (!memory.Read32(player + 0x28U + static_cast<uint32_t>(axis) * 4U, &bits)) return;
        waist[axis] = std::bit_cast<float>(bits);
    }
    const float feet[3] = {waist[0], waist[1], waist[2]};
    waist[1] += 26.0F;   // The height the game's climb keeps its wall at
    const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
    // TRIAEVUM_VR_TEST_CLIMB_REACH=<metres>: a longer reach, for tests.
    static const float reachMetres = [] {
        const char* text = std::getenv("TRIAEVUM_VR_TEST_CLIMB_REACH");
        return text != nullptr ? std::strtof(text, nullptr) : 0.30F;
    }();
    const float reachUnits = reachMetres * units + 4.0F;
    const double now = Now();
    // The climb's start on a wall: the game's own (TryStartClimb), with its wall check's fields filled first (the poly
    // +0x78, its bgId +0x80, its yaw +0x82, Link's distance to it +0x2274, a ledge far above +0x2270, touching a wall:
    // bgCheckFlags 0x200).
    const auto begin = [&](uint32_t poly, uint8_t bgId, uint32_t flags, const float normal[3], float plane, float* from) {
        constexpr float kToBinary = 32768.0F / 3.14159265358979F;
        const auto yaw = static_cast<int16_t>(std::lround(std::atan2(normal[0], normal[2]) * kToBinary));
        const float distance = std::fabs(normal[0] * feet[0] + normal[1] * feet[1] + normal[2] * feet[2] + plane);
        if (from != nullptr) *from = distance;
        (void)memory.Write32(player + 0x78U, poly);
        (void)memory.Write8(player + 0x80U, bgId);
        (void)memory.Write16(player + 0x82U, static_cast<uint16_t>(yaw));
        (void)memory.Write32(player + 0x2274U, std::bit_cast<uint32_t>(distance));
        uint32_t ledgeBits = 0U;
        if (!memory.Read32(player + 0x2270U, &ledgeBits) || !(std::bit_cast<float>(ledgeBits) >= 79.0F))
            (void)memory.Write32(player + 0x2270U, std::bit_cast<uint32_t>(399.96F));
        uint16_t bgCheck = 0U;
        if (memory.Read16(player + 0x90U, &bgCheck)) (void)memory.Write16(player + 0x90U, static_cast<uint16_t>(bgCheck | 0x200U));
        // A ladder (wall flag 2) or its top (4): the game climbs it only from within 8 units of its middle (its poly's,
        // along the wall); a vine anywhere. The hand reaches it from wherever the player stands, so Link is moved along
        // the wall to its middle first (at most 1.2 m: Majora's Mask VR's MovePlayerBody); otherwise the game would not
        // climb it.
        if ((flags & 0x08U) == 0U) {
            const uint32_t vertices = sp + 0x80U;   // The game's 0x35143C: poly, bgId, colCtx, Vec3f[3]
            float low[2] = {}, high[2] = {};
            bool have = call(0x0035143CU, {poly, bgId, play + 0xA98U, vertices}, nullptr);
            for (uint32_t vertex = 0U; vertex < 3U && have; ++vertex) {
                uint32_t xBits = 0U, zBits = 0U;
                have = memory.Read32(vertices + vertex * 12U, &xBits) && memory.Read32(vertices + vertex * 12U + 8U, &zBits);
                const float x = std::bit_cast<float>(xBits), z = std::bit_cast<float>(zBits);
                if (vertex == 0U) low[0] = high[0] = x, low[1] = high[1] = z;
                low[0] = std::min(low[0], x), high[0] = std::max(high[0], x);
                low[1] = std::min(low[1], z), high[1] = std::max(high[1], z);
            }
            const float lateral = (feet[0] - (low[0] + high[0]) * 0.5F) * normal[2] -
                                  (feet[2] - (low[1] + high[1]) * 0.5F) * normal[0];
            if (have && std::isfinite(lateral) && std::fabs(lateral) > 4.0F && std::fabs(lateral) <= 1.2F * units) {
                const float x = feet[0] - lateral * normal[2], z = feet[2] + lateral * normal[0];
                (void)memory.Write32(player + 0x28U, std::bit_cast<uint32_t>(x));
                (void)memory.Write32(player + 0x30U, std::bit_cast<uint32_t>(z));
                Trace("TRIAEVUM_VR climb: Link moved %.0f units along the wall to the ladder's middle\n", lateral);
            }
        }
        uint32_t started = 0U;
        (void)call(kPlayerTryStartClimb, {player, play, flags}, &started);
        return started != 0U;
    };
    // Never stuck at a ladder: one walked into without a grab (the patch declined the game's own start and noted it,
    // gWalkIn) is climbed by Link himself, moved to its middle as above - its top, from the ledge over it, after a
    // third of a second (no hand reaches that from above); a ladder's foot or a vine after a whole second (a hand's
    // grab comes first). No hand has grabbed then, so the stick climbs (VrClimbStick).
    if (gWalkIn.Poly != 0U && now - gWalkIn.Last > 0.3) gWalkIn = {};
    if (gWalkIn.Poly != 0U && free && now - gWalkIn.Last < 0.12 && now - gWalkIn.Since >= ((gWalkIn.Flags & 0x0AU) == 0U ? 0.3 : 1.0)) {
        uint16_t n[3] = {};
        uint32_t planeBits = 0U;
        if (memory.Read16(gWalkIn.Poly + 0x0AU, &n[0]) && memory.Read16(gWalkIn.Poly + 0x0CU, &n[1]) &&
            memory.Read16(gWalkIn.Poly + 0x0EU, &n[2]) && memory.Read32(gWalkIn.Poly + 0x10U, &planeBits)) {
            float normal[3];
            for (int axis = 0; axis < 3; ++axis) normal[axis] = static_cast<float>(static_cast<int16_t>(n[axis])) / 32767.0F;
            const bool started = begin(gWalkIn.Poly, gWalkIn.BgId, gWalkIn.Flags, normal, std::bit_cast<float>(planeBits), nullptr);
            Trace("TRIAEVUM_VR climb: a %s walked into without a grab: %s\n",
                  (gWalkIn.Flags & 8U) != 0U ? "vine" : (gWalkIn.Flags & 2U) != 0U ? "ladder" : "ladder's top",
                  started ? "Link climbs it (the stick climbs)" : "the game would not climb it");
        }
        gWalkIn = {};   // Again from his next push at it, if it did not start
    }
    for (int hand = 0; hand < 2; ++hand) {
        const float trigger = hand == Fast::Vr::kRightHand ? controls.RightTrigger : controls.LeftTrigger;
        const bool pressed = trigger > 0.7F && gClimbArmed[hand];
        if (trigger < 0.25F) gClimbArmed[hand] = true;
        if (pressed) gClimbArmed[hand] = false;
        if (!free || (hand == Fast::Vr::DominantHand() && gBow.Owns)) continue;
        auto& reach = gClimbReach[hand];
        if (reach.Valid && now - reach.Time > 0.2) reach.Valid = false;
        Fast::Vr::HandSample sample;
        float at[3];
        if (!Fast::Vr::LatestHand(hand, &sample) || !sample.Valid || !VrTrackingPointToWorld(sample.Grip.Position, at))
            continue;
        // Majora's Mask VR's probe: eight level rays from the hand, its reach long, two a frame (a whole ring every 4
        // frames); the nearest climbable wall front is kept for 0.2 s.
        static const bool probeTrace = std::getenv("TRIAEVUM_VR_CLIMB_TRACE") != nullptr;
        const int rays = pressed && probeTrace ? 8 : 2;
        for (int step = 0; step <= rays; ++step) {
            // The last ray runs from Link's waist through the hand and its reach beyond, for a hand pushed into or
            // through a wall (Majora's Mask VR's palms stop at walls; these do not).
            const bool throughHand = step == rays;
            const int ray = throughHand ? 8 : static_cast<int>(gClimbRay[hand]++ & 7U);
            const float angle = static_cast<float>(ray) * 3.14159265358979F / 4.0F;
            // Through the hand, its reach either side.
            float end[3] = {at[0] + std::sin(angle) * reachUnits, at[1], at[2] + std::cos(angle) * reachUnits};
            float start[3] = {at[0] - std::sin(angle) * reachUnits, at[1], at[2] - std::cos(angle) * reachUnits};
            if (throughHand) {
                const float d[3] = {at[0] - waist[0], at[1] - waist[1], at[2] - waist[2]};
                const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                if (length < 1.0F) continue;
                for (int axis = 0; axis < 3; ++axis) {
                    start[axis] = waist[axis];
                    end[axis] = at[axis] + d[axis] / length * reachUnits;
                }
            }
            writeVec(from, start);
            writeVec(to, end);
            writeVec(hit, end);
            (void)memory.Write32(polyOut, 0U);
            (void)memory.Write32(bgOut, 0U);
            // BgCheck_AnyLineTest3(colCtx, from, to, hit, [sp] &poly, walls, floors, ceilings, one face, &bgId).
            (void)memory.Write32(sp, polyOut);
            (void)memory.Write32(sp + 4U, 1U);
            (void)memory.Write32(sp + 8U, 0U);
            (void)memory.Write32(sp + 0x0CU, 0U);
            (void)memory.Write32(sp + 0x10U, 1U);
            (void)memory.Write32(sp + 0x14U, bgOut);
            uint32_t found = 0U, poly = 0U, bgId = 0U, planeBits = 0U, flags = 0U;
            uint16_t n[3] = {};
            float point[3];
            const bool tested = call(0x003393ECU, {play + 0xA98U, from, to, hit}, &found);
            if (pressed && probeTrace) {
                uint32_t p = 0U, f = 0U;
                (void)memory.Read32(polyOut, &p);
                if (found != 0U && p != 0U) (void)call(0x0035FEE8U, {play + 0xA98U, p, 50U}, &f);
                Trace("TRIAEVUM_VR climb probe %d: %s poly 0x%08X flags 0x%X\n", ray, tested && found != 0U ? "hit" : "clear", p, f);
            }
            if (!tested || found == 0U || !memory.Read32(polyOut, &poly) || poly == 0U || !memory.Read32(bgOut, &bgId) ||
                !memory.Read16(poly + 0x0AU, &n[0]) || !memory.Read16(poly + 0x0CU, &n[1]) ||
                !memory.Read16(poly + 0x0EU, &n[2]) || !memory.Read32(poly + 0x10U, &planeBits))
                continue;
            float normal[3];
            for (int axis = 0; axis < 3; ++axis) normal[axis] = static_cast<float>(static_cast<int16_t>(n[axis])) / 32767.0F;
            if (std::fabs(normal[1]) >= 0.3F) continue;
            // SurfaceType_GetWallFlags(colCtx, poly, bgId): 2 a ladder, 4 its top, 8 a vine.
            if (!call(0x0035FEE8U, {play + 0xA98U, poly, bgId & 0xFFU}, &flags) || (flags & 0x0EU) == 0U) continue;
            bool pointRead = true;
            for (int axis = 0; axis < 3; ++axis) {
                uint32_t bits = 0U;
                pointRead = pointRead && memory.Read32(hit + static_cast<uint32_t>(axis) * 4U, &bits);
                point[axis] = std::bit_cast<float>(bits);
            }
            if (!pointRead) continue;
            const float distance = std::hypot(point[0] - at[0], point[1] - at[1], point[2] - at[2]);
            if (reach.Valid && now - reach.Time <= 0.15 && distance >= reach.Distance && reach.Poly != poly) continue;
            reach.Valid = true;
            reach.Time = now;
            reach.Distance = distance;
            reach.Poly = poly;
            reach.BgId = static_cast<uint8_t>(bgId & 0xFFU);
            reach.Flags = flags;
            reach.Plane = std::bit_cast<float>(planeBits);
            for (int axis = 0; axis < 3; ++axis) reach.Normal[axis] = normal[axis];
        }
        if (pressed && probeTrace) {
            // The game's own climb probe, for comparison: 26 up, 20 behind Link to 50 ahead of him.
            uint16_t yawBits = 0U;
            (void)memory.Read16(player + 0xBEU, &yawBits);
            const float yaw = static_cast<float>(static_cast<int16_t>(yawBits)) * 3.14159265358979F / 32768.0F;
            const float back[3] = {waist[0] - std::sin(yaw) * 20.0F, waist[1], waist[2] - std::cos(yaw) * 20.0F};
            const float ahead[3] = {waist[0] + std::sin(yaw) * 50.0F, waist[1], waist[2] + std::cos(yaw) * 50.0F};
            writeVec(from, back);
            writeVec(to, ahead);
            writeVec(hit, ahead);
            (void)memory.Write32(polyOut, 0U);
            (void)memory.Write32(sp, polyOut);
            (void)memory.Write32(sp + 4U, 1U);
            (void)memory.Write32(sp + 8U, 0U);
            (void)memory.Write32(sp + 0x0CU, 0U);
            (void)memory.Write32(sp + 0x10U, 1U);
            (void)memory.Write32(sp + 0x14U, bgOut);
            uint32_t found = 0U, p = 0U, f = 0U;
            (void)call(0x003393ECU, {play + 0xA98U, from, to, hit}, &found);
            (void)memory.Read32(polyOut, &p);
            if (found != 0U && p != 0U) (void)call(0x0035FEE8U, {play + 0xA98U, p, 50U}, &f);
            float h[3] = {};
            for (int axis = 0; axis < 3; ++axis) {
                uint32_t bits = 0U;
                (void)memory.Read32(hit + static_cast<uint32_t>(axis) * 4U, &bits);
                h[axis] = std::bit_cast<float>(bits);
            }
            Trace("TRIAEVUM_VR climb probe (the game's, yaw %d): %s poly 0x%08X flags 0x%X at %.0f,%.0f,%.0f\n",
                  static_cast<int16_t>(yawBits), found != 0U ? "hit" : "clear", p, f, h[0], h[1], h[2]);
        }
        if (pressed)
            Trace("TRIAEVUM_VR climb: the %s trigger pressed: %s (hand %.0f,%.0f,%.0f, Link %.0f,%.0f,%.0f)\n",
                  hand == Fast::Vr::kRightHand ? "right" : "left",
                  reach.Valid ? "a ladder or vine within reach" : "nothing to climb within reach", at[0], at[1], at[2],
                  feet[0], feet[1], feet[2]);
        const uint32_t poly = reach.Poly;
        const uint32_t flags = reach.Flags;
        if (!pressed || !reach.Valid) continue;
        // The grab: the game's climb on this wall.
        float distance = 0.0F;
        const bool started = begin(poly, reach.BgId, flags, reach.Normal, reach.Plane, &distance);
        if (started) {
            Fast::Vr::HapticPulse(hand, 0.2F);
            gClimb.EverGrabbed = true;
        }
        Trace("TRIAEVUM_VR climb: the %s hand grabbed a %s %.0f units from Link: %s\n", hand == Fast::Vr::kRightHand ? "right" : "left",
              (flags & 8U) != 0U ? "vine" : (flags & 2U) != 0U ? "ladder" : "ladder top", distance,
              started ? "climbing" : "the game would not climb it");
        break;
    }
}

namespace {

// The item on a wheel slot's button: the save's equips (B, Y, X, I, II at +0x80); in a bowling round what the game gives
// for any of them, a Bombchu, and nothing once the last has been taken out.
bool SlotItem(oot3d::recomp::a32::MemoryBus& memory, int slot, uint8_t* item) {
    static constexpr uint32_t kButton[4] = {2U, 3U, 4U, 1U};   // Up X, right I, down II, left Y
    if (const int round = slot >= 0 && slot < 4 ? BowlingRound(memory) : 0; round != 0) {
        *item = round > 0 ? 0x09U : 0xFFU;
        return true;
    }
    return slot >= 0 && slot < 4 && memory.Read8(0x00587958U + 0x80U + kButton[slot], item);
}

// Where the game allows no bow or slingshot (the Temple of Time, the ruined Market, shops, houses), it is not drawn at
// all. The item buttons' own states tell (0x588EC8: Y, X, I, II, each 0xFF when the game has it off here): the bow's
// own button says it outright; else any button with an ordinary item on it (not an Ocarina, a spell, a bottle, a mask
// or a trade item, which have rules of their own) that is off; with no such item on a button, the areas where the game
// has already put the shoulder's bow away again this session (gBowRefused, by scene).
std::array<bool, 128> gBowRefused{};
bool BowItemsOff(oot3d::recomp::a32::MemoryBus& memory) {
    uint32_t states = 0U;
    if (!memory.Read32(0x00588EC8U, &states)) return false;
    if (states == 0xFFFFFFFFU) return true;
    bool ordinary = false, ordinaryOff = false;
    for (uint32_t button = 0; button < 4U; ++button) {   // The save's equips: B, then Y, X, I, II
        uint8_t item = 0xFFU;
        if (!memory.Read8(0x00587958U + 0x80U + 1U + button, &item)) continue;
        const bool off = ((states >> (button * 8U)) & 0xFFU) == 0xFFU;
        if (BowItem(item)) return off;
        if (item <= 0x12U && item != 0x05U && item != 0x07U && item != 0x08U && item != 0x0DU) {
            ordinary = true;
            ordinaryOff = ordinaryOff || off;
        }
    }
    if (ordinary) return ordinaryOff;
    const int scene = VrCurrentScene(memory);
    return scene >= 0 && scene < static_cast<int>(gBowRefused.size()) && gBowRefused[static_cast<size_t>(scene)];
}

// The picker of the bow's arrows (VrArrowPicker)
struct ArrowPicker {
    double Until = -1.0, At = -1.0;   // wanted until then, last brought up to date
    double Drawn = -1.0;              // the last frame's time, for its growth (State.Progress)
    VrArrowPickerState State;
} gArrowPicker;
constexpr double kPickerStays = 1.8;

constexpr uint32_t kArrowSlot[4] = {0xFFU, 4U, 10U, 16U};
constexpr uint8_t kArrowItem[4] = {0x03U, 0x04U, 0x0CU, 0x12U};
bool OwnsArrows(oot3d::recomp::a32::MemoryBus& memory, int kind) {
    uint8_t owned = 0U;
    return kind == 0 || (memory.Read8(0x00587958U + 0x8CU + kArrowSlot[kind], &owned) && owned == kArrowItem[kind]);
}

// `pressed`: the grip's press just changed the arrows, or could not; `selected` the kind on the bow, or on its way
void UpdateArrowPicker(oot3d::recomp::a32::MemoryBus& memory, bool pressed, bool drawing, int selected, double now) {
    auto& p = gArrowPicker;
    Fast::Vr::ControllerState controls;
    const bool squeezed = Fast::Vr::LatestControllers(&controls) &&
                          (Fast::Vr::DominantHand() == Fast::Vr::kRightHand ? controls.RightGrip : controls.LeftGrip) > 0.5F;
    if (pressed) p.Until = now + kPickerStays;
    if (!drawing) {
        // The string let go: it shrinks back, or gives way at once to the item wheel's own squeeze
        p.Until = std::min(p.Until, now);
        if (squeezed) p.State.Progress = 0.0F;
        return;
    }
    if (now >= p.Until) return;
    if (squeezed) p.Until = std::max(p.Until, now + kPickerStays * 0.5);   // Up while the grip stays squeezed
    auto& s = p.State;
    const float progress = s.Progress;
    s = {};
    s.Progress = progress;
    for (int kind = 0; kind < 4; ++kind) {
        if (!OwnsArrows(memory, kind)) continue;
        if (kind == selected) s.Selected = s.Count;
        s.Short[static_cast<size_t>(s.Count)] = kind > 0 && MagicForArrows(memory, kind) == ArrowMagic::Short;
        s.Items[static_cast<size_t>(s.Count++)] = kArrowItem[kind];
    }
    p.At = now;
}

void UpdateBowPhysics(oot3d::recomp::a32::MemoryBus& memory, bool firstPerson) {
    auto& b = gBow;
    const double now = Now();
    if (b.Start == 0.0) b.Start = now;
    const auto phaseName = [](BowPhase phase) {
        switch (phase) {
        case BowPhase::Idle: return "idle";
        case BowPhase::TakeOut: return "taking it out";
        case BowPhase::Drawing: return "drawing";
        case BowPhase::Firing: return "shooting";
        default: return "putting it away (no shot)";
        }
    };
    const auto enter = [&](BowPhase phase, double seconds) {
        if (phase != b.Phase) Trace("TRIAEVUM_VR bow at %.2f s: %s\n", now - b.Start, phaseName(phase));
        b.Phase = phase;
        b.PhaseUntil = now + seconds;
    };
    // Tests: TRIAEVUM_VR_TEST_BOW=<seconds> - the bow is taken out as from over the shoulder that long after first
    // person began, once. The PC's fake hands cannot always reach the shoulder.
    if (static const char* const testBow = std::getenv("TRIAEVUM_VR_TEST_BOW"); testBow != nullptr && firstPerson) {
        static double since = -1.0;
        static bool done = false;
        if (since < 0.0) {
            since = now;
            std::fprintf(stderr, "TRIAEVUM_VR test bow: first person at %.1f s, the bow in %s s\n", now, testBow);
        }
        uint8_t bowItem = 0U;
        static double lastSay = -1.0;
        if (!done && now - lastSay > 2.0) {
            lastSay = now;
            uint8_t peek = 0U;
            const bool read = memory.Read8(0x00587958U + 0x8CU + 3U, &peek);
            std::fprintf(stderr, "TRIAEVUM_VR test bow: %.1f s in, item %s 0x%02X\n", now - since, read ? "read" : "unread", peek);
        }
        if (!done && now - since >= std::strtod(testBow, nullptr) && memory.Read8(0x00587958U + 0x8CU + 3U, &bowItem) &&
            bowItem != 0xFFU) {
            done = true;
            gHolsterBow = bowItem;
            std::fprintf(stderr, "TRIAEVUM_VR test bow: 0x%02X taken out\n", bowItem);
        }
    }
    uint8_t item = 0xFFU, held = 0U;
    int slot = VrWheel().Selected;
    bool bowSlot = firstPerson && SlotItem(memory, slot, &item) && BowItem(item);
    // The bow from over the shoulder (UpdateShoulder): until the wheel chooses something.
    if (slot >= 0) gHolsterBow = 0U;
    // The shoulder's bow is this Link's, here: another area's Link, another age, one carrying something, or one where
    // the game allows no items does not take it out again by himself.
    static uint32_t owner = 0U, ownerAge = 0U;
    if (gHolsterBow == 0U) owner = 0U;
    if (gHolsterBow != 0U) {
        uint32_t nowPlay = 0U, nowPlayer = 0U, ageNow = 0U, buttons = 0U;
        (void)(memory.Read32(0x005043E0U, &nowPlay) && nowPlay != 0U && memory.Read32(nowPlay + kPlayPlayer, &nowPlayer));
        (void)memory.Read32(kSaveLinkAge, &ageNow);
        const bool same = owner == 0U || (nowPlayer == owner && ageNow == ownerAge);
        const bool itemsOff = (gFlags1 & 0x800000U) == 0U && BowItemsOff(memory);
        if (!same || (gFlags1 & 0x800U) != 0U || itemsOff) {
            gHolsterBow = 0U;
            owner = 0U;
        } else {
            owner = nowPlayer, ownerAge = ageNow;
        }
    }
    const bool holster = firstPerson && !bowSlot && gHolsterBow != 0U;
    if (holster) {
        slot = kHolsterSlot;
        item = gHolsterBow;
        bowSlot = true;
    }
    uint32_t play = 0U, player = 0U, heldActor = 0U, parent = 0U;
    const bool havePlayer = memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read32(play + kPlayPlayer, &player) &&
                            player != 0U && memory.Read8(player + kPlayerHeldItemAction, &held);
    const bool bowOut = havePlayer && held >= 8U && held <= 15U;
    // In a paid round the game supplies the slingshot or plain bow on B
    // even though the item buttons are disabled. Keep its round and ammo.
    if (firstPerson && bowOut && (held == 8U || held == 15U) && GalleryShots(memory, play) > 0) {
        slot = kGallerySlot;
        bowSlot = true;
        item = UsesSlingBand(held, slot) ? 0x06U : 0x03U;
        if (!b.Owns || b.Slot != slot)
            std::fprintf(stderr, "TRIAEVUM_VR gallery: %s in hand, %d shots\n",
                         item == 0x06U ? "slingshot" : "bow", GalleryShots(memory, play));
    }
    (void)heldActor;
    (void)parent;
    // The VR-nocked arrow on the string (as Majora's Mask VR's: the game's aim, which stands Link still, is never
    // used): spawned at the grab, shot by the game's own release as the string lets go.
    const bool nocked = havePlayer && OwnArrowHeld(memory, player);
    // The cancel: the arrow is taken off the string, nothing is shot, and the bow stays in hand.
    const auto cancelling = [&]() {
        b.WantZ = false;
        b.Hold = false;
        if (nocked) gArrowRequest = ArrowRequest::Remove;
        enter(BowPhase::Idle, 0.0);
        return false;
    };
    if (!bowSlot || (b.Owns && slot != b.Slot)) {
        // Away from the bow: a draw (an arrow on it) ends without a shot.
        if (b.Owns && (b.Phase == BowPhase::Drawing || b.Phase == BowPhase::Firing || nocked) &&
            b.Phase != BowPhase::Cancel)
            enter(BowPhase::Cancel, 1.0);
        if (b.Owns && b.Phase == BowPhase::Cancel && cancelling()) return;
        if (b.Owns) enter(BowPhase::Idle, 0.0);
        b.Owns = false;
        b.Hold = false;
        b.WantZ = false;
        b.Draw.Cancel();
        b.Slot = -1;
        if (!bowSlot) return;
    }
    if (!b.Owns) {
        Trace("TRIAEVUM_VR bow in hand from %s (slot %d, item 0x%02X)\n", slot == kGallerySlot ? "the gallery" : holster ? "over the shoulder" : "the wheel", slot,
              static_cast<unsigned>(item));
        b.NextTakeOut = now;
        gHolsterTries = 0;
        enter(BowPhase::Idle, 0.0);
    }
    b.Owns = true;
    b.Slot = slot;
    // Only a bow that stays out counts as taken out: where the game allows no items (the ruined Market, the Temple of
    // Time with something on an item button) it shows for a moment and is put away again, and would otherwise be taken
    // out and put away without end.
    static double outSince = -1.0;
    if (!bowOut) outSince = -1.0;
    else if (outSince < 0.0) outSince = now;
    if (bowOut && now - outSince > 1.0) gHolsterTries = 0;
    // Taken out with a tap (no Z: the game readies nothing, no arrow, nothing shot); from over the shoulder by the
    // game's own use of it (no button) - tried twice, then given up (the game would not).
    if (!bowOut && b.Phase == BowPhase::Idle && now >= b.NextTakeOut) {
        if (holster && gHolsterTries >= 2) {
            Trace("TRIAEVUM_VR bow from over the shoulder: the game did not take it out%s\n", "");
            // Remembered for this area: not offered there again (BowItemsOff).
            if (const int scene = VrCurrentScene(memory); scene >= 0 && scene < static_cast<int>(gBowRefused.size()) &&
                                                         (gFlags1 & 0x800000U) == 0U)
                gBowRefused[static_cast<size_t>(scene)] = true;
            gHolsterBow = 0U;
            gHolsterTries = 0;
            return;
        }
        // From over the shoulder with something else in hand (the sword, an item): that is put away first and the try
        // is not counted. The bow always has priority there, and a busy moment does not count towards refusing the bow
        // for the whole area.
        if (holster && held != 0U && !(held >= 8U && held <= 15U)) {
            VrRequestEmptyHands();
            b.NextTakeOut = now + 0.25;
            Trace("TRIAEVUM_VR bow from over the shoulder: item %u put away first\n", held);
            return;
        }
        if (holster) {
            gHolsterUse = item;
            ++gHolsterTries;
        }
        enter(BowPhase::TakeOut, 0.15);
        b.NextTakeOut = now + 1.5;
    }
    if (b.Phase == BowPhase::TakeOut) {
        b.Hold = now < b.PhaseUntil;
        b.WantZ = false;
        if (!b.Hold) enter(BowPhase::Idle, 0.0);
        return;
    }
    // The draw (the string's hand near its rest, the dominant trigger); the slingshot's band (UpdateSlingBand: near the
    // slingshot, pulled any way).
    const int dominant = Fast::Vr::DominantHand();
    // A short squeeze of the dominant grip (the wheel's grip, let go at once on nothing: VrTakeWheelTap), beside the
    // trigger that draws, puts the next arrows Link owns on the bow: plain, fire, ice, light and round again, even with
    // an arrow on the string (that one is taken off and one of the new kind put on: ApplyVrBowArrow). The bow's item
    // changes with them (PutBowArrows), as the Items page's arrows do. Owned: slot 4 fire 0x04, slot 10 ice 0x0C, slot 16
    // light 0x12. Without the magic for the next ones, the game's error sound and the plain arrows. Not on horseback (the
    // game shoots only its horseback arrows there) nor while a shot leaves. The off trigger is the bow's shoulder's.
    {
        bool pressed = false;
        if (VrTakeWheelTap()) {
            if (slot != kGallerySlot && bowOut && held >= 8U && held <= 11U && (gFlags1 & 0x800000U) == 0U && !VrWheelContextBlocked() &&
                b.Phase != BowPhase::Firing && gArrowSwap == 0U && b.Draw.drawing) {
                pressed = true;
                const int current = static_cast<int>(held) - 8;
                int next = current;
                for (int step = 1; step < 4 && next == current; ++step) {
                    const int kind = (current + step) % 4;
                    if (OwnsArrows(memory, kind)) next = kind;
                }
                if (next > 0 && next != current && MagicForArrows(memory, next) == ArrowMagic::Short) {
                    gArrowBuzz = true;
                    Trace("TRIAEVUM_VR bow: not enough magic for arrows 0x%02X\n", static_cast<unsigned>(kBowItems[next]));
                    next = 0;
                }
                if (next == current) {
                    Fast::Vr::HapticPulse(1 - dominant, 0.08F);
                    Trace("TRIAEVUM_VR bow: the arrows stay 0x%02X\n", static_cast<unsigned>(kBowItems[current]));
                } else {
                    PutBowArrows(memory, next, nocked || b.Draw.drawing);
                    Fast::Vr::HapticPulse(1 - dominant, 0.25F);
                    Trace("TRIAEVUM_VR bow: the grip changes the arrows to 0x%02X%s\n", static_cast<unsigned>(kBowItems[next]),
                          nocked ? " (the one on the string too)" : "");
                }
            }
        }
        if (held >= 8U && held <= 11U)
            UpdateArrowPicker(memory, pressed, b.Draw.drawing, gSwapAction >= 0 ? gSwapAction - 8 : static_cast<int>(held) - 8, now);
    }
    // The arrows changed: once Link's held action is theirs, an arrow of the new kind is put on the string if it is
    // still drawn; otherwise the next grab puts one on.
    static int lastHeld = -1;
    if (static_cast<int>(held) != lastHeld) {
        Trace("TRIAEVUM_VR bow at %.2f s: held action %d -> %u\n", now - b.Start, lastHeld, held);
        lastHeld = held;
    }
    if (gSwapAction >= 0 && gArrowSwap == 0U && (static_cast<int>(held) == gSwapAction || now > gSwapUntil)) {
        if (static_cast<int>(held) == gSwapAction && gSwapRenock && b.Draw.drawing && !nocked &&
            gArrowRequest == ArrowRequest::None)
            gArrowRequest = ArrowRequest::Nock;
        Trace("TRIAEVUM_VR bow: the new arrows %s%s\n", static_cast<int>(held) == gSwapAction ? "in hand" : "never came",
              gArrowRequest == ArrowRequest::Nock ? ", one put on the string" : "");
        gSwapAction = -1;
    }
    // A magic arrow held back while the meter settled: asked for again, as long as the string is drawn.
    if (std::exchange(gNockWaits, false) && b.Phase == BowPhase::Drawing && b.Draw.drawing && !nocked && gSwapAction < 0 &&
        gArrowRequest == ArrowRequest::None)
        gArrowRequest = ArrowRequest::Nock;
    float anchor[3], direction[3], hand[3];
    Fast::Vr::HandSample draw, fork;
    Fast::Vr::ControllerState controls;
    bool fire = false;
    const bool sling = UsesSlingBand(held, slot);
    float distance = 0.0F, backwards = 0.0F;   // Metres: from the rest, and drawn back
    bool sampled = false;
    float slingBand[3], slingFork[3], slingLine[3];
    if (bowOut && sling && SlingHands(slingBand, slingFork, slingLine) && CombatControls(&controls)) {
        // The band: from the fork's middle to the hand that pulls it, in metres.
        sampled = true;
        const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
        const float d[3] = {slingFork[0] - slingBand[0], slingFork[1] - slingBand[1], slingFork[2] - slingBand[2]};
        distance = backwards = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) / units;
    } else if (bowOut && !sling && BowAim(anchor, direction) && FrameHand(dominant, &draw) && draw.Valid &&
               VrTrackingPointToWorld(draw.Grip.Position, hand) && CombatControls(&controls)) {
        sampled = true;
        const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
        const float d[3] = {anchor[0] - hand[0], anchor[1] - hand[1], anchor[2] - hand[2]};
        distance = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) / units;
        backwards = (d[0] * direction[0] + d[1] * direction[1] + d[2] * direction[2]) / units;
    }
    if (sampled) {
        const float trigger = dominant == Fast::Vr::kRightHand ? controls.RightTrigger : controls.LeftTrigger;
        const bool was = b.Draw.drawing;
        // Majora's Mask VR's Bow.cpp: the string is there to take only with an arrow to put on it (or one on it), the
        // bow within reach (1.1 m of the head) and no text box, pause page or menu.
        bool drawable = !sling && (nocked || BowAmmo(memory, play) != 0) && !VrWheelContextBlocked();
        Fast::Vr::HeadState bowHead;
        Fast::Vr::HandSample bowHand;
        if (drawable && Fast::Vr::LatestHead(&bowHead) && Fast::Vr::LatestHand(1 - dominant, &bowHand) && bowHand.Valid) {
            const float r[3] = {bowHand.Grip.Position[0] - bowHead.Head.Position[0],
                                bowHand.Grip.Position[1] - bowHead.Head.Position[1],
                                bowHand.Grip.Position[2] - bowHead.Head.Position[2]};
            drawable = r[0] * r[0] + r[1] * r[1] + r[2] * r[2] < 1.1F * 1.1F;
        }
        // The game stalled (a shader built the first time a new arrow is seen, a loading hitch) with the string still
        // held: the draw goes on from now (Majora's Mask VR's BowDraw::Rebase) instead of being cancelled by its 0.15 s
        // gap. The game thread's stalls are not a let-go.
        if (!sling && b.Draw.drawing && trigger >= 0.25F && b.Draw.SampleTime() >= 0.0 && now - b.Draw.SampleTime() > 0.15)
            b.Draw.Rebase(b.Draw.SampleTime(), now, 1U, true);
        fire = sling ? UpdateSlingBand(b.Draw, now, trigger, distance)
                     : b.Draw.Update(now, 1U, drawable, trigger, distance, backwards, 0.18F, 0.10F, 0.45F);
        static double nextDrawTrace = 0.0;
        if (trigger > 0.25F && now >= nextDrawTrace) {
            nextDrawTrace = now + 0.2;
            Trace("TRIAEVUM_VR bow draw at %.2f s: trigger %.2f, %.2f m from its rest, %.2f back, drawable %d, drawing %d\n",
                  now - b.Start, trigger, distance, backwards, drawable ? 1 : 0, b.Draw.drawing ? 1 : 0);
        }
        if (fire && !sling) {
            // The line it is shot along is saved now: the game flies it a frame later.
            for (int axis = 0; axis < 3; ++axis) gBowShot.From[axis] = anchor[axis], gBowShot.Direction[axis] = direction[axis];
            gBowShot.Valid = true;
            gBowShot.Time = now;
        }
        if (fire && sling) {
            NoteBowShot(memory, play);
            // The line it leaves along: the seed is shot a frame later, the hand moving on.
            float band[3] = {}, forkWorld[3] = {};
            gSling.LineValid = SlingHands(band, forkWorld, gSling.Direction);
            for (int axis = 0; axis < 3; ++axis) gSling.From[axis] = band[axis] + gSling.Direction[axis] * 1.5F;
            gSling.LineTime = now;
        }
        if (!was && b.Draw.drawing) {
            Fast::Vr::HapticPulse(dominant, 0.18F);
            Trace("TRIAEVUM_VR %s grabbed %.2f m from its rest (%.2f back)\n", sling ? "slingshot band" : "bow string",
                  distance, backwards);
            if (b.Phase == BowPhase::Idle) {
                enter(BowPhase::Drawing, 0.0);
                if (!nocked) gArrowRequest = ArrowRequest::Nock;   // Done between frames: ApplyVrBowArrow
            }
        }
        if (!b.Draw.drawing) {
            b.FullFelt = false;
        } else if (b.Draw.pull >= 0.98F && !b.FullFelt) {
            Fast::Vr::HapticPulse(dominant, 0.35F);
            b.FullFelt = true;
        }
        if (fire && b.Phase == BowPhase::Drawing) {
            b.Power = b.Draw.pull;
            b.PowerTime = now;
            Trace("TRIAEVUM_VR bow let go after a %.2f m draw (%.2f of full)%s\n", backwards, b.Draw.pull,
                  nocked ? "" : ": no arrow on it");
            if (nocked) {
                gArrowRequest = ArrowRequest::Shoot;
                NoteBowShot(memory, play);
                enter(BowPhase::Firing, 0.5);   // Until it has left, at most half a second
                // Majora's Mask VR's release: felt in both hands.
                Fast::Vr::HapticPulse(dominant, 0.45F);
                Fast::Vr::HapticPulse(1 - dominant, 0.3F);
            } else {
                enter(BowPhase::Idle, 0.0);
            }
            b.Released = false;
        }
    } else {
        b.Draw.Cancel();
    }
    if (b.Phase == BowPhase::Drawing && !b.Draw.drawing && !fire) enter(BowPhase::Cancel, 1.0);
    switch (b.Phase) {
    case BowPhase::Drawing:
        // Drawn with no button and no Z: Link keeps walking (the arrow is VR's own, posed on the string).
        b.WantZ = false;
        b.Hold = false;
        break;
    case BowPhase::Firing:
        // The game's release has been asked for: done once the arrow has left the string.
        b.WantZ = false;
        b.Hold = false;
        if (!nocked && gArrowRequest != ArrowRequest::Shoot) {
            enter(BowPhase::Idle, 0.0);
        } else if (now >= b.PhaseUntil) {
            enter(BowPhase::Cancel, 0.0);   // It never left: taken off
        }
        break;
    case BowPhase::Cancel:
        (void)cancelling();
        break;
    default:
        b.WantZ = false;
        b.Hold = false;
        break;
    }
    static bool lastNocked = false;
    if (nocked != lastNocked) {
        lastNocked = nocked;
        Trace("TRIAEVUM_VR bow at %.2f s: an arrow %s\n", now - b.Start, nocked ? "nocked" : "gone");
    }
}

// A hand's throw as its trigger lets go (the world, units a second; its speed, metres a second): its motion over the
// last 0.12 s, each sample weighted by its speed squared - the fast part of the stroke and the way it went there. A
// single fastest sample could carry the direction of the wind-up or of an early part of the arc.
bool HandThrowOf(int handSide, float velocity[3], float* metresPerSecond, double since = -1.0) {
    Fast::Vr::HandSample latest;
    static Fast::Vr::HandSample samples[Fast::Vr::kHandHistory];
    if (!Fast::Vr::LatestHand(handSide, &latest)) return false;
    const size_t count = Fast::Vr::HandHistory(handSide, std::max(since, latest.Time - 0.12), samples, Fast::Vr::kHandHistory);
    float sum[3] = {}, weights = 0.0F, local[3] = {};
    for (size_t index = 0; index < count; ++index) {
        if (!samples[index].VelocityValid) continue;
        const auto& v = samples[index].Velocity;
        const float weight = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
        for (int axis = 0; axis < 3; ++axis) sum[axis] += v[axis] * weight;
        weights += weight;
    }
    if (weights > 1.0e-6F)
        for (int axis = 0; axis < 3; ++axis) local[axis] = sum[axis] / weights;
    float world[3];
    if (!VrTrackingDirectionToWorld(local, world)) return false;
    const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
    for (int axis = 0; axis < 3; ++axis) velocity[axis] = world[axis] * units;
    *metresPerSecond = std::sqrt(local[0] * local[0] + local[1] * local[1] + local[2] * local[2]);
    return true;
}

// The dominant hand's throw.
bool HandThrow(float velocity[3], float* metresPerSecond) {
    return HandThrowOf(Fast::Vr::DominantHand(), velocity, metresPerSecond);
}

// What a hand lets go of, asked of ApplyVrThrow (between frames): with the hand's throw, or none.
void AskRelease(uint32_t actor, int hand, const float velocity[3], float speed, bool chu = false) {
    auto& r = gRelease;
    r = {};
    r.Actor = actor;
    r.Hand = hand;
    r.Speed = speed;
    r.Chu = chu;
    r.At = Now();
    if (velocity != nullptr && speed >= 0.5F)   // A still hand: a drop
        for (int axis = 0; axis < 3; ++axis) r.Velocity[axis] = velocity[axis];
}

// The things a hand lifts (Carriable's, and Princess Ruto by the game's own lift): the nearest one that is no one
// else's to a point, and its distance from the point to its middle (10 units over its origin, where a pot or a rock
// stands).
uint32_t NearestHandLiftable(oot3d::recomp::a32::MemoryBus& memory, uint32_t play, const float at[3], float* distance) {
    uint32_t best = 0U;
    float bestDistance = 1.0e9F;
    for (uint32_t category = 0; category < 12U; ++category) {
        uint32_t actor = 0U;
        if (!memory.Read32(play + 0x208CU + 0x0CU + category * 8U + 4U, &actor)) continue;
        for (int guard = 0; actor != 0U && guard < 256; ++guard) {
            uint32_t word = 0U, parent = 0U, next = 0U;
            float position[3];
            bool ok = memory.Read32(actor, &word) && memory.Read32(actor + 0x124U, &parent) && memory.Read32(actor + 0x130U, &next);
            for (int axis = 0; ok && axis < 3; ++axis) {
                uint32_t bits = 0U;
                ok = memory.Read32(actor + 0x28U + static_cast<uint32_t>(axis) * 4U, &bits);
                position[axis] = std::bit_cast<float>(bits);
            }
            const auto kind = static_cast<uint16_t>(word & 0xFFFFU);
            if (ok && parent == 0U && (Carriable(kind) || kind == 0x00A1U)) {
                const float d[3] = {at[0] - position[0], at[1] - (position[1] + 10.0F), at[2] - position[2]};
                const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                if (length < bestDistance) bestDistance = length, best = actor;
            }
            actor = ok ? next : 0U;
        }
    }
    *distance = bestDistance;
    return best;
}

// Read the same live fields as the native wall offer (0x15FD74). In particular, a wall
// alone or a trigger that might turn Link towards it is not an offer. The dynamic
// indices already reference world-space positions (0x35143C), including moving walls.
bool GrabWallContact(oot3d::recomp::a32::MemoryBus& memory, uint32_t play, uint32_t player,
                     uint8_t bg, const float link[3], bool adult, uint32_t& actor, uint16_t& kind, GrabCue& cue) {
    if (bg >= 50U) return false;
    const uint32_t ctx = play + 0xA98U, slot = ctx + 0x54U + 0x6CU * bg;
    uint16_t state, start, count, first, vertices;
    uint32_t header, poly, polys, points;
    if (!memory.Read16(ctx + 0x156CU + bg * 2U, &state) || (state & 3U) != 1U ||
        !memory.Read32(slot, &actor) || !actor || !memory.Read32(slot + 4U, &header) || !header ||
        !memory.Read32(player + 0x78U, &poly) || !poly ||
        !memory.Read32(ctx + 0x15D0U, &polys) || !polys || poly < polys || (poly - polys) % 32U ||
        !memory.Read16(slot + 8U, &start) || !memory.Read16(header + 14U, &count) ||
        (poly - polys) / 32U - start >= count ||
        !memory.Read32(ctx + 0x15D4U, &points) || !points ||
        !memory.Read16(slot + 16U, &first) || !memory.Read16(header + 12U, &vertices)) return false;

    float v[3][3];
    for (uint32_t i = 0; i < 3; ++i) {
        uint16_t index, packed;
        if (!memory.Read16(poly + 2U + 2U * i, &index) ||
            !memory.Read16(poly + 10U + 2U * i, &packed)) return false;
        cue.Normal[i] = static_cast<int16_t>(packed) / 32767.0F;
        index &= 0x1FFFU;
        if (index < first || index - first >= vertices) return false;
        for (uint32_t j = 0; j < 3; ++j) {
            uint32_t bits;
            if (!memory.Read32(points + 12U * index + 4U * j, &bits)) return false;
            v[i][j] = std::bit_cast<float>(bits);
            if (!std::isfinite(v[i][j])) return false;
        }
    }
    // Stay on the touched panel, including either of the triangles of a rectangular face.
    // Centre small panels and limit sideways travel on wide ones at Link's reach.
    const float nx = cue.Normal[0], nz = cue.Normal[2];
    if (std::fabs(cue.Normal[1]) > 0.001F || std::fabs(nx * nx + nz * nz - 1.0F) > 0.001F) return false;
    const float gap = (link[0] - v[0][0]) * nx + (link[2] - v[0][2]) * nz;
    if (!(gap > 0.0F && gap <= 38.0F)) return false;
    float left = 0.0F, right = 0.0F, bottom = v[0][1], top = v[0][1];
    for (const auto& p : v) {
        const float side = (p[0] - v[0][0]) * nz - (p[2] - v[0][2]) * nx;
        left = std::min(left, side);
        right = std::max(right, side);
        bottom = std::min(bottom, p[1]);
        top = std::max(top, p[1]);
    }
    const float across = (link[0] - v[0][0]) * nz - (link[2] - v[0][2]) * nx;
    if (right - left < 10.0F || top - bottom < 12.0F || across < left - 2.0F || across > right + 2.0F ||
        bottom > link[1] + 12.0F || top < link[1] + 20.0F) return false;
    const float middle = (left + right) * 0.5F;
    const float side = std::fabs(across - middle) <= 10.0F ? middle : std::clamp(across, left + 5.0F, right - 5.0F);
    cue.Position[0] = v[0][0] + nz * side;
    // Keep the marker in view at close range on Armos, gravestones and the Ice Cavern block.
    if (!memory.Read16(actor, &kind)) return false;
    const bool high = kind == 0x0054U || kind == 0x009DU || kind == 0x00D6U;
    const float height = high ? (adult ? 50.0F : 38.0F) : (adult ? 37.0F : 26.0F);
    cue.Position[1] = std::clamp(link[1] + height, bottom + 6.0F, top - 6.0F);
    cue.Position[2] = v[0][2] - nx * side;
    return true;
}

// The large En_Ishi uses a cylinder instead of a dynamic wall (0x1B5520).
bool GrabRockContact(oot3d::recomp::a32::MemoryBus& memory, uint32_t actor, const float link[3], GrabCue& cue) {
    uint32_t owner, r, h, bits;
    if (!memory.Read32(actor + 0x1A8U, &owner) || owner != actor ||
        !memory.Read32(actor + 0x1E8U, &r) || !memory.Read32(actor + 0x1ECU, &h)) return false;
    const float radius = std::bit_cast<float>(r), height = std::bit_cast<float>(h);
    for (uint32_t i = 0; i < 3; ++i) {
        if (!memory.Read32(actor + 0x28U + 4U * i, &bits)) return false;
        cue.Position[i] = std::bit_cast<float>(bits);
    }
    const float dx = link[0] - cue.Position[0], dz = link[2] - cue.Position[2];
    const float distance = std::hypot(dx, dz);
    if (!(radius >= 30.0F && radius <= 70.0F && height >= 40.0F && height <= 100.0F &&
          distance > radius && distance <= 80.0F && std::fabs(link[1] - cue.Position[1]) <= 20.0F)) return false;
    cue.Normal[0] = dx / distance;
    cue.Normal[2] = dz / distance;
    cue.Position[0] += cue.Normal[0] * radius;
    cue.Position[1] += height * 0.5F;
    cue.Position[2] += cue.Normal[2] * radius;
    cue.Lift = true;
    return true;
}

void UpdateGrabCue(oot3d::recomp::a32::MemoryBus& memory, uint32_t play, uint32_t player, const float link[3],
                   uint32_t offer, bool grab, uint16_t bgCheck, uint8_t wallBg, int dominant) {
    uint32_t age, upgrades;
    if (!(bgCheck & 1U) || !memory.Read32(0x0058795CU, &age) ||
        !memory.Read32(0x00587A10U, &upgrades)) return;
    const bool adult = age == 0U;
    const unsigned strength = adult ? (upgrades >> 6U) & 7U : 0U;
    uint32_t actor = offer, parent, update;
    uint16_t kind, params;
    GrabCue cue;
    if (!offer && (!grab || !(bgCheck & 0x200U) ||
                   !GrabWallContact(memory, play, player, wallBg, link, adult, actor, kind, cue))) return;
    if ((offer && !memory.Read16(actor, &kind)) || !memory.Read16(actor + 0x1CU, &params) ||
        !memory.Read32(actor + 0x124U, &parent) || parent ||
        !memory.Read32(actor + 0x13CU, &update) || !update) return;
    if (offer) {
        if (kind != 0x014EU || (params & 0xFU) != 1U || strength < 2U || (bgCheck & 0x208U) ||
            !GrabRockContact(memory, actor, link, cue)) return;
    } else if (kind == 0x009DU) {
        // Bg_Haka only moves from its waiting action. Children cannot
        // pull it in the daytime graveyard, or after the Lake switch is set.
        uint32_t action, night, switches;
        uint16_t scene;
        if (!memory.Read32(actor + 0x1BCU, &action) || action != 0x003E4064U ||
            !memory.Read16(play + 0x104U, &scene)) return;
        if (!adult && scene == 0x53U && (!memory.Read32(0x00587968U, &night) || !night)) return;
        if (!adult && scene == 0x57U && (!memory.Read32(play + 0x222CU, &switches) || (switches & 8U))) return;
    } else if (kind == 0x0092U) {
        // The game sets Grab before testing Golden Gauntlets (0x160050, 0x1600A0).
        if (strength < 3U) return;
        cue.Lift = true;
    } else if (kind == 0x00D6U) {
        // Bg_Ice_Objects, the sliding block. The native Grab offer above
        // already excludes the block while it slides or resets.
        uint16_t scene;
        if (!memory.Read16(play + 0x104U, &scene) || scene != 9U) return;
    } else if (kind != 0x00FFU && kind != 0x0107U && kind != 0x0088U &&
               !(kind == 0x0054U && params == 0U)) {
        // Only push blocks, movable crates, the Forest Temple turntable and inert Armos.
        return;
    }
    // Mirror the trigger's precedence without pressing it. A shield hand can push.
    bool eligible = false;
    for (int side = 0; side < 2; ++side) {
        const bool free = side == dominant ? gHeldAction == 0U && VrWheel().Selected < 0 && !gBow.Owns && !gThrow.Owns
                                           : !gCombat.ShieldInHand;
        Fast::Vr::HandSample hand;
        float at[3], distance;
        if ((!free && (cue.Lift || side == dominant)) || gCarry.TriggerHeld[side] ||
            !Fast::Vr::LatestHand(side, &hand) || !hand.Valid || !VrTrackingPointToWorld(hand.Grip.Position, at)) continue;
        if (free) {
            const uint32_t nearby = NearestHandLiftable(memory, play, at, &distance);
            if (nearby && nearby != actor && distance < 22.0F) return;
        }
        eligible = true;
    }
    if (!eligible) return;
    cue.Valid = true;
    gGrabCue = cue;
    static uint32_t previous = 0U;
    if (previous != actor) {
        previous = actor;
        Trace("TRIAEVUM_VR grab cue %04X:%04X %s bg%u point %.1f %.1f %.1f normal %.2f %.2f %.2f\n",
              kind, params, cue.Lift ? "lift" : "push", wallBg, cue.Position[0], cue.Position[1], cue.Position[2],
              cue.Normal[0], cue.Normal[1], cue.Normal[2]);
    }
}

void UpdateCarry(oot3d::recomp::a32::MemoryBus& memory, bool firstPerson) {
    auto& k = gCarry;
    const double now = Now();
    uint32_t play = 0U, player = 0U, held = 0U, heldParent = 0U, flags = 0U;
    Fast::Vr::ControllerState controls;
    if (!firstPerson || !Fast::Vr::CurrentSettings().HandThrow || !memory.Read32(0x005043E0U, &play) || play == 0U ||
        !memory.Read32(play + kPlayPlayer, &player) || player == 0U || !memory.Read32(player + 0x1710U, &flags) ||
        !CombatControls(&controls)) {
        k.Target = k.Carried = 0U;
        k.Hand = -1;
        gGrab = {};
        gGrabHoldA.store(false);
        gGrabNear.store(false);
        return;
    }
    const bool carrying = memory.Read32(player + 0x1224U, &held) && held != 0U && memory.Read32(held + 0x124U, &heldParent) &&
                          heldParent == player && (flags & 0x800U) != 0U;
    if ((flags & 0x800000U) != 0U) {   // On horseback: nothing lifted
        k.Target = 0U;
        k.Hand = -1;
        gGrab = {};
        gGrabHoldA.store(false);
        gGrabNear.store(false);
        return;
    }
    const int dominant = Fast::Vr::DominantHand();
    // What the game's A would do here (its own tests): lift the actor it offers (Link's interact actor +0x12B0 with no
    // item to get, s8 +0x12AC 0), or grab the pushable wall Link faces (stateFlags2 bit 0). And the wall Link touches:
    // bgCheckFlags +0x90 (8 his body against a wall, 0x200 the wall ahead of him), its yaw +0x82, its bgId +0x80 (50 the
    // scene's own: anything else is an actor's, as a block or an Armos statue).
    uint32_t offered = 0U, flags2 = 0U;
    uint8_t getItem = 0xFFU, wallBg = 50U;
    uint16_t bgCheck = 0U, wallYaw = 0U;
    float link[3] = {};
    {
        bool ok = memory.Read32(player + 0x12B0U, &offered) && memory.Read8(player + 0x12ACU, &getItem) &&
                  memory.Read32(player + 0x1714U, &flags2) && memory.Read16(player + 0x90U, &bgCheck) &&
                  memory.Read16(player + 0x82U, &wallYaw) && memory.Read8(player + 0x80U, &wallBg);
        for (int axis = 0; ok && axis < 3; ++axis) {
            uint32_t bits = 0U;
            ok = memory.Read32(player + 0x28U + static_cast<uint32_t>(axis) * 4U, &bits);
            link[axis] = std::bit_cast<float>(bits);
        }
        if (!ok) offered = 0U, flags2 = 0U, bgCheck = 0U;
    }
    uint32_t offeredParent = 1U;
    const bool liftOffered = !carrying && offered != 0U && getItem == 0U && memory.Read32(offered + 0x124U, &offeredParent) &&
                             offeredParent == 0U;
    const bool grabOffered = !carrying && (flags2 & 0x1U) != 0U;
    const bool dynaWall = (bgCheck & 0x208U) != 0U && wallBg != 50U;
    if (liftOffered && offered != gGrab.OfferSeen) {
        uint32_t id = 0U;
        (void)memory.Read32(offered, &id);
        Trace("TRIAEVUM_VR the game offers Pick up: actor 0x%04X (the trigger lifts it)\n", id & 0xFFFFU);
    }
    gGrab.OfferSeen = liftOffered ? offered : 0U;
    static bool grabTold = false;
    if (grabOffered != grabTold) {
        grabTold = grabOffered;
        if (grabOffered) Trace("TRIAEVUM_VR the game offers a grab (push/pull) of the wall Link faces (the trigger holds it)%s\n", "");
    }
    // Tests: TRIAEVUM_VR_TEST_HOLD=<seconds>: the dominant trigger pulled by itself whenever something to lift is within
    // the hand's reach, held that long once it is lifted, then let go as soon as the hand moves at 1.5 m/s or more (a
    // fake hands' stroke: the throw) or 3 s later still (a drop).
    static const float testHold = [] {
        const char* value = std::getenv("TRIAEVUM_VR_TEST_HOLD");
        return value != nullptr ? std::strtof(value, nullptr) : -1.0F;
    }();
    static double testLifted = -1.0;
    static bool testLetGo = false;   // One lift a run: what is thrown is not reached for again
    bool testDown = false;
    if (testHold >= 0.0F) {
        if (carrying) {
            if (testLifted < 0.0) testLifted = now;
            float v[3], speed = 0.0F;
            const double held = now - testLifted;
            testDown = held < testHold || (held < testHold + 3.0 && !(HandThrowOf(dominant, v, &speed) && speed >= 1.5F));
        } else {
            if (testLifted >= 0.0) testLetGo = true;
            testLifted = -1.0;
            Fast::Vr::HandSample hand;
            float at[3];
            if (!testLetGo && k.Target == 0U && k.Carried == 0U && Fast::Vr::LatestHand(dominant, &hand) && hand.Valid &&
                VrTrackingPointToWorld(hand.Grip.Position, at))
                for (uint32_t category = 0; category < 12U && !testDown; ++category) {
                    uint32_t actor = 0U;
                    if (!memory.Read32(play + 0x208CU + 0x0CU + category * 8U + 4U, &actor)) continue;
                    for (int guard = 0; actor != 0U && guard < 256 && !testDown; ++guard) {
                        uint32_t word = 0U, parent = 0U, next = 0U, bits[3] = {};
                        if (!memory.Read32(actor, &word) || !memory.Read32(actor + 0x124U, &parent) ||
                            !memory.Read32(actor + 0x130U, &next) || !memory.Read32(actor + 0x28U, &bits[0]) ||
                            !memory.Read32(actor + 0x2CU, &bits[1]) || !memory.Read32(actor + 0x30U, &bits[2]))
                            break;
                        const float d[3] = {at[0] - std::bit_cast<float>(bits[0]), at[1] - (std::bit_cast<float>(bits[1]) + 10.0F),
                                            at[2] - std::bit_cast<float>(bits[2])};
                        testDown = parent == 0U && Carriable(static_cast<uint16_t>(word & 0xFFFFU)) &&
                                   std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) < 40.0F;
                        actor = next;
                    }
                }
        }
    }
    bool pressed[2], released[2];
    for (int side = 0; side < 2; ++side) {
        float value = side == Fast::Vr::kRightHand ? controls.RightTrigger : controls.LeftTrigger;
        if (testHold >= 0.0F && side == dominant) value = testDown ? 1.0F : 0.0F;
        const bool down = value > 0.65F || (k.TriggerHeld[side] && value >= 0.25F);
        // Not the bow hand's press over its shoulder: that is the bow's.
        pressed[side] = down && !k.TriggerHeld[side] && !(side != dominant && gOffAtShoulder);
        released[side] = !down && k.TriggerHeld[side];
        k.TriggerHeld[side] = down;
    }
    // Princess Ruto in both hands (RutoAtHands): both triggers pulled together hold her; letting either go with the
    // hands moving at 0.5 m/s or more throws her with their mean velocity (let go at once, as anything thrown by
    // hand), slower puts her down by the game's own A (Link sets her down where he stands, as the game allows).
    static uint32_t rutoHeld = 0U;
    static bool rutoBoth = false;
    // Tests: TRIAEVUM_VR_TEST_TALK=1 taps A every 1.2 s while Link carries nothing (a talk through, then the game's lift);
    // TRIAEVUM_VR_TEST_DUMP_AFTER_LIFT=<seconds>: the numbered picture dumps begin that long after Ruto is lifted.
    static const bool testTalk = std::getenv("TRIAEVUM_VR_TEST_TALK") != nullptr;
    if (static double lastTap = 0.0; testTalk && !carrying && now - lastTap > 1.2) {
        lastTap = now;
        k.TapFrom = now, k.TapUntil = now + 0.15;
    }
    // Tests: TRIAEVUM_VR_TEST_DOOR="<room>:<room>": 6 s after Princess Ruto is lifted Link is put before the door between
    // those rooms (the scene's transition list, play + 0x5B8C: rooms s8 +0/+2, x y z s16 +6, yaw s16 +0xC), on the first
    // room's side and facing it, and A is tapped until the game takes him through. TRIAEVUM_VR_RUTO_DOOR_TRACE=1: her
    // carry each game frame as it changes (Link's stateFlags1, his held actor, her parent and action, the room) and her
    // place against his twice a second, for 20 s after the door.
    {
        static uint32_t ruto = 0U;
        static double liftedAt = -1.0, doorAt = -1.0, tapAt = -1.0;
        static int taps = 0;
        if (uint32_t heldId = 0U; carrying && memory.Read32(held, &heldId) && (heldId & 0xFFFFU) == 0x00A1U) {
            if (ruto != held) ruto = held, liftedAt = now;
        }
        static const char* const door = std::getenv("TRIAEVUM_VR_TEST_DOOR");
        int roomA = -1, roomB = -1;
        if (door != nullptr && std::sscanf(door, "%d:%d", &roomA, &roomB) == 2 && ruto != 0U && carrying && held == ruto && doorAt < 0.0 &&
            liftedAt >= 0.0 && now - liftedAt > 6.0) {
            uint32_t list = 0U;
            uint8_t count = 0U;
            if (memory.Read32(play + 0x5B8CU, &list) && list != 0U && memory.Read8(play + 0x5B88U, &count))
                for (uint32_t index = 0U; index < count; ++index) {
                    uint8_t a = 0U, b = 0U;
                    uint16_t xyz[3] = {}, yaw = 0U;
                    const uint32_t entry = list + 16U * index;
                    if (!memory.Read8(entry, &a) || !memory.Read8(entry + 2U, &b) || !memory.Read16(entry + 6U, &xyz[0]) ||
                        !memory.Read16(entry + 8U, &xyz[1]) || !memory.Read16(entry + 10U, &xyz[2]) || !memory.Read16(entry + 12U, &yaw))
                        break;
                    const int front = static_cast<int8_t>(a), back = static_cast<int8_t>(b);
                    if (!((front == roomA && back == roomB) || (front == roomB && back == roomA))) continue;
                    const float angle = static_cast<float>(static_cast<int16_t>(yaw)) * (3.14159265358979F / 32768.0F);
                    const float side = front == roomA ? -1.0F : 1.0F;   // The door's first room lies behind its facing (-z)
                    const float to[3] = {static_cast<int16_t>(xyz[0]) + std::sin(angle) * 45.0F * side, static_cast<float>(static_cast<int16_t>(xyz[1])),
                                         static_cast<int16_t>(xyz[2]) + std::cos(angle) * 45.0F * side};
                    const uint16_t facing = static_cast<uint16_t>(static_cast<int16_t>(std::lround(
                        std::atan2(static_cast<int16_t>(xyz[0]) - to[0], static_cast<int16_t>(xyz[2]) - to[2]) * (32768.0F / 3.14159265358979F))));
                    for (uint32_t base : {0x28U, 0x108U})
                        for (int axis = 0; axis < 3; ++axis)
                            (void)memory.Write32(player + base + static_cast<uint32_t>(axis) * 4U, std::bit_cast<uint32_t>(to[axis]));
                    for (uint32_t offset : {0x36U, 0xBEU, 0x2220U}) (void)memory.Write16(player + offset, facing);
                    std::fprintf(stderr, "TRIAEVUM_VR test door: rooms %d|%d (entry %u, id 0x%03X) at %d %d %d yaw 0x%04X; Link put at %.0f %.0f %.0f\n",
                                 front, back, index, 0U, static_cast<int16_t>(xyz[0]), static_cast<int16_t>(xyz[1]), static_cast<int16_t>(xyz[2]),
                                 yaw, to[0], to[1], to[2]);
                    doorAt = now, tapAt = now + 1.0;
                    break;
                }
        }
        uint8_t doorType = 0U;
        (void)memory.Read8(player + 0x12A4U, &doorType);
        static bool through = false;   // The game has begun the door: no more taps (A would then put her down)
        if (doorAt >= 0.0 && (gFlags1 & 0x20000000U) != 0U) through = true;
        if (doorAt >= 0.0 && !through && taps < 6 && now >= tapAt && carrying && doorType != 0U) {
            ++taps, tapAt = now + 0.6;
            k.TapFrom = now, k.TapUntil = now + 0.15;
            std::fprintf(stderr, "TRIAEVUM_VR test door: A tapped (door type %u)\n", doorType);
        }
        static const bool trace = std::getenv("TRIAEVUM_VR_RUTO_DOOR_TRACE") != nullptr;
        if (trace && ruto != 0U && (doorAt < 0.0 || now - doorAt < 20.0)) {
            uint32_t parent = 0U, action = 0U, bits[6] = {};
            uint8_t room = 0xFFU;
            (void)memory.Read32(ruto + 0x124U, &parent);
            (void)memory.Read32(ruto + 0xBBCU, &action);
            (void)memory.Read8(play + 0x4C30U, &room);
            for (uint32_t axis = 0U; axis < 3U; ++axis) {
                (void)memory.Read32(ruto + 0x28U + axis * 4U, &bits[axis]);
                (void)memory.Read32(player + 0x28U + axis * 4U, &bits[3 + axis]);
            }
            static uint32_t last[6] = {};
            const uint32_t state[6] = {flags, held, parent, action, room, doorType};
            static double posAt = -1.0;
            if (!std::equal(state, state + 6, last) || (doorAt >= 0.0 && now - posAt > 0.5)) {
                posAt = now;
                std::copy(state, state + 6, last);
                std::fprintf(stderr, "TRIAEVUM_VR ruto door trace %.2f s: sf1 0x%08X held 0x%08X her parent 0x%08X action %u room %d door %u; "
                             "her %.0f %.0f %.0f, Link %.0f %.0f %.0f; triggers %d %d both %d\n",
                             doorAt >= 0.0 ? now - doorAt : -1.0, flags, held, parent, action, static_cast<int8_t>(room), doorType,
                             std::bit_cast<float>(bits[0]), std::bit_cast<float>(bits[1]), std::bit_cast<float>(bits[2]),
                             std::bit_cast<float>(bits[3]), std::bit_cast<float>(bits[4]), std::bit_cast<float>(bits[5]),
                             k.TriggerHeld[0] ? 1 : 0, k.TriggerHeld[1] ? 1 : 0, rutoBoth ? 1 : 0);
            }
        }
    }
    // Princess Ruto in Link's arms is in her carried state (action +0xBBC 31 or 32, whose handler keeps her room as his,
    // +0xBDE). Set down (28) she instead checks each frame whether Link has left her room (0x319F20: the room she was
    // set down in, +0xBDD, against the current one) and calls him back (46), out of his arms, at the first door. If the
    // lift leaves her in 28 while he holds her, her carried state is set as the game's own lift sets it (0x3A6D5C).
    if (uint32_t heldId = 0U, action = 0U, parent = 0U; carrying && memory.Read32(held, &heldId) && (heldId & 0xFFFFU) == 0x00A1U &&
        memory.Read32(held + 0xBBCU, &action) && action == 28U && memory.Read32(held + 0x124U, &parent) && parent == player) {
        uint8_t room = 0U;
        if (memory.Read8(play + 0x4C30U, &room)) {
            (void)memory.Write8(held + 0xBDEU, room);
            (void)memory.Write32(held + 0xBBCU, 31U);
            std::fprintf(stderr, "TRIAEVUM_VR Ruto in Link's arms: her carried state (31) set, she was in her set-down state (room %d)\n",
                         static_cast<int8_t>(room));
        }
    }
    if (uint32_t heldId = 0U; carrying && memory.Read32(held, &heldId) && (heldId & 0xFFFFU) == 0x00A1U) {
        // Lifted by a trigger (the game's lift): from here her own two-trigger carry
        if (k.Target == held) std::fprintf(stderr, "TRIAEVUM_VR Princess Ruto lifted by the trigger (the game's lift)\n");
        k.Target = 0U;
        gGrab = {};
        gGrabHoldA.store(false);
        gGrabNear.store(true);
        if (rutoHeld != held) {
            rutoHeld = held, rutoBoth = false;
            Fast::Vr::HandSample clock;
            Trace("TRIAEVUM_VR Ruto lifted (the game's lift)%s\n", "");
            static bool firstLift = true;   // (tests: timed from the first lift of the run)
            if (const char* after = std::getenv("TRIAEVUM_VR_TEST_DUMP_AFTER_LIFT");
                firstLift && after != nullptr && Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock))
                Fast::Vr::DumpPicturesFrom(static_cast<float>(clock.Time) + std::strtof(after, nullptr));
            if (firstLift && Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock)) Fast::Vr::FakeHandSequenceFrom(static_cast<float>(clock.Time));
            firstLift = false;
        }
        if (k.TriggerHeld[0] && k.TriggerHeld[1] && !rutoBoth) {
            rutoBoth = true;
            Trace("TRIAEVUM_VR Ruto held by both triggers%s\n", "");
        }
        if (rutoBoth && (released[0] || released[1])) {
            rutoBoth = false;
            float v[2][3] = {}, speeds[2] = {};
            const bool ok = HandThrowOf(0, v[0], &speeds[0]) && HandThrowOf(1, v[1], &speeds[1]);
            float mean[3];
            for (int axis = 0; axis < 3; ++axis) mean[axis] = (v[0][axis] + v[1][axis]) * 0.5F;
            const float speed = std::sqrt(mean[0] * mean[0] + mean[1] * mean[1] + mean[2] * mean[2]) /
                                std::max(1.0F, Fast::Vr::UnitsPerMetre());
            Trace("TRIAEVUM_VR Ruto let go at %.1f m/s (the hands %.1f and %.1f)%s\n", speed, speeds[0], speeds[1],
                  ok && speed >= 0.5F ? ": thrown" : ": put down by the game");
            if (ok && speed >= 0.5F) {
                AskRelease(held, dominant, mean, speed);
            } else {
                k.TapFrom = now;
                k.TapUntil = now + 0.15;
            }
        }
        return;
    }
    if (rutoHeld != 0U) {   // Logged: how her carry ended
        uint8_t door = 0U;
        (void)memory.Read8(player + 0x12A4U, &door);
        std::fprintf(stderr, "TRIAEVUM_VR Ruto out of Link's arms (stateFlags1 0x%08X, door type %u%s)\n", flags, door,
                     now - k.TapUntil < 0.5 ? ", after the hands' put-down" : "");
    }
    rutoHeld = 0U, rutoBoth = false;
    const auto yawTo = [&](float x, float z) {
        constexpr float kToBinary = 32768.0F / 3.14159265358979F;
        return static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::atan2(x - link[0], z - link[2]) * kToBinary)));
    };
    const auto faceLink = [&](uint16_t yaw) {
        (void)memory.Write16(player + 0x36U, yaw);
        (void)memory.Write16(player + 0xBEU, yaw);
    };
    // A hand at the push/pull grab: A held while its trigger is (the stick pushes or pulls the block, as with A held);
    // let go, the grab lets go. A lift by the grab (the Golden Gauntlets pillar) is then carried as any lift.
    auto& g = gGrab;
    if (g.HoldA) {
        if (carrying) {
            uint32_t id = 0U;
            (void)memory.Read32(held, &id);
            std::fprintf(stderr, "TRIAEVUM_VR the trigger's grab lifted actor 0x%04X (carried; let go of the trigger to throw)\n",
                         id & 0xFFFFU);
            k.Carried = held, k.Hand = g.Hand, k.Target = 0U;
            g.HoldA = false;
        } else if (g.Hand < 0 || !k.TriggerHeld[g.Hand]) {
            std::fprintf(stderr, "TRIAEVUM_VR the trigger let go: the grab lets go (A up; Link at %.0f %.0f %.0f, stateFlags2 0x%08X)\n",
                         link[0], link[1], link[2], flags2);
            g.HoldA = false;
        }
    }
    if (g.Wall) {
        if (g.Hand < 0 || !k.TriggerHeld[g.Hand] || carrying) {
            g.Wall = false;
        } else if (grabOffered) {
            g.Wall = false, g.HoldA = true;
            std::fprintf(stderr, "TRIAEVUM_VR the game offers the grab now that Link faces the block: A held while the trigger is "
                         "(Link at %.0f %.0f %.0f)\n", link[0], link[1], link[2]);
        } else if (now > g.WallUntil) {
            g.Wall = false;
            std::fprintf(stderr, "TRIAEVUM_VR no grab offered by the game at this wall (not pushable from here, too far or too low)\n");
        } else if (dynaWall) {
            faceLink(static_cast<uint16_t>(wallYaw + 0x8000U));   // Square to the face the game finds
        }
    }
    gGrabHoldA.store(g.HoldA);
    // The boots gesture keeps off the triggers while a hand is at something to lift or grab (VrGrabNear).
    {
        bool atThing = carrying || k.Target != 0U || g.HoldA || g.Wall || liftOffered || grabOffered || dynaWall;
        for (int side = 0; side < 2 && !atThing; ++side) {
            Fast::Vr::HandSample hand;
            float at[3], distance = 1.0e9F;
            if (Fast::Vr::LatestHand(side, &hand) && hand.Valid && VrTrackingPointToWorld(hand.Grip.Position, at) &&
                NearestHandLiftable(memory, play, at, &distance) != 0U && distance < 30.0F)
                atThing = true;
        }
        gGrabNear.store(atThing);
    }
    // Lifted: the game holds it.
    if (k.Target != 0U) {
        if (carrying) {
            k.Carried = held;   // A bomb flower becomes a bomb in hand
            k.Target = 0U;
            Fast::Vr::HapticPulse(k.Hand, 0.25F);
            uint32_t id = 0U;
            (void)memory.Read32(held, &id);
            std::fprintf(stderr, "TRIAEVUM_VR lifted by hand (actor 0x%04X at 0x%08X)\n", id & 0xFFFFU, held);
        } else if (now > k.LiftUntil) {
            std::fprintf(stderr, "TRIAEVUM_VR not lifted (the game did not offer or lift it)\n");
            k.Target = 0U;
            k.Hand = -1;
        } else {
            // Link held facing it (from whatever side the hand reached it) until the game's own offer - its reach,
            // facing and strength tests - then the game's lift (A), once.
            uint32_t parent = 1U, bits[2] = {};
            if (memory.Read32(k.Target + 0x124U, &parent) && parent == 0U && memory.Read32(k.Target + 0x28U, &bits[0]) &&
                memory.Read32(k.Target + 0x30U, &bits[1]) &&
                std::hypot(std::bit_cast<float>(bits[0]) - link[0], std::bit_cast<float>(bits[1]) - link[2]) > 1.0F)
                faceLink(yawTo(std::bit_cast<float>(bits[0]), std::bit_cast<float>(bits[1])));
            if (g.Native && !g.Tapped && liftOffered && offered == k.Target) {
                g.Tapped = true;
                k.TapFrom = now;
                k.TapUntil = now + 0.15;
                std::fprintf(stderr, "TRIAEVUM_VR the game offers it now that Link faces it: the game's lift (A)\n");
            }
        }
        return;
    }
    if (k.Carried != 0U) {
        if (!carrying || held != k.Carried) {   // Put down, thrown by the game, or gone
            k.Carried = 0U;
            k.Hand = -1;
            return;
        }
        if (k.Hand >= 0 && released[k.Hand]) {
            float speed = 0.0F;
            const bool thrown = HandThrowOf(k.Hand, k.Velocity, &speed);
            uint32_t id = 0U;
            uint16_t params = 0U;
            // A big rock or the Golden Gauntlets pillar (0x92): Link's own heave
            const bool heavy = memory.Read32(held, &id) && memory.Read16(held + 0x1CU, &params) &&
                               (((id & 0xFFFFU) == 0x014EU && (params & 0xFU) == 1U) || (id & 0xFFFFU) == 0x0092U);
            std::fprintf(stderr, "TRIAEVUM_VR let go of what was lifted at %.1f m/s%s\n", speed, heavy ? " (a heavy one: the game's throw)" : "");
            if (heavy) {
                // A big rock: Link's own heave (A), then the hand's velocity on it.
                if (thrown && (id & 0xFFFFU) == 0x014EU) {
                    if (speed < 0.5F)
                        for (float& axis : k.Velocity) axis = 0.0F;
                    k.Thrown = k.Carried;
                    k.ThrowTime = now;
                }
                k.TapFrom = now;
                k.TapUntil = now + 0.15;
            } else {
                // Anything else leaves the hand at once (ApplyVrThrow, between frames).
                AskRelease(k.Carried, k.Hand, thrown ? k.Velocity : nullptr, thrown ? speed : 0.0F);
            }
            k.Carried = 0U;
            k.Hand = -1;
        }
        return;
    }
    if ((liftOffered || grabOffered) && Fast::Vr::CurrentSettings().GrabCue && !carrying && !g.HoldA &&
        !g.Wall && !(flags & 0x800U) && !pressed[0] && !pressed[1])
        UpdateGrabCue(memory, play, player, link, liftOffered ? offered : 0U, grabOffered, bgCheck, wallBg, dominant);
    if (carrying || g.HoldA || g.Wall) return;   // The game's own lift, or a grab held
    // A free hand's trigger at something to lift: the off hand (no shield in it), or the dominant one with nothing in
    // it (no sword, nothing from the wheel). Else what the game's A would lift here (its Pick up), else the push/pull
    // grab of a block's face - for that the shield hand's trigger too.
    for (int side = 0; side < 2; ++side) {
        if (!pressed[side]) continue;
        const bool free = side == dominant ? gHeldAction == 0U && VrWheel().Selected < 0 && !gBow.Owns && !gThrow.Owns
                                           : !gCombat.ShieldInHand;
        const bool grabHand = free || side != dominant;
        Fast::Vr::HandSample hand;
        float at[3];
        if (!grabHand || !Fast::Vr::LatestHand(side, &hand) || !hand.Valid || !VrTrackingPointToWorld(hand.Grip.Position, at))
            continue;
        float bestDistance = 1.0e9F;
        uint32_t best = free ? NearestHandLiftable(memory, play, at, &bestDistance) : 0U;
        const float nearest = bestDistance;
        if (bestDistance >= 22.0F) best = 0U;   // Units (55 cm): the hand at the object
        bool fromOffer = false;
        if (best == 0U && free && liftOffered) best = offered, fromOffer = true;   // The game's Pick up
        if (best == 0U) {
            // The push/pull grab: the game offers it (A held, as A would), or Link's body touches an actor's wall (a
            // block, an Armos statue) on the hand's side: Link is turned square to it until the game offers its grab.
            const float into = static_cast<float>(static_cast<int16_t>(wallYaw + 0x8000U)) * (3.14159265358979F / 32768.0F);
            const float side2[2] = {at[0] - link[0], at[2] - link[2]};
            const bool handTowards = side2[0] * std::sin(into) + side2[1] * std::cos(into) > 0.0F &&
                                     std::hypot(side2[0], side2[1]) < 1.2F * std::max(1.0F, Fast::Vr::UnitsPerMetre());
            if (grabOffered) {
                g = {}, g.Hand = side, g.HoldA = true;
                gGrabHoldA.store(true);
                std::fprintf(stderr, "TRIAEVUM_VR the trigger (%s hand) holds the game's grab: A held while it is (Link at %.0f %.0f %.0f)\n",
                             side == Fast::Vr::kRightHand ? "right" : "left", link[0], link[1], link[2]);
                return;
            }
            if (dynaWall && handTowards) {
                g = {}, g.Hand = side, g.Wall = true, g.WallUntil = now + 0.5;
                uint16_t shapeYaw = 0U;
                (void)memory.Read16(player + 0xBEU, &shapeYaw);
                const uint16_t square = static_cast<uint16_t>(wallYaw + 0x8000U);
                faceLink(square);
                std::fprintf(stderr, "TRIAEVUM_VR the trigger (%s hand) at an actor's wall (bgId %u, bgCheck 0x%04X): Link turned "
                             "from 0x%04X to face it (0x%04X), waiting for the game's grab\n",
                             side == Fast::Vr::kRightHand ? "right" : "left", wallBg, bgCheck, shapeYaw, square);
                return;
            }
            std::fprintf(stderr, "TRIAEVUM_VR a hand's trigger: nothing to lift or grab (nearest to lift %.0f units%s; hand %.0f %.0f %.0f, "
                         "Link %.0f %.0f %.0f; wall bgCheck 0x%04X bgId %u)\n",
                         nearest, free ? "" : ", the hand not free", at[0], at[1], at[2], link[0], link[1], link[2], bgCheck, wallBg);
            continue;
        }
        uint32_t bits[3] = {};
        float to[2] = {0.0F, 0.0F};
        if (memory.Read32(best + 0x28U, &bits[0]) && memory.Read32(best + 0x30U, &bits[2])) {
            to[0] = std::bit_cast<float>(bits[0]) - link[0];
            to[1] = std::bit_cast<float>(bits[2]) - link[2];
        }
        uint32_t id = 0U;
        uint16_t params = 0U;
        (void)memory.Read32(best, &id);
        (void)memory.Read16(best + 0x1CU, &params);
        // Majora's Mask VR's MMVR_AttachCarryActor: in the hands at once, with no lift (ApplyVrCarryAttach, between
        // frames) - except a bomb flower (its bomb grows as it is lifted), a big rock (its strength test), Princess Ruto
        // and anything else the game offers, which go by the game's own lift (A, once the game offers it).
        const uint32_t kind = id & 0xFFFFU;
        const bool nativeLift = !Carriable(static_cast<uint16_t>(kind)) || kind == 0x004CU || (kind == 0x014EU && (params & 0xFU) == 1U);
        // The game lifts what is within about 30 units of Link (his feet); an arm's reach is more, so a small thing comes
        // to him (Majora's Mask VR brings it to the hand), 24 units ahead. Not Princess Ruto, nor what the game offers.
        const float apart = std::hypot(to[0], to[1]);
        if (apart > 26.0F && !fromOffer && kind != 0x00A1U) {
            const float scale = 24.0F / apart;
            (void)memory.Write32(best + 0x28U, std::bit_cast<uint32_t>(link[0] + to[0] * scale));
            (void)memory.Write32(best + 0x30U, std::bit_cast<uint32_t>(link[2] + to[1] * scale));
        }
        uint16_t shapeYaw = 0U;
        (void)memory.Read16(player + 0xBEU, &shapeYaw);
        if (apart > 1.0F) faceLink(yawTo(link[0] + to[0], link[2] + to[1]));
        k.Target = best;
        k.Hand = side;
        k.LiftUntil = now + 0.8;
        g = {}, g.Hand = side, g.Native = nativeLift;
        std::fprintf(stderr, "TRIAEVUM_VR the trigger (%s hand) reaching for actor 0x%04X, %.0f units from the hand%s: Link turned from "
                     "0x%04X to 0x%04X (%s)\n",
                     side == Fast::Vr::kRightHand ? "right" : "left", kind, fromOffer ? nearest : bestDistance,
                     fromOffer ? " (the game's Pick up)" : "", shapeYaw, apart > 1.0F ? yawTo(link[0] + to[0], link[2] + to[1]) : shapeYaw,
                     nativeLift ? "the game's lift once it offers it" : "straight into the hands");
        if (nativeLift) {
            if (liftOffered && offered == best) {   // Offered already: A now
                g.Tapped = true;
                k.TapFrom = now + 0.03;
                k.TapUntil = now + 0.18;
            }
        } else {
            gCarryAttach = best;
            gCarryAttachUntil = now + 0.8;
        }
        return;
    }
    // Tests: TRIAEVUM_VR_TEST_NEAR=1 (or a distance above 1) moves Link, once, to 32 units in front of the nearest
    // thing to lift within 1000 units (or that distance), facing it.
    static bool movedNear = false;
    static float nearTo[3] = {};
    static uint16_t nearYaw = 0U;
    static double nearUntil = -1.0;
    if (movedNear && now < nearUntil && !k.TriggerHeld[0] && !k.TriggerHeld[1]) {   // Held there until a reach: the room's collision pushes him
        for (uint32_t base : {0x28U, 0x108U})
            for (int axis = 0; axis < 3; ++axis)
                (void)memory.Write32(player + base + static_cast<uint32_t>(axis) * 4U, std::bit_cast<uint32_t>(nearTo[axis]));
        (void)memory.Write16(player + 0x36U, nearYaw);
        (void)memory.Write16(player + 0xBEU, nearYaw);
    }
    // Tests: TRIAEVUM_VR_TEST_AIR="<seconds>:<units>" lifts Link that far up once, at that fake-clock time (the Hover
    // Boots' hover: walking on with them on).
    if (static const char* const air = std::getenv("TRIAEVUM_VR_TEST_AIR"); air != nullptr) {
        static bool lifted = false;
        float at = 0.0F, units = 0.0F;
        Fast::Vr::HandSample clock;
        if (!lifted && std::sscanf(air, "%f:%f", &at, &units) == 2 && Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) &&
            clock.Time >= at) {
            lifted = true;
            for (uint32_t base : {0x2CU, 0x10CU}) {
                uint32_t y = 0U;
                if (memory.Read32(player + base, &y))
                    (void)memory.Write32(player + base, std::bit_cast<uint32_t>(std::bit_cast<float>(y) + units));
            }
            std::fprintf(stderr, "TRIAEVUM_VR test: Link lifted %.0f units into the air\n", units);
        }
        static int traced = 0;
        if (lifted && traced < 900) {   // Where he is and bgCheckFlags, every 10th frame for 900
            ++traced;
            uint32_t x = 0U, y = 0U, z = 0U;
            uint16_t flags = 0U;
            (void)memory.Read32(player + 0x28U, &x);
            (void)memory.Read32(player + 0x2CU, &y);
            (void)memory.Read32(player + 0x30U, &z);
            (void)memory.Read16(player + 0x90U, &flags);
            uint32_t flags1 = 0U, prevX = 0U;
            int8_t room = 0;
            (void)memory.Read32(player + 0x1710U, &flags1);
            (void)memory.Read32(player + 0x108U, &prevX);
            (void)memory.Read8(play + 0x4C30U, reinterpret_cast<uint8_t*>(&room));   // The current room
            if (traced % 10 == 1)
                std::fprintf(stderr, "TRIAEVUM_VR test air %d: at %.1f %.1f %.1f, bgCheck 0x%04X, flags1 0x%08X, room %d, prev x %.1f\n", traced,
                             std::bit_cast<float>(x), std::bit_cast<float>(y), std::bit_cast<float>(z), flags, flags1, room,
                             std::bit_cast<float>(prevX));
        }
    }
    // Tests: TRIAEVUM_VR_TEST_PIN="<x>,<y>,<z>:<from>:<until>" holds Link there between those fake-clock times (a place
    // in another room of the scene, which the game would otherwise take him back from)
    if (static const char* const pin = std::getenv("TRIAEVUM_VR_TEST_PIN"); pin != nullptr) {
        float to[3] = {}, from = 0.0F, until = 0.0F;
        Fast::Vr::HandSample clock;
        if (std::sscanf(pin, "%f,%f,%f:%f:%f", &to[0], &to[1], &to[2], &from, &until) == 5 &&
            Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) && clock.Time >= from && clock.Time < until) {
            uint32_t flags1 = 0U;
            (void)memory.Read32(player + 0x1710U, &flags1);
            if ((flags1 & 0x800U) == 0U)   // Not while carrying: the game's own lift and put-down move him a little
                for (uint32_t base : {0x28U, 0x108U})
                    for (int axis = 0; axis < 3; ++axis)
                        (void)memory.Write32(player + base + static_cast<uint32_t>(axis) * 4U, std::bit_cast<uint32_t>(to[axis]));
        }
    }
    // Tests: TRIAEVUM_VR_TEST_FETCH="<id hex>:<from>:<ahead>[:<every>]" brings the first actor of that id to that many units in
    // front of Link, on his floor (its place and home), once at that fake-clock time and held there for 2 s (an actor of
    // a room loaded beside his, met where he stands: Princess Ruto in Jabu-Jabu's B1), once he stands on a floor (again
    // every that many seconds: after her talk she is a step away). An id of eight digits starts with the actor's params.
    if (static const char* const fetch = std::getenv("TRIAEVUM_VR_TEST_FETCH"); fetch != nullptr) {
        static double fetchedAt = -1.0;
        static uint32_t fetched = 0U;
        unsigned fetchId = 0U;
        float from = 0.0F, ahead = 0.0F, every = 0.0F;
        Fast::Vr::HandSample clock;
        if (std::sscanf(fetch, "%x:%f:%f:%f", &fetchId, &from, &ahead, &every) >= 3 && Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) &&
            clock.Time >= from) {
            uint32_t found = 0U;
            for (uint32_t category = 0; category < 12U && found == 0U; ++category) {
                uint32_t actor = 0U;
                if (!memory.Read32(play + 0x208CU + 0x0CU + category * 8U + 4U, &actor)) continue;
                for (int guard = 0; actor != 0U && guard < 256 && found == 0U; ++guard) {
                    uint32_t word = 0U;
                    uint16_t kind = 0U;
                    if (memory.Read32(actor, &word) && (word & 0xFFFFU) == (fetchId & 0xFFFFU) &&
                        (fetchId <= 0xFFFFU || (memory.Read16(actor + 0x1CU, &kind) && kind == fetchId >> 16U))) found = actor;
                    else if (!memory.Read32(actor + 0x130U, &actor)) break;
                }
            }
            uint32_t bits[3] = {}, flags1 = 0U;
            uint16_t yaw = 0U, touching = 0U;
            (void)memory.Read32(player + 0x1710U, &flags1);
            (void)memory.Read16(player + 0x90U, &touching);
            const bool ready = found != 0U && (touching & 1U) != 0U && (flags1 & 0x800U) == 0U;   // On a floor, carrying nothing
            // Again only while it stands still a step or more away (not on its way somewhere)
            bool away = false;
            if (uint32_t at[3] = {}, there[3] = {}, speed = 0U; ready && every > 0.0F && memory.Read32(found + 0x6CU, &speed) &&
                std::fabs(std::bit_cast<float>(speed)) < 0.1F && memory.Read32(found + 0x28U, &there[0]) &&
                memory.Read32(found + 0x30U, &there[2]) && memory.Read32(player + 0x28U, &at[0]) && memory.Read32(player + 0x30U, &at[2]))
                away = std::hypot(std::bit_cast<float>(there[0]) - std::bit_cast<float>(at[0]),
                                  std::bit_cast<float>(there[2]) - std::bit_cast<float>(at[2])) > ahead + 12.0F;
            if (ready && (found != fetched || (away && clock.Time > fetchedAt + every))) {   // Each of them once (or again every that often)
                fetched = found, fetchedAt = clock.Time;
                std::fprintf(stderr, "TRIAEVUM_VR test fetch: actor 0x%X (0x%08X) brought before Link\n", fetchId, found);
            }
            if (ready && found == fetched && clock.Time < fetchedAt + 2.0 && memory.Read32(player + 0x28U, &bits[0]) &&
                memory.Read32(player + 0x2CU, &bits[1]) && memory.Read32(player + 0x30U, &bits[2]) && memory.Read16(player + 0xBEU, &yaw)) {
                const float angle = static_cast<float>(static_cast<int16_t>(yaw)) * (3.14159265358979F / 32768.0F);
                const float to[3] = {std::bit_cast<float>(bits[0]) + std::sin(angle) * ahead, std::bit_cast<float>(bits[1]),
                                     std::bit_cast<float>(bits[2]) + std::cos(angle) * ahead};
                for (uint32_t base : {0x08U, 0x28U, 0x108U})
                    for (int axis = 0; axis < 3; ++axis)
                        (void)memory.Write32(found + base + static_cast<uint32_t>(axis) * 4U, std::bit_cast<uint32_t>(to[axis]));
                (void)memory.Write16(found + 0x36U, static_cast<uint16_t>(yaw + 0x8000U));   // Facing him
                (void)memory.Write16(found + 0xBEU, static_cast<uint16_t>(yaw + 0x8000U));
            } else if (found == 0U) {
                static double toldAt = -10.0;
                if (clock.Time - toldAt > 3.0) {
                    toldAt = clock.Time;
                    std::fprintf(stderr, "TRIAEVUM_VR test fetch: no actor 0x%X in the area yet\n", fetchId);
                }
            }
        }
    }
    static const bool testNear = std::getenv("TRIAEVUM_VR_TEST_NEAR") != nullptr;
    // TRIAEVUM_VR_TEST_NEAR_ID=<hex id>: only that kind of thing, a rock 14E or a pot 111.
    static const uint32_t testNearId = [] {
        const char* value = std::getenv("TRIAEVUM_VR_TEST_NEAR_ID");
        return value != nullptr ? static_cast<uint32_t>(std::strtoul(value, nullptr, 16)) : 0U;
    }();
    if (!movedNear && testNear) {
        uint32_t px = 0U, pz = 0U, best = 0U;
        float bestDistance = std::max(1000.0F, std::strtof(std::getenv("TRIAEVUM_VR_TEST_NEAR"), nullptr)), bx = 0.0F, by = 0.0F, bz = 0.0F;
        (void)memory.Read32(player + 0x28U, &px);
        (void)memory.Read32(player + 0x30U, &pz);
        for (uint32_t category = 0; category < 12U; ++category) {
            uint32_t actor = 0U;
            if (!memory.Read32(play + 0x208CU + 0x0CU + category * 8U + 4U, &actor)) continue;
            for (int guard = 0; actor != 0U && guard < 256; ++guard) {
                uint32_t word = 0U, next = 0U, x = 0U, y = 0U, z = 0U;
                if (!memory.Read32(actor, &word) || !memory.Read32(actor + 0x130U, &next) || !memory.Read32(actor + 0x28U, &x) ||
                    !memory.Read32(actor + 0x2CU, &y) || !memory.Read32(actor + 0x30U, &z))
                    break;
                const float distance = std::hypot(std::bit_cast<float>(x) - std::bit_cast<float>(px),
                                                  std::bit_cast<float>(z) - std::bit_cast<float>(pz));
                if (Carriable(static_cast<uint16_t>(word & 0xFFFFU)) && (testNearId == 0U || (word & 0xFFFFU) == testNearId) &&
                    distance < bestDistance) {
                    bestDistance = distance;
                    best = actor;
                    bx = std::bit_cast<float>(x), by = std::bit_cast<float>(y), bz = std::bit_cast<float>(z);
                }
                actor = next;
            }
        }
        if (best != 0U) {
            movedNear = true;
            // Along the view's heading: the hands reach out that way.
            float heading = 0.0F;
            float dx = bx - std::bit_cast<float>(px), dz = bz - std::bit_cast<float>(pz);
            if (VrBodyHeading(&heading)) dx = std::sin(heading), dz = std::cos(heading);
            const float length = std::max(1.0e-3F, std::hypot(dx, dz));
            const float to[3] = {bx - dx / length * 32.0F, by, bz - dz / length * 32.0F};
            for (uint32_t base : {0x28U, 0x108U})
                for (int axis = 0; axis < 3; ++axis)
                    (void)memory.Write32(player + base + static_cast<uint32_t>(axis) * 4U, std::bit_cast<uint32_t>(to[axis]));
            constexpr float kToBinary = 32768.0F / 3.14159265358979F;
            const auto yaw = static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::atan2(dx, dz) * kToBinary)));
            (void)memory.Write16(player + 0x36U, yaw);
            (void)memory.Write16(player + 0xBEU, yaw);
            for (int axis = 0; axis < 3; ++axis) nearTo[axis] = to[axis];
            nearYaw = yaw;
            nearUntil = now + 30.0;
            std::fprintf(stderr, "TRIAEVUM_VR test: Link moved to %.0f %.0f %.0f, 32 units from a thing to lift at %.0f %.0f %.0f "
                         "(%.0f away before)\n", to[0], to[1], to[2], bx, by, bz, bestDistance);
        }
    }
    // TRIAEVUM_VR_CARRY_TRACE: what there is to lift within 300 units, every 3 s.
    static const bool carryTrace = std::getenv("TRIAEVUM_VR_CARRY_TRACE") != nullptr;
    static double nextList = 0.0;
    if (carryTrace && now > nextList) {
        nextList = now + 3.0;
        uint32_t px = 0U, py = 0U, pz = 0U;
        (void)memory.Read32(player + 0x28U, &px);
        (void)memory.Read32(player + 0x2CU, &py);
        (void)memory.Read32(player + 0x30U, &pz);
        std::string list;
        for (uint32_t category = 0; category < 12U; ++category) {
            uint32_t actor = 0U;
            if (!memory.Read32(play + 0x208CU + 0x0CU + category * 8U + 4U, &actor)) continue;
            for (int guard = 0; actor != 0U && guard < 256; ++guard) {
                uint32_t word = 0U, next = 0U, x = 0U, z = 0U;
                if (!memory.Read32(actor, &word) || !memory.Read32(actor + 0x130U, &next) ||
                    !memory.Read32(actor + 0x28U, &x) || !memory.Read32(actor + 0x30U, &z))
                    break;
                const float distance = std::hypot(std::bit_cast<float>(x) - std::bit_cast<float>(px),
                                                  std::bit_cast<float>(z) - std::bit_cast<float>(pz));
                if ((Carriable(static_cast<uint16_t>(word & 0xFFFFU)) || (word & 0xFFFFU) == 0x00A1U) && distance < 300.0F) {
                    uint32_t y = 0U;
                    (void)memory.Read32(actor + 0x2CU, &y);
                    list += " 0x" + std::to_string(word & 0xFFFFU) + "@" + std::to_string(static_cast<int>(distance)) + "(y " +
                            std::to_string(static_cast<int>(std::bit_cast<float>(y))) + ")";
                }
                actor = next;
            }
        }
        std::fprintf(stderr, "TRIAEVUM_VR carriable near Link at %.0f %.0f %.0f (id@units, ids decimal):%s\n", std::bit_cast<float>(px),
                     std::bit_cast<float>(py), std::bit_cast<float>(pz), list.c_str());
    }
}

// The head's yaw frame in tracking space: its level forward and right.
bool HeadLevelAxes(float forward[3], float right[3]) {
    Fast::Vr::HeadState head;
    if (!Fast::Vr::LatestHead(&head)) return false;
    const float back[3] = {0.0F, 0.0F, -1.0F};
    float f[3];
    Fast::Vr::Rotate(head.Head.Orientation, back, f);
    const float length = std::hypot(f[0], f[2]);
    if (length < 1.0e-3F) return false;
    forward[0] = f[0] / length, forward[1] = 0.0F, forward[2] = f[2] / length;
    right[0] = -forward[2], right[1] = 0.0F, right[2] = forward[0];
    return true;
}

void UpdateClimb(bool firstPerson) {
    auto& g = gClimb;
    const double now = Now();
    // On a ladder or a vine (stateFlags1 0x200000), or hanging from a ledge (0x2000).
    const bool climbing = firstPerson && Fast::Vr::CurrentSettings().HandClimb && (gFlags1 & 0x00202000U) != 0U;
    Fast::Vr::ControllerState controls;
    float forward[3], right[3];
    if (!climbing || !CombatControls(&controls) || !HeadLevelAxes(forward, right)) {
        if (g.Active) Trace("TRIAEVUM_VR climbing ended%s\n", "");
        g = ClimbByHand{};
        return;
    }
    if (!g.Active) Trace("TRIAEVUM_VR climbing (flags 0x%08X): the hands climb%s\n", gFlags1, "");
    g.Active = true;
    float up = 0.0F, side = 0.0F;
    int grabbing = 0;
    for (int hand = 0; hand < 2; ++hand) {
        const float trigger = hand == Fast::Vr::kRightHand ? controls.RightTrigger : controls.LeftTrigger;
        const bool grab = trigger > 0.65F || (g.Grabbed[hand] && trigger >= 0.25F);
        if (grab && !g.Grabbed[hand]) Fast::Vr::HapticPulse(hand, 0.15F);
        g.Grabbed[hand] = grab;
        Fast::Vr::HandSample sample;
        if (!grab || !Fast::Vr::LatestHand(hand, &sample) || !sample.VelocityValid) continue;
        ++grabbing;
        up += -sample.Velocity[1];
        side += -(sample.Velocity[0] * right[0] + sample.Velocity[2] * right[2]);
    }
    if (grabbing == 0) {
        // As in Majora's Mask VR, there is no stick climbing: both hands letting go after a grab takes Link off the
        // wall (the game's A) - unless he has just pulled up, when 0.1 s is left for the game's climb over the top, the
        // pull kept.
        if (g.EverGrabbed) {
            if (g.DropAt < 0.0) g.DropAt = now + (g.Stick[1] > 0.2F && now <= g.HoldUntil ? 0.1 : 0.0);
            if (now < g.DropAt) return;
            gClimbTapUntil = now + 0.15;
            g.EverGrabbed = false;
            g.DropAt = -1.0;
            Trace("TRIAEVUM_VR climbing: both hands let go, off the wall%s\n", "");
        }
        g.Stick[0] = g.Stick[1] = 0.0F;
        return;
    }
    g.EverGrabbed = true;
    g.DropAt = -1.0;
    up /= static_cast<float>(grabbing);
    side /= static_cast<float>(grabbing);
    // Majora's Mask VR's 1.5 gain and 5 cm/s dead zone; the game's full climb is at about 1 m/s.
    constexpr float kGain = 1.5F, kDead = 0.05F;
    const bool moving = std::abs(up) > kDead || std::abs(side) > kDead;
    if (moving) {
        // One way at a time, the pull's larger part, so that reaching sideways moves Link along the wall as readily
        // as up it: the game's wall climb goes sideways only while its stick has no up or down at all, and a hand's pull
        // across always has a little of both. Across counts a little less than up or down, so a climb up does not turn
        // into a side step by a hand's drift.
        const bool across = std::abs(side) > std::abs(up) * 1.25F;
        g.Stick[1] = across ? 0.0F : std::clamp(up * kGain, -1.0F, 1.0F);
        g.Stick[0] = across ? std::clamp(side * kGain * 1.5F, -1.0F, 1.0F) : 0.0F;
        g.HoldUntil = now + (across ? 0.35 : 0.2);
    } else if (now > g.HoldUntil) {
        g.Stick[0] = g.Stick[1] = 0.0F;
    }
}

void UpdateDive(bool firstPerson) {
    // Swimming (stateFlags1 0x8000000) on the surface (not under, stateFlags2 0x400), looking steeply down (40 degrees)
    // and pushing forward: the game's dive (A), once every second and a half.
    if (!firstPerson || (gFlags1 & 0x08000000U) == 0U || (gFlags2 & 0x400U) != 0U) return;
    Fast::Vr::HeadState head;
    Fast::Vr::ControllerState controls;
    if (!Fast::Vr::LatestHead(&head) || !CombatControls(&controls)) return;
    const float back[3] = {0.0F, 0.0F, -1.0F};
    float f[3];
    Fast::Vr::Rotate(head.Head.Orientation, back, f);
    const double now = Now();
    if (f[1] < -0.64F && controls.LeftStick[1] > 0.5F && now > gDiveNext) {
        gDiveTapUntil = now + 0.15;
        gDiveNext = now + 1.5;
        Trace("TRIAEVUM_VR dive: looking down while swimming forward%s\n", "");
    }
}

// EU Actor_OfferGetItem (003724DC) records a catch offer (7E) at
// player+12AC and the offering actor at +12B0. Only the game's current
// offer is eligible. This excludes Navi, scenery, and fishing pond fish.
// Leave awarding, inventory and actor removal to the native bottle action.
bool BottleSweepTarget(oot3d::recomp::a32::MemoryBus& memory, const float from[3], const float to[3], float target[3]) {
    uint32_t play = 0, player = 0, actor = 0, parent = 0, update = 0;
    uint8_t offer = 0;
    uint16_t kind = 0;
    float a[3], b[3];
    if (!memory.Read32(0x005043E0U, &play) || !play || !memory.Read32(play + kPlayPlayer, &player) || !player ||
        !memory.Read8(player + 0x12ACU, &offer) || offer != 0x7EU ||
        !memory.Read32(player + 0x12B0U, &actor) || !actor || !memory.Read16(actor, &kind) ||
        !memory.Read32(actor + 0x124U, &parent) || parent || !memory.Read32(actor + 0x13CU, &update) || !update ||
        !ReadFloats(memory, actor + 0x28U, target, 3) || !VrTrackingPointToWorld(from, a) || !VrTrackingPointToWorld(to, b))
        return false;
    // Include the fairy glow and the top of a blue flame, whose origin is on the floor.
    if (kind == 0xF0U) target[1] += 12.0F;
    const float radius = 0.65F * Fast::Vr::UnitsPerMetre() + (kind == 0x18U || kind == 0xF0U ? 4.0F : 0.0F);
    return mmvr::BottleContact(a, b, target, radius);
}

bool BottleDrinkable(uint8_t item) {
    return item == 0x15U || item == 0x16U || item == 0x17U || item == 0x1AU || item == 0x1FU || item == 0x20U;
}
bool BottlePourable(uint8_t item) { return item == 0x18U || item == 0x19U || item == 0x1CU || item == 0x1DU; }

void UpdateBottle(oot3d::recomp::a32::MemoryBus& memory, bool firstPerson) {
    auto& b = gBottle;
    static mmvr::SwingGate scoop;
    static mmvr::BottleUseGesture use;
    static double lastTime = -1.0;
    static uint64_t epoch = 1U;
    static uint8_t lastItem = 0xFFU;
    uint8_t item = 0xFFU;
    const int slot = VrWheel().Selected;
    // Ruto's Letter and the Big Poe are shown or handed over, not swept, drunk or poured: the wheel's
    // ordinary item trigger uses them, as it does Zelda's Letter (oot3d_vr_input.cpp).
    b.Owns = firstPerson && SlotItem(memory, slot, &item) && item >= 0x14U && item <= 0x20U && item != 0x1BU &&
             item != 0x1EU;
    b.ShowGlass = b.Owns && (item == 0x14U || BottleDrinkable(item) || BottlePourable(item)) &&
                  !gSlotOff[slot] && !VrWheelContextBlocked();
    b.ByTrigger = b.Owns && item != 0x14U && Fast::Vr::CurrentSettings().BottleTrigger;
    static unsigned pick = 0;
    static double window = -1.0, pendingCatch = -1.0;
    struct Lip { double Time; std::array<float, 3> Point; };
    static std::array<Lip, 32> path{};
    static unsigned used = 0;
    static int lastHand = -1;
    const bool changed = lastHand != Fast::Vr::DominantHand() || item != lastItem || b.Slot != slot || pick != VrWheel().PickSerial;
    b.Slot = slot;
    pick = VrWheel().PickSerial;
    const int dominant = Fast::Vr::DominantHand();
    Fast::Vr::HeadState head;
    // A swing is only an attempt. Let a miss be retried promptly and
    // reserve the stronger pulse for the native empty-to-filled change.
    const double now = Now();
    if (pendingCatch >= 0 && (changed || !b.Owns || now > pendingCatch)) {
        if (now <= pendingCatch && b.Owns && item != 0x14U && lastItem == 0x14U &&
            lastHand == dominant && slot == b.CatchSlot && pick == b.CatchPick) {
            Fast::Vr::HapticPulse(dominant, 0.5F);
            b.Next = now + 0.55;
        }
        pendingCatch = -1.0;
    }
    lastHand = dominant;
    if (!b.Owns || changed || VrWheelContextBlocked() || gSlotOff[slot] || VrWheelHoldsTrigger() || !Fast::Vr::LatestHead(&head)) {
        Fast::Vr::HandSample latest;
        if (Fast::Vr::LatestHand(dominant, &latest)) lastTime = latest.Time;
        b.TapUntil = window = -1.0;
        used = 0;
        scoop.Reset();
        use.Reset();
        ++epoch;
        lastItem = b.Owns ? item : 0xFFU;
        return;
    }
    float target[3]{};
    Fast::Vr::HandSample samples[Fast::Vr::kHandHistory];
    const size_t count = Fast::Vr::HandHistory(dominant, lastTime, samples, Fast::Vr::kHandHistory);
    // Bone 16. The outer six vertices on the neck give the centre of the lip.
    // Both glasses run along the same axis. Carry the same hand scale, trim and
    // left/right reflection as the rendered fist into the gesture samples.
    const bool child = gChildHands.load(std::memory_order_relaxed);
    const auto calibration = SwordHandCalibration(dominant);
    float reach[3], forward[3];
    ModelPoint(calibration, child ? 409.F : 465.F, child ? 594.F : 611.F, child ? -52.F : -314.F, reach);
    for (int i = 0; i < 3; ++i)
        forward[i] = calibration.m[0][i] + 0.055F * calibration.m[1][i] + 0.059F * calibration.m[2][i];
    const float length = std::hypot(forward[0], forward[1], forward[2]);
    for (float& component : forward) component /= length;
    bool swung = false;
    mmvr::BottleGestureAction action = mmvr::BottleGestureAction::None;
    for (size_t index = 0; index < count; ++index) {
        const auto& sample = samples[index];
        const double dt = sample.Time - lastTime;
        lastTime = sample.Time;
        float opening[3], offset[3];
        Fast::Vr::Rotate(sample.Grip.Orientation, forward, opening);
        Fast::Vr::Rotate(sample.Grip.Orientation, reach, offset);
        const float mouth[3] = {sample.Grip.Position[0] + offset[0], sample.Grip.Position[1] + offset[1],
                                sample.Grip.Position[2] + offset[2]};
        const float d[3] = {mouth[0] - head.Head.Position[0], mouth[1] - head.Head.Position[1], mouth[2] - head.Head.Position[2]};
        const float inverse[4] = {-head.Head.Orientation[0], -head.Head.Orientation[1], -head.Head.Orientation[2],
                                  head.Head.Orientation[3]};
        float local[3];
        Fast::Vr::Rotate(inverse, d, local);
        const bool atMouth = std::hypot(local[0], local[1] + 0.07F, local[2] + 0.10F) <= 0.14F;
        const bool inReach = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) <= 1.1F;
        if (item == 0x14U) {
            const bool valid = sample.Valid && inReach && now >= b.Next;
            if (used && dt == 0 && valid) continue;
            if (!valid || dt <= 0 || dt > 0.15 ||
                (used && std::hypot(path[used-1].Point[0] - mouth[0], path[used-1].Point[1] - mouth[1],
                                    path[used-1].Point[2] - mouth[2]) > 0.25F)) {
                window = -1.0;
                used = 0;
                scoop.Reset();
            }
            if (!valid) continue;
            while (used && (used == path.size() || sample.Time - path[0].Time > 0.18)) {
                std::move(path.begin() + 1, path.begin() + used, path.begin());
                --used;
            }
            path[used++] = {sample.Time, {mouth[0], mouth[1], mouth[2]}};
            if (scoop.Update({sample.Time, mouth[0], mouth[1], mouth[2]}, epoch, true,
                             mmvr::SwingTuning{0.30F, 0.035F, 0.15F, 0.35, false})) {
                window = sample.Time + 0.4;
                Fast::Vr::HapticPulse(dominant, 0.15F);
            }
            if (sample.Time <= window) {
                // A native offer may arrive just after the leading edge of a fast pass.
                for (unsigned i = 1; i < used; ++i) {
                    if (BottleSweepTarget(memory, path[i-1].Point.data(), path[i].Point.data(), target)) {
                        swung = true;
                        window = -1.0;
                        used = 0;
                        break;
                    }
                }
                if (swung) break;
            }
        } else {
            const auto step = use.Update(sample.Time, epoch, sample.Valid && now >= b.Next, BottleDrinkable(item),
                                         BottlePourable(item) && !b.ByTrigger,
                                         atMouth, opening[1],
                                         {sample.Grip.Position[0], sample.Grip.Position[1], sample.Grip.Position[2]});
            if (step != mmvr::BottleGestureAction::None) action = step;
        }
    }
    if (action != mmvr::BottleGestureAction::None) {
        // The game's own use, once: drinking, or letting it out.
        b.TapUntil = now + 0.15;
        b.Next = now + 0.9;
        Fast::Vr::HapticPulse(dominant, 0.25F);
        Trace("TRIAEVUM_VR bottle %s by hand (item 0x%02X)\n", action == mmvr::BottleGestureAction::Drink ? "drunk" : "poured out",
              item);
        use.Reset();
        ++epoch;
        return;
    }
    if (!swung || now < b.Next) return;
    b.CatchSlot = slot;
    b.CatchPick = pick;
    pendingCatch = now + 1.0;
    const float speed = scoop.speed;
    uint32_t play = 0U, player = 0U, px = 0U, pz = 0U;
    if (memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read32(play + kPlayPlayer, &player) && player != 0U &&
        memory.Read32(player + 0x28U, &px) && memory.Read32(player + 0x30U, &pz)) {
        const float dx = target[0] - std::bit_cast<float>(px), dz = target[2] - std::bit_cast<float>(pz);
        if (std::hypot(dx, dz) > 4.0F) {
            constexpr float kToBinary = 32768.0F / 3.14159265358979F;
            const auto yaw = static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::atan2(dx, dz) * kToBinary)));
            (void)memory.Write16(player + 0x36U, yaw);
            (void)memory.Write16(player + 0xBEU, yaw);
        }
    }
    b.TapUntil = now + 0.15;
    b.Next = now + 0.35;
    Trace("TRIAEVUM_VR bottle swung at %.1f m/s%s\n", speed, "");
}

// The bomb actor update records both bombs and Bombchus. Validate the current
// parent and held actor even when the wheel has changed or hand throwing is off.
bool HeldExplosive(oot3d::recomp::a32::MemoryBus& memory) {
    uint32_t play = 0U, player = 0U, held = 0U, parent = 0U;
    return gThrow.Carried != 0U && memory.Read32(0x005043E0U, &play) && play != 0U &&
                         memory.Read32(play + kPlayPlayer, &player) && memory.Read32(player + 0x1224U, &held) &&
                         held == gThrow.Carried && memory.Read32(held + 0x124U, &parent) && parent == player;
}

void UpdateShoulder(oot3d::recomp::a32::MemoryBus& memory, bool firstPerson) {
    // The dominant hand over its own shoulder (behind the head, near it): its trigger draws or stows the sword
    // (Majora's Mask VR's holster). The bow is taken by the hand that holds it, from over that hand's own shoulder
    // (below).
    gAtShoulder = false;
    gOffAtShoulder = false;
    Fast::Vr::HeadState head;
    Fast::Vr::HandSample hand;
    Fast::Vr::ControllerState controls;
    float forward[3], right[3];
    const int dominant = Fast::Vr::DominantHand();
    if (!firstPerson || !Fast::Vr::LatestHead(&head) || !Fast::Vr::LatestHand(dominant, &hand) || !hand.Valid ||
        !CombatControls(&controls) || !HeadLevelAxes(forward, right)) {
        gShoulderTrigger = false;
        gShoulderGripClaimed = false;
        return;
    }
    // Majora's Mask VR's ShoulderHolster (shoulder_gesture.h, Holster.cpp): the hand in the head's level frame (x out
    // to the hand's own side, y up, z behind); its slot reaches 0.6 m (HolsterReach) out to that side and behind, from
    // 0.65 m below the head to 0.18 m above it. Majora's Mask VR's starts 0.12 m past the head's middle; here the
    // middle divides it from the bow's, the same slot over the other shoulder.
    struct Holster {
        bool Armed = false, Held = false, Pulling = false, PullingBow = false, GripArmed = false;
        double Time = -1.0;
        float Previous[3] = {};
    };
    static Holster h;
    constexpr float kReach = 0.6F;
    const float d[3] = {hand.Grip.Position[0] - head.Head.Position[0], hand.Grip.Position[1] - head.Head.Position[1],
                        hand.Grip.Position[2] - head.Head.Position[2]};
    const float side = dominant == Fast::Vr::kRightHand ? 1.0F : -1.0F;
    const float x = (d[0] * right[0] + d[2] * right[2]) * side, y = d[1], z = -(d[0] * forward[0] + d[2] * forward[2]);
    const bool behind = y > -0.65F && y < 0.18F && z > 0.04F && z < kReach;
    const bool zone = behind && x > 0.0F && x < kReach;
    // The bow is not the dominant hand's, reaching across: the hand that holds it takes it from over its own shoulder
    // (below).
    const bool bowZone = false;
    gAtShoulder = zone || bowZone;
    const float grip = dominant == Fast::Vr::kRightHand ? controls.RightGrip : controls.LeftGrip;
    const float trigger = dominant == Fast::Vr::kRightHand ? controls.RightTrigger : controls.LeftTrigger;
    // The grip there is the holster's, not the item wheel's, until let go (runtime.cpp).
    if (grip < 0.25F) gShoulderGripClaimed = false;
    else if (zone || bowZone) gShoulderGripClaimed = true;
    // Allowed whatever is in hand: reaching over the shoulder for the sword comes before every
    // item. What is in hand is put away first (gSwordDraw). A bomb or Bombchu lit in the hand (the game's carry,
    // stateFlags1 0x800) cannot be put away - the game itself has no way to: it is let go where the hand is first, as
    // a still hand's let-go drops it (AskRelease with no throw), and the weapon is drawn once the hand is empty. Not
    // while anything else is carried (a pot, a rock, a bomb flower), nor with a text box or menu (Holster.cpp's Allowed).
    const bool sword = gHeldAction >= 3U && gHeldAction <= 5U && VrWheel().Selected < 0;
    const bool litInHand = HeldExplosive(memory);
    const uint32_t carrying = litInHand ? 0U : 0x800U;
    const auto dropLit = [&](const char* what) {
        AskRelease(gThrow.Carried, dominant, nullptr, 0.0F);
        Trace("TRIAEVUM_VR shoulder holster: the lit %s let go where the hand is, for the %s\n",
              gThrow.Item == 0x09U ? "Bombchu" : "bomb", what);
    };
    // Not on horseback (stateFlags1 0x800000): the game draws no sword there.
    const bool swordAllowed = !VrWheelContextBlocked() && (gFlags1 & (0x800000U | carrying)) == 0U;
    // A draw waiting for the hand to empty: the sword is drawn once it is (or the draw is given up after 1.5 s).
    {
        const double now = Now();
        if (gSwordDraw.Pending) {
            // The lit bomb being let go (ApplyVrThrow, between frames): waited for, nothing else asked of the game
            // meanwhile; once it has left the hand (the carry flag off), the wheel's choice is cleared
            const bool letting = gSwordDraw.LetGo && (litInHand || (gFlags1 & 0x800U) != 0U);
            if (gSwordDraw.LetGo && !letting) {
                gSwordDraw.LetGo = false;
                ClearVrWheelSelection();
            }
            if (letting && now - gSwordDraw.Since <= 1.5 && !VrWheelContextBlocked()) {
                // waiting
            } else if (sword || letting || !swordAllowed || now - gSwordDraw.Since > 1.5) {
                if (!sword) Trace("TRIAEVUM_VR shoulder holster: the sword's draw given up (held %u)\n", gHeldAction);
                gSwordDraw.Pending = false;
                gSwordDraw.LetGo = false;
            } else if (gHeldAction == 0U) {
                gSwordDraw.Pending = false;
                VrRequestSwordToggle();   // Player_UseItem: the sword drawn from the empty hand
                Trace("TRIAEVUM_VR shoulder holster: the sword drawn (the hand emptied first)\n");
            } else if (!gSwordDraw.Emptied) {
                gSwordDraw.Emptied = true;
                VrRequestEmptyHands();   // Player_UseItem with nothing: what is in hand is put away
            }
        }
    }
    // The bow: an adult's bow or a child's slingshot, if owned (the save's items, 0x587958+0x8C: slot 3 the bow with
    // the arrows chosen for it on the Items page - 0x03, or 0x38..0x3A with fire, ice or light arrows, taken out as it
    // is there; slot 6 the slingshot 0x06; its age +0x04, 0 adult). Not where the game turns every item button off (the
    // Temple of Time, shops, houses: 0x588EC8, the four item buttons' states, all 0xFF) - but allowed on horseback,
    // where the bow is the only item the game allows. Not while dead, getting an item, carrying, hanging, climbing,
    // swimming or in a cutscene, nor with a text box or menu.
    uint32_t age = 1U, buttons = 0U;
    uint8_t owned = 0U;
    const bool adult = memory.Read32(0x00587958U + 0x04U, &age) && age == 0U;
    gLinkChild = !adult;
    const bool ownsBow = memory.Read8(0x00587958U + 0x8CU + (adult ? 3U : 6U), &owned) &&
                         (adult ? BowItem(owned) && owned != 0x06U : owned == 0x06U);
    const bool riding = (gFlags1 & 0x800000U) != 0U;
    // On horseback, the plain bow: the game turns off every item button there but one with it, 0x03 (the magic arrows'
    // bows too), and shoots its horseback arrows.
    const uint8_t bowItem = riding && adult ? 0x03U : owned;
    (void)memory.Read32(0x00588EC8U, &buttons);
    const bool itemsOff = !riding && BowItemsOff(memory);
    {
        static uint32_t traced = 1U;
        if (buttons != traced) {
            traced = buttons;
            Trace("TRIAEVUM_VR item buttons' states 0x%08X in scene %d: the bow %s\n", buttons, VrCurrentScene(memory),
                  itemsOff ? "not allowed" : "allowed");
        }
    }
    constexpr uint32_t kBowBusy = 0x80U | 0x400U | 0x800U | 0x2000U | 0x4000U | 0x200000U | 0x8000000U | 0x20000000U;
    const bool bowInHand = gBow.Owns;
    const bool bowAllowed = (ownsBow || bowInHand) && !itemsOff && !VrWheelContextBlocked() &&
                            (gFlags1 & ((kBowBusy & ~0x800U) | carrying)) == 0U && !gClimb.Active;
    const auto drawBow = [&]() {
        gSwordDraw = {};
        gBowDraw = {};
        gSwordToggle = gEmptyHands = false;
        if (!litInHand) ClearVrWheelSelection();
        if (!litInHand && (gHeldAction == 0U || (gHeldAction >= 8U && gHeldAction <= 15U))) {
            gHolsterBow = bowItem;
            return;
        }
        // Native stow calls VrBowStow. Only publish the new bow after it,
        // even if the trigger was released while putting the old item away.
        gBowDraw = {true, litInHand, bowItem, Now(), gCombat.JumpPlayer};
        if (litInHand) dropLit(adult ? "bow" : "slingshot");
        else VrRequestEmptyHands();
    };
    if (gBowDraw.Pending) {
        const bool releasing = gBowDraw.LetGo && (litInHand || (gFlags1 & 0x800U) != 0U);
        if (Now() - gBowDraw.Since > 1.5 || !ownsBow || bowItem != gBowDraw.Item || VrWheelContextBlocked() || gSwordDraw.Pending ||
            (!releasing && !bowAllowed) || (!gBowDraw.LetGo && VrWheel().Selected >= 0)) {
            gBowDraw = {};
        } else if (!releasing) {
            if (gBowDraw.LetGo) {
                gBowDraw.LetGo = false;
                ClearVrWheelSelection();
                if (gHeldAction != 0U) VrRequestEmptyHands();
            }
            if (gHeldAction == 0U) {
                gHolsterBow = gBowDraw.Item;
                gBowDraw = {};
                Trace("TRIAEVUM_VR shoulder holster: the %s taken out (the hand emptied first)\n", adult ? "bow" : "slingshot");
            }
        }
    }
    // The bow and the slingshot: the hand that holds them (the off hand, the left unless left-handed) over its own
    // shoulder, with its trigger; the same again puts it away. The slot is the sword's, mirrored: behind the head, out
    // to that hand's side. While the hand is there its trigger is the bow's alone: no arrow change, no lift, no
    // climbing grab, no call to Navi.
    {
        static bool armed = false;
        const int offHand = 1 - dominant;
        Fast::Vr::HandSample off;
        gOffAtShoulder = false;
        if (Fast::Vr::LatestHand(offHand, &off) && off.Valid) {
            const float od[3] = {off.Grip.Position[0] - head.Head.Position[0], off.Grip.Position[1] - head.Head.Position[1],
                                 off.Grip.Position[2] - head.Head.Position[2]};
            const float ox = -(od[0] * right[0] + od[2] * right[2]) * side, oy = od[1];
            const float oz = -(od[0] * forward[0] + od[2] * forward[2]);
            const bool offZone = oy > -0.65F && oy < 0.18F && oz > 0.06F && oz < kReach && ox > 0.0F && ox < kReach;
            gOffAtShoulder = offZone && bowAllowed;
            const float offTrigger = dominant == Fast::Vr::kRightHand ? controls.LeftTrigger : controls.RightTrigger;
            if (offTrigger < 0.25F) {
                armed = true;
            } else if (offTrigger > 0.7F && armed) {
                armed = false;
                if (gOffAtShoulder && !bowInHand) {
                    Trace("TRIAEVUM_VR shoulder holster: the %s taken out by its own hand (over item %u, wheel slot %d)\n",
                          adult ? "bow" : "slingshot", gHeldAction, VrWheel().Selected);
                    drawBow();
                    Fast::Vr::HapticPulse(offHand, 0.35F);
                } else if (gOffAtShoulder) {
                    VrBowStow();
                    ClearVrWheelSelection();
                    VrRequestSwordToggle();   // Put away: Player_UseItem with nothing
                    Fast::Vr::HapticPulse(offHand, 0.35F);
                    Trace("TRIAEVUM_VR shoulder holster: the %s put away by its own hand\n", adult ? "bow" : "slingshot");
                }
            }
        } else {
            armed = false;
        }
    }
    const double now = Now();
    const float moved = std::sqrt((hand.Grip.Position[0] - h.Previous[0]) * (hand.Grip.Position[0] - h.Previous[0]) +
                                  (hand.Grip.Position[1] - h.Previous[1]) * (hand.Grip.Position[1] - h.Previous[1]) +
                                  (hand.Grip.Position[2] - h.Previous[2]) * (hand.Grip.Position[2] - h.Previous[2]));
    const bool gap = h.Time >= 0.0 && (now - h.Time > 0.15 || moved > 0.25F);
    for (int axis = 0; axis < 3; ++axis) h.Previous[axis] = hand.Grip.Position[axis];
    h.Time = now;
    static float lastGrip = 0.0F;
    if (grip > 0.7F && lastGrip <= 0.7F)
        Trace("TRIAEVUM_VR shoulder grip at %.1f s, x %.2f y %.2f z %.2f (sword slot %d, bow slot %d; %s, owned 0x%02X, "
              "buttons 0x%08X, flags 0x%08X, sword %d, bow %d, gap %d)\n", hand.Time, x, y, z, zone ? 1 : 0, bowZone ? 1 : 0,
              adult ? "adult" : "child", owned, buttons, gFlags1, swordAllowed ? 1 : 0, bowAllowed ? 1 : 0, gap ? 1 : 0);
    lastGrip = grip;
    // A fast reach can span more than 25 cm in one sample. Accept a fresh
    // squeeze at the destination, but never complete a pull across lost tracking.
    if (gap) h.Pulling = false;
    if (!swordAllowed && !bowAllowed) {
        h.Armed = h.Held = h.Pulling = h.GripArmed = false;
        gShoulderTrigger = false;
        return;
    }
    int action = 0;   // 1 draw the sword, -1 stow it; 2 take out the bow, -2 put it away
    if (grip < 0.25F) h.GripArmed = true;
    if (grip > 0.7F && h.GripArmed) {
        h.GripArmed = false;
        if (zone && swordAllowed && !sword) action = 1;
        else if (bowZone && bowAllowed) action = bowInHand ? -2 : 2;
    }
    if (trigger < 0.25F) {
        h.Armed = true;
        h.Held = h.Pulling = false;
    } else if (trigger > 0.7F && h.Armed && !h.Held) {
        h.Held = true;
        h.Armed = false;
        if (zone && swordAllowed) {
            if (sword) action = -1;
            else h.Pulling = true, h.PullingBow = false;
        } else if (bowZone && bowAllowed) {
            if (bowInHand) action = -2;
            else h.Pulling = true, h.PullingBow = true;
        }
    }
    // Crossing the front of the shoulder draws; sideways drift is not a draw.
    if (h.Pulling && trigger > 0.25F && z < -0.05F) {
        h.Pulling = false;
        if (h.PullingBow) {
            if (bowAllowed && !gBow.Owns) action = 2;
        } else if (swordAllowed && !sword) {
            action = 1;
        }
    }
    // Keep the press reserved when moving forward out of the shoulder slot.
    if (trigger < 0.25F) gShoulderTrigger = false;
    else if (zone && trigger > 0.65F) gShoulderTrigger = true;
    gAtShoulder = gAtShoulder || gShoulderTrigger;
    if (action == 1 || action == -1 || action == -2) gBowDraw = {};
    if (action == 1) {
        gSwordToggle = gEmptyHands = false;
        gHolsterUse = 0xFFU;
    }
    if (action == 1 && (gHeldAction != 0U || VrWheel().Selected >= 0 || gBow.Owns || gHolsterBow != 0U)) {
        // Something else is in hand or chosen (an item, the bow, the slingshot): it is put away, and the sword is drawn
        // after. A lit bomb or Bombchu is let go where the hand is first (the wheel's choice cleared once it has).
        if (litInHand) dropLit("sword");
        if (gBow.Owns) VrBowStow();
        gHolsterBow = 0U;
        if (!litInHand) ClearVrWheelSelection();
        gSwordDraw.Pending = true;
        gSwordDraw.LetGo = litInHand;
        gSwordDraw.Emptied = false;
        gSwordDraw.Since = Now();
        gSwordDraw.Player = gCombat.JumpPlayer;
        Fast::Vr::HapticPulse(dominant, 0.35F);
        Trace("TRIAEVUM_VR shoulder holster: the sword drawn over item %u (put away first)\n", gHeldAction);
    } else if (action == 1 || action == -1) {
        VrRequestSwordToggle();   // Player_UseItem: the sword drawn from an empty hand, or put away
        Fast::Vr::HapticPulse(dominant, 0.35F);
        Trace("TRIAEVUM_VR shoulder holster: the sword %s\n", action > 0 ? "drawn" : "stowed");
    } else if (action == 2) {
        drawBow();
        Fast::Vr::HapticPulse(dominant, 0.35F);
        Trace("TRIAEVUM_VR shoulder holster: the %s taken out\n", adult ? "bow" : "slingshot");
    } else if (action == -2) {
        VrBowStow();
        ClearVrWheelSelection();
        VrRequestSwordToggle();   // Put away: Player_UseItem with nothing
        Fast::Vr::HapticPulse(dominant, 0.35F);
        Trace("TRIAEVUM_VR shoulder holster: the %s put away\n", adult ? "bow" : "slingshot");
    }
}


void UpdateThrowables(oot3d::recomp::a32::MemoryBus& memory, bool firstPerson) {
    auto& t = gThrow;
    const double now = Now();
    uint8_t item = 0xFFU;
    int slot = VrWheel().Selected;
    // A bowling round's Bombchus need no choice on the wheel (it is off there); the last one is still to be put down
    // once the game counts none left.
    const int bowling = firstPerson ? BowlingRound(memory) : 0;
    gBowlingSlot = bowling > 0 ? kBowlingSlot : -1;
    if (bowling != 0) slot = kBowlingSlot;
    const bool lastOut = bowling < 0 && t.Owns && t.Item == 0x09U && (HeldExplosive(memory) || now < t.TapUntil + 1.0);
    const bool owns = firstPerson && Fast::Vr::CurrentSettings().HandThrow && SlotItem(memory, slot, &item) &&
                      (item == 0x01U || item == 0x02U || item == 0x09U || lastOut);   // Deku Nuts, bombs, Bombchus
    if (lastOut) item = 0x09U;
    if (!owns) {
        t.Owns = false;
        t.Hold = false;
        t.TriggerHeld = false;
        t.InHand = false;
        t.ShoulderPress = false;
        t.DeferUntil = -1.0;
        return;
    }
    t.Owns = true;
    t.Slot = slot;
    t.Item = item;
    // In hand: the bomb or Bombchu Link holds (noted by its update), still his.
    const bool carried = HeldExplosive(memory);
    t.InHand = carried;
    Fast::Vr::ControllerState controls;
    const int dominant = Fast::Vr::DominantHand();
    const float trigger = !CombatControls(&controls) ? 0.0F
                          : dominant == Fast::Vr::kRightHand ? controls.RightTrigger : controls.LeftTrigger;
    const bool pressedNow = trigger > 0.65F || (t.TriggerHeld && trigger >= 0.25F);
    const auto tap = [&] { t.TapUntil = now + 0.12; };
    // A press begun with the hand over the shoulder is the weapon's draw (UpdateShoulder): nothing taken out, and its
    // let-go throws nothing.
    if ((pressedNow && !t.TriggerHeld && gAtShoulder) || gSwordDraw.LetGo || gBowDraw.LetGo) {
        t.ShoulderPress = true;
        t.TapUntil = t.DeferUntil = -1.0;
    }
    if (t.ShoulderPress) {
        if (!pressedNow) t.ShoulderPress = false;
        t.TriggerHeld = pressedNow;
        t.Hold = now < t.TapUntil;
        return;
    }
    if (pressedNow && !t.TriggerHeld && item != 0x01U && !carried && !lastOut) {
        tap();   // A bomb or a Bombchu taken out
        Fast::Vr::HapticPulse(dominant, 0.2F);   // Majora's Mask VR's ready pulse
        Trace("TRIAEVUM_VR throwable 0x%02X taken out\n", static_cast<unsigned>(item));
    }
    // A Bombchu in hand: a buzz when the hand is near the floor (it can be put down there).
    const bool chuHeld = item == 0x09U && carried;
    const bool placeable = chuHeld && gChu.Valid && now - gChu.Time < 0.25;
    if (placeable && !gChu.Felt) Fast::Vr::HapticPulse(dominant, 0.12F);
    gChu.Felt = placeable;
    if (t.TriggerHeld && !pressedNow && item == 0x09U && carried) {
        // Let go of a Bombchu: put down on the floor below the hand, running the way it is turned in the hand
        // (ChuHeading: the way the hand points, or the head faces); too high, it stays in hand. It is let go by the
        // game's own release at once (ApplyVrThrow), with no put-down animation of Link's first.
        int16_t heading = 0;
        if (placeable && ChuHeading(dominant, &heading)) {
            gChu.Yaw = heading;
            for (int axis = 0; axis < 3; ++axis) gChu.Start[axis] = gChu.Point[axis];
            gChu.Chu = t.Carried;
            gChu.Stage = 0;   // 1 once it is let go
            AskRelease(t.Carried, dominant, nullptr, 0.0F, true);
            Trace("TRIAEVUM_VR Bombchu let go near the floor (heading %.0f degrees)\n", heading * (180.0 / 32768.0));
        } else {
            Fast::Vr::HapticPulse(dominant, 0.08F);
            Trace("TRIAEVUM_VR Bombchu kept: the hand is not near the floor%s\n", "");
        }
        t.TriggerHeld = pressedNow;
        t.Hold = now < t.TapUntil;
        return;
    }
    if (t.TriggerHeld && !pressedNow) {
        // Let go: the hand's throw. A bomb leaves the hand at once with it (ApplyVrThrow, between frames: the game's
        // own release, no throw or put-down animation of Link's first); a Deku Nut is spawned at once along it.
        float speed = 0.0F;
        const bool thrown = HandThrow(t.Velocity, &speed);
        t.Speed = thrown ? speed : 0.0F;
        if (!thrown || speed < 0.5F)
            for (float& axis : t.Velocity) axis = 0.0F;   // A still hand: a drop
        Trace("TRIAEVUM_VR throwable 0x%02X let go at %.1f m/s\n", static_cast<unsigned>(item), t.Speed);
        if (item == 0x01U) {
            // Thrown: spawned at once along the throw (ApplyVrThrow). From a still hand, or where the game has its
            // button off, its button is pressed instead: the game's own throw, or its refusal.
            if (thrown && speed >= 0.5F && !gSlotOff[slot]) {
                const float length = std::sqrt(t.Velocity[0] * t.Velocity[0] + t.Velocity[1] * t.Velocity[1] + t.Velocity[2] * t.Velocity[2]);
                for (int axis = 0; axis < 3; ++axis) gNut.Direction[axis] = t.Velocity[axis] / std::max(1.0e-3F, length);
                gNut.Speed = speed;
                gNut.Time = now;
            } else {
                tap();
            }
        } else if (carried) {
            AskRelease(t.Carried, dominant, t.Velocity, t.Speed);
        } else {
            t.DeferUntil = now + 1.0;   // Still being taken out: thrown once in hand
        }
    }
    if (t.DeferUntil >= 0.0) {
        if (carried && item == 0x02U) {
            AskRelease(t.Carried, dominant, t.Velocity, t.Speed);
            t.DeferUntil = -1.0;
        } else if (now > t.DeferUntil || item != 0x02U) {
            t.DeferUntil = -1.0;
        }
    }
    t.TriggerHeld = pressedNow;
    t.Hold = now < t.TapUntil;
}

void UpdateBoomerangThrow(oot3d::recomp::a32::MemoryBus& memory, bool firstPerson) {
    auto& t = gBoomerang;
    uint8_t item = 0xFFU;
    const int dominant = Fast::Vr::DominantHand();
    Fast::Vr::ControllerState controls;
    const bool owns = firstPerson && SlotItem(memory, VrWheel().Selected, &item) && item == 0x0EU &&
                      Fast::Vr::LatestControllers(&controls);
    // CombatControls reports zero while other gestures own the trigger. Use the raw
    // trigger here so that only a physical release can finish a throw.
    static double heldFrom = -1.0;
    static int neutralHand = -1;
    const bool right = dominant == Fast::Vr::kRightHand;
    Fast::Vr::HandSample hand;
    if (!owns || gHeldAction != 20U || (right && VrHandAtWrist()) || VrBootsGestureActive() ||
        VrWheel().TriggerRearm || (right ? controls.RightGrip : controls.LeftGrip) > 0.25F ||
        VrCombatClaimsTrigger() || gAtShoulder || !Fast::Vr::LatestHand(dominant, &hand) || !hand.Valid) {
        neutralHand = -1;
        t.TriggerHeld = false;
        return;
    }
    // The wheel also delays every fresh press by 60 ms. Preserve a previously
    // observed neutral trigger through that delay, but cancel an ongoing throw.
    if (VrWheelHoldsTrigger()) {
        if (t.TriggerHeld) neutralHand = -1;
        t.TriggerHeld = false;
        return;
    }
    const float trigger = right ? controls.RightTrigger : controls.LeftTrigger;
    if (neutralHand != dominant) {
        t.TriggerHeld = false;
        neutralHand = trigger < 0.25F ? dominant : -1;
        return;
    }
    if (trigger > 0.65F && !t.TriggerHeld) {
        heldFrom = hand.Time;
        t.TriggerHeld = true;
    }
    if (t.TriggerHeld && trigger < 0.25F) {
        t.TriggerHeld = false;
        float velocity[3] = {}, speed = 0.0F;
        if (HandThrowOf(dominant, velocity, &speed, heldFrom) && speed >= 1.0F) {
            const float length = std::sqrt(Dot3(velocity, velocity));
            for (int axis = 0; axis < 3; ++axis) t.Direction[axis] = velocity[axis] / length;
            t.Speed = speed;
            t.Time = Now();
            std::fprintf(stderr, "TRIAEVUM_VR boomerang let go at %.1f m/s along the throw\n", speed);
        } else {
            Trace("TRIAEVUM_VR boomerang held back: no swing (%.1f m/s)\n", speed);
        }
    }
}

} // namespace

bool VrTakeSwordToggle() { return std::exchange(gSwordToggle, false); }

// Masks are worn and taken off on the gear wheel alone (oot3d_vr_wheel.cpp). Here only a buzz when the mask worn changes,
// and the trigger kept from a mask's item button. currentMask is player+0x1B7 (Player_GetMask 0x36EF98): 1 Keaton .. 8 the
// Mask of Truth, the items 0x24 .. 0x2B.
namespace {
int gLastMask = -1;
uint8_t gUseItem = 0xFFU;
bool gMaskSelected = false;
} // namespace

bool VrMaskSelected() { return gMaskSelected; }

std::optional<VrArrowPickerState> VrArrowPicker() {
    auto& p = gArrowPicker;
    const double now = Now();
    const bool wanted = now < p.Until && now - p.At < 0.25 && p.State.Count > 1;
    const auto step = static_cast<float>(std::clamp(now - std::exchange(p.Drawn, now), 0.0, 0.1) / VrWheelGrowSeconds());
    p.State.Progress = VrWheelShown() ? 0.0F : std::clamp(p.State.Progress + (wanted ? step : -step), 0.0F, 1.0F);
    const bool shown = p.State.Progress > 0.0F;
    const int hand = 1 - Fast::Vr::DominantHand();
    Fast::Vr::SetArrowPicker(shown, hand);
    if (static bool before = false; std::exchange(before, shown) != shown) {
        Fast::Vr::Pose at;
        Fast::Vr::HeadState head;
        if (shown && Fast::Vr::ArrowPickerPose(&at) && Fast::Vr::LatestHead(&head))
            Trace("TRIAEVUM_VR bow: the arrows shown beside the hand at %.3f %.3f %.3f, turned %.3f %.3f %.3f %.3f, the head at %.3f %.3f %.3f\n",
                  at.Position[0], at.Position[1], at.Position[2], at.Orientation[0], at.Orientation[1], at.Orientation[2], at.Orientation[3],
                  head.Head.Position[0], head.Head.Position[1], head.Head.Position[2]);
        else
            Trace("TRIAEVUM_VR bow: the arrows beside the hand %s\n", shown ? "wait for the hand" : "put away");
    }
    if (!shown) return std::nullopt;
    auto out = p.State;
    out.RightHand = hand == Fast::Vr::kRightHand;
    return out;
}

bool VrTakeUseItem(uint8_t* item) {
    if (gHolsterUse != 0xFFU) {   // The bow from over the shoulder is taken out
        *item = std::exchange(gHolsterUse, static_cast<uint8_t>(0xFFU));
        return true;
    }
    if (gUseItem == 0xFFU) return false;
    *item = std::exchange(gUseItem, static_cast<uint8_t>(0xFFU));
    return true;
}

void UpdateMasks(oot3d::recomp::a32::MemoryBus& memory, bool firstPerson) {
    uint32_t play = 0U, player = 0U;
    uint8_t mask = 0U, item = 0xFFU;
    gMaskSelected = false;
    if (!memory.Read32(0x005043E0U, &play) || play == 0U || !memory.Read32(play + kPlayPlayer, &player) || player == 0U ||
        !memory.Read8(player + 0x1B7U, &mask)) return;
    if (gLastMask >= 0 && static_cast<int>(mask) != gLastMask) {
        Fast::Vr::HapticPulse(Fast::Vr::DominantHand(), 0.5F);
        Trace("TRIAEVUM_VR mask %u worn now (was %d)\n", mask, gLastMask);
    }
    gLastMask = mask;
    gMaskSelected = firstPerson && SlotItem(memory, VrWheel().Selected, &item) && item >= 0x24U && item <= 0x2BU;
}

// TRIAEVUM_VR_PATCH_TRACE=1: Player_Update's entry is offered too (declined, logged once), to show whether the game's
// module hands its functions to these patches at all.
bool PatchTrace() {
    static const bool trace = std::getenv("TRIAEVUM_VR_PATCH_TRACE") != nullptr;
    return trace;
}

// TRIAEVUM_VR_PATCH_AUDIT=1: for each guest patch's call site, how many calls returned there (block hooks at the return
// addresses: every call), how many the patch was offered and took, and the module's notifications at the patched
// function's entry (gPatchNotifyObserver) - every 10 s. Typical figures: the walking climb start is offered at 168 of
// 169 calls; the idle loop's Health_IsCritical (a leaf, answered by a return hook instead) at 3 to 7 of 12 to 14.
struct PatchSite {
    uint32_t Function, Return;
    const char* Name;
    uint64_t Returned = 0U, Offered = 0U, Taken = 0U;
};
PatchSite gPatchSites[] = {
    {kPlayerSetupJumpSlash, 0x0023C67CU, "jump slash (Z-target A)"},
    {kPlayerSetupJumpSlash, 0x004BBCFCU, "jump slash (mid-air)"},
    {kPlayerReleaseProjectile, 0x002092A4U, "item release"},
    {kPlayerReleaseProjectile, 0x002092F0U, "targeted item release"},
    {kPlayerEnterItemAim, 0x002091D4U, "item aim 1"},
    {kPlayerEnterItemAim, 0x0021FADCU, "item aim 2"},
    {kPlayerEnterItemAim, 0x00299D64U, "item aim 3"},
    {kPlayerEnterItemAim, 0x0033B350U, "item aim 4"},
    {kPlayerTryStartClimb, 0x0015FDD8U, "climb start (walking)"},
    {kPlayerTryStartClimb, 0x004BBF08U, "climb start (in the air)"},
};
struct PatchNotified {
    uint32_t Function;
    uint64_t Outcome[3];
};
PatchNotified gPatchNotified[8] = {};

bool PatchAudit() {
    static const bool audit = std::getenv("TRIAEVUM_VR_PATCH_AUDIT") != nullptr;
    return audit;
}

void NotePatchNotified(uint32_t pc, int outcome) {
    for (auto& n : gPatchNotified) {
        if (n.Function == 0U) n.Function = pc;
        if (n.Function == pc) {
            if (outcome >= 0 && outcome < 3) ++n.Outcome[outcome];
            return;
        }
    }
}

void ReportPatchAudit() {
    static double last = 0.0;
    const double now = Now();
    if (now - last < 10.0) return;
    last = now;
    for (const auto& s : gPatchSites)
        if (s.Returned != 0U || s.Offered != 0U)
            std::fprintf(stderr, "TRIAEVUM_VR patch audit: %s: %llu calls, offered %llu, taken %llu\n", s.Name,
                         static_cast<unsigned long long>(s.Returned), static_cast<unsigned long long>(s.Offered),
                         static_cast<unsigned long long>(s.Taken));
    for (const auto& n : gPatchNotified)
        if (n.Function != 0U)
            std::fprintf(stderr,
                         "TRIAEVUM_VR patch audit: 0x%08X entry notified: %llu resumed, %llu exits requested, %llu not executing\n",
                         n.Function, static_cast<unsigned long long>(n.Outcome[0]),
                         static_cast<unsigned long long>(n.Outcome[1]), static_cast<unsigned long long>(n.Outcome[2]));
}

// The Lens lives on the VR gear wheel regardless of the current age's Y/X/I/II layout.
static constexpr uint32_t kLensCheckButtons = 0x004771C8U;
static constexpr uint32_t kLensCheckActive = 0x004771ECU;

std::vector<uint32_t> VrGuestPatchPcs() {
    // In ascending order. The game's yes/no tests are answered where they return instead (ApplyVrCombatHook). The room
    // planes' actions and the rooms' object list command serve the neighbouring rooms in first person
    // (oot3d_vr_rooms.h).
    std::vector<uint32_t> pcs = {kEnHollInvisibleAction, kPlayerSetupJumpSlash, kPlayerReleaseProjectile,
                                 kPlayerEnterItemAim, kPlayerTryStartClimb, kAudioPlaySfx, kRoomObjectList,
                                 kEnHollVisibleAction, kLensCheckButtons};
    if (PatchTrace()) pcs.insert(pcs.begin() + 1, Oot3dNativeGame::kOot3dPlayerUpdateEntry);
    pcs.push_back(kKnightWalkChoice);
    pcs.push_back(kKnightReadyChoice);
    if constexpr (Randomizer::Enabled) pcs.insert(pcs.end(), {Randomizer::Handover::StoreItem, Randomizer::Handover::StartTimer, Randomizer::Handover::PickDrop,
                                                                Randomizer::Handover::BuysChus, Randomizer::Handover::BuysDeal, Randomizer::Handover::ShelfChange});
    std::sort(pcs.begin(), pcs.end());
    return pcs;
}

bool ExecuteVrGuestPatchUnaudited(uint32_t pc, oot3d::recomp::a32::GuestState& state,
                                  oot3d::recomp::a32::MemoryBus& memory, oot3d::recomp::a32::ExecutionResult* result);

bool ExecuteVrGuestPatch(uint32_t pc, oot3d::recomp::a32::GuestState& state, oot3d::recomp::a32::MemoryBus& memory,
                         oot3d::recomp::a32::ExecutionResult* result, void* user) {
    (void)user;
    if (!PatchAudit()) return ExecuteVrGuestPatchUnaudited(pc, state, memory, result);
    const uint32_t from = state.r[14];
    const bool taken = ExecuteVrGuestPatchUnaudited(pc, state, memory, result);
    for (auto& s : gPatchSites)
        if (s.Function == pc && s.Return == from) {
            ++s.Offered;
            if (taken) ++s.Taken;
        }
    return taken;
}

std::vector<uint32_t> VrPatchAuditHooks() {
    std::vector<uint32_t> hooks;
    if (!PatchAudit()) return hooks;
    Oot3dNativeGame::gPatchNotifyObserver = &NotePatchNotified;
    for (const auto& s : gPatchSites) hooks.push_back(s.Return);
    return hooks;
}

bool NoteVrPatchAuditReturn(uint32_t pc) {
    if (!PatchAudit()) return false;
    bool site = false;
    for (auto& s : gPatchSites)
        if (s.Return == pc) ++s.Returned, site = true;
    if (site) ReportPatchAudit();
    return site;
}

bool ExecuteVrGuestPatchUnaudited(uint32_t pc, oot3d::recomp::a32::GuestState& state,
                                  oot3d::recomp::a32::MemoryBus& memory, oot3d::recomp::a32::ExecutionResult* result) {
    if (pc == kKnightWalkChoice || pc == kKnightReadyChoice) {
        const uint32_t target = KnightAttackChoice(pc, state, memory);
        if (!target) return false;
        state.r[15] = target;
        *result = {oot3d::recomp::a32::ExitKind::Branch, target, oot3d::recomp::a32::FallbackReason::None, pc};
        return true;
    }
    if constexpr (Randomizer::Enabled)
        if (pc == Randomizer::Handover::StoreItem) {
            // The randomizer's own item in its place, or none: what it does is already in the save
            const auto actor = Randomizer::Handover::FromItem(state.r[14]) ? state.r[5] : state.r[4];
            if (Randomizer::Hands.Store(memory, state.r[14], state.r[0], actor, state.r[1])) return false;
            state.r[0] = 0xffU;
            state.r[15] = state.r[14];
            *result = {oot3d::recomp::a32::ExitKind::Branch, state.r[14], oot3d::recomp::a32::FallbackReason::None, pc};
            return true;
        }
    if constexpr (Randomizer::Enabled) {
        const bool changes = pc == Randomizer::Handover::ShelfChange;
        if (changes || pc == Randomizer::Handover::BuysChus || pc == Randomizer::Handover::BuysDeal) {
            uint32_t answer = 1;
            if (!(changes ? Randomizer::Hands.Changes(memory, state.r[0]) : Randomizer::Hands.Buys(memory, pc, state.r[1], answer))) return false;
            state.r[0] = answer;
            state.r[15] = state.r[14];
            *result = {oot3d::recomp::a32::ExitKind::Branch, state.r[14], oot3d::recomp::a32::FallbackReason::None, pc};
            return true;
        }
    }
    if constexpr (Randomizer::Enabled)
        if (pc == Randomizer::Handover::PickDrop) {
            if (Randomizer::Hands.Picks(memory, state.r[0])) return false;
            state.r[15] = state.r[14];
            *result = {oot3d::recomp::a32::ExitKind::Branch, state.r[14], oot3d::recomp::a32::FallbackReason::None, pc};
            return true;
        }
    if constexpr (Randomizer::Enabled)
        if (pc == Randomizer::Handover::StartTimer) {
            if (Randomizer::Hands.Hurry(memory, state.r[14])) return false;
            state.r[15] = state.r[14];
            *result = {oot3d::recomp::a32::ExitKind::Branch, state.r[14], oot3d::recomp::a32::FallbackReason::None, pc};
            return true;
        }
    if (pc == kEnHollInvisibleAction || pc == kEnHollVisibleAction) return ApplyVrRoomPlane(pc, state, memory, result);
    if (pc == kRoomObjectList) return ApplyVrRoomObjects(pc, state, memory, result);
    if (pc == kAudioPlaySfx) return ApplyVrSoundRequest(pc, state, memory, result);
    if (pc == kLensCheckButtons) {
        // Magic update has already checked the meter and player state. Treat the
        // wheel's inventory slot as a fifth assignment, without writing an equip
        // slot. Continue at the native on/off check and magic drain.
        uint8_t item = 0;
        if (!Fast::Vr::Active() || state.r[7] != 0x00587958U ||
            !memory.Read8(state.r[7] + 0x8CU + 13U, &item) || item != 0x0FU) return false;
        state.r[15] = kLensCheckActive;
        *result = {oot3d::recomp::a32::ExitKind::Branch, kLensCheckActive, oot3d::recomp::a32::FallbackReason::None, pc};
        return true;
    }
    if (PatchTrace()) {
        static bool updateSeen = false, aimSeen = false;
        bool& seen = pc == kPlayerEnterItemAim ? aimSeen : updateSeen;
        if (!seen) {
            seen = true;
            std::fprintf(stderr, "TRIAEVUM_VR patch offered at 0x%08X\n", pc);
        }
    }
    float matrix[4];
    if ((pc != kPlayerReleaseProjectile && pc != kPlayerEnterItemAim && pc != kPlayerSetupJumpSlash &&
         pc != kPlayerTryStartClimb) ||
        !VrFirstPersonStick(matrix) || Fast::Vr::GameCinema())
        return false;
    if (pc == kPlayerReleaseProjectile) {
        // With targeting active, the game's aim update treats the unheld item button as a release
        // as soon as the hook is ready. Only intercept that update. ApplyVrBowArrow calls the same
        // function directly between frames on a deliberate trigger press, with a different return PC.
        const uint32_t from = state.r[14], player = state.r[1];
        if ((from != 0x002092A4U && from != 0x002092F0U) || player == 0U) return false;
        uint8_t action = 0U;
        uint32_t hook = 0U;
        uint16_t id = 0U;
        if (!memory.Read8(player + kPlayerHeldItemAction, &action) || (action != 16U && action != 17U) ||
            !memory.Read32(player + 0x1224U, &hook) || hook == 0U || !memory.Read16(hook, &id) || id != 0x66U)
            return false;
        Trace("TRIAEVUM_VR hookshot: ignored automatic release from 0x%08X\n", from);
        state.r[0] = 0U;
        state.r[15] = from;
        *result = {oot3d::recomp::a32::ExitKind::Branch, from, oot3d::recomp::a32::FallbackReason::None, pc};
        return true;
    }
    if (pc == kPlayerTryStartClimb) {
        // The game's own climb start (walking in, or caught in the air) is declined; the grab's own call (from between
        // frames) goes on.
        const uint32_t from = state.r[14];
        if ((from != 0x0015FDD8U && from != 0x004BBF08U) || !Fast::Vr::CurrentSettings().HandClimb) return false;
        // Only a ladder or vine matters: the game climbs nothing else (wall flags 2 a ladder, 4 its top, 8 a vine).
        if ((state.r[2] & 0x0EU) == 0U) return false;
        // Walked into (not caught in the air): noted, for Link to take it himself if no hand grabs it
        // (ApplyVrClimbGrab's safety net, so that a ladder can always be climbed down: Link's balcony in Kokiri Forest
        // is a ladder's top, flag 4).
        uint32_t wallPoly = 0U;
        uint8_t wallBg = 0U;
        (void)memory.Read32(state.r[0] + 0x78U, &wallPoly);
        (void)memory.Read8(state.r[0] + 0x80U, &wallBg);
        if (from == 0x0015FDD8U && wallPoly != 0U) {
            const double now = Now();
            if (gWalkIn.Poly != wallPoly || now - gWalkIn.Last > 0.3) {
                gWalkIn.Poly = wallPoly;
                gWalkIn.BgId = wallBg;
                gWalkIn.Flags = state.r[2];
                gWalkIn.Since = now;
            }
            gWalkIn.Last = now;
        }
        static unsigned reported = 0U;
        if (reported++ < 3U)
            Trace("TRIAEVUM_VR the game's own climb start declined (a hand grabs instead): wall 0x%08X bg %u flags 0x%X\n",
                  wallPoly, wallBg, state.r[2]);
        state.r[0] = 0U;
        state.r[15] = from;
        *result = {oot3d::recomp::a32::ExitKind::Branch, from, oot3d::recomp::a32::FallbackReason::None, pc};
        return true;
    }
    if (pc == kPlayerSetupJumpSlash) {
        const uint32_t from = state.r[14];
        if (from != 0x0023C67CU && from != 0x004BBCFCU) return false;   // Another caller: left to the game
        const uint32_t play = state.r[0], player = state.r[1];
        if (from == 0x004BBCFCU) {
            Trace("TRIAEVUM_VR the game's mid-air jump attack declined (first person)%s\n", "");
            state.r[15] = from;
            *result = {oot3d::recomp::a32::ExitKind::Branch, from, oot3d::recomp::a32::FallbackReason::None, pc};
            return true;
        }
        // Held in both hands, the Biggoron Sword still does the game's own jump attack during
        // Z-targeting.
        if (gHeldAction == 5U && gHeavy.TwoHanded) {
            Trace("TRIAEVUM_VR the Biggoron Sword's jump attack (both hands): the game's own%s\n", "");
            return false;
        }
        // The plain jump, as the game's own for that A otherwise (REG(69) / 100, its voice).
        uint32_t regsPointer = 0U, regs = 0U, voice = 0U, scaleBits = 0U;
        uint16_t reg69 = 500U;
        if (memory.Read32(0x0023C770U, &regsPointer) && regsPointer != 0U && memory.Read32(regsPointer, &regs) &&
            regs != 0U)
            (void)memory.Read16(regs + 158U, &reg69);
        (void)memory.Read32(0x0023C760U, &voice);
        float scale = 0.01F;
        if (memory.Read32(0x0023C774U, &scaleBits)) scale = std::bit_cast<float>(scaleBits);
        state.r[0] = player;
        state.r[1] = 149U;
        state.r[2] = play;
        state.r[3] = voice;
        state.vfp[0] = std::bit_cast<uint32_t>(static_cast<float>(static_cast<int16_t>(reg69)) * scale);
        Trace("TRIAEVUM_VR the game's jump attack is a plain jump (first person)%s\n", "");
        state.r[15] = kPlayerSetupJump;
        *result = {oot3d::recomp::a32::ExitKind::Branch, kPlayerSetupJump, oot3d::recomp::a32::FallbackReason::None, pc};
        return true;
    }
    // The game's first-person aim is declined (as while Z-targeting: it returns 1).
    state.r[0] = 1U;
    const uint32_t next = state.r[14];
    state.r[15] = next;
    *result = {oot3d::recomp::a32::ExitKind::Branch, next, oot3d::recomp::a32::FallbackReason::None, pc};
    return true;
}

bool VrAimItemSlot(int slot) {
    if (slot < 0 || slot > 3) return false;
    const uint8_t item = gSlotItems[slot];
    return BowItem(item) || item == 0x0AU || item == 0x0BU;   // The bow, the slingshot, the hookshots
}

bool VrTargeting() { return gTargeting; }
// The game's lock, as the game itself tests it (its camera at 0x252E88, its reticle at 0x461844): the actor Link's
// update holds (his focus actor, player+0x16F8) with its hold timer (player+0x1700) at 8 or more - not stateFlags1
// 0x10, which only some of his actions keep up to date, nor a conversation's (stateFlags1 0x20000040, his actor's flag
// 0x100), which sets the same pointer.
bool gTargetLocked = false, gTargetAvailable = false;
std::atomic<bool> gTargetRelease{false};
bool VrTargetLocked() { return gTargetLocked; }
bool VrTargetAvailable() { return gTargetAvailable; }
void VrReleaseTarget() { gTargetRelease = true; }

bool VrZOptionHold() { return gZHold; }

// The hookshots and the boomerang, as Majora's Mask VR's items: Link walks while their trigger is held (the game's own
// aim, which stands him still, is declined in first person).
// - A hookshot fires on the trigger's press, by the game's own release between frames (ApplyVrBowArrow). A press with
// it not in hand does not take it out: the wheel's pick does (VrItemTrigger).
// - The boomerang is in hand once chosen on the wheel, as the hookshots, and thrown by hand as the trigger lets go
// (UpdateBoomerangThrow, ApplyVrThrow); its button is never pressed.
namespace {
struct ItemTap {
    uint8_t Item = 0xFFU;
    bool Trigger = false, Armed = false, Pressed = false;
    int Stage = 0;   // 1: being taken out
    int Tries = 0;
    double EquipUntil = 0.0, RetryAt = -1.0, FireFrom = 0.0, LetGoSince = -1.0;
};
ItemTap gItemTap;
// A hookshot's press waits this long before it fires: a grip squeezed meanwhile (the item wheel's, the hand's squeeze
// pulling the trigger with it) drops it, so that the wheel's grip never fires the hookshot.
constexpr double kHookGripWait = 0.06;
// No press counts until the trigger has been seen let go this long with the hook in the hand.
constexpr double kHookLetGo = 0.2;
// Keep the initial take-out window even when the hook actor appears early in the animation.
// The neutral interval can overlap it. Repeat shots only need the normal trigger release.
constexpr double kItemEquipWindow = 0.6;
// The wheel's pick not yet taken out: the item it gave the hand's slot (VrWheelState::PickSerial, PickedItem), and
// until when.
unsigned gPickSeen = 0U;
uint8_t gPickWant = 0xFFU;
double gPickWantUntil = -1.0;
} // namespace

// The hookshots and the boomerang are never taken out or fired merely by being equipped:
// - Taken out once, when it is the item the wheel has just given the hand's slot (the pick put on Item II between
// frames, VrWheelState::PickSerial) and the slot's item has become it - never because it merely sits on the slot. The
// wheel's choice is set at once but the save's Item II a frame or more later, so taking out whatever the slot holds
// would bring a hookshot left there by an earlier pick into the hand as another item is picked. One more try follows
// 0.7 s later if the game refused the first with the hand empty.
// - Fired only by a press made with the hook already in the hand and the trigger seen let go before it (the boolean off
// and the analog under a quarter, for kHookLetGo) - then at once (kHookGripWait, the grip's guard). A press during the
// take-out is not kept: letting go of the grip to pick from the wheel moves the trigger finger.
bool VrItemTrigger(int slot, bool trigger, bool walking, bool* takeOut, bool gripSqueezed) {
    auto& h = gItemTap;
    if (takeOut != nullptr) *takeOut = false;
    const double now = Now();
    // The wheel's pick, noted whatever is on the slot now.
    if (const auto& wheel = VrWheel(); wheel.PickSerial != gPickSeen) {
        gPickSeen = wheel.PickSerial;
        gPickWant = wheel.PickedItem == 0xFEU && slot >= 0 && slot < 4 ? gSlotItems[slot] : wheel.PickedItem;
        gPickWantUntil = now + 1.0;
    }
    const uint8_t item = slot >= 0 && slot < 4 ? gSlotItems[slot] : 0xFFU;
    const bool hookshot = item == 0x0AU || item == 0x0BU, boomerang = item == 0x0EU;
    (void)walking;
    if (!hookshot && !boomerang) {
        h = {};
        return trigger;
    }
    if (h.Item != item) {
        h = {};
        h.Item = item;
    }
    const bool pressed = trigger && !h.Trigger;
    h.Trigger = trigger;
    const bool inHand = boomerang ? gHeldAction == 20U : gHeldAction == 16U || gHeldAction == 17U;
    const char* const name = boomerang ? "boomerang" : "hookshot";
    // Taken out by the game's own use of it (Player_UseItem, between frames: gUseItem), not by its button: the button's
    // tap would fire the hookshot as it comes out, and the boomerang's would ready and throw it itself. Not where the
    // game has the slot's button off.
    const bool given = gPickWant == item && now < gPickWantUntil;
    const bool again = h.RetryAt >= 0.0 && now >= h.RetryAt && gHeldAction == 0U && h.Tries < 2;
    if (!inHand && h.Stage == 0 && (given || again) && !gSlotOff[slot]) {
        h.Stage = 1;
        h.EquipUntil = now + kItemEquipWindow;
        h.RetryAt = now + 0.7;
        ++h.Tries;
        gPickWant = 0xFFU;
        gUseItem = item;
        Trace("TRIAEVUM_VR %s: taken out, picked on the wheel (the game's use of item 0x%02X%s)\n", name, item,
              h.Tries > 1 ? "; a second try" : "");
    }
    if (inHand) h.RetryAt = -1.0, gPickWant = gPickWant == item ? static_cast<uint8_t>(0xFFU) : gPickWant;
    if (h.Stage == 1 && (inHand || now >= h.EquipUntil)) h.Stage = 0;
    if (hookshot && given && inHand) h.EquipUntil = now + kItemEquipWindow;
    if (boomerang) return false;   // Thrown by hand as the trigger lets go: UpdateBoomerangThrow, ApplyVrThrow
    // Majora's Mask VR's hookshot: fired at the trigger's press along the hand, Link walking on (the game's own
    // release, between frames: ApplyVrBowArrow).
    Fast::Vr::ControllerState controls;
    const bool right = Fast::Vr::DominantHand() == Fast::Vr::kRightHand;
    // CombatControls hides the start of a squeeze during the wheel's press guard. Its synthetic zero
    // must not finish the hook's neutral interval. Only the filtered item trigger can request a shot.
    const bool tracked = Fast::Vr::LatestControllers(&controls);
    const float analog = tracked ? (right ? controls.RightTrigger : controls.LeftTrigger) : 0.0F;
    const float grip = tracked ? (right ? controls.RightGrip : controls.LeftGrip) : 0.0F;
    if (!gHookInHand || given || !tracked || gripSqueezed || grip >= 0.25F || VrWheel().TriggerRearm) {
        h.Armed = h.Pressed = false;
        h.LetGoSince = -1.0;
    } else if (trigger || analog >= 0.25F) {
        h.LetGoSince = -1.0;
    } else {
        if (h.LetGoSince < 0.0) h.LetGoSince = now;
        if (!h.Armed && now >= h.EquipUntil && now - h.LetGoSince >= kHookLetGo) {
            h.Armed = true;
            Trace("TRIAEVUM_VR hookshot: in the hand, the trigger let go: a press now fires it%s\n", "");
        }
    }
    if (pressed) {
        if (h.Armed && gHookInHand) {
            h.Pressed = true;
            h.FireFrom = now + kHookGripWait;
            Trace("TRIAEVUM_VR hookshot: the trigger pressed (waiting for grip guard)%s\n", "");
        } else {
            Trace("TRIAEVUM_VR hookshot: a press not counted (%s)\n",
                  !gHookInHand ? "the hook is not in the hand yet" :
                  now < h.EquipUntil ? "still equipping" : "the trigger had not been let go since it came into the hand");
        }
    }
    if (h.Pressed && now >= h.FireFrom && gHookInHand && !gHookFire && !VrWheelHoldsTrigger()) {
        gHookFire = true;
        h.Pressed = false;
        h.Armed = false;   // The next shot needs the trigger let go again
        h.LetGoSince = -1.0;
    }
    return false;
}

bool VrItemHoldsStill() { return false; }   // Majora's Mask VR's hookshot: Link never stands still for it

bool VrZOurs() { return gZ.Ours; }

bool VrZPress(bool wanted, bool itemWanted) {
    auto& z = gZ;
    const double now = Now();
    // An item's trigger: wanted a moment longer, as the hookshot fires when its button lets go.
    if (itemWanted) z.WantUntil = now + 0.3;
    wanted = wanted || itemWanted || now < z.WantUntil;
    if (gZHold) {   // Hold: L held while wanted
        z.Ours = wanted;
        return wanted;
    }
    // Switch: a press turns it on, another off (the player's own targeting is left alone).
    if (now < z.PulseUntil) return true;
    if (wanted && !gTargeting && now >= z.NextPulse) {
        z.PulseUntil = now + 0.1;
        z.NextPulse = now + 0.6;
        z.Ours = true;
        Trace("TRIAEVUM_VR Z: pressed on (%s)\n", itemWanted ? "an item's trigger" : "the bow");
        return true;
    }
    if (!wanted && z.Ours && gTargeting && now >= z.NextPulse) {
        z.PulseUntil = now + 0.1;
        z.NextPulse = now + 0.6;
        z.Ours = false;
        Trace("TRIAEVUM_VR Z: pressed off%s\n", "");
        return true;
    }
    if (!wanted && !gTargeting) z.Ours = false;
    return false;
}

#include "oot3d_vr_fishing.inc"

void UpdateVrCombat(oot3d::recomp::a32::MemoryBus &memory) {
    gGrabCue.Valid = false;
    LatchFrameHands();   // This game frame's hands: FrameHand
    EndBowReticle(memory);
#if OOT3D_VR_TESTING_TAB
    (void)VrTestSize(VrTestSizeKind::Pot);   // The Testing page's sizes read at the start (once vr.cfg's place is known)
    // Tests: TRIAEVUM_VR_TEST_SIZE_AT="<seconds>:<kind index>=<share>[;...]": a Testing page size set as its slider
    // would (a share of 0: its default), that long after the first frame
    if (static const char* sizeScript = std::getenv("TRIAEVUM_VR_TEST_SIZE_AT"); sizeScript != nullptr) {
        static const double begun = Now();
        static std::vector<bool> done;
        int index = 0;
        for (const char* p = sizeScript; p != nullptr && *p != '\0'; ++index) {
            double at = 0.0;
            int kind = 0;
            float share = 0.0F;
            if (std::sscanf(p, "%lf:%d=%f", &at, &kind, &share) == 3) {
                if (done.size() <= static_cast<size_t>(index)) done.resize(static_cast<size_t>(index) + 1U, false);
                if (!done[static_cast<size_t>(index)] && Now() - begun >= at) {
                    done[static_cast<size_t>(index)] = true;
                    std::fprintf(stderr, "TRIAEVUM_VR test: size of kind %d set at %.1f s\n", kind, Now() - begun);
                    (void)SetVrTestSize(static_cast<VrTestSizeKind>(kind), share, share <= 0.0F);
                }
            }
            p = std::strchr(p, ';');
            if (p != nullptr) ++p;
        }
    }
#endif
    {
        // The game's state the aimed items need (VrAimItemSlot, VrTargeting, VrZPress).
        uint32_t play = 0U, player = 0U, flags = 0U;
        uint8_t zOption = 0U;
        gTargeting = memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read32(play + kPlayPlayer, &player) &&
                     player != 0U && memory.Read32(player + 0x1710U, &flags) && (flags & 0x40030010U) != 0U;
        static uint32_t lastTargetBits = 0U;
        if ((flags & 0x40030010U) != lastTargetBits) {
            Trace("TRIAEVUM_VR Z: the game's targeting bits 0x%08X\n", flags & 0x40030010U);
            lastTargetBits = flags & 0x40030010U;
        }
        // Mounting puts the weapon away. Retrying the on-foot bow while the
        // saddle animation runs replaces the game's rider update. End that
        // request once, leaving fresh horseback draws available.
        if (player != 0U && (flags & 0x800000U) && !VrRiding()) {
            if (gBow.Owns && gBow.Slot >= 0 && VrWheel().Selected == gBow.Slot) ClearVrWheelSelection();
            if (gBow.Owns || gHolsterBow != 0U) VrBowStow();
            gBowDraw = {};
            gHolsterUse = 0xFFU;
        }
        gFlags1 = player != 0U ? flags : 0U;
        if (player == 0U || !memory.Read32(player + 0x1714U, &gFlags2)) gFlags2 = 0U;
        {
            // Princess Ruto carried, the door in front of Link (VrRutoCarried, VrDoorInFront), and each room she is
            // carried into (logged: she stays in his arms through doors and room planes)
            uint32_t held = 0U, heldId = 0U;
            uint8_t door = 0U, room = 0xFFU;
            const bool ruto = player != 0U && (flags & 0x800U) != 0U && memory.Read32(player + 0x1224U, &held) && held != 0U &&
                              memory.Read32(held, &heldId) && (heldId & 0xFFFFU) == 0x00A1U;
            if (player == 0U || !memory.Read8(player + 0x12A4U, &door)) door = 0U;
            gRutoCarried.store(ruto);
            gDoorType.store(door);
            static int carriedRoom = -1;
            uint8_t loading = 1U;   // (the room context's status, play + 0x4C30 + 0x7D1: 0 once no room is loading)
            if (ruto && (!memory.Read8(play + 0x4C30U + 0x7D1U, &loading) || loading != 0U)) {
                // a room still loading: the current room may be one loaded early beside Link's
            } else if (ruto && memory.Read8(play + 0x4C30U, &room)) {
                const int now = static_cast<int8_t>(room);
                if (carriedRoom >= 0 && now >= 0 && now != carriedRoom)
                    std::fprintf(stderr, "TRIAEVUM_VR Ruto carried from room %d into room %d (still in Link's arms)\n", carriedRoom, now);
                carriedRoom = now;
            } else {
                carriedRoom = -1;
            }
        }
        {
            // The lock itself (VrTargetLocked), and what a Z press would lock: the actor the game's fairy hovers over
            // (play+0x2130; an actor flagged 0x08000000 she visits and a press cannot lock; no press counts with
            // stateFlags1 0x02000000).
            uint32_t focus = 0U, timer = 0U, linkFlags = 0U, hover = 0U, hoverFlags = 0U;
            const bool have = player != 0U && memory.Read32(player + 0x16F8U, &focus) && memory.Read32(player + 0x1700U, &timer) &&
                              memory.Read32(player + 4U, &linkFlags);
            const bool talking = (flags & 0x20000040U) != 0U || (linkFlags & 0x100U) != 0U;
            if (gTargetRelease.exchange(false) && have && focus != 0U && !talking) {
                // The game's own release, 0x334354: no actor held, no Switch hold, and its timer at 0, at which its
                // next update clears its targeting bits.
                (void)memory.Write32(player + 0x16F8U, 0U);
                (void)memory.Write32(player + 0x1714U, gFlags2 & ~0x2000U);
                (void)memory.Write32(player + 0x1700U, 0U);
                gFlags2 &= ~0x2000U;
                focus = 0U;
                Trace("TRIAEVUM_VR Z: the game's lock let go%s\n", "");
            }
            gTargetLocked = have && focus != 0U && static_cast<int32_t>(timer) >= 8 && !talking;
            gTargetAvailable = have && focus == 0U && !talking && (flags & 0x02000000U) == 0U &&
                               memory.Read32(play + 0x2130U, &hover) && hover != 0U && memory.Read32(hover + 4U, &hoverFlags) &&
                               (hoverFlags & 0x08000000U) == 0U;
            static uint32_t lastHover = 0U, lastFocus = 0U;
            if (hover != lastHover || focus != lastFocus) {
                Trace("TRIAEVUM_VR Z: the game's fairy at actor 0x%08X (flags 0x%08X), its lock 0x%08X\n", hover, hoverFlags, focus);
                lastHover = hover, lastFocus = focus;
            }
        }
        // A locked jump starts at takeoff (SetupJump clears the ground bit and
        // writes vertical speed). A fall, or targeting mid-flight, cannot arm it.
        auto& jump = gCombat;
        uint16_t floor = 0U;
        uint32_t vy = 0U;
        const bool valid = player != 0U && memory.Read16(player + 0x90U, &floor);
        const bool grounded = valid && (floor & 1U) != 0U;
        if (!valid || grounded || player != jump.JumpPlayer || (flags & 0x28202000U) != 0U) {
            jump.LockedJump = false;
        } else if (jump.Grounded && gTargetLocked && memory.Read32(player + 0x64U, &vy) &&
                   std::bit_cast<float>(vy) > 0.0F) {
            jump.LockedJump = true;
            jump.SwingAtTakeoff = jump.State.Serial;
            Trace("TRIAEVUM_VR locked jump started before swing %u\n", jump.SwingAtTakeoff + 1U);
        }
        jump.Grounded = grounded;
        jump.JumpPlayer = player;
        if (gBowDraw.Pending && gBowDraw.Player != player) gBowDraw = {};
        if (gSwordDraw.Pending && gSwordDraw.Player != player) gSwordDraw = {};
        if (player == 0U || !memory.Read8(player + kPlayerHeldItemAction, &gHeldAction)) gHeldAction = 0U;
        // Aim smoothing (vr.cfg aim_smoothing): the filter counts the other way round, 100 none
        static Oot3dVr::AimFilter aimFilter[2];
        const int dominant = Fast::Vr::DominantHand();
        const bool aimingHook = gHeldAction == 16U || gHeldAction == 17U;
        for (int hand = 0; hand < 2; ++hand) {
            const bool aiming = aimingHook ? hand == dominant : gBow.Owns && gHeldAction >= 8U && gHeldAction <= 15U && (hand != dominant || gHeldAction == 15U);
            gFrameHandsSteadied[hand] = aiming ? gHeldAction : 0;
            aimFilter[hand].apply(gFrameHands[hand], gFrameHandsSteadied[hand],
                                  100.0F - Fast::Vr::CurrentSettings().AimSmoothing, gFrameHandsLatched[hand]);
        }
        uint32_t speedBits = 0U;
        gLinkSpeed = player != 0U && memory.Read32(player + 0x6CU, &speedBits) ? std::abs(std::bit_cast<float>(speedBits)) : 0.0F;
        // His walking speed's cap put back, should the step that halved it not have returned (BigShieldWalkCap)
        if (player != 0U) BigShieldWalkCap(player, memory, false);
        // Tests: TRIAEVUM_VR_SPEED_TRACE=1 - Link's speed and what the game's walk works it out from, four times a second:
        // his speed (+0x6C), the stick's pull (+0x29CC), his speed's cap (+0x226C), the cap's cut (+0x1760), stateFlags1,
        // his place (+0x24) and how often this update ran in the last quarter second.
        if (static const bool speedTrace = std::getenv("TRIAEVUM_VR_SPEED_TRACE") != nullptr; speedTrace && player != 0U) {
            static double told = -1.0;
            static uint32_t frames = 0U;
            ++frames;
            if (Now() - told > 0.25) {
                const double span = Now() - told;
                told = Now();
                std::fprintf(stderr, "TRIAEVUM_VR speed frames: %.1f combat updates a second\n", told > 0.0 ? frames / span : 0.0);
                frames = 0U;
                uint32_t stick = 0U, cap = 0U, cut = 0U, sf1 = 0U, sf3 = 0U;
                uint8_t action = 0U;
                (void)memory.Read32(player + 0x29CCU, &stick);
                (void)memory.Read32(player + 0x226CU, &cap);
                (void)memory.Read32(player + 0x1760U, &cut);
                (void)memory.Read32(player + 0x1710U, &sf1);
                (void)memory.Read32(player + 0x29B8U, &sf3);
                (void)memory.Read8(player + kPlayerHeldItemAction, &action);
                uint8_t group[2] = {};
                (void)memory.Read8(player + 0x1B0U, &group[0]);
                (void)memory.Read8(player + 0x1B1U, &group[1]);
                uint32_t at[3] = {};
                for (uint32_t i = 0; i < 3U; ++i) (void)memory.Read32(player + 0x24U + i * 4U, &at[i]);
                uint32_t actionFunc = 0U;
                (void)memory.Read32(player + 0x1708U, &actionFunc);
                std::fprintf(stderr, "TRIAEVUM_VR speed groups %u %u at %.1f %.1f %.1f time %.3f action 0x%08X\n", group[0],
                             group[1], std::bit_cast<float>(at[0]), std::bit_cast<float>(at[1]), std::bit_cast<float>(at[2]), Now(),
                             actionFunc);
                std::fprintf(stderr, "TRIAEVUM_VR speed: %.2f (stick %.1f, cap %.2f, cut %.2f) flags1 0x%08X +0x29B8 0x%08X held %u shield in hand %d big %d\n",
                             gLinkSpeed, std::bit_cast<float>(stick), std::bit_cast<float>(cap), std::bit_cast<float>(cut), sf1, sf3,
                             static_cast<unsigned>(action), gCombat.ShieldInHand ? 1 : 0, gCombat.BigShield ? 1 : 0);
            }
        }
        // Tests: TRIAEVUM_VR_TEST_ZOPTION=0|1 sets the game's Z-Targeting option, Switch or Hold.
        static const char* const zOptionTest = std::getenv("TRIAEVUM_VR_TEST_ZOPTION");
        if (zOptionTest != nullptr && player != 0U) (void)memory.Write8(0x00587958U + 0x2DU, zOptionTest[0] == '1' ? 1U : 0U);
        gZHold = memory.Read8(0x00587958U + 0x2DU, &zOption) && zOption != 0U;
        // The save's equipment, its sword's nibble: 3 the Biggoron Sword or the Giant's Knife.
        uint16_t equipment = 0U;
        const bool biggoronBefore = gBiggoronEquipped;
        gBiggoronEquipped = memory.Read16(0x00587958U + 0x8AU, &equipment) && (equipment & 0xFU) == 3U;
        if (gBiggoronEquipped != biggoronBefore)
            Trace("TRIAEVUM_VR the Biggoron Sword %s (equipment 0x%04X): the shield %s\n",
                  gBiggoronEquipped ? "equipped" : "no longer equipped", equipment,
                  gBiggoronEquipped ? "is not in the hand" : "is back");
        // Traces: the boomerang's stateFlags1 while it is in hand.
        static uint32_t lastBoomFlags = 0U;
        if (gHeldAction == 20U && flags != lastBoomFlags) {
            Trace("TRIAEVUM_VR boomerang: flags 0x%08X\n", flags);
            lastBoomFlags = flags;
        }
        // Traces: the hookshot's hook leaving Link's hand and coming back (heldActor's changes).
        static uint32_t lastHook = 0xFFFFFFFFU;
        uint32_t hook = 0U;
        gHookInHand = (gHeldAction == 16U || gHeldAction == 17U) && player != 0U && memory.Read32(player + 0x1224U, &hook) &&
                      hook != 0U;
        hook = 0U;
        if ((gHeldAction == 16U || gHeldAction == 17U) && memory.Read32(player + 0x1224U, &hook) && hook != lastHook) {
            if (lastHook != 0xFFFFFFFFU) Trace("TRIAEVUM_VR hookshot: the hook %s\n", hook == 0U ? "fired" : "in hand");
            lastHook = hook;
        }
        for (int slot = 0; slot < 4; ++slot)
            if (!SlotItem(memory, slot, &gSlotItems[slot])) gSlotItems[slot] = 0xFFU;
        {
            // The buttons' states, 0x588EC8: Y, X, I, II - 0xFF where the game has that button off.
            static constexpr uint32_t kState[4] = {1U, 2U, 3U, 0U};   // Up X, right I, down II, left Y
            uint32_t states = 0U;
            const bool have = memory.Read32(0x00588EC8U, &states);
            for (int slot = 0; slot < 4; ++slot) gSlotOff[slot] = have && ((states >> (kState[slot] * 8U)) & 0xFFU) == 0xFFU;
        }
        static uint32_t lastSlots = 0U;
        const uint32_t slots = gSlotItems[0] | (gSlotItems[1] << 8U) | (gSlotItems[2] << 16U) | (static_cast<uint32_t>(gSlotItems[3]) << 24U);
        if (slots != lastSlots) {
            lastSlots = slots;
            Trace("TRIAEVUM_VR wheel items: X 0x%02X, I 0x%02X, II 0x%02X, Y 0x%02X\n", gSlotItems[0], gSlotItems[1],
                  gSlotItems[2], gSlotItems[3]);
        }
    }
    auto& c = gCombat;
    float matrix[4];
    const bool story = VrStoryCutscene();
    if (story) {
        gHeavy = {};
        gHandFrame = {};
        gHandFramePublished.reset();
        gSpinGlow = {};
        // These actions can be waiting for a later frame even with no new controller samples.
        gItemTap = {};
        gHookFire = false;
        gPickWant = 0xFFU;
        gPickSeen = VrWheel().PickSerial;
        gRelease = {};
        gBoomerang.Time = gNut.Time = -1.0;
        gSwapAction = -1;
        gArrowSwap = 0U;
        gNockWaits = gArrowBuzz = false;
        gArrowPicker = {};
        if (gArrowRequest != ArrowRequest::Remove) gArrowRequest = ArrowRequest::None;
        // The native limb animation now bypasses the normal end-of-swing path. Only reset
        // a VR sweep if the same play state and Link still own it, never a replacement actor.
        if (c.SwordForced) {
            uint32_t play = 0U, player = 0U, id = 0U;
            uint8_t kind = 0U;
            if (memory.Read32(0x005043E0U, &play) && play != 0U && play == c.SwordPlay &&
                memory.Read8(play + 0x100U, &kind) && kind == 3U &&
                memory.Read32(play + kPlayPlayer, &player) && player != 0U && player == c.SwordPlayer &&
                memory.Read32(player, &id) && (id & 0x00FFFFFFU) == 0x00020000U) {
                EndSwordSweep(memory, player);
                Trace2("cutscene closed active sword sweep", player, 0U);
            }
            c.SwordForced = false;
        }
        // A short scene can end before a spin or a pending hammer stroke would otherwise expire.
        c.HammerPendingUntil = c.HammerReachUntil = -1.0;
        c.ShieldNeedsRelease = true;
        c.ShieldInHand = c.BigShield = c.LastShieldBlock = false;
        gShieldMatrixPlayer = 0U;
        gShieldQuadValid = false;
        gShieldPlacedAt = -1.0;
        gShieldReach = 0.0F;
    }
    const bool tracked = !story && VrFirstPersonStick(matrix) && !Fast::Vr::GameCinema();
    UpdateFishing(memory, tracked);
    const bool firstPerson = tracked && !Fishing::Active();
    if (Fishing::Active()) {
        c.ShieldInHand = c.BigShield = false;
        c.ShieldNeedsRelease = true;
        gShieldMatrixPlayer = 0U;
    }
    // Sample the shoulder slots before item handlers can spend this press.
    if (!firstPerson) {
        gBowDraw = {};
        gSwordDraw = {};
    }
    UpdateShoulder(memory, firstPerson);
    UpdateBowPhysics(memory, firstPerson);
    UpdateBoomerangThrow(memory, firstPerson);
    UpdateThrowables(memory, firstPerson);
    UpdateCarry(memory, firstPerson);
    UpdateClimb(firstPerson);
    UpdateDive(firstPerson);
    UpdateBottle(memory, firstPerson);
    UpdateMasks(memory, firstPerson);
    if (!firstPerson) {
        c.ShieldGripHeld = false;
        c.Grounded = c.LockedJump = false;
        c.HammerSideAt = -1.0;
        if (c.Active) {
            c.Gate.Reset();
            c.HandGate.Reset();
            c.Spin.Reset();
            gStrike.Cancel();
            gStrike.ClearHit();
            gChargeRemainders.clear();
            c.Window.Cancel();
            c.Blade.clear();
            ++c.Epoch;
        }
        c.Active = false;
        c.State.WindowOpen = false;
        gHeavy.Valid = false;
        return;
    }
    c.Active = true;
    if (uint32_t play = 0U, player = 0U; memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read32(play + kPlayPlayer, &player))
        TestSwordAt(memory, play, player);
    const int hand = Fast::Vr::DominantHand();
    // The held sword's whole blade, so that all of it is tested against walls and touches them before the hand does:
    // the game's own lengths (code.bin 0x4DC290 {0, 4000 Master, 3000 Kokiri, 5500 Giant's/Biggoron, 0, 2500 hammer},
    // model units along bone 16's +X). The hammer and the Deku Stick use 3000: their slam and swings are tuned on it.
    // The broken Giant's Knife: its stub's own tip. The hit lines begin where the blade leaves the guard (HeldBladeSpan).
    float bladeStart = 0.0F, bladeLength = 3000.0F;
    HeldBladeSpan(gHeldAction, &bladeStart, &bladeLength);
    const VrBladeGeometry blade = VrSwordBlade(bladeLength);
    // The sword's two hit lines in the grip's space, metres (PlaceSwordQuads): the game's X round the blade shrunk to
    // hug it - the blade's own line, y = 400 in the hand bone's units, from the hand to the tip and the reach aid past
    // it.
    float hitLocal[2][2][3];
    {
        const auto& hug = HugRulesNow();
        const mmvr::Matrix calibration = SwordHandCalibration(hand);
        float origin[3], along[3];
        ModelPoint(calibration, 0.0F, 0.0F, 0.0F, origin);
        ModelPoint(calibration, 1000.0F, 0.0F, 0.0F, along);
        const float metresPerUnit = std::sqrt((along[0] - origin[0]) * (along[0] - origin[0]) + (along[1] - origin[1]) * (along[1] - origin[1]) +
                                              (along[2] - origin[2]) * (along[2] - origin[2])) / 1000.0F;
        const float h = metresPerUnit > 1.0e-7F ? hug.Hug / metresPerUnit : 150.0F;
        const float aid = std::min(0.2F * bladeLength, metresPerUnit > 1.0e-7F ? hug.Reach / metresPerUnit : 500.0F);
        gHitLineAid = aid;
        ModelPoint(calibration, bladeStart, 400.0F + h, -h, hitLocal[0][0]);
        ModelPoint(calibration, bladeLength + aid, 400.0F - h, h, hitLocal[0][1]);
        ModelPoint(calibration, bladeStart, 400.0F - h, h, hitLocal[1][0]);
        ModelPoint(calibration, bladeLength + aid, 400.0F + h, -h, hitLocal[1][1]);
        // TRIAEVUM_VR_COMBAT_TRACE: the hit lines of each sword taken in hand, in model units and in metres from the grip.
        static uint8_t toldHeld = 0xFFU;
        static bool toldBroken = false;
        if (gHeldAction >= 3U && gHeldAction <= 5U && (toldHeld != gHeldAction || toldBroken != gBrokenKnifeShown)) {
            toldHeld = gHeldAction, toldBroken = gBrokenKnifeShown;
            float handEnd[3];
            ModelPoint(calibration, bladeStart, 400.0F, 0.0F, handEnd);
            const float tipEnd[3] = {0.5F * (hitLocal[0][1][0] + hitLocal[1][1][0]), 0.5F * (hitLocal[0][1][1] + hitLocal[1][1][1]),
                                     0.5F * (hitLocal[0][1][2] + hitLocal[1][1][2])};
            Trace("TRIAEVUM_VR sword hit lines (held %u%s): from model x %.0f (the blade's start; %s) to %.0f (+%.0f reach aid), "
                  "%.1f units each side; from the grip %.3f m to %.3f m\n",
                  gHeldAction, gHeldAction == 5U && gBrokenKnifeShown ? ", broken" : "", bladeStart,
                  HiltHits() ? "TRIAEVUM_VR_SWORD_HILT: from the hand" : "measured", bladeLength, aid, h,
                  std::sqrt(Dot3(handEnd, handEnd)), std::sqrt(Dot3(tipEnd, tipEnd)));
        }
    }
    Fast::Vr::HandSample samples[Fast::Vr::kHandHistory];
    const size_t count = Fast::Vr::HandHistory(hand, c.LastTime, samples, Fast::Vr::kHandHistory);
    Fast::Vr::ControllerState controls;
    const bool haveControls = CombatControls(&controls);
    const float trigger = haveControls ? (hand == Fast::Vr::kRightHand ? controls.RightTrigger : controls.LeftTrigger) : 0.0F;
    Fast::Vr::HeadState head;
    const bool haveHead = Fast::Vr::LatestHead(&head);
    // The Biggoron Sword in hand (held action 5): one hand or two (HeavySword). The Megaton Hammer (7) shares
    // HeavySword's weight and its second-hand grip.
    const bool biggoron = gHeldAction == 5U || gHeldAction == 7U;
    {
        auto& h = gHeavy;
        bool twoHanded = false;
        if (biggoron && haveControls) {
            const int other = hand == Fast::Vr::kRightHand ? Fast::Vr::kLeftHand : Fast::Vr::kRightHand;
            Fast::Vr::HandSample swordHand, offHand;
            const float offGrip = other == Fast::Vr::kRightHand ? controls.RightGrip : controls.LeftGrip;
            if (Fast::Vr::LatestHand(hand, &swordHand) && swordHand.Valid && Fast::Vr::LatestHand(other, &offHand) &&
                offHand.Valid) {
                const float apart = std::sqrt(
                    (swordHand.Grip.Position[0] - offHand.Grip.Position[0]) * (swordHand.Grip.Position[0] - offHand.Grip.Position[0]) +
                    (swordHand.Grip.Position[1] - offHand.Grip.Position[1]) * (swordHand.Grip.Position[1] - offHand.Grip.Position[1]) +
                    (swordHand.Grip.Position[2] - offHand.Grip.Position[2]) * (swordHand.Grip.Position[2] - offHand.Grip.Position[2]));
                twoHanded = offGrip > (h.TwoHanded ? 0.4F : 0.6F) && apart < (h.TwoHanded ? 0.35F : 0.25F);
                // TRIAEVUM_VR_COMBAT_TRACE: the two hands, every other second.
                if (static double told = -1.0; Now() - told > 2.0) {
                    told = Now();
                    Trace("TRIAEVUM_VR second hand: the hands %.0f cm apart, the other hand's grip %.2f: %s\n", apart * 100.0F, offGrip,
                          twoHanded ? "both hands on it" : "one hand");
                }
            }
        }
        if (biggoron && twoHanded != h.TwoHanded) {
            Fast::Vr::HapticPulse(Fast::Vr::kLeftHand, twoHanded ? 0.25F : 0.15F);
            Fast::Vr::HapticPulse(Fast::Vr::kRightHand, twoHanded ? 0.25F : 0.15F);
            Trace("TRIAEVUM_VR the %s in %s\n", gHeldAction == 7U ? "Megaton Hammer" : "Biggoron Sword",
                  twoHanded ? "both hands" : "one hand (heavy)");
        }
        h.TwoHanded = biggoron && twoHanded;
        h.Hammer = gHeldAction == 7U;
        if (!biggoron) {
            h.Valid = false;
            h.Weight = 1.0F;   // Taken up heavy
        }
        h.Hand = hand;
    }
    const float heavy = biggoron ? gHeavy.Weight : 0.0F;
    // Majora's Mask VR's defaults; the Biggoron Sword in one hand needs a longer, faster stroke and recovers slower
    // (cumbersome; its damage stays the game's).
    // The Megaton Hammer takes a deliberate blow only - a fast, long stroke (2.2 m/s over 45 cm) and a slower recovery
    // - so that its window (and with it the ground shake its head makes on any floor) is never opened by accident, by a
    // brisk wave or a brush of the floor.
    const bool hammer = gHeldAction == 7U;
    const mmvr::SwingTuning tuning = hammer ? mmvr::SwingTuning{2.2F, 0.45F, 0.25F, 0.6, true}
                                            : mmvr::SwingTuning{1.2F + 0.2F * heavy, 0.28F + 0.08F * heavy, 0.25F, 0.25 + 0.35 * heavy, true};
    // Majora's Mask VR's blocked swing: no swing (an open window ends) while blocked, felt as it begins.
    const bool blocked = gSwordWalled || gSwordFar;
    static bool wasBlocked = false;
    if (blocked && !wasBlocked && gHeldAction >= 3U && gHeldAction <= 7U) {
        Fast::Vr::HapticPulse(hand, 0.35F);
        c.Window.Cancel();
        Trace("TRIAEVUM_VR the blade is blocked (%s)\n", gSwordWalled ? "a wall before it" : "out of reach");
    }
    wasBlocked = blocked;
    // A sword out, not a Deku Stick
    const bool chargeAllowed = gHeldAction >= 3U && gHeldAction <= 5U && VrWheel().Selected < 0 && !gThrow.Owns && !gAtShoulder &&
                             !gClimb.Active && !blocked;
    if (!chargeAllowed || !haveHead || !haveControls || VrDoorBusy() ||
        (gSpinGlow.Active && gSpinGlow.Sword != int(gHeldAction) - 2)) gStrike.Cancel();
    for (size_t index = 0; index < count; ++index) {
        auto sample = samples[index];
        TestSwordHand(&sample);
        if (biggoron) {
            // Its weight is eased toward one hand's or two's, then the weighted pose is applied.
            const double dt = gHeavy.Valid ? std::clamp(sample.Time - gHeavy.Time, 0.0, 0.1) : 0.0;
            const float target = gHeavy.TwoHanded ? 0.0F : 1.0F;
            gHeavy.Weight += (target - gHeavy.Weight) * (1.0F - std::exp(-static_cast<float>(dt) / 0.2F));
            const auto raw = sample;
            HeavySwordUpdate(&sample);
            // Traces: the weighted tip against the hand's own, now and then.
            static double tipTraced = 0.0;
            if (sample.Time - tipTraced > 2.0) {
                tipTraced = sample.Time;
                float rawTip[3], heavyTip[3];
                Fast::Vr::Rotate(raw.Grip.Orientation, blade.Tip, rawTip);
                Fast::Vr::Rotate(sample.Grip.Orientation, blade.Tip, heavyTip);
                Trace("TRIAEVUM_VR the Biggoron's tip: weight %.2f, %.2f m below the hand's own, %.2f m from it\n",
                      gHeavy.Weight,
                      (rawTip[1] + raw.Grip.Position[1]) - (heavyTip[1] + sample.Grip.Position[1]),
                      std::sqrt((rawTip[0] + raw.Grip.Position[0] - heavyTip[0] - sample.Grip.Position[0]) *
                                    (rawTip[0] + raw.Grip.Position[0] - heavyTip[0] - sample.Grip.Position[0]) +
                                (rawTip[1] + raw.Grip.Position[1] - heavyTip[1] - sample.Grip.Position[1]) *
                                    (rawTip[1] + raw.Grip.Position[1] - heavyTip[1] - sample.Grip.Position[1]) +
                                (rawTip[2] + raw.Grip.Position[2] - heavyTip[2] - sample.Grip.Position[2]) *
                                    (rawTip[2] + raw.Grip.Position[2] - heavyTip[2] - sample.Grip.Position[2])));
            }
        }
        c.LastTime = sample.Time;
        // The hand's speed over the last 60 ms, and its peak in the swing's window (the force).
        if (sample.Valid) {
            c.HandTrail.push_back({sample.Time, {sample.Grip.Position[0], sample.Grip.Position[1], sample.Grip.Position[2]}});
            while (c.HandTrail.size() > 2U && sample.Time - c.HandTrail.front().Time > 0.06) c.HandTrail.pop_front();
            const auto& from = c.HandTrail.front();
            const double span = sample.Time - from.Time;
            c.HandSpeed = span >= 0.02 ? std::sqrt((sample.Grip.Position[0] - from.At[0]) * (sample.Grip.Position[0] - from.At[0]) +
                                                   (sample.Grip.Position[1] - from.At[1]) * (sample.Grip.Position[1] - from.At[1]) +
                                                   (sample.Grip.Position[2] - from.At[2]) * (sample.Grip.Position[2] - from.At[2])) /
                                             static_cast<float>(span)
                                       : 0.0F;
            if (c.Window.Active(sample.Time)) c.HandPeak = std::max(c.HandPeak, c.HandSpeed);
        } else {
            c.HandTrail.clear();
            c.HandSpeed = 0.0F;
        }
        float tip[3], base[3];
        Fast::Vr::Rotate(sample.Grip.Orientation, blade.Tip, tip);
        Fast::Vr::Rotate(sample.Grip.Orientation, blade.Base, base);
        for (int axis = 0; axis < 3; ++axis) {
            tip[axis] += sample.Grip.Position[axis];
            base[axis] += sample.Grip.Position[axis];
        }
        // The swing: the hand's gate (SwingRules). The tip's gate is kept running for the hammer's blow, the tip's
        // speed and the traces (what it alone would have counted).
        const auto& swingRules = SwingRulesNow();
        const bool tipSwung = c.Gate.Update({sample.Time, tip[0], tip[1], tip[2]}, c.Epoch, sample.Valid, tuning);
        mmvr::HandSwingTuning handTuning;
        // The Biggoron Sword in one hand: its pose already lags the hand (HeavySwordUpdate), and it takes 0.6 s to
        // recover. The hammer's level stroke (the Fire Temple's totems) has its own, lighter measure.
        handTuning.speed = hammer ? 1.0F + heavy / 6.0F : swingRules.Speed;
        handTuning.distance = hammer ? 0.15F * (1.0F + 0.2857F * heavy) : swingRules.Distance;
        handTuning.cooldown = swingRules.Cooldown + 0.35 * heavy;
        handTuning.time = swingRules.Time, handTuning.endSpeed = swingRules.EndSpeed;
        handTuning.handFloor = swingRules.HandFloor, handTuning.tipShare = swingRules.TipShare;
        const bool windowNow = c.Window.Active(sample.Time);
        // At the start of a short cut the gate's 85 ms velocity still includes
        // the preceding rest. Keep the first centimetres once the shorter grip
        // history sees motion. Keep full speed, travel and time requirements,
        // and leave the end of an active swing and heavy weapons alone.
        if (!windowNow && (gHeldAction == 3U || gHeldAction == 4U) && c.HandSpeed >= swingRules.EndSpeed)
            handTuning.endSpeed *= 0.5F;
        const mmvr::MotionPoint body{sample.Time, sample.Head[0], sample.Head[1], sample.Head[2]};
        const bool handSwung = c.HandGate.Update({sample.Time, sample.Grip.Position[0], sample.Grip.Position[1], sample.Grip.Position[2]},
                                                 {sample.Time, tip[0], tip[1], tip[2]}, c.Epoch, sample.Valid, windowNow, handTuning,
                                                 swingRules.Body && !hammer && sample.HeadValid ? &body : nullptr);
        const bool handMoves = c.HandGate.handSpeed >= swingRules.HammerHand;
        const bool swung = !swingRules.Hand ? tipSwung : hammer ? tipSwung && handMoves : handSwung;
        if (tipSwung && !swung && gHeldAction >= 3U && gHeldAction <= 7U)
            Trace("TRIAEVUM_VR no swing at %.2f s: the tip alone would have counted (%.2f m/s) - the hand %.2f m/s, %.0f cm in "
                  "its stroke%s\n",
                  sample.Time, c.Gate.speed, c.HandGate.handSpeed, c.HandGate.handTravel * 100.0F,
                  windowNow ? " (a swing's window is open)" : "");
        // Its window ends with the stroke (the hand slow, or turned back), but not before the least time.
        if (swingRules.Hand && !hammer && windowNow && c.HandGate.ended && sample.Time - c.WindowFrom >= swingRules.WindowMin) {
            c.Window.Cancel();
            Trace("TRIAEVUM_VR swing %u's window closed after %.2f s: the stroke is over (the hand %.2f m/s)\n", c.State.Serial,
                  sample.Time - c.WindowFrom, c.HandGate.handSpeed);
        }
        // The window's blade, in the world now (the body frame of the last camera update).
        VrBladeSample world;
        world.Time = sample.Time;
        world.Speed = c.Gate.speed;
        for (int axis = 0; axis < 3; ++axis) world.TrackTip[axis] = tip[axis];
        world.HitValid = sample.Valid;
        for (int line = 0; line < 2 && world.HitValid; ++line)
            for (int end = 0; end < 2 && world.HitValid; ++end) {
                float turned[3];
                Fast::Vr::Rotate(sample.Grip.Orientation, hitLocal[line][end], turned);
                for (int axis = 0; axis < 3; ++axis) turned[axis] += sample.Grip.Position[axis];
                world.HitValid = VrTrackingPointToWorld(turned, world.Hit[line][end]);
            }
        if (VrTrackingPointToWorld(tip, world.Tip) && VrTrackingPointToWorld(base, world.Base)) {
            c.Blade.push_back(world);
            while (c.Blade.size() > 32U || (c.Blade.size() > 1U && sample.Time - c.Blade.front().Time > 0.18))
                c.Blade.pop_front();
        }
        if (swung && blocked) Trace("TRIAEVUM_VR swing at %.2f s refused: the blade is blocked\n", sample.Time);
        // The hammer's blow must also be downward, as a slam: its head's travel over the last tenth of a second mostly
        // down, at 1.2 m/s or more. A blow found while the head still goes over the top (an overhead swing's first 45
        // cm are forward) waits up to 0.4 s for the stroke to turn down, rather than being refused.
        bool downward = true;
        if (hammer) {
            downward = false;
            const VrBladeSample to = c.Blade.empty() ? VrBladeSample{} : c.Blade.back();
            for (auto at = c.Blade.rbegin(); at != c.Blade.rend(); ++at) {
                if (to.Time - at->Time < 0.1) continue;
                const float travel[3] = {to.Tip[0] - at->Tip[0], to.Tip[1] - at->Tip[1], to.Tip[2] - at->Tip[2]};
                const float length = std::sqrt(travel[0] * travel[0] + travel[1] * travel[1] + travel[2] * travel[2]);
                const float metres = length / std::max(1.0F, Fast::Vr::UnitsPerMetre());
                downward = -travel[1] > 0.6F * length && metres / static_cast<float>(to.Time - at->Time) >= 1.2F;
                // The weighted hammer can lag the hand. Check a deliberate horizontal
                // stroke separately from the overhead slam, without arming a quake.
                if ((handSwung || swung) && !gSwordFar && (gFlags1 & 0x20000000U) == 0U &&
                    std::abs(travel[1]) < 0.5F * length && sample.Time - c.HammerSideAt > 0.3 &&
                    VrCurrentScene(memory) == 4)
                    c.HammerSideAt = sample.Time;
                break;
            }
            // Not the lift just after a blow struck the floor: lowered again, that is no new blow.
            if (swung && !downward && sample.Time - c.HammerStruckAt < 0.7) {
                Trace("TRIAEVUM_VR hammer lifted at %.2f s, %.2f s after the floor was struck: no blow\n", sample.Time,
                      sample.Time - c.HammerStruckAt);
            } else if (swung && !downward) {
                c.HammerPendingUntil = sample.Time + 0.4;
                Trace("TRIAEVUM_VR hammer swing at %.2f s not yet downward: waiting for it to come down\n", sample.Time);
            }
            // Coming down in an open window: a floor its head comes near is struck (UpdateVrViewBounds).
            if (downward && c.Window.Active(sample.Time)) c.HammerReachUntil = sample.Time + 0.15;
        }
        const bool turnedDown = hammer && !swung && downward && sample.Time < c.HammerPendingUntil;
        if (turnedDown) Trace("TRIAEVUM_VR hammer swing turned down at %.2f s: the blow's window\n", sample.Time);
        if ((swung || turnedDown) && !blocked && downward) {
            c.HammerPendingUntil = -1.0;
            if (hammer) c.HammerReachUntil = sample.Time + 0.15;
            c.Window.Arm(sample.Time, swingRules.Hand && !hammer ? swingRules.WindowMax : 0.45);
            c.WindowFrom = sample.Time;
            // Its stroke's start: the hand gate's; the hammer's and the tip gate's are taken as 0.15 s before.
            c.StrokeBegin = swingRules.Hand && !hammer && handSwung ? std::min(c.HandGate.swingBegan, sample.Time) : sample.Time - 0.15;
            c.HandPeak = c.HandSpeed;
            ++c.State.Serial;
            Fast::Vr::HapticPulse(hand, 0.2F + 0.3F * heavy, 0.02F + 0.06F * heavy);   // The Biggoron Sword's: a heavy thud
            // Majora's Mask VR's labels (for scripts; the damage is the same): a stab when the tip moved along the
            // blade, else horizontal or vertical by the travel.
            const auto& first = c.Blade.front();
            const auto& last = c.Blade.back();
            const float d[3] = {last.Tip[0] - first.Tip[0], last.Tip[1] - first.Tip[1], last.Tip[2] - first.Tip[2]};
            const float axis[3] = {last.Tip[0] - last.Base[0], last.Tip[1] - last.Base[1], last.Tip[2] - last.Base[2]};
            const float axisLength = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
            const float travel = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            const float along = axisLength > 0.0F ? (d[0] * axis[0] + d[1] * axis[1] + d[2] * axis[2]) / axisLength : 0.0F;
            c.Kind = along > 0.75F * travel ? 2 : std::hypot(d[0], d[2]) > std::fabs(d[1]) ? 1 : 0;
            const char* kind = c.Kind == 2 ? "stab" : c.Kind == 1 ? "horizontal" : "vertical";
            Trace("TRIAEVUM_VR swing at %.2f s: the hand %.2f m/s (with the tip's share %.2f; the tip %.2f), %.0f cm in its stroke "
                  "(%.0f with the tip's share; %.0f relative to the head); %.0f units of blade travel (%s)\n",
                  sample.Time, c.HandGate.handSpeed, c.HandGate.speed, c.Gate.speed, c.HandGate.handTravel * 100.0F,
                  c.HandGate.travel * 100.0F, c.HandGate.ownTravel * 100.0F, travel, kind);
        }
        // The sword's charge: the sword hand's trigger held.
        if (haveHead) {
            const float* q = head.Head.Orientation;
            const float forwardX = -2.0F * (q[0] * q[2] + q[3] * q[1]);
            const float forwardZ = -(1.0F - 2.0F * (q[0] * q[0] + q[1] * q[1]));
            const float yaw = std::atan2(-forwardX, -forwardZ);
            // Allowed with the Master Sword, the Kokiri Sword or the Biggoron Sword out and no item from the wheel.
            // Without reach the trigger only charges: letting go or turning round never spins.
            c.Spin.Update(sample.Time, c.Epoch, sample.Valid && chargeAllowed && !VrDoorBusy(), trigger, yaw, 0.0F, false,
                          2.0F, true);
        }
    }
    // The Biggoron Sword in both hands: the other hand's place on the hilt, from the sword hand's pose - a hand's width
    // from its grip toward the pommel, along the blade's line.
    gHeavy.AnchorValid = false;
    if (biggoron && gHeavy.Valid) {
        const float hilt[3] = {blade.Base[0] - blade.Tip[0], blade.Base[1] - blade.Tip[1], blade.Base[2] - blade.Tip[2]};
        const float length = std::sqrt(hilt[0] * hilt[0] + hilt[1] * hilt[1] + hilt[2] * hilt[2]);
        if (length > 1.0e-4F) {
            const float droop = -0.52F * gHeavy.Weight * 0.5F;
            const float pitch[4] = {std::sin(droop), 0.0F, 0.0F, std::cos(droop)};
            float turn[4], local[3], down[3];
            QuatMultiply(gHeavy.Orientation, pitch, turn);
            for (int axis = 0; axis < 3; ++axis) local[axis] = hilt[axis] / length * kSecondHandBelow;
            Fast::Vr::Rotate(turn, local, down);
            for (int axis = 0; axis < 3; ++axis) gHeavy.Anchor[axis] = gHeavy.Position[axis] + down[axis];
            // The Megaton Hammer: TRIAEVUM_VR_HAMMER_HAND_LEFT=<metres> moves the other hand that far to the player's
            // left (the head's left, level; to the right for a left-handed player, whose other hand is the right), for
            // tuning.
            if (gHeldAction == 7U) {
                static const float leftMetres = [] {
                    const char* value = std::getenv("TRIAEVUM_VR_HAMMER_HAND_LEFT");
                    return value != nullptr ? static_cast<float>(std::strtod(value, nullptr)) : 0.0F;   // Default 0: the mirrored placement in HandTarget needs no shift
                }();
                Fast::Vr::HeadState head;
                if (Fast::Vr::LatestHead(&head)) {
                    const float side[3] = {hand == Fast::Vr::kRightHand ? -leftMetres : leftMetres, 0.0F, 0.0F};
                    float across[3];
                    Fast::Vr::Rotate(head.Head.Orientation, side, across);
                    gHeavy.Anchor[0] += across[0], gHeavy.Anchor[2] += across[2];
                }
            }
            const float downLength = std::sqrt(down[0] * down[0] + down[1] * down[1] + down[2] * down[2]);
            if (downLength > 1.0e-6F)
                for (int axis = 0; axis < 3; ++axis) gHeavy.Axis[axis] = down[axis] / downLength;
            gHeavy.AnchorValid = true;
        }
    }
    c.State.WindowOpen = c.Window.Active(c.LastTime);
    c.State.SpinCharge = c.Spin.charge;
    // The charge as the game shows it (gSpinGlow): begun with the trigger held and a sword out. The VR charge (a third:
    // the first step; full: the second) is mapped to the game's amount (0.15 and 0.85 there).
    {
        const bool charging = c.Spin.held && gHeldAction >= 3U && gHeldAction <= 5U && !VrDoorBusy();
        if (charging && !gSpinGlow.Active) {
            gSpinGlow.Active = gSpinGlow.Spawn = true;
            gSpinGlow.Written = 0.0F;
            gSpinGlow.Sword = static_cast<int>(gHeldAction) - 2;
            Trace("TRIAEVUM_VR sword charge begun (sword %d): the game's charging glow asked for\n", gSpinGlow.Sword);
        } else if (!charging && gSpinGlow.Active) {
            gSpinGlow.Active = gSpinGlow.Spawn = false;
            Trace("TRIAEVUM_VR sword charge ended%s\n", "");
        }
    }
    {
        const float ours = c.Spin.charge;
        gSpinGlow.Charge = ours >= 0.99F ? 1.0F : ours >= 0.33F ? 0.16F + (ours - 0.33F) / 0.66F * 0.68F : ours / 0.33F * 0.15F;
    }
    // The charge felt as it grows
    {
        const int step = !c.Spin.held ? 0 : c.Spin.charge >= 0.99F ? 2 : c.Spin.charge >= 0.33F ? 1 : 0;
        // The charge is felt all the while it is held: a steady buzz in the sword hand that grows with the charge, each
        // game frame's lasting into the next, with a kick at each step.
        if (c.Spin.held) Fast::Vr::HapticPulse(hand, 0.06F + 0.24F * std::clamp(c.Spin.charge, 0.0F, 1.0F), 0.07F);
        if (step != c.ChargeFelt) Trace("TRIAEVUM_VR Charge Attack: tier %d\n", step);
        if (step > c.ChargeFelt) Fast::Vr::HapticPulse(hand, step == 2 ? 0.6F : 0.4F, 0.05F);
        c.ChargeFelt = step;
    }
    // Diagnostics: the sword's quad in the game's collision check (its AT list, play+0x5C78: a count, then the
    // colliders), once a swing.
    static const bool trace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
    static unsigned checked = 0U;
    static bool shieldChecked = false;
    if (!c.ShieldInHand) shieldChecked = false;
    if (trace && c.ShieldInHand && !shieldChecked) {
        // The shield's quad in the AC list (play+0x5C78 +0xCC count, +0xD0 colliders).
        uint32_t play = 0U, player = 0U, countWord = 0U;
        if (memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read32(play + 0x20ACU, &player) && player != 0U &&
            memory.Read32(play + 0x5C78U + 0xCCU, &countWord)) {
            const uint32_t count = std::min<uint32_t>(countWord & 0xFFFFU, 60U);
            for (uint32_t index = 0; index < count; ++index) {
                uint32_t collider = 0U;
                if (memory.Read32(play + 0x5C78U + 0xD0U + index * 4U, &collider) && collider == player + 0x1568U) {
                    shieldChecked = true;
                    std::fprintf(stderr, "TRIAEVUM_VR shield quad registered with the collision check (AC %u of %u)\n",
                                 index, count);
                    break;
                }
            }
        }
    }
    // The shield's collider while it is in the hand (its flags, bumper, two corners), now and then.
    static uint32_t shieldFrames = 0U, shieldLogged = 0U;
    if (trace && c.ShieldInHand && (shieldFrames++ % 20U) == 0U && shieldLogged < 40U) {
        uint32_t play = 0U, player = 0U, bumper = 0U;
        uint8_t at = 0U, ac = 0U, colType = 0U, shape = 0U, bumperFlags = 0U;
        float corner[2][3] = {}, feet[3] = {};
        if (memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read32(play + 0x20ACU, &player) && player != 0U) {
            const uint32_t quad = player + 0x1568U;
            (void)memory.Read8(quad + 0x10U, &at), (void)memory.Read8(quad + 0x11U, &ac);
            (void)memory.Read8(quad + 0x14U, &colType), (void)memory.Read8(quad + 0x15U, &shape);
            (void)memory.Read32(quad + 0x20U, &bumper), (void)memory.Read8(quad + 0x2EU, &bumperFlags);
            for (int which = 0; which < 2; ++which)
                for (int axis = 0; axis < 3; ++axis) {
                    uint32_t bits = 0U;
                    (void)memory.Read32(quad + 0x40U + static_cast<uint32_t>(which * 3 * 12 + axis * 4), &bits);
                    corner[which][axis] = std::bit_cast<float>(bits);
                }
            for (int axis = 0; axis < 3; ++axis) {
                uint32_t bits = 0U;
                (void)memory.Read32(player + 0x28U + static_cast<uint32_t>(axis) * 4U, &bits);
                feet[axis] = std::bit_cast<float>(bits);
            }
            ++shieldLogged;
            std::fprintf(stderr,
                         "TRIAEVUM_VR shield collider: at 0x%02X ac 0x%02X type %u shape %u bumper 0x%08X flags 0x%02X, "
                         "corners %.1f %.1f %.1f / %.1f %.1f %.1f, Link %.1f %.1f %.1f\n",
                         at, ac, colType, shape, bumper, bumperFlags, corner[0][0], corner[0][1], corner[0][2], corner[1][0],
                         corner[1][1], corner[1][2], feet[0], feet[1], feet[2]);
        }
    }
    if (trace && c.SwordForced && checked != c.State.Serial) {
        uint32_t play = 0U, player = 0U, countWord = 0U;
        if (memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read32(play + 0x20ACU, &player) && player != 0U &&
            memory.Read32(play + 0x5C78U, &countWord)) {
            const uint32_t count = std::min<uint32_t>(countWord & 0xFFFFU, 50U);
            for (uint32_t index = 0; index < count; ++index) {
                uint32_t collider = 0U;
                if (memory.Read32(play + 0x5C78U + 4U + index * 4U, &collider) && collider == player + 0x1368U) {
                    checked = c.State.Serial;
                    std::fprintf(stderr, "TRIAEVUM_VR sword quad registered with the collision check (%u of %u)\n",
                                 index, count);
                    break;
                }
            }
        }
    }
}

std::shared_ptr<const Fast::Vr::DrawnHandFrames> VrDrawnHandsNow() { return gHandFramePublished; }

} // namespace Oot3dA32Window
