// VR mode, OoT3D side: the drawn view follows the headset (oot3d_vr_camera.h).
#include "oot3d_vr_camera.h"
#include "oot3d_vr_ganondorf_blood.h"
#include "oot3d_vr_great_fairy.h"
#include "oot3d_vr_randomizer.h"
#include "oot3d_vr_randomizer_handover.h"

#include "fast/vr/vr_head.h"
#include "oot3d/actor_spawn.h"
#include "oot3d_native_a32_process.h"
#include "oot3d_vr_combat.h"
#include "oot3d_vr_file_select.h"
#include "oot3d_vr_pause.h"
#include "oot3d_vr_town.h"
#include "oot3d_vr_trials.h"

#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <vector>
#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>

#include "oot3d_dev_warp_catalog.h"

namespace Oot3dA32Window {
namespace {

struct Vec3 {
    float x = 0.0F, y = 0.0F, z = 0.0F;
};

Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 Cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Length(Vec3 a) { return std::sqrt(Dot(a, a)); }

bool ReadVec(oot3d::recomp::a32::MemoryBus &memory, uint32_t address, Vec3 *out) {
    uint32_t words[3];
    for (uint32_t axis = 0; axis < 3U; ++axis)
        if (!memory.Read32(address + axis * 4U, &words[axis])) return false;
    *out = {std::bit_cast<float>(words[0]), std::bit_cast<float>(words[1]), std::bit_cast<float>(words[2])};
    return std::isfinite(out->x) && std::isfinite(out->y) && std::isfinite(out->z);
}

bool WriteVec(oot3d::recomp::a32::MemoryBus &memory, uint32_t address, Vec3 value) {
    return memory.Write32(address, std::bit_cast<uint32_t>(value.x)) &&
           memory.Write32(address + 4U, std::bit_cast<uint32_t>(value.y)) &&
           memory.Write32(address + 8U, std::bit_cast<uint32_t>(value.z));
}

// Below the guest stack pointer at the view setter's entry: it pushes 12 bytes and calls nothing.
constexpr uint32_t kScratchBelowStack = 0x100U;

// First person: the view setter's r0 is the PlayState's view (+0x188); the player is the head of
// the actor context's player list (category 2); his focus (+0x3C) is his head, his shape yaw
// (+0xBE) where he faces (oot3d/actor.h).
constexpr uint32_t kPlayViewOffset = 0x188U;
constexpr uint32_t kPlayPlayerHead = OOT3D_ACTOR_CONTEXT_PLAY_OFFSET + offsetof(Oot3dActorContext, lists) +
                                     2U * sizeof(Oot3dActorListEntry) + offsetof(Oot3dActorListEntry, head);
constexpr uint32_t kActorFocusPosition = 0x3CU;
constexpr uint32_t kActorDrawFunction = 0x140U;   // actor + : its draw function (0: not drawn)
constexpr uint32_t kActorShapeYaw = 0xBEU;
// Gameplay only (the title's demo and scripted cutscenes keep the game's camera), with the dev
// warp's admission: SaveContext (EUR 0x00587958) gameMode +0x14E4 is 0 and the cutscene index
// +0x08 is no title/demo cutscene.
constexpr uint32_t kSaveContext = 0x00587958U;
constexpr uint32_t kSaveCutscene = kSaveContext + 0x08U;
constexpr uint32_t kSaveLinkAgeAddress = kSaveContext + 0x04U;   // 0 adult, 1 child
constexpr uint32_t kSaveGameMode = kSaveContext + 0x14E4U;
// The cinema: the current game state (0x005043D4 +0x0C) with its kind (+0x100, 3: a play scene)
// and its running state (+0x101, 2: running; less while a scene is being changed), and the play
// scene's cutscene context state (+0x2298 +8, the one Gameplay_InCsMode 0x0037577C reads)
constexpr uint32_t kCurrentGameState = 0x005043D4U + 0x0CU;
constexpr uint32_t kGameStateKind = 0x100U;
constexpr uint32_t kGameStateRunning = 0x101U;
constexpr uint32_t kPlayCutsceneState = 0x2298U + 0x08U;
constexpr float kPi = 3.14159265358979F;

// Tests: TRIAEVUM_VR_TEST_PLAY=1 takes a scenario's demo mode (the structural scenarios boot as the
// title's demo does) for play, so first person and its hands can be tried in any scene
bool TestScenarioPlay() {
    static const bool play = [] {
        const char* value = std::getenv("TRIAEVUM_VR_TEST_PLAY");
        return value != nullptr && value[0] == '1';
    }();
    return play;
}

std::atomic<bool> gFirstPerson{false};
// Play ending (UpdateVrCinema's latch): the play state still running after the save's game mode left 0 - Quit to the
// title, the game over's "no", the bed's Boss Challenge, a replayed fight left. The view stays first person until that
// state ends, under its own fade and the curtain; read by the camera hook (another thread)
std::atomic<bool> gLeavingPlay{false};
std::atomic<uint32_t> gFirstPersonPlay{0U};   // The play state first person was last on in
// The town - the Market Entrance (scenes 27-29), the back alley (30, 31), the Market (32-34) and the
// Temple of Time's front (35-37) - is built by the 3DS for its fixed cameras: models of what those
// cameras see and no more. In VR it is first person like everywhere else, built up for it by
// oot3d_vr_town.cpp (vr.cfg first_person_town). There is no third-person option: the key
// vr.cfg fixed_camera_view is read and ignored.
constexpr uint32_t kPlaySceneNumber = 0x104U;   // The play state's scene, as the issue log reads it
// The view the game's camera last submitted (eye, at, up in the world; VrSubmittedView)
struct SubmittedView {
    Vec3 Eye, At, Up;
    bool Valid = false;
};
std::mutex gSubmittedViewMutex;
SubmittedView gSubmittedView;
std::atomic<float> gStick[4] = {1.0F, 0.0F, 0.0F, 1.0F};
std::atomic<float> gPendingTurn{0.0F};
// Master Quest (SaveContext +0x0E): the game mirrors its view across view x (its perspectives take
// diag(-1, 1, 1, 1): Gameplay_UpdateViewProjectionState 0x463D18), flips its culling (0x54CC28) and
// the Circle Pad's x (0x41AB34); the world itself - collision, actors, Link - is the normal one. So
// the room is mirrored into it too (UpdateVrWorldMirror): a point or direction from the tracking
// space takes the mirror image of its recentre-relative x (BodyLocal), which the game's mirror turns
// back - your right hand is seen at your right, holding what it holds in the normal world (each
// controller keeps its hand of Link's: the sword's stays the sword's); a frame for the eyes (the
// head's axes) is conjugated (x axis negated as well: still a rotation); turns and the stick's x
// are mirrored where the game's own mirror of them does not reach. The renderer does the eyes'
// part (Fast::Vr::SetWorldMirrored).
std::atomic<bool> gMirrored{false};
constexpr uint32_t kSaveMasterQuest = kSaveContext + 0x0EU;
float MirrorX() { return gMirrored.load() ? -1.0F : 1.0F; }
float gBodyYaw = 0.0F;          // game thread: the first-person body's heading (OoT yaw, radians)
uint32_t gBodyPlayer = 0U;
Vec3 gLastHeadPosition;

// First person's body frame (game thread): Link's eyes and the body's basis in the world, the
// recentre they stand for and the game's units per metre
struct BodyFrame {
    Vec3 Eye, Right, Up, Back;
    Fast::Vr::Pose Centre;
    float Units = 40.0F;
    bool Valid = false;
};
BodyFrame gBody;
Vec3 gGameEye;              // the game camera's own eye at the last view submission
bool gGameEyeValid = false;
// First person: Link's eyes (his head) as the game has them, and how they are kept out of the
// ground and walls (UpdateVrViewBounds): at most this far from his body point, then lifted
Vec3 gRawEye;
bool gRawEyeValid = false;
float gEyeReach = std::numeric_limits<float>::infinity();
float gEyeLift = 0.0F;
Vec3 gEyeReachFrom;   // The body point the reach was measured from
// A hand contact is seen inside a guest actor update. Queue only its centre, never a guest call on that stack.
struct PickupRay {
    uint32_t Play = 0U, Header = 0U, Actor = 0U, Frame = 0U;
    Vec3 Centre;
    bool Pending = false, Clear = false;
};
std::array<PickupRay, 2> gPickupRays{};
// First person under the ground (ApplyVrViewSubmission): the floor Link last stood on, whether he is falling out
// of the area below it, and how dark the headset shows the view
struct UnderGround {
    float Surface = 0.0F;
    bool SurfaceValid = false;
    bool Leaving = false;
    float Darkness = 0.0F;
    std::chrono::steady_clock::time_point Last = std::chrono::steady_clock::now();
};
UnderGround gUnder;
// Cutscenes from the game's camera (Settings::FirstPersonCutscenes): during a cutscene in play the
// view stands where the game's cutscene camera stands and faces its heading; the head's turn and
// lean go on top. Its pitch and roll are the head's own (a camera's tilt forced on the head is a
// known cause of sickness). At each cut - and at the first frame, and a recentre - the head's turn
// and offset from the recentre are taken as the new zero, so that wherever the head points then,
// it looks along the camera's heading from the camera's eye; within a shot the game's own camera
// motion is followed as it is, with nothing added.
struct CutsceneCamera {
    bool Active = false;            // (after kEnterUpdates of a cutscene; left after kLeaveUpdates without)
    unsigned Entering = 0U, Leaving = 0U;
    bool Based = false;             // the zero below taken for this cutscene
    Vec3 LastEye;                   // the camera's eye and heading at the last update
    float LastYaw = 0.0F;
    float LastMove = 0.0F, LastTurn = 0.0F;   // ... and how far they moved in it
    float YawOffset = 0.0F;         // the head's turn from the recentre at the last cut (OoT yaw, radians)
    float Origin[3] = {};           // the head's offset from the recentre at the last cut (LOCAL, metres)
    uint64_t Recentres = ~0ULL;
    unsigned Cuts = 0U;
};
CutsceneCamera gCutscene;
std::atomic<bool> gCutsceneCamera{false};
constexpr unsigned kCutsceneEnterUpdates = 3U;    // (as the cinema: no blips)
constexpr unsigned kCutsceneLeaveUpdates = 10U;   // (about a third of a second: a cutscene handing over to the next stays)
// A cut: the eye jumps more than this in one update, and several times its last update's move (the
// game's cameras glide; Navi's flights move fast but evenly), or the heading turns that far at once
constexpr float kCutMove = 100.0F;
constexpr float kCutTurn = 0.6F;   // radians (about 35 degrees)

// Tests: TRIAEVUM_VR_TEST_DUMP_AT_CUTSCENE=<seconds>: the numbered picture dumps (TRIAEVUM_VR_DUMP_EVERY) begin
// that long after a cutscene's start - the cutscene camera's or the cinema's, once a run - for the same moments
// of both to be compared
void DumpAtCutsceneStart(double at) {
    static bool done = false;
    const char *after = std::getenv("TRIAEVUM_VR_TEST_DUMP_AT_CUTSCENE");
    if (done || after == nullptr || at < 0.0) return;
    done = true;
    Fast::Vr::DumpPicturesFrom(static_cast<float>(at) + std::strtof(after, nullptr));
    std::fprintf(stderr, "TRIAEVUM_VR test: picture dumps from %.2f s\n", at + std::strtod(after, nullptr));
}

// Whether this camera update belongs to the cutscene camera (a cutscene in play wanted), with the
// cinema's hysteresis
bool StepCutsceneCamera(bool wanted, bool leaveNow) {
    auto &c = gCutscene;
    if (wanted) {
        c.Leaving = 0U;
        if (!c.Active && ++c.Entering >= kCutsceneEnterUpdates) {
            c.Active = true, c.Entering = 0U, c.Based = false, c.Cuts = 0U;
            Fast::Vr::HandSample clock;   // (the fake headset's clock, as its scripted controls' and dumps')
            const double at = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : -1.0;
            std::fprintf(stderr, "TRIAEVUM_VR cutscene camera on at %.2f s: the view stands at the game's camera\n", at);
            DumpAtCutsceneStart(at);
        }
    } else {
        c.Entering = 0U;
        if (c.Active && (leaveNow || ++c.Leaving >= kCutsceneLeaveUpdates)) {
            c.Active = false, c.Leaving = 0U;
            std::fprintf(stderr, "TRIAEVUM_VR cutscene camera off after %u cuts: back to Link's eyes\n", c.Cuts);
        }
    }
    return c.Active;
}

// One view for the whole of a cutscene (gKeepFirstView: kNaviWakesLink). In a small room the camera's later shots only
// jump about the same few metres, and one from the ceiling, level in the headset, looks at a bare wall. The camera is
// followed as it comes in and settles; from its first jump on, the view stays where it was before that.
struct FirstView {
    bool Held = false;
    unsigned Updates = 0U;     // seen of it so far
    Vec3 Eye, At;              // its last, or the one held
    float LastMove = 0.0F;
};
FirstView gFirstView;
std::atomic<bool> gKeepFirstView{false};
constexpr unsigned kFirstViewSettled = 60U;   // (two seconds: the scene's own arrival is no jump of its camera)
constexpr float kFirstViewJump = 25.0F;       // units in one update; it glides at one or two

// The cutscene camera's eye and look-at as submitted -> the kept view's. `keep`: the cutscene has one
void KeepFirstView(bool keep, Vec3 *eye, Vec3 *at) {
    auto &v = gFirstView;
    if (!keep) {
        v = FirstView{};
        return;
    }
    if (!v.Held) {
        const float move = v.Updates != 0U ? Length(*eye - v.Eye) : 0.0F;
        if (v.Updates >= kFirstViewSettled && move > kFirstViewJump && move > 4.0F * v.LastMove + 10.0F) {
            v.Held = true;
            std::fprintf(stderr, "TRIAEVUM_VR cutscene camera: the first view kept (%.1f %.1f %.1f), its camera jumped to %.1f %.1f %.1f\n",
                         v.Eye.x, v.Eye.y, v.Eye.z, eye->x, eye->y, eye->z);
        } else {
            v.Eye = *eye, v.At = *at, v.LastMove = move;
            ++v.Updates;
        }
    }
    if (v.Held) *eye = v.Eye, *at = v.At;
}

void ResetCutsceneCamera() {
    gFirstView = FirstView{};
    if (gCutscene.Active) std::fprintf(stderr, "TRIAEVUM_VR cutscene camera off (the cinema)\n");
    gCutscene = CutsceneCamera{};
    gCutsceneCamera.store(false);
}

// ---- Which view a cutscene is seen from (vr.cfg first_person_cutscenes) ----
// The game's camera (the cutscene camera above) for the cutscenes listed here; Link's eyes (first person, his model
// and hands hidden, his facing taken at the start) for every other one. Decided each host frame from memory alone
// (UpdateVrCutsceneView: no call into the game) at a cutscene's start and again when its key changes - the scene and
// the save's cutscene index (SaveContext +0x08: 0xFFF0 and up a scene's scripted cutscene, below it a cutscene run
// by an actor or a trigger, the play state's cutscene state set). The rules, in order:
//   1. the new game's opening (Link's house, cutscene 0xFFF1, through the return to the house): the camera;
//   2. from Ganondorf's tower introduction through the ending: Link's eyes where present.
//      The credits' text still has its own panel;
//   3. the owl carrying Link in his talons (the shortcut owls' flights, Lake Hylia to Hyrule Field and Death
//      Mountain's summit to Kakariko: from his grip to the landing): the camera - his talks stay Link's eyes;
//   4. King Dodongo's and Morpha's lairs before the fight: the introduction, the camera (every other boss's
//      introduction is seen from Link's eyes, by rule 6). The fight has begun (gView.LairFought) once that
//      introduction has ended (5 seconds or more of it on the camera, then two seconds of play: a short cutscene at
//      the way in is not taken for it) or Link has played 20 seconds there with a boss alive (an introduction the
//      game skips); from then on, and with no boss alive, the lair's cutscenes - the defeat - are Link's eyes, as
//      every boss's defeat is (by rule 6). A lair entered again (a scene change) starts over;
//   5. kCutsceneViews: a scene and a cutscene index (kAnyCutscene: any cutscene there), age if it matters;
//   6. otherwise Link's eyes - warps, the Master Sword, game over, every talk and event.
// Magic (Din's Fire, Farore's Wind, Nayru's Love: their actors there) is seen from Link's eyes in every mode, the
// cinema's included, his hands kept. With no Link to stand in, a cutscene is the camera's.
enum class CutsceneView : uint8_t { None, Camera, Eyes };
constexpr uint32_t kAnyCutscene = 0xFFFFFFFFU;
constexpr int kAnyAge = -1, kAdult = 0, kChild = 1;
struct CutsceneViewRule {
    int Scene;
    uint32_t Index;   // the save's cutscene index, or kAnyCutscene
    int Age;          // SaveContext +0x04, or kAnyAge
    CutsceneView View;
    const char *What;
};
constexpr const char *kNaviWakesLink = "Navi wakes Link in his house";   // one view kept: KeepFirstView
constexpr CutsceneViewRule kCutsceneViews[] = {
    {52, 0xFFF0U, kChild, CutsceneView::Camera, kNaviWakesLink},
    // hiral_demo, the scene made for the told stories: the Legend of Hyrule (the goddesses), the Triforce, the
    // Deku Tree's vision of Ganondorf riding out of the fire
    {71, kAnyCutscene, kAnyAge, CutsceneView::Camera, "the legends (the goddesses' scene)"},
    // Kakariko burning: Sheik, the shadow, the Nocturne of Shadow
    // The burning Kakariko scene (82) uses first person.
    // Use the scripted camera in child Hyrule Field until control returns after the drawbridge,
    // Zelda's escape, the Ocarina of Time and the Song of Time flashback.
    {81, 0xFFF0U, kChild, CutsceneView::Camera, "Hyrule Field: Ganondorf and Zelda's escape"},
    {81, 0xFFF1U, kChild, CutsceneView::Camera, "Hyrule Field: Ganondorf and Zelda's escape"},
    {81, 0xFFF2U, kChild, CutsceneView::Camera, "Hyrule Field: the Ocarina of Time"},
    {81, 0xFFF3U, kChild, CutsceneView::Camera, "Hyrule Field: the Song of Time"},
    {81, 0xFFF4U, kChild, CutsceneView::Camera, "Hyrule Field: the Song of Time"},
    // The windmill script's destination 42 loads Kakariko setup 6 (EUR 0x491CF0).
    {82, 0xFFF2U, kChild, CutsceneView::Camera, "Kakariko: draining the well"},
    {82, 0xFFF3U, kAdult, CutsceneView::Camera, "Kakariko: Death Mountain eruption after the Fire Temple"},
    // Temple setups 4 and 6 contain exact copies of the two archive scripts triggered by Sheik.
    {67, 0xFFF0U, kAdult, CutsceneView::Camera, "the Temple of Time: Sheik's first meeting"},
    {67, 0xFFF2U, kAdult, CutsceneView::Camera, "the Temple of Time: Prelude of Light"},
    // EUR 0x44F1D8 checks both medallions and event C4, entering the reveal at 0xFFF8.
    {67, 0xFFF8U, kAdult, CutsceneView::Eyes, "the Temple of Time: Sheik's reveal"},
    {67, 0xFFF9U, kAdult, CutsceneView::Eyes, "the Temple of Time: Zelda"},
    {67, 0xFFFAU, kAdult, CutsceneView::Eyes, "the Temple of Time: Light Arrows"},
};
// Use the rooms themselves so the first frame, a retry and a direct load all agree.
// Do not carry the tower's override back into ordinary play after leaving the fight.
constexpr bool FinaleScene(int scene) {
    return scene == 0x19 || scene == 0x1A || scene == 0x0E || scene == 0x0F || scene == 0x4F;
}
uint32_t gQuestItems = 0U;   // The save's quest items (+0xBC), read where the cutscene view is decided
bool CameraBossLair(int scene) { return scene == 18 || scene == 22; }
constexpr uint16_t kActorOwl = 0x14DU, kActorBossGanon2 = 0x17AU, kActorEndTitle = 0x17FU, kActorDemoEc = 0x182U;
constexpr uint16_t kActorMagicWind = 0x9EU, kActorMagicFire = 0x9FU, kActorMagicDark = 0xF4U, kActorNavi = 0x18U;
constexpr uint32_t kActorBossCategory = 9U, kActorNaviCategory = 7U;
// En_Owl: its type (params bits 6-11) and its action flags (+0x135C): 0x80 from the moment he takes Link in his
// talons until the flight's end (his update then skips facing and talk). The owls that carry Link: 7, Lake Hylia's
// shortcut to Hyrule Field; 8, Death Mountain's summit (the one met there, params 0x0213: his flight down to
// Kakariko) and 9, Death Mountain's shortcut
constexpr uint32_t kOwlActionFlags = 0x135CU;
constexpr uint16_t kOwlCarrying = 0x80U;
constexpr uint16_t kOwlTypeLakeHyliaShortcut = 7U, kOwlTypeDeathMountain = 8U, kOwlTypeDeathMountainShortcut = 9U;
constexpr bool OwlCarriesLink(uint16_t type) {
    return type == kOwlTypeLakeHyliaShortcut || type == kOwlTypeDeathMountain || type == kOwlTypeDeathMountainShortcut;
}
// Navi (En_Elf, params 0): her mode (+0x9A8: 0 round Link, 7 going into his hat, 8 in it, 11 coming out) and its
// timer (+0x9C0): at 0 she goes on into the hat - EnElf's own rule (its update at 0x129474)
constexpr uint32_t kNaviMode = 0x9A8U, kNaviTimer = 0x9C0U;
constexpr uint32_t kPlayNaviText = 0x2DD4U;          // her prompt waiting (nonzero: she has something to say)
constexpr uint32_t kPlayerStateFlags1 = 0x1710U;
// The collision an actor stands on: Actor.floorBgId (u8 +0x80) - 50 the scene's own, below it a collision actor's (a
// lift, a moving block, a bean plant's leaf). That actor, as DynaPoly_GetActor (0x359690) finds it in the collision
// context (play +0xA98): its flags u16 at +0x156C + id * 2 (bit 0 set and bit 1 clear: in use), the actor at
// +0x54 + id * 0x6C
constexpr uint32_t kActorFloorBgId = 0x80U;
constexpr uint8_t kBgIdScene = 50U;
constexpr uint32_t kPlayBgActorFlags = 0xA98U + 0x156CU;
constexpr uint32_t kPlayBgActors = 0xA98U + 0x54U;
constexpr uint32_t kBgActorStride = 0x6CU;
constexpr uint32_t kPlayerTalking = 0x00000040U | 0x20000000U;   // sf1: talking, in a cutscene or a door

struct CutsceneViewState {
    bool Running = false;          // a cutscene in play at the last frame
    int Scene = -1;
    uint32_t Index = 0U;           // the key decided for
    CutsceneView View = CutsceneView::None;
    const char *Why = "";
    bool Sheik = false;
    bool HasLink = false;
    int SceneScript = -1;
    bool Opening = false;          // rule 1 latched
    bool OpeningAway = false;      // ... and has left Link's house since (the dream, the Deku Tree, Navi's flight)
    bool Ending = false;           // rule 2 latched
    bool OwlCarrying = false;      // rule 3 as decided (its start or end mid-cutscene decides again)
    int EndingAfter = -1;          // rule 2 waiting: Ganon beaten in this scene, the ending from the next one
    // Rule 4: the lair the state below is for (-1 none, or a scene change since), the time its introduction has
    // been shown on the camera, the fight begun, and play time there with a boss alive
    int LairScene = -1;
    float LairIntroSeconds = 0.0F;
    bool LairFought = false;
    float LairPlaySeconds = 0.0F;
    std::chrono::steady_clock::time_point LairLast = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point QuietSince = std::chrono::steady_clock::now();
};
CutsceneViewState gView;
// The game's own frustum's half-angle tangents, across and up (ApplyVrFrustum, before VR widens it)
std::atomic<float> gGameFrustumTan[2] = {1.0F, 0.6F};
std::atomic<CutsceneView> gCutsceneView{CutsceneView::None};
std::atomic<bool> gIntroTheatre{false};
std::atomic<bool> gMagicNow{false};

}   // namespace
bool VrWheelNaviCall();   // oot3d_vr_wheel.cpp
namespace {

// The play state's actors this view looks for (one walk of the lists)
struct CutsceneActors {
    bool Sheik = false, OwlCarrying = false, Magic = false, Credits = false, BossAlive = false, Ganon2Beaten = false;
    uint32_t Navi = 0U, MarketWoman = 0U;
};
CutsceneActors ScanCutsceneActors(oot3d::recomp::a32::MemoryBus &memory, uint32_t play) {
    CutsceneActors out;
    for (uint32_t category = 0U; category < OOT3D_ACTOR_CATEGORY_COUNT; ++category) {
        uint32_t actor = 0U;
        if (!memory.Read32(play + OOT3D_ACTOR_CONTEXT_PLAY_OFFSET + offsetof(Oot3dActorContext, lists) +
                               category * sizeof(Oot3dActorListEntry) + offsetof(Oot3dActorListEntry, head),
                           &actor))
            continue;
        for (int guard = 0; actor != 0U && guard < 400; ++guard) {
            uint16_t id = 0U, params = 0U;
            uint8_t health = 0U;
            if (!memory.Read16(actor, &id) || !memory.Read16(actor + 0x1CU, &params) || !memory.Read8(actor + 0xB7U, &health))
                break;
            if (id == kActorOwl) {
                const uint16_t type = static_cast<uint16_t>((params & 0x0FC0U) >> 6);
                uint16_t flags = 0U;
                out.OwlCarrying |= OwlCarriesLink(type) && memory.Read16(actor + kOwlActionFlags, &flags) &&
                                   (flags & kOwlCarrying) != 0U;
                // TRIAEVUM_VR_OWL_TRACE=1: each owl's type, action flags and place, twice a second (tests)
                static const bool owlTrace = std::getenv("TRIAEVUM_VR_OWL_TRACE") != nullptr;
                static auto owlNext = std::chrono::steady_clock::time_point{};
                if (owlTrace && std::chrono::steady_clock::now() >= owlNext) {
                    owlNext = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
                    float pos[3] = {};
                    for (int axis = 0; axis < 3; ++axis) {
                        uint32_t bits = 0U;
                        (void)memory.Read32(actor + 0x28U + 4U * static_cast<uint32_t>(axis), &bits);
                        std::memcpy(&pos[axis], &bits, sizeof bits);
                    }
                    uint16_t flagsNow = 0U;
                    (void)memory.Read16(actor + kOwlActionFlags, &flagsNow);
                    uint32_t link = 0U;
                    Vec3 linkAt;
                    if (memory.Read32(play + kPlayPlayerHead, &link) && link != 0U) (void)ReadVec(memory, link + 0x28U, &linkAt);
                    Fast::Vr::HandSample clock;
                    const double when = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : -1.0;
                    std::fprintf(stderr, "TRIAEVUM_VR owl trace %.2f s: type %u params 0x%04X flags 0x%04X at %.1f %.1f %.1f, Link at %.1f %.1f %.1f\n",
                                 when, type, params, flagsNow, pos[0], pos[1], pos[2], linkAt.x, linkAt.y, linkAt.z);
                }
            }
            out.Magic |= id == kActorMagicWind || id == kActorMagicFire || id == kActorMagicDark;
            out.Credits |= id == kActorEndTitle || id == kActorDemoEc;
            out.Sheik |= id == 0x48U;   // En_Xc, Sheik
            if (category == kActorBossCategory) {
                out.BossAlive |= health != 0U;
                if (id == kActorBossGanon2) out.Ganon2Beaten |= health == 0U;
            }
            if (id == 0x16EU && params == 0x0786U) out.MarketWoman = actor;   // En_Hy by the fountain
            if (category == kActorNaviCategory && id == kActorNavi && params == 0U) out.Navi = actor;
            if (!memory.Read32(actor + 0x130U, &actor)) break;
        }
    }
    return out;
}

// Authored area introductions in the supplied scene archives (*_show.qdb).
// The game selects these with its own first-visit flags. A repeat title card,
// an entrance or a temporary movement lock carries no camera request.
constexpr int AreaIntroSlot(int scene) {
    switch (scene) {
    case 0: case 1: case 3: case 67: case 82: case 83: case 87: case 88:
    case 89: case 90: case 92: case 95: case 96: case 97: case 98: case 99:
        return 0;
    case 2: case 93: case 100:
        return 1;
    case 81:
        return 5;
    default:
        return -1;
    }
}

// 0xFFFD is shared by triggered scenes. EUR 0x375750 reads a scene archive's QDB table at
// (play + 0x118) + 0x60. Match its entries to the active script (0x357EA0) without invoking the game.
int ActiveSceneScript(oot3d::recomp::a32::MemoryBus &memory, uint32_t play, int scene) {
    const int count = scene == 67 ? 3 : scene == 81 ? 6 : AreaIntroSlot(scene) + 1;
    uint32_t active = 0U, table = 0U, script = 0U;
    if (count == 0 || !memory.Read32(play + 0x229CU, &active) || active == 0U ||
        !memory.Read32(play + 0x178U, &table) || table == 0U) return -1;
    for (int i = 0; i < count; ++i)
        if (memory.Read32(table + 4U * static_cast<uint32_t>(i), &script) && script == active) return i;
    return -1;
}

// The windmill shares scene 72 with the grave race. Its child song trigger
// (EUR 0x274BC8) selects fuusa_data from the common object bank, not the
// scene archive. Match the live pointer, since 0xFFFD also covers other songs.
constexpr int kWindmillStorms = 10;
bool WindmillStormsActive(oot3d::recomp::a32::MemoryBus &memory, uint32_t play) {
    uint8_t slot = 0;
    uint32_t active = 0, table = 0, script = 0;
    if (!memory.Read32(play + 0x229CU, &active) || !active ||
        !memory.Read8(play + 0x3A5AU, &slot) || slot == 0xFFU) return false;
    const uint32_t object = play + 0x3A64U + 0x80U * slot;
    uint32_t loaded = 0;
    return memory.Read32(object, &loaded) && loaded &&
           memory.Read32(object + 8U + 0x60U, &table) && table &&
           memory.Read32(table + 4U * kWindmillStorms, &script) && script == active;
}

constexpr const char *kLairIntroduction = "a boss's introduction";
CutsceneView DecideCutsceneView(int scene, uint32_t index, int age, int script, uint32_t entrance,
                                const CutsceneActors &actors, const char **why) {
    if (gView.Opening) return *why = "the opening", CutsceneView::Camera;
    if (FinaleScene(scene) || gView.Ending) return *why = "tower and finale", CutsceneView::Eyes;
    if (index == 0xFFFDU && script >= 0 && script == AreaIntroSlot(scene))
        return *why = "scripted area introduction", CutsceneView::Camera;
    if (scene == 72 && age == kChild && script == kWindmillStorms)
        return *why = "Windmill: Song of Storms", CutsceneView::Camera;
    if (actors.OwlCarrying) return *why = "the owl carrying Link", CutsceneView::Camera;
    // Ingo's gate action (0x1053D4) leaves the ranch for Field entrance 0476. Its adult
    // trigger (0x4D852C) selects script 3. Fence exits use 0, 1 and 2 and keep their current view.
    if (scene == 81 && age == kAdult && entrance == 0x0476U && script == 3)
        return *why = "Hyrule Field: Epona's escape over the ranch gate", CutsceneView::Camera;
    // En_Xc variant 9 (0x18D990) requests these exact scripts. Merely having Sheik present
    // cannot distinguish them from the reveal or an unrelated Master Sword interaction.
    if (scene == 67 && age == kAdult && script == 1)
        return *why = "the Temple of Time: Sheik's first meeting", CutsceneView::Camera;
    if (scene == 67 && age == kAdult && script == 2)
        return *why = "the Temple of Time: Prelude of Light", CutsceneView::Camera;
    if (CameraBossLair(scene) && actors.BossAlive && !gView.LairFought)
        return *why = kLairIntroduction, CutsceneView::Camera;
    for (const auto &rule : kCutsceneViews)
        if (rule.Scene == scene && (rule.Index == kAnyCutscene || rule.Index == index) &&
            (rule.Age == kAnyAge || rule.Age == age))
            return *why = rule.What, rule.View;
    return *why = "Link's eyes (not on the camera's list)", CutsceneView::Eyes;
}

// In VR, while the game has her round Link with nothing to do (mode 0) or on her way into
// his hat (mode 7), her timer is set to 0 - the game itself then sends her into the hat and keeps her there (mode 8)
// until it calls her out: a target (Z-targeting, an enemy or a person near), talk, her prompt. Not in a cutscene,
// not while she has something to say (her prompt and the ring menu's Navi stay the game's), not while Link talks.
void HoldNaviInHat(oot3d::recomp::a32::MemoryBus &memory, uint32_t play, uint32_t navi, bool cutscene) {
    if (!Fast::Vr::Active() || navi == 0U || cutscene || VrWheelNaviCall()) return;
    uint16_t text = 0U, mode = 0U, timer = 0U;
    uint32_t player = 0U, flags1 = 0U;
    if (!memory.Read16(play + kPlayNaviText, &text) || text != 0U) return;
    if (!memory.Read32(play + kPlayPlayerHead, &player) || player == 0U || !memory.Read32(player + kPlayerStateFlags1, &flags1) ||
        (flags1 & kPlayerTalking) != 0U)
        return;
    if (!memory.Read16(navi + kNaviMode, &mode) || (mode != 0U && mode != 7U)) return;
    if (memory.Read16(navi + kNaviTimer, &timer) && timer != 0U) {
        (void)memory.Write16(navi + kNaviTimer, 0U);
        static const bool trace = std::getenv("TRIAEVUM_VR_NAVI_TRACE") != nullptr;
        if (trace) std::fprintf(stderr, "TRIAEVUM_VR hide Navi: mode %u, timer %u -> 0 (into the hat)\n", mode, timer);
    }
}

static Fast::Vr::GanonPhase ReadGanonPhase(oot3d::recomp::a32::MemoryBus &memory) {
    using Fast::Vr::GanonPhase;
    uint32_t boss = 0U, update = 0U, action = 0U;
    uint16_t id = 0U, stage = 0U;
    if (!memory.Read32(0x00514FACU, &boss) || !boss || !memory.Read16(boss, &id) || id != 0xE8U ||
        !memory.Read32(boss + 0x13CU, &update) || update != 0x00242A94U ||
        !memory.Read32(boss + 0xAC0U, &action) || action != 0x0010C160U ||
        !memory.Read16(boss + 0xAEEU, &stage) || stage > 8U)
        return GanonPhase::None;
    if (stage == 0U) return GanonPhase::Burst;
    if (stage <= 2U) return GanonPhase::Fall;
    if (stage <= 4U) return GanonPhase::Grounded;
    return GanonPhase::Recovery;
}

// Each host frame (UpdateVrCinema): the view of the cutscene running, if any, and Hide Navi
void UpdateVrCutsceneView(oot3d::recomp::a32::MemoryBus &memory) {
    uint32_t game = 0U, gameMode = 1U, index = 0U, age = 0U, player = 0U;
    uint8_t kind = 0U, running = 0U, csState = 0U;
    const auto now = std::chrono::steady_clock::now();
    if (!memory.Read32(kCurrentGameState, &game) || game == 0U || !memory.Read8(game + kGameStateKind, &kind) || kind != 3U ||
        !memory.Read8(game + kGameStateRunning, &running) || running != 2U || !memory.Read32(kSaveGameMode, &gameMode) ||
        !memory.Read32(kSaveCutscene, &index) || !memory.Read32(kSaveContext + 0xBCU, &gQuestItems) ||
        !memory.Read8(game + kPlayCutsceneState, &csState) ||
        !memory.Read32(kSaveLinkAgeAddress, &age)) {
        gMagicNow.store(false);
        Fast::Vr::SetCreditsPanel(false);
        gView.LairScene = -1;   // a lair entered again starts over (rule 4)
        Fast::Vr::NoteGanonPhase(Fast::Vr::GanonPhase::None);
        return;   // a scene being changed: the last view kept
    }
    if (gameMode != 0U && !TestScenarioPlay()) {
        gView = CutsceneViewState{};
        gIntroTheatre.store(false);
        gCutsceneView.store(CutsceneView::None);
        gMagicNow.store(false);
        Fast::Vr::SetCreditsPanel(false);
        Fast::Vr::NoteGanonPhase(Fast::Vr::GanonPhase::None);
        return;
    }
    const int scene = VrCurrentScene(memory);
    Fast::Vr::NoteGanonPhase(scene == 25 ? ReadGanonPhase(memory) : Fast::Vr::GanonPhase::None);
    const bool scripted = static_cast<int32_t>(index) >= 0xFFF0;
    const bool cutscene = scripted || csState != 0U;
    const CutsceneActors actors = ScanCutsceneActors(memory, game);
    if (gMagicNow.exchange(actors.Magic) != actors.Magic)
        std::fprintf(stderr, "TRIAEVUM_VR magic %s (scene %d, cutscene 0x%X, state %u): seen from Link's eyes\n",
                     actors.Magic ? "cast" : "over", scene, index, csState);
    HoldNaviInHat(memory, game, actors.Navi, cutscene);
    // Day Market, child. The animated hem of this En_Hy clears the pavement by
    // 6.25 world units. Lower only her model via ActorShape.yOffset, once
    // initialized at scale 0.01. Keep her origin, floor and shadow in place.
    if (scene == 32 && age == 1U && actors.MarketWoman && Fast::Vr::Running()) {
        const uint32_t actor = actors.MarketWoman;
        uint32_t offset = 0U, draw = 0U, scale = 0U;
        Vec3 home{};
        if (memory.Read32(actor + 0xC4U, &offset) && offset == 0U &&
            memory.Read32(actor + 0x140U, &draw) && draw != 0U &&
            memory.Read32(actor + 0x58U, &scale) && std::bit_cast<float>(scale) == 0.01F &&
            ReadVec(memory, actor + 8U, &home) && home.x == -160.0F && home.y == 0.0F && home.z == -133.0F)
            (void)memory.Write32(actor + 0xC4U, std::bit_cast<uint32_t>(-625.0F));
    }
    // Rule 1: the opening begins in Link's house (cutscene 0xFFF1: Link asleep, the nightmare); it goes to the
    // dream at the castle (Hyrule Field), the Deku Tree and Navi's flight (Kokiri Forest), and back to the house as
    // Navi comes in at its door (cutscene 0xFFF0, the house's other cutscene). Its own rule keeps the camera through wake-up.
    if (cutscene && scene == 52 && index == 0xFFF1U && !gView.Opening) gView.Opening = true, gView.OpeningAway = false;
    if (gView.Opening && scene != 52 && scene >= 0) gView.OpeningAway = true;
    // The first house shot briefly uses 0xFFF0 too. Only the departure for the dream ends its flat presentation.
    const bool theatre = gView.Opening && !gView.OpeningAway && scene == 52 && cutscene &&
                         Fast::Vr::CurrentSettings().FirstPersonCutscenes && Fast::Vr::CurrentSettings().Cinema &&
                         Fast::Vr::CurrentSettings().View == Fast::Vr::ViewMode::FirstPerson;
    if (gIntroTheatre.exchange(theatre) != theatre)
        std::fprintf(stderr, "TRIAEVUM_VR opening theatre %s (scene %d, index 0x%X)\n", theatre ? "on" : "off", scene, index);
    // The ending can revisit scenes with their own camera rules. Keep the override
    // across those scene changes, even when a credits actor appears mid-shot.
    const bool wasEnding = gView.Ending;
    if (cutscene && actors.Ganon2Beaten && gView.EndingAfter < 0 && scene >= 0) gView.EndingAfter = scene;
    if (cutscene && (actors.Credits || (gView.EndingAfter >= 0 && scene >= 0 && scene != gView.EndingAfter)))
        gView.Ending = true;
    // Rule 4: the lair's fight under way
    {
        const float step = std::min(0.25F, std::chrono::duration<float>(now - gView.LairLast).count());
        gView.LairLast = now;
        if (scene != gView.LairScene) {
            gView.LairScene = scene, gView.LairIntroSeconds = 0.0F, gView.LairFought = false, gView.LairPlaySeconds = 0.0F;
        }
        if (CameraBossLair(scene) && !gView.LairFought) {
            const char *begun = nullptr;
            if (cutscene && gView.Running && gView.View == CutsceneView::Camera && gView.Why == kLairIntroduction)
                gView.LairIntroSeconds += step;
            if (!cutscene && actors.BossAlive && (gView.LairPlaySeconds += step) >= 20.0F) begun = "20 s of play with the boss";
            if (!cutscene && gView.LairIntroSeconds >= 5.0F && now - gView.QuietSince > std::chrono::seconds(2))
                begun = "the introduction is over";
            if (begun != nullptr) {
                gView.LairFought = true;
                std::fprintf(stderr, "TRIAEVUM_VR boss lair (scene %d): the fight has begun (%s) - its cutscenes from Link's eyes\n",
                             scene, begun);
            }
        }
    }
    // Tests: TRIAEVUM_VR_TEST_CREDITS_PANEL=<seconds>: the credits' panel from that long after the start, whatever runs
    static const float testCredits = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TEST_CREDITS_PANEL");
        return value != nullptr ? std::strtof(value, nullptr) : -1.0F;
    }();
    static const auto started = now;
    const bool creditsTest = testCredits >= 0.0F && std::chrono::duration<float>(now - started).count() >= testCredits;
    Fast::Vr::SetCreditsPanel((gView.Ending && actors.Credits) || creditsTest);
    if (!cutscene) {
        // (a cutscene handing over to the next keeps its latches: they end after two seconds of play)
        if (now - gView.QuietSince > std::chrono::seconds(2))
            gView.Opening = false, gView.OpeningAway = false, gView.Ending = false, gView.EndingAfter = -1;
        if (gView.Running) {
            gView.Running = false;
            gView.View = CutsceneView::None;
            gCutsceneView.store(CutsceneView::None);
        }
        return;
    }
    gView.QuietSince = now;
    bool hasLink = memory.Read32(game + kPlayPlayerHead, &player) && player != 0U;
    const bool finale = FinaleScene(scene) || gView.Ending;
    if (finale && hasLink) {
        // Match the player identity check in ApplyVrViewSubmission. Some shots
        // have no player, or finish loading him after the script has started.
        uint32_t idWord = 0U;
        hasLink = memory.Read32(player, &idWord) && (idWord & 0xFFFFFFU) == 0x020000U;
    }
    // Keep the camera while the destination command changes the index in
    // the windmill or clears it on the way out of either Kakariko shot.
    if (gView.Running && gView.Scene == scene && csState == 4U) {
        if (scene == 72 && age == kChild && gView.SceneScript == kWindmillStorms) return;
        if (scene == 82 && index == 0U && ((age == kChild && gView.Index == 0xFFF2U) ||
                                         (age == kAdult && gView.Index == 0xFFF3U))) return;
    }
    const uint32_t key = scripted ? index : 0U;
    uint32_t entrance = 0U;
    const bool routed = (age == 0U && (scene == 67 || scene == 81)) ||
                        (index == 0xFFFDU && csState != 0U && AreaIntroSlot(scene) >= 0);
    if (routed) (void)memory.Read32(kSaveContext, &entrance);
    int script = routed && (!scripted || index == 0xFFFDU) ? ActiveSceneScript(memory, game, scene) : -1;
    if (scene == 72 && age == kChild && WindmillStormsActive(memory, game)) script = kWindmillStorms;
    bool decide = !gView.Running || scene != gView.Scene || key != gView.Index || actors.OwlCarrying != gView.OwlCarrying ||
                  script != gView.SceneScript || wasEnding != gView.Ending ||
                  ((scene == 67 || finale) && hasLink != gView.HasLink) || (scene == 67 && actors.Sheik != gView.Sheik);
    // Rule 1 ends with the house's last cutscene: Navi is in (the house's first cutscene also hands over to the
    // dream through index 0xFFF0 for a moment - the opening has not yet been away)
    if (gView.Opening && gView.OpeningAway && scene == 52 && index == 0xFFF0U) {
        gView.Opening = false;
        decide = true;
    }
    if (!decide) return;
    const char *why = "";
    CutsceneView view = DecideCutsceneView(scene, index, age != 0U ? kChild : kAdult, script, entrance, actors, &why);
    if (view == CutsceneView::Eyes && !hasLink) view = CutsceneView::Camera, why = "no Link to stand in";
    if (view != gView.View || !gView.Running || scene == 67 || scene == 99) {
        Fast::Vr::HandSample clock;   // (the fake headset's clock, as its scripted controls')
        const double at = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : -1.0;
        std::fprintf(stderr, "TRIAEVUM_VR cutscene view at %.2f s: scene %d, cutscene 0x%X (state %u): %s - %s\n", at, scene,
                     index, csState, view == CutsceneView::Camera ? "the game's camera" : "Link's eyes", why);
    }
    gView.Running = true, gView.Scene = scene, gView.Index = key, gView.View = view, gView.Why = why;
    gView.OwlCarrying = actors.OwlCarrying;
    gView.Sheik = actors.Sheik;
    gView.SceneScript = script;
    gView.HasLink = hasLink;
    if (scene == 67 || scene == 99 || (scene == 81 && age == 0U))
        std::fprintf(stderr, "TRIAEVUM_VR scene check: scene %d, index 0x%X, age %u, Sheik %d, quest %08X, entrance %04X, QDB %d\n",
                     scene, index, age, int(actors.Sheik), gQuestItems, entrance, script);
    gKeepFirstView.store(view == CutsceneView::Camera && why == kNaviWakesLink);
    gCutsceneView.store(view);
}
// Room-scale (Settings::RoomScale): the head's offset from the recentre (its frame: x right, z
// back, metres) that Link's body has taken up by walking. The game camera's eye stands that far
// back from Link's eyes, so the view does not move twice; what is left is the head's lean.
float gRoomOrigin[2] = {0.0F, 0.0F};
bool gRoomReset = true;             // Link appeared or was moved: the origin is where the head is
uint64_t gRoomRecentres = ~0ULL;
uint64_t gCameraUpdates = 0U;       // the game camera's updates (room-scale moves once per game frame)
Vec3 gLinkEye;                      // Link's eyes as the camera had them (before the room origin)
Vec3 gBodyAnchor;                   // Link's eyes less the room origin (the tracking space's anchor)
bool gLinkEyeValid = false;
constexpr float kEyeAnchorHeight = 10.0F;   // the body point: his position, this far up
constexpr uint32_t kActorWorldPosition = 0x28U;

Vec3 BodyLocal(const float local[3]) {
    // Relative to the recentre, in its heading's frame (x right, y up, z back)
    const float* q = gBody.Centre.Orientation;
    const float inverse[4] = {-q[0], -q[1], -q[2], q[3]};
    float turned[3];
    Fast::Vr::Rotate(inverse, local, turned);
    return {turned[0] * MirrorX(), turned[1], turned[2]};   // Master Quest: its mirror image
}

} // namespace

// The views' billboard matrices (view+0x174: View_Apply's transpose of its look-at rotation, a 3x4
// with no translation). Sprites drawn with them (the sun's glow, the moon, fires, Gossip Stones'
// effects) face the game camera's plane, which in VR keeps Link's heading while the head turns:
// with the head's own axes instead they face your view, as Majora's Mask VR's billboards do. Set
// as the sun and moon are drawn (0x4594E0: the current view, 0x5BE5B8+0xFC, and the game's) and
// as the actors are (Actor_Draw: the game's view, play+0x188)
constexpr uint32_t kDrawSunAndMoon = 0x004594E0U;
Vec3 gCamRight{1.0F, 0.0F, 0.0F}, gCamUp{0.0F, 1.0F, 0.0F}, gCamBack{0.0F, 0.0F, 1.0F};
bool gCamBasisValid = false;

// A view's billboard matrix (view+0x174), if it is one: a rotation with no translation
bool IsBillboard(uint32_t matrix, oot3d::recomp::a32::MemoryBus &memory) {
    float m[12];
    for (int i = 0; i < 12; ++i) {
        uint32_t bits = 0U;
        if (!memory.Read32(matrix + static_cast<uint32_t>(i) * 4U, &bits)) return false;
        m[i] = std::bit_cast<float>(bits);
        if (!std::isfinite(m[i])) return false;
    }
    for (int r = 0; r < 3; ++r) {
        const float length = std::sqrt(m[r * 4] * m[r * 4] + m[r * 4 + 1] * m[r * 4 + 1] + m[r * 4 + 2] * m[r * 4 + 2]);
        if (length < 0.9F || length > 1.1F || std::fabs(m[r * 4 + 3]) > 1.0e-3F) return false;
    }
    return true;
}

// Its columns: a sprite's right, up and back in the world
void WriteBillboard(uint32_t matrix, const Vec3 (&axes)[3], oot3d::recomp::a32::MemoryBus &memory) {
    for (int c = 0; c < 3; ++c) {
        (void)memory.Write32(matrix + static_cast<uint32_t>(0 * 4 + c) * 4U, std::bit_cast<uint32_t>(axes[c].x));
        (void)memory.Write32(matrix + static_cast<uint32_t>(1 * 4 + c) * 4U, std::bit_cast<uint32_t>(axes[c].y));
        (void)memory.Write32(matrix + static_cast<uint32_t>(2 * 4 + c) * 4U, std::bit_cast<uint32_t>(axes[c].z));
    }
}

// The head's right, up and back in the game's world (relative to the recentre, through the game
// camera's basis)
bool HeadWorldAxes(Vec3 (&out)[3]) {
    Fast::Vr::HeadState head;
    if (!Fast::Vr::LatestHead(&head)) return false;
    const Fast::Vr::Pose centre = Fast::Vr::RecenterPose();
    const float inverse[4] = {-centre.Orientation[0], -centre.Orientation[1], -centre.Orientation[2], centre.Orientation[3]};
    const float axes[3][3] = {{1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    for (int c = 0; c < 3; ++c) {
        float turned[3], local[3];
        Fast::Vr::Rotate(head.Head.Orientation, axes[c], turned);
        Fast::Vr::Rotate(inverse, turned, local);   // The head's axis relative to the recentre
        out[c] = gCamRight * (local[0] * MirrorX()) + gCamUp * local[1] + gCamBack * local[2];
    }
    // Master Quest: the head's frame conjugated by the mirror - its right axis the mirror image's
    // negated - so it stays a rotation, the eyes' as the renderer turns them
    if (gMirrored.load()) out[0] = out[0] * -1.0F;
    return true;
}

void FaceBillboard(uint32_t view, oot3d::recomp::a32::MemoryBus &memory) {
    if (view == 0U || !IsBillboard(view + 0x174U, memory)) return;
    Vec3 axes[3];
    if (HeadWorldAxes(axes)) WriteBillboard(view + 0x174U, axes, memory);
}

// The sun's glow and the moon (its three layers): effect sprites at the game view's eye plus their
// offset (play+0x3194 and its opposite, about 3000 units), turned by the current view's billboard
// as they are set (0x2C517C passes view+0x174). Facing the head's plane they would turn and warp as
// the head does; facing the eye from their own direction, with the world's up, they hold still in
// the sky. Entries: sun 0x2CEBD0, moon 0x2CE904 (r1 the eye, r2 the offset, s0 the alpha). Only
// the one in front of the head is set: they are opposite each other, so the other is out of sight.
constexpr uint32_t kDrawSunSprite = 0x002CEBD0U;
constexpr uint32_t kDrawMoonSprite = 0x002CE904U;
// And at DrawSunAndMoon's end, 0x4596A4, the view's billboard faces the head again for what is
// drawn after
constexpr uint32_t kDrawSunAndMoonEnd = 0x004596A4U;
// Trace (TRIAEVUM_VR_SUN_TRACE): the effect's set call at 0x2C51E4 (r4 the effect; its vtable's
// third entry takes the view's matrices)
constexpr uint32_t kEffectSetWithView = 0x002C51E4U;

void FaceSkySprite(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    Vec3 offset;
    if (!ReadVec(memory, state.r[2], &offset)) return;
    const float distance = Length(offset);
    const float alpha = std::bit_cast<float>(state.vfp[0]);
    if (!(distance > 1.0F) || !(alpha > 0.0F)) return;
    Vec3 head[3];
    if (!HeadWorldAxes(head)) return;
    const Vec3 toward = offset * (1.0F / distance);   // From the eye to the sprite
    const bool inFront = Dot(toward, head[2]) < 0.0F;
    uint32_t current = 0U;
    const bool haveView = memory.Read32(0x005BE5B8U + 0xFCU, &current) && current != 0U &&
                          IsBillboard(current + 0x174U, memory);
    if (static const bool trace = std::getenv("TRIAEVUM_VR_SUN_TRACE") != nullptr; trace) {
        static auto lastTrace = std::chrono::steady_clock::time_point{};
        const auto now = std::chrono::steady_clock::now();
        if (now - lastTrace >= std::chrono::milliseconds(500)) {
            lastTrace = now;
            uint32_t play = 0U;
            (void)memory.Read32(0x005043E0U, &play);
            std::fprintf(stderr,
                         "TRIAEVUM_VR sky: %s alpha %.2f toward %.2f %.2f %.2f (%.0f units), %s the head, view 0x%08X%s%s\n",
                         pc == kDrawSunSprite ? "sun" : "moon", alpha, toward.x, toward.y, toward.z, distance,
                         inFront ? "in front of" : "behind", current, current == play + 0x188U ? " (the game's)" : "",
                         haveView ? "" : " (no billboard)");
        }
    }
    if (!inFront || !haveView) return;
    Vec3 axes[3];
    axes[2] = toward * -1.0F;
    Vec3 up = Vec3{0.0F, 1.0F, 0.0F} - axes[2] * axes[2].y;
    if (Length(up) < 1.0e-3F) up = head[1] - axes[2] * Dot(head[1], axes[2]);   // Straight overhead
    if (!(Length(up) > 1.0e-3F)) return;
    axes[1] = up * (1.0F / Length(up));
    axes[0] = Cross(axes[1], axes[2]);
    WriteBillboard(current + 0x174U, axes, memory);
}

void ApplyVrBillboards(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    if (!Fast::Vr::Running() || Fast::Vr::GameCinema() || !gCamBasisValid || Fast::Vr::CurrentSettings().GameCameraHead)
        return;
    uint32_t play = 0U;
    if (!memory.Read32(0x005043E0U, &play) || play == 0U) return;
    if (pc == kDrawSunSprite || pc == kDrawMoonSprite) {
        FaceSkySprite(pc, state, memory);
        return;
    }
    if (pc == kEffectSetWithView) {
        uint32_t vtable = 0U, set = 0U;
        static std::vector<uint32_t> seen;
        if (memory.Read32(state.r[4], &vtable) && memory.Read32(vtable + 8U, &set) &&
            std::find(seen.begin(), seen.end(), set) == seen.end()) {
            seen.push_back(set);
            std::fprintf(stderr, "TRIAEVUM_VR sky: an effect's set 0x%08X (vtable 0x%08X)\n", set, vtable);
        }
        return;
    }
    if (pc == kDrawSunAndMoon || pc == kDrawSunAndMoonEnd) {
        static const bool sunTrace = std::getenv("TRIAEVUM_VR_SUN_TRACE") != nullptr;
        if (pc == kDrawSunAndMoon && sunTrace) {
            static auto lastTrace = std::chrono::steady_clock::time_point{};
            const auto traceNow = std::chrono::steady_clock::now();
            if (traceNow - lastTrace >= std::chrono::seconds(2)) {
                lastTrace = traceNow;
                float sun[3] = {};
                for (int i = 0; i < 3; ++i) {
                    uint32_t bits = 0U;
                    (void)memory.Read32(play + 0x3194U + static_cast<uint32_t>(i) * 4U, &bits);
                    sun[i] = std::bit_cast<float>(bits);
                }
                uint16_t dayTime = 0U;
                (void)memory.Read16(0x00587958U + 0x0CU, &dayTime);
                std::fprintf(stderr, "TRIAEVUM_VR sun: play+0x3194 %.1f %.1f %.1f, day time 0x%04X\n", sun[0], sun[1],
                             sun[2], dayTime);
            }
        }
        uint32_t current = 0U;
        if (memory.Read32(0x005BE5B8U + 0xFCU, &current) && current != play + 0x188U) FaceBillboard(current, memory);
        FaceBillboard(play + 0x188U, memory);
        static bool reported = false;
        if (!reported) reported = true, std::fprintf(stderr, "TRIAEVUM_VR billboards face the head (the sun and moon)\n");
        return;
    }
    // Actor_Draw: once a frame is enough (the first actor drawn), the matrix is the game view's
    static auto last = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::milliseconds(8)) return;
    last = now;
    (void)state;
    FaceBillboard(play + 0x188U, memory);
}
void ApplyVrSongVortex(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    if (!Fast::Vr::Running() || !gFirstPerson.load()) return;
    static const float scale = [] {
        const char *value = std::getenv("TRIAEVUM_VR_VORTEX_SCALE");
        const float given = value != nullptr ? std::strtof(value, nullptr) : 1.8F;
        return given >= 0.5F && given <= 8.0F ? given : 1.8F;
    }();
    const uint32_t matrix = state.r[13] + (pc == kOceffWipeSetMatrix ? 0x10U : 0x14U);
    // The game puts it at its own camera's eye with that camera's turn - in first person not where the
    // player looks from (Zelda's Lullaby's vortex would be a small ball over the Market's fountain).
    // Built again about the headset: at the eye, turned as the head, as far ahead as the game has it
    // from its camera (about 133 units), a tenth the model's size and widened.
    float m[12];
    Fast::Vr::HeadState head;
    if (!gBody.Valid || !Fast::Vr::LatestHead(&head)) return;
    for (uint32_t index = 0; index < 12U; ++index) {
        uint32_t bits = 0U;
        if (!memory.Read32(matrix + index * 4U, &bits)) return;
        m[index] = std::bit_cast<float>(bits);
    }
    const float localAxes[3][3] = {{1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    float axes[3][3];
    for (int axis = 0; axis < 3; ++axis) {
        float turned[3];
        Fast::Vr::Rotate(head.Head.Orientation, localAxes[axis], turned);
        if (!VrTrackingDirectionToWorld(turned, axes[axis])) return;
    }
    // Master Quest: the eyes' frame, conjugated by the mirror - HeadWorldAxes
    if (gMirrored.load())
        for (float &value : axes[0]) value = -value;
    float ahead = 133.0F;
    if (gGameEyeValid) {
        const Vec3 from{m[3] - gGameEye.x, m[7] - gGameEye.y, m[11] - gGameEye.z};
        const float length = Length(from);
        if (length > 20.0F && length < 400.0F) ahead = length;
    }
    // A little nearer than the game has it, and wider, so its edges stay out of the corners of the eyes
    ahead *= 0.85F;
    const float sizes[3] = {0.1F * scale, 0.1F * scale, 0.1F};
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) m[row * 4 + column] = axes[column][row] * sizes[column];
    }
    float eyeAt[3];
    if (!VrTrackingPointToWorld(head.Head.Position, eyeAt)) return;
    m[3] = eyeAt[0] - axes[2][0] * ahead, m[7] = eyeAt[1] - axes[2][1] * ahead, m[11] = eyeAt[2] - axes[2][2] * ahead;
    for (uint32_t index = 0; index < 12U; ++index) (void)memory.Write32(matrix + index * 4U, std::bit_cast<uint32_t>(m[index]));
    static auto last = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - last > std::chrono::seconds(2))
        std::fprintf(stderr, "TRIAEVUM_VR a song's vortex widened %.1f times (its draw at 0x%08X)\n", scale, pc);
    last = now;
}

namespace {
std::atomic<bool> gGazeView{false};
}

bool VrGazeViewApplied() { return gGazeView.load(); }

// Nayru's Love's diamond as its time runs out. The game counts the save's timer in its own frames, scaled by the
// frame divisor (Read16(Read32(0x51B2F4) + 0x110): 20 Hz frames = timer x divisor / 3); from 1100 of them it alternates
// the diamond's alpha between 255 and 127 every 20 Hz frame (10 flashes a second), and from 1180 it fades it out,
// halved every other frame, until 1200 ends it. Here the alpha is a smooth pulse instead, kNayrusPulseHz a second
// between full and kNayrusPulseLow of the game's level - its fade in the last second kept. The timer, the effect and
// its end are the game's.
// Tests: TRIAEVUM_VR_NAYRU_TRACE=1 - the timer and alpha logged as they change
namespace {
constexpr float kNayrusPulseHz = 3.0F;
constexpr float kNayrusPulseLow = 0.45F;
} // namespace

void ApplyVrNayrusLovePulse(oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    const uint32_t actor = state.r[4];
    const auto timer = static_cast<int32_t>(static_cast<int16_t>(state.r[5] & 0xFFFFU));
    uint32_t rates = 0U;
    uint16_t divisor = 2U;
    if (actor == 0U || !memory.Read32(0x0051B2F4U, &rates) || rates == 0U || !memory.Read16(rates + 0x110U, &divisor) ||
        divisor == 0U)
        return;
    const float frames20 = static_cast<float>(timer) * static_cast<float>(divisor) / 3.0F;
    if (frames20 < 1100.0F || frames20 >= 1200.0F) return;
    // The game's level: full, then its fade over the last second (13 a 20 Hz frame from 1180)
    const float level = frames20 < 1180.0F ? 255.0F : std::max(0.0F, 255.0F - 13.0F * (frames20 - 1180.0F));
    const float seconds = (frames20 - 1100.0F) / 20.0F;
    const float wave = 0.5F + 0.5F * std::cos(2.0F * 3.14159265F * kNayrusPulseHz * seconds);
    const float alpha = level * (kNayrusPulseLow + (1.0F - kNayrusPulseLow) * wave);
    const auto value = static_cast<uint8_t>(std::clamp(alpha + 0.5F, 0.0F, 255.0F));
    uint8_t before = 0U;
    (void)memory.Read8(actor + 0x1A6U, &before);
    (void)memory.Write8(actor + 0x1A6U, value);
    static const bool trace = std::getenv("TRIAEVUM_VR_NAYRU_TRACE") != nullptr;
    if (trace) std::fprintf(stderr, "TRIAEVUM_VR nayru's love: timer %d (%.1f of 1200), the game's alpha %u -> %u\n", timer, frames20, before, value);
}

void ApplyVrGazeView(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    if (pc != kPlayViewProjectionReady) return;
    // TRIAEVUM_VR_GAZE_VIEW=0: the game's own (Link's heading)
    static const bool enabled = [] {
        const char *value = std::getenv("TRIAEVUM_VR_GAZE_VIEW");
        return value == nullptr || value[0] != '0';
    }();
    // The game's camera keeps Link's heading (the renderer turns every draw by the head), so the matrix the
    // title tests its view with looks where his body faces: an enemy the head turns to is drawn (VR's wide
    // visibility) but outside that matrix's volume - never "in view", so the title does not run it, and it
    // stays frozen until the stick turns the body to it. The matrix is projection x view;
    // its view part is turned about the eye from the camera's axes to the head's (each row's direction by
    // Q, camera axis j -> head axis j; the row's offset so the eye stays where it is). The projection in it
    // is the widened one (vr.cfg cull_widening), so "in view" is about 74 degrees round the gaze.
    const uint32_t play = state.r[4], matrix = state.r[8];
    Vec3 headAxes[3];
    bool applied = false;
    if (enabled && Fast::Vr::Running() && !Fast::Vr::GameCinema() && gCamBasisValid &&
        !Fast::Vr::CurrentSettings().GameCameraHead && play != 0U && matrix == play + 0x5BB4U &&
        HeadWorldAxes(headAxes)) {
        // The renderer conjugates the head rotation by the Master Quest mirror.
        // Use the same axes for visibility, including the sign of yaw and roll.
        const Vec3 camera[3] = {gCamRight, gCamUp, gCamBack};
        float m[16];
        Vec3 eye;
        bool ok = ReadVec(memory, play + kPlayViewOffset + 0x30U, &eye);
        for (uint32_t index = 0; ok && index < 16U; ++index) {
            uint32_t bits = 0U;
            ok = memory.Read32(matrix + index * 4U, &bits);
            m[index] = std::bit_cast<float>(bits);
            ok = ok && std::isfinite(m[index]);
        }
        for (int axis = 0; axis < 3; ++axis)
            ok = ok && std::isfinite(headAxes[axis].x) && std::isfinite(headAxes[axis].y) && std::isfinite(headAxes[axis].z);
        if (ok) {
            for (int row = 0; row < 4; ++row) {
                const Vec3 old{m[row * 4], m[row * 4 + 1], m[row * 4 + 2]};
                const Vec3 turned = headAxes[0] * Dot(camera[0], old) + headAxes[1] * Dot(camera[1], old) +
                                    headAxes[2] * Dot(camera[2], old);
                m[row * 4] = turned.x, m[row * 4 + 1] = turned.y, m[row * 4 + 2] = turned.z;
                m[row * 4 + 3] += Dot(old, eye) - Dot(turned, eye);
            }
            for (uint32_t index = 0; ok && index < 16U; ++index)
                ok = memory.Write32(matrix + index * 4U, std::bit_cast<uint32_t>(m[index]));
            applied = ok;
            // TRIAEVUM_VR_GAZE_TRACE=1: where the head looks from the game camera's heading, once a second
            static const bool trace = std::getenv("TRIAEVUM_VR_GAZE_TRACE") != nullptr;
            static auto nextTrace = std::chrono::steady_clock::time_point{};
            const auto now = std::chrono::steady_clock::now();
            if (trace && now >= nextTrace) {
                nextTrace = now + std::chrono::seconds(1);
                const Vec3 forward = headAxes[2] * -1.0F;
                std::fprintf(stderr, "TRIAEVUM_VR gaze view: culling %.0f degrees left of camera, %.0f up (mirror %d)\n",
                             std::atan2(-Dot(camera[0], forward), -Dot(camera[2], forward)) * 180.0F / kPi,
                             std::asin(std::clamp(Dot(camera[1], forward), -1.0F, 1.0F)) * 180.0F / kPi, int(gMirrored.load()));
            }
        }
    }
    if (applied != gGazeView.exchange(applied))
        std::fprintf(stderr, "TRIAEVUM_VR gaze view %s\n",
                     applied ? "on: the game tests its view by where the head looks" : "off: the game's own camera");
}

// Light Arrow reaction in the tower. Set either switch to 0 to compare
// with the original draw path. Both options leave the simulation untouched.
static bool GanonDrawOption(const char *key) {
    const char *value = std::getenv(key);
    return !(value && value[0] == '0' && value[1] == '\0');
}

void ApplyVrGanonTrail(oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    const uint32_t child = state.r[5];
    uint32_t index = state.r[4];
    if (index == 0U || index > 23U || !child || state.r[7] != child + 0xA00U ||
        !Fast::Vr::Running() || Fast::Vr::GameCinema())
        return;

    // Most visible points need no intervention. Check the ring before doing
    // the more expensive scene and actor checks. No guest writes on this path.
    uint16_t head = 0U;
    if (!memory.Read16(child + 0xAD2U, &head) || head >= 24U) return;
    const auto readY = [&](uint32_t i, uint32_t &y) {
        const uint32_t slot = (uint32_t(head) + 24U - i) % 24U;
        return memory.Read32(child + 0xC24U + 12U * slot, &y);
    };
    constexpr uint32_t parked = 0x459C4000U;   // Exactly 5000.0f
    uint32_t y = 0U;
    if (!readY(index, y) || y != parked) return;

    uint32_t play = 0U, boss = 0U, parent = 0U, update = 0U, draw = 0U, action = 0U;
    uint16_t id = 0U, param = 0U;
    if (!memory.Read32(0x005043E0U, &play) || !play || state.r[6] != play || VrCurrentScene(memory) != 25 ||
        !memory.Read16(child, &id) || id != 0xE8U ||
        !memory.Read16(child + 0x1CU, &param) || param < 200U || param > 209U ||
        !memory.Read32(child + 0x13CU, &update) || update != 0x00170338U ||
        !memory.Read32(child + 0x140U, &draw) || draw != 0x001700C0U ||
        !memory.Read32(0x00514FACU, &boss) || !boss || !memory.Read32(child + 0x124U, &parent) || parent != boss ||
        !memory.Read32(boss + 0x13CU, &update) || update != 0x00242A94U ||
        !memory.Read32(boss + 0xAC0U, &action) || action != 0x0010C160U)
        return;

    // EU 170104..170308 traverses history from 23 to 0. The native game
    // parks unused points at Y=5000 on spawn and after convergence. Change
    // only this draw index. Keep the final iteration, including its decrement,
    // and leave model setup, simulation, damage and random numbers alone.
    while (--index > 0U) {
        if (!readY(index, y)) return;
        if (y != parked) break;
    }
    if (index != state.r[4]) {
        static bool reported = false;
        if (!reported) {
            reported = true;
            std::fprintf(stderr, "TRIAEVUM_VR Ganondorf: skipping parked Light Arrow trail samples, full visible trails\n");
        }
        state.r[4] = index;
    }
}

// During the grounded Light Arrow reaction the additive gold overlay draws
// fourteen overlapping sprites. Keep the even body points, including the final
// iteration. The branch for Link and the randomised flash use different paths.
void ApplyVrGanonGlow(oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    const uint32_t actor = state.r[5], point = state.r[8];
    if (!(point & 1U) || point >= 14U || !actor || state.r[9] != actor + 0xC00U ||
        !Fast::Vr::Running() || Fast::Vr::GameCinema())
        return;
    uint32_t play = 0U, boss = 0U, update = 0U, action = 0U;
    uint16_t id = 0U, stage = 0U, life = 0U, playerEffect = 0U;
    uint8_t gold = 0U;
    if (!memory.Read32(0x005043E0U, &play) || !play || state.r[6] != play || VrCurrentScene(memory) != 25 ||
        !memory.Read32(0x00514FACU, &boss) || actor != boss || !memory.Read16(boss, &id) || id != 0xE8U ||
        !memory.Read32(boss + 0x13CU, &update) || update != 0x00242A94U ||
        !memory.Read32(boss + 0xAC0U, &action) || action != 0x0010C160U ||
        !memory.Read16(boss + 0xAEEU, &stage) || (stage != 3U && stage != 4U) ||
        !memory.Read16(boss + 0xC1CU, &playerEffect) || playerEffect != 0U ||
        !memory.Read16(boss + 0xC1AU, &life) || life == 0U ||
        !memory.Read8(boss + 0xC18U, &gold) || gold != 1U)
        return;
    static bool reported = false;
    if (!reported) {
        reported = true;
        std::fprintf(stderr, "TRIAEVUM_VR Ganondorf: seven gold glow layers during grounded vulnerability\n");
    }
    state.r[8] = point + 1U;
}

std::vector<uint32_t> VrBlockEntryHooks() {
    if (!Fast::Vr::Requested()) return {};
    std::vector<uint32_t> hooks{kVrPlayInitialize, kVrTimedTorchUpdate, kVrMorphaCoreUpdate, kVrSystemDataLoad, kVrQuestAvailable,
                                0x0023E11CU, kRendererViewStateSetBasis, kPlayerPostLimbDraw, kEnArrowDraw, kEnArrowShoot,
                                kActorSetProjectileSpeed, kEnBoomInit, kCameraCheckValidMode, kEnBomUpdate,
                                kEnBomChuUpdate, kEnBombfUpdate, kEnIshiUpdate, kObjTsuboUpdate, kObjKibakoUpdate,
                                kEnKusaUpdate, kEnNiwUpdate, kDrawSunAndMoon, kDrawSunSprite, kDrawMoonSprite,
                                kDrawSunAndMoonEnd, kIdleCriticalReturn, kMirrorShieldTestReturn, kWalkSpeedCapRead,
                                kWalkSpeedStepReturn, kWalkSpeedStepReturnB, kRollChoiceReturn, kRollChoiceReturnB,
                                kReticleTestReturn, kActorDraw, kSageMedallionMatrixReady, kAttackCheckCall, kAttackCheckReturn,
                                kTwinrovaActionCall, kTwinrovaActionReturn,
                                kSceneCommandSkyboxSettings, kSceneCommandSkyboxDisables, kPlayerExitTransitionSet, kSceneCommandCollision, kSceneCommandExitList,
                                kOceffWipeSetMatrix,
                                kOceffWipe2SetMatrix, kOceffWipe3SetMatrix, kOceffWipe4SetMatrix};
    if (std::getenv("TRIAEVUM_VR_SUN_TRACE") != nullptr) hooks.push_back(kEffectSetWithView);
    hooks.insert(hooks.end(), {kKnightUpdate, kKnightMoved, kKnightQuad, kKnightTrail,
                               kKnightHit, kKnightDamage, kKnightSweepStep});
    // Register before file selection. The two hurt callbacks check the active file's option.
    hooks.insert(hooks.end(), {kStalfosHurt7, kStalfosHurt8});
    // The sisters' beam code: logged in the fight only
    hooks.insert(hooks.end(), {kTwinrovaBeamChoice, kTwinrovaBeamReflect, kTwBeamActive, kTwBeamGuard, kTwBeamFacing,
                               kTwBeamNear, kTwBeamReflected, kTwBeamBlocked, kTwBeamCharge, kTwBeamTimer, kTwBeamLocal,
                               kTwReflectButton, kTwReflectButtonAfter});
    // The held-item-in-use test: the bow or slingshot from over the shoulder kept out with no button
    hooks.insert(hooks.end(), {kItemInUseB, kItemInUseY, kItemInUseX, kItemInUseI, kItemInUseII});
    hooks.push_back(kGohmaLookTest);   // Gohma's "look up at me": the headset's gaze
    hooks.push_back(kShutterDrawCsReturn);   // Sliding doors always drawn: not culled on the body's heading
    hooks.push_back(kSwordContactConfirmed);
    hooks.push_back(kSwordDamageResolved);
    hooks.push_back(kPlayerActionReturn);    // The sword's charge kept on Link each update: its glow and hum
    // Ganondorf's floor tiles and their sides by a broken one all drawn: not culled on the game view's depth
    hooks.insert(hooks.end(), {kGanonTileDepthTest, kGanonTileNext, kGanonTileSideDepthTest, kGanonTileSideNext});
    if (std::getenv("TRIAEVUM_VR_ROOM_TRACE") != nullptr) hooks.insert(hooks.end(), {kGanonTilePassed, kGanonTileSidePassed});
    if (GanonDrawOption("TRIAEVUM_VR_GANON_TRAIL")) hooks.push_back(kGanonTrailSegment);
    if (GanonDrawOption("TRIAEVUM_VR_GANON_GLOW")) hooks.push_back(kGanonGlowPoint);
    hooks.push_back(kPlayViewProjectionReady);   // The game's view tests by where the head looks
#ifndef __ANDROID__
    hooks.push_back(kStallCrowdUpdate);   // The Market stalls' sellers, each where he belongs
#endif
    if constexpr (Randomizer::Enabled)
        hooks.insert(hooks.end(), {Randomizer::HealthChange, Randomizer::ActorSpawn,
                                   Randomizer::OfferItem, Randomizer::OfferTaken});
    if constexpr (Randomizer::Enabled) {
        using Randomizer::Handover;
        hooks.insert(hooks.end(), std::begin(Randomizer::Gates::Hooks), std::end(Randomizer::Gates::Hooks));
        hooks.insert(hooks.end(), {Randomizer::Passage::PlayUpdate, Randomizer::Passage::Loaded});
        hooks.insert(hooks.end(), {Handover::TakeItem, Handover::LoadMessage, Handover::ReadMessage, Handover::MessageRead, Handover::DropItem, Randomizer::Timesavers::CuccosCounted});
        hooks.insert(hooks.end(), std::begin(Handover::ActorRuns), std::end(Handover::ActorRuns));
        hooks.insert(hooks.end(), std::begin(Handover::ActorRan), std::end(Handover::ActorRan));
        hooks.insert(hooks.end(), std::begin(Handover::ActorWaits), std::end(Handover::ActorWaits));
        hooks.insert(hooks.end(), {Handover::ItemSlot, Handover::ItemModel});
        hooks.insert(hooks.end(), std::begin(Handover::LoadUndoes), std::end(Handover::LoadUndoes));
    }
    hooks.push_back(kGreatFairyLimb);
    hooks.push_back(kVrParticleSpawn);
    hooks.push_back(kNayrusLoveAlphaSet);        // Nayru's Love's strobe as it runs out made a slow pulse
    // Probes: whether the sword's hooks fire in the collision pass - counted only, oot3d_vr_combat.h
    if (std::getenv("TRIAEVUM_VR_SWORD_HOOK_PROBE") != nullptr)
        hooks.insert(hooks.end(), {kSwordProbeAttackLoop, kSwordProbeQuadVsSpheres, kSwordProbeQuadVsCylinder,
                                   kSwordProbeQuadVsTris, kSwordProbeQuadVsQuad});
    // Flames and the like turned to your eyes, not the game camera's heading: ApplyVrCamYawSprite
    const auto sprites = VrCamYawSpriteHooks();
    hooks.insert(hooks.end(), sprites.begin(), sprites.end());
    // Lightning bolts turned to your eyes, upright: ApplyVrLightningBolt
    const auto bolts = VrLightningBoltHooks();
    hooks.insert(hooks.end(), bolts.begin(), bolts.end());
    // Enemies kept running all round: Actor_UpdateAll's test of each actor, oot3d_native_a32_actor_visibility.h
    hooks.push_back(Oot3dNativeGame::kActorUpdateGate);
    // TRIAEVUM_VR_WOOD_TRACE=1: the bushes and trees that leave, and why - oot3d_native_a32_actor_visibility.h
    if (std::getenv("TRIAEVUM_VR_WOOD_TRACE") != nullptr) hooks.push_back(Oot3dNativeGame::kActorKillTrace);
    const auto audit = VrPatchAuditHooks();
    hooks.insert(hooks.end(), audit.begin(), audit.end());
    return hooks;
}

namespace {
// The actor Link holds a lock on, as the game itself tests it (its camera at 0x252E88, its reticle at 0x461844): his
// focus actor (player+0x16F8) with its hold timer (player+0x1700) at 8 or more, not in a conversation (stateFlags1
// 0x20000040, his actor flag 0x100: the same pointer holds whom he talks to). Its focus point (+0x3C, where the
// game's lock-on arrow points), or its position should that be unset. Read only, no call into the game.
bool LockOnTargetPoint(oot3d::recomp::a32::MemoryBus &memory, uint32_t player, uint32_t *actorOut, uint16_t *idOut,
                       uint8_t *categoryOut, Vec3 *point) {
    uint32_t focus = 0U, timer = 0U, flags1 = 0U, linkFlags = 0U, idWord = 0U;
    if (!memory.Read32(player + 0x16F8U, &focus) || focus == 0U || focus == player ||
        !memory.Read32(player + 0x1700U, &timer) || static_cast<int32_t>(timer) < 8 ||
        !memory.Read32(player + 0x1710U, &flags1) || (flags1 & 0x20000040U) != 0U ||
        !memory.Read32(player + 4U, &linkFlags) || (linkFlags & 0x100U) != 0U || !memory.Read32(focus, &idWord))
        return false;
    // Only targets with the hostile flag (0x4) change the view. This is the yellow lock-on arrow.
    // Points of interest, people and signs leave the view unchanged.
    uint32_t targetFlags = 0U;
    if (!memory.Read32(focus + 4U, &targetFlags) || (targetFlags & 0x4U) == 0U) return false;
    Vec3 at;
    if (!ReadVec(memory, focus + kActorFocusPosition, &at) || (at.x == 0.0F && at.y == 0.0F && at.z == 0.0F)) {
        if (!ReadVec(memory, focus + kActorWorldPosition, &at)) return false;
    }
    *actorOut = focus;
    *idOut = static_cast<uint16_t>(idWord & 0xFFFFU);
    *categoryOut = static_cast<uint8_t>((idWord >> 16U) & 0xFFU);
    *point = at;
    return true;
}

// Enemy follow turns only the virtual body. Head pose, hands, height and horizon stay tracked.
// All angles are in game space. Follow only the part of the turn the player has not made.
constexpr float kLockDegree = kPi / 180.0F;
struct LockTurn {
    uint32_t Actor = 0U;
    int Mode = 0;
    float Rate = 0.0F;
    float ManualPause = 0.0F;
    bool Behind = false;
    std::chrono::steady_clock::time_point Last{};
};
LockTurn gLockTurn;

float FollowEnemyYaw(LockTurn &turn, int mode, uint32_t enemy, float distance, float bodyError,
                     float headTurn, float dt, bool manual, bool blocked) {
    // Drop all momentum on an interruption, target switch or hitch. Do not catch up lost time.
    if (manual) turn.ManualPause = 0.45F;
    else turn.ManualPause = std::max(0.0F, turn.ManualPause - dt);
    if (blocked || turn.ManualPause > 0.0F || dt <= 0.0F || dt > 0.1F ||
        !std::isfinite(distance) || !std::isfinite(bodyError) || !std::isfinite(headTurn) ||
        distance <= 20.0F || (mode != 1 && mode != 2)) enemy = 0U;
    if (!enemy || turn.Actor != enemy || turn.Mode != mode) {
        turn.Actor = enemy;
        turn.Mode = mode;
        turn.Rate = 0.0F;
        turn.Behind = false;
        if (!enemy) return 0.0F;
    }
    const bool tight = mode == 2;
    const float offset = std::fabs(bodyError);
    if (!tight) {
        // Gentle waits for the enemy to return clearly in front after a close pass.
        turn.Behind = offset >= (turn.Behind ? 70.0F : 90.0F) * kLockDegree;
        if (turn.Behind) return turn.Rate = 0.0F;
    } else if (offset > 165.0F * kLockDegree && turn.Rate * bodyError < 0.0F) {
        // Keep one direction through the +/-180 degree seam instead of oscillating.
        bodyError = std::copysign(2.0F * kPi - offset, turn.Rate);
    }
    const float remaining = std::max(0.0F, std::fabs(bodyError) -
        std::max(0.0F, headTurn * std::copysign(1.0F, bodyError)) - (tight ? 3.0F : 12.0F) * kLockDegree);
    const float speed = (tight ? 110.0F : 45.0F) * kLockDegree;
    const float accel = (tight ? 330.0F : 135.0F) * kLockDegree;
    // Start braking before reaching the central zone. Fade out a noisy, nearly overhead bearing.
    dt = std::min(dt, 0.05F);
    const float proximityScale = std::clamp((distance - 20.0F) / 30.0F, 0.0F, 1.0F);
    const float desired = std::copysign(proximityScale * std::min({speed, remaining * (tight ? 6.0F : 4.0F),
                                            std::sqrt(1.6F * accel * remaining)}), bodyError);
    turn.Rate += std::clamp(desired - turn.Rate, -accel * dt, accel * dt);
    return turn.Rate * dt;
}

// The Temple's first meeting, last stationary shot only. The script stops on command
// 3/12 at 1550, well before the header's end. Its native state 3 then eases +22B4
// down to zero (EUR 0x287E38) while Link is still locked. Never extend either phase.
struct TempleReturn {
    Vec3 Slide{};
    float Darkness = 0.0F;
    bool Eyes = false;
};

TempleReturn TempleReturnStep(oot3d::recomp::a32::MemoryBus &memory, uint32_t play, bool eligible, Vec3 eye) {
    static uint16_t previous = 0;
    const auto cancel = [] { previous = 0; return TempleReturn{}; };
    uint8_t state = 0, room = 0, exit = 0;
    uint16_t frame = 0;
    uint32_t age = 0, player = 0, flags = 0, draw = 0, message = 0, end = 0;
    Vec3 focus, feet;
    if (!eligible || !Fast::Vr::SmoothTransitions() || VrCurrentScene(memory) != 67 ||
        !memory.Read8(play + kPlayCutsceneState, &state) || (state != 2 && state != 3) ||
        !memory.Read16(play + 0x22B8U, &frame) || frame < 1520 || frame > 1550 ||
        !memory.Read32(play + 0x22B0U, &end) || end != 3373 ||
        !memory.Read32(kSaveLinkAgeAddress, &age) || age != 0 || ActiveSceneScript(memory, play, 67) != 1 ||
        !memory.Read8(play + OOT3D_CURRENT_ROOM_PLAY_OFFSET, &room) || room != 0 ||
        !memory.Read8(play + 0x5C2DU, &exit) || exit != 0 ||
        !memory.Read32(0x005C1878U + 0xF38U, &message) || message != 0 ||
        !memory.Read32(play + kPlayPlayerHead, &player) || !player ||
        !memory.Read32(player + kActorDrawFunction, &draw) || !draw ||
        !memory.Read32(player + kPlayerStateFlags1, &flags) || flags != 0x20000000U ||
        !ReadVec(memory, player + kActorWorldPosition, &feet) ||
        !ReadVec(memory, player + kActorFocusPosition, &focus) ||
        Length(feet - Vec3{0, 40, 213}) > 3.0F || Length(focus - Vec3{3, 98, 203}) > 6.0F ||
        (frame != 1520 && (frame < previous || frame > previous + 2)))
        return cancel();

    const auto ease = [](float t) {
        t = std::clamp(t, 0.0F, 1.0F);
        return t * t * (3.0F - 2.0F * t);
    };
    if (state == 2) {
        if (!gCutscene.Active || frame >= 1550 || Length(eye - Vec3{-50, 88, 275}) > 2.0F)
            return cancel();
        previous = frame;
        // At most 13 units, leaving over 60 units between the camera and the model.
        return {(focus - eye) * (0.13F * ease((frame - 1520) / 29.0F)), ease((frame - 1538) / 11.0F), false};
    }
    uint32_t bits = 0;
    if (frame != 1550 || !memory.Read32(play + 0x22B4U, &bits)) return cancel();
    const float fade = std::bit_cast<float>(bits);
    if (!(fade >= 0.0F && fade <= 1.001F)) return cancel();
    previous = frame;
    return {{}, ease((fade - 0.1F) / 0.9F), true};
}
} // namespace

void ApplyVrViewSubmission(uint32_t pc, oot3d::recomp::a32::GuestState &state,
                           oot3d::recomp::a32::MemoryBus &memory) {
    if (pc == kDrawSunAndMoon || pc == kDrawSunSprite || pc == kDrawMoonSprite || pc == kDrawSunAndMoonEnd ||
        pc == kEffectSetWithView) {
        ApplyVrBillboards(pc, state, memory);
        return;
    }
    if (pc != kRendererViewStateSetBasis || state.r[14] != kCameraUpdateViewSubmitReturn ||
        !Fast::Vr::Running())
        return;
    // The cinema: the game's own camera, untouched (its look-at distance is the 3D's screen
    // plane); no first person
    static bool returning = false;
    if (returning) {
        Fast::Vr::SetViewDarkness(gUnder.Darkness);
        returning = false;
    }
    if (Fast::Vr::GameCinema()) {
        Vec3 cinemaEye, cinemaAt;
        if (ReadVec(memory, state.r[1], &cinemaEye) && ReadVec(memory, state.r[2], &cinemaAt)) {
            Fast::Vr::NoteCinemaFocus(Length(cinemaAt - cinemaEye));
            static const bool trace = std::getenv("TRIAEVUM_VR_CINEMA_TRACE") != nullptr;
            static unsigned traced = 0U;
            if (trace && (traced++ % 30U) == 0U)
                std::fprintf(stderr, "TRIAEVUM_VR cinema focus %.0f units\n", Length(cinemaAt - cinemaEye));
        }
        if (gFirstPerson.exchange(false)) {
            std::fprintf(stderr, "TRIAEVUM_VR first person off (the cinema)\n");
            gBodyPlayer = 0U;
        }
        ResetCutsceneCamera();
        Fast::Vr::SetPlayerModelHidden(false);
        Fast::Vr::SetPlayerHandsHidden(false);
        return;
    }
    Fast::Vr::HeadState head;
    if (!Fast::Vr::LatestHead(&head)) return;
    Vec3 eye, at, up;
    if (!ReadVec(memory, state.r[1], &eye) || !ReadVec(memory, state.r[2], &at) ||
        !ReadVec(memory, state.r[3], &up))
        return;
    gGameEye = eye;
    gGameEyeValid = true;
    const Vec3 toward = at - eye;
    float distance = Length(toward);
    if (!(distance > 1.0e-4F)) return;
    Vec3 forward = toward * (1.0F / distance);
    const auto &settings = Fast::Vr::CurrentSettings();
    // The game's own camera direction: its player input is relative to it
    Vec3 gameForward = forward;

    // First person: the eye at Link's head, looking along the body's heading (the right stick
    // turns it); it follows his facing when he appears or is moved far (a door, a warp)
    bool firstPerson = false;
    bool cutsceneCamera = false;
    TempleReturn handoff;
    bool eyesCutscene = false;   // a cutscene seen from Link's eyes (UpdateVrCutsceneView), or magic
    const bool magic = gMagicNow.load();
    if (settings.View == Fast::Vr::ViewMode::FirstPerson) {
      const uint32_t play = state.r[0] - kPlayViewOffset;
      uint32_t player = 0U, idWord = 0U, gameMode = 1U, cutscene = 0xFFFFU;
      uint16_t yawBits = 0U;
      Vec3 headPosition;
      const bool modeRead = memory.Read32(kSaveGameMode, &gameMode) && memory.Read32(kSaveCutscene, &cutscene);
      // Cutscenes in the world (vr.cfg first_person_cutscenes): the cutscenes the cinema would show - in play
      // (game mode 0), a cutscene layer or the cutscene context running - from the game's camera, or from Link's
      // eyes (kCutsceneViews); magic from his eyes in every mode
      uint8_t csState = 0U;
      const bool inCutscene = modeRead && gameMode == 0U &&
                              (static_cast<int32_t>(cutscene) >= 0xFFF0 ||
                               (memory.Read8(play + kPlayCutsceneState, &csState) && csState != 0U));
      eyesCutscene = inCutscene && (magic || (settings.FirstPersonCutscenes && gCutsceneView.load() == CutsceneView::Eyes));
      handoff = TempleReturnStep(memory, play, settings.FirstPersonCutscenes && inCutscene &&
                                 cutscene == 0xFFFDU && !magic && !gIntroTheatre.load() &&
                                 gCutsceneView.load() == CutsceneView::Camera, eye);
      eyesCutscene |= handoff.Eyes;
      if (settings.FirstPersonCutscenes) {
        // A title or a walk-in must never expose the chase camera. Release
        // the cinematic on the first playable update, including a stale FFFD.
        const bool playing = modeRead && gameMode == 0U &&
                             (!inCutscene || (cutscene == 0xFFFDU && VrLinkCanMove(memory, play)));
        cutsceneCamera = StepCutsceneCamera(inCutscene && !playing && !eyesCutscene && !gIntroTheatre.load(),
                                            playing || eyesCutscene);
      } else if (gCutscene.Active || gCutscene.Entering != 0U) {
        ResetCutsceneCamera();
      }
      // (play ending - gLeavingPlay - is still play: first person and the hands to its last frame; from the very
      // update the game mode leaves 0 in, while first person was on in this play state, before UpdateVrCinema's latch)
      const bool ending = gLeavingPlay.load() || (Fast::Vr::SmoothTransitions() && modeRead && gameMode != 0U &&
                                                  gFirstPerson.load() && play == gFirstPersonPlay.load());
      const bool gameplay = modeRead && !cutsceneCamera && !gIntroTheatre.load() && (gameMode == 0U || TestScenarioPlay() || ending) &&
                            (static_cast<int32_t>(cutscene) < 0xFFF0 || settings.FirstPersonCutscenes || ending || magic);
      // A transition, a fade, a cutscene: even pacing does not judge it or the seconds after
      if (!gameplay) Fast::Vr::NoteSceneChange();
      if (gameplay && memory.Read32(play + kPlayPlayerHead, &player) && player != 0U && memory.Read32(player, &idWord) &&
          (idWord & 0xFFFFU) == 0U && ((idWord >> 16U) & 0xFFU) == 2U &&
          ReadVec(memory, player + kActorFocusPosition, &headPosition) &&
          memory.Read16(player + kActorShapeYaw, &yawBits)) {
        const float shapeYaw = static_cast<float>(static_cast<int16_t>(yawBits)) * (2.0F * kPi / 65536.0F);
        // A cutscene seen from his eyes begins: the body takes his facing, as at an arrival - within it his turns
        // are not followed (a turn the player did not make), only a move far
        static bool wasEyesCutscene = false;
        const bool eyesBegin = eyesCutscene && !wasEyesCutscene;
        if (eyesCutscene != wasEyesCutscene)
          std::fprintf(stderr, "TRIAEVUM_VR cutscene from Link's eyes %s\n", eyesCutscene ? (magic ? "begins (magic)" : "begins") : "ends");
        wasEyesCutscene = eyesCutscene;
        const bool movedArrival = player != gBodyPlayer || Length(headPosition - gLastHeadPosition) > 150.0F;
        const bool arrived = movedArrival || eyesBegin;
        float headTurn = 0.0F;
        if (arrived || (settings.LockOnOrbit && VrTargeting())) {
          // Arriving (a new area, a warp, a respawn): the head looks where Link faces, however the
          // player stands in the room - the body takes the head's turn from the recentre off his
          // facing. With his facing alone, a player turned round in the room would arrive looking
          // back the way he came.
          const Fast::Vr::Pose centre = Fast::Vr::RecenterPose();
          const float inverse[4] = {-centre.Orientation[0], -centre.Orientation[1], -centre.Orientation[2],
                                    centre.Orientation[3]};
          const float back[3] = {0.0F, 0.0F, -1.0F};
          float absolute[3], local[3];
          Fast::Vr::Rotate(head.Head.Orientation, back, absolute);
          Fast::Vr::Rotate(inverse, absolute, local);
          // Master Quest: the head's turn in the mirrored world is the opposite one
          headTurn = std::hypot(local[0], local[2]) > 1.0e-3F ? std::atan2(-local[0] * MirrorX(), -local[2]) : 0.0F;
        }
        if (arrived) {
          gBodyYaw = std::remainder(shapeYaw - headTurn, 2.0F * kPi);
          gPendingTurn.store(0.0F);
          gRoomReset = true;
          Fast::Vr::NoteSceneChange();
          std::fprintf(stderr, "TRIAEVUM_VR arrival: Link faces %.0f degrees, the head is turned %.0f in the room: the body %.0f\n",
                       shapeYaw * 180.0F / kPi, headTurn * 180.0F / kPi, gBodyYaw * 180.0F / kPi);
        }
        gBodyPlayer = player;
        gLastHeadPosition = headPosition;
        const float manualTurn = gPendingTurn.exchange(0.0F);
        gBodyYaw = std::remainder(gBodyYaw + manualTurn, 2.0F * kPi);
        {
            static const bool lockTrace = std::getenv("TRIAEVUM_VR_LOCKON_TRACE") != nullptr;
            const auto nowLock = std::chrono::steady_clock::now();
            const float lockDt = gLockTurn.Last == std::chrono::steady_clock::time_point{}
                                     ? 0.0F : std::chrono::duration<float>(nowLock - gLockTurn.Last).count();
            gLockTurn.Last = nowLock;
            const bool targeting = VrTargeting();
            uint32_t lockActor = 0U, message = 0U;
            uint16_t lockId = 0U, naviText = 0U;
            uint8_t lockCategory = 0U;
            Vec3 lockPoint{};
            // Navi and conversation partners share targeting state with enemies. Never follow
            // the native camera when there is no valid hostile focus, even for one frame.
            const bool locked = targeting && LockOnTargetPoint(memory, player, &lockActor, &lockId, &lockCategory, &lockPoint);
            const bool dialogue = targeting && (!memory.Read32(0x005C1878U + 0xF38U, &message) || message != 0U);
            if (lockTrace && targeting) (void)memory.Read16(play + 0x2DD4U, &naviText);
            const Vec3 lockToward{lockPoint.x - headPosition.x, 0.0F, lockPoint.z - headPosition.z};
            const float lockDistance = Length(lockToward);
            const float lockBearing = std::atan2(lockToward.x, lockToward.z);
            const bool blocked = arrived || dialogue || inCutscene || VrRiding() || VrDoorBusy() || VrGamePausePage() >= 0;
            const int mode = settings.LockOnOrbit;
            const float error = std::remainder(lockBearing - gBodyYaw, 2.0F * kPi);
            const float delta = FollowEnemyYaw(gLockTurn, mode, locked ? lockActor : 0U, lockDistance,
                                               error, headTurn, lockDt, manualTurn != 0.0F, blocked);
            if (delta != 0.0F) gBodyYaw = std::remainder(gBodyYaw + delta, 2.0F * kPi);
            const char *rule = !gLockTurn.Actor ? "none" : mode == 2 ? "tight" : "gentle";
            if (lockTrace && targeting) {
                std::fprintf(stderr,
                             "TRIAEVUM_VR lockon: rule %s dt %.4f actor 0x%08X id 0x%03X cat %u at %.1f %.1f %.1f dist %.0f "
                             "bearing %.1f body %.1f off %.1f rate %.1f link %.1f %.1f head %.1f navi %u text %u mode %d\n",
                             rule, lockDt, locked ? lockActor : 0U, lockId, lockCategory, lockPoint.x, lockPoint.y, lockPoint.z,
                             lockDistance, lockBearing * 180.0F / kPi, gBodyYaw * 180.0F / kPi,
                             locked ? std::remainder(lockBearing - gBodyYaw, 2.0F * kPi) * 180.0F / kPi : 0.0F,
                             gLockTurn.Rate / kLockDegree, headPosition.x, headPosition.z, headTurn / kLockDegree,
                             unsigned(naviText), unsigned(message), mode);
            }
        }
        eye = headPosition;
        Vec3 bodyEye{};            // His position and his standing eye height, for climbing below
        bool bodyEyeValid = false;
        float standingNow = 57.0F;   // His standing eye height, for under the ground below
        // TRIAEVUM_VR_FALL_TRACE=1, below: the eye's height through a fall
        float traceFeet = 0.0F, traceTarget = 0.0F, traceEased = 0.0F, traceDt = 0.0F;
        bool traceGrounded = true, traceSnapped = false, traceValid = false;
        uint32_t traceFlags = 0U;
        float traceHead = 0.0F;
        // Majora's Mask VR's eye: his position and his standing eye height (no bob: walking, rolling,
        // idle animations never move the view), eased up and down steps (rate 12, a jump over 30
        // units at once); his head itself while crawling, swimming, climbing, hanging, riding or
        // knocked about. The standing height is his head's, measured while he stands on the ground
        // Per age: an adult's and a child's
        {
          Vec3 feet;
          uint32_t flags1 = 0U, flags2 = 0U, speedBits = 0U, age = 0U;
          uint16_t bgCheck = 0U;
          static float standing[2] = {57.0F, 40.0F};
          static Vec3 eased{};
          static bool easedValid = false;
          static auto lastTime = std::chrono::steady_clock::now();
          const auto nowTime = std::chrono::steady_clock::now();
          const float dt = std::clamp(std::chrono::duration<float>(nowTime - lastTime).count(), 0.0F, 0.1F);
          lastTime = nowTime;
          if (ReadVec(memory, player + kActorWorldPosition, &feet) && memory.Read32(player + 0x1710U, &flags1) &&
              memory.Read32(player + 0x1714U, &flags2) && memory.Read32(player + 0x6CU, &speedBits) &&
              memory.Read16(player + 0x90U, &bgCheck) && memory.Read32(kSaveLinkAgeAddress, &age)) {
            const int ageIndex = age != 0U ? 1 : 0;
            // sf1 0x4000, pulling himself up onto a ledge, too: his position is already up on it while his
            // head still comes up over the edge, and the eye follows his head
            // (a cutscene from his eyes: his head itself, as he is animated)
            // His head only while he is drawn (actor +0x140 set): while he is hidden - a warp song's or Farore's
            // Wind's arrival, a blue warp's, until he appears - the game does not move it from where he was made, at
            // his feet, so the eyes stand at his standing height from the first picture.
            // After an arrival (or while he is hidden) his head is not followed until it is back at his standing
            // height: on the first pictures he is drawn the game has not yet moved it from his feet, and his
            // arrival's own animation may hold it low - either would lower the eyes briefly. Ends
            // when his head is within 6 units of his standing height, or after 3 s; later crouches are his own.
            // Riding needs no hold: in the saddle the eye is his standing height either way.
            uint32_t drawFunction = 0U;
            const bool drawn = memory.Read32(player + kActorDrawFunction, &drawFunction) && drawFunction != 0U;
            static bool arrivalHold = false;
            static auto arrivalHoldSince = nowTime;
            if (movedArrival || !drawn) arrivalHold = true, arrivalHoldSince = nowTime;
            else if (arrivalHold && (std::fabs(headPosition.y - feet.y - standing[ageIndex]) < 6.0F ||
                                     nowTime - arrivalHoldSince > std::chrono::seconds(3)))
              arrivalHold = false;
            // (his own states - crawling, swimming, climbing - still follow his head through the hold, unless it is
            // still at his feet)
            const bool ownState = ((flags1 & (0x00200000U | 0x00002000U | 0x00004000U | 0x08000000U | 0x00800000U |
                                              0x04000000U)) != 0U ||
                                   (flags2 & 0x00040000U) != 0U) &&
                                  !(arrivalHold && headPosition.y - feet.y < 15.0F);
            // Start on the standing eye anchor during the return. Following the animated
            // focus here would move the eye back to the body in one visible frame.
            const bool special = drawn && (ownState || (eyesCutscene && !arrivalHold && !handoff.Eyes));
            const bool grounded = (bgCheck & 1U) != 0U;
            const float rise = headPosition.y - feet.y;
            // On a moving platform: grounded on a collision actor's floor (a bean plant's leaf, a lift), the same
            // actor as at the update before, and that actor moved up or down since
            uint8_t floorBg = kBgIdScene;
            uint16_t bgFlags = 0U;
            uint32_t platform = 0U;
            Vec3 platformAt{};
            const bool onActor = grounded && memory.Read8(player + kActorFloorBgId, &floorBg) && floorBg < kBgIdScene &&
                                 memory.Read16(play + kPlayBgActorFlags + floorBg * 2U, &bgFlags) && (bgFlags & 3U) == 1U &&
                                 memory.Read32(play + kPlayBgActors + floorBg * kBgActorStride, &platform) && platform != 0U &&
                                 ReadVec(memory, platform + kActorWorldPosition, &platformAt);
            static uint32_t lastPlatform = 0U;
            static float lastPlatformY = 0.0F, lastFeetY = 0.0F;
            // TRIAEVUM_VR_PLATFORM_CARRY=0: neither rule below (the comparison)
            static const bool platformRules = [] {
                const char *text = std::getenv("TRIAEVUM_VR_PLATFORM_CARRY");
                return text == nullptr || text[0] != '0';
            }();
            const bool platformMoving = platformRules && onActor && platform == lastPlatform &&
                                        std::fabs(platformAt.y - lastPlatformY) > 0.01F;
            if (onActor && platform == lastPlatform && std::fabs(platformAt.y - lastPlatformY) > 0.01F)
                VrDumpEvent("platform");   // Tests: TRIAEVUM_VR_DUMP_EVENT=platform - a platform carries him up or down
            // His head (focusPos) is from his own update and his feet from after the platform carried him: on a
            // floor moving up or down the two differ by the platform's step, which is no measure of his height
            const bool feetStill = !platformRules || std::fabs(feet.y - lastFeetY) < 0.5F;
            lastPlatform = onActor ? platform : 0U;
            lastPlatformY = platformAt.y;
            lastFeetY = feet.y;
            // Up quickly, down only very slowly: his head lowers as the player's looks down, which would
            // otherwise take the measure from 61 to 45 units in a few seconds of looking at the boots - and
            // the world scale with it
            if (!special && grounded && feetStill && std::fabs(std::bit_cast<float>(speedBits)) < 0.1F && rise > 15.0F && rise < 90.0F)
              standing[ageIndex] += (rise - standing[ageIndex]) * (rise > standing[ageIndex] ? 0.05F : 0.002F);
            bodyEye = Vec3{feet.x, feet.y + standing[ageIndex], feet.z};
            bodyEyeValid = true;
            standingNow = standing[ageIndex];
            // Majora's Mask VR's world scale (vr.cfg world_scale): his standing eye height over yours
            // above the floor (measured at the recentre) - the game units a metre, so your real floor
            // is his, the child's and the adult's (10 .. 120 units a metre)
            const float floorEye = Fast::Vr::FloorEyeHeight();
            if (settings.WorldScale && floorEye > 0.0F) {
              const float units = std::clamp(standing[ageIndex] / floorEye, 10.0F, 120.0F);
              static float reported = 0.0F;
              if (std::fabs(units - reported) > 1.0F) {
                reported = units;
                std::fprintf(stderr, "TRIAEVUM_VR world scale: Link's eyes %.0f units up, yours %.2f m: %.1f units a metre (%s)\n",
                             standing[ageIndex], floorEye, units, ageIndex != 0 ? "child" : "adult");
              }
              Fast::Vr::SetWorldUnitsPerMetre(units);
            } else {
              Fast::Vr::SetWorldUnitsPerMetre(0.0F);
            }
            // On horseback (sf1 0x800000), Majora's Mask VR's rider: his position - the saddle, where
            // the horse puts him - and his standing eye height, not his head (which sways 10-16 units
            // ahead and aside with the riding animation even while Epona stands), the gallop's rise
            // and fall eased at its rate 8 (Camera.cpp's rideCameraY); your head's own motion is not
            // eased (it is added to each picture)
            const bool riding = (flags1 & 0x00800000U) != 0U;
            const Vec3 target = riding ? bodyEye : special ? headPosition : bodyEye;
            // A rider's height is always eased - a jump's fall is no teleport: only a jump across the
            // ground resets it
            const float across = std::hypot(target.x - eased.x, target.z - eased.z);
            // In the air (a fall, a jump - his body, not a crawl, a swim or a climb) the eye moves with him: his
            // own motion is smooth, and only what is left from a step before still eases out. Eased, a long fall
            // at his 20 units a frame leaves the eye ever further behind until the jump rule catches it up at 30
            // units, so it goes down unevenly (6.6, 33.4, 6.6, 33.4... units a frame). Not across a change of
            // what the eye follows (his head, his body, the saddle): that change is eased.
            const int targetKind = riding ? 2 : special ? 1 : 0;
            static int lastTargetKind = -1;
            static float lastTargetY = 0.0F;
            const bool airborne = !grounded && !riding && !special;
            // Standing on a moving platform the eye is carried with him in the same way: eased, a ride at 7-45 units
            // a frame (a bean plant) lags behind until the jump rule catches it up, and the view shakes. Steps onto
            // and across a platform's floor (it standing still) are still eased.
            const bool carriedByPlatform = platformMoving && !riding && !special;
            Vec3 carried = eased;
            if (easedValid && (airborne || carriedByPlatform) && targetKind == lastTargetKind) carried.y += target.y - lastTargetY;
            traceSnapped = !easedValid || (riding ? across > 60.0F : Length(target - carried) > 30.0F);
            if (traceSnapped) {
              eased = target;
            } else {
              eased.x = target.x, eased.z = target.z;
              eased.y = carried.y + (target.y - carried.y) * (1.0F - std::exp(-(riding ? 8.0F : 12.0F) * dt));
              // In a cutscene from his eyes the head's sway across is eased too (rate 12): the animation's
              // nods and bobs are not the player's
              if (eyesCutscene) {
                const float ease = 1.0F - std::exp(-12.0F * dt);
                eased.x = carried.x + (target.x - carried.x) * ease;
                eased.z = carried.z + (target.z - carried.z) * ease;
              }
            }
            lastTargetKind = targetKind;
            lastTargetY = target.y;
            easedValid = true;
            eye = eased;
            // The Temple's pedestal is at (-1,68,0). Keep the Door of Time and adult return untouched.
            static bool pulling = false;
            const bool pull = eyesCutscene && ageIndex == kChild && VrCurrentScene(memory) == 67 &&
                              std::hypot(feet.x + 1.0F, feet.z) < 90.0F;
            if (pull) {
              eye.x -= 12.0F * std::sin(shapeYaw);
              eye.z -= 12.0F * std::cos(shapeYaw);
              if (!pulling) std::fprintf(stderr, "TRIAEVUM_VR Master Sword pull: eyes back 12 units (0x%X)\n", cutscene);
            }
            pulling = pull;
            // TRIAEVUM_VR_ARRIVAL_TRACE=1: the eye's height over his feet for the first 4 s after each arrival
            static const bool arrivalTrace = std::getenv("TRIAEVUM_VR_ARRIVAL_TRACE") != nullptr;
            static auto arrivalAt = nowTime;
            if (arrived) arrivalAt = nowTime;
            if (arrivalTrace && nowTime - arrivalAt < std::chrono::seconds(4)) {
              Fast::Vr::HandSample clock;
              const double at = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : -1.0;
              uint32_t draw = 0U;
              (void)memory.Read32(player + kActorDrawFunction, &draw);
              std::fprintf(stderr, "TRIAEVUM_VR arrival trace %.2f s: feet %.1f, head %+.1f (%.1f across), eye %+.1f, standing %.1f, "
                           "%s%s%s, flags %08X %08X, draw %08X\n", at, feet.y, headPosition.y - feet.y,
                           std::hypot(headPosition.x - feet.x, headPosition.z - feet.z), eye.y - feet.y, standing[ageIndex],
                           special ? "head" : "body", arrivalHold ? " (arrival: standing height)" : "", eyesCutscene ? " (cutscene from his eyes)" : "", flags1, flags2, draw);
            }
            // TRIAEVUM_VR_PLATFORM_TRACE=1: each update while he stands on a collision actor's floor or his feet move
            // up or down - his feet, the platform's height, the eye's target and the eye, his standing eye height
            static const bool platformTrace = std::getenv("TRIAEVUM_VR_PLATFORM_TRACE") != nullptr;
            if (platformTrace && (onActor || !feetStill)) {
                Fast::Vr::HandSample clock;   // Its time: the fake headset's clock, as its scripted controls'
                const double at = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : -1.0;
                uint16_t platformId = 0xFFFFU;
                if (onActor) (void)memory.Read16(platform, &platformId);
                std::fprintf(stderr, "TRIAEVUM_VR platform trace %.3f s (dt %.1f ms): feet %.2f, floor %u%s %.2f (actor 0x%03X), target %.2f, "
                             "eye %.2f%s, standing %.2f, %s\n", at, dt * 1000.0F, feet.y, floorBg, onActor ? " at" : "", platformAt.y,
                             platformId, target.y,
                             eased.y, traceSnapped ? " SNAP" : carriedByPlatform ? " carried" : "", standing[ageIndex],
                             grounded ? "grounded" : "in the air");
            }
            traceFeet = feet.y, traceTarget = target.y, traceEased = eased.y, traceDt = dt;
            traceGrounded = grounded, traceValid = true;
            traceFlags = flags1, traceHead = headPosition.y;
            static const bool rideTrace = std::getenv("TRIAEVUM_VR_RIDE_TRACE") != nullptr;
            static auto nextRideTrace = std::chrono::steady_clock::time_point{};
            if (rideTrace && (flags1 & 0x00800000U) != 0U && nowTime >= nextRideTrace) {
              nextRideTrace = nowTime + std::chrono::milliseconds(250);
              Fast::Vr::HandSample clock;   // Its time: the fake headset's clock, as its scripted controls'
              const double at = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : -1.0;
              std::fprintf(stderr, "TRIAEVUM_VR ride at %.1f s: feet %.1f %.1f %.1f, head +%.1f (%.1f %.1f ahead/side), eye %.1f, standing %.1f, speed %.2f\n",
                           at, feet.x, feet.y, feet.z, headPosition.y - feet.y,
                           (headPosition.x - feet.x) * std::sin(shapeYaw) + (headPosition.z - feet.z) * std::cos(shapeYaw),
                           (headPosition.x - feet.x) * std::cos(shapeYaw) - (headPosition.z - feet.z) * std::sin(shapeYaw),
                           eye.y, standing[ageIndex], std::bit_cast<float>(speedBits));
            }
          }
        }
        // Climbing a ladder, a vine or a climbable wall (sf1 0x200000, Link facing it): Majora's Mask
        // VR's climbing eye - his position and standing eye height, not his head (which leans into
        // the wall: the view against it), so the hands reach the ladder at arm's length - and
        // vr.cfg climb_back metres further back (0.1 by default; at 1 m the hands float far off the
        // ladder); blended in and out over about a third of a second.
        {
          static float blend = 0.0F;
          static auto lastClimb = std::chrono::steady_clock::now();
          const auto nowClimb = std::chrono::steady_clock::now();
          const float dt = std::clamp(std::chrono::duration<float>(nowClimb - lastClimb).count(), 0.0F, 0.1F);
          lastClimb = nowClimb;
          uint32_t climbFlags = 0U;
          const bool climbing = bodyEyeValid && memory.Read32(player + 0x1710U, &climbFlags) &&
                                (climbFlags & 0x00200000U) != 0U;
          blend += ((climbing ? 1.0F : 0.0F) - blend) * (1.0F - std::exp(-10.0F * dt));
          static Vec3 climbEye{};
          if (climbing)
            climbEye = bodyEye - Vec3{std::sin(shapeYaw), 0.0F, std::cos(shapeYaw)} *
                                     (settings.ClimbBack * Fast::Vr::UnitsPerMetre());
          else if (bodyEyeValid)
            climbEye = bodyEye;   // Letting go, the blend leaves from where he is now
          static bool wasClimbing = false;
          if (climbing != wasClimbing) {
            wasClimbing = climbing;
            std::fprintf(stderr, "TRIAEVUM_VR climbing %s: the view at his body, %.1f units from his head\n",
                         climbing ? "begins" : "ends", Length(climbEye - eye));
          }
          if (blend > 0.001F) eye = eye + (climbEye - eye) * blend;
        }
        // ... kept out of the ground and walls (the last frame's bounds, UpdateVrViewBounds)
        gRawEye = eye;
        gRawEyeValid = true;
        Vec3 bodyPoint;
        bool reachClamped = false;
        uint32_t clampFlags = 0U;
        // Not when his position has jumped since the reach was measured - the last frame's, from where he
        // was: more than a gallop's frame - nor while he pulls himself up onto a ledge (sf1 0x4000): the game
        // has his position up on it from the first frame, his head still below its edge, and the line between
        // crosses the ledge's top. Either would hold the eye at the top for two frames as the pull-up begins:
        // up 34 units and down again. The hold is let go of over a few frames, not at once: pulling himself
        // out of water onto a ledge, his head leaning into its wall holds the eye 13 units under it, and
        // releasing all of it in one frame is a visible jump.
        static Vec3 clampPull{};
        static auto lastClamp = std::chrono::steady_clock::now();
        const auto nowClamp = std::chrono::steady_clock::now();
        const float clampDt = std::clamp(std::chrono::duration<float>(nowClamp - lastClamp).count(), 0.0F, 0.1F);
        lastClamp = nowClamp;
        if (ReadVec(memory, player + kActorWorldPosition, &bodyPoint) && memory.Read32(player + 0x1710U, &clampFlags)) {
            bodyPoint.y += kEyeAnchorHeight;
            const Vec3 toEye = eye - bodyPoint;
            const float span = Length(toEye);
            const float moved = Length(bodyPoint - gEyeReachFrom);
            if (span > gEyeReach && span > 0.0F && moved < 30.0F && (clampFlags & 0x00004000U) == 0U) {
                const Vec3 unclamped = eye;
                eye = bodyPoint + toEye * (gEyeReach / span), reachClamped = true;
                clampPull = eye - unclamped;
            } else if (moved > 150.0F) {
                clampPull = Vec3{};   // An arrival: nothing carried over
            } else {
                clampPull = clampPull * std::exp(-12.0F * clampDt);
                eye = eye + clampPull;
            }
        }
        eye.y += gEyeLift;
        // Under the ground: falling out of the area - a grotto's hole lets go of his floor (sf1 0x80000000, Door_Ana),
        // or a void or an exit below him starts the scene change (play +0x5C2D: 20) while he falls - the eyes go down
        // with him, below the surface he fell from, where the flat game's camera never goes (it stays up at the edge
        // while the game fades out), and the view would clip through the world. The headset darkens the pictures
        // (Fast::Vr::SetViewDarkness) from when the eyes are down to 60% of his standing height above that surface,
        // black 8 units above it (the near plane is 7), and keeps them black until he arrives somewhere (the next
        // area, under the game's own fade from black) or lands on a floor again: then a third of a second back
        {
            Vec3 feet;
            uint32_t flags1 = 0U, fallBits = 0U;
            uint16_t bgCheck = 0U;
            uint8_t triggerBits = 0U;
            const auto nowDark = std::chrono::steady_clock::now();
            const float darkDt = std::clamp(std::chrono::duration<float>(nowDark - gUnder.Last).count(), 0.0F, 0.1F);
            gUnder.Last = nowDark;
            if (ReadVec(memory, player + kActorWorldPosition, &feet) && memory.Read32(player + 0x1710U, &flags1) &&
                memory.Read32(player + 0x64U, &fallBits) && memory.Read16(player + 0x90U, &bgCheck) &&
                memory.Read8(play + 0x5C2DU, &triggerBits)) {
                const bool grounded = (bgCheck & 1U) != 0U, floorLetGo = (flags1 & 0x80000000U) != 0U;
                // Swimming, sf1 0x8000000: his eyes go under the water's surface - diving into a passage out of the
                // area too - which is no part of this
                const bool swimming = (flags1 & 0x08000000U) != 0U;
                const auto trigger = static_cast<int8_t>(triggerBits);
                const float fall = std::bit_cast<float>(fallBits);
                const bool wasLeaving = gUnder.Leaving;
                if (arrived) gUnder.Leaving = false, gUnder.SurfaceValid = false;
                if (swimming) {
                    gUnder.Leaving = false;
                } else if (grounded) {
                    // Landed: on a floor below, or back up - not on a void's floor as the game takes him out of
                    // the area, nor still standing at the hole's edge as it lets go of his floor
                    if (!(gUnder.Leaving && trigger == 20)) {
                        gUnder.Leaving = false;
                        if (!floorLetGo) gUnder.Surface = feet.y, gUnder.SurfaceValid = true;
                    }
                } else if (fall < 0.0F && gUnder.SurfaceValid && (floorLetGo || trigger == 20)) {
                    gUnder.Leaving = true;
                }
                const float start = 0.6F * standingNow, end = 8.0F;
                const float depth = std::clamp((gUnder.Surface + start - eye.y) / (start - end), 0.0F, 1.0F);
                if (gUnder.Leaving) gUnder.Darkness = std::max(gUnder.Darkness, depth);
                else gUnder.Darkness = std::max(0.0F, gUnder.Darkness - darkDt / 0.3F);
                if (gUnder.Leaving != wasLeaving) {
                    Fast::Vr::HandSample clock;   // Its time: the fake headset's clock, as its scripted controls' - tests
                    const double at = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : -1.0;
                    std::fprintf(stderr, "TRIAEVUM_VR under the ground at %.2f s: %s (his floor %s, scene change %d, the surface %.1f, "
                                 "his feet %.1f, eyes %.1f)\n", at,
                                 gUnder.Leaving ? "falling out of the area - the view darkens below the surface" : "no longer",
                                 floorLetGo ? "let go" : "held", trigger, gUnder.Surface, feet.y, eye.y);
                }
                // TRIAEVUM_VR_UNDER_TRACE=1: each camera update while he is off the ground, his floor is let go, a scene
                // change is under way or the view is dark - his feet, floor and fall, his flags, the scene change, the eye
                static const bool underTrace = std::getenv("TRIAEVUM_VR_UNDER_TRACE") != nullptr;
                uint32_t flags2 = 0U, floorBits = 0U;
                if (underTrace && (!grounded || floorLetGo || trigger != 0 || gUnder.Darkness > 0.0F) &&
                    memory.Read32(player + 0x1714U, &flags2) && memory.Read32(player + 0x84U, &floorBits)) {
                    static const auto traceStart = std::chrono::steady_clock::now();
                    std::fprintf(stderr, "TRIAEVUM_VR under trace %.3f s: feet %.1f %.1f %.1f, floor %.1f, fall %.1f, bg %04X, "
                                 "flags %08X %08X, scene change %d, eye %.1f (surface %.1f%s): dark %.2f\n",
                                 std::chrono::duration<float>(nowDark - traceStart).count(), feet.x, feet.y, feet.z,
                                 std::bit_cast<float>(floorBits), fall, bgCheck, flags1, flags2, trigger, eye.y, gUnder.Surface,
                                 gUnder.Leaving ? ", leaving" : "", gUnder.Darkness);
                }
            }
            Fast::Vr::SetViewDarkness(gUnder.Darkness);
        }
        // TRIAEVUM_VR_FALL_TRACE=1: each camera update while Link is off the ground or the eye is not yet at his
        // height - his feet, the eye's target and its eased height, the eye given the game (after the reach clamp
        // and the lift), the time since the last update
        static const bool fallTrace = std::getenv("TRIAEVUM_VR_FALL_TRACE") != nullptr;
        if (fallTrace && traceValid && (!traceGrounded || std::fabs(traceTarget - traceEased) > 0.5F || (traceFlags & 0x6000U) != 0U)) {
          static const auto traceStart = std::chrono::steady_clock::now();
          static float lastEye = 0.0F;
          std::fprintf(stderr, "TRIAEVUM_VR fall trace %.3f s (dt %.1f ms): feet %.1f, target %.1f, eased %.1f%s, eye %.1f (%+.1f)%s, "
                       "lift %.1f, reach %.1f, %s, head %.1f, flags %08X\n",
                       std::chrono::duration<float>(std::chrono::steady_clock::now() - traceStart).count(), traceDt * 1000.0F,
                       traceFeet, traceTarget, traceEased, traceSnapped ? " SNAP" : "", eye.y, eye.y - lastEye,
                       reachClamped ? " CLAMPED" : "", gEyeLift, gEyeReach, traceGrounded ? "grounded" : "in the air", traceHead, traceFlags);
          lastEye = eye.y;
        }
        // TRIAEVUM_VR_CROSSING_TRACE=1: the scene, the eye and the body's heading ten times a second (tests
        // of walks across the town: the merged Market and its courtyard)
        static const bool crossingTrace = std::getenv("TRIAEVUM_VR_CROSSING_TRACE") != nullptr;
        if (crossingTrace) {
          static auto nextTrace = std::chrono::steady_clock::time_point{};
          const auto nowTrace = std::chrono::steady_clock::now();
          if (nowTrace >= nextTrace) {
            nextTrace = nowTrace + std::chrono::milliseconds(100);
            std::fprintf(stderr, "TRIAEVUM_VR crossing trace: scene %d, eye %.1f %.1f %.1f, body %.1f degrees\n",
                         VrCurrentScene(memory), eye.x, eye.y, eye.z, gBodyYaw * 180.0F / kPi);
          }
        }
        forward = {std::sin(gBodyYaw), 0.0F, std::cos(gBodyYaw)};
        distance = 100.0F;
        firstPerson = true;
      }
    }
    // A cutscene with one view keeps it to its end (and through the camera's own way out of it)
    if (!cutsceneCamera) {
        gFirstView = FirstView{};
    } else if (KeepFirstView(gKeepFirstView.load() || (gFirstView.Held && gCutsceneView.load() == CutsceneView::None), &eye, &at);
               gFirstView.Held) {
        const Vec3 kept = at - eye;
        if (const float length = Length(kept); length > 1.0e-4F) distance = length, gameForward = kept * (1.0F / length);
    }
    // The cutscene camera: the eye is the game camera's own (as submitted), the heading its heading
    // less the head's turn at the last cut; the renderer adds the head's pose from the recentre, less
    // its offset at that cut (the room origin): looking as you did at the cut shows exactly what the
    // camera shows, from exactly its eye - your own height is not added to the camera's
    if (cutsceneCamera) {
        auto &c = gCutscene;
        const Vec3 level{gameForward.x, 0.0F, gameForward.z};
        // (a camera looking nearly straight down or up has no heading of its own: the last one kept)
        const bool yawKnown = Length(level) > 0.05F;
        const float cameraYaw = yawKnown ? std::atan2(level.x, level.z) : c.LastYaw;
        const float move = c.Based ? Length(eye - c.LastEye) : 0.0F;
        const float turn = c.Based && yawKnown ? std::fabs(std::remainder(cameraYaw - c.LastYaw, 2.0F * kPi)) : 0.0F;
        const bool cut = c.Based && ((move > kCutMove && move > 4.0F * c.LastMove + 20.0F) ||
                                     (turn > kCutTurn && turn > 4.0F * c.LastTurn + 0.05F));
        const Fast::Vr::Pose centre = Fast::Vr::RecenterPose();   // (takes a pending recentre first)
        const uint64_t recentres = Fast::Vr::RecentreCount();
        if (!c.Based || cut || recentres != c.Recentres) {
            const float inverse[4] = {-centre.Orientation[0], -centre.Orientation[1], -centre.Orientation[2],
                                      centre.Orientation[3]};
            const float back[3] = {0.0F, 0.0F, -1.0F};
            float absolute[3], local[3];
            Fast::Vr::Rotate(head.Head.Orientation, back, absolute);
            Fast::Vr::Rotate(inverse, absolute, local);
            // (as an arrival's: Master Quest's mirrored world turns the other way)
            c.YawOffset = std::hypot(local[0], local[2]) > 1.0e-3F ? std::atan2(-local[0] * MirrorX(), -local[2]) : 0.0F;
            for (int axis = 0; axis < 3; ++axis) c.Origin[axis] = head.Head.Position[axis] - centre.Position[axis];
            if (cut) ++c.Cuts;
            std::fprintf(stderr, "TRIAEVUM_VR cutscene camera %s: eye %.1f %.1f %.1f heading %.0f degrees (moved %.1f, turned %.0f); "
                         "the head's turn %.0f and offset %.2f %.2f %.2f m taken as zero\n",
                         !c.Based ? "starts" : cut ? "cut" : "recentred", eye.x, eye.y, eye.z, cameraYaw * 180.0F / kPi,
                         move, turn * 180.0F / kPi, c.YawOffset * 180.0F / kPi, c.Origin[0], c.Origin[1], c.Origin[2]);
        }
        c.LastMove = cut ? 0.0F : move;
        c.LastTurn = cut ? 0.0F : turn;
        c.LastEye = eye;
        c.LastYaw = cameraYaw;
        c.Based = true;
        c.Recentres = recentres;
        const float heading = std::remainder(cameraYaw - c.YawOffset, 2.0F * kPi);
        forward = {std::sin(heading), 0.0F, std::cos(heading)};
        Fast::Vr::SetRoomOrigin(c.Origin);
        // TRIAEVUM_VR_CUTSCENE_TRACE=1: each update's eye, at and heading (tests)
        static const bool trace = std::getenv("TRIAEVUM_VR_CUTSCENE_TRACE") != nullptr;
        if (trace) {
            Fast::Vr::HandSample clock;   // (the fake headset's clock, as its scripted controls')
            const double when = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : -1.0;
            std::fprintf(stderr, "TRIAEVUM_VR cutscene trace %.2f s: eye %.1f %.1f %.1f at %.1f %.1f %.1f, camera heading %.1f, "
                         "pitch %.1f, view heading %.1f, moved %.1f\n", when, eye.x, eye.y, eye.z, at.x, at.y, at.z,
                         cameraYaw * 180.0F / kPi, std::asin(std::clamp(gameForward.y, -1.0F, 1.0F)) * 180.0F / kPi,
                         heading * 180.0F / kPi, move);
        }
    }
    gCutsceneCamera.store(cutsceneCamera);
    // In a cutscene from the game's camera, Link is drawn only while that camera shows him: the game leaves him
    // where its 3DS picture never looks (off the frame, behind the camera, at his last place while the scene goes
    // on elsewhere), and the headset's wider view and turned head would find him there. Shown: his feet or his
    // head within the game's own frustum (not VR's widened one), 15% wider and a body's width (30 units) round
    // each point. Hidden: his model whole, what he holds and wears with it.
    bool linkOffFrame = false, linkOutOfFrame = false;
    if (cutsceneCamera) {
        const uint32_t play = state.r[0] - kPlayViewOffset;
        uint32_t player = 0U, idWord = 0U;
        Vec3 feet, headPoint;
        if (memory.Read32(play + kPlayPlayerHead, &player) && player != 0U && memory.Read32(player, &idWord) &&
            (idWord & 0xFFFFU) == 0U && ReadVec(memory, player + kActorWorldPosition, &feet) &&
            ReadVec(memory, player + kActorFocusPosition, &headPoint)) {
            Vec3 side = Cross(gameForward, up);
            const float sideLength = Length(side);
            if (sideLength > 1.0e-4F) {
                side = side * (1.0F / sideLength);
                const Vec3 above = Cross(side, gameForward);
                const float tanAcross = gGameFrustumTan[0].load() * 1.15F, tanUp = gGameFrustumTan[1].load() * 1.15F;
                constexpr float kBody = 30.0F;
                const auto inFrame = [&](Vec3 point) {
                    const Vec3 d = point - eye;
                    const float depth = Dot(d, gameForward);
                    if (depth < -kBody) return false;
                    return std::fabs(Dot(d, side)) <= depth * tanAcross + kBody * std::sqrt(1.0F + tanAcross * tanAcross) &&
                           std::fabs(Dot(d, above)) <= depth * tanUp + kBody * std::sqrt(1.0F + tanUp * tanUp);
                };
                feet.y += 10.0F;
                // Tests: TRIAEVUM_VR_TEST_LINK_ALWAYS=1 draws him wherever he is (the comparison); =<seconds>: only every
                // other such period (pictures dumped at that interval alternate, before and after, a moment apart)
                static const float always = [] {
                    const char *value = std::getenv("TRIAEVUM_VR_TEST_LINK_ALWAYS");
                    return value == nullptr ? 0.0F : value[0] == '1' && value[1] == '\0' ? -1.0F : std::strtof(value, nullptr);
                }();
                static const auto started = std::chrono::steady_clock::now();
                const bool drawnAnyway =
                    always < 0.0F ||
                    (always > 0.0F &&
                     static_cast<int64_t>(std::chrono::duration<float>(std::chrono::steady_clock::now() - started).count() / always) % 2 == 1);
                linkOutOfFrame = !inFrame(feet) && !inFrame(headPoint);
                linkOffFrame = linkOutOfFrame && !drawnAnyway;
            }
        }
        static int lastOff = -1;
        if (const int off = (linkOutOfFrame ? 1 : 0) + (linkOffFrame ? 2 : 0); off != lastOff) {
            lastOff = off;
            static const bool trace = std::getenv("TRIAEVUM_VR_CUTSCENE_TRACE") != nullptr;
            Fast::Vr::HandSample clock;   // (the fake headset's clock, as its scripted controls')
            const double when = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : -1.0;
            if (trace)
                std::fprintf(stderr, "TRIAEVUM_VR cutscene camera at %.2f s: Link %s the game's frame (%.0f units from its eye)\n",
                             when, linkOffFrame ? "hidden, out of" : linkOutOfFrame ? "drawn (test), out of" : "drawn, in",
                             Length(feet - eye));
        }
    }
    if (firstPerson != gFirstPerson.load()) {
      std::fprintf(stderr, "TRIAEVUM_VR first person %s\n", firstPerson ? "on: the camera is at Link's eyes" : "off");
      if (!firstPerson) gBodyPlayer = 0U;
    }
    gFirstPerson.store(firstPerson);
    if (firstPerson) gFirstPersonPlay.store(state.r[0] - kPlayViewOffset);
    // (the world scale is first person's - and kept through the cutscene camera: the world the same size)
    if (!firstPerson && !cutsceneCamera) Fast::Vr::SetWorldUnitsPerMetre(0.0F);
    if (!firstPerson && (gUnder.Darkness > 0.0F || gUnder.Leaving)) {
        gUnder = UnderGround{};   // The game's own camera: never under the ground
        Fast::Vr::SetViewDarkness(0.0F);
    }
    // Apply only to the submitted eye, after native shot detection and model visibility.
    if (cutsceneCamera) eye = eye + handoff.Slide;
    if (handoff.Darkness > 0.0F && (cutsceneCamera || firstPerson)) {
        Fast::Vr::SetViewDarkness(std::max(gUnder.Darkness, handoff.Darkness));
        returning = true;
    }
    // Tests: TRIAEVUM_VR_TEST_SHOW_LINK=1 keeps his model in the eyes - what is drawn with it
    static const bool showLink = std::getenv("TRIAEVUM_VR_TEST_SHOW_LINK") != nullptr;
    Fast::Vr::SetPlayerModelHidden((firstPerson || linkOffFrame) && !showLink);
    // The camera hides the head and body. The script selects the visible hand and equipment meshes.
    Fast::Vr::SetPlayerHandsHidden(linkOffFrame && !showLink);

    // The game camera's basis in world space (x right, y up, z back), onto which OpenXR's local
    // space is mapped: the yaw alone (a level horizon whatever the game camera's pitch) or the
    // camera's whole orientation.
    static Vec3 lastHeading{0.0F, 0.0F, -1.0F};
    Vec3 right, upAxis, back;
    if (settings.View == Fast::Vr::ViewMode::Camera) {
        Vec3 side = Cross(forward, up);
        const float sideLength = Length(side);
        if (!(sideLength > 1.0e-4F)) return;
        right = side * (1.0F / sideLength);
        upAxis = Cross(right, forward);
        back = forward * -1.0F;
    } else {
        Vec3 heading{forward.x, 0.0F, forward.z};
        const float headingLength = Length(heading);
        heading = headingLength > 1.0e-3F ? heading * (1.0F / headingLength) : lastHeading;
        lastHeading = heading;
        right = {-heading.z, 0.0F, heading.x};   // heading x (0, 1, 0)
        upAxis = {0.0F, 1.0F, 0.0F};
        back = heading * -1.0F;
    }
    // A tracking-space vector relative to the recentre; Master Quest: its mirror image, BodyLocal
    const float mirrorX = MirrorX();
    const auto toWorld = [&](const float v[3]) { return right * (v[0] * mirrorX) + upAxis * v[1] + back * v[2]; };
    ++gCameraUpdates;
    gCamRight = right, gCamUp = upAxis, gCamBack = back;   // The billboards: ApplyVrBillboard
    gCamBasisValid = true;
    if (firstPerson) {
        // Room-scale: the eye stands back from Link's by what his body has taken up of the head's
        // offset (UpdateVrRoomScale moves him); a recentre, or Link appearing or moved, starts again
        // where the head is
        gLinkEye = eye;
        gLinkEyeValid = true;
        const Fast::Vr::Pose centre = Fast::Vr::RecenterPose();
        const uint64_t recentres = Fast::Vr::RecentreCount();
        if (gRoomReset || recentres != gRoomRecentres || !settings.RoomScale) {
            const Fast::Vr::Pose relative = Fast::Vr::GameHead(head.Head);
            gRoomOrigin[0] = settings.RoomScale ? relative.Position[0] : 0.0F;
            gRoomOrigin[1] = settings.RoomScale ? relative.Position[2] : 0.0F;
            gRoomReset = false;
            gRoomRecentres = recentres;
        }
        // The tracking space's anchor (where a head at the recentre would be): Link's eyes less the
        // room origin. The game's camera itself stays at Link's eyes - the renderer adds only the
        // head's lean from the origin (BeginPresentedView). Standing back by the whole origin, the
        // right stick's turn after walking about the room would swing the camera round Link - out of
        // a room's walls, where the game draws none of the room.
        Vec3 anchor = eye;
        {
            const float origin[3] = {gRoomOrigin[0], 0.0F, gRoomOrigin[1]};
            anchor = eye - toWorld(origin) * Fast::Vr::UnitsPerMetre();
            float local[3];
            Fast::Vr::Rotate(centre.Orientation, origin, local);
            Fast::Vr::SetRoomOrigin(local);
        }
        gBodyAnchor = anchor;
        gBody.Eye = anchor, gBody.Right = right, gBody.Up = upAxis, gBody.Back = back;
        gBody.Centre = Fast::Vr::RecenterPose();
        gBody.Units = Fast::Vr::UnitsPerMetre();
        gBody.Valid = true;
        // TRIAEVUM_VR_HAND_TRACE=1: the hands in the world and from Link's eyes (right, up,
        // forward, units), twice a second
        static const bool handTrace = std::getenv("TRIAEVUM_VR_HAND_TRACE") != nullptr;
        static unsigned handTraced = 0U;
        if (handTrace && (handTraced++ % 15U) == 0U) {
            for (int side = 0; side < 2; ++side) {
                Fast::Vr::HandSample sample;
                float world[3];
                if (!Fast::Vr::LatestHand(side, &sample) || !VrTrackingPointToWorld(sample.Grip.Position, world)) continue;
                const Vec3 offset = Vec3{world[0], world[1], world[2]} - eye;
                std::fprintf(stderr, "TRIAEVUM_VR hand %s at %.1f %.1f %.1f: %.1f right, %.1f up, %.1f ahead of the eyes\n",
                             side == 0 ? "left" : "right", world[0], world[1], world[2], Dot(offset, right),
                             Dot(offset, upAxis), -Dot(offset, back));
            }
        }
    } else {
        gBody.Valid = false;
        gLinkEyeValid = false;
        gRoomReset = true;
    }

    // The head relative to the last recentre (left stick click); the layers keep the absolute one.
    // Without the head in the game's camera (Settings::GameCameraHead off, the default) the camera
    // stays on its own heading (level in the yaw view) and the renderer applies the whole head
    // pose to every draw (fast/vr/vr_head.h, BeginPresentedView).
    const bool withHead = settings.GameCameraHead;
    const Fast::Vr::Pose identity;
    const Fast::Vr::Pose gameHead = withHead ? Fast::Vr::GameHead(head.Head) : identity;
    const float localForward[3] = {0.0F, 0.0F, -1.0F}, localUp[3] = {0.0F, 1.0F, 0.0F};
    float headForward[3], headUp[3];
    Fast::Vr::Rotate(gameHead.Orientation, localForward, headForward);
    Fast::Vr::Rotate(gameHead.Orientation, localUp, headUp);
    const Vec3 newForward = toWorld(headForward);
    const Vec3 newUp = toWorld(headUp);
    Vec3 newEye = eye;
    if (withHead && settings.Positional && Fast::Vr::UnitsPerMetre() > 0.0F) {
        // The head in the game's camera: its whole offset from the recentre, from the anchor
        float offset[3] = {gameHead.Position[0], gameHead.Position[1], gameHead.Position[2]};
        for (float &axis : offset) axis = std::fmax(-1.5F, std::fmin(1.5F, axis));   // metres
        newEye = (firstPerson ? gBodyAnchor : eye) + toWorld(offset) * Fast::Vr::UnitsPerMetre();
    }
    const Vec3 newAt = newEye + newForward * distance;

    // First person: the left stick walks where the head looks. The head's heading in the world
    // (the body's basis turned by the head relative to the recentre), and the game camera's, give
    // the stick's turn: stick' = W . (gameRight, gameForward), W = headRight x + headForward y.
    if (firstPerson) {
      const Fast::Vr::Pose centre = Fast::Vr::RecenterPose();
      const float inverse[4] = {-centre.Orientation[0], -centre.Orientation[1], -centre.Orientation[2],
                                centre.Orientation[3]};
      float headForwardLocal[3];
      const float back[3] = {0.0F, 0.0F, -1.0F};
      float absoluteForward[3];
      Fast::Vr::Rotate(head.Head.Orientation, back, absoluteForward);
      Fast::Vr::Rotate(inverse, absoluteForward, headForwardLocal);
      Vec3 headForward = toWorld(headForwardLocal);
      headForward.y = 0.0F;
      Vec3 cameraForward{gameForward.x, 0.0F, gameForward.z};
      const float headLength = Length(headForward), cameraLength = Length(cameraForward);
      if (headLength > 1.0e-3F && cameraLength > 1.0e-3F) {
        headForward = headForward * (1.0F / headLength);
        cameraForward = cameraForward * (1.0F / cameraLength);
        // vr.cfg walk_direction = hand: the stick walks the way the left hand - the stick's own - points, level; a
        // hand pointing nearly straight up or down, or not tracked, leaves it to the head
        Vec3 walkForward = headForward;
        bool walkByHand = false;
        if (Fast::Vr::CurrentSettings().WalkByHand) {
          Fast::Vr::HandSample hand;
          if (Fast::Vr::LatestHand(Fast::Vr::kLeftHand, &hand) && hand.Valid) {
            float handForwardAbsolute[3], handForwardLocal[3];
            Fast::Vr::Rotate(hand.AimValid ? hand.Aim.Orientation : hand.Grip.Orientation, back, handForwardAbsolute);
            Fast::Vr::Rotate(inverse, handForwardAbsolute, handForwardLocal);
            Vec3 handForward = toWorld(handForwardLocal);
            handForward.y = 0.0F;
            if (const float handLength = Length(handForward); handLength > 0.35F)
              walkForward = handForward * (1.0F / handLength), walkByHand = true;
          }
        }
        const Vec3 walkRight{-walkForward.z, 0.0F, walkForward.x};
        const Vec3 cameraRight{-cameraForward.z, 0.0F, cameraForward.x};
        // Master Quest: your right is the mirrored world's left, and the game mirrors the Circle Pad's
        // x as well - the cross terms change sign: the stick turned by the head's own turn, as normal
        gStick[0].store(Dot(walkRight, cameraRight));
        gStick[1].store(Dot(walkForward, cameraRight) * mirrorX);
        gStick[2].store(Dot(walkRight, cameraForward) * mirrorX);
        gStick[3].store(Dot(walkForward, cameraForward));
        // Majora's Mask VR: Link faces where you look (talking, checking and Navi go by your gaze) -
        // here while he stands (no stick, on the ground, not climbing, swimming, riding, hurt or
        // Z-targeting); walking, the game's own steering keeps him going where the stick says. Carrying, only with
        // Princess Ruto in his arms: a door he stands at then counts as before him when it is looked at (the door's
        // own test is his facing), so that A opens it and she goes through with him
        // (oot3d_vr_input.cpp)
        {
          const uint32_t play = state.r[0] - kPlayViewOffset;
          uint32_t player = 0U, flags1 = 0U, speedBits = 0U;
          uint16_t bgCheck = 0U;
          Fast::Vr::ControllerState controls;
          if (memory.Read32(play + kPlayPlayerHead, &player) && player != 0U && memory.Read32(player + 0x1710U, &flags1) &&
              memory.Read32(player + 0x6CU, &speedBits) && memory.Read16(player + 0x90U, &bgCheck) &&
              Fast::Vr::LatestControllers(&controls) &&
              std::hypot(controls.LeftStick[0], controls.LeftStick[1]) < 0.25F &&
              std::fabs(std::bit_cast<float>(speedBits)) < 0.1F && (bgCheck & 1U) != 0U &&
              (flags1 & (0x00200000U | 0x00002000U | 0x08000000U | 0x00800000U | 0x04000000U | 0x20000000U |
                         0x40030010U | (VrRutoCarried() ? 0U : 0x00000800U))) == 0U) {
            const auto yaw = static_cast<uint16_t>(static_cast<int16_t>(
                std::lround(std::atan2(headForward.x, headForward.z) * 32768.0F / kPi)));
            (void)memory.Write16(player + kActorShapeYaw, yaw);
            (void)memory.Write16(player + 0x36U, yaw);
            (void)memory.Write16(player + 0x2220U, yaw);
          }
        }
        // TRIAEVUM_VR_FP_TRACE=1: Link's head, the body's and the head's headings (OoT yaw,
        // degrees), twice a second, to check that he walks where the head looks
        static const bool trace = std::getenv("TRIAEVUM_VR_FP_TRACE") != nullptr;
        static unsigned traced = 0U;
        if (trace && (traced++ % 15U) == 0U)
          std::fprintf(stderr, "TRIAEVUM_VR fp head %.1f %.1f %.1f body %.1f look %.1f camera %.1f walk %.1f (%s)\n",
                       eye.x, eye.y, eye.z, gBodyYaw * 180.0F / kPi,
                       std::atan2(headForward.x, headForward.z) * 180.0F / kPi,
                       std::atan2(cameraForward.x, cameraForward.z) * 180.0F / kPi,
                       std::atan2(walkForward.x, walkForward.z) * 180.0F / kPi, walkByHand ? "the hand" : "the head");
      }
    }

    const uint32_t scratch = state.r[13] - kScratchBelowStack;
    if (!WriteVec(memory, scratch, newEye) || !WriteVec(memory, scratch + 12U, newAt) ||
        !WriteVec(memory, scratch + 24U, newUp))
        return;
    state.r[1] = scratch;
    state.r[2] = scratch + 12U;
    state.r[3] = scratch + 24U;
    {
        std::scoped_lock lock(gSubmittedViewMutex);
        gSubmittedView = {newEye, newAt, newUp, true};
    }
    Fast::Vr::NoteAppliedPose(withHead ? head.Head : Fast::Vr::RecenterPose());
    Fast::Vr::TraceOrder("camera", Fast::Vr::LastApplied().Serial);

    static uint64_t applied = 0;
    if (++applied == 1U || applied % 1800U == 0U)
        std::fprintf(stderr,
                     "TRIAEVUM_VR view %llu: game eye %.1f,%.1f,%.1f at %.1f,%.1f,%.1f -> eye %.1f,%.1f,%.1f "
                     "forward %.3f,%.3f,%.3f\n",
                     static_cast<unsigned long long>(applied), eye.x, eye.y, eye.z, at.x, at.y, at.z, newEye.x,
                     newEye.y, newEye.z, newForward.x, newForward.y, newForward.z);
}

bool VrPickupPathClear(oot3d::recomp::a32::MemoryBus &memory, uint32_t play, uint32_t actor, const float centre[3]) {
    uint32_t frame = 0U, header = 0U;
    if (!memory.Read32(play + 0xF8U, &frame) || !memory.Read32(play + 0xA98U, &header) || !header) return false;
    const Vec3 target{centre[0], centre[1], centre[2]};
    PickupRay *slot = nullptr;
    for (auto &ray : gPickupRays) {
        const uint32_t age = frame - ray.Frame;
        if (ray.Play != play || ray.Header != header || age > 1U) {
            slot = &ray;
            continue;
        }
        if (ray.Actor != actor) continue;
        // The native range and offer checks in one update can share the same result. Require fresh contact
        // next tick, and a fresh ray if the actor moved more than two units or a previous check was blocked.
        if (Length(target - ray.Centre) <= 2.0F && (ray.Pending || ray.Clear || age == 0U)) return ray.Clear;
        slot = &ray;
        break;
    }
    if (slot) *slot = PickupRay{play, header, actor, frame, target, true, false};
    return false;
}

void UpdateVrViewBounds(Oot3dNativeGame::NativeA32Process &process) {
    float maxOffset = std::numeric_limits<float>::infinity();
    // BgCheck_AnyLineTest3(colCtx, from, to, hit, &poly, wall, floor, ceiling, one face, &bgId); the
    // play state's collision context at +0xA98 (the hookshot reticle's)
    constexpr uint32_t kAnyLineTest3 = 0x003393ECU;
    constexpr uint32_t kReturn = 0x60000000U;
    constexpr float kWallMargin = 12.0F;   // game units (30 cm, about Link's radius: the near plane is 7) kept from a wall
    constexpr float kEyeMargin = 8.0F;     // Link's eyes kept from what is between them and his body
    constexpr float kEyeFloor = 10.0F;     // and above a floor (the near plane is 7)
    static bool failed = false;
    auto &memory = process.Memory();
    Fast::Vr::HeadState head;
    float tracked[3];
    uint32_t play = 0U, header = 0U, dynaPolys = 0U, player = 0U;
    uint8_t kind = 0U, running = 0U;
    uint16_t polyCount = 0U;
    Vec3 bodyPoint;
    // A running play scene whose collision is loaded: its header, colCtx +0, is replaced while a
    // scene changes, and the dynamic collision's polygons, +0x4C, read with it
    // The script controls Link. Clear play's bounds without calling native collision tests while stowing.
    if (VrStoryCutscene() || failed || !gFirstPerson.load() || !gBody.Valid || !gRawEyeValid || !(gBody.Units > 0.0F) ||
        !Fast::Vr::LatestHead(&head) || !VrTrackingPointToWorld(head.Head.Position, tracked) ||
        !memory.Read32(0x005043E0U, &play) || play == 0U || !memory.Read8(play + kGameStateKind, &kind) || kind != 3U ||
        !memory.Read8(play + kGameStateRunning, &running) || running != 2U || !memory.Read32(play + 0xA98U, &header) ||
        header == 0U || !memory.Read16(header + 14U, &polyCount) || !memory.Read32(play + 0xA98U + 0x4CU, &dynaPolys) ||
        dynaPolys == 0U || !memory.Read32(play + kPlayPlayerHead, &player) || player == 0U ||
        !ReadVec(memory, player + kActorWorldPosition, &bodyPoint)) {
        gPickupRays = {};
        gEyeReach = std::numeric_limits<float>::infinity();
        gEyeLift = 0.0F;
        Fast::Vr::SetHeadBounds(maxOffset, 0.0F);
        return;
    }
    // The calls' arguments below the guest's stack (the game is between frames)
    const auto base = process.PrimaryThreadState();
    const uint32_t sp = (base.r[13] - 0x100U) & ~7U;
    const uint32_t from = sp + 0x40U, to = sp + 0x50U, hit = sp + 0x60U, poly = sp + 0x70U, bgId = sp + 0x74U;
    std::string error;
    // A line test from `a` to `b` (walls, floors, ceilings or the floors alone): where it hits
    const auto lineTest = [&](Vec3 a, Vec3 b, bool floorsOnly, Vec3 *at, bool *clear = nullptr) {
        if (clear) *clear = false;   // A failed query must never approve a pickup.
        auto state = base;
        state.r[13] = sp;
        if (!WriteVec(memory, from, a) || !WriteVec(memory, to, b) || !WriteVec(memory, hit, b) ||
            !memory.Write32(poly, 0U) || !memory.Write32(bgId, 0U) || !memory.Write32(sp, poly) ||
            !memory.Write32(sp + 4U, floorsOnly ? 0U : 1U) || !memory.Write32(sp + 8U, 1U) ||
            !memory.Write32(sp + 0x0CU, floorsOnly ? 0U : 1U) || !memory.Write32(sp + 0x10U, 1U) ||
            !memory.Write32(sp + 0x14U, bgId))
            return false;
        state.r[0] = play + 0xA98U, state.r[1] = from, state.r[2] = to, state.r[3] = hit;
        if (!process.InvokeFunctionWithState(kAnyLineTest3, state, kReturn, &error)) {
            if (clear) return false;   // Keep the camera's own bounds independent of a pickup failure.
            failed = true;
            std::fprintf(stderr, "TRIAEVUM_VR view bounds off: the line test failed: %s\n", error.c_str());
            return false;
        }
        if (clear) *clear = state.r[0] == 0U;
        return state.r[0] != 0U && ReadVec(memory, hit, at);
    };
    // Tests: TRIAEVUM_VR_TEST_LEDGE="<seconds>": that long after the run began (the scripted controls' clock),
    // once, a ledge near Link found with the collision's own line tests - from a floor about his, a floor 50..80
    // units higher 25 units on, a wall between - and Link put 35 units back from it, facing it squarely, held
    // for half a second (the ledge pull-up's view: the script then pushes the stick forward - held into a
    // ledge, he climbs it by himself)
    {
        // "<seconds>:<lowest>:<highest>": other ledge heights, a child's lower; ":<skip>" after them passes
        // over that many ledges first - one within 100 units of a passed one is the same - as some walls are
        // not climbable: a fence; ":<every>" after that: every that many seconds the next ledge round where
        // Link first was, a tour of them with the stick held
        static float ledgeLow = 50.0F, ledgeHigh = 80.0F, ledgeEvery = 0.0F;
        static int ledgeSkip = 0;
        static const float ledgeAfter = [] {
            const char *value = std::getenv("TRIAEVUM_VR_TEST_LEDGE");
            float after = -1.0F;
            if (value != nullptr &&
                std::sscanf(value, "%f:%f:%f:%d:%f", &after, &ledgeLow, &ledgeHigh, &ledgeSkip, &ledgeEvery) < 1)
                after = -1.0F;
            return after;
        }();
        static std::vector<Vec3> ledgesPassed;
        static float nextSearch = ledgeAfter;
        static bool originSet = false;
        static Vec3 origin{};
        static int tried = 0;
        static Vec3 ledgeSpot{};
        static float ledgeYaw = 0.0F;
        static int holdFrames = 0;
        Fast::Vr::HandSample clock;   // Its time: the fake headset's clock, as its scripted controls'
        const float elapsed = ledgeAfter >= 0.0F && Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock)
                                  ? static_cast<float>(clock.Time) : -1.0F;
        if (ledgeAfter >= 0.0F && nextSearch >= 0.0F && elapsed >= 0.0F && elapsed >= nextSearch) {
            nextSearch = ledgeEvery > 0.0F ? elapsed + ledgeEvery : -1.0F;
            if (!originSet) origin = bodyPoint, originSet = true;
            const Vec3 bodyPoint = origin;   // The search: always round where he first was
            const auto floorAt = [&](Vec3 at, float from, float *y) {
                Vec3 hit;
                if (!lineTest(Vec3{at.x, from + 150.0F, at.z}, Vec3{at.x, from - 150.0F, at.z}, true, &hit)) return false;
                *y = hit.y;
                return true;
            };
            bool found = false;
            for (float radius = 40.0F; radius <= 1200.0F && !found && !failed; radius += 20.0F) {
                for (int step = 0; step < 32 && !found && !failed; ++step) {
                    const float angle = static_cast<float>(step) * (2.0F * kPi / 32.0F);
                    const Vec3 dir{std::sin(angle), 0.0F, std::cos(angle)};
                    const Vec3 spot = bodyPoint + dir * radius;
                    float low = 0.0F, high = 0.0F;
                    Vec3 wall;
                    if (!floorAt(spot, bodyPoint.y, &low) || std::fabs(low - bodyPoint.y) > 60.0F) continue;
                    if (!floorAt(spot + dir * 25.0F, low + 100.0F, &high) || high - low < ledgeLow || high - low > ledgeHigh) continue;
                    if (!lineTest(Vec3{spot.x, low + 20.0F, spot.z}, Vec3{spot.x, low + 20.0F, spot.z} + dir * 25.0F, false, &wall)) continue;
                    // The wall's own facing, from two more hits 12 units either side: he walks squarely into
                    // it - along one of the 32 searched directions, at a slant, he only slides along it
                    const Vec3 side{dir.z, 0.0F, -dir.x};
                    Vec3 left, right;
                    const Vec3 at20{spot.x, low + 20.0F, spot.z};
                    if (!lineTest(at20 + side * 12.0F, at20 + side * 12.0F + dir * 40.0F, false, &left) ||
                        !lineTest(at20 - side * 12.0F, at20 - side * 12.0F + dir * 40.0F, false, &right))
                      continue;
                    Vec3 along = left - right;
                    along.y = 0.0F;
                    if (Length(along) < 20.0F) continue;
                    along = along * (1.0F / Length(along));
                    Vec3 face{-along.z, 0.0F, along.x};
                    if (face.x * dir.x + face.z * dir.z < 0.0F) face = face * -1.0F;
                    // An upright, straight face: hit at the same depth low down, high up and at both sides -
                    // a tree's root slopes and curves, and cannot be climbed
                    const auto depthAt = [&](Vec3 from) {
                      Vec3 hit;
                      if (!lineTest(from, from + face * 40.0F, false, &hit)) return -1.0F;
                      return (hit.x - from.x) * face.x + (hit.z - from.z) * face.z;
                    };
                    const Vec3 back = Vec3{wall.x, 0.0F, wall.z} - face * 20.0F;
                    const Vec3 sideways{-face.z, 0.0F, face.x};
                    const float depths[5] = {depthAt(Vec3{back.x, low + 6.0F, back.z}),
                                             depthAt(Vec3{back.x, high - 6.0F, back.z}),
                                             depthAt(Vec3{back.x, low + 20.0F, back.z} + sideways * 15.0F),
                                             depthAt(Vec3{back.x, low + 20.0F, back.z} - sideways * 15.0F),
                                             depthAt(Vec3{back.x, low + 20.0F, back.z})};
                    bool upright = true;
                    for (const float depth : depths) upright = upright && depth >= 0.0F && std::fabs(depth - depths[4]) < 2.5F;
                    if (!upright) continue;
                    // A flat top on both sides, the same height, and a flat run-up 35 units back
                    float topLeft = 0.0F, topRight = 0.0F, runUp = 0.0F;
                    if (!floorAt(left + face * 20.0F, low + 100.0F, &topLeft) || std::fabs(topLeft - high) > 4.0F ||
                        !floorAt(right + face * 20.0F, low + 100.0F, &topRight) || std::fabs(topRight - high) > 4.0F)
                      continue;
                    const Vec3 start = Vec3{wall.x, low, wall.z} - face * 35.0F;
                    if (!floorAt(start, low, &runUp) || std::fabs(runUp - low) > 5.0F) continue;
                    Vec3 blocked;
                    if (lineTest(Vec3{start.x, low + 20.0F, start.z}, Vec3{wall.x, low + 20.0F, wall.z} - face * 2.0F, false, &blocked))
                      continue;
                    bool known = false;
                    for (const Vec3 &passed : ledgesPassed) known = known || Length(passed - wall) < 100.0F;
                    if (known) continue;
                    ledgesPassed.push_back(wall);
                    if (static_cast<int>(ledgesPassed.size()) <= ledgeSkip) {
                      std::fprintf(stderr, "TRIAEVUM_VR test ledge: passing over a %.0f-unit ledge at %.1f %.1f %.1f\n",
                                   high - low, wall.x, low, wall.z);
                      continue;
                    }
                    ledgeSpot = Vec3{start.x, runUp, start.z};
                    ledgeYaw = std::atan2(face.x, face.z);
                    found = true;
                    holdFrames = 15;
                    std::fprintf(stderr, "TRIAEVUM_VR test ledge %d at %.1f s: a %.0f-unit ledge %.0f units from where Link was, at %.1f %.1f %.1f facing %.0f degrees\n",
                                 ++tried, elapsed, high - low, radius, ledgeSpot.x, ledgeSpot.y, ledgeSpot.z, ledgeYaw * 180.0F / kPi);
                }
            }
            if (!found) {
                std::fprintf(stderr, "TRIAEVUM_VR test ledge: none %sfound near %.1f %.1f %.1f\n", tried > 0 ? "more " : "",
                             bodyPoint.x, bodyPoint.y, bodyPoint.z);
                nextSearch = -1.0F;
            }
        }
        if (holdFrames > 0) {
            --holdFrames;
            (void)WriteVec(memory, player + kActorWorldPosition, ledgeSpot);
            const auto yawBits = static_cast<uint16_t>(std::lround(ledgeYaw * 32768.0F / kPi) & 0xFFFF);
            (void)memory.Write16(player + kActorShapeYaw, yawBits);
            gBodyYaw = ledgeYaw;
            bodyPoint = ledgeSpot;
        }
    }
    // Link's eyes (his head) kept out of the ground and walls: underwater, diving, his head dips
    // below his body's collision. From inside his body (his position, 10 units up) to his eyes
    // they stop short of what is between; a floor just below them lifts them (the next frame's,
    // ApplyVrViewSubmission)
    bodyPoint.y += kEyeAnchorHeight;
    float eyeReach = std::numeric_limits<float>::infinity(), eyeLift = 0.0F;
    Vec3 eye = gRawEye;
    {
        const Vec3 toEye = gRawEye - bodyPoint;
        const float span = Length(toEye);
        Vec3 at;
        if (span > 0.5F) {
            const Vec3 beyond = bodyPoint + toEye * ((span + kEyeMargin) / span);
            if (lineTest(bodyPoint, beyond, false, &at)) {
                eyeReach = std::max(0.0F, Length(at - bodyPoint) - kEyeMargin);
                if (span > eyeReach) eye = bodyPoint + toEye * (eyeReach / span);
            }
        }
        if (failed) return;
        if (lineTest(eye, eye - Vec3{0.0F, kEyeFloor, 0.0F}, true, &at)) eyeLift = std::max(0.0F, at.y + kEyeFloor - eye.y);
        if (failed) return;
    }
    gEyeReach = eyeReach;
    gEyeReachFrom = bodyPoint;
    gEyeLift = eyeLift;
    // At most two native collision queries, only after contact, once per request. The source is the eye already
    // constrained by the body-to-head line above. The actor must still pass every pickup check when it updates.
    for (auto &ray : gPickupRays) {
        if (!ray.Pending) continue;
        ray.Pending = false;
        uint32_t frame = 0U;
        if (ray.Play != play || ray.Header != header || !memory.Read32(play + 0xF8U, &frame) || frame - ray.Frame > 1U)
            continue;
        Vec3 at;
        const bool hitWall = lineTest(eye, ray.Centre, false, &at, &ray.Clear);
        static const bool trace = std::getenv("TRIAEVUM_VR_ITEM_GET_TRACE") != nullptr;
        if (trace)
            std::fprintf(stderr, "TRIAEVUM_VR pickup path %08X %s\n", ray.Actor,
                         ray.Clear ? "clear" : (hitWall ? "blocked" : "unknown"));
    }
    // The sword's blade touching a wall: a knock in the hand (Majora's Mask VR's sword wall blocking;
    // the game sparks it when a swing hits)
    {
        float base[3], tip[3];
        bool now = false;
        Vec3 at;
        if (VrSwordBladeWorld(base, tip))
            now = lineTest(Vec3{base[0], base[1], base[2]}, Vec3{tip[0], tip[1], tip[2]}, false, &at);
        if (failed) return;
        // ... and where the drawn sword goes: toward the hand, sliding along what it meets (oot3d_vr_combat.cpp).
        // The wall it meets is the single line test above, its polygon's plane (normal s16 at +0x0A/+0x0C/+0x0E)
        // tested here in plain code. The solver must not make game-code line tests of its own: the calls'
        // arguments are written below the game's stack, and up to ten more calls a frame overwrite it while it
        // is in use, which corrupts the pictures.
        // Remembered while the hand is through it: a blade wholly beyond the wall meets nothing on its own line
        // test - kept while an end of the controller's blade is still behind its face, within a metre
        static bool wallKnown = false;
        static float wallPoint[3] = {}, wallNormal[3] = {};
        const float wallReach = 1.0F * gBody.Units;
        const auto behindWall = [&](const float* end) {
            const float d[3] = {end[0] - wallPoint[0], end[1] - wallPoint[1], end[2] - wallPoint[2]};
            const float behind = d[0] * wallNormal[0] + d[1] * wallNormal[1] + d[2] * wallNormal[2];
            return behind < 0.0F && std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) < wallReach;
        };
        const bool haveBlade = VrSwordBladeWorld(base, tip);
        if (!haveBlade || (!now && wallKnown && !behindWall(base) && !behindWall(tip))) wallKnown = false;
        // What the surface is made of, by the game's own sword rule - its code against scenery, 0x2B9C64: the
        // polygon's surface type's second word & 0xF is its sound kind, 10 wood, 11 soft, else hard; a surface type
        // whose first word's bits 13-17 are 6 gets no clink at all. Read in plain memory as the game's 0x322088 does:
        // the scene's collision header at the context's +0, a moving thing's (bgId under 50, in use) at its slot's
        // +0x58; the header's surface types at +0x20, 8 bytes each, the polygon's type its first u16
        static int wallMaterial = 0;
        if (now) {
            wallKnown = false;
            uint32_t wallPoly = 0U;
            uint16_t n[3] = {};
            if (memory.Read32(poly, &wallPoly) && wallPoly != 0U && memory.Read16(wallPoly + 0x0AU, &n[0]) &&
                memory.Read16(wallPoly + 0x0CU, &n[1]) && memory.Read16(wallPoly + 0x0EU, &n[2])) {
                for (int axis = 0; axis < 3; ++axis)
                    wallNormal[axis] = static_cast<float>(static_cast<int16_t>(n[axis])) / 32767.0F;
                wallPoint[0] = at.x, wallPoint[1] = at.y, wallPoint[2] = at.z;
                const float length = std::sqrt(wallNormal[0] * wallNormal[0] + wallNormal[1] * wallNormal[1] +
                                               wallNormal[2] * wallNormal[2]);
                wallKnown = length > 0.5F && std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z);
                if (wallKnown)
                    for (float &axis : wallNormal) axis /= length;
                const uint32_t colCtx = play + 0xA98U;
                uint32_t bg = 0U, surfaceHeader = 0U, types = 0U, first = 0U, second = 0U;
                uint16_t slotFlags = 0U, type = 0U;
                wallMaterial = 0;
                if (memory.Read32(bgId, &bg) &&
                    (bg == 50U ? memory.Read32(colCtx, &surfaceHeader)
                               : bg < 50U && memory.Read16(colCtx + 0x156CU + bg * 2U, &slotFlags) && (slotFlags & 1U) != 0U &&
                                     memory.Read32(colCtx + bg * 0x6CU + 0x58U, &surfaceHeader)) &&
                    surfaceHeader != 0U && memory.Read32(surfaceHeader + 0x20U, &types) && types != 0U &&
                    memory.Read16(wallPoly, &type) && memory.Read32(types + type * 8U, &first) &&
                    memory.Read32(types + type * 8U + 4U, &second))
                    wallMaterial = ((first << 14U) >> 27U) == 6U ? -1 : static_cast<int>(second & 0xFU);
            }
        }
        // The knock, a blow struck on it - the rebound, the game's clink - and the turn at it: oot3d_vr_combat.cpp
        VrSwordWall wall;
        wall.In = now;
        wall.Known = wallKnown;
        wall.Material = wallMaterial;
        for (int axis = 0; axis < 3; ++axis) wall.Point[axis] = wallPoint[axis], wall.Normal[axis] = wallNormal[axis];
        VrSetSwordWall(wall);
        VrSolveSword([&](const float* a, const float* b) {
            return wallKnown && (behindWall(a) || behindWall(b));   // An end behind the wall's face
        }, wall);
        if (failed) return;
    }
    {
        // The game's own clink, sparks, chips for a blow struck on something hard (VrTakeSwordClink): one game call
        // a frame at most, here between frames - a strike's sound this frame, its sparks the next
        VrSwordClink clink;
        if (VrTakeSwordClink(&clink)) {
            auto call = base;
            call.r[13] = sp;
            const uint32_t pointAt = sp + 0x80U;
            const char *made = "";
            bool ok = WriteVec(memory, pointAt, Vec3{clink.Point[0], clink.Point[1], clink.Point[2]});
            uint32_t function = 0U;
            switch (clink.Call) {
            case 1: function = 0x0036F59CU, call.r[0] = player, call.r[1] = 0x0100010CU, made = "the hard wall-hit sound"; break;
            case 2: function = 0x0036F59CU, call.r[0] = player, call.r[1] = 0x0100010DU, made = "the soft wall-hit sound"; break;
            case 3: function = 0x003661A8U, call.r[0] = play, call.r[1] = pointAt, call.r[2] = 8U, made = "a hard wall's sparks"; break;
            case 4: function = 0x0034E568U, call.r[0] = play, call.r[1] = pointAt, call.r[2] = 8U, made = "a soft wall's sparks"; break;
            case 5:
                function = 0x00323D90U, call.r[0] = play, call.r[1] = pointAt, call.r[2] = player + kActorWorldPosition, call.r[3] = 2U;
                made = "wood chips and knock";
                break;
            case 6: function = 0x00314C28U, call.r[0] = play, call.r[1] = pointAt, call.r[2] = 8U, made = "a shield's sparks and ring"; break;
            // The ring alone - the sound 0x00314C28 plays (0x010000FA) without its sparks
            case 7: function = 0x0036F59CU, call.r[0] = player, call.r[1] = 0x010000FAU, made = "a shield's ring"; break;
            default: ok = false; break;
            }
            ok = ok && function != 0U && process.InvokeFunctionWithState(function, call, kReturn, &error);
            static const bool trace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
            if (trace || !ok)
                std::fprintf(stderr, "TRIAEVUM_VR the sword's clink: %s at %.1f %.1f %.1f (the game's 0x%08X): %s %s\n", made,
                             clink.Point[0], clink.Point[1], clink.Point[2], function, ok ? "made" : "failed", ok ? "" : error.c_str());
        }
    }
    // Majora's Mask VR's blocked swing: a wall between the head and the blade's base, or the base
    // further than 1.1 m (its "max item reach") from the head - no swing then
    {
        float base[3], tip[3];
        bool walled = false, outOfReach = false;
        if (VrSwordBladeWorld(base, tip)) {
            const Vec3 head{tracked[0], tracked[1], tracked[2]}, blade{base[0], base[1], base[2]};
            Vec3 at;
            walled = lineTest(head, blade, false, &at);
            if (failed) return;
            outOfReach = Length(blade - head) > 1.1F * gBody.Units;
        }
        VrSetSwordBlocked(walled, outOfReach);
    }
    // A Bombchu in hand: the floor just below the dominant hand (at most 12 units, 30 cm), if
    // nothing stands between Link and it (oot3d_vr_combat.cpp puts it down there)
    if (VrBombchuInHand()) {
        Fast::Vr::HandSample hand;
        float handWorld[3];
        bool valid = false;
        Vec3 floor;
        if (Fast::Vr::LatestHand(Fast::Vr::DominantHand(), &hand) && hand.Valid &&
            VrTrackingPointToWorld(hand.Grip.Position, handWorld)) {
            const Vec3 at{handWorld[0], handWorld[1], handWorld[2]};
            Vec3 wall;
            valid = lineTest(at + Vec3{0.0F, 6.0F, 0.0F}, at - Vec3{0.0F, 12.0F, 0.0F}, true, &floor) &&
                    !failed && !lineTest(bodyPoint, floor + Vec3{0.0F, 4.0F, 0.0F}, false, &wall);
        }
        if (failed) return;
        const float point[3] = {floor.x, floor.y, floor.z};
        VrSetBombchuPlace(valid, point);
    }
    // The Megaton Hammer's blow at the floor (VrHammerBlowFalling, oot3d_vr_combat.h): the line from its handle to its
    // head - the game's own meleeWeaponInfo[0] (+0x22C0, +0x22A8) while its window is open - reached 60 cm further down
    // (a standing slam that ends about knee-high finds the floor: the real one is never hit), against floors. Where it
    // lands, struck as the game's hammer swing strikes (its frame 7, 0x4C2C9C): the quake (0x36F5D8: 7 units, 20 frames,
    // speed 27767), the hammer's flag the actors answer (play+0x208E = 4: what is stunned, flipped or broken by it),
    // its sound on Link (0x10000FC) and the white ring where it lands (EffectSsBlast 0x35B9D4)
    {
        float handle[3], head[3];
        if (VrHammerBlowFalling(handle, head)) {
            int8_t weaponState = 0;
            Vec3 handleAt{handle[0], handle[1], handle[2]}, headAt{head[0], head[1], head[2]};
            if (memory.Read8(player + 0x2227U, reinterpret_cast<uint8_t *>(&weaponState)) && weaponState > 0) {
                Vec3 gameBase, gameTip;
                if (ReadVec(memory, player + 0x22C0U, &gameBase) && ReadVec(memory, player + 0x22A8U, &gameTip) &&
                    Length(gameTip - gameBase) > 1.0F)
                    handleAt = gameBase, headAt = gameTip;
            }
            Vec3 floor;
            const bool struck = lineTest(handleAt, headAt - Vec3{0.0F, 0.60F * gBody.Units, 0.0F}, true, &floor);
            if (failed) return;
            static const bool trace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
            if (trace)
                std::fprintf(stderr, "TRIAEVUM_VR hammer blow coming down: head %.1f units over Link's feet (handle %.1f)%s\n",
                             headAt.y - bodyPoint.y + kEyeAnchorHeight, handleAt.y - bodyPoint.y + kEyeAnchorHeight,
                             struck ? ": the floor struck" : "");
            if (struck) {
                VrHammerStruck();
                auto call = base;
                call.r[13] = sp;
                call.r[0] = play, call.r[1] = 7U, call.r[2] = 20U, call.r[3] = 27767U;
                bool done = process.InvokeFunctionWithState(0x0036F5D8U, call, kReturn, &error);
                (void)memory.Write8(play + 0x208EU, 4U);
                call = base;
                call.r[13] = sp;
                call.r[0] = player, call.r[1] = 0x010000FCU;
                done = done && process.InvokeFunctionWithState(0x0036F59CU, call, kReturn, &error);
                // The ring's place and its zero speed and acceleration above the calls' stack
                const uint32_t ringAt = sp + 0x80U, zero = sp + 0x90U;
                if (WriteVec(memory, ringAt, floor) && WriteVec(memory, zero, Vec3{0.0F, 0.0F, 0.0F})) {
                    call = base;
                    call.r[13] = sp;
                    call.r[0] = play, call.r[1] = ringAt, call.r[2] = zero, call.r[3] = zero;
                    done = done && process.InvokeFunctionWithState(0x0035B9D4U, call, kReturn, &error);
                }
                if (!done) std::fprintf(stderr, "TRIAEVUM_VR the hammer's ground shake failed: %s\n", error.c_str());
                else std::fprintf(stderr, "TRIAEVUM_VR the hammer struck the floor at %.0f, %.0f, %.0f: the ground shakes\n",
                                  floor.x, floor.y, floor.z);
            }
        }
    }
    // The head's offset from the eyes (what room-scale's walking has not taken up: its lean),
    // stopped short of a wall, floor or ceiling
    const Vec3 linkEye = gLinkEyeValid ? gLinkEye : gBody.Eye;
    const Vec3 offset = Vec3{tracked[0], tracked[1], tracked[2]} - linkEye;
    const float length = Length(offset);
    float reach = length;
    if (length > 0.5F) {
        Vec3 at;
        if (lineTest(linkEye, linkEye + offset * ((length + kWallMargin) / length), false, &at)) {
            reach = std::max(0.0F, Length(at - linkEye) - kWallMargin);
            maxOffset = reach / gBody.Units;
        }
        if (failed) return;
    }
    Fast::Vr::SetHeadBounds(maxOffset, 0.0F);
    // TRIAEVUM_VR_BOUNDS_TRACE=1: the bounds when they change
    static const bool trace = std::getenv("TRIAEVUM_VR_BOUNDS_TRACE") != nullptr;
    static bool lastLimited = false, lastEye = false;
    const bool limited = std::isfinite(maxOffset), eyeHeld = std::isfinite(eyeReach) || eyeLift > 0.0F;
    if (trace && (limited != lastLimited || eyeHeld != lastEye))
        std::fprintf(stderr, "TRIAEVUM_VR view bounds: head %.1f units from the eyes, %s; eyes %s (lifted %.1f)\n",
                     length, limited ? ("a wall: at most " + std::to_string(reach) + " units").c_str() : "no wall",
                     std::isfinite(eyeReach) ? ("held " + std::to_string(eyeReach) + " units from the body").c_str()
                                             : "free",
                     eyeLift);
    lastLimited = limited, lastEye = eyeHeld;
}

void VrTestWarp(Oot3dNativeGame::NativeA32Process &process) {
    // Tests: TRIAEVUM_VR_TEST_WARP="<entrance hex>:<adult|child>:<seconds>": once first person has
    // been on that long, Link goes there (the game's own transition, as the developer warp's; the
    // age through the play state's age on load, +0x5C00). Nothing is saved.
    struct Request {
        int Entrance = -1, Age = -1;
        float After = 0.0F;
    };
    static const Request request = [] {
        Request out;
        const char *text = std::getenv("TRIAEVUM_VR_TEST_WARP");
        char age[8] = {};
        unsigned entrance = 0U;
        if (text != nullptr && std::sscanf(text, "%x:%7[a-z]:%f", &entrance, age, &out.After) == 3) {
            out.Entrance = static_cast<int>(entrance);
            out.Age = std::string(age) == "child" ? 1 : 0;
        }
        return out;
    }();
    static bool done = false;
    static std::chrono::steady_clock::time_point since{}, warped{};
    // TRIAEVUM_VR_TEST_PLACE="<x>,<y>,<z>,<yaw degrees>:<seconds>": that long after the warp, Link is
    // put there facing that way (OoT yaw: 0 faces +z) - held for a second; the view follows him (his
    // jump is an arrival: the body takes his facing). More of them after a ';'
    struct Place {
        bool Wanted = false, Told = false;
        float X = 0.0F, Y = 0.0F, Z = 0.0F, Yaw = 0.0F, After = 0.0F;
    };
    static std::vector<Place> places = [] {
        std::vector<Place> all;
        for (const char *text = std::getenv("TRIAEVUM_VR_TEST_PLACE"); text != nullptr;) {
            Place out;
            out.Wanted = std::sscanf(text, "%f,%f,%f,%f:%f", &out.X, &out.Y, &out.Z, &out.Yaw, &out.After) == 5;
            if (out.Wanted) all.push_back(out);
            text = std::strchr(text, ';');
            if (text != nullptr) ++text;
        }
        if (all.empty()) all.emplace_back();
        return all;
    }();
    // TRIAEVUM_VR_TEST_SOUND_SCAN=<seconds>: that long after the start, guest memory searched once for the
    // sound archive player's ten SoundPlayers (their playable counts 3,3,5,4,2,1,2,1,6,16 in a row, from the
    // CSAR's player table), each match's stride and its first player's words printed
    {
        static const float scanAt = [] {
            const char *text = std::getenv("TRIAEVUM_VR_TEST_SOUND_SCAN");
            return text != nullptr ? std::strtof(text, nullptr) : -1.0F;
        }();
        static const auto started = std::chrono::steady_clock::now();
        static bool scanned = false;
        if (scanAt >= 0.0F && !scanned &&
            std::chrono::duration<float>(std::chrono::steady_clock::now() - started).count() >= scanAt) {
            scanned = true;
            auto &memory = process.Memory();
            static constexpr uint32_t kCounts[10] = {3U, 3U, 5U, 4U, 2U, 1U, 2U, 1U, 6U, 16U};
            int found = 0;
            for (const auto &[from, to] : {std::pair<uint32_t, uint32_t>{0x00100000U, 0x00800000U},
                                           std::pair<uint32_t, uint32_t>{0x08000000U, 0x40000000U}}) {
                for (uint32_t at = from; at < to && found < 8; at += 4U) {
                    uint32_t word = 0U;
                    if (!memory.Read32(at, &word)) {
                        at = (at | 0xFFFU);   // An unmapped page: the next
                        at -= 3U;
                        continue;
                    }
                    if (word != 16U) continue;
                    for (uint32_t stride = 8U; stride <= 0x400U && at >= 9U * stride; stride += 4U) {
                        bool all = true;
                        // Loosely: BGM's 6 and the environment's 5 and the enemies' 4 before it
                        for (int index : {8, 3, 2}) {
                            uint32_t value = 0U;
                            all = all && memory.Read32(at - static_cast<uint32_t>(9 - index) * stride, &value) &&
                                  value == kCounts[index];
                        }
                        if (!all) continue;
                        ++found;
                        const uint32_t first = at - 9U * stride;
                        std::string words;
                        for (uint32_t offset = 0U; offset < 0x60U; offset += 4U) {
                            uint32_t value = 0U;
                            (void)memory.Read32(first - 0x30U + offset, &value);
                            char text[16];
                            std::snprintf(text, sizeof(text), " %08X", value);
                            words += text;
                        }
                        std::fprintf(stderr, "TRIAEVUM_VR test sound scan: counts at %08X, stride 0x%X; words from -0x30:%s\n",
                                     first, stride, words.c_str());
                        // Who points at the array (its first player, 0x24 before its count) and, in the
                        // code's data, at the object holding that pointer (within 0x400 before it)
                        if (stride != 0x48U) continue;
                        const uint32_t array = first - 0x24U;
                        std::vector<uint32_t> holders;
                        for (uint32_t look = 0x08000000U; look < 0x40000000U && holders.size() < 40U; look += 4U) {
                            uint32_t value = 0U;
                            if (!memory.Read32(look, &value)) {
                                look = (look | 0xFFFU) - 3U;
                                continue;
                            }
                            if (value <= array && array - value < 0x2000U) {
                                holders.push_back(look);
                                std::fprintf(stderr, "TRIAEVUM_VR test sound scan: %08X (the array %08X - 0x%X) is held at %08X\n",
                                             value, array, array - value, look);
                            }
                        }
                        for (uint32_t look = 0x00100000U; look < 0x00800000U; look += 4U) {
                            uint32_t value = 0U;
                            if (!memory.Read32(look, &value)) {
                                look = (look | 0xFFFU) - 3U;
                                continue;
                            }
                            if (value <= array && array - value < 0x2000U)
                                std::fprintf(stderr, "TRIAEVUM_VR test sound scan: static %08X -> %08X (the array - 0x%X)\n", look,
                                             value, array - value);
                            for (const uint32_t holder : holders)
                                if (value <= holder && holder - value < 0x400U)
                                    std::fprintf(stderr, "TRIAEVUM_VR test sound scan: static %08X -> %08X (holder %08X at +0x%X)\n",
                                                 look, value, holder, holder - value);
                        }
                    }
                }
            }
            std::fprintf(stderr, "TRIAEVUM_VR test sound scan: done, %d found\n", found);
        }
    }
    // TRIAEVUM_VR_TEST_PEEK="<address hex>:<bytes hex>,...": those guest bytes printed whenever they change. An
    // address after p counts from the play state, one after l from Link.
    {
        struct Peek { char From; unsigned Address, Size; std::vector<uint8_t> Last; };
        static std::vector<Peek> peeks = [] {
            std::vector<Peek> list;
            for (const char *text = std::getenv("TRIAEVUM_VR_TEST_PEEK"); text != nullptr && *text != '\0';) {
                Peek one{*text == 'p' || *text == 'l' ? *text++ : '\0', 0U, 0U, {}};
                if (std::sscanf(text, "%x:%x", &one.Address, &one.Size) == 2 && one.Size > 0U && one.Size <= 0x100U) list.push_back(one);
                text = std::strchr(text, ',');
                if (text != nullptr) ++text;
            }
            return list;
        }();
        for (auto &peek : peeks) {
            uint32_t base = 0U;
            if (peek.From != '\0' && (!process.Memory().Read32(0x005043E0U, &base) || base == 0U)) continue;
            if (peek.From == 'l' && (!process.Memory().Read32(base + kPlayPlayerHead, &base) || base == 0U)) continue;
            std::vector<uint8_t> now(peek.Size, 0U);
            for (unsigned index = 0U; index < peek.Size; ++index) (void)process.Memory().Read8(base + peek.Address + index, &now[index]);
            if (now == peek.Last) continue;
            peek.Last = now;
            std::string line;
            char hex[4];
            for (unsigned index = 0U; index < peek.Size; ++index) {
                std::snprintf(hex, sizeof(hex), "%02X%s", now[index], index % 16U == 15U ? "|" : " ");
                line += hex;
            }
            std::fprintf(stderr, "TRIAEVUM_VR peek %s%08X: %s\n", peek.From == 'p' ? "play+" : peek.From == 'l' ? "Link+" : "", peek.Address,
                         line.c_str());
        }
    }
    // TRIAEVUM_VR_TEST_GL_HEAP=<seconds>: the game's graphics heap (ReadVrGraphicsHeap) that often, whether
    // or not it changed
    {
        static const double every = [] {
            const char *text = std::getenv("TRIAEVUM_VR_TEST_GL_HEAP");
            return text != nullptr ? std::max(0.25, std::strtod(text, nullptr)) : -1.0;
        }();
        static auto last = std::chrono::steady_clock::time_point{};
        const auto now = std::chrono::steady_clock::now();
        VrGraphicsHeap heap;
        if (every > 0.0 && std::chrono::duration<double>(now - last).count() >= every &&
            ReadVrGraphicsHeap(process.Memory(), &heap)) {
            last = now;
            std::fprintf(stderr, "TRIAEVUM_VR test graphics heap: %.0f KB free (largest %.0f KB, %u free blocks), %u held\n",
                         heap.FreeBytes / 1024.0, heap.Largest / 1024.0, heap.FreeBlocks, heap.Live);
        }
    }
    // TRIAEVUM_VR_TEST_FIND_ACTOR="<id hex>": every actor of that id in the area listed once (its place and
    // parameters, how far from Link) - to put him beside one (a grotto's hole: Door_Ana, 0x9B)
    {
        static const int findId = [] {
            const char *text = std::getenv("TRIAEVUM_VR_TEST_FIND_ACTOR");
            return text != nullptr ? static_cast<int>(std::strtol(text, nullptr, 16)) : -1;
        }();
        struct Seen {
            uint32_t Actor;
            Vec3 At;
            int Times;
        };
        static std::vector<Seen> listed;   // Again when one has moved away, up to four times: a late start moves some
        static int listedScene = -1;
        auto &memory = process.Memory();
        uint32_t play = 0U, player = 0U;
        Vec3 link;
        if (findId >= 0 && gFirstPerson.load() && memory.Read32(0x005043E0U, &play) && play != 0U &&
            memory.Read32(play + kPlayPlayerHead, &player) && player != 0U &&
            ReadVec(memory, player + kActorWorldPosition, &link)) {
            const int scene = VrCurrentScene(memory);
            if (scene != listedScene) listedScene = scene, listed.clear();
            for (uint32_t category = 0U; category < OOT3D_ACTOR_CATEGORY_COUNT; ++category) {
                uint32_t actor = 0U;
                (void)memory.Read32(play + OOT3D_ACTOR_CONTEXT_PLAY_OFFSET + offsetof(Oot3dActorContext, lists) +
                                        category * sizeof(Oot3dActorListEntry) + offsetof(Oot3dActorListEntry, head),
                                    &actor);
                for (int guard = 0; actor != 0U && guard < 400; ++guard) {
                    uint16_t id = 0U, params = 0U;
                    Vec3 at;
                    const auto known = std::find_if(listed.begin(), listed.end(), [&](const Seen& s) { return s.Actor == actor; });
                    if (memory.Read16(actor, &id) && id == findId && memory.Read16(actor + 0x1CU, &params) &&
                        ReadVec(memory, actor + kActorWorldPosition, &at) &&
                        (known == listed.end() || (known->Times < 4 && Length(at - known->At) > 25.0F))) {
                        if (known == listed.end()) listed.push_back({actor, at, 1});
                        else known->At = at, ++known->Times;
                        std::fprintf(stderr, "TRIAEVUM_VR test find actor: 0x%03X in scene %d at %.1f %.1f %.1f (params %04X), "
                                     "%.0f units from Link at %.1f %.1f %.1f, memory %08X\n", findId, scene, at.x, at.y, at.z, params,
                                     Length(at - link), link.x, link.y, link.z, actor);
                    }
                    if (!memory.Read32(actor + 0x130U, &actor)) break;
                }
            }
        }
    }
    // TRIAEVUM_VR_TEST_PLACE_AT="<x>,<y>,<z>,<yaw degrees>:<seconds>": the same, that long after the run began
    // (the scripted controls' clock) - after the game's own warps (a boss fight from the bed's menu)
    {
        static const Place at = [] {
            Place out;
            const char *text = std::getenv("TRIAEVUM_VR_TEST_PLACE_AT");
            out.Wanted = text != nullptr &&
                         std::sscanf(text, "%f,%f,%f,%f:%f", &out.X, &out.Y, &out.Z, &out.Yaw, &out.After) == 5;
            return out;
        }();
        static const auto begun = std::chrono::steady_clock::now();
        static float placedAt = -1.0F;   // From the first moment Link is in play after that time, for a second
        const float elapsed = std::chrono::duration<float>(std::chrono::steady_clock::now() - begun).count();
        uint32_t play = 0U, player = 0U;
        if (at.Wanted && elapsed >= at.After && (placedAt < 0.0F || elapsed <= placedAt + 1.0F) && gFirstPerson.load() &&
            process.Memory().Read32(0x005043E0U, &play) && play != 0U && process.Memory().Read32(play + kPlayPlayerHead, &player) &&
            player != 0U) {
            if (placedAt < 0.0F) placedAt = elapsed;
            (void)WriteVec(process.Memory(), player + kActorWorldPosition, Vec3{at.X, at.Y, at.Z});
            // And where he was the frame before: the game's collision checks his move from there - across a
            // wall it would stop him short of the place
            (void)WriteVec(process.Memory(), player + 0x108U, Vec3{at.X, at.Y, at.Z});
            (void)process.Memory().Write16(player + kActorShapeYaw,
                                           static_cast<uint16_t>(static_cast<int16_t>(std::lround(at.Yaw * 65536.0F / 360.0F))));
            gBodyYaw = at.Yaw * kPi / 180.0F;
            static bool told = false;
            if (!told) {
                told = true;
                std::fprintf(stderr, "TRIAEVUM_VR test place at %.0f s: Link put at %.1f, %.1f, %.1f\n", elapsed, at.X, at.Y, at.Z);
            }
        }
    }
    // TRIAEVUM_VR_TEST_HEALTH="<seconds>:<health>": Link's health (16 a heart: the save's s16 at +0x44) set
    // once, that long after the run began (the low-health alarm's test)
    {
        static float at = -1.0F;
        static int health = 0;
        static const bool wanted = [] {
            const char *text = std::getenv("TRIAEVUM_VR_TEST_HEALTH");
            return text != nullptr && std::sscanf(text, "%f:%d", &at, &health) == 2;
        }();
        static const auto begun = std::chrono::steady_clock::now();
        static bool done = false;
        if (wanted && !done && std::chrono::duration<float>(std::chrono::steady_clock::now() - begun).count() >= at) {
            done = true;
            (void)process.Memory().Write16(kSaveContext + 0x44U, static_cast<uint16_t>(health));
            std::fprintf(stderr, "TRIAEVUM_VR test health: %d\n", health);
        }
    }
    // TRIAEVUM_VR_TEST_SET_AT="<seconds>:<key>=<value>[;...]": a VR setting changed as the menu would, that long
    // after the run began (tests of a change in play: MSAA's, for the pipelines made ahead)
    {
        struct Change {
            float After = 0.0F;
            std::string Key, Value;
            bool Done = false;
        };
        static std::vector<Change> changes = [] {
            std::vector<Change> out;
            const char *text = std::getenv("TRIAEVUM_VR_TEST_SET_AT");
            for (std::string rest = text != nullptr ? text : ""; !rest.empty();) {
                const size_t end = rest.find(';');
                const std::string item = rest.substr(0, end);
                rest = end == std::string::npos ? std::string{} : rest.substr(end + 1);
                const size_t colon = item.find(':'), equals = item.find('=');
                if (colon == std::string::npos || equals == std::string::npos || equals < colon) continue;
                out.push_back({std::strtof(item.substr(0, colon).c_str(), nullptr), item.substr(colon + 1, equals - colon - 1),
                               item.substr(equals + 1)});
            }
            return out;
        }();
        static const auto begun = std::chrono::steady_clock::now();
        const float elapsed = std::chrono::duration<float>(std::chrono::steady_clock::now() - begun).count();
        for (auto &change : changes)
            if (!change.Done && elapsed >= change.After) {
                change.Done = true;
                const bool ok = Fast::Vr::SetSetting(change.Key, change.Value);
                std::fprintf(stderr, "TRIAEVUM_VR test setting at %.0f s: %s = %s%s\n", elapsed, change.Key.c_str(),
                             change.Value.c_str(), ok ? "" : " (refused)");
            }
    }
    // The resolution test (Fast::Vr::StartResolutionTest): TRIAEVUM_VR_RES_SWEEP=<seconds> arms it once, that long
    // after the run began (1: as soon as play is on screen); while it is active, where it measures - first-person
    // play only, so a cutscene or the cinema stops it
    {
        static const float sweepAfter = [] {
            const char *text = std::getenv("TRIAEVUM_VR_RES_SWEEP");
            return text != nullptr && text[0] != '\0' && text[0] != '0' ? std::max(0.0F, std::strtof(text, nullptr)) : -1.0F;
        }();
        static const auto begun = std::chrono::steady_clock::now();
        static bool sweepArmed = false;
        if (sweepAfter >= 0.0F && !sweepArmed &&
            std::chrono::duration<float>(std::chrono::steady_clock::now() - begun).count() >= sweepAfter) {
            sweepArmed = true;
            Fast::Vr::StartResolutionTest("TRIAEVUM_VR_RES_SWEEP");
        }
        auto &memory = process.Memory();
        uint32_t play = 0U, player = 0U, age = 0U;
        uint8_t room = 0U;
        Vec3 link;
        if (Fast::Vr::ResolutionTestActive() && gFirstPerson.load() && !Fast::Vr::GameCinema() &&
            memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read32(play + kPlayPlayerHead, &player) &&
            player != 0U && ReadVec(memory, player + kActorWorldPosition, &link) &&
            memory.Read32(kSaveLinkAgeAddress, &age)) {
            (void)memory.Read8(play + OOT3D_CURRENT_ROOM_PLAY_OFFSET, &room);
            Fast::Vr::NoteResolutionTestPlace(VrCurrentScene(memory), room, static_cast<int>(age), link.x, link.y, link.z);
        }
    }
    // TRIAEVUM_VR_TEST_RESPAWN="<row>:<player params hex>:<seconds>[:<seconds>...]": that long after first person
    // is on (each time), Link's place is kept as a respawn row (Gameplay_SetupRespawnPoint 0x36C494: row 1 the
    // return row, 2 the top row) with those player params, and the next frame the game respawns him there through
    // that row (respawnFlag +0x14EC = row + 1, the transition to its entrance), as Farore's Wind's return does: the
    // params' start mode (0x5FF a warp song's arrival, 0x6FF Farore's Wind's) is how he appears
    {
        struct Respawn {
            int Row = -1;
            uint32_t Params = 0U;
            std::vector<float> At;
        };
        static const Respawn respawn = [] {
            Respawn out;
            const char *text = std::getenv("TRIAEVUM_VR_TEST_RESPAWN");
            int row = 0;
            unsigned params = 0U;
            int used = 0;
            if (text != nullptr && std::sscanf(text, "%d:%x%n", &row, &params, &used) == 2) {
                out.Row = row, out.Params = params;
                for (const char *p = text + used; *p == ':';) {
                    char *end = nullptr;
                    out.At.push_back(std::strtof(p + 1, &end));
                    if (end == p + 1) break;
                    p = end;
                }
            }
            return out;
        }();
        static size_t next = 0U;
        static int stage = 0;
        static std::chrono::steady_clock::time_point firstPersonSince{};
        if (respawn.Row >= 0 && next < respawn.At.size()) {
            auto &memory = process.Memory();
            uint32_t play = 0U;
            std::string error;
            if (!gFirstPerson.load() || !memory.Read32(0x005043E0U, &play) || play == 0U) {
                if (stage == 0) firstPersonSince = {};
            } else if (stage == 0) {
                const auto now = std::chrono::steady_clock::now();
                if (firstPersonSince == std::chrono::steady_clock::time_point{}) firstPersonSince = now;
                if (std::chrono::duration<float>(now - firstPersonSince).count() >= respawn.At[next]) {
                    const std::array<uint32_t, 3> arguments{play, static_cast<uint32_t>(respawn.Row), respawn.Params};
                    (void)process.InvokeFunction(0x0036C494U, arguments, 0x60000000U, &error);
                    stage = 1;
                }
            } else {
                constexpr uint32_t kRespawnRows = 0x00587958U + 0x14F0U;
                uint16_t entrance = 0U;
                (void)memory.Read16(kRespawnRows + 0x1CU * static_cast<uint32_t>(respawn.Row) + 0x10U, &entrance);
                (void)memory.Write32(0x00587958U + 0x14ECU, static_cast<uint32_t>(respawn.Row + 1));
                uint32_t accepted = 0U;
                const std::array<uint32_t, 3> arguments{play, entrance, 20U};
                const bool ok = process.InvokeFunctionWithResult(0x003348E8U, arguments, 0x60000000U, &accepted, &error) &&
                                accepted != 0U;
                const std::array<uint32_t, 1> prepare{play};
                if (ok) (void)process.InvokeFunction(0x0035DA3CU, prepare, 0x60000000U, &error);
                Fast::Vr::HandSample clock;
                const double at = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : -1.0;
                std::fprintf(stderr, "TRIAEVUM_VR test respawn %zu at %.2f s: row %d, params 0x%X, entrance 0x%04X: %s %s\n", next,
                             at, respawn.Row, respawn.Params, entrance, ok ? "started" : "refused", error.c_str());
                stage = 0;
                firstPersonSince = {};
                ++next;
            }
        }
    }
    // TRIAEVUM_VR_TEST_TAKE="<seconds>:<entrance hex>[:<hole hex>],<seconds>:up": that long after first person is first on, a
    // change of scene as an exit, a hole in the ground with that number or the way up out of one asks for it, so that a
    // randomized game's shuffled ways are followed. "<seconds>:<entrance hex>:song" goes as a warp song does.
    if constexpr (Randomizer::Enabled) {
        struct Take { float At; unsigned Entrance; int Hole; bool Up, Song; };
        static const std::vector<Take> takes = [] {
            std::vector<Take> out;
            for (const char *p = std::getenv("TRIAEVUM_VR_TEST_TAKE"); p != nullptr && *p != '\0';) {
                Take take{0.0F, 0U, -1, false, false};
                unsigned hole = 0U;
                char up[3] = {};
                const int read = std::sscanf(p, "%f:%x:%x", &take.At, &take.Entrance, &hole);
                if (read == 3) take.Hole = static_cast<int>(hole);
                if (read < 2 && std::sscanf(p, "%f:%2s", &take.At, up) == 2) take.Up = true;
                const char *next = std::strchr(p, ','), *song = std::strstr(p, ":song");
                take.Song = song != nullptr && (next == nullptr || song < next);
                out.push_back(take);
                p = next;
                if (p != nullptr) ++p;
            }
            return out;
        }();
        static size_t taken = 0U;
        static std::chrono::steady_clock::time_point began{};
        if (taken < takes.size()) {
            auto &memory = process.Memory();
            const auto now = std::chrono::steady_clock::now();
            uint32_t play = 0U, accepted = 0U;
            uint8_t trigger = 1U;
            if (began == std::chrono::steady_clock::time_point{} && gFirstPerson.load() && !Fast::Vr::GameCinema()) began = now;
            if (began != std::chrono::steady_clock::time_point{} && std::chrono::duration<float>(now - began).count() >= takes[taken].At &&
                memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read8(play + 0x5C2DU, &trigger) && trigger == 0U) {
                const auto take = takes[taken++];
                constexpr uint32_t kReturns = 0x00587958U + 0x14F0U + 0x1CU;
                auto entrance = static_cast<uint16_t>(take.Entrance);
                std::string error;
                if (take.Hole >= 0) {
                    const std::array<uint32_t, 3> row{play, 1U, 0x4FFU};
                    (void)process.InvokeFunction(0x0036C494U, row, 0x60000000U, &error);
                    (void)memory.Write8(kReturns + 0x13U, static_cast<uint8_t>(take.Hole));
                }
                if (take.Up) {
                    (void)memory.Read16(kReturns + 0x10U, &entrance);
                    (void)memory.Write32(0x00587958U + 0x14ECU, 2U);
                }
                if (take.Song) {   // As a song leaves it: the flag, and how Link appears at the other end
                    (void)memory.Write32(0x00587958U + 0x14ECU, 0xFFFFFFFDU);
                    (void)memory.Write16(kReturns + 0x0EU, 0x05FFU);
                }
                const std::array<uint32_t, 3> arguments{play, entrance, 20U};
                const bool ok = process.InvokeFunctionWithResult(0x003348E8U, arguments, 0x60000000U, &accepted, &error) && accepted != 0U;
                const std::array<uint32_t, 1> prepare{play};
                if (ok) (void)process.InvokeFunction(0x0035DA3CU, prepare, 0x60000000U, &error);
                std::fprintf(stderr, "TRIAEVUM_VR test take %zu: entrance %04X%s from scene %d: %s %s\n", taken, entrance, take.Up ? " up" : "",
                             VrCurrentScene(memory), ok ? "asked" : "refused", error.c_str());
            }
        }
    }
    if (request.Entrance < 0) return;
    // The game's own transition to an entrance at an age (the developer warp's); whether it was taken
    const auto warpTo = [&process](int entrance, int age) {
        uint32_t play = 0U, accepted = 0U;
        std::string error;
        if (!process.Memory().Read32(0x005043E0U, &play) || play == 0U ||
            !process.Memory().Write8(play + 0x5C00U, static_cast<uint8_t>(age)))
            return false;
        const std::array<uint32_t, 3> arguments{play, static_cast<uint32_t>(entrance), 20U};
        const bool ok = process.InvokeFunctionWithResult(0x003348E8U, arguments, 0x60000000U, &accepted, &error) &&
                        accepted != 0U;
        const std::array<uint32_t, 1> prepare{play};
        if (ok) (void)process.InvokeFunction(0x0035DA3CU, prepare, 0x60000000U, &error);
        if constexpr (Randomizer::Enabled)
            if (ok) Randomizer::Travels.Direct();
        return ok;
    };
    // TRIAEVUM_VR_TEST_TOUR="<seconds each>[:<first row>[-<last row>]]": after the test warp, every entrance of the
    // debug warp screen's areas 1-46 in turn (rows of kDevWarpBetterEntrances; grottos and the debug area left
    // out) at the test warp's age, that long each - a recording of every area's pipelines (the learned recipes)
    if (done) {
        struct Tour {
            float Each = 0.0F;
            int Row = 0, Last = -1;
        };
        static Tour tour = [] {
            Tour out;
            const char *text = std::getenv("TRIAEVUM_VR_TEST_TOUR");
            if (text == nullptr) return out;
            int first = 0, last = -1;
            const int read = std::sscanf(text, "%f:%d-%d", &out.Each, &first, &last);
            const auto scenes = Oot3dNativeGame::DevWarpBetterScenes();
            int end = 0;   // Past the last row of area 46
            for (const auto &scene : scenes)
                if (!scene.Grottos && std::strncmp(scene.English, "50:", 3) != 0) end = std::max(end, scene.First + scene.Count);
            out.Row = read >= 2 ? std::max(first, 0) : 0;
            out.Last = std::min(read >= 3 ? last : end - 1, end - 1);
            if (out.Each <= 0.0F) out.Last = -1;
            return out;
        }();
        static int tries = 0;
        const auto now = std::chrono::steady_clock::now();
        if (tour.Row <= tour.Last && std::chrono::duration<float>(now - warped).count() >= tour.Each) {
            const auto entrances = Oot3dNativeGame::DevWarpBetterEntrances();
            const auto &row = entrances[static_cast<size_t>(tour.Row)];
            const bool ok = row.Grotto < 0 && warpTo(row.Entrance, request.Age);
            const char *area = "?";
            for (const auto &scene : Oot3dNativeGame::DevWarpBetterScenes())
                if (tour.Row >= scene.First && tour.Row < scene.First + scene.Count) area = scene.English;
            std::fprintf(stderr, "TRIAEVUM_VR test tour %d/%d: %s / %s (0x%04X): %s\n", tour.Row, tour.Last, area,
                         row.English, row.Entrance, ok ? "started" : "refused");
            if (ok || ++tries >= 3 || row.Grotto >= 0) ++tour.Row, tries = 0;
            warped = ok ? now : now - std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                          std::chrono::duration<float>(std::max(0.0F, tour.Each - 1.0F)));
            if (tour.Row > tour.Last) std::fprintf(stderr, "TRIAEVUM_VR test tour: done\n");
            return;
        }
    }
    if (done) {
        const float elapsed = std::chrono::duration<float>(std::chrono::steady_clock::now() - warped).count();
        uint32_t play = 0U, player = 0U;
        auto &place = *std::max_element(places.begin(), places.end(), [&](const Place &a, const Place &b) {
            return (a.After <= elapsed ? a.After : -1.0F) < (b.After <= elapsed ? b.After : -1.0F);
        });
        if (!place.Wanted || elapsed < place.After || elapsed > place.After + 1.0F ||
            !process.Memory().Read32(0x005043E0U, &play) || play == 0U ||
            !process.Memory().Read32(play + kPlayPlayerHead, &player) || player == 0U)
            return;
        (void)WriteVec(process.Memory(), player + kActorWorldPosition, Vec3{place.X, place.Y, place.Z});
        (void)WriteVec(process.Memory(), player + 0x108U, Vec3{place.X, place.Y, place.Z});   // His last place, too
        const auto yaw = static_cast<uint16_t>(static_cast<int16_t>(std::lround(place.Yaw * 65536.0F / 360.0F)));
        (void)process.Memory().Write16(player + kActorShapeYaw, yaw);
        gBodyYaw = place.Yaw * kPi / 180.0F;   // The view: when his move is too short to count as an arrival
        if (!place.Told) {
            place.Told = true;
            std::fprintf(stderr, "TRIAEVUM_VR test place: Link put at %.1f, %.1f, %.1f facing %.0f degrees\n", place.X,
                         place.Y, place.Z, place.Yaw);
        }
        return;
    }
    if (!gFirstPerson.load()) {
        since = {};
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (since == std::chrono::steady_clock::time_point{}) since = now;
    if (std::chrono::duration<float>(now - since).count() < request.After) return;
    done = true;
    warped = now;
    uint32_t play = 0U, accepted = 0U;
    std::string error;
    if (!process.Memory().Read32(0x005043E0U, &play) || play == 0U ||
        !process.Memory().Write8(play + 0x5C00U, static_cast<uint8_t>(request.Age))) {
        std::fprintf(stderr, "TRIAEVUM_VR test warp: no play state\n");
        return;
    }
    // TRIAEVUM_VR_TEST_TIME=<hex>: the clock set first (0x10000 a day: 0x8000 noon, 0xE000 nine at
    // night), so the night versions of scenes can be reached
    if (const char *time = std::getenv("TRIAEVUM_VR_TEST_TIME"); time != nullptr) {
        const auto value = static_cast<uint16_t>(std::strtoul(time, nullptr, 16));
        (void)process.Memory().Write16(kSaveContext + 0x0CU, value);
        std::fprintf(stderr, "TRIAEVUM_VR test warp: the clock set to 0x%04X\n", value);
    }
    // TRIAEVUM_VR_TEST_POKE="<address hex>:<and hex>:<or hex>[,...]": guest bytes changed first (a save's
    // event flags, so an area's actors are as they were before them - nothing is saved)
    if (const char *poke = std::getenv("TRIAEVUM_VR_TEST_POKE"); poke != nullptr) {
        for (const char *at = poke; at != nullptr && *at != '\0';) {
            unsigned address = 0U, keep = 0U, set = 0U;
            if (std::sscanf(at, "%x:%x:%x", &address, &keep, &set) != 3) break;
            uint8_t before = 0U;
            (void)process.Memory().Read8(address, &before);
            const auto after = static_cast<uint8_t>((before & keep) | set);
            (void)process.Memory().Write8(address, after);
            std::fprintf(stderr, "TRIAEVUM_VR test warp: byte %08X %02X -> %02X\n", address, before, after);
            at = std::strchr(at, ',');
            if (at != nullptr) ++at;
        }
    }
    const uint16_t entrance = VrTownTestWarpEntrance(static_cast<uint16_t>(request.Entrance), process.Memory());
    const std::array<uint32_t, 3> arguments{play, static_cast<uint32_t>(entrance), 20U};
    const bool ok = process.InvokeFunctionWithResult(0x003348E8U, arguments, 0x60000000U, &accepted, &error) &&
                    accepted != 0U;
    const std::array<uint32_t, 1> prepare{play};
    if (ok) (void)process.InvokeFunction(0x0035DA3CU, prepare, 0x60000000U, &error);
    if constexpr (Randomizer::Enabled)
        if (ok) Randomizer::Travels.Direct();
    Fast::Vr::HandSample clock;   // The fake headset's clock, as its scripted controls' and dumps'
    const double at = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : -1.0;
    std::fprintf(stderr, "TRIAEVUM_VR test warp to entrance 0x%04X (%s) at %.2f s: %s %s\n", request.Entrance,
                 request.Age == 1 ? "child" : "adult", at, ok ? "started" : "refused", error.c_str());
    // TRIAEVUM_VR_TEST_WARP_UNCLEAR=<scene hex>: that scene's room-clear flags in the save zeroed as the warp starts
    // (save +0xEC, 0x1C bytes a scene, clear word +0x08) - a beaten boss's room holds its boss and introduction again
    if (const char *unclear = std::getenv("TRIAEVUM_VR_TEST_WARP_UNCLEAR"); unclear != nullptr && ok) {
        const auto scene = static_cast<uint32_t>(std::strtoul(unclear, nullptr, 16));
        (void)process.Memory().Write32(kSaveContext + 0xECU + 0x1CU * scene + 0x08U, 0U);
        std::fprintf(stderr, "TRIAEVUM_VR test warp: scene 0x%X's clear flags zeroed\n", scene);
    }
    // TRIAEVUM_VR_TEST_DUMP_AFTER_WARP=<seconds>: the numbered picture dumps (TRIAEVUM_VR_DUMP_EVERY) begin that long
    // after the warp - the arrival's fade or iris, wherever the run's loading put the warp
    if (const char *after = std::getenv("TRIAEVUM_VR_TEST_DUMP_AFTER_WARP"); after != nullptr && at >= 0.0)
        Fast::Vr::DumpPicturesFrom(static_cast<float>(at) + std::strtof(after, nullptr));
}

void VrTestItems(Oot3dNativeGame::NativeA32Process &process) {
    // Tests: TRIAEVUM_VR_TEST_ITEMS="<button>:<item hex>,..." (button 1 Y, 2 X, 3 I, 4 II): once first
    // person has been on 20 s (after a test warp), those items on those buttons (the save's equips
    // in memory; nothing is saved)
    static bool done = false;
    static std::chrono::steady_clock::time_point since{};
    static const char *const testItems = std::getenv("TRIAEVUM_VR_TEST_ITEMS");
    const char *text = testItems;
    if (text == nullptr || done) return;
    if (!gFirstPerson.load()) {
        since = {};
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (since == std::chrono::steady_clock::time_point{}) since = now;
    if (std::chrono::duration<float>(now - since).count() < 20.0F) return;
    done = true;
    while (*text != '\0') {
        unsigned button = 0U, item = 0U;
        int used = 0;
        if (std::sscanf(text, "%u:%x%n", &button, &item, &used) != 2 || button < 1U || button > 4U) break;
        (void)process.Memory().Write8(kSaveContext + 0x80U + button, static_cast<uint8_t>(item));
        std::fprintf(stderr, "TRIAEVUM_VR test item 0x%02X on button %u\n", item, button);
        text += used;
        if (*text == ',') ++text;
    }
}

// ModelHandle_LoadAll can yield with a live render context in the shared
// model factory. A nested Actor_Spawn can replace and then clear that slot
// before the original owner resumes. Retry on another frame, without waiting
// on the game thread or changing the factory.
bool VrModelFactoryBusy(oot3d::recomp::a32::MemoryBus &memory) {
    uint32_t factory = 0U, context = 0U;
    return memory.Read32(0x005BE5B8U + 0x17CU, &factory) && factory != 0U &&
           memory.Read32(factory + 8U, &context) && context != 0U;
}

// Enemies in the adult's Hyrule Field, which has none of its own by day: Blue Tektites on the river
// west of the castle town, a little west of the drawbridge, and Octoroks in the river that runs from
// the castle's moat to Zora's River. The field loads neither's object (Actor_Spawn gives nothing):
// each is queued as the scene's own object list queues one (its handler 0x3A7558: the bank's next
// entry, objectCtx = play + 0x3A58, given minus the id with no buffer and no request - the game's
// Object_UpdateBank then reads the file over the next frames and turns the id positive), one at a
// time, once every object before it has loaded; 19 entries at most (the bank's size). Then
// Actor_Spawn: En_Tite 0x1B with params -2 (the blue one, which hops on water; object 0x16),
// En_Okuta 0x0E (object 0x07). Each time the field is entered as an adult, two seconds in. Places
// lie on the field's own geometry. Also Red
// Tektites in the canyon before the Gerudo Valley exit and Mad Scrubs among the trees by the trials
// cave.
// The Extra field enemies option (vr.cfg field_enemies, each save's own): turned off here they are taken away, turned on
// again they come back two seconds later, each once Link is well away from its place.
// TRIAEVUM_VR_FIELD_ENEMIES=0: none.
// TRIAEVUM_VR_FIELD_TEKTITES / _OCTOROKS / _RED_TEKTITES / _SCRUBS / _GUAYS="x,y,z;x,y,z;..." put them elsewhere (tests).
void VrFieldEnemies(Oot3dNativeGame::NativeA32Process &process) {
    static const bool on = [] {
        const char *value = std::getenv("TRIAEVUM_VR_FIELD_ENEMIES");
        return value == nullptr || value[0] != '0';
    }();
    if (!on) return;
    auto &memory = process.Memory();
    static uint32_t spawnedFor = 0U, seen = 0U;
    static int frames = 0;
    uint32_t play = 0U, player = 0U, age = 1U;
    if (VrCurrentScene(memory) != 81 || !memory.Read32(0x005043E0U, &play) || play == 0U ||
        !memory.Read32(play + kPlayPlayerHead, &player) || player == 0U || !memory.Read32(kSaveLinkAgeAddress, &age) || age != 0U) {
        seen = spawnedFor = 0U;   // Left: the next time in the field they are there again
        return;
    }
    static size_t nextSpawn = 0;
    struct Made {
        const char *Name;
        uint32_t Actor;
        uint16_t Id;
    };
    static std::vector<Made> made;
    static bool comeBack = false;   // Turned on again with Link in the field
    if (player != seen) {
        seen = player;
        spawnedFor = 0U;
        frames = 0;
        nextSpawn = 0;
        made.clear();
        comeBack = false;
    }
    if (!Fast::Vr::CurrentSettings().FieldEnemies) {
        // Those still alive (in the game's list of enemies) go as a defeated one does (Actor_Kill)
        size_t gone = 0U;
        uint32_t actor = 0U;
        std::vector<uint32_t> alive;
        if (!made.empty() && memory.Read32(play + kPlayPlayerHead + 3U * 8U, &actor))
            for (int guard = 0; actor != 0U && guard < 256; ++guard) {
                uint16_t id = 0U;
                (void)memory.Read16(actor, &id);
                if (std::any_of(made.begin(), made.end(), [&](const auto &one) { return one.Actor == actor && one.Id == id; }))
                    alive.push_back(actor);
                if (!memory.Read32(actor + 0x130U, &actor)) break;
            }
        for (const uint32_t one : alive) {
            std::string error;
            const std::array<uint32_t, 1> arguments{one};
            gone += process.InvokeFunction(0x00374428U, arguments, 0x60000000U, &error) ? 1U : 0U;
        }
        if (!made.empty())
            std::fprintf(stderr, "TRIAEVUM_VR field enemies: turned off, %zu of %zu placed taken away\n", gone, made.size());
        made.clear();
        spawnedFor = 0U;
        frames = 0;
        nextSpawn = 0;
        comeBack = true;
        return;
    }
    // TRIAEVUM_VR_FIELD_ENEMY_TRACE=1 (tests): every 3 s, where Link and each enemy spawned here are
    static const bool trace = std::getenv("TRIAEVUM_VR_FIELD_ENEMY_TRACE") != nullptr;
    if (player == spawnedFor) {
        if (trace && ++frames % 90 == 0) {
            Vec3 link, at;
            if (ReadVec(memory, player + kActorWorldPosition, &link))
                std::fprintf(stderr, "TRIAEVUM_VR field enemies trace: Link at %.0f %.0f %.0f\n", link.x, link.y, link.z);
            for (const auto &[name, actor, kind] : made) {
                uint16_t id = 0U;
                if (memory.Read16(actor, &id) && id == kind && ReadVec(memory, actor + kActorWorldPosition, &at))
                    std::fprintf(stderr, "TRIAEVUM_VR field enemies trace:   %s (actor 0x%X) at %.0f %.0f %.0f, %.0f from Link\n", name, id,
                                 at.x, at.y, at.z, Length(at - link));
            }
        }
        return;
    }
    if (++frames < 60) return;
    if (VrModelFactoryBusy(memory)) {
        if (trace)
            std::fprintf(stderr, "TRIAEVUM_VR field enemies: model load in progress, deferring placement %zu\n",
                         nextSpawn + 1U);
        return;
    }
    if (nextSpawn == 0) made.clear();
    struct Place {
        std::array<float, 3> At;
        uint32_t Params;
        uint16_t Yaw = 0U;
    };
    struct Kind {
        const char *Name, *Places;
        int Object;
        uint32_t Actor, Params;   // Params: the places' own, and any a test gives
        std::vector<Place> At;
    };
    static std::vector<Kind> kinds = [] {
        std::vector<Kind> out{
            // The river's arc west of the castle town, its water at y -315
            {"Blue Tektite", "TRIAEVUM_VR_FIELD_TEKTITES", 0x16, 0x1BU, 0xFFFEU,
             {{{-4600.0F, -250.0F, 760.0F}, 0xFFFEU}, {{-3900.0F, -250.0F, 500.0F}, 0xFFFEU},
              {{-3300.0F, -250.0F, 100.0F}, 0xFFFEU}}},
            // The river east of the castle, its water at y -60
            {"Octorok", "TRIAEVUM_VR_FIELD_OCTOROKS", 0x07, 0x0EU, 0U,
             {{{2390.0F, -60.0F, 1160.0F}, 0U}, {{4210.0F, -60.0F, 2190.0F}, 0U}, {{5010.0F, -60.0F, 3550.0F}, 0U}}},
            // Red Tektites (params -1, the land kind; the Blue one's object) on the way
            // out of the Gerudo Valley canyon: its path winds down from the exit (-9645, 6850) and through a
            // corridor (z 7725-7950 at x -8850) onto a raised floor (y -287) - fenced across its north half
            // by a low fence (z 7425-7448, 40 high) and cliffed above the field on its east - then a slope
            // down south-east, south of a rock outcrop, to the field (y -500..-535). Two on the raised
            // floor's open south half just past the corridor, one at the slope's foot, one in the field
            // beyond. Floors from the field's own collision; none within 1000 of the exit. They wake
            // within about 300 of Link.
            {"Red Tektite", "TRIAEVUM_VR_FIELD_RED_TEKTITES", 0x16, 0x1BU, 0xFFFFU,
             {{{-8250.0F, -290.0F, 7700.0F}, 0xFFFFU}, {{-8500.0F, -287.0F, 8000.0F}, 0xFFFFU},
              {{-7300.0F, -503.0F, 8750.0F}, 0xFFFFU}, {{-6900.0F, -534.0F, 8700.0F}, 0xFFFFU}}},
            // Mad Scrubs (En_Dekunuts 0x60, object 0x4A) among the trees west of the
            // trials cave's boulder (2120, 12100), each about 300 from a tree and 1300+ from the boulder (they rise
            // within 480 of Link): params high byte = nuts a round (0xFF: one, as the Deku Tree's; 3 as the
            // Sacred Forest Meadow's). Set exactly on the floor (their flower stays where it is put)
            {"Mad Scrub", "TRIAEVUM_VR_FIELD_SCRUBS", 0x4A, 0x60U, 0xFF00U,
             {{{700.0F, -407.5F, 11450.0F}, 0xFF00U}, {{850.0F, -497.0F, 12400.0F}, 0x0300U},
              {{350.0F, -497.0F, 12780.0F}, 0xFF00U}}},
            // Guays over open grass, 320-380 above the local floor. All share OBJECT_CROW.
            {"Guay", "TRIAEVUM_VR_FIELD_GUAYS", 0x08, 0x01C0U, 0U,
             {{{-3650.0F, 50.0F, 3275.0F}, 0U, 0x2000U}, {{2000.0F, 500.0F, 3320.0F}, 0U, 0xA000U},
              {{2920.0F, 180.0F, 7300.0F}, 0U, 0xC000U}, {{-2870.0F, 93.0F, 10200.0F}, 0U, 0x6000U},
              {{-3950.0F, -99.0F, 11850.0F}, 0U, 0xE000U}}}};
        for (auto &kind : out)
            if (const char *text = std::getenv(kind.Places)) {
                kind.At.clear();
                Place place{{}, kind.Params};
                while (std::sscanf(text, "%f,%f,%f", &place.At[0], &place.At[1], &place.At[2]) == 3) {
                    kind.At.push_back(place);
                    text = std::strchr(text, ';');
                    if (text == nullptr) break;
                    ++text;
                }
            }
        return out;
    }();
    // The objects: all there, or the next one queued
    const uint32_t objects = play + 0x3A58U;
    uint8_t count = 0U;
    if (!memory.Read8(objects, &count) || count == 0U || count > 19U) return;
    bool loading = false;
    std::vector<int> state(kinds.size(), 0);   // 0 not there, 1 being read, 2 loaded
    for (uint32_t i = 0; i < count; ++i) {
        uint16_t idBits = 0U;
        (void)memory.Read16(objects + i * 0x80U + 4U, &idBits);
        const int id = static_cast<int16_t>(idBits);
        loading = loading || id < 0;
        for (size_t k = 0; k < kinds.size(); ++k)
            if (id == kinds[k].Object) state[k] = 2;
            else if (id == -kinds[k].Object) state[k] = 1;
    }
    if (loading) return;   // The scene's own, or one of these: next frame
    for (size_t k = 0; k < kinds.size(); ++k)
        if (state[k] == 0 && !kinds[k].At.empty()) {
            if (count >= 19U) {
                // No room on this visit. Keep the placements for the next entry.
                continue;
            }
            const uint32_t entry = objects + count * 0x80U;
            (void)memory.Write16(entry + 4U, static_cast<uint16_t>(-kinds[k].Object));
            (void)memory.Write32(entry + 0x10U, 0U);
            (void)memory.Write32(entry + 8U, 0U);
            (void)memory.Write8(objects, static_cast<uint8_t>(count + 1U));
            std::fprintf(stderr, "TRIAEVUM_VR field enemies: the %s's object queued as the field's object %u\n", kinds[k].Name,
                         static_cast<unsigned>(count));
            return;
        }
    // Issue at most one Actor_Spawn per frame, in placement order.
    if (trace && nextSpawn == 0)
        std::fprintf(stderr, "TRIAEVUM_VR field enemies: objects loaded, %u/19 slots used\n", static_cast<unsigned>(count));
    size_t index = 0;
    for (size_t k = 0; k < kinds.size(); ++k) {
        if (state[k] != 2) continue;
        const auto &kind = kinds[k];
        for (const auto &place : kind.At) {
            if (index++ < nextSpawn) continue;
            Vec3 link;
            if (comeBack && ReadVec(memory, player + kActorWorldPosition, &link) &&
                std::hypot(link.x - place.At[0], link.z - place.At[2]) < 500.0F)
                return;
            auto state2 = process.PrimaryThreadState();
            const uint32_t sp = (state2.r[13] - 0x100U) & ~7U;
            state2.r[13] = sp;
            state2.r[0] = play + 0x208CU, state2.r[1] = play, state2.r[2] = kind.Actor, state2.r[3] = 0U;
            for (int axis = 0; axis < 3; ++axis) state2.vfp[axis] = std::bit_cast<uint32_t>(place.At[static_cast<size_t>(axis)]);
            std::string error;
            const bool ok = memory.Write32(sp, place.Yaw) && memory.Write32(sp + 4U, 0U) && memory.Write32(sp + 8U, place.Params) &&
                            memory.Write32(sp + 0xCU, 1U) && process.InvokeFunctionWithState(0x003738D0U, state2, 0x60000000U, &error);
            std::fprintf(stderr, "TRIAEVUM_VR field enemies: a %s at %.0f %.0f %.0f: %s\n", kind.Name, place.At[0], place.At[1],
                         place.At[2], ok && state2.r[0] != 0U ? "there" : "the game made none");
            if (ok && state2.r[0] != 0U) made.push_back({kind.Name, state2.r[0], static_cast<uint16_t>(kind.Actor)});
            ++nextSpawn;
            return;
        }
    }
    spawnedFor = player;
    comeBack = false;
}

void VrTestSpawn(Oot3dNativeGame::NativeA32Process &process) {
    // Tests: TRIAEVUM_VR_TEST_SPAWN="<actor id hex>:<params hex>": once first person has been on
    // 20 s (after a test warp), that actor 35 units in front of Link, on his floor (Actor_Spawn)
    // ... "<id>:<params>:<yaw hex>:<height>[:<count>]": turned that far from Link's facing (8000: towards
    // him), that many units up, again every 3 s that many times (an Octorok's rock at his shield:
    // e:10:8000:30:4); the spawned actor's path is logged (where it is and its heading, every 4 frames)
    // ... ":<ahead>:<right>": that far ahead of him (35 by default) and to his right (a flame beside you:
    // 8:0:0:40:1:60:120)
    static bool done = false;
    static int spawned = 0;
    static std::chrono::steady_clock::time_point since{};
    static uint32_t watched = 0U;
    static int watchFrames = 0;
    static const char *const testSpawn = std::getenv("TRIAEVUM_VR_TEST_SPAWN");
    const char *text = testSpawn;
    if (watched != 0U && watchFrames > 0) {
        auto &memory = process.Memory();
        Vec3 position;
        uint16_t heading = 0U, idWord = 0U;
        float speed = 0.0F;
        uint32_t speedBits = 0U;
        if ((watchFrames-- % 4) == 0 && memory.Read16(watched, &idWord) && ReadVec(memory, watched + kActorWorldPosition, &position) &&
            memory.Read16(watched + 0x36U, &heading) && memory.Read32(watched + 0x6CU, &speedBits)) {
            speed = std::bit_cast<float>(speedBits);
            static Vec3 last{};
            const bool moved = Length(position - last) > 0.01F;
            last = position;
            if (moved) std::fprintf(stderr, "TRIAEVUM_VR test spawn actor 0x%X at %.1f %.1f %.1f heading 0x%04X speed %.1f\n", idWord,
                         position.x, position.y, position.z, heading, speed);
        }
    }
    // TRIAEVUM_VR_TEST_SWITCH="<flag hex>:<seconds>": that switch of the area set once first person has been on
    // that long (Flags_SetSwitch) - what a song played in the right place sets: a Great Fairy's 38
    static const char *const testSwitch = std::getenv("TRIAEVUM_VR_TEST_SWITCH");
    static bool switched = false;
    if ((text == nullptr || done) && (testSwitch == nullptr || switched)) return;
    if (!gFirstPerson.load()) {
        since = {};
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (since == std::chrono::steady_clock::time_point{}) since = now;
    if (testSwitch != nullptr && !switched) {
        unsigned flag = 0U;
        float after = 0.0F;
        uint32_t where = 0U;
        if (std::sscanf(testSwitch, "%x:%f", &flag, &after) != 2) switched = true;
        else if (std::chrono::duration<float>(now - since).count() >= after && process.Memory().Read32(0x005043E0U, &where) &&
                 where != 0U) {
            switched = true;
            std::string error;
            uint32_t songs = 0U;
            if (flag == 0xE00U && process.Memory().Read32(0x0051B2F4U, &songs)) {   // Epona's Song, as a cow hears it
                std::fprintf(stderr, "TRIAEVUM_VR test switch: Epona's Song %s\n",
                             process.Memory().Write16(songs + 0x5BEU, 1U) ? "heard" : "lost");
                return;
            }
            const std::array<uint32_t, 2> args{where, flag};
            const bool ok = process.InvokeFunction(0x00375C10U, args, 0x60000000U, &error);
            std::fprintf(stderr, "TRIAEVUM_VR test switch %X: %s %s\n", flag, ok ? "set" : "failed", error.c_str());
            return;
        }
    }
    if (text == nullptr || done) return;
    if (std::chrono::duration<float>(now - since).count() < 20.0F + 3.0F * static_cast<float>(spawned)) return;
    unsigned id = 0U, params = 0U, turn = 0U;
    float height = 0.0F, ahead = 35.0F, aside = 0.0F;
    int count = 1;
    const int fields = std::sscanf(text, "%x:%x:%x:%f:%d:%f:%f", &id, &params, &turn, &height, &count, &ahead, &aside);
    if (++spawned >= count) done = true;
    auto &memory = process.Memory();
    uint32_t play = 0U, player = 0U;
    uint16_t yaw = 0U;
    Vec3 at;
    if (fields < 2 || !memory.Read32(0x005043E0U, &play) || play == 0U ||
        !memory.Read32(play + kPlayPlayerHead, &player) || player == 0U || !memory.Read16(player + kActorShapeYaw, &yaw) ||
        !ReadVec(memory, player + kActorWorldPosition, &at))
        return;
    std::fprintf(stderr, "TRIAEVUM_VR test spawn: Link at %.1f %.1f %.1f facing 0x%04X\n", at.x, at.y, at.z, yaw);
    const float angle = static_cast<float>(static_cast<int16_t>(yaw)) * (kPi / 32768.0F);
    // His right: his facing turned a quarter clockwise seen from above - OoT yaw 0 faces +z, 0x4000 +x
    at = at + Vec3{std::sin(angle), 0.0F, std::cos(angle)} * ahead + Vec3{-std::cos(angle), 0.0F, std::sin(angle)} * aside;
    at.y += height;
    yaw = static_cast<uint16_t>(yaw + turn);
    uint8_t shieldKind = 0U;
    (void)memory.Read8(player + 0x1A6U, &shieldKind);
    std::fprintf(stderr, "TRIAEVUM_VR test spawn: Link's shield %u\n", shieldKind);
    auto state = process.PrimaryThreadState();
    const uint32_t sp = (state.r[13] - 0x100U) & ~7U;
    state.r[13] = sp;
    state.r[0] = play + 0x208CU, state.r[1] = play, state.r[2] = id, state.r[3] = 0U;
    state.vfp[0] = std::bit_cast<uint32_t>(at.x);
    state.vfp[1] = std::bit_cast<uint32_t>(at.y);
    state.vfp[2] = std::bit_cast<uint32_t>(at.z);
    std::string error;
    const bool ok = memory.Write32(sp, yaw) && memory.Write32(sp + 4U, 0U) && memory.Write32(sp + 8U, params) &&
                    memory.Write32(sp + 0xCU, 1U) && process.InvokeFunctionWithState(0x003738D0U, state, 0x60000000U, &error);
    std::fprintf(stderr, "TRIAEVUM_VR test spawn of actor 0x%X (params 0x%X): %s 0x%08X %s\n", id, params,
                 ok ? "actor" : "failed", state.r[0], error.c_str());
    // The game takes back an arrow which nobody shot: the time since Link's last shot.
    if (ok && id == 0x16U) (void)memory.Write8(player + 0x247EU, 4U);
    if (ok && state.r[0] != 0U) watched = state.r[0], watchFrames = 160;
}

bool VrBodyHeading(float *yaw) {
    if (!gBody.Valid) return false;
    *yaw = gBodyYaw;
    return true;
}

namespace {

// Room-scale's steps (VrRoomStepOffsets): each boot's offset from its place in the standing pose (world,
// game units). The boot in the air goes from where it stood (kept there as he moves on) to a little
// ahead of its place along his pace, lifted on the way.
struct RoomSteps {
    float Offset[2][3] = {};
    int Stepping = -1;          // the boot in the air
    double Start = 0.0, Duration = 0.28;
    float From[3] = {}, To[3] = {};
    float Pace[3] = {};         // room-scale's recent walk (units a second, world)
    double LastMove = -1.0;
    double LastWalk = -1.0;     // Last at a walk's pace: more than the head's sway
    float Heading[3] = {};      // That walk's direction
};
constexpr float kWalkPace = 0.12F;   // metres a second
std::mutex gStepsMutex;
RoomSteps gSteps;

double StepsNow() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void NoteRoomScaleMove(const Vec3 &moved) {
    std::scoped_lock lock(gStepsMutex);
    auto &s = gSteps;
    const double now = StepsNow();
    const float m[3] = {moved.x, moved.y, moved.z};
    for (int axis = 0; axis < 3; ++axis) {
        s.Offset[0][axis] -= m[axis];
        s.Offset[1][axis] -= m[axis];
        s.From[axis] -= m[axis];
    }
    const double dt = s.LastMove < 0.0 ? 0.0 : now - s.LastMove;
    for (const int axis : {0, 2}) {
        if (dt > 0.005 && dt < 0.2) s.Pace[axis] += (m[axis] / static_cast<float>(dt) - s.Pace[axis]) * 0.35F;
        else s.Pace[axis] = 0.0F;
    }
    s.LastMove = now;
    const float pace = std::sqrt(s.Pace[0] * s.Pace[0] + s.Pace[2] * s.Pace[2]);
    if (gBody.Units > 0.0F && pace > kWalkPace * gBody.Units) {
        s.LastWalk = now;
        s.Heading[0] = s.Pace[0] / pace, s.Heading[1] = 0.0F, s.Heading[2] = s.Pace[2] / pace;
    }
}

} // namespace

bool VrRoomStepOffsets(bool settle, float out[2][3]) {
    // Metres and seconds: how far behind a boot steps, how far ahead of its place it lands, how high it
    // is lifted, how long a step takes at 1 m/s - TRIAEVUM_VR_STEP="behind,ahead,lift,seconds" for tests
    struct Tuning {
        float Behind = 0.22F, Ahead = 0.12F, Lift = 0.07F, Seconds = 0.28F;
    };
    static const Tuning tune = [] {
        Tuning t;
        if (const char *value = std::getenv("TRIAEVUM_VR_STEP"); value != nullptr)
            (void)std::sscanf(value, "%f,%f,%f,%f", &t.Behind, &t.Ahead, &t.Lift, &t.Seconds);
        return t;
    }();
    static const bool trace = std::getenv("TRIAEVUM_VR_STEP_TRACE") != nullptr;
    std::scoped_lock lock(gStepsMutex);
    auto &s = gSteps;
    for (int leg = 0; leg < 2; ++leg) out[leg][0] = out[leg][1] = out[leg][2] = 0.0F;
    const float units = gBody.Units;
    if (!Fast::Vr::CurrentSettings().RoomScale || !gFirstPerson.load() || !(units > 0.0F)) {
        s = RoomSteps{};
        return false;
    }
    const double now = StepsNow();
    const auto across = [](const float v[3]) { return std::sqrt(v[0] * v[0] + v[2] * v[2]); };
    if (settle) {
        // The game's own pose back over a few frames, no step
        s.Stepping = -1;
        for (auto &offset : s.Offset)
            for (float &value : offset) value = std::fabs(value) < 0.05F ? 0.0F : value * 0.6F;
    }
    // A boot landing
    if (s.Stepping >= 0 && now - s.Start >= s.Duration) {
        for (int axis = 0; axis < 3; ++axis) s.Offset[s.Stepping][axis] = s.To[axis];
        s.Stepping = -1;
    }
    // Left far behind - a warp, a tracking jump: back under him
    for (int leg = 0; leg < 2; ++leg)
        if (across(s.Offset[leg]) > 1.2F * units || std::fabs(s.Offset[leg][1]) > 40.0F) {
            s.Offset[leg][0] = s.Offset[leg][1] = s.Offset[leg][2] = 0.0F;
            if (s.Stepping == leg) s.Stepping = -1;
        }
    // Walking: room-scale moved him at a walk's pace lately - not the head's sway
    const bool walking = s.LastWalk >= 0.0 && now - s.LastWalk < 0.2 && now - s.LastMove < 0.2;
    const float pace = walking ? across(s.Pace) / units : 0.0F;   // Metres a second
    if (!settle && s.Stepping < 0) {
        // The boot furthest from its place steps once it is left far enough behind. A quarter of a second
        // after a walk stops, the boots go back to their places (beside each other, on his level): the
        // one most behind along the walk first
        // Not for a few centimetres: the head's sway walks him that much without a step
        const auto needs = [&](int leg) { return across(s.Offset[leg]) > 0.07F * units || std::fabs(s.Offset[leg][1]) > 2.0F; };
        const auto along = [&](int leg) { return s.Offset[leg][0] * s.Heading[0] + s.Offset[leg][2] * s.Heading[2]; };
        int leg = across(s.Offset[0]) >= across(s.Offset[1]) ? 0 : 1;
        const bool trailing = across(s.Offset[leg]) > tune.Behind * units;
        const bool rest = !trailing && !walking && (s.LastWalk < 0.0 || now - s.LastWalk > 0.25) && (needs(0) || needs(1));
        if (rest) leg = !needs(1) ? 0 : !needs(0) ? 1 : along(0) <= along(1) ? 0 : 1;
        if (trailing || rest) {
            s.Stepping = leg;
            s.Start = now;
            for (int axis = 0; axis < 3; ++axis) s.From[axis] = s.Offset[leg][axis], s.To[axis] = 0.0F;
            s.Duration = tune.Seconds;
            if (walking && pace > 0.05F) {
                const float ahead = tune.Ahead * units / across(s.Pace);   // Along his pace
                s.To[0] = s.Pace[0] * ahead, s.To[2] = s.Pace[2] * ahead;
                s.Duration = std::clamp(tune.Seconds / (0.6F + 0.4F * pace), 0.16F, 0.4F);
            }
            if (trace)
                std::fprintf(stderr, "TRIAEVUM_VR_STEP leg %d %s from %.1f %.1f %.1f to %.1f %.1f, pace %.2f m/s, %.2f s\n", leg,
                             trailing ? "behind" : "stop", s.From[0], s.From[1], s.From[2], s.To[0], s.To[2], pace, s.Duration);
        }
    }
    bool any = false;
    for (int leg = 0; leg < 2; ++leg) {
        if (leg == s.Stepping) {
            const float u = static_cast<float>(std::clamp((now - s.Start) / s.Duration, 0.0, 1.0));
            const float eased = u * u * (3.0F - 2.0F * u);
            for (int axis = 0; axis < 3; ++axis) out[leg][axis] = s.From[axis] + (s.To[axis] - s.From[axis]) * eased;
            out[leg][1] += std::sin(u * 3.14159265F) * tune.Lift * units;
        } else {
            for (int axis = 0; axis < 3; ++axis) out[leg][axis] = s.Offset[leg][axis];
        }
        any = any || out[leg][0] != 0.0F || out[leg][1] != 0.0F || out[leg][2] != 0.0F;
    }
    return any;
}

void UpdateVrRoomScale(Oot3dNativeGame::NativeA32Process &process, bool allowed) {
    // Majora's Mask VR's room-scale: the head's step in the room moves Link's body, through the
    // collision (a wall test at two heights his radius ahead, a floor at most 8 units up or 18
    // down where he would stand), once per game frame; the origin moves with him, so the view
    // stays where it was (the eyes add only the head's lean from the origin to the camera at
    // his eyes, each frame with its own origin: BeginPresentedView) - only his body moves under it.
    constexpr float kMaxStep = 0.12F;      // metres a game frame (3.6 m/s)
    constexpr float kJump = 0.25F;         // a tracking jump, not a step
    constexpr float kMaxLean = 0.35F;      // what is not taken up stays a lean, at most this
    constexpr float kRadius = 12.0F;       // Link's radius, game units
    constexpr float kStepUp = 8.0F, kStepDown = 18.0F;
    constexpr uint32_t kStateFlags1 = 0x1710U;
    // dead, item get, hanging, climbing a ledge, jumping, falling, climbing, riding, swimming, a
    // cutscene, talking
    constexpr uint32_t kStill = 0x80U | 0x400U | 0x2000U | 0x4000U | 0x40000U | 0x80000U | 0x200000U | 0x800000U |
                                0x8000000U | 0x20000000U | 0x40U;
    constexpr uint32_t kAnyLineTest3 = 0x003393ECU, kReturn = 0x60000000U;
    static bool failed = false;
    static uint64_t lastUpdate = 0U;
    static float last[2] = {0.0F, 0.0F};
    static bool haveLast = false;
    const auto &settings = Fast::Vr::CurrentSettings();
    Fast::Vr::HeadState head;
    if (!settings.RoomScale || failed || !gFirstPerson.load() || !gBody.Valid || !gLinkEyeValid ||
        !(gBody.Units > 0.0F) || !Fast::Vr::LatestHead(&head)) {
        haveLast = false;
        return;
    }
    if (gCameraUpdates == lastUpdate) return;   // Once per game frame; none while it is held
    lastUpdate = gCameraUpdates;
    const Fast::Vr::Pose relative = Fast::Vr::GameHead(head.Head);
    const float rx = relative.Position[0], rz = relative.Position[2];
    const float jx = rx - last[0], jz = rz - last[1];
    last[0] = rx, last[1] = rz;
    const auto publish = [&] {
        const float origin[3] = {gRoomOrigin[0], 0.0F, gRoomOrigin[1]};
        float local[3];
        Fast::Vr::Rotate(Fast::Vr::RecenterPose().Orientation, origin, local);
        Fast::Vr::SetRoomOrigin(local);
    };
    if (haveLast && jx * jx + jz * jz > kJump * kJump) {   // a jump in the tracking: not walked
        gRoomOrigin[0] += jx, gRoomOrigin[1] += jz;
        publish();
        return;
    }
    haveLast = true;
    auto &memory = process.Memory();
    uint32_t play = 0U, header = 0U, dynaPolys = 0U, player = 0U, flags1 = 0U, textbox = 0U, pause = 0U;
    uint8_t kind = 0U, running = 0U;
    uint16_t polyCount = 0U;
    Vec3 position;
    const bool ready =
        memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read8(play + kGameStateKind, &kind) && kind == 3U &&
        memory.Read8(play + kGameStateRunning, &running) && running == 2U && memory.Read32(play + 0xA98U, &header) &&
        header != 0U && memory.Read16(header + 14U, &polyCount) && memory.Read32(play + 0xA98U + 0x4CU, &dynaPolys) &&
        dynaPolys != 0U && memory.Read32(play + kPlayPlayerHead, &player) && player != 0U &&
        ReadVec(memory, player + kActorWorldPosition, &position) && memory.Read32(player + kStateFlags1, &flags1) &&
        memory.Read32(0x005C1878U + 0xF38U, &textbox) && memory.Read32(0x005043D4U + 0x14U, &pause);
    float lx = rx - gRoomOrigin[0], lz = rz - gRoomOrigin[1];
    float leanLength = std::sqrt(lx * lx + lz * lz);
    static const bool trace = std::getenv("TRIAEVUM_VR_ROOM_TRACE") != nullptr;
    // Swimming stops it, but not walking on the bottom in the Iron Boots: the game keeps its swimming bit
    // (0x8000000) on there. The boots worn: the save's equipment, bits 12-15 (2 Iron); on the bottom:
    // bgCheckFlags +0x90 bit 1
    uint16_t equipment = 0U, bgCheck = 0U;
    const bool ironWalk = ready && (flags1 & 0x8000000U) != 0U && memory.Read16(0x00587958U + 0x8AU, &equipment) &&
                          (equipment >> 12 & 0xFU) == 2U && memory.Read16(player + 0x90U, &bgCheck) && (bgCheck & 1U) != 0U;
    const uint32_t still = ironWalk ? kStill & ~0x8000000U : kStill;
    if (trace && ready && leanLength > 0.003F && (flags1 & still) != 0U) {
        static auto lastHeld = std::chrono::steady_clock::time_point{};
        if (std::chrono::steady_clock::now() - lastHeld > std::chrono::seconds(1)) {
            lastHeld = std::chrono::steady_clock::now();
            std::fprintf(stderr, "TRIAEVUM_VR room-scale: held by Link's state (stateFlags1 0x%08X: 0x%08X; boots %u, ground %u)\n",
                         flags1, flags1 & still, equipment >> 12 & 0xFU, bgCheck & 1U);
        }
    }
    if (ready && allowed && (flags1 & still) == 0U && textbox == 0U && pause == 0U && leanLength > 0.003F) {
        const float step = std::min(leanLength, kMaxStep);
        const float mx = lx * (step / leanLength), mz = lz * (step / leanLength);
        Vec3 d = (gBody.Right * (mx * MirrorX()) + gBody.Back * mz) * gBody.Units;   // Master Quest: BodyLocal
        d.y = 0.0F;
        const float distance = Length(d);
        if (distance > 0.05F) {
            const Vec3 direction = d * (1.0F / distance);
            const auto base = process.PrimaryThreadState();
            const uint32_t sp = (base.r[13] - 0x100U) & ~7U;
            const uint32_t from = sp + 0x40U, to = sp + 0x50U, hit = sp + 0x60U, poly = sp + 0x70U, bgId = sp + 0x74U;
            std::string error;
            const auto lineTest = [&](Vec3 a, Vec3 b, bool floorsOnly, Vec3 *at) {
                auto state = base;
                state.r[13] = sp;
                if (!WriteVec(memory, from, a) || !WriteVec(memory, to, b) || !WriteVec(memory, hit, b) ||
                    !memory.Write32(poly, 0U) || !memory.Write32(bgId, 0U) || !memory.Write32(sp, poly) ||
                    !memory.Write32(sp + 4U, floorsOnly ? 0U : 1U) || !memory.Write32(sp + 8U, 1U) ||
                    !memory.Write32(sp + 0x0CU, floorsOnly ? 0U : 1U) || !memory.Write32(sp + 0x10U, 1U) ||
                    !memory.Write32(sp + 0x14U, bgId))
                    return false;
                state.r[0] = play + 0xA98U, state.r[1] = from, state.r[2] = to, state.r[3] = hit;
                if (!process.InvokeFunctionWithState(kAnyLineTest3, state, kReturn, &error)) {
                    failed = true;
                    std::fprintf(stderr, "TRIAEVUM_VR room-scale off: the line test failed: %s\n", error.c_str());
                    return false;
                }
                return state.r[0] != 0U && ReadVec(memory, hit, at);
            };
            // Walls: at his knees and his chest, his radius ahead
            const float eyeHeight = std::max(20.0F, gLinkEye.y - position.y);
            float allowedDistance = distance;
            for (const float height : {12.0F, eyeHeight * 0.6F}) {
                const Vec3 start = position + Vec3{0.0F, height, 0.0F};
                Vec3 at;
                if (lineTest(start, start + direction * (distance + kRadius), false, &at))
                    allowedDistance = std::min(allowedDistance, std::max(0.0F, Length(at - start) - kRadius));
                if (failed) return;
            }
            // A floor where he would stand: not a drop, not more than a step up
            Vec3 floor;
            const Vec3 target = position + direction * allowedDistance;
            const bool floored = allowedDistance > 0.05F &&
                                 lineTest(target + Vec3{0.0F, 25.0F, 0.0F}, target - Vec3{0.0F, 40.0F, 0.0F}, true, &floor) &&
                                 floor.y - position.y <= kStepUp && position.y - floor.y <= kStepDown;
            if (failed) return;
            if (floored) {
                const Vec3 moved{target.x - position.x, floor.y - position.y, target.z - position.z};
                Vec3 focus;
                if (WriteVec(memory, player + kActorWorldPosition, {target.x, floor.y, target.z}) &&
                    ReadVec(memory, player + kActorFocusPosition, &focus) &&
                    WriteVec(memory, player + kActorFocusPosition, focus + moved)) {
                    const float taken = allowedDistance / distance;
                    gRoomOrigin[0] += mx * taken, gRoomOrigin[1] += mz * taken;
                    gLinkEye = gLinkEye + moved;
                    gRawEye = gRawEye + moved;
                    NoteRoomScaleMove(moved);   // His boots stay where they stand: VrRoomStepOffsets
                    if (trace)
                        std::fprintf(stderr, "TRIAEVUM_VR room-scale: Link moved %.1f units (%.0f%% of the step) to %.1f %.1f %.1f%s\n",
                                     Length(moved), taken * 100.0F, target.x, floor.y, target.z,
                                     ironWalk ? " (on the bottom in the Iron Boots)" : "");
                }
            } else if (trace) {
                std::fprintf(stderr, "TRIAEVUM_VR room-scale: held (%s)\n",
                             allowedDistance <= 0.05F ? "a wall" : "no floor there");
            }
        }
    }
    // What Link has not taken up stays the head's lean, at most kMaxLean
    lx = rx - gRoomOrigin[0], lz = rz - gRoomOrigin[1];
    leanLength = std::sqrt(lx * lx + lz * lz);
    if (leanLength > kMaxLean) {
        const float drop = 1.0F - kMaxLean / leanLength;
        gRoomOrigin[0] += lx * drop, gRoomOrigin[1] += lz * drop;
    }
    publish();
}

bool VrTrackingPointToWorld(const float local[3], float world[3]) {
    if (!gBody.Valid) return false;
    const float relative[3] = {local[0] - gBody.Centre.Position[0], local[1] - gBody.Centre.Position[1],
                               local[2] - gBody.Centre.Position[2]};
    const Vec3 v = BodyLocal(relative);
    const Vec3 out = gBody.Eye + (gBody.Right * v.x + gBody.Up * v.y + gBody.Back * v.z) * gBody.Units;
    world[0] = out.x, world[1] = out.y, world[2] = out.z;
    return true;
}

bool VrWorldPointToTracking(const float world[3], float local[3]) {
    if (!gBody.Valid || !(gBody.Units > 0.0F)) return false;
    const Vec3 relative = (Vec3{world[0], world[1], world[2]} - gBody.Eye) * (1.0F / gBody.Units);
    const float v[3] = {Dot(relative, gBody.Right) * MirrorX(), Dot(relative, gBody.Up), Dot(relative, gBody.Back)};
    float turned[3];
    Fast::Vr::Rotate(gBody.Centre.Orientation, v, turned);
    for (int axis = 0; axis < 3; ++axis) local[axis] = gBody.Centre.Position[axis] + turned[axis];
    return true;
}

bool VrTrackingDirectionToWorld(const float local[3], float world[3]) {
    if (!gBody.Valid) return false;
    const Vec3 v = BodyLocal(local);
    const Vec3 out = gBody.Right * v.x + gBody.Up * v.y + gBody.Back * v.z;
    world[0] = out.x, world[1] = out.y, world[2] = out.z;
    return true;
}

bool VrFirstPersonStick(float matrix[4]) {
  if (!gFirstPerson.load()) return false;
  for (int i = 0; i < 4; ++i) matrix[i] = gStick[i].load();
  return true;
}

bool VrCutsceneCamera() { return gCutsceneCamera.load(); }

void ApplyVrGreatFairyHead(uint32_t actor, uint32_t matrix, oot3d::recomp::a32::MemoryBus &memory) {
    if (gFirstPerson.load() && !gCutsceneCamera.load() && Fast::Vr::Running() && !Fast::Vr::GameCinema())
        ApplyGreatFairyGaze(memory, VrCurrentScene(memory), actor, matrix);
}

bool VrStoryCutscene() {
    return gCutsceneView.load() != CutsceneView::None && !gMagicNow.load() && Fast::Vr::Running() &&
           Fast::Vr::CurrentSettings().View == Fast::Vr::ViewMode::FirstPerson;
}

// Demo_Effect, params 9..14 (object 186, the six medallions). Its draw calls 0x3721E0 at
// 0x37215C to copy the actor matrix (+0x148) to the model (+0x7C). Only change that copy,
// after the native cue's visibility check. Actor position, updates, spin and timing stay native.
void ApplyVrSageMedallion(uint32_t actor, oot3d::recomp::a32::MemoryBus &memory) {
    if (!gBody.Valid || !gLinkEyeValid || !gFirstPerson.load() || gCutsceneView.load() != CutsceneView::Eyes ||
        Fast::Vr::GameCinema() || VrCurrentScene(memory) != 68 || !(gBody.Units > 0.0F)) return;
    uint16_t id = 0U, params = 0U;
    uint32_t model = 0U;
    if (!memory.Read16(actor, &id) || id != 0x8BU || !memory.Read16(actor + 0x1CU, &params) ||
        (params & 0xFFU) < 9U || (params & 0xFFU) > 14U || !memory.Read32(actor + 0x2A8U, &model) || model == 0U)
        return;
    // Keep the reward above the dialogue even when looking towards a sage instead of straight ahead.
    Fast::Vr::HeadState head;
    if (!Fast::Vr::LatestHead(&head)) return;
    constexpr float local[3] = {0.0F, 0.14F, -1.05F};
    float offset[3], xyz[3];
    Fast::Vr::Rotate(head.Head.Orientation, local, offset);
    for (int i = 0; i < 3; ++i) offset[i] += head.Head.Position[i];
    if (!VrTrackingPointToWorld(offset, xyz)) return;
    Vec3 row[3];
    for (uint32_t i = 0; i < 3U; ++i)
        if (!ReadVec(memory, actor + 0x148U + i * 16U, &row[i])) return;
    for (uint32_t i = 0; i < 3U; ++i) {
        const uint32_t dst = model + 0x7CU + i * 16U;
        if (!WriteVec(memory, dst, row[i] * 0.60F) ||
            !memory.Write32(dst + 12U, std::bit_cast<uint32_t>(xyz[i]))) return;
    }
    static uint32_t reported = 0U;
    if (reported != actor) {
        reported = actor;
        std::fprintf(stderr, "TRIAEVUM_VR sage medallion: params %04X, 105 cm ahead of headset, scale x0.60, scene 68\n", params);
    }
}

bool VrSubmittedView(float eye[3], float at[3], float up[3]) {
    std::scoped_lock lock(gSubmittedViewMutex);
    if (!gSubmittedView.Valid) return false;
    const Vec3 *sources[3] = {&gSubmittedView.Eye, &gSubmittedView.At, &gSubmittedView.Up};
    float *targets[3] = {eye, at, up};
    for (int i = 0; i < 3; ++i) {
        targets[i][0] = sources[i]->x, targets[i][1] = sources[i]->y, targets[i][2] = sources[i]->z;
    }
    return true;
}

namespace {
// The game's upright sprites turned to its camera's heading: their draws ask Camera_GetCamDirYaw (0x36E70C,
// the active camera's camDir yaw at camera+0x184) and turn the flat flame about the vertical by it, as on the
// N64 - not with the view's billboard matrix (FaceBillboard). That camera is the game's own, behind Link (only
// the drawn view takes the head), so a torch beside the player would show its edge, one walked past would
// turn away, and standing still they would all keep that camera's last heading. At each call's return (the
// block after the bl: a return site's block fires every call) r0, the heading, becomes the heading from the
// eyes to the actor - as if the camera looked straight at it: the sprite faces the player from any side, upright.
// Each site's actor (its register there) is checked by id; TRIAEVUM_VR_FLAMES_FACE=0: the game's own.
struct CamYawSprite {
    uint32_t Return;     // the block after the bl 0x36E70C
    uint16_t ActorId;    // the actor whose draw it is
    uint8_t Register;    // the register holding that actor there
    const char *Name;
};
constexpr CamYawSprite kCamYawSprites[] = {
    {0x00211B8CU, 0x0008U, 4U, "En_Light (lamps, lanterns, fires)"},
    {0x002866E4U, 0x005EU, 4U, "Obj_Syokudai (torch stands)"},
    {0x0029D6DCU, 0x0105U, 4U, "Bg_Po_Syokudai (the Poe sisters' torches)"},
    {0x00149D34U, 0x0069U, 4U, "En_Bb (the Bubbles' fire)"},
    {0x0026A5D4U, 0x00F0U, 4U, "En_Ice_Hono (blue fire)"},
    // Both Crater vents share this draw. Face each upright plume towards the
    // midpoint of the eyes so turning in place doesn't spin it about its base.
    {0x002AD51CU, 0x00BFU, 4U, "Death Mountain Crater smoke"},
    {0x00269F68U, 0x011CU, 4U, "En_Honotrap (the flame traps' fire)"},
    {0x00255A38U, 0x017EU, 4U, "actor 0x17E (a gameplay_keep light)"},
    {0x00249D98U, 0x00A3U, 4U, "En_Fd_Fire (Flare Dancer's fire: its stretch)"},
    {0x00249DECU, 0x00A3U, 4U, "En_Fd_Fire (Flare Dancer's fire)"},
    {0x00276CC4U, 0x00F7U, 4U, "Bg_Haka_Gate (the Shadow Temple's flame wall)"},
    {0x0037A238U, 0x0045U, 5U, "Bg_Hidan_Sekizou (the fire statues' flames: their order)"},
    {0x0037A2E8U, 0x0045U, 5U, "Bg_Hidan_Sekizou (the fire statues' flames)"},
    {0x003828C4U, 0x0044U, 5U, "Bg_Hidan_Rsekizou (the turning statue's flames)"},
    {0x0038B09CU, 0x004AU, 6U, "Bg_Spot00_Hanebasi (the drawbridge's torches)"},
};
constexpr size_t kCamYawSpriteCount = sizeof(kCamYawSprites) / sizeof(kCamYawSprites[0]);

// Where your eyes are in the game's world: first person, the head through the body frame (the hands' way);
// else the view the camera last submitted
bool VrEyeWorld(Vec3 *out) {
    Fast::Vr::HeadState head;
    float world[3];
    if (gBody.Valid && Fast::Vr::LatestHead(&head) && VrTrackingPointToWorld(head.Head.Position, world)) {
        *out = {world[0], world[1], world[2]};
        return true;
    }
    std::scoped_lock lock(gSubmittedViewMutex);
    if (!gSubmittedView.Valid) return false;
    *out = gSubmittedView.Eye;
    return true;
}
} // namespace

std::vector<uint32_t> VrCamYawSpriteHooks() {
    std::vector<uint32_t> hooks;
    for (const auto &site : kCamYawSprites) hooks.push_back(site.Return);
    return hooks;
}

bool IsVrCamYawSprite(uint32_t pc) {
    for (const auto &site : kCamYawSprites)
        if (site.Return == pc) return true;
    return false;
}

void ApplyVrCamYawSprite(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    static const bool off = [] {
        const char *value = std::getenv("TRIAEVUM_VR_FLAMES_FACE");
        return value != nullptr && value[0] == '0';
    }();
    if (off || !Fast::Vr::Running() || Fast::Vr::GameCinema()) return;
    size_t index = 0U;
    while (index < kCamYawSpriteCount && kCamYawSprites[index].Return != pc) ++index;
    if (index == kCamYawSpriteCount) return;
    const CamYawSprite &site = kCamYawSprites[index];
    static bool reported[kCamYawSpriteCount] = {};
    static bool mismatched[kCamYawSpriteCount] = {};
    const uint32_t actor = state.r[site.Register];
    uint16_t id = 0U;
    if (actor == 0U || !memory.Read16(actor, &id) || id != site.ActorId) {
        if (!mismatched[index]) {
            mismatched[index] = true;
            std::fprintf(stderr, "TRIAEVUM_VR flames: %s's draw at 0x%08X without its actor in r%u (0x%08X, id 0x%X): left alone\n",
                         site.Name, pc, site.Register, actor, id);
        }
        return;
    }
    Vec3 position, eye;
    if (!ReadVec(memory, actor + kActorWorldPosition, &position) || !VrEyeWorld(&eye)) return;
    const float dx = position.x - eye.x, dz = position.z - eye.z;
    if (std::hypot(dx, dz) < 1.0F) return;   // Straight above or below: as the game has it
    const auto yaw = static_cast<int16_t>(
        static_cast<uint16_t>(static_cast<int32_t>(std::lround(std::atan2(dx, dz) * 32768.0F / kPi)) & 0xFFFF));
    if (!reported[index]) {
        reported[index] = true;
        std::fprintf(stderr, "TRIAEVUM_VR flames face the eyes: %s - the game camera's heading %.0f degrees, the eyes' %.0f\n",
                     site.Name, static_cast<float>(static_cast<int16_t>(state.r[0] & 0xFFFFU)) * 180.0F / 32768.0F,
                     static_cast<float>(yaw) * 180.0F / 32768.0F);
    }
    state.r[0] = static_cast<uint32_t>(static_cast<int32_t>(yaw));   // Sign-extended, as the function returns it
}

namespace {
// Lightning bolts (the N64's Environment_DrawLightning): 0x45FEB0, called from Play_Draw at 0x2E2BE4 with r0 the
// PlayState, runs 12 bolts (0x5A2AE0, 32 bytes each: +0x00 state 0 start / 1 wait / 2 drawn / 0xFF off, +0x04
// offset, +0x10 position, +0x1C/+0x1D tilt in degrees, +0x1E frame). Each drawn bolt has its own model,
// PlayState+0x33B4 + 4 x index: its position goes to model+0x3C and its tilted, scaled 3x4 to model+0x54, then
// 0x371EAC queues the model and passes the current view's billboard (view+0x174, the view at 0x5BE5B8+0xFC) to
// its vtable[2]. In VR that billboard holds the head's axes (FaceBillboard), so a bolt would roll and tilt with the
// head. At the block before that call, 0x4603CC (r5 the bolt's index, r0 PlayState+0x3190 + 4 x index), the
// billboard is replaced by one that faces the eyes from the bolt's position with the world's up, as the sun and
// moon are (FaceSkySprite); at 0x460470, the loop's next step, the view's own billboard is put back.
// TRIAEVUM_VR_BOLTS_FACE=0: the game's own.
// Tests: TRIAEVUM_VR_TEST_BOLTS=<seconds> starts every idle bolt (state 0xFF -> 0) that often, in any area.
constexpr uint32_t kLightningBolts = 0x005A2AE0U, kLightningBoltStride = 0x20U, kLightningBoltCount = 12U;
constexpr uint32_t kLightningBoltDraw = 0x004603CCU, kLightningBoltNext = 0x00460470U;
uint32_t gBoltView = 0U;            // the view whose billboard is replaced, 0 when none
uint32_t gBoltSaved[12] = {};       // that billboard as it was

bool BoltsFaceEyes() {
    static const bool on = [] {
        const char *value = std::getenv("TRIAEVUM_VR_BOLTS_FACE");
        return value == nullptr || value[0] != '0';
    }();
    return on;
}

void RestoreBoltBillboard(oot3d::recomp::a32::MemoryBus &memory) {
    if (gBoltView == 0U) return;
    for (uint32_t i = 0; i < 12U; ++i) (void)memory.Write32(gBoltView + 0x174U + i * 4U, gBoltSaved[i]);
    gBoltView = 0U;
}
} // namespace

std::vector<uint32_t> VrLightningBoltHooks() { return {kLightningBoltDraw, kLightningBoltNext}; }

bool IsVrLightningBoltHook(uint32_t pc) { return pc == kLightningBoltDraw || pc == kLightningBoltNext; }

void ApplyVrLightningBolt(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    if (pc == kLightningBoltNext) {
        RestoreBoltBillboard(memory);
        return;
    }
    RestoreBoltBillboard(memory);   // A draw without its loop step: never leave one replaced
    if (!BoltsFaceEyes() || !Fast::Vr::Running() || Fast::Vr::GameCinema()) return;
    uint32_t play = 0U, model = 0U, view = 0U;
    if (!memory.Read32(0x005043E0U, &play) || play == 0U || state.r[0] != play + 0x3190U + 4U * state.r[5] ||
        state.r[5] >= kLightningBoltCount || !memory.Read32(state.r[0] + 0x224U, &model) || model == 0U ||
        !memory.Read32(0x005BE5B8U + 0xFCU, &view) || view == 0U || !IsBillboard(view + 0x174U, memory))
        return;
    Vec3 position, eye;
    if (!ReadVec(memory, model + 0x3CU, &position) || !VrEyeWorld(&eye)) return;
    const Vec3 back = eye - position;
    const float distance = Length(back);
    if (!(distance > 1.0F)) return;
    Vec3 axes[3];
    axes[2] = back * (1.0F / distance);
    Vec3 up = Vec3{0.0F, 1.0F, 0.0F} - axes[2] * axes[2].y;
    if (!(Length(up) > 1.0e-3F)) return;   // Straight above or below: as the game has it
    axes[1] = up * (1.0F / Length(up));
    axes[0] = Cross(axes[1], axes[2]);
    for (uint32_t i = 0; i < 12U; ++i)
        if (!memory.Read32(view + 0x174U + i * 4U, &gBoltSaved[i])) return;
    gBoltView = view;
    WriteBillboard(view + 0x174U, axes, memory);
    static bool reported = false;
    if (!reported) {
        reported = true;
        std::fprintf(stderr, "TRIAEVUM_VR lightning bolts face the eyes (bolt %u at %.0f %.0f %.0f, %.0f units away)\n",
                     state.r[5], position.x, position.y, position.z, distance);
    }
}

void VrTestBolts(oot3d::recomp::a32::MemoryBus &memory) {
    static const float every = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TEST_BOLTS");
        return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
    }();
    if (!(every > 0.0F)) return;
    static auto last = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::duration<float>(every)) return;
    last = now;
    uint32_t play = 0U;
    if (!memory.Read32(0x005043E0U, &play) || play == 0U) return;
    unsigned started = 0U;
    for (uint32_t i = 0; i < kLightningBoltCount; ++i) {
        uint8_t boltState = 0U;
        if (memory.Read8(kLightningBolts + i * kLightningBoltStride, &boltState) && boltState == 0xFFU &&
            memory.Write8(kLightningBolts + i * kLightningBoltStride, 0U))
            ++started;
    }
    if (started != 0U) std::fprintf(stderr, "TRIAEVUM_VR test bolts: %u started\n", started);
}

void UpdateVrDaySpeed(oot3d::recomp::a32::MemoryBus &memory) {
    // The clock: SaveContext +0x0C, 0x10000 a day, stepped by the game a little each frame where
    // time flows (as the issue log reads it)
    constexpr uint32_t kDayTime = kSaveContext + 0x0CU;
    constexpr int kLargestStep = 96;   // More at once is a jump: the Sun's Song, sleeping, a scene's time
    static bool known = false;
    static uint16_t last = 0U;
    static float carry = 0.0F;
    uint16_t now = 0U;
    if (!memory.Read16(kDayTime, &now)) {
        known = false;
        return;
    }
    const float speed = Fast::Vr::Active() ? Fast::Vr::CurrentSettings().DaySpeed : 1.0F;
    const int step = static_cast<int16_t>(static_cast<uint16_t>(now - last));
    if (!known || step < 0 || step > kLargestStep || std::fabs(speed - 1.0F) < 1.0e-3F) {
        known = true, last = now, carry = 0.0F;
        return;
    }
    if (step == 0) return;
    const float scaled = static_cast<float>(step) * speed + carry;
    const int whole = static_cast<int>(std::floor(scaled));
    carry = scaled - static_cast<float>(whole);
    const auto next = static_cast<uint16_t>(last + whole);
    if (next != now) (void)memory.Write16(kDayTime, next);
    // TRIAEVUM_VR_DAY_TRACE=1: the clock's steps and what they became, now and then
    static const bool trace = std::getenv("TRIAEVUM_VR_DAY_TRACE") != nullptr;
    static unsigned traced = 0U;
    if (trace && (traced++ % 60U) == 0U)
        std::fprintf(stderr, "TRIAEVUM_VR day: the game stepped the clock %d, at %.2fx it moves %d (0x%04X)\n", step,
                     static_cast<double>(speed), whole, next);
    last = next;
}

void UpdateVrKingZora(oot3d::recomp::a32::MemoryBus &memory) {
    // En_Kz: what he does now (+0xCB8), his speed (+0x6C) and his animation's (+0x1A4 + 0x40). He starts to shuffle at
    // 0.1 and 1 and nothing writes them again until he is there; the sound follows the animation's own frames.
    constexpr uint16_t kKingZora = 0x164U;
    constexpr int kZorasDomain = 88;
    constexpr uint32_t kCharacters = 4U, kAction = 0xCB8U, kSpeed = 0x6CU, kAnimationSpeed = 0x1E4U;
    constexpr uint32_t kWaits = 0x003C60C4U, kSetsOff = 0x001521C8U, kShuffles = 0x003B8E4CU;
    static uint32_t scaled = 0U;   // He whose speed is not the game's
    uint32_t play = 0U, actor = 0U;
    if (VrCurrentScene(memory) != kZorasDomain || !memory.Read32(0x005043E0U, &play) || play == 0U ||
        !memory.Read32(play + kPlayPlayerHead + (kCharacters - 2U) * 8U, &actor)) {
        scaled = 0U;
        return;
    }
    uint16_t id = 0U;
    for (int guard = 0; actor != 0U && guard < 256; ++guard) {
        if (!memory.Read16(actor, &id) || id == kKingZora) break;
        if (!memory.Read32(actor + 0x130U, &actor)) return;
    }
    uint32_t action = 0U;
    if (actor == 0U || id != kKingZora || !memory.Read32(actor + kAction, &action)) return;
    // The game runs him only while its view has him. With the head turned from him as he speaks he would miss the end of
    // his words, never set off, and hear nothing more until the area is entered again: he is always run instead (0x10)
    constexpr uint32_t kFlags = 0x4U, kAlwaysRun = 0x10U;
    uint32_t flags = 0U;
    if ((action == kWaits || action == kSetsOff || action == kShuffles) && Fast::Vr::Active() && gFirstPerson.load() &&
        memory.Read32(actor + kFlags, &flags) && (flags & kAlwaysRun) == 0U)
        (void)memory.Write32(actor + kFlags, flags | kAlwaysRun);
    // Tests: TRIAEVUM_VR_TEST_KING_ZORA=<seconds>: he sets off that long after he is first met; his way traced
    static const float test = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TEST_KING_ZORA");
        return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
    }();
    if (test > 0.0F) {
        static const auto met = std::chrono::steady_clock::now();
        static float traced = -1.0F;
        static uint32_t before = 0U;
        const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - met).count();
        if (t >= test && action == kWaits) (void)memory.Write32(actor + kAction, kSetsOff);
        if (t - traced >= 1.0F || action != before) {
            uint32_t bits[5] = {};
            for (uint32_t i = 0; i < 3U; ++i) (void)memory.Read32(actor + 0x28U + i * 4U, &bits[i]);
            (void)memory.Read32(actor + kSpeed, &bits[3]), (void)memory.Read32(actor + kAnimationSpeed, &bits[4]);
            std::fprintf(stderr, "TRIAEVUM_VR King Zora at %.2f s: action %08X at %.1f %.1f %.1f, speed %.2f, animation %.2f\n",
                         t, action, std::bit_cast<float>(bits[0]), std::bit_cast<float>(bits[1]), std::bit_cast<float>(bits[2]),
                         std::bit_cast<float>(bits[3]), std::bit_cast<float>(bits[4]));
            traced = t, before = action;
        }
    }
    if (action != kShuffles) {
        scaled = 0U;
        return;
    }
    const float speed = Fast::Vr::Active() ? Fast::Vr::CurrentSettings().KingZoraSpeed : 1.0F;
    if (speed == 1.0F && scaled != actor) return;
    (void)memory.Write32(actor + kSpeed, std::bit_cast<uint32_t>(0.1F * speed));
    (void)memory.Write32(actor + kAnimationSpeed, std::bit_cast<uint32_t>(speed));
    // His heading (+0x36) turns to the next point of his path by so much a frame: enough at his own pace, in circles at a
    // faster one. Straight at it instead: the path his params name, its points three shorts each, the next +0xD3E
    uint32_t paths = 0U, points = 0U, x = 0U, z = 0U;
    uint16_t params = 0U, next = 0U, toX = 0U, toZ = 0U;
    if (speed != 1.0F && memory.Read16(actor + 0x1CU, &params) && (params >> 8U) != 0xFFU && memory.Read16(actor + 0xD3EU, &next) &&
        next < 64U && memory.Read32(play + 0x5C20U, &paths) && paths != 0U &&
        memory.Read32(paths + (params >> 8U) * 8U + 4U, &points) && points != 0U && memory.Read16(points + next * 6U, &toX) &&
        memory.Read16(points + next * 6U + 4U, &toZ) && memory.Read32(actor + 0x28U, &x) && memory.Read32(actor + 0x30U, &z)) {
        const float heading = std::atan2(static_cast<float>(static_cast<int16_t>(toX)) - std::bit_cast<float>(x),
                                         static_cast<float>(static_cast<int16_t>(toZ)) - std::bit_cast<float>(z));
        (void)memory.Write16(actor + 0x36U, static_cast<uint16_t>(std::lround(heading * 10430.378F) & 0xFFFF));
    }
    scaled = speed == 1.0F ? 0U : actor;
}

float VrTownFarPlane(oot3d::recomp::a32::MemoryBus &memory, float gameFar) {
    static const float wanted = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TOWN_FAR");
        return value != nullptr ? std::strtof(value, nullptr) : 8000.0F;
    }();
    if (!(wanted > 0.0F) || !VrTownRebuild() || !Fast::Vr::Running() || !gFirstPerson.load() || !std::isfinite(gameFar)) return gameFar;
    const int scene = VrCurrentScene(memory);
    // From the drawbridge all of Hyrule Field is drawn (oot3d_vr_town.cpp): out to its far hills
    constexpr float kFieldFar = 28000.0F;
    if ((scene == 27 || scene == 29) && gameFar < kFieldFar) return kFieldFar;
    if (gameFar >= wanted) return gameFar;
    static int traced = -1;
    if (scene != traced) {
        traced = scene;
        std::fprintf(stderr, "TRIAEVUM_VR town far plane: scene %d, the game's %.0f -> %.0f\n", scene, gameFar,
                     scene >= 27 && scene <= 37 ? wanted : gameFar);
    }
    return scene >= 27 && scene <= 37 ? wanted : gameFar;
}

void PlantVrLakeSign(oot3d::recomp::a32::MemoryBus &memory) {
    // En_A_Obj's arrow sign, the way back to the field: the area's two lists place it at -1018 and -1013, over grass drawn
    // at -1021.0 to -1021.9 about its post. Seen from Link's own height the gap shows.
    constexpr int kLakeHylia = 87;
    constexpr uint16_t kPlacedObject = 0x39U, kArrowToTheField = 0x010AU;
    constexpr uint32_t kProps = 6U, kHomeHeight = 0x0CU, kHeight = kActorWorldPosition + 4U;
    constexpr float kPlanted = -1022.5F;
    uint32_t play = 0U, actor = 0U;
    if (VrCurrentScene(memory) != kLakeHylia || !memory.Read32(0x005043E0U, &play) || play == 0U ||
        !memory.Read32(play + kPlayPlayerHead + (kProps - 2U) * 8U, &actor))
        return;
    for (int guard = 0; actor != 0U && guard < 256; ++guard) {
        uint16_t id = 0U, params = 0U;
        uint32_t x = 0U, y = 0U, z = 0U;
        if (memory.Read16(actor, &id) && id == kPlacedObject && memory.Read16(actor + 0x1CU, &params) && params == kArrowToTheField &&
            memory.Read32(actor + kActorWorldPosition, &x) && memory.Read32(actor + kHeight, &y) && memory.Read32(actor + kActorWorldPosition + 8U, &z) &&
            std::bit_cast<float>(x) == -1835.0F && std::bit_cast<float>(z) == 995.0F && std::bit_cast<float>(y) != kPlanted) {
            (void)memory.Write32(actor + kHeight, std::bit_cast<uint32_t>(kPlanted));
            (void)memory.Write32(actor + kHomeHeight, std::bit_cast<uint32_t>(kPlanted));
        }
        if (!memory.Read32(actor + 0x130U, &actor)) return;
    }
}

int VrCurrentScene(oot3d::recomp::a32::MemoryBus &memory) {
    uint32_t game = 0U;
    uint8_t kind = 0U;
    uint16_t scene = 0xFFFFU;
    if (!memory.Read32(kCurrentGameState, &game) || game == 0U || !memory.Read8(game + kGameStateKind, &kind) ||
        kind != 3U || !memory.Read16(game + kPlaySceneNumber, &scene))
        return -1;
    return static_cast<int16_t>(scene);
}

bool ReadVrGraphicsHeap(oot3d::recomp::a32::MemoryBus &memory, VrGraphicsHeap *out) {
    // The heap ('EXPH' at +0x18): its bounds +0x30 / +0x34, its free blocks' list +0x3C (each block 'FR'
    // +0, its size +4, the next +0xC), the allocations it holds +0x54 (the game's own count)
    constexpr uint32_t kHeap = 0x005B4F64U;
    uint32_t magic = 0U, start = 0U, end = 0U, block = 0U;
    VrGraphicsHeap heap;
    if (!memory.Read32(kHeap + 0x18U, &magic) || magic != 0x45585048U || !memory.Read32(kHeap + 0x30U, &start) ||
        !memory.Read32(kHeap + 0x34U, &end) || !memory.Read32(kHeap + 0x3CU, &block) ||
        !memory.Read32(kHeap + 0x54U, &heap.Live))
        return false;
    heap.Total = end - start;
    for (uint32_t guard = 0U; block != 0U && guard < 4096U; ++guard) {
        uint16_t mark = 0U;
        uint32_t size = 0U, next = 0U;
        if (!memory.Read16(block, &mark) || mark != 0x4652U || !memory.Read32(block + 4U, &size) ||
            !memory.Read32(block + 12U, &next))
            break;
        heap.FreeBytes += size;
        heap.Largest = std::max(heap.Largest, size);
        ++heap.FreeBlocks;
        block = next;
    }
    *out = heap;
    return true;
}

void TraceVrGraphicsHeap(oot3d::recomp::a32::MemoryBus &memory) {
    static auto last = std::chrono::steady_clock::time_point{};
    static VrGraphicsHeap told;
    static bool low = false;
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::seconds(1)) return;
    VrGraphicsHeap heap;
    if (!ReadVrGraphicsHeap(memory, &heap)) return;
    const bool nowLow = heap.Largest < (1U << 20U);
    static auto lastLine = std::chrono::steady_clock::time_point{};
    const bool changed = heap.Live != told.Live || heap.FreeBytes / 65536U != told.FreeBytes / 65536U;
    last = now;
    if ((nowLow && !low) || (changed && now - lastLine >= std::chrono::seconds(10))) {
        lastLine = now;
        told = heap;
        uint32_t game = 0U;
        int current = -1, previous = -1;
        if (memory.Read32(kCurrentGameState, &game) && game != 0U) {
            uint8_t room = 0xFFU;
            if (memory.Read8(game + 0x4C30U, &room)) current = static_cast<int8_t>(room);
            if (memory.Read8(game + 0x4C30U + 0x3DCU, &room)) previous = static_cast<int8_t>(room);
        }
        std::fprintf(stderr,
                     "TRIAEVUM_VR graphics heap%s: %.0f KB free of %.1f MB (largest %.0f KB, %u free blocks), %u held; "
                     "scene %d, rooms %d and %d\n",
                     nowLow && !low ? " LOW" : "", heap.FreeBytes / 1024.0, heap.Total / 1048576.0, heap.Largest / 1024.0,
                     heap.FreeBlocks, heap.Live, VrCurrentScene(memory), current, previous);
    }
    low = nowLow;
}

namespace {
// The game's graphics memory as it starts (its main thread's start-up, 0x4160EC / 0x416608): a fixed 27 MB
// of device memory (mov r0, #0x1B00000; bl SetDeviceMemorySize 0x302058, back at 0x416120), and from it
// a fixed 19 MB for the graphics heap (mov r1, #0x1300000; bl 0x3222DC, back at 0x4166F0; then its set-up
// 0x417240 with r2 the same size, back at 0x416704). The rest of the app's 64 MB goes to the main heap,
// worked out before - so a New 3DS's extra memory alone would never reach the graphics heap.
constexpr uint32_t kSetDeviceMemorySize = 0x00302058U, kSetDeviceMemoryBack = 0x00416120U;
constexpr uint32_t kExpandedHeapAlloc = 0x003222DCU, kGraphicsHeapAllocBack = 0x004166F0U;
constexpr uint32_t kGraphicsHeapSetUp = 0x00417240U, kGraphicsHeapSetUpBack = 0x00416704U;
constexpr uint32_t kGameDeviceMemory = 0x01B00000U, kGameGraphicsHeap = 0x01300000U;
bool gDeviceMemoryGrown = false, gGraphicsHeapGrown = false;
}  // namespace

uint32_t GraphicsHeapExtraBytes() {
    static const uint32_t extra = [] {
        int megabytes = 16;
        if (const char *text = std::getenv("TRIAEVUM_GL_HEAP_EXTRA_MB"); text != nullptr && *text != '\0')
            megabytes = std::atoi(text);
        return static_cast<uint32_t>(std::clamp(megabytes, 0, 32)) << 20U;
    }();
    return extra;
}

std::vector<uint32_t> GraphicsHeapHooks() {
    if (GraphicsHeapExtraBytes() == 0U) return {};
    return {kSetDeviceMemorySize, kExpandedHeapAlloc, kGraphicsHeapSetUp};
}

bool IsGraphicsHeapHook(uint32_t pc) {
    return pc == kSetDeviceMemorySize || pc == kExpandedHeapAlloc || pc == kGraphicsHeapSetUp;
}

void ApplyGraphicsHeapSize(uint32_t pc, oot3d::recomp::a32::GuestState &state) {
    const uint32_t extra = GraphicsHeapExtraBytes();
    if (extra == 0U) return;
    const uint32_t back = state.r[14];
    // Each step only after the one before it: the heap never asks for more than the device memory holds.
    if (pc == kSetDeviceMemorySize && back == kSetDeviceMemoryBack && state.r[0] == kGameDeviceMemory &&
        !gDeviceMemoryGrown) {
        state.r[0] += extra;
        gDeviceMemoryGrown = true;
    } else if (pc == kExpandedHeapAlloc && back == kGraphicsHeapAllocBack && state.r[1] == kGameGraphicsHeap &&
               gDeviceMemoryGrown && !gGraphicsHeapGrown) {
        state.r[1] += extra;
        gGraphicsHeapGrown = true;
    } else if (pc == kGraphicsHeapSetUp && back == kGraphicsHeapSetUpBack && state.r[2] == kGameGraphicsHeap &&
               gGraphicsHeapGrown && state.r[1] != 0U) {
        state.r[2] += extra;
        std::fprintf(stderr, "TRIAEVUM graphics heap: %u MB, not the game's 19 (device memory %u MB, not 27)\n",
                     (kGameGraphicsHeap + extra) >> 20U, (kGameDeviceMemory + extra) >> 20U);
    }
}

void AddVrBodyTurn(float radians) {
  radians *= MirrorX();   // Master Quest: a turn to your right is to the mirrored world's left
  float pending = gPendingTurn.load();
  while (!gPendingTurn.compare_exchange_weak(pending, pending + radians)) {}
}

bool ApplyVrFrustum(float pictureAspect, float nearPlane, float *left, float *right, float *bottom,
                    float *top) {
    if (!Fast::Vr::Running() || !(nearPlane > 0.0F) || !std::isfinite(nearPlane)) return false;
    // Master Quest: the game's stereo camera (0x300F28, 0x300F4C) takes its eyes' frusta from its
    // mirrored projection (Gameplay_UpdateViewProjectionState's diag(-1, 1, 1, 1)), so they come
    // mirrored - left and right negated, left past right - and that mirror is the picture's: its
    // culling (0x54CC28) is flipped to match. The headset's frustum keeps it (else the world is
    // drawn unmirrored with the mirror's culling: inside out).
    const bool mirroredFrustum = *left > *right;
    // The cinema: the game's own field of view for its 16:9 picture (its scales noted: the
    // cinema's 3D gives depth to the scene camera's draws only)
    if (Fast::Vr::GameCinema()) {
        if (*right != *left && *top > *bottom)
            Fast::Vr::NoteGameProjectionScales(2.0F * nearPlane / std::fabs(*right - *left), 2.0F * nearPlane / (*top - *bottom));
        return false;
    }
    Fast::Vr::Fov fov;
    if (!Fast::Vr::FrustumHalfAngles(pictureAspect, &fov)) return false;
    // The game's own frustum, before it is widened below: what its 3DS camera shows (LinkInGameFrame)
    {
        const float across = std::max(std::fabs(*left), std::fabs(*right)) / nearPlane;
        const float upDown = std::max(std::fabs(*top), std::fabs(*bottom)) / nearPlane;
        if (across > 0.05F && across < 10.0F && upDown > 0.05F && upDown < 10.0F)
            gGameFrustumTan[0].store(across), gGameFrustumTan[1].store(upDown);
    }
    static bool nearReported = false;
    if (!nearReported && gFirstPerson.load()) {
        nearReported = true;
        std::fprintf(stderr, "TRIAEVUM_VR first person: the game's near plane %.2f units\n", nearPlane);
    }
    // Without the head in the game's camera, its culling must cover where the head turns: the
    // frustum is widened (the renderer narrows the projection back for the eyes)
    const float widening = Fast::Vr::CullWideningScale();
    *left = nearPlane * std::tan(fov.Left) * widening;
    *right = nearPlane * std::tan(fov.Right) * widening;
    *bottom = nearPlane * std::tan(fov.Down) * widening;
    *top = nearPlane * std::tan(fov.Up) * widening;
    // The projection's view x and y scales (2n / (r - l), 2n / (t - b)), for the renderer to know it
    Fast::Vr::NoteGameProjectionScales(2.0F * nearPlane / (*right - *left), 2.0F * nearPlane / (*top - *bottom));
    Fast::Vr::NoteAppliedFrustum(fov);
    if (mirroredFrustum) {
        // The frustum's mirror image: view x negated
        *left = -*left, *right = -*right;
        static bool told = false;
        if (!told) {
            told = true;
            std::fprintf(stderr, "TRIAEVUM_VR the game's frustum is mirrored (Master Quest%s): the headset's kept mirrored\n",
                         gMirrored.load() ? "" : " - though its mirror byte is not set");
        }
    }
    return true;
}

// Master Quest's mirror (gMirrored), each host frame: SaveContext +0x0E, read as the game reads it
// for its projections. Tests: TRIAEVUM_VR_TEST_MIRROR=1 sets it in play (the game mirrors its view,
// culling and Circle Pad at once; the scene's own setup stays the normal quest's until the next load)
void UpdateVrWorldMirror(oot3d::recomp::a32::MemoryBus &memory) {
    static const bool test = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TEST_MIRROR");
        return value != nullptr && value[0] == '1';
    }();
    uint8_t masterQuest = 0U;
    if (test) {
        uint32_t game = 0U, gameMode = 1U;
        uint8_t kind = 0U;
        if (memory.Read32(kCurrentGameState, &game) && game != 0U && memory.Read8(game + kGameStateKind, &kind) &&
            kind == 3U && memory.Read32(kSaveGameMode, &gameMode) && (gameMode == 0U || TestScenarioPlay()) &&
            memory.Read8(kSaveMasterQuest, &masterQuest) && masterQuest == 0U) {
            (void)memory.Write8(kSaveMasterQuest, 1U);
            std::fprintf(stderr, "TRIAEVUM_VR test: Master Quest's mirror set (SaveContext +0x0E = 1)\n");
        }
    }
    if (!memory.Read8(kSaveMasterQuest, &masterQuest)) return;
    const bool mirrored = masterQuest != 0U && Fast::Vr::Active();
    if (gMirrored.exchange(mirrored) != mirrored)
        std::fprintf(stderr, "TRIAEVUM_VR Master Quest: the world is %s\n",
                     mirrored ? "mirrored - the head, eyes, hands, stick and turns mirrored into it" : "the normal one");
    Fast::Vr::SetWorldMirrored(mirrored);
}

bool VrWorldMirrored() { return gMirrored.load(); }

namespace {
std::atomic<bool> gCurtainHold{false};   // HoldVrCurtain
}

void HoldVrCurtain(bool hold) { gCurtainHold.store(hold); }

bool VrLeavingPlay() { return gLeavingPlay.load(); }

// The N64's own quit fades to black in 60 of its video frames (its fade's timer, gSaveContext.transFadeDuration 60, counts
// the 60 Hz frames - updateRate 3 a 20 fps game frame): 1.0 s, 1.2 s on a PAL console. The 3DS's fade (play +0x5C2D 20)
// is 0.9 s and stepped at its 30 frames a second; the curtain takes 1.2 s, evenly
float VrPlayEndFade() { return 1.2F; }

void VrDumpEvent(const char *name) {
    // Tests: TRIAEVUM_VR_DUMP_EVENT="<name>[:<seconds>]" - the numbered dumps (TRIAEVUM_VR_DUMP, _EVERY, _COUNT) start
    // that long after the first such event (the default -0.0): leave, open, menuend, fileend, quit, gameover, save,
    // pause, pauseclose, platform
    // ("<name>@<n>[:<seconds>]": its n-th time)
    static const char *wanted = std::getenv("TRIAEVUM_VR_DUMP_EVENT");
    static bool fired = false;
    static std::map<std::string, int> seen;
    if (wanted == nullptr || fired || name == nullptr) return;
    const size_t length = std::strlen(name);
    if (std::strncmp(wanted, name, length) != 0 ||
        (wanted[length] != '\0' && wanted[length] != ':' && wanted[length] != '@'))
        return;
    const char *rest = wanted + length;
    const int nth = *rest == '@' ? std::atoi(rest + 1) : 1;
    if (++seen[name] < nth) return;
    while (*rest != '\0' && *rest != ':') ++rest;
    fired = true;
    const float offset = *rest == ':' ? std::strtof(rest + 1, nullptr) : 0.0F;
    Fast::Vr::HandSample clock;
    const double at = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : 0.0;
    Fast::Vr::DumpPicturesFrom(static_cast<float>(std::max(0.0, at + offset)));
    std::fprintf(stderr, "TRIAEVUM_VR dump event %s at %.2f s: dumps from %.2f s\n", name, at, at + offset);
}

bool UpdateVrCinema(oot3d::recomp::a32::MemoryBus &memory) {
    UpdateVrWorldMirror(memory);
    UpdateVrCutsceneView(memory);
    if (!Fast::Vr::Active() || !Fast::Vr::CurrentSettings().Cinema) {
        Fast::Vr::SetCinemaTitle(false);
        Fast::Vr::SetCinema(false);
        return false;
    }
    static bool cinema = false;
    static unsigned entering = 0U;
    static auto playingSince = std::chrono::steady_clock::now();
    uint32_t game = 0U, gameMode = 0U, cutsceneIndex = 0U;
    uint8_t kind = 0U, running = 0U, cutscene = 0U;
    const bool readGame = memory.Read32(kCurrentGameState, &game) &&
                          (game == 0U || (memory.Read8(game + kGameStateKind, &kind) &&
                                          memory.Read8(game + kGameStateRunning, &running)));
    const char *reason = nullptr;
    bool want = cinema;   // a scene being changed (or unreadable): unchanged
    // The title, its intro and the file select - flat on the screen unless title_3d - or a cutscene
    static bool title = false;
    if (readGame && (game == 0U || kind != 3U)) {
        want = true, reason = "no play scene (boot screens, file select)";
        title = true;
    } else if (readGame && running == 2U && memory.Read32(kSaveGameMode, &gameMode) &&
               memory.Read32(kSaveCutscene, &cutsceneIndex) && memory.Read8(game + kPlayCutsceneState, &cutscene)) {
        want = (gameMode != 0U && !TestScenarioPlay()) || static_cast<int32_t>(cutsceneIndex) >= 0xFFF0 || cutscene != 0U;
        // (vr.cfg first_person_cutscenes: a cutscene in play stays in the world, seen from the game's camera -
        // ApplyVrViewSubmission's cutscene camera)
        if (want && gameMode == 0U && Fast::Vr::CurrentSettings().FirstPersonCutscenes) want = gIntroTheatre.load();
        // (magic is seen from Link's eyes whatever the setting: never the cinema)
        if (want && gameMode == 0U && gMagicNow.load()) want = false;
        // Tests: TRIAEVUM_VR_TEST_CINEMA=<seconds> - play on the cinema screen too from that many seconds after the
        // start (after the test warp: it waits for play), as a cutscene would be: an area's name card in the
        // cinema, as a boss's is in its introduction
        static const float testCinema = [] {
            const char *value = std::getenv("TRIAEVUM_VR_TEST_CINEMA");
            return value != nullptr ? std::strtof(value, nullptr) : -1.0F;
        }();
        static const auto started = std::chrono::steady_clock::now();
        if (testCinema >= 0.0F && gameMode == 0U &&
            std::chrono::duration<float>(std::chrono::steady_clock::now() - started).count() >= testCinema)
            want = true;
        reason = gameMode != 0U ? "the title or file select" : cutscene != 0U ? "a cutscene" : "a cutscene layer";
        title = gameMode != 0U && !TestScenarioPlay();
    }
    // TRIAEVUM_VR_CINEMA_TRACE=1: what the cinema goes by, once a second
    static const bool trace = std::getenv("TRIAEVUM_VR_CINEMA_TRACE") != nullptr;
    static unsigned traced = 0U;
    if (trace && (traced++ % 90U) == 0U)
        std::fprintf(stderr,
                     "TRIAEVUM_VR cinema trace: game state 0x%08X kind %u running %u, game mode %u, cutscene index "
                     "0x%X, cutscene state %u -> %s\n",
                     game, kind, running, gameMode, cutsceneIndex, cutscene, want ? "cinema" : "play");
    const auto now = std::chrono::steady_clock::now();
    // ---- The smooth transitions (Fast::Vr::SmoothTransitions; TRIAEVUM_VR_TRANSITIONS=0 hard switches) ----
    // Play ending: the play state running in first person, then the save's game mode leaves 0 - Quit to the title, the
    // game over's "no", the bed's Boss Challenge, a replayed fight left. The game fades its picture out and then ends the
    // state; meanwhile this stays play (no cinema: the eyes and the hands, the camera hook's first person), the curtain
    // closing over it - slowly to the title, as the N64's quit (VrPlayEndFade). Over when that state ends (or after 5 s).
    // Then the title, the challenge's menu, the file select: the cinema at once, unseen behind the curtain.
    const bool smooth = Fast::Vr::SmoothTransitions();
    static uint32_t lastGame = 0U, lastMode = 0U;
    static uint8_t lastKind = 0U, lastRunning = 0U;
    static bool lastInPlay = false;   // The last frame: the play state running in play (game mode 0), not the cinema
    static uint32_t leavingGame = 0U;
    static auto leavingSince = now;
    uint32_t modeNow = 0U;
    const bool modeKnown = memory.Read32(kSaveGameMode, &modeNow);
    const bool playRunning = readGame && game != 0U && kind == 3U && running == 2U;
    if (smooth && !gLeavingPlay.load() && playRunning && game == lastGame && lastInPlay && modeKnown && modeNow != 0U &&
        !TestScenarioPlay()) {
        gLeavingPlay.store(true);
        leavingGame = game;
        leavingSince = now;
        // (to the challenge's menu, game mode 4, quickly: within a fifth of a second the game takes play's own lower screen
        // for a menu - the frontend's game mode - and draws its GEAR / MAP / ITEMS in the picture; black by then)
        const float fade = modeNow == 1U ? VrPlayEndFade() : 0.15F;
        Fast::Vr::SetCurtain(true, fade);
        Fast::Vr::NoteSceneChange();
        std::fprintf(stderr, "TRIAEVUM_VR play ends (game mode %u): first person kept through the game's fade, the curtain "
                     "closing over %.2f s\n", modeNow, fade);
        VrDumpEvent("leave");
    }
    bool leavingEnded = false;
    if (gLeavingPlay.load() && (!playRunning || game != leavingGame || now - leavingSince > std::chrono::seconds(5))) {
        gLeavingPlay.store(false);
        leavingEnded = true;
        std::fprintf(stderr, "TRIAEVUM_VR play ended under its fade (%.2f s): kind %u running %u, game mode %u\n",
                     std::chrono::duration<float>(now - leavingSince).count(), kind, running, modeNow);
    }
    if (gLeavingPlay.load()) {
        want = false;
        Fast::Vr::NoteSceneChange();
    }
    // The curtain at the other hard switches (closed fast - the game's own fade has the picture black by then): the
    // challenge's menu ending (to a fight, or back to the bed); the file select's file chosen (game mode 2 -> 0 outside
    // play: its fade, the curtain closing with it so the cinema screen's sides go dark with its middle)
    if (smooth && readGame) {
        const bool stateChanged = game != lastGame || kind != lastKind || (lastRunning == 2U && running != 2U);
        if (stateChanged && lastKind == 6U && !Fast::Vr::CurtainClosed()) {
            Fast::Vr::SetCurtain(true, 0.25F);
            std::fprintf(stderr, "TRIAEVUM_VR the challenge's menu ends: the curtain closes\n");
            VrDumpEvent("menuend");
        }
        if (game != 0U && kind != 3U && modeKnown && modeNow == 0U && lastMode != 0U && game == lastGame &&
            !Fast::Vr::CurtainClosed()) {
            Fast::Vr::SetCurtain(true, 0.3F);
            std::fprintf(stderr, "TRIAEVUM_VR the file select ends: the curtain closes with its fade\n");
            VrDumpEvent("fileend");
        }
    }
    // Opened again once the new state has run a few frames and shows its own picture: in play first person (or the
    // cinema of a cutscene), elsewhere the cinema - the stall of a first flat picture, an arrival's loading behind it.
    // Never held past 8 s.
    static unsigned settledFrames = 0U;
    static auto closedSince = now;
    const bool curtainClosed = Fast::Vr::CurtainClosed();
    if (!curtainClosed || leavingEnded) closedSince = now;
    if (curtainClosed) {
        Fast::Vr::NoteSceneChange();
        // (in play: first person, a cutscene from the game's camera - a boss's entrance - or the cinema; or simply the
        // play state running half a second)
        const bool running2 = readGame && game != 0U && running == 2U && !gLeavingPlay.load() && !gCurtainHold.load() &&
                              !VrFileFadeWaiting();
        const bool showing = running2 && (kind == 3U ? (gFirstPerson.load() || gCutsceneCamera.load() || cinema) : cinema);
        settledFrames = running2 && game == lastGame ? settledFrames + 1U : 0U;
        const unsigned wanted = showing ? 12U : kind == 3U ? 45U : ~0U;
        if (settledFrames >= wanted || (now - closedSince > std::chrono::seconds(8) && !gCurtainHold.load())) {
            Fast::Vr::SetCurtain(false, 0.4F);
            std::fprintf(stderr, "TRIAEVUM_VR the curtain opens (%s: kind %u, game mode %u; closed %.2f s)\n",
                         settledFrames >= wanted ? "the new picture is up" : "held 8 s", kind, modeNow,
                         std::chrono::duration<float>(now - closedSince).count());
            settledFrames = 0U;
            VrDumpEvent("open");
        }
    } else {
        settledFrames = 0U;
    }
    lastInPlay = playRunning && modeKnown && modeNow == 0U && !cinema;
    lastGame = game, lastKind = kind, lastRunning = running, lastMode = modeKnown ? modeNow : lastMode;
    if (want) {
        playingSince = now;
        // In at once for the title and the menus; a cutscene after three frames of it (no blips)
        if (!cinema && (game == 0U || kind != 3U || gameMode != 0U || gIntroTheatre.load() || ++entering >= 3U)) {
            cinema = true;
            entering = 0U;
            std::fprintf(stderr, "TRIAEVUM_VR cinema: %s (game mode %u, cutscene state %u, index 0x%X)\n",
                         reason != nullptr ? reason : "?", gameMode, cutscene, cutsceneIndex);
            if (!title) {
                Fast::Vr::HandSample clock;   // (tests: the fake headset's clock)
                DumpAtCutsceneStart(Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : -1.0);
            }
        }
    } else {
        entering = 0U;
        // Out after a third of a second of play (a cutscene that hands over to the next one stays) - at once behind a
        // closed curtain (play arriving from the title, the file select, the challenge's menu: no flat third person
        // first, the screen's placing and the recentre unseen)
        const bool controlBack = cinema && !title && gameMode == 0U && kind == 3U && running == 2U &&
                                 VrLinkCanMove(memory, game);
        if (cinema && (controlBack || (gView.Opening && gView.OpeningAway) ||
                       now - playingSince >= std::chrono::milliseconds(330) ||
                       (smooth && Fast::Vr::CurtainLevel() >= 0.999F))) {
            cinema = false;
            Fast::Vr::NoteSceneChange();
            std::fprintf(stderr, "TRIAEVUM_VR cinema over: play%s\n",
                         controlBack ? " (control returned)" : now - playingSince < std::chrono::milliseconds(330)
                             ? " (at once, behind the curtain)" : "");
        }
    }
    Fast::Vr::SetCinemaTitle(cinema && title);
    Fast::Vr::SetCinema(cinema);
    return Fast::Vr::GameCinema();
}


// The VR menu's Log an issue: requested by the menu, written by the game thread's next frame
namespace {
std::mutex gIssueMutex;
std::string gIssueFolder;   // requested, not yet written

// The catalog's English names: the scene (by any of its entrances' scene) and the entrance
std::string IssueSceneName(int scene) {
    const auto entrances = Oot3dNativeGame::DevWarpBetterEntrances();
    for (const auto &group : Oot3dNativeGame::DevWarpBetterScenes())
        if (group.First < entrances.size() && entrances[group.First].Scene == scene) {
            // Without the warp list's number: " 1:Hyrule Field"
            std::string name = group.English;
            const size_t colon = name.find(':');
            if (colon != std::string::npos && colon < 4U) name.erase(0, colon + 1U);
            return name;
        }
    return "?";
}
std::string IssueEntranceName(int entrance) {
    for (const auto &row : Oot3dNativeGame::DevWarpBetterEntrances())
        if (row.Entrance == entrance) return row.English;
    for (const auto &row : Oot3dNativeGame::DevWarpVanillaEntrances())
        if (row.Entrance == entrance) return row.English;
    return "?";
}
} // namespace

std::string RequestVrIssueLog() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char name[32];
    std::strftime(name, sizeof(name), "%Y-%m-%d_%H-%M-%S", &local);
    std::scoped_lock lock(gIssueMutex);
    gIssueFolder = Fast::Vr::DataDirectory() + "/issues/" + name;
    return std::string("data/issues/") + name;
}

void UpdateVrIssueLog(Oot3dNativeGame::NativeA32Process &process) {
    // Tests: TRIAEVUM_VR_TEST_ISSUE=<seconds>: an issue logged once first person has been on that long
    static const float testAt = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TEST_ISSUE");
        return value != nullptr ? std::strtof(value, nullptr) : -1.0F;
    }();
    static std::chrono::steady_clock::time_point testSince{};
    if (testAt >= 0.0F) {
        if (!gFirstPerson.load()) {
            testSince = {};
        } else if (testSince == std::chrono::steady_clock::time_point{}) {
            testSince = std::chrono::steady_clock::now();
        } else if (std::chrono::duration<float>(std::chrono::steady_clock::now() - testSince).count() >= testAt) {
            testSince = std::chrono::steady_clock::time_point::max();
            std::fprintf(stderr, "TRIAEVUM_VR test issue: %s\n", RequestVrIssueLog().c_str());
        }
    }
    std::string folder;
    {
        std::scoped_lock lock(gIssueMutex);
        folder.swap(gIssueFolder);
    }
    if (folder.empty()) return;
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    std::ofstream out(folder + "/report.txt");
    if (error || !out) {
        std::fprintf(stderr, "TRIAEVUM_VR issue log: %s could not be written\n", folder.c_str());
        return;
    }
    // The headset's pictures beside it (the render thread's next frame)
    Fast::Vr::RequestIssuePictures(folder);
    auto &memory = process.Memory();
    const auto read32 = [&](uint32_t address) {
        uint32_t value = 0U;
        (void)memory.Read32(address, &value);
        return value;
    };
    const auto read16 = [&](uint32_t address) {
        uint16_t value = 0U;
        (void)memory.Read16(address, &value);
        return value;
    };
    const auto degrees = [](float radians) { return static_cast<double>(radians * 180.0F / kPi); };
    char line[512];
    const auto put = [&](const char *format, auto... values) {
        std::snprintf(line, sizeof(line), format, values...);
        out << line << '\n';
    };
    out << "OcarinaQuest - issue report\n";
    put("Folder: %s", folder.c_str());
    put("Built: %s %s", __DATE__, __TIME__);
    out << "Describe the issue here: \n\n";

    // Where: the save context and the play scene
    const int32_t entrance = static_cast<int32_t>(read32(kSaveContext));
    const int32_t age = static_cast<int32_t>(read32(kSaveLinkAgeAddress));
    const int32_t cutscene = static_cast<int32_t>(read32(kSaveCutscene));
    const int32_t gameMode = static_cast<int32_t>(read32(kSaveGameMode));
    const uint16_t dayTime = read16(kSaveContext + 0x0CU);
    const int16_t health = static_cast<int16_t>(read16(kSaveContext + 0x44U));
    const unsigned minutes = static_cast<unsigned>(dayTime) * 24U * 60U / 0x10000U;
    put("Entrance: 0x%04X (%s)", static_cast<unsigned>(entrance & 0xFFFF), IssueEntranceName(entrance & 0xFFFF).c_str());
    put("Link: %s, %.2f hearts; game mode %d, cutscene index 0x%X", age == 0 ? "adult" : "child",
        static_cast<double>(health) / 16.0, gameMode, static_cast<unsigned>(cutscene));
    put("Time of day: 0x%04X (%02u:%02u)", static_cast<unsigned>(dayTime), minutes / 60U, minutes % 60U);
    const uint32_t game = read32(kCurrentGameState);
    uint8_t kind = 0U;
    if (game != 0U && memory.Read8(game + kGameStateKind, &kind) && kind == 3U) {
        const int16_t scene = static_cast<int16_t>(read16(game + 0x104U));
        uint8_t room = 0U;
        (void)memory.Read8(game + OOT3D_CURRENT_ROOM_PLAY_OFFSET, &room);
        put("Scene: %d (%s), room %u", static_cast<int>(scene), IssueSceneName(scene).c_str(), static_cast<unsigned>(room));
        const uint32_t player = read32(game + kPlayPlayerHead);
        Vec3 position;
        if (player != 0U && ReadVec(memory, player + kActorWorldPosition, &position)) {
            const int16_t yaw = static_cast<int16_t>(read16(player + kActorShapeYaw));
            put("Link's position: %.1f, %.1f, %.1f facing %d (%.0f degrees)", static_cast<double>(position.x),
                static_cast<double>(position.y), static_cast<double>(position.z), static_cast<int>(yaw),
                static_cast<double>(yaw) * 360.0 / 65536.0);
        }
    } else {
        put("Scene: none (game state kind %u)", static_cast<unsigned>(kind));
    }

    // The view: first person's body and the head
    put("First person: %s; cinema: %s", gFirstPerson.load() ? "on" : "off", Fast::Vr::GameCinema() ? "on" : "off");
    if (gBody.Valid)
        put("Game camera eye: %.1f, %.1f, %.1f; body heading %.0f degrees", static_cast<double>(gBody.Eye.x),
            static_cast<double>(gBody.Eye.y), static_cast<double>(gBody.Eye.z), degrees(gBodyYaw));
    Fast::Vr::HeadState head;
    if (Fast::Vr::LatestHead(&head) && head.Valid) {
        const Fast::Vr::Pose relative = Fast::Vr::GameHead(head.Head);
        const float ahead[3] = {0.0F, 0.0F, -1.0F};
        float forward[3];
        Fast::Vr::Rotate(relative.Orientation, ahead, forward);
        put("Head (from the last recentre): %.2f, %.2f, %.2f m; turned %.0f degrees left, %.0f up",
            static_cast<double>(relative.Position[0]), static_cast<double>(relative.Position[1]),
            static_cast<double>(relative.Position[2]), degrees(std::atan2(-forward[0], -forward[2])),
            degrees(std::asin(std::clamp(forward[1], -1.0F, 1.0F))));
    }
    for (int hand = 0; hand < 2; ++hand) {
        Fast::Vr::HandSample sample;
        if (!Fast::Vr::LatestHand(hand, &sample) || !sample.Valid) continue;
        put("%s hand (grip, headset space): %.2f, %.2f, %.2f m", hand == 0 ? "Left" : "Right",
            static_cast<double>(sample.Grip.Position[0]), static_cast<double>(sample.Grip.Position[1]),
            static_cast<double>(sample.Grip.Position[2]));
    }

    // How it ran: the last second
    const auto performance = Fast::Vr::LatestPerformance();
    put("Performance: %.1f pictures a second at %u Hz (%u headset frames a picture), %.0f%% of the headset's "
        "frames new; eyes %.2f ms a picture; draw to headset %.1f ms; the game's logic %.0f%% of its thread",
        static_cast<double>(performance.PicturesPerSecond), performance.HeadsetHz, performance.FramesPerPicture,
        static_cast<double>(performance.NewFrameShare * 100.0F), static_cast<double>(performance.EyeMilliseconds),
        static_cast<double>(performance.DrawToHeadsetMilliseconds), static_cast<double>(performance.GuestShare * 100.0F));
    out << "Pictures: vr_picture.png (both eyes), vr_hud.png (the HUD panel), vr_lower_screen.png (the wrist)\n";

    // The settings as saved (vr.cfg without its comments)
    out << "\nvr.cfg:\n";
    std::ifstream settings(Fast::Vr::SettingsPath());
    std::string text;
    while (std::getline(settings, text)) {
        const size_t hash = text.find('#');
        if (hash != std::string::npos) text.resize(hash);
        while (!text.empty() && (text.back() == ' ' || text.back() == '\r' || text.back() == '\t')) text.pop_back();
        if (!text.empty()) out << "  " << text << '\n';
    }
    std::fprintf(stderr, "TRIAEVUM_VR issue logged: %s\n", folder.c_str());
}

// Pause requires free movement. Check the cutscene state and scripted indices from 0xFFF0,
// then reject forced movement (stateFlags1 0x20000000), dialogue (0x40) and item receipt (0x400).
// This check reads state without calling the game.
bool VrLinkCanMove(oot3d::recomp::a32::MemoryBus &memory, uint32_t play) {
    uint8_t csState = 0U;
    uint32_t index = 0U, player = 0U, flags1 = 0U;
    if (play == 0U || !memory.Read8(play + kPlayCutsceneState, &csState) || csState != 0U) return false;
    if (memory.Read32(kSaveCutscene, &index) && index >= 0xFFF0U && index != 0xFFFDU) return false;
    if (!memory.Read32(play + kPlayPlayerHead, &player) || player == 0U || !memory.Read32(player + 0x1710U, &flags1))
        return false;
    return (flags1 & 0x20000440U) == 0U;
}

} // namespace Oot3dA32Window

