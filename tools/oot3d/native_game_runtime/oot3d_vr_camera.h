#pragma once

// VR mode, OoT3D side (runtime/three_ds_recomp/include/fast/vr/vr_head.h): the game's camera
// follows the headset and its perspective frustum takes the headset's field of view.
//
// The head enters at the main camera's view submission. Camera_Update (EUR 0x002D84C4) ends by
// handing its eye, at and up vectors to RendererViewState_SetBasisAndDirty (0x002D77DC, from
// 0x002D92C0: r0 = PlayState view at +0x188, r1 eye, r2 at, r3 up, all on Camera_Update's
// stack), which copies them to view +0x30/+0x3C/+0x48 and marks the view dirty. At that block's
// entry the vectors are replaced by head-turned copies written below the guest stack pointer
// (the callee pushes 12 bytes), so only the drawn view changes: the camera's own eye and at, the
// player's input direction and collision keep the game's values, while culling, billboards and
// every draw follow the head.
//
// The frustum enters at Mtx4x4_BuildFrustum (0x002FDE9C, s0..s5 = left, right, bottom, top,
// near, far), where the widescreen policy already widens it.

#include <cstdint>
#include <string>

#include "oot3d_native_a32_window_shared.h"

namespace Oot3dA32Window {

// Obj_Syokudai_Update in the EUR game. The texture counter advances once per
// actor update, including while the torch is dark, independent of XR refresh.
inline constexpr uint32_t kVrTimedTorchUpdate = 0x002868D4U;
inline constexpr uint32_t kVrMorphaCoreUpdate = 0x001358D0U;
// EUR play constructor, before the room setup and the opening fade are selected.
inline constexpr uint32_t kVrPlayInitialize = 0x00435314U;
constexpr bool VrHoldTorchTick(uint16_t params, uint16_t remaining, uint8_t phase) {
    const unsigned full = 150U + 75U * ((params >> 6U) & 15U);
    return (phase & 1U) && remaining > 30U && remaining < full;
}

inline constexpr uint32_t kRendererViewStateSetBasis = 0x002D77DCU;
inline constexpr uint32_t kCameraUpdateViewSubmitReturn = 0x002D92C4U;

// The block entries VR adds to the block-entry hooks (empty when VR is off).
std::vector<uint32_t> VrBlockEntryHooks();
// Nayru's Love's diamond running out: the game's strobe (its alpha, Magic_Dark +0x1A6, between full and half every
// 20 Hz frame, then every frame in its last second) made a slow, smooth pulse. At 0x26F6DC in the diamond's update
// (0x26F3C8), where every branch of the alpha has stored it: r4 the actor, r5 the save's Nayru's Love timer.
inline constexpr uint32_t kNayrusLoveAlphaSet = 0x0026F6DCU;
void ApplyVrNayrusLovePulse(oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);

// At the view submission's entry: turns the submitted view by the head.
void ApplyVrViewSubmission(uint32_t pc, oot3d::recomp::a32::GuestState &state,
                           oot3d::recomp::a32::MemoryBus &memory);
// The views' billboard matrices turned with the head (sprites face your view): as the sun and moon
// are drawn (0x4594E0) and as the actors are (Actor_Draw)
void ApplyVrBillboards(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);
// The game's upright sprites (torch and lamp flames, the Bubbles' fire, blue fire, the drawbridge's torches,
// ...) turned to your eyes: their draws turn them about the vertical by the game camera's heading
// (Camera_GetCamDirYaw 0x36E70C), the game's own camera behind Link - at each call's return the heading
// becomes the one from your eyes to the actor (oot3d_vr_camera.cpp kCamYawSprites)
std::vector<uint32_t> VrCamYawSpriteHooks();
bool IsVrCamYawSprite(uint32_t pc);
void ApplyVrCamYawSprite(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);
// Lightning bolts (0x45FEB0) face the eyes, upright, instead of taking the head's axes from the view's
// billboard: around each bolt's model draw the billboard is replaced and then put back
// (oot3d_vr_camera.cpp kLightningBoltDraw; TRIAEVUM_VR_BOLTS_FACE=0 the game's own)
inline constexpr uint32_t kGanonTrailSegment = 0x00170104U;
void ApplyVrGanonTrail(oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);

inline constexpr uint32_t kGanonGlowPoint = 0x00193B0CU;
void ApplyVrGanonGlow(oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);

std::vector<uint32_t> VrLightningBoltHooks();
bool IsVrLightningBoltHook(uint32_t pc);
void ApplyVrLightningBolt(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);
// Tests (each host frame, game thread): TRIAEVUM_VR_TEST_BOLTS=<seconds> starts the idle lightning bolts that often
void VrTestBolts(oot3d::recomp::a32::MemoryBus &memory);
// The game's own view tests by where the head looks. Each frame Play_Draw multiplies the view's projection and
// look-at into the PlayState's view-projection (+0x5BB4, 4x4 row-major; the multiply 0x2D9688 returns to
// 0x2E26E4 with r4 the PlayState and r8 the matrix). The title projects every actor with it as they are drawn
// (Actor_DrawAll: actor+0xEC and its culling - which is also what lets an actor without the always-update flag
// run next frame), tests what is on screen (Z-targeting's and Navi's candidates), places sounds and decides the
// spawn zones of grass and trees. In VR the game's camera keeps Link's heading, so all of that would go by his
// body, not the head: at that return the matrix is turned about the eye to the head's gaze.
inline constexpr uint32_t kPlayViewProjectionReady = 0x002E26E4U;
void ApplyVrGazeView(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);
// The last frame's view-projection was the head's (so the head looks straight ahead in its view space)
bool VrGazeViewApplied();
// A played song's vortex (the cone about the view of Zelda's Lullaby, the Song of Time, Epona's,
// Saria's and the Scarecrow's songs - Oceff_Wipe, Wipe2, Wipe3, Wipe4; not the Sun's Song's light nor
// the Song of Storms' cloud): made for the game's narrow view, it is widened to fill the headset's.
// At each one's draw the finished matrix - at the view's eye, the view's turn, a tenth the model's
// size - is on the stack (sp + 0x10 for the first, + 0x14 for the others) at the block before its
// call to 0x3721E0, which hands it to the model: its two columns across the view are made 1.5 times
// as long (TRIAEVUM_VR_VORTEX_SCALE), the one along it left alone.
inline constexpr uint32_t kOceffWipeSetMatrix = 0x00256038U, kOceffWipe2SetMatrix = 0x00271390U,
                          kOceffWipe3SetMatrix = 0x002716FCU, kOceffWipe4SetMatrix = 0x00271ADCU;
void ApplyVrSongVortex(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);

// First person (fast/vr/vr_head.h ViewMode::FirstPerson): the left stick's direction as the game
// should see it, so that pushing forward walks where the head looks (the game moves relative to
// its own camera, which first person no longer shows): stick' = (m0 x + m1 y, m2 x + m3 y).
// False when first person is not active.
bool VrFirstPersonStick(float matrix[4]);
// Cutscenes from the game's camera (Settings::FirstPersonCutscenes): a cutscene in play is being
// watched from the game's cutscene camera (first person is off meanwhile: Link drawn, no VR hands)
bool VrCutsceneCamera();
void ApplyVrGreatFairyHead(uint32_t actor, uint32_t matrix, oot3d::recomp::a32::MemoryBus &memory);
// A scripted sequence, including the switch between POVs. Ordinary title cards never lock input.
bool VrStoryCutscene();
inline constexpr uint32_t kSageMedallionMatrixReady = 0x00372160U;
void ApplyVrSageMedallion(uint32_t actor, oot3d::recomp::a32::MemoryBus &memory);
// First person: turns the body (and so the view) by this many radians, positive to the left (as you
// see it: in Master Quest's mirrored world, the game's opposite turn).
void AddVrBodyTurn(float radians);
// Master Quest: the game mirrors its view of the world (SaveContext +0x0E), and VR mirrors the room
// into it (tracking-space points and directions, the head's frame, turns, the stick) so that the
// game's mirror shows them as they are.
bool VrWorldMirrored();
// The view the game's camera last submitted, as drawn (eye, look-at point and up, world units)
bool VrSubmittedView(float eye[3], float at[3], float up[3]);
// vr.cfg day_speed (each host frame, game thread): the game's own steps of its clock scaled
void UpdateVrDaySpeed(oot3d::recomp::a32::MemoryBus &memory);
// vr.cfg king_zora_speed (each host frame, game thread): his way aside and its animation scaled
void UpdateVrKingZora(oot3d::recomp::a32::MemoryBus &memory);
// Lake Hylia's arrow sign (each host frame, game thread): its post set down on the grass
void PlantVrLakeSign(oot3d::recomp::a32::MemoryBus &memory);
// The play scene's number (the play state's +0x104), -1 outside a play scene
int VrCurrentScene(oot3d::recomp::a32::MemoryBus &memory);
bool VrModelFactoryBusy(oot3d::recomp::a32::MemoryBus &memory);
// The game's graphics heap (nngxInitialize's allocator 0x2A8BDC, its FCRAM part: the expanded heap at
// 0x5B4F64, 19 MB): every GL buffer, texture and command list of the game's is taken from it, and the
// game does not survive it running out (a new arrow's buffer refused, the game's
// VertexBuffer_UploadData then reads through the empty pointer - pc 0x2C156C)
struct VrGraphicsHeap {
    uint32_t FreeBytes = 0U, Largest = 0U, FreeBlocks = 0U, Live = 0U, Total = 0U;
};
bool ReadVrGraphicsHeap(oot3d::recomp::a32::MemoryBus &memory, VrGraphicsHeap *out);
// Each host frame (game thread): a line for the log every 10 s while it changes, and at once when its
// largest free block falls under 1 MB (what was loaded then: the scene and its rooms)
void TraceVrGraphicsHeap(oot3d::recomp::a32::MemoryBus &memory);
// That heap made bigger as the game starts (every mode, not only VR): its device memory and the heap both
// grown by GraphicsHeapExtraBytes (16 MB: 35 MB, not the game's 19; TRIAEVUM_GL_HEAP_EXTRA_MB=<0..32>,
// 0 the game's own sizes). The host's commit limit is raised by the same (window setup).
uint32_t GraphicsHeapExtraBytes();
std::vector<uint32_t> GraphicsHeapHooks();
bool IsGraphicsHeapHook(uint32_t pc);
void ApplyGraphicsHeapSize(uint32_t pc, oot3d::recomp::a32::GuestState &state);
// The far plane for the game's scene projection: in first person in the town (the Market Entrance,
// back alley, Market and the Temple of Time's front, scenes 27..37) at least 8000 units - the 3DS's
// fixed cameras never look far, and the town's walls and its joined areas lie past its own far
// plane (the Temple precinct's walls are 2300 away). TRIAEVUM_VR_TOWN_FAR=<units> (0: off).
float VrTownFarPlane(oot3d::recomp::a32::MemoryBus &memory, float gameFar);

// VR's cinema (fast/vr/vr_head.h SetCinema), once per host frame before its presentation is laid
// out: the boot screens, the file select, the title's demo and cutscenes are shown flat on the
// cinema screen with the game's own camera, as Majora's Mask VR's theatre does. Talking, chests
// and doors (the player's own cutscene modes) stay in the headset. Returns this frame's state.
bool UpdateVrCinema(oot3d::recomp::a32::MemoryBus &memory);
// Its smooth transitions (Fast::Vr::SmoothTransitions): play ending (the save's game mode left 0 while the play state
// still runs) kept first person to its end; the curtain closed at the hard switches and opened once the next picture is
// up. HoldVrCurtain: the window host keeps it closed meanwhile (its own fade before a quit). VrPlayEndFade: the fade to
// black when play ends to the title, seconds. VrDumpEvent: tests' dumps from an event (TRIAEVUM_VR_DUMP_EVENT)
void HoldVrCurtain(bool hold);
bool VrLeavingPlay();
float VrPlayEndFade();
void VrDumpEvent(const char *name);
// First person's view kept out of walls and water, once a game frame between its runs (game
// thread): the game's own line test from Link's eyes to where the head puts the view stops it a
// little short of a wall (Majora's Mask VR moves Link instead: the eyes stay in his body), and
// his eyes themselves out of the ground (underwater his head dips below his body's collision).
void UpdateVrViewBounds(Oot3dNativeGame::NativeA32Process &process);
// Game thread: request sight of a touched pickup. UpdateVrViewBounds tests it between frames.
bool VrPickupPathClear(oot3d::recomp::a32::MemoryBus &memory, uint32_t play, uint32_t actor, const float centre[3]);
// Room-scale (vr.cfg room_scale): the head's steps in the room walk Link, through the collision,
// once per game frame between its frames (`allowed`: no menu holds the game)
void UpdateVrRoomScale(Oot3dNativeGame::NativeA32Process &process, bool allowed);
// Link's steps under room-scale, at his draw once a game frame (game thread): each leg's offset (world,
// game units) from where his standing pose puts its boot - a planted boot stays where it stood while
// room-scale moves him, then steps ahead of him, one at a time (else he slides).
// `settle`: the game moves him itself (the stick's walk, a jump, a climb ...): back to its own pose.
// false: no offsets (all zero).
bool VrRoomStepOffsets(bool settle, float out[2][3]);
// Tests: TRIAEVUM_VR_TEST_WARP="<entrance hex>:<adult|child>:<seconds>" (oot3d_vr_camera.cpp)
void VrTestWarp(Oot3dNativeGame::NativeA32Process &process);
void VrTestItems(Oot3dNativeGame::NativeA32Process &process);   // Tests: TRIAEVUM_VR_TEST_ITEMS
void VrFieldEnemies(Oot3dNativeGame::NativeA32Process &process);   // Blue Tektites by the adult field's water
void VrTestSpawn(Oot3dNativeGame::NativeA32Process &process);   // Tests: TRIAEVUM_VR_TEST_SPAWN

// The VR menu's Log an issue (any thread): the next game frame writes a report (where Link is, the
// head and hands, the performance, vr.cfg) to data/issues/<date_time>/report.txt and has the
// headset's pictures saved beside it. Returns that folder as the menu shows it.
std::string RequestVrIssueLog();
void UpdateVrIssueLog(Oot3dNativeGame::NativeA32Process &process);   // Game thread, each host frame

// First person's hands: a point (or a direction) in OpenXR's LOCAL space (metres) in the game's
// world, by the body frame of the last camera update (Link's eyes stand for the head at the last
// recentre; the game's units per metre). False outside first person (game thread).
bool VrTrackingPointToWorld(const float local[3], float world[3]);
// ... and back: a game world point in the headset's space (LOCAL)
bool VrWorldPointToTracking(const float world[3], float local[3]);
// First person: the body's heading (OoT yaw, radians: 0 faces +z), what the view and the hands turn with
bool VrBodyHeading(float *yaw);
bool VrTrackingDirectionToWorld(const float local[3], float world[3]);

// At the frustum builder: the headset's half-angles for a picture of this aspect. True when the
// frustum (left, right, bottom, top at the near plane) was replaced.
bool ApplyVrFrustum(float pictureAspect, float nearPlane, float *left, float *right,
                    float *bottom, float *top);

bool VrLinkCanMove(oot3d::recomp::a32::MemoryBus &memory, uint32_t play);
} // namespace Oot3dA32Window
