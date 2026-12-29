#pragma once

// Combat and items in VR first person, following Majora's Mask VR (its gesture code is vendored in mmvr/). The sword is
// the dominant controller: a swing of its blade, measured in tracking space, opens a hit window, and the blade sweeps
// the game's colliders. The sword hand's trigger charges one strike and the off hand holds the shield. Gestures are
// measured from the controllers' samples (fast/vr/vr_head.h HandHistory) on the game thread once per host frame; the
// game acts on them at its own tick.

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "fast/vr/vr_head.h"
#include "oot3d_native_a32_window_shared.h"

namespace Oot3dNativeGame {
extern void (*gPatchNotifyObserver)(uint32_t pc, int outcome);
}

namespace Oot3dA32Window {

// The blade, in metres relative to the grip pose of the dominant controller (Majora's Mask VR's hand calibration and
// blade points): its base and tip in grip space (x right, y up, -z forward).
struct VrBladeGeometry {
    float Base[3] = {};
    float Tip[3] = {};
};
// The sword's blade for a blade length in the hand model's units (native units x 100).
VrBladeGeometry VrSwordBlade(float tipModelX);

// Once per host frame (game thread): feeds the dominant hand's new samples to the swing gate and
// the charge. Diagnostics: TRIAEVUM_VR_COMBAT_TRACE=1 logs swings and charges.
void UpdateVrCombat(oot3d::recomp::a32::MemoryBus &memory);

// The blade samples of the current swing window (world space, oldest first), for the colliders.
struct VrBladeSample {
    double Time = 0.0;
    float Base[3] = {};
    float Tip[3] = {};
    float Speed = 0.0F;   // the tip's speed, metres a second
    // The sword's two hit lines at that time, on the real blade, in world space:
    // [line][0 the hilt's end, 1 the tip's end, with its reach aid]
    float Hit[2][2][3] = {};
    bool HitValid = false;
    float TrackTip[3] = {};   // the tip in the room (tracking space, metres): its travel free of the body's own moves
};
struct VrSwingState {
    bool WindowOpen = false;     // a swing's hit window (Majora's Mask VR's 0.45 s)
    unsigned Serial = 0;         // swings so far
    float SpinCharge = 0.0F;     // the trigger's charge, 0..1
};
VrSwingState VrSwing();

// Late hands: the last game frames' records of first person's hands (fast/vr/vr_head.h DrawnHandFrames), published after
// Link's last bone is drawn (null while none has a hand placed). The capture of his model's draws carries them to the
// renderer (game thread), which picks the frame the draws were made in.
std::shared_ptr<const Fast::Vr::DrawnHandFrames> VrDrawnHandsNow();

// Link's post-limb draw (r0 play, r1 bone, r2 the bone's world matrix, r3 the player): first person puts his hands
// (bones 16 and 20) at the controllers, keeps only them visible, and opens his sword's colliders during a swing's
// window (the game builds them from the hand's matrix).
inline constexpr uint32_t kPlayerPostLimbDraw = 0x004C1C90U;
// Stalfos, immediately after Animation_PlayOnce for the two surviving hurt reactions.
inline constexpr uint32_t kStalfosHurt7 = 0x0012E580U, kStalfosHurt8 = 0x0012E6F0U;
// Link's arrows and seeds (EnArrow) fly along the bow, as in Majora's Mask VR: posed at their draw while held and at
// their shoot as they leave.
inline constexpr uint32_t kEnArrowDraw = 0x0020E09CU;
inline constexpr uint32_t kEnArrowShoot = 0x0010CDA8U;
// Actor_SetProjectileSpeed(actor, s0 speed): from EnArrow_Shoot (lr 0x0010CEBC arrows 150, 0x0010CE64 seeds 80), scaled
// by the physical draw's strength. EnBoom_Init (r0 the boomerang): its throw.
inline constexpr uint32_t kActorSetProjectileSpeed = 0x0036C648U;
inline constexpr uint32_t kEnBoomInit = 0x001ADA70U;
// EnBom_Update / EnBomChu_Update (r0 the actor): a bomb or a Bombchu let go by hand takes its throw.
inline constexpr uint32_t kEnBomUpdate = 0x001D530CU;
inline constexpr uint32_t kEnBomChuUpdate = 0x00247C40U;
// The update of each other thing Link lifts (r0 the actor; from their init records, the actor table 0x0050CD98 +0x18):
// one thrown or dropped by hand flies as a bomb does (a real fall, HandFlightStep).
inline constexpr uint32_t kEnBombfUpdate = 0x0014CAA8U;    // a bomb flower's bomb (0x004C)
inline constexpr uint32_t kEnIshiUpdate = 0x001F69ACU;     // a rock (0x014E)
inline constexpr uint32_t kObjTsuboUpdate = 0x002318F0U;   // a pot (0x0111)
inline constexpr uint32_t kObjKibakoUpdate = 0x002551ECU;  // a small crate (0x0110)
inline constexpr uint32_t kEnKusaUpdate = 0x001F75C4U;     // a bush (0x0125)
inline constexpr uint32_t kEnNiwUpdate = 0x001DB968U;      // a cucco (0x0019)
// Camera_CheckValidMode(camera, mode) tests the bit 1 << mode of the camera setting's modes (bits 30 and 31 are never
// set). The item aim's entry (0x00336398, return 0x003363F0) asks for the first-person mode 7, which is never given in
// VR first person; the game then readies the item as while Z-targeting, and Link keeps walking. Its native patch is not
// offered on every path.
inline constexpr uint32_t kCameraCheckValidMode = 0x00351878U;
inline constexpr uint32_t kItemAimCameraCheckReturn = 0x003363F0U;
// Called at that block and at Player_Update's entry (its hits of the last collision check).
void ApplyVrCombatHook(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);

// Majora's Mask VR keeps first person free to move with an item ready: the game's own first-person item aim (0x336398,
// which locks Link in place) is declined in first person, as when he is Z-targeting, so the bow, slingshot and hookshot
// are aimed from his normal stance. The VR native function patches (NativeA32Process::SetNativeFunctionCallback) are
// this one, the jump slash and the climb start below.
inline constexpr uint32_t kPlayerEnterItemAim = 0x00336398U;
// Player_CanDrawHookshotReticle(player, play): the game's hookshot reticle wants the Z-target or the first-person aim
// besides its ready state; in first person VR, ready is enough (as in Majora's Mask VR).
inline constexpr uint32_t kPlayerCanDrawHookshotReticle = 0x004C4D30U;
// Player_HasMirrorShieldSetToDraw(play) (the inventory's MirRay_IsActiveRoomMode): rightHandType 10 and the Mirror
// Shield, which lets the light beams (MirRay_Draw 0x1FE3DC) reflect off the shield's matrix (player+0x243C). In first
// person, as Majora's Mask VR's Mir_Ray3: only while the off hand's grip holds the Mirror Shield, from that hand.
inline constexpr uint32_t kPlayerMirrorShieldInHand = 0x00288394U;
inline constexpr uint32_t kPlayerShieldMatrix = 0x243CU;
// The jump attack's setup (OoT's func_8083BA90: r0 play, r1 player, r2 the attack, s0 speed, s1 its jump) from the
// Z-target A (return 0x0023C67C) and from mid-air B (0x004BBCFC). Majora's Mask VR has no jump attack in first person:
// Z + A forward is a plain jump (the game's own, func_80838940 0x0034B3DC: r0 player, r1 animation 149
// link_normal_jump, r2 play, r3 its voice, s0 the jump), and mid-air B does nothing.
// The game's climb start (TryStartClimb: r0 player, r1 play, r2 the wall's flags; 1 if it climbs), from walking into a
// ladder or vine (return 0x0015FDD8) and from catching one in the air (0x004BBF08): declined in first person with
// climbing by hand, as Majora's Mask VR's MMVR_DisableAutoClimb. A hand's grab starts it instead (ApplyVrClimbGrab).
inline constexpr uint32_t kPlayerTryStartClimb = 0x0035150CU;
// The grab that starts a climb by hand, as in Majora's Mask VR. The frame loop calls it between guest frames.
void ApplyVrClimbGrab(Oot3dNativeGame::NativeA32Process &process);
bool VrClimbPressA();   // Letting go with both hands lets go of the wall: the game's A for this frame.
inline constexpr uint32_t kPlayerSetupJumpSlash = 0x00330EFCU;
// Health_IsCritical (0x49F2AC), from the idle action's end of loop, whose fidget follows a critical health or every
// other loop (player+0x1748). In first person there is no fidget (it moves his head and hands): the answer is 0 and the
// loop count is kept at the plain loop. Answered where it returns (a block-entry hook at 0x4BA694: r0 the result, r4
// the player): a guest patch at a small leaf function is not offered at every call by the whole-program module, while
// the block after a call is notified each time. The guest patches kept (item aim, jump slash, climb start) change what
// happens, so they cannot be answered afterwards.
inline constexpr uint32_t kHealthIsCritical = 0x0049F2ACU;
inline constexpr uint32_t kIdleCriticalReturn = 0x004BA694U;
// The game's other yes/no tests answered the same way where they return: Player_MirrorShieldInHand from MirRay_Draw (r7
// the play state) and Player_CanDrawHookshotReticle from the post-limb draw (r4 the player, the play state at sp+0x8C).
inline constexpr uint32_t kMirrorShieldTestReturn = 0x001FE438U;
// Link's stick-to-speed step (0x2BBBCC) where it is about to read his speed's cap (player+0x226C; r5 the player): the
// child's Hylian Shield up halves it there (oot3d_vr_combat.cpp, BigShieldWalkCap).
inline constexpr uint32_t kWalkSpeedCapRead = 0x002BBCD0U;
// Where that step returns (Player_GetMovementSpeedAndYaw at 0x36B418, and an action of his at 0x4BEFBC; r4 the
// player): the cap put back.
inline constexpr uint32_t kWalkSpeedStepReturn = 0x0036B418U;
inline constexpr uint32_t kWalkSpeedStepReturnB = 0x004BEFBCU;
// Where A's roll on the move is chosen: the returns of its Z-target test (0x349574; r0 its answer, r4 the player) in
// Link's A handler (0x1866B8) and in his moving action's own A test (from 0x2B8788). With the child's Hylian Shield up
// the answer is "targeting": no roll (oot3d_vr_combat.cpp).
inline constexpr uint32_t kRollChoiceReturn = 0x001866C8U;
inline constexpr uint32_t kRollChoiceReturnB = 0x002B878CU;
// BossTw_Update (0x1EF880): the block that calls the sister's (Koume's, Kotake's, Twinrova's) action function and the
// block it returns to. Their beams and blasts test Link's guard (stateFlags1 0x400000, the Mirror Shield in his right
// hand, his facing): around the call, the shield raised by hand is that guard, so the Mirror Shield absorbs and
// reflects as in the original game.
inline constexpr uint32_t kTwinrovaActionCall = 0x001EFA6CU;
inline constexpr uint32_t kTwinrovaActionReturn = 0x001EFA7CU;
// Diagnostics (TRIAEVUM_VR_TW_TRACE=1): the sisters' beam code's choice (0x1460D4: the u16 at r6+0xD0, non-zero -> the
// reflection that follows the shield's matrix, 0x1461C0).
inline constexpr uint32_t kTwinrovaBeamChoice = 0x001460D4U;
// The sisters' beam reflection check (FUN_003d374c, the original's BossTw_CheckBeamReflection): beam active (0x3D3DE8),
// Link's guard (0x3D3DFC), facing within 45 degrees (0x3D3E20), the beam near Link (0x3D3F64), then the Mirror Shield's
// test (FUN_00351388): reflected (0x3D3F78) or blocked (0x3D3FA0).
inline constexpr uint32_t kTwBeamActive = 0x003D3DE8U, kTwBeamGuard = 0x003D3DFCU, kTwBeamFacing = 0x003D3E20U,
                          kTwBeamNear = 0x003D3F64U, kTwBeamReflected = 0x003D3F78U, kTwBeamBlocked = 0x003D3FA0U,
                          kTwBeamCharge = 0x003D3D14U, kTwBeamTimer = 0x003D3DDCU,   // kTwBeamCharge: the charge timer in r0. kTwBeamTimer: the shot timer, sister+0x1D0.
                          kTwBeamLocal = 0x003D3EE4U,   // The near test: the point in the beam's frame at sp+0x4C, sp+0x58 the point less the beam's origin.
                          // The reflection is kept while the shield button (R, input bit 0x100 at [r4]) is held: read
                          // at kTwReflectButton, the next block is kTwReflectButtonAfter; otherwise it is reset.
                          kTwReflectButton = 0x003D3D38U, kTwReflectButtonAfter = 0x003D3D44U;
// Gohma waiting on the ceiling for Link to look up at her (BossGoma_Encounter's state 3, the block at 0x19D770, r4
// Gohma): the game counts the frames her projectedPos (+0xEC/+0xF0/+0xF4, from the game camera's view-projection) lies
// within |x| < 300, |y| < 350, 0 < z < 800, and starts the fight after 24 of them. In VR the game camera stays level on
// the body's heading, so that test would never pass: there her projectedPos is the headset's.
inline constexpr uint32_t kGohmaLookTest = 0x0019D770U;
// Door_Shutter's draw (0x27E0AC) skips the whole door when it lies more than 90 degrees of yaw off the game camera's
// look (DoorShutter_ShouldDraw) unless Player_InCsMode (0x36A7A0) says a cutscene is on. In VR the game camera follows
// the body, not the head, so a door the head turns to would vanish and the empty room beyond would show black. At the
// call's return (r0 its answer) first person answers yes: the door is always drawn.
inline constexpr uint32_t kShutterDrawCsReturn = 0x0027E0ECU;
// Player_UpdateCommon, back from Link's action function (r4 the player, r10 play): what the sword's charge writes
// on him each update. The game clears the "charging" bit at the update's start (0x252AF8).
inline constexpr uint32_t kPlayerActionReturn = 0x00252DACU;
// Ganondorf's floor (BgGanonOtyuka_Draw 0x2AB37C: one tile draws every tile of id 0x0106 in the prop list; the room's
// own floor is only the middle 2 x 2 and the four corners). A tile's top is drawn only while its projectedPos.z
// (actor+0xF4, its depth in the game's view) is above s18 (-30; -2000 once Ganondorf's +0xAC4 is set): the block at
// 0x2AB42C (r4 the tile), the loop going on at 0x2AB5F0. Its sides by a broken tile (the second pass, [tile+0x1C3]
// which, shown while [tile+0x1C6]) are tested the same way: the block at 0x2AB62C (r6 the tile), going on at 0x2AB888.
// In VR the eyes see round that view, so first person puts a passing depth in the tile (in memory) for its test and
// restores the tile's own depth afterwards. Every tile top then reaches the renderer each frame.
inline constexpr uint32_t kGanonTileDepthTest = 0x002AB42CU, kGanonTileNext = 0x002AB5F0U;
// The block a tile that passed goes on to, its top drawn, and in the second pass the block that draws a side: counted
// by TRIAEVUM_VR_ROOM_TRACE.
inline constexpr uint32_t kGanonTilePassed = 0x002AB43CU, kGanonTileSidePassed = 0x002AB6B4U;
inline constexpr uint32_t kGanonTileSideDepthTest = 0x002AB62CU, kGanonTileSideNext = 0x002AB888U;
// The game's held-item-in-use test (Player_ItemIsInUse for B, Y, X, I and II, in 0x34CC78): each enabled button's item
// action in r1 against the one held in r0. When none is the same, the item is put away (Player_UseItem with none,
// 0x34D104). The bow or slingshot taken from over the shoulder is on no button: it is matched there
// (ApplyVrCombatHook).
inline constexpr uint32_t kItemInUseB = 0x0034CFE8U, kItemInUseY = 0x0034D01CU, kItemInUseX = 0x0034D050U,
                          kItemInUseI = 0x0034D0C8U, kItemInUseII = 0x0034D0FCU;
inline constexpr uint32_t kTwinrovaBeamReflect = 0x001461C0U;
// Play_Update's collision checks (0x2E2E60): the block before CollisionCheck_AT (0x460548; r5 the play state), after
// Room_ProcessRoomRequest returns, and the block after it. Majora's Mask VR queues the shield in the hand there
// (MMVR_FilterAttackCollisions), just before the attacks are tested; then come OC, Damage and ClearContext (0x2D8408),
// then the actors update.
inline constexpr uint32_t kAttackCheckCall = 0x002E4008U;
inline constexpr uint32_t kAttackCheckReturn = 0x002E401CU;
// First confirmed AT/AC contact and the resolved damage before it is added to the actor.
inline constexpr uint32_t kSwordContactConfirmed = 0x003191A4U;
inline constexpr uint32_t kSwordDamageResolved = 0x0031AFFCU;
// Diagnostic probes (TRIAEVUM_VR_SWORD_HOOK_PROBE=1 only; nothing is built on them): CollisionCheck_AT's per-attack
// block (0x460588, r7 the attack's slot) and the entries of its four pair tests for an attacking quad (table 0x51B0B4,
// row 3: r2 the attack's shape, r3 the target's). They report whether block hooks fire there.
inline constexpr uint32_t kSwordProbeAttackLoop = 0x00460588U;
inline constexpr uint32_t kSwordProbeQuadVsSpheres = 0x003A4960U, kSwordProbeQuadVsCylinder = 0x0039F694U,
                          kSwordProbeQuadVsTris = 0x0039FB30U, kSwordProbeQuadVsQuad = 0x0039F910U;
inline constexpr uint32_t kReticleTestReturn = 0x004C25D0U;
// Actor_Draw(play, actor) from Actor_DrawAll (0x461BB4): what Link carries (the game holds it over his head) is drawn
// in the hand holding it instead (ApplyVrCombatHook), as Majora's Mask VR's carry.
inline constexpr uint32_t kActorDraw = 0x002D5F68U;
inline constexpr uint32_t kPlayerSetupJump = 0x0034B3DCU;
// The blade is blocked (set between frames by oot3d_vr_camera.cpp, as in Majora's Mask VR) by a wall between the head
// and the blade's base, or by the base being further than 1.1 m from the head: no swing.
void VrSetSwordBlocked(bool walled, bool outOfReach);
// The blade (base to tip, the controller's) against the level's collision, this frame's one line test (between frames,
// oot3d_vr_camera.cpp): whether it is in a wall, floor or ceiling now, and the surface it met last - a point on it, its
// facing, and what it is made of by the game's own sword rule (the surface's sound kind: 10 wood, 11 soft, anything
// else hard; -1 a surface the game's sword makes no clink on). A swing that meets one ends there with the game's own
// clink and sparks for that material and a rebound by the blow's strength and angle.
struct VrSwordWall {
    bool In = false;       // the blade is in it now
    bool Known = false;    // Point and Normal hold a surface (kept while an end of the blade is behind its face)
    float Point[3] = {};
    float Normal[3] = {};
    int Material = 0;
};
void VrSetSwordWall(const VrSwordWall& wall);
// At start-up: the shapes of the shields in the hand - their outlines and curved fronts, for the sword laid on them -
// worked out from Link's own models in the player's RomFS image (path, offset and size as for DetectGameLanguages).
void BuildVrShieldShapes(const std::filesystem::path& romfs, uint64_t offset, uint64_t size);
// At start-up: where each sword's blade leaves its guard and its tip (Link's own models, as above): only the blade hits.
void BuildVrSwordBlades(const std::filesystem::path& romfs, uint64_t offset, uint64_t size);
// The drawn sword's place this frame (the physical sword). wallHit tests a blade (base, tip; world) against the walls;
// `wall` is the surface for the pivot (a blade turned into it is turned back about the grip onto its face).
void VrSolveSword(const std::function<bool(const float*, const float*)>& wallHit, const VrSwordWall& wall);
// The game's own effect for a blow struck on something hard, asked for between frames. The frame loop allows one game
// call a frame. `Call`: 1 the hard wall-hit sound on Link (Actor_PlaySfx 0x36F59C, 0x0100010C), 2 the soft one
// (0x0100010D), 3 the sparks of a hard wall (0x3661A8: play, point, 8), 4 those of a soft one (0x34E568), 5 a wooden
// surface's chips and knock in one (0x323D90: play, point, Link's place, 2), 6 a metal shield's sparks and ring in one
// (0x314C28: play, point, 8) - as the game's own sword-against-scenery code (0x2B9C64) makes them.
struct VrSwordClink {
    int Call = 0;
    float Point[3] = {};
};
bool VrTakeSwordClink(VrSwordClink* clink);
std::vector<uint32_t> VrGuestPatchPcs();
// Audits of the guest patches (TRIAEVUM_VR_PATCH_AUDIT): block hooks at their call sites' returns.
std::vector<uint32_t> VrPatchAuditHooks();
bool NoteVrPatchAuditReturn(uint32_t pc);   // True for an audited call site.
bool ExecuteVrGuestPatch(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory,
                         oot3d::recomp::a32::ExecutionResult *result, void *user);

// First person's B, as in Majora's Mask VR: draws or stows the sword, or puts away what is in hand, with no attack (the
// sword is swung by hand). The input asks; the frame loop calls the game's Player_UseItem (0x34D688: play, player,
// item) between guest frames.
void VrRequestSwordToggle();
// Something is in Link's hand (the sword or an item), as of the game thread's latest frame.
bool VrHandOccupied();
bool VrSwordInHand();
// Link is on horseback (stateFlags1 0x800000): the game allows only the bow there.
bool VrRiding();
// The sword's charge has begun: the game's magic spin (EnMThunder) is to be spawned in its
// charging state, once (`sword` 1 Master, 2 Kokiri, 3 Giant's/Biggoron), for its glow, sparkles and hum as the charge
// grows.
bool VrTakeSpinCharge(int* sword);
// The game holds Link (a door being opened, a chest, a cutscene: stateFlags1 0x20000000): no item or weapon use.
bool VrDoorBusy();
// Princess Ruto in Link's arms (the game's carry of actor 0x00A1), as of the game thread's latest frame.
bool VrRutoCarried();
bool VrHammerInHand();   // The Megaton Hammer in Link's hand
// A door in front of Link that A would open (his door type, player +0x12A4, not 0): the game's A opens it even while
// he carries Ruto, and she goes through with him.
bool VrDoorInFront();
// Link talks or the game holds him (stateFlags1 0x40 or 0x20000000): a text box there takes the stick as it is (its
// choices). Without either, a message on screen (Navi's, a token's) leaves him free to walk.
bool VrLinkInTalk();
// A child holds the Hylian Shield in his hand. It is too big for him: no sword with it.
bool VrBigShieldUp();
// The spell (its item: 0x05 Din's Fire, 0x0D Farore's Wind, 0x13 Nayru's Love) that the trigger would cast now, for its
// crystal in the hand (oot3d_vr_item_get.h); 0xFF: none chosen, or not to be used where he is or in what he does.
uint8_t VrSpellInHand();
// The item wheel waits while Link carries something, climbs by hand, or the dominant hand's grip is the shoulder
// holster's (Majora's Mask VR's holsterGripClaimed).
bool VrWheelBlockedByPlayer();
// Majora's Mask VR's empty hands (the wheel let go away from its slots, or another item chosen): what is in hand is put
// away by the game's Player_UseItem with no item, between guest frames.
void VrRequestEmptyHands();
bool VrTakeEmptyHands();
// Majora's Mask VR's physical bow, for the bow and the slingshot in hand from the wheel: whether it owns its slot's
// button, and the slot and whether it is held this frame (a tap takes it out; held while the string is drawn, let go to
// shoot). VrBowStow: B puts it away.
bool VrBowButton(int *slot, bool *hold);
bool VrBowInHand();           // The bow or the slingshot is out and held by hand.
bool VrBowDrawing();          // Its string is being drawn: the dominant trigger held at it.
// The arrow types Link owns, beside the hand that holds the bow: from a press of the dominant grip with the string drawn
// (the arrows' change) and for a moment after it, never otherwise. Tells the headset where too (Fast::Vr::SetArrowPicker).
struct VrArrowPickerState {
    std::array<uint8_t, 4> Items{};   // their inventory items: 0x03 the bow for plain arrows, 0x04 fire, 0x0C ice, 0x12 light
    std::array<bool, 4> Short{};      // without the magic for one
    int Count = 0, Selected = 0;
    bool RightHand = false;           // the bow is in the right hand
    float Progress = 0.0F;            // growing out or shrinking back as a wheel does, 1 at full size
};
std::optional<VrArrowPickerState> VrArrowPicker();   // once a host frame, after the wheels
bool VrLinkChild();           // Link is a child: no boots to change.
bool VrOffHandAtShoulder();   // The bow hand is over its own shoulder: its trigger takes the bow out or puts it away.
bool VrBowWantsZ();   // Always false: the draw needs no Z.
// The bow's arrow, as Majora's Mask VR's (no native aim: Link walks while drawing): put on the string at the grab (the
// game's nock checks: ammo, magic, then EnArrow spawned as Link's child), shot by the game's own release (0x336288: the
// ammo, the shot) as the string lets go, or taken off. The frame loop calls it between guest frames.
void ApplyVrBowArrow(Oot3dNativeGame::NativeA32Process &process);
// The aim marker (Fast::Vr::SetAimMarker): where the bow, the slingshot or the hookshot in hand would hit, from the
// game's own line test along the aiming hand, between frames.
void ApplyVrAimMarker(Oot3dNativeGame::NativeA32Process &process);
// Bombs, Deku Nuts and Bombchus thrown by hand (Settings::HandThrow): whether their slot's button is taken over, the
// slot and whether it is pressed (a tap takes a bomb or a Bombchu out; a Deku Nut is thrown by its button as the
// trigger lets go).
bool VrThrowButton(int *slot, bool *hold);
// The wheel slot whose item the dominant trigger uses: a bowling round's own, else the wheel's choice; -1: none.
int VrUsedSlot();
// What a hand lets go of, at once (as in Majora's Mask VR: no throw or put-down animation of Link's between the hand
// and the thing leaving it): a bomb or a lifted thing is released by the game's own release with the hand's throw, a
// Bombchu is put down, the boomerang is spawned from the hand. The frame loop calls it between guest frames.
void ApplyVrThrow(Oot3dNativeGame::NativeA32Process &process);

// Lifting by hand (Majora's Mask VR's carry, through the game's own lift): A for this frame (the lift, then the throw).
bool VrCarryPressA();
// A hand is at something the trigger would lift or grab (a thing to lift within its reach, the game offering a lift or
// a grab, a block's face touched, or held now): the boots gesture (both hands at the feet) leaves the triggers alone.
bool VrGrabNear();

// Game thread, after UpdateVrCombat. World-space contact and outward unit normal, before depth bias.
bool VrGrabCue(float position[3], float normal[3], bool& lift);
// Climbing by hand: the Circle Pad for this frame (-1..1) while a hand grabs on a ladder, a vine or a ledge (the game's
// own climb, driven by the pulls).
bool VrClimbStick(float *x, float *y);
// Diving where the head looks: A for this frame (swimming, looking steeply down, pushing forward).
bool VrDivePressA();
// An empty bottle in hand: a swing catches (its button, Link turned to the hand).
bool VrBottleButton(int *slot, bool *hold);
// The dominant hand is reaching over the shoulder (its trigger draws or stows the sword).
bool VrHandAtShoulder();
// The sword's blade in the world (base, tip) while it is out in first person (its wall touch).
bool VrSwordBladeWorld(float base[3], float tip[3]);
// The Megaton Hammer's ground shake. The game's comes only from its own attack actions (0x4C2C9C's swing at frame 7
// with the floor within 40 units, and its weapon-against-scenery line 0x2B9C64, called from 0x4C1098, 0x4C2C9C and
// 0x4C8138), which first person never enters. A blow coming down in its window (VrHammerBlowFalling: its handle and
// head in the world, once a blow) is struck at a floor between frames (UpdateVrViewBounds) the game's way, followed by
// VrHammerStruck.
bool VrHammerBlowFalling(float base[3], float tip[3]);
void VrHammerStruck();
// A Bombchu in hand is put down by hand: whether one is held (by hand), and where it can be put (the floor just below
// the dominant hand, where Link can reach it), found between frames.
bool VrBombchuInHand();
void VrSetBombchuPlace(bool valid, const float point[3]);
void VrBowStow();
bool VrRemoveArrowBeforeStow();   // True when the stow must wait one frame for Actor_Kill.
// The bow, the slingshot and the hookshots are readied as while Z-targeting (the game keeps an arrow or the hook ready
// only then, and Link walks): whether a wheel slot holds one of them; whether Link is Z-targeting (the game's
// stateFlags1 0x10 | 0x40030000); and L for this frame to have the game target while `wanted` (held in the Hold option,
// a press on and off in the Switch option).
bool VrAimItemSlot(int slot);
bool VrTargeting();
// The game holds a Z-target: an actor locked onto (not the targetless Z, held with nothing to lock onto).
bool VrTargetLocked();
// The game's fairy hovers over an actor a Z press would lock, and nothing is locked yet.
bool VrTargetAvailable();
// Lets go of the game's lock (its own release: the actor it holds, its Switch hold) on the game's next frame.
void VrReleaseTarget();
bool VrZOptionHold();   // The save's Z-Targeting option is Hold.
// The item button for the dominant trigger and the item on a slot: the trigger as it is, except for the hookshots and
// the boomerang, whose button the game readies them with (Link standing). That button is held only a moment, until the
// item is readied, then let go, so Link walks while the trigger is held. A hookshot fires on the press, the boomerang
// is thrown as the trigger lets go; either is taken out first if need be (takeOut: this press is that, with no Z, so
// the game readies nothing). walking: the stick is pushed (a boomerang pressed standing still keeps the game's own aim,
// as Link stands anyway). gripSqueezed: the same hand's grip is squeezed (the item wheel's): a hookshot's press not yet
// fired is dropped.
bool VrItemTrigger(int slot, bool trigger, bool walking, bool *takeOut, bool gripSqueezed);
// A hookshot is being fired (VrItemTrigger): the game fires only with Link standing still, so the stick is let go of
// for that moment (a fraction of a second), and Link then walks on.
bool VrItemHoldsStill();
bool VrZPress(bool wanted, bool itemWanted);   // wanted: the bow's draw. itemWanted: an item's trigger.
bool VrZOurs();   // VrZPress turned the game's Z on and has not turned it off yet.
bool VrTakeSwordToggle();
// Masks are worn and taken off on the gear wheel alone, and the item wheel never holds one. Whether the
// button which the trigger presses has a mask all the same, so that it is not pressed; and an item to take out by the game's own use of it (the frame loop calls Player_UseItem
// with it between guest frames).
bool VrMaskSelected();
bool VrTakeUseItem(uint8_t *item);
inline constexpr uint32_t kPlayerUseItem = 0x0034D688U;
// The dominant hand's trigger belongs to the sword (its spin charge) or the bow's string, not to
// the item button.
bool VrCombatClaimsTrigger();

} // namespace Oot3dA32Window
