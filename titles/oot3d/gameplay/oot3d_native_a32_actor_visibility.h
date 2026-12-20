#pragma once

// Applies the actor visibility policy to the EUR title's actor culling and
// distance checks at existing A32 block entries. Gameplay state is changed
// only where the title itself decides visibility or spawn distance.

#include "oot3d_actor_visibility_policy.h"
#include "fast/extension/scene_presentation_policy.h"
#include "recomp/a32_runtime.h"

#include <cstdint>
#include <span>
#include <vector>

namespace Oot3dNativeGame {

class NativeA32Memory;

// Actor_DrawAll (0x00461904, r0 = play, r1 = actor context) interleaves
// culling and drawing across every actor list. Its
// result block: r4 = actor, r0 = native result (0 culled), r1 = the previous
// culling state, r7 = play + 0x2000; actor+0x120 already holds the new state.
inline constexpr uint32_t kActorCullingEntry = 0x00461904U;
inline constexpr uint32_t kActorCullingResultHook = 0x00461AC4U;
// Obj_Mure spawn and active actions, the only readers of its distance table.
inline constexpr uint32_t kObjMureSpawnEntry = 0x003BC5DCU;
inline constexpr uint32_t kObjMureActiveEntry = 0x003CC298U;
// Obj_Mure2 spawn and active actions: r0 = actor, r1 = play; the update has
// just stored the native distance scalar (1, or 4 in cutscenes) at +0x1DC.
inline constexpr uint32_t kObjMure2SpawnEntry = 0x003B30ACU;
inline constexpr uint32_t kObjMure2ActiveEntry = 0x003AEF48U;
// En_Wood02 offspring: r0 = the main spawn-zone test, r4 = the spawner, whose
// +0xEC..+0xF4 hold the candidate's projection and +0xF8 its inverse W;
// r11 = play + 0x2000.
inline constexpr uint32_t kEnWood02SpawnZoneResult = 0x0034E854U;
// En_Ko fade branches: s0 = the distance compared with the appear distance.
inline constexpr uint32_t kEnKoFadeDistanceA = 0x001B5FE0U;
inline constexpr uint32_t kEnKoFadeDistanceB = 0x001B60E8U;
// Actor_UpdateAlphaByDistance (0x00341C28), Mido's and Saria's fade, after its
// distance: r4 = actor, s0 = distance, s16 = radius. Mido's house and Saria's
// cutscene action set full alpha without reaching it.
inline constexpr uint32_t kAlphaByDistanceCompare = 0x00341CD8U;

// All are existing emitted block entries, including the post-reset boundary.
inline constexpr uint32_t kActorLightAllocate = 0x0035BFB4U;
inline constexpr uint32_t kActorLightEpochReset = 0x0041633CU;
inline constexpr uint32_t kActorDrawEntry = 0x002D5F68U;
inline constexpr uint32_t kActorCullingNext = 0x00461BBCU;
inline constexpr uint32_t kActorDeferredDrawReturn = 0x00461D2CU;
inline constexpr uint32_t kActorCullingEnd = 0x00461EC8U;
// Actor_UpdateAll (0x00461344) runs an actor's update only if its flags have 0x10 (always) or 0x40 (inside the
// culling volume at the last draw): `tst r2, #0x50` at this block's entry, r2 = the flags (a register copy:
// only this test reads it), r4 = the actor, whose distance to Link (+0x94, squared) was just written.
// Not among NativeActorVisibilityHookPcs: VR asks for it (its own hook list), the flat game never enters it.
inline constexpr uint32_t kActorUpdateGate = 0x00461750U;
// Actor_Kill (r0 = the actor). TRIAEVUM_VR_WOOD_TRACE=1 (VR's hook list asks for it then): each En_Wood02 bush or
// tree that leaves, and why - a spawner's child goes when its flags lack 0x40 (not in view at the last draw) at a
// projected depth past a third of its forward range (EnWood02_Update 0x16C330), and its spawner makes it again,
// its fade from nothing, once its place is back in the spawn zone (0x34E6D0)
inline constexpr uint32_t kActorKillTrace = 0x00374428U;

struct NativeActorVisibilityReservation {
    uint32_t Actor = 0U;
    uint32_t Draw = 0U;
    uint16_t Id = 0U;
    uint32_t LightCost = 1U;
    bool Reserved = true;
    bool Selected = false;
    bool Extended = false;
    bool Restore = false;
    bool NativeDraw = false;
    bool Candidate = false;       // (trace) wanted an extension at the walk's start
    bool Hedge = false;           // (trace) ... though inside the title's own volume (VR)
    uint8_t DeniedReason = 0U;    // (trace) 1 not selected, 2 light budget, 3 changed
    float ViewX = 0.0F, ViewZ = 0.0F;
    uint8_t NativeState = 0U;
    uint8_t NativeFade = 0U;
    uint8_t ExtendedFade = 0U;
};

struct NativeActorVisibilityRetention {
    uint64_t Identity = 0U;
    uint8_t Fade = 0U;
};

struct NativeActorVisibilityState {
    // Snapshot of the settings and presentation, taken between host frames.
    bool ExtendedDrawDistance = false;
    // VR (not the cinema): the head turns the view anywhere while the game's camera faces Link's
    // way, so an actor is in view within its range in every direction (Majora's Mask VR's wide
    // visibility), through the extended draw distance's budgeted path
    bool VrWide = false;
    // Only within the head's view, to keep the frame rate up where there are many actors (they fade back
    // in): where the head looks in the culling camera's view space (x right, y up, z ahead; Link's way, level - the head as turned from the
    // recentre), and the cone round it (its cosine) - an actor outside it and not near is left to the
    // title's own culling (behind Link: neither drawn nor, unless it always updates, updated)
    bool VrHeadValid = false;
    float VrHeadForward[3] = {0.0F, 0.0F, 1.0F};
    float VrHeadConeCos = 0.17F;
    float VrHeadConeDegrees = 80.0F;   // The cone's angle now, widened as the head turns: traces
    // VR: enemies and bosses keep running whichever way the head is turned. The title runs an actor (without
    // its always-update flag) only while its last draw found it inside the culling volume - on the 3DS what the
    // camera behind Link shows, so an Octorok, a Keese or a Deku Baba out of the picture stands still until the
    // camera turns to it. In the headset the player glances round faster than that reaches the game, VR draws
    // enemies the title's volume leaves out (wide visibility: frozen statues), and one behind would stop while they
    // look away: enemies must not freeze while out of the player's glance.
    // So one of those categories is run when it is within its own range of Link in any direction (the range the
    // title gives it ahead of the camera: its forward distance and size), or was drawn through the extension.
    bool VrLiveEnemies = false;
    uint64_t VrLiveUpdates = 0U;
    // VR: a spawner's bushes and trees (En_Wood02, Hyrule Field's) stay while they are within the wide
    // visibility's range of Link. Such a child leaves at its update when its flags lack 0x40 (not inside the
    // culling volume at the last draw) past a third of its forward range (EnWood02_Update 0x16C330), and its
    // spawner makes it again, its fade from nothing, once its place is back in the spawn zone. The title's
    // volume is the head's gaze at the 3DS's depth (4400 for the field's bushes), while VR draws them five
    // times as far and by the eye's side - so bushes VR shows in full would be taken away as the head turns
    // (their depth along the gaze crossing the title's), then fade in again. Its flags get 0x40 for that
    // update only: the next culling walk sets them afresh.
    bool VrKeepWood = false;
    uint64_t VrWoodKept = 0U;
    // VR: occluding walls (the Temple courtyard's in the joined Market, oot3d_vr_court_wall.h: bit k for its wall k) and
    // the box the eye is in (round Link): an actor behind one of them from every corner of that box is no candidate for
    // the wide visibility's extension (it could not be seen; the eyes leave its draws out too)
    uint8_t VrWalls = 0U;
    float VrWallEyeLow[3] = {0.0F, 0.0F, 0.0F}, VrWallEyeHigh[3] = {0.0F, 0.0F, 0.0F};
    // VR: the wide visibility's reach as a multiple of an actor's own (the extended draw distance's 5 otherwise;
    // TRIAEVUM_VR_ACTOR_DISTANCE): far small actors not kept
    float VrDistanceMultiplier = 0.0F;   // 0: the extended draw distance's
    uint64_t VrWallHidden = 0U;          // actors left out as behind the wall (traces)
    // The presented view: the frustum hook widens every perspective the
    // GPU draws with, but the title builds its culling matrix separately.
    Fast::Extension::ScenePresentationPolicy Presentation{};
    float FovMultiplier = 1.0F;
    // The presented volume of the current culling walk, from its play state.
    ActorCullingVolume CullingVolume{};
    bool CullingVolumeValid = false;
    // Host-owned writes to the title's read-only distance constants.
    NativeA32Memory* HostMemory = nullptr;
    // The overflow region could not be mapped: the native arena is the limit.
    bool LightOverflowUnavailable = false;
    bool Diagnostics = false;
    bool ReportedUnknownConstants = false;
    uint64_t NativeVisible = 0U;
    uint64_t NativeCulled = 0U;
    uint64_t Extended = 0U;
    // Observational counts only; admission always reads the live arena. A
    // savestate load/first partial epoch cannot lend stale credits.
    uint64_t LightEpoch = 0U;
    uint32_t LightAllocations = 0U;
    uint32_t PreviousLightAllocations = 0U;
    uint32_t PeakLightAllocations = 0U;
    // Arena cursor moves into the overflow region (and wraps inside it).
    uint64_t LightOverflowRelocations = 0U;
    uint64_t LightOverflowWraps = 0U;
    uint64_t BudgetLimitedWalks = 0U;
    uint64_t BudgetDenied = 0U;
    uint64_t BudgetInvalidWalks = 0U;
    uint32_t WalkDenied = 0U;
    uint32_t RemainingLights = 0U;
    uint32_t Arena = 0U;
    uint32_t DeferredCountBefore = 0U;
    uint32_t DeferredActor = 0U;
    bool BudgetWalk = false;
    bool BudgetValid = false;
    std::vector<NativeActorVisibilityReservation> Reservations;
    std::vector<NativeActorVisibilityRetention> Retained;
};

// A standalone save must wait until temporary guest culling fields have
// been restored. Successful loads discard outgoing host state, without
// restoring it into the incoming guest memory; settings/pointers survive.
[[nodiscard]] bool NativeActorVisibilityHasPendingRestore(const NativeActorVisibilityState& visibility) noexcept;
void ResetNativeActorVisibilityAfterStateLoad(NativeActorVisibilityState& visibility) noexcept;

[[nodiscard]] std::span<const uint32_t> NativeActorVisibilityHookPcs() noexcept;

// Returns true when the pc belongs to this policy.
bool ApplyNativeActorVisibilityHook(
    uint32_t pc, oot3d::recomp::a32::GuestState& state,
    oot3d::recomp::a32::MemoryBus& memory,
    NativeActorVisibilityState& visibility);

} // namespace Oot3dNativeGame
