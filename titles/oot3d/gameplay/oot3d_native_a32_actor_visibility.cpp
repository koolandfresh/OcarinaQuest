#include "oot3d_native_a32_actor_visibility.h"

#include "fast/extension/perspective_fov_policy.h"
#include "oot3d_native_a32_memory.h"
#include "oot3d_vr_court_wall.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace Oot3dNativeGame {
namespace {

using oot3d::recomp::a32::GuestState;
using oot3d::recomp::a32::MemoryBus;

constexpr uint32_t kActorProjectedPosition = 0xECU;
constexpr uint32_t kActorProjectedW = 0xF8U;
constexpr uint32_t kActorUncullForward = 0xFCU;
constexpr uint32_t kActorUncullScale = 0x100U;
constexpr uint32_t kActorUncullDownward = 0x104U;
constexpr uint32_t kActorCullingState = 0x120U;
constexpr uint32_t kObjMure2DistanceScalar = 0x1DCU;
// En_Viewer hides behind culling during cutscene camera pans (SoH skips it).
constexpr uint16_t kActorEnViewer = 0x002AU; // ACTOR_EN_VIEWER, actor_object_semantics.h
// Ganondorf's floor tiles (Bg_Ganon_Otyuka): one of them draws them all (BgGanonOtyuka_Draw 0x2AB37C), so in VR
// its culling would take every tile away when the head turns from it - in VR it is always kept, as the native
// 3DS view never turns from them
constexpr uint16_t kActorBgGanonOtyuka = 0x0106U; // ACTOR_BG_GANON_OTYUKA
// The Kokiri SoH stops fading: En_Ko has its own fade, En_Md (Mido) and
// En_Sa (Saria) share Actor_UpdateAlphaByDistance.
constexpr uint16_t kActorEnSa = 0x0146U;
constexpr uint16_t kActorEnMd = 0x016DU;

// The view-projection the title culls actors with (play+0x5BB4, row-major).
constexpr uint32_t kPlayCullingViewProjection = 0x5BB4U;

// Obj_Mure's spawn distances (sZClip: 1600, 1600, 1000, 1000, 1000) and the
// 40 its retirement adds, each read from guest memory at every use. SoH
// scales both the spawn and the retirement distance by 5.
constexpr uint32_t kObjMureDistanceTable = 0x005354B8U;
constexpr uint32_t kObjMureRetireMargin = 0x003CC430U;
constexpr std::array kObjMureNativeDistances{1600.0F, 1600.0F, 1000.0F, 1000.0F, 1000.0F, 40.0F};

// Both the culling walk and En_Wood02 keep play + 0x2000 in a register.
constexpr uint32_t kPlayHighHalf = 0x2000U;

// Obj_Mure3 (rupee groups) spawns its group inside 1150 (Wait 0x003B3218)
// and retires it beyond 1450 (Active 0x003AF0B4), squared on the projected
// X/Z; 3.0 divides those squares by its scale squared (0x003B3234 ->
// 0x00605C10, 0x003AF170 -> 0x00605BCC). The literal-pool words, which
// compiled code reads at every use, and their native values.
constexpr std::array<std::pair<uint32_t, float>, 2> kObjMure3DistanceLiterals{{
    {0x003AF234U, 1450.0F * 1450.0F}, {0x003B3274U, 1150.0F * 1150.0F}}};

// SingleScreen 3.0 extends group spawns only while the scene holds fewer
// than 165 actors (0x00605AC4: byte play + 0x2094, `cmp #0xa5; bhs native`).
constexpr uint32_t kPlayStatePointer = 0x005043E0U;
constexpr uint32_t kPlayActorCount = 0x2094U;
constexpr uint8_t kGroupExtensionActorLimit = 165U;

constexpr std::array kHookPcs{
    kEnKoFadeDistanceA, kEnKoFadeDistanceB, kActorDrawEntry, kAlphaByDistanceCompare,
    kEnWood02SpawnZoneResult, kActorLightAllocate, kObjMure2ActiveEntry, kObjMure2SpawnEntry,
    kObjMureSpawnEntry, kObjMureActiveEntry, kActorLightEpochReset, kActorCullingEntry,
    kActorCullingResultHook, kActorCullingNext, kActorDeferredDrawReturn, kActorCullingEnd,
};
// kActorUpdateGate is hooked in VR only - once an actor a frame: the VR hooks' list asks for it

// Actor categories (actor+0x02) whose actors VR keeps running all round: ACTORCAT_ENEMY, ACTORCAT_BOSS
constexpr uint8_t kActorCategoryEnemy = 5U, kActorCategoryBoss = 9U;
constexpr uint32_t kActorDistanceToPlayerSquared = 0x94U;
// En_Wood02 (bushes and trees): +0x1AB its spawn type (1: a spawner's child), actor+0x124 the parent
constexpr uint16_t kActorEnWood02 = 0x0077U;
constexpr uint32_t kEnWood02SpawnType = 0x1ABU;
constexpr uint8_t kEnWood02Spawned = 1U;
constexpr uint32_t kActorParent = 0x124U;

bool ReadFloat(MemoryBus& memory, uint32_t address, float& value) {
    uint32_t bits = 0U;
    if (!memory.Read32(address, &bits)) return false;
    value = std::bit_cast<float>(bits);
    return true;
}

bool ReadCullingSample(MemoryBus& memory, uint32_t actor, ActorCullingSample& sample) {
    return ReadFloat(memory, actor + kActorProjectedPosition + 0U, sample.X) &&
           ReadFloat(memory, actor + kActorProjectedPosition + 4U, sample.Y) &&
           ReadFloat(memory, actor + kActorProjectedPosition + 8U, sample.Z) &&
           ReadFloat(memory, actor + kActorProjectedW, sample.W) &&
           ReadFloat(memory, actor + kActorUncullForward, sample.Forward) &&
           ReadFloat(memory, actor + kActorUncullScale, sample.Scale) &&
           ReadFloat(memory, actor + kActorUncullDownward, sample.Downward);
}

// How much wider and taller the presented view is than the culling
// projection. The x and y rows of the culling view-projection scale by the
// inverse half-extent tangents (their spatial norms, as the view is rigid);
// the presented view is that frustum after ResolvePerspectiveFov, as the
// frustum hook applies it to the rendered camera.
ActorCullingVolume PresentedVolume(MemoryBus& memory, uint32_t play,
                                   const NativeActorVisibilityState& visibility) {
    ActorCullingVolume volume;
    volume.DistanceMultiplier =
        visibility.ExtendedDrawDistance ? kExtendedActorDistanceMultiplier : 1.0F;
    // VR: the wide visibility's own reach (TRIAEVUM_VR_ACTOR_DISTANCE) when shorter
    if (visibility.VrWide && visibility.VrDistanceMultiplier > 0.0F)
        volume.DistanceMultiplier = std::max(1.0F, std::min(volume.DistanceMultiplier, visibility.VrDistanceMultiplier));
    if (play == 0U) return volume;
    std::array<float, 8> rows{};
    for (uint32_t i = 0; i < rows.size(); ++i)
        if (!ReadFloat(memory, play + kPlayCullingViewProjection + i * 4U, rows[i])) return volume;
    const float scaleX = std::sqrt(rows[0] * rows[0] + rows[1] * rows[1] + rows[2] * rows[2]);
    const float scaleY = std::sqrt(rows[4] * rows[4] + rows[5] * rows[5] + rows[6] * rows[6]);
    if (!std::isfinite(scaleX) || !std::isfinite(scaleY) || scaleX <= 1.0e-6F || scaleY <= 1.0e-6F)
        return volume;
    const auto resolved = Fast::Extension::ResolvePerspectiveFov({
        {-1.0F / scaleX, 1.0F / scaleX, -1.0F / scaleY, 1.0F / scaleY, 1.0F, 2.0F},
        visibility.FovMultiplier,
        visibility.Presentation,
        true,
    });
    volume.Horizontal = resolved.HorizontalScale;
    volume.Vertical = resolved.VerticalScale;
    return volume;
}

bool Extends(const ActorCullingVolume& volume) {
    return volume.DistanceMultiplier > 1.0F || volume.Horizontal > 1.0F || volume.Vertical > 1.0F;
}

// VR's wide visibility: within the actor's forward range (extended as the extended volume's) of the
// camera in any direction - its view-space distance from the culling projection (x and y over the
// rows' scales, w the depth)
struct VrReach {
    bool Inside = false;   // drawn by VR's wide visibility
    bool InView = false;   // ... within the head's cone (else only near)
    float Distance = 0.0F;
};

VrReach VrSphereReach(MemoryBus& memory, uint32_t play, const ActorCullingSample& sample, const ActorCullingVolume& volume,
                      const NativeActorVisibilityState& visibility) {
    VrReach reach;
    std::array<float, 8> rows{};
    for (uint32_t i = 0; i < rows.size(); ++i)
        if (!ReadFloat(memory, play + kPlayCullingViewProjection + i * 4U, rows[i])) return reach;
    const float scaleX = std::sqrt(rows[0] * rows[0] + rows[1] * rows[1] + rows[2] * rows[2]);
    const float scaleY = std::sqrt(rows[4] * rows[4] + rows[5] * rows[5] + rows[6] * rows[6]);
    if (!(scaleX > 1.0e-6F) || !(scaleY > 1.0e-6F)) return reach;
    const float x = sample.X / scaleX, y = sample.Y / scaleY;
    const float distance = std::sqrt(x * x + y * y + sample.W * sample.W);
    float forward = sample.Forward;
    if (volume.DistanceMultiplier > 1.0F) forward = (forward < 500.0F ? forward + 1000.0F : forward) * volume.DistanceMultiplier;
    if (!std::isfinite(distance)) return reach;
    reach.Distance = distance;   // Even beyond its range: the selection's rank
    if (distance >= forward + sample.Scale) return reach;
    // Within the head's view (its cone; an actor's size widens it by its angle), or near enough to be in
    // reach whichever way the head turns
    constexpr float kNear = 400.0F;
    reach.InView = !visibility.VrHeadValid || distance <= 1.0e-3F ||
        (x * visibility.VrHeadForward[0] + y * visibility.VrHeadForward[1] + sample.W * visibility.VrHeadForward[2]) / distance >
            visibility.VrHeadConeCos - sample.Scale / distance;
    reach.Inside = reach.InView || distance < kNear + sample.Scale;
    return reach;
}

// The actor's box (its place, its size as the title's culling has it - at least 60 round and 130 up: the town's people)
// behind one wall from each corner of the eye's box: then from anywhere in it (a wall's shadow from a point is convex)
bool BehindVrWall(MemoryBus& memory, uint32_t actor, const ActorCullingSample& sample, const NativeActorVisibilityState& v) {
    float at[3];
    for (uint32_t i = 0; i < 3U; ++i)
        if (!ReadFloat(memory, actor + 0x28U + i * 4U, at[i]) || !std::isfinite(at[i])) return false;
    const float round = std::max(std::isfinite(sample.Scale) ? sample.Scale : 0.0F, 60.0F);
    const float low[3] = {at[0] - round, at[1] - 10.0F, at[2] - round}, high[3] = {at[0] + round, at[1] + std::max(130.0F, 2.0F * round), at[2] + round};
    for (size_t w = 0; w < kVrCourtWalls.size(); ++w) {
        if (((v.VrWalls >> w) & 1U) == 0U) continue;
        bool all = true;
        for (int e = 0; e < 8 && all; ++e) {
            const float eye[3] = {(e & 1) != 0 ? v.VrWallEyeHigh[0] : v.VrWallEyeLow[0], (e & 2) != 0 ? v.VrWallEyeHigh[1] : v.VrWallEyeLow[1],
                                  (e & 4) != 0 ? v.VrWallEyeHigh[2] : v.VrWallEyeLow[2]};
            for (int c = 0; c < 8 && all; ++c) {
                const float p[3] = {(c & 1) != 0 ? high[0] : low[0], (c & 2) != 0 ? high[1] : low[1], (c & 4) != 0 ? high[2] : low[2]};
                all = VrBehindCourtWall(eye, p, kVrCourtWalls[w]);
            }
        }
        if (all) return true;
    }
    return false;
}

bool InsideVrSphere(MemoryBus& memory, uint32_t play, const ActorCullingSample& sample, const ActorCullingVolume& volume,
                    const NativeActorVisibilityState& visibility) {
    return VrSphereReach(memory, play, sample, volume, visibility).Inside;
}


// The native arena is Graph_ThreadEntry's scratch buffer. Validate the live
// bounds on every admission; an epoch counter is never used as free space.
bool ReadLightUsage(MemoryBus& memory, uint32_t arena, uint32_t& used) {
    uint32_t size = 0, base = 0, head = 0, tail = 0;
    if (arena == 0U || !memory.Read32(arena, &size) ||
        !memory.Read32(arena + 4U, &base) || !memory.Read32(arena + 8U, &head) ||
        !memory.Read32(arena + 12U, &tail) || size != 0x4000U ||
        base != 0x005656A0U || head != base) return false;
    constexpr uint32_t overflowTop = kActorLightOverflowBase + kActorLightOverflowSize;
    // Past the arena the cursor runs inside the overflow region.
    if (tail >= kActorLightOverflowBase && tail <= overflowTop &&
        ((overflowTop - tail) % 0x80U) == 0U) {
        used = kActorLightCapacity + (overflowTop - tail) / 0x80U;
        return true;
    }
    if (tail < base || tail > base + size || ((base + size - tail) % 0x80U) != 0U) return false;
    used = (base + size - tail) / 0x80U;
    return true;
}

// The title never checks the arena: the record below its base would land in
// the file-worker queue (#69/#74). With extended draw distance, move the
// cursor into a separate overflow region instead, as 3.0 (0x005D11A0) keeps
// every lit actor drawable. Native resets the cursor each frame.
void RelieveLightArena(uint32_t arena, NativeActorVisibilityState& v) {
    if (!v.ExtendedDrawDistance || v.HostMemory == nullptr || arena == 0U) return;
    auto& host = *v.HostMemory;
    uint32_t size = 0, base = 0, tail = 0;
    if (!host.Read32(arena, &size) || !host.Read32(arena + 4U, &base) ||
        !host.Read32(arena + 12U, &tail) || size != 0x4000U || base != 0x005656A0U)
        return;
    constexpr uint32_t overflowTop = kActorLightOverflowBase + kActorLightOverflowSize;
    const bool arenaFull = tail >= base && tail < base + 0x80U;
    const bool overflowFull = tail >= kActorLightOverflowBase && tail < kActorLightOverflowBase + 0x80U;
    if (!arenaFull && !overflowFull) return;
    if (!host.IsMapped(kActorLightOverflowBase, kActorLightOverflowSize)) {
        std::string error;
        if (host.IsMapped(kActorLightOverflowBase, 1U) ||
            !host.MapRegion({"actor_light_overflow", kActorLightOverflowBase,
                             kActorLightOverflowSize, true, false, {}}, &error)) {
            if (!v.LightOverflowUnavailable)
                std::fprintf(stderr, "[actor-visibility] light overflow region unavailable: %s\n",
                             error.c_str());
            v.LightOverflowUnavailable = true;
            return;
        }
    }
    (void)host.Write32(arena + 12U, overflowTop);
    if (arenaFull) ++v.LightOverflowRelocations;
    else ++v.LightOverflowWraps;
}

uint64_t ActorIdentity(uint32_t actor, uint16_t id) {
    return (static_cast<uint64_t>(actor) << 16U) | id;
}

NativeActorVisibilityReservation* Reservation(NativeActorVisibilityState& v, uint32_t actor) {
    for (auto& entry : v.Reservations)
        if (entry.Actor == actor) return &entry;
    return nullptr;
}

void ReleaseReservation(NativeActorVisibilityState& v, NativeActorVisibilityReservation& entry) {
    if (!entry.Reserved) return;
    entry.Reserved = false;
    if (v.RemainingLights >= entry.LightCost) v.RemainingLights -= entry.LightCost;
    else v.BudgetValid = false;
}

void RestoreNativeCulling(MemoryBus& memory, NativeActorVisibilityReservation& entry) {
    if (!entry.Restore) return;
    uint32_t flags = 0U;
    (void)memory.Read8(entry.Actor + 0x19EU, &entry.ExtendedFade);
    if (memory.Read32(entry.Actor + 4U, &flags)) {
        flags = (flags & ~0x40U) | (entry.NativeFade != 0U ? 0x40U : 0U);
        (void)memory.Write32(entry.Actor + 4U, flags);
        (void)memory.Write8(entry.Actor + kActorCullingState, entry.NativeState);
        (void)memory.Write8(entry.Actor + 0x19EU, entry.NativeFade);
        if (!entry.NativeDraw) (void)memory.Write8(entry.Actor + 0x121U, 0U);
    }
    entry.Restore = false;
}

// These draw callbacks can allocate additional records (Fishing also loops
// over pond props/effects). Leave their whole walk native instead of guessing
// their costs. The helper's update/init callers precede this walk and are
// already included by the live cursor. Player's one get-item record is
// reserved per actor alongside its wrapper.
bool HasUnbudgetedDraw(uint32_t draw) {
    return draw == 0x00135384U || draw == 0x00228A34U || draw == 0x00278B20U || draw == 0x0037A590U ||
           draw == 0x00382B1CU || draw == 0x003B5290U;
}

// Projection is for PRIORITY only. Safety never depends on predicting a
// native culling result or on a previous frame's projected coordinates.
bool PrioritySample(MemoryBus& memory, uint32_t actor, const std::array<float, 16>& matrix,
                    ActorCullingSample& sample) {
    std::array<float, 3> world{};
    for (uint32_t i = 0; i < world.size(); ++i)
        if (!ReadFloat(memory, actor + 0x28U + i * 4U, world[i])) return false;
    std::array<float, 4> projected{};
    for (size_t row = 0; row < projected.size(); ++row)
        projected[row] = matrix[row * 4] * world[0] + matrix[row * 4 + 1] * world[1] +
                         matrix[row * 4 + 2] * world[2] + matrix[row * 4 + 3];
    sample.X = projected[0]; sample.Y = projected[1];
    sample.Z = -projected[2]; sample.W = projected[3];
    return ReadFloat(memory, actor + kActorUncullForward, sample.Forward) &&
           ReadFloat(memory, actor + kActorUncullScale, sample.Scale) &&
           ReadFloat(memory, actor + kActorUncullDownward, sample.Downward);
}

void BeginBudgetWalk(GuestState& state, MemoryBus& memory, NativeActorVisibilityState& v) {
    v.BudgetWalk = v.ExtendedDrawDistance;
    v.BudgetValid = false;
    v.Reservations.clear();
    v.RemainingLights = 0U;
    v.WalkDenied = 0U;
    v.DeferredActor = 0U;
    if (!v.BudgetWalk) { v.Retained.clear(); return; }
    // This reservation contract belongs to the normal Gameplay_Draw pass.
    // An independent invocation must not borrow its singleton reservations.
    if (state.r[14] != 0x002E2CE0U || state.r[1] != state.r[0] + 0x208CU) return;
    uint32_t used = 0U;
    if (!memory.Read32(state.r[0], &v.Arena) || !ReadLightUsage(memory, v.Arena, used)) return;
    v.LightAllocations = used;
    v.PeakLightAllocations = std::max(v.PeakLightAllocations, used);
    std::array<float, 16> matrix{};
    for (uint32_t i = 0; i < matrix.size(); ++i)
        if (!ReadFloat(memory, state.r[0] + kPlayCullingViewProjection + i * 4U, matrix[i])) return;
    std::vector<ActorExtensionCandidate> candidates;
    // ActorContext+0x0C: twelve {count, head} lists; actor+0x130: next.
    // One reservation for EVERY actor, even a null draw, init, no-light flag,
    // or native reject. This bounds one Actor_Draw wrapper without forecasting
    // which actors will become visible later in the same walk. Player costs
    // two, to include its optional get-item draw.
    for (uint32_t category = 0; category < 12U; ++category) {
        uint32_t actor = 0U;
        if (!memory.Read32(state.r[1] + 0x10U + category * 8U, &actor)) return;
        while (actor != 0U) {
            if (v.Reservations.size() >= 1024U || actor > 0xFFFFFE00U || Reservation(v, actor)) return;
            NativeActorVisibilityReservation entry;
            entry.Actor = actor;
            uint32_t next = 0U, init = 0U;
            if (!memory.Read16(actor, &entry.Id) || !memory.Read32(actor + 0x140U, &entry.Draw) ||
                !memory.Read32(actor + 0x134U, &init) || !memory.Read32(actor + 0x130U, &next) ||
                HasUnbudgetedDraw(entry.Draw)) return;
            // Player_Draw can tail-call Player_DrawGetItem once. Reserve
            // it per instance, including unusual duplicate-player states.
            entry.LightCost = entry.Id == 0U || entry.Draw == 0x004BF618U ? 2U : 1U;
            const auto identity = ActorIdentity(actor, entry.Id);
            const auto retained = std::find_if(v.Retained.begin(), v.Retained.end(),
                [identity](const auto& prior) { return prior.Identity == identity; });
            if (retained != v.Retained.end()) entry.ExtendedFade = retained->Fade;
            v.Reservations.push_back(entry);
            v.RemainingLights += entry.LightCost;
            ActorCullingSample sample;
            // VR's wide visibility: an actor within range in any direction is a candidate too,
            // as ApplyActorCulling grants it (else it is denied, unselected, and pops in when the
            // game's camera turns to it). In VR one this matrix puts inside the native volume is
            // a candidate as well: the title decides by the projection its update stored, which
            // can put it just outside the edge (as the head moves Link's view), and a refusal
            // then is a building flashing in and out (the Lake Hylia passage's gatehouses)
            const bool sampled = init == 0U && entry.Draw != 0U && entry.Id != kActorEnViewer &&
                                 PrioritySample(memory, actor, matrix, sample);
            const bool native = sampled && ActorInsideNativeCullingVolume(sample);
            // Behind the occluding wall from wherever the eye can be: no candidate (VrWallValid)
            if (sampled && v.VrWide && v.VrWalls != 0U && entry.Id != 0U && BehindVrWall(memory, actor, sample, v)) {
                ++v.VrWallHidden;
                actor = next;
                continue;
            }
            const VrReach reach = sampled && v.VrWide ? VrSphereReach(memory, state.r[0], sample, v.CullingVolume, v) : VrReach{};
            if (sampled && (v.VrWide || !native) &&
                (ActorInsideExtendedCullingVolume(sample, v.CullingVolume) ||
                 (v.VrWide && (entry.Id == kActorBgGanonOtyuka || reach.Inside)))) {
                float rank = sample.X * sample.X + sample.Y * sample.Y + sample.Z * sample.Z;
                // VR: by how large it looks - its distance over its size (at least 400): a big tree far ahead before
                // the bushes nearer (otherwise a tree ahead goes missing while nearer bushes take the places,
                // then fades in again), and one only near (out of the head's view) as if four
                // times as far. One the title draws itself (inside its volume) comes after all those it does not.
                if (v.VrWide && reach.Distance > 0.0F) {
                    const float size = std::isfinite(sample.Scale) ? std::max(sample.Scale, 400.0F) : 400.0F;
                    rank = (reach.Distance / size) * (reach.Distance / size) * (reach.InView ? 1.0F : 4.0F);
                }
                candidates.push_back({identity, rank, retained != v.Retained.end(), false, v.VrWide && native});
                v.Reservations.back().Candidate = true;
                v.Reservations.back().Hedge = v.VrWide && native;
                v.Reservations.back().ViewX = sample.X;
                v.Reservations.back().ViewZ = sample.Z;
            }
            actor = next;
        }
    }
    SelectActorExtensions(candidates, v.VrWide ? kVrActorExtensionLimit : kActorExtensionLimit);
    for (const auto& candidate : candidates)
        if (candidate.Selected)
            if (auto* entry = Reservation(v, static_cast<uint32_t>(candidate.Identity >> 16U)))
                entry->Selected = true;
    v.BudgetValid = true;
}

void EndBudgetWalk(MemoryBus& memory, NativeActorVisibilityState& v) {
    if (!v.BudgetWalk) return;
    // TRIAEVUM_ACTOR_VISIBILITY_TRACE=1: every walk, the actors that wanted an extension or were
    // refused one (id, view x and depth; + extended, - refused: s not selected, l light budget,
    // c changed, ? selected but never asked)
    static const bool trace = std::getenv("TRIAEVUM_ACTOR_VISIBILITY_TRACE") != nullptr;
    if (trace) {
        std::string line;
        char item[64];
        unsigned extended = 0U, denied = 0U;
        for (const auto& entry : v.Reservations) {
            if (!entry.Candidate && entry.DeniedReason == 0U) continue;
            const char mark = entry.Extended ? '+' : entry.DeniedReason != 0U ? '-' : entry.Selected ? '?' : '.';
            // A hedge - one predicted inside the title's own volume - the title culled after all: h, or S refused
            const char reason = entry.DeniedReason == 1U ? (entry.Hedge ? 'S' : 's') : entry.DeniedReason == 2U ? 'l'
                              : entry.DeniedReason == 3U ? 'c' : entry.Extended && entry.Hedge ? 'h' : ' ';
            // / the actor's fade now, and the extension's after e
            uint8_t fade = 0U;
            (void)memory.Read8(entry.Actor + 0x19EU, &fade);
            if (entry.Extended)
                std::snprintf(item, sizeof(item), " %c%c%04X@%.0f,%.0f/%ue%u", mark, reason, entry.Id, entry.ViewX,
                              entry.ViewZ, fade, entry.ExtendedFade);
            else
                std::snprintf(item, sizeof(item), " %c%c%04X@%.0f,%.0f/%u", mark, reason, entry.Id, entry.ViewX,
                              entry.ViewZ, fade);
            line += item;
            extended += entry.Extended ? 1U : 0U;
            denied += entry.DeniedReason != 0U ? 1U : 0U;
        }
        std::fprintf(stderr, "TRIAEVUM_ACTOR_TRACE epoch=%llu cone=%.0f extended=%u denied=%u:%s\n",
                     static_cast<unsigned long long>(v.LightEpoch), v.VrHeadValid ? v.VrHeadConeDegrees : 180.0F,
                     extended, denied, line.c_str());
    }
    v.Retained.clear();
    for (auto& entry : v.Reservations) {
        RestoreNativeCulling(memory, entry); // also covers deferred draws skipped by the title
        if (entry.Extended) v.Retained.push_back({ActorIdentity(entry.Actor, entry.Id), entry.ExtendedFade});
        // VR: one refused this walk keeps its place and fade a while (a step down each walk, as the title's far fade):
        // let in again it carries on near where it was, not faded in from nothing over ten frames
        else if (v.VrWide && entry.DeniedReason != 0U && entry.ExtendedFade > 1U)
            v.Retained.push_back({ActorIdentity(entry.Actor, entry.Id), static_cast<uint8_t>(entry.ExtendedFade - 1U)});
    }
    if (!v.BudgetValid) ++v.BudgetInvalidWalks;
    if (v.WalkDenied != 0U || !v.BudgetValid) {
        const auto count = ++v.BudgetLimitedWalks;
        if ((count & (count - 1U)) == 0U)
            std::fprintf(stderr, "TRIAEVUM_ACTOR_VISIBILITY_BUDGET walks=%llu epoch=%llu denied=%u "
                         "valid=%u lights=%u previous=%u peak=%u budget=%u reserve=%u retained=%zu\n",
                         static_cast<unsigned long long>(count), static_cast<unsigned long long>(v.LightEpoch),
                         v.WalkDenied, v.BudgetValid ? 1U : 0U, v.LightAllocations,
                         v.PreviousLightAllocations, v.PeakLightAllocations, kActorLightBudget,
                         kActorLightAuxiliaryReserve, v.Retained.size());
    }
    v.BudgetWalk = false;
    v.BudgetValid = false;
    v.RemainingLights = 0U;
}

bool ApplyBudgetedCulling(GuestState& state, MemoryBus& memory, NativeActorVisibilityState& v,
                         uint8_t nativeState) {
    auto* entry = Reservation(v, state.r[4]);
    uint32_t used = 0U;
    if (!v.BudgetWalk || !v.BudgetValid || !entry || !entry->Reserved || !entry->Selected ||
        !ReadLightUsage(memory, v.Arena, used) ||
        !ActorLightBudgetAllows(used, v.RemainingLights,
                                v.HostMemory != nullptr && !v.LightOverflowUnavailable)) {
        if (entry) entry->DeniedReason = !entry->Selected || !entry->Reserved ? 1U : 2U;
        ++v.BudgetDenied;
        ++v.WalkDenied;
        return false;
    }
    uint8_t fade = 0U;
    uint32_t flags = 0U, init = 0U, draw = 0U;
    if (!memory.Read8(entry->Actor + 0x19EU, &fade) || !memory.Read32(entry->Actor + 4U, &flags) ||
        !memory.Read32(entry->Actor + 0x134U, &init) || !memory.Read32(entry->Actor + 0x140U, &draw) ||
        draw != entry->Draw || HasUnbudgetedDraw(draw)) {
        entry->DeniedReason = 3U;
        v.BudgetValid = false;
        ++v.BudgetDenied;
        ++v.WalkDenied;
        return false;
    }
    entry->NativeState = nativeState;
    entry->NativeFade = NativeCulledActorFade(static_cast<ActorCullingClass>(nativeState), fade);
    entry->NativeDraw = init == 0U && draw != 0U && ((flags & 0x20U) != 0U || entry->NativeFade != 0U);
    if (!memory.Write8(entry->Actor + kActorCullingState, 0U)) return false;
    // The fade carries on from the actor's last picture, the title's own draw (its fade now) or the extension's. In
    // a turn the culling pose (the head's, predicted for the game frame) and the eyes' (each picture's own) differ,
    // so an actor near the view's edge leaves the title's volume while in sight: restarting from 1 there would
    // make it vanish and fade in over ten frames as the head turns.
    const uint8_t beforeFade = std::max(entry->ExtendedFade, fade);
    (void)memory.Write8(entry->Actor + 0x19EU, beforeFade);
    entry->Restore = true;
    entry->Extended = true;
    // Let the title ramp the extension's separate host-owned alpha. Restore
    // native history after drawing so grants cannot create unbudgeted
    // ten-frame fade liabilities during a burst of new native visibility.
    // VR: one coming from beside or behind (the title's state before, r1) is drawn at once, as the title draws one
    // coming into its own view from there: VR's cone is wider than the eyes' view, so it comes in out of their sight,
    // where a fade-in would still be running as it came into sight. From far (or new) it fades in, as the title's.
    const bool fromAside = v.VrWide && state.r[1] == static_cast<uint32_t>(ActorCullingClass::Outside);
    state.r[1] = static_cast<uint32_t>(fromAside ? ActorCullingClass::Outside : ActorCullingClass::Far);
    state.r[0] = 1U;
    ++v.Extended;
    return true;
}

void ApplyActorCulling(GuestState& state, MemoryBus& memory, NativeActorVisibilityState& visibility) {
    const uint32_t actor = state.r[4];
    visibility.DeferredCountBefore = state.r[5];
    // VR: one behind an occluding wall from wherever the eyes can be (VrWalls) is culled, the title's own pass too - as
    // beside the view (state 1: back in sight it is drawn at once, not faded in; the eye's box is a step ahead of it)
    if (visibility.VrWide && visibility.VrWalls != 0U) {
        uint16_t id = 0U;
        ActorCullingSample sample;
        if (memory.Read16(actor, &id) && id != 0U && ReadCullingSample(memory, actor, sample) &&
            BehindVrWall(memory, actor, sample, visibility)) {
            ++visibility.VrWallHidden;
            state.r[0] = 0U;
            state.r[1] = static_cast<uint32_t>(ActorCullingClass::Outside);
            (void)memory.Write8(actor + kActorCullingState, static_cast<uint8_t>(ActorCullingClass::Outside));
            return;
        }
    }
    if (state.r[0] != 0U) {
        ++visibility.NativeVisible;
        // One the extension drew last walk comes back into the title's view at the fade it was drawn at: from far
        // (state 2) the title ramps from its own fade, which ran down while extended - gone, then faded in again
        if (visibility.BudgetWalk && state.r[1] != static_cast<uint32_t>(ActorCullingClass::Outside) &&
            !visibility.Retained.empty())
            if (const auto* entry = Reservation(visibility, actor); entry != nullptr && entry->ExtendedFade != 0U) {
                uint8_t fade = 0U;
                if (memory.Read8(actor + 0x19EU, &fade) && fade < entry->ExtendedFade)
                    (void)memory.Write8(actor + 0x19EU, entry->ExtendedFade);
            }
        return;
    }
    ++visibility.NativeCulled;
    const auto volume = visibility.CullingVolumeValid
        ? visibility.CullingVolume
        : PresentedVolume(memory, state.r[7] - kPlayHighHalf, visibility);
    if (visibility.Diagnostics && visibility.NativeCulled % 4096U == 1U)
        std::fprintf(stderr, "[actor-visibility] presented=%.4f,%.4f visible=%llu culled=%llu extended=%llu budget_denied=%llu limited_walks=%llu invalid_walks=%llu lights=%u previous=%u peak=%u overflow=%llu wraps=%llu\n",
                     volume.Horizontal, volume.Vertical,
                     static_cast<unsigned long long>(visibility.NativeVisible),
                     static_cast<unsigned long long>(visibility.NativeCulled),
                     static_cast<unsigned long long>(visibility.Extended),
                     static_cast<unsigned long long>(visibility.BudgetDenied),
                     static_cast<unsigned long long>(visibility.BudgetLimitedWalks),
                     static_cast<unsigned long long>(visibility.BudgetInvalidWalks),
                     visibility.LightAllocations, visibility.PreviousLightAllocations, visibility.PeakLightAllocations,
                     static_cast<unsigned long long>(visibility.LightOverflowRelocations),
                     static_cast<unsigned long long>(visibility.LightOverflowWraps));
    if (!Extends(volume) && !visibility.VrWide) return;
    uint16_t id = 0U;
    ActorCullingSample sample;
    uint8_t nativeState = 0U;
    if (!memory.Read16(actor, &id) || id == kActorEnViewer || !ReadCullingSample(memory, actor, sample) ||
        !memory.Read8(actor + kActorCullingState, &nativeState))
        return;
    const auto classified = ClassifyExtendedActorCulling(sample, volume);
    if (visibility.ExtendedDrawDistance) {
        if (classified == ActorCullingClass::Inside ||
            (visibility.VrWide && (id == kActorBgGanonOtyuka ||
                                   InsideVrSphere(memory, state.r[7] - kPlayHighHalf, sample, volume, visibility))))
            (void)ApplyBudgetedCulling(state, memory, visibility, nativeState);
        return;
    }
    const auto next = static_cast<uint8_t>(classified);
    // A pass is the title's own: state 0 and a true result. The fade that
    // follows ramps in from state 2 and fills at once from state 1. A
    // failure inside the extended depth is no longer a far one.
    if (next != nativeState && !memory.Write8(actor + kActorCullingState, next)) return;
    if (classified == ActorCullingClass::Inside) {
        state.r[0] = 1U;
        ++visibility.Extended;
    }
}

// VR's bushes and trees kept (NativeActorVisibilityState::VrKeepWood): a spawner's En_Wood02 child the last draw
// left outside the title's volume, within the range VR's wide visibility draws it at, is in view for its update
void KeepVrWood(GuestState& state, MemoryBus& memory, NativeActorVisibilityState& v) {
    const uint32_t actor = state.r[4];
    uint16_t id = 0U;
    uint8_t spawnType = 0U;
    uint32_t parent = 0U, flags = 0U;
    float distanceSquared = 0.0F, forward = 0.0F, scale = 0.0F;
    if (!memory.Read16(actor, &id) || id != kActorEnWood02 || !memory.Read8(actor + kEnWood02SpawnType, &spawnType) ||
        spawnType != kEnWood02Spawned || !memory.Read32(actor + kActorParent, &parent) || parent == 0U ||
        !memory.Read32(actor + 4U, &flags) || (flags & 0x40U) != 0U ||
        !ReadFloat(memory, actor + kActorDistanceToPlayerSquared, distanceSquared) ||
        !ReadFloat(memory, actor + kActorUncullForward, forward) || !ReadFloat(memory, actor + kActorUncullScale, scale))
        return;
    // The extended volume's range, as InsideVrSphere draws to
    const float range = (forward < 500.0F ? forward + 1000.0F : forward) * kExtendedActorDistanceMultiplier + scale;
    if (!std::isfinite(distanceSquared) || !std::isfinite(range) || !(range > 0.0F) || distanceSquared >= range * range)
        return;
    if (!memory.Write32(actor + 4U, flags | 0x40U)) return;
    const auto kept = ++v.VrWoodKept;
    if ((kept & (kept - 1U)) == 0U && kept >= 64U)
        std::fprintf(stderr, "TRIAEVUM_VR bushes and trees kept in view for their update %llu times (out of the "
                     "game's view, within VR's)\n", static_cast<unsigned long long>(kept));
}

// VR's live enemies (NativeActorVisibilityState::VrLiveEnemies), at Actor_UpdateAll's test of an actor's
// flags: one the title would leave standing is run as if it were in view. Only the register copy of the flags
// is changed - the actor's own flags, its culling state and its fade stay the title's, so what is drawn does
// not change, and its update sees itself as an always-updating actor out of view does.
void ApplyVrLiveActor(GuestState& state, MemoryBus& memory, NativeActorVisibilityState& v) {
    if (v.VrKeepWood && (state.r[2] & 0x40U) == 0U) KeepVrWood(state, memory, v);
    // TRIAEVUM_VR_GAZE_TRACE=1: about once a second, the enemies and bosses by how they came to run - in the
    // title's view (v), always-updating (a), run by this (+) - or were left standing (-), with their distance
    static const bool trace = std::getenv("TRIAEVUM_VR_GAZE_TRACE") != nullptr;
    const bool native = (state.r[2] & 0x50U) != 0U;
    if (!trace && (!v.VrLiveEnemies || native)) return;
    const uint32_t actor = state.r[4];
    uint8_t category = 0U;
    uint16_t id = 0U;
    if (!memory.Read8(actor + 2U, &category) || (category != kActorCategoryEnemy && category != kActorCategoryBoss) ||
        !memory.Read16(actor, &id))
        return;
    float distanceSquared = 0.0F, forward = 0.0F, scale = 0.0F;
    bool live = false;
    const bool measured = ReadFloat(memory, actor + kActorDistanceToPlayerSquared, distanceSquared) &&
                          ReadFloat(memory, actor + kActorUncullForward, forward) &&
                          ReadFloat(memory, actor + kActorUncullScale, scale);
    if (!native && v.VrLiveEnemies) {
        const auto identity = ActorIdentity(actor, id);
        live = std::any_of(v.Retained.begin(), v.Retained.end(),
                           [identity](const auto& drawn) { return drawn.Identity == identity; });
        if (!live && measured) {
            const float range = forward + scale;
            live = std::isfinite(distanceSquared) && std::isfinite(range) && range > 0.0F &&
                   distanceSquared < range * range;
        }
        if (live) {
            state.r[2] |= 0x40U;
            ++v.VrLiveUpdates;
        }
    }
    if (!trace) return;
    struct Seen {
        uint16_t Id;
        char Mark;
        float Distance;
        float At[3];
    };
    static std::vector<Seen> seen;
    static uint64_t counts[4] = {}, lastEpoch = 0U;
    const char mark = (state.r[2] & 0x10U) != 0U ? 'a' : native ? 'v' : live ? '+' : '-';
    ++counts[mark == 'v' ? 0 : mark == 'a' ? 1 : mark == '+' ? 2 : 3];
    // The first of each kind and mark in the list's order - the same actor each time while nothing changes - with
    // where it is, so one that runs is seen to move and one left standing to stay
    if (seen.size() < 24U && std::none_of(seen.begin(), seen.end(),
                                          [&](const Seen& entry) { return entry.Id == id && entry.Mark == mark; })) {
        Seen entry{id, mark, measured ? std::sqrt(std::max(0.0F, distanceSquared)) : -1.0F, {}};
        for (uint32_t axis = 0; axis < 3U; ++axis) (void)ReadFloat(memory, actor + 0x28U + axis * 4U, entry.At[axis]);
        seen.push_back(entry);
    }
    if (v.LightEpoch >= lastEpoch + 30U || v.LightEpoch < lastEpoch) {
        std::string line;
        char item[80];
        for (const auto& entry : seen) {
            std::snprintf(item, sizeof(item), " %c%04X@%.0f(%.0f %.0f %.0f)", entry.Mark, entry.Id, entry.Distance,
                          entry.At[0], entry.At[1], entry.At[2]);
            line += item;
        }
        std::fprintf(stderr, "TRIAEVUM_VR enemies: %llu updates in view, %llu always, %llu kept running, %llu left standing:%s\n",
                     static_cast<unsigned long long>(counts[0]), static_cast<unsigned long long>(counts[1]),
                     static_cast<unsigned long long>(counts[2]), static_cast<unsigned long long>(counts[3]), line.c_str());
        counts[0] = counts[1] = counts[2] = counts[3] = 0U;
        lastEpoch = v.LightEpoch;
        seen.clear();
    }
}

// TRIAEVUM_VR_WOOD_TRACE=1: an En_Wood02 leaving (Actor_Kill, r0 = the actor) - where it was, its projection and
// culling as its update saw them, and what the last culling walk did with it
void TraceWoodKill(GuestState& state, MemoryBus& memory, const NativeActorVisibilityState& v) {
    const uint32_t actor = state.r[0];
    uint16_t id = 0U;
    if (actor == 0U || !memory.Read16(actor, &id) || id != kActorEnWood02) return;
    ActorCullingSample s;
    (void)ReadCullingSample(memory, actor, s);
    uint32_t flags = 0U, parent = 0U;
    uint8_t spawnType = 0U, culling = 0U, fade = 0U;
    float at[3] = {};
    (void)memory.Read32(actor + 4U, &flags);
    (void)memory.Read32(actor + 0x124U, &parent);
    (void)memory.Read8(actor + 0x1ABU, &spawnType);
    (void)memory.Read8(actor + kActorCullingState, &culling);
    (void)memory.Read8(actor + 0x19EU, &fade);
    for (uint32_t axis = 0; axis < 3U; ++axis) (void)ReadFloat(memory, actor + 0x28U + axis * 4U, at[axis]);
    char walk[160] = "not in the last walk";
    for (const auto& entry : v.Reservations)
        if (entry.Actor == actor) {
            std::snprintf(walk, sizeof(walk), "the last walk: %s%s%s, refused %u, native culling %u fade %u, extension fade %u",
                          entry.Candidate ? "a candidate" : "no candidate", entry.Selected ? ", selected" : "",
                          entry.Extended ? ", extended" : "", entry.DeniedReason, entry.NativeState, entry.NativeFade,
                          entry.ExtendedFade);
            break;
        }
    std::fprintf(stderr, "TRIAEVUM_VR wood gone: epoch %llu, %08X (spawn type %u, parent %08X) at %.0f %.0f %.0f; "
                 "projected %.0f %.0f %.0f w %.0f; forward %.0f scale %.0f down %.0f; flags %08X culling %u fade %u; %s\n",
                 static_cast<unsigned long long>(v.LightEpoch), actor, spawnType, parent, at[0], at[1], at[2], s.X, s.Y,
                 s.Z, s.W, s.Forward, s.Scale, s.Downward, flags, culling, fade, walk);
}

// Group spawns (Obj_Mure, Obj_Mure2, En_Wood02) reach 5x only with Extended
// draw distance and, as in 3.0, below 165 live actors. Their extra drawn
// actors take light records past the native arena from the overflow region.
bool GroupExtensionAllowed(MemoryBus& memory, const NativeActorVisibilityState& visibility) {
    if (!visibility.ExtendedDrawDistance) return false;
    uint32_t play = 0U;
    uint8_t actors = 0U;
    return memory.Read32(kPlayStatePointer, &play) && play != 0U &&
           memory.Read8(play + kPlayActorCount, &actors) && actors < kGroupExtensionActorLimit;
}

// Writes the Obj_Mure distances its readers are about to use: native, or
// SoH's 5x. Known values only, so another title revision is left alone.
void AssertObjMureDistances(NativeActorVisibilityState& visibility) {
    if (visibility.HostMemory == nullptr) return;
    auto& memory = *visibility.HostMemory;
    const float scale =
        GroupExtensionAllowed(memory, visibility) ? kExtendedActorDistanceMultiplier : 1.0F;
    const auto address = [](size_t i) {
        return i + 1U < kObjMureNativeDistances.size()
            ? kObjMureDistanceTable + static_cast<uint32_t>(i) * 4U
            : kObjMureRetireMargin;
    };
    for (size_t i = 0; i < kObjMureNativeDistances.size(); ++i) {
        uint32_t bits = 0U;
        const float native = kObjMureNativeDistances[i];
        const auto wanted = std::bit_cast<uint32_t>(native * scale);
        if (!memory.Read32(address(i), &bits)) return;
        if (bits == wanted) continue;
        if (bits != std::bit_cast<uint32_t>(native) &&
            bits != std::bit_cast<uint32_t>(native * kExtendedActorDistanceMultiplier)) {
            if (!visibility.ReportedUnknownConstants)
                std::fprintf(stderr, "[actor-visibility] Obj_Mure distance %08x at %08x is not the EUR value\n",
                             bits, address(i));
            visibility.ReportedUnknownConstants = true;
            return;
        }
        (void)memory.WriteHost<uint32_t>(address(i), wanted);
    }
}

// Obj_Mure3 follows the other group spawners: 5x (25x on the squared
// literals) under the group gate, native otherwise.
void AssertObjMure3Distances(NativeActorVisibilityState& visibility) {
    if (visibility.HostMemory == nullptr) return;
    auto& memory = *visibility.HostMemory;
    const float scale = GroupExtensionAllowed(memory, visibility)
        ? kExtendedActorDistanceMultiplier * kExtendedActorDistanceMultiplier : 1.0F;
    for (const auto& [address, native] : kObjMure3DistanceLiterals) {
        uint32_t bits = 0U;
        const auto wanted = std::bit_cast<uint32_t>(native * scale);
        if (!memory.Read32(address, &bits) || bits == wanted) continue;
        if (bits != std::bit_cast<uint32_t>(native) &&
            bits != std::bit_cast<uint32_t>(native * kExtendedActorDistanceMultiplier *
                                            kExtendedActorDistanceMultiplier)) {
            if (!visibility.ReportedUnknownConstants)
                std::fprintf(stderr, "[actor-visibility] Obj_Mure3 distance %08x at %08x is not the EUR value\n",
                             bits, address);
            visibility.ReportedUnknownConstants = true;
            return;
        }
        (void)memory.WriteHost<uint32_t>(address, wanted);
    }
}

void ApplyObjMure2(GuestState& state, MemoryBus& memory, const NativeActorVisibilityState& visibility) {
    const uint32_t actor = state.r[0];
    float scalar = 0.0F;
    float x = 0.0F;
    float z = 0.0F;
    if (!ReadFloat(memory, actor + kObjMure2DistanceScalar, scalar) ||
        !ReadFloat(memory, actor + kActorProjectedPosition + 0U, x) ||
        !ReadFloat(memory, actor + kActorProjectedPosition + 8U, z))
        return;
    // The update stores 1 or 4 before every action; anything else is ours.
    if (scalar != 1.0F && scalar != 4.0F) return;
    const auto volume = PresentedVolume(memory, state.r[1], visibility);
    const float adjusted = ObjMure2DistanceScalar(scalar, x, z, volume.Horizontal,
                                                  GroupExtensionAllowed(memory, visibility));
    if (adjusted != scalar && std::isfinite(adjusted))
        (void)memory.Write32(actor + kObjMure2DistanceScalar, std::bit_cast<uint32_t>(adjusted));
}

void ApplyEnWood02(GuestState& state, MemoryBus& memory, const NativeActorVisibilityState& visibility) {
    // The title reciprocates the stored inverse W and multiplies by that, so
    // its lateral test seldom passes and offspring follow the forward/3
    // fallback; that is left native. Extended, offspring spawn in SoH's
    // extended volume with the correct normalisation.
    if (state.r[0] != 0U || !GroupExtensionAllowed(memory, visibility)) return;
    const uint32_t spawner = state.r[4];
    ActorCullingSample sample;
    float inverseW = 0.0F;
    if (!ReadCullingSample(memory, spawner, sample) || !ReadFloat(memory, spawner + kActorProjectedW, inverseW) ||
        !(inverseW > 0.0F))
        return;
    sample.W = 1.0F / inverseW;
    if (ActorInsideExtendedCullingVolume(sample, PresentedVolume(memory, state.r[11] - kPlayHighHalf, visibility)))
        state.r[0] = 1U;
}

} // namespace

bool NativeActorVisibilityHasPendingRestore(const NativeActorVisibilityState& visibility) noexcept {
    return std::any_of(visibility.Reservations.begin(), visibility.Reservations.end(),
                       [](const auto& entry) { return entry.Restore; });
}

void ResetNativeActorVisibilityAfterStateLoad(NativeActorVisibilityState& visibility) noexcept {
    visibility.CullingVolumeValid = false;
    visibility.LightEpoch = 0U;
    visibility.LightAllocations = 0U;
    visibility.PreviousLightAllocations = 0U;
    visibility.WalkDenied = 0U;
    visibility.RemainingLights = 0U;
    visibility.Arena = 0U;
    visibility.DeferredCountBefore = 0U;
    visibility.DeferredActor = 0U;
    visibility.BudgetWalk = false;
    visibility.BudgetValid = false;
    visibility.Reservations.clear();
    visibility.Retained.clear();
}

std::span<const uint32_t> NativeActorVisibilityHookPcs() noexcept {
    return kHookPcs;
}

bool ApplyNativeActorVisibilityHook(
    uint32_t pc, GuestState& state, MemoryBus& memory,
    NativeActorVisibilityState& visibility) {
    switch (pc) {
    case kActorLightEpochReset:
        visibility.PreviousLightAllocations = visibility.LightAllocations;
        visibility.LightAllocations = 0U;
        ++visibility.LightEpoch;
        return true;
    case kActorLightAllocate: {
        RelieveLightArena(state.r[1], visibility);
        uint32_t used = 0U;
        if (ReadLightUsage(memory, state.r[1], used)) {
            visibility.LightAllocations = used + 1U;
            visibility.PeakLightAllocations = std::max(visibility.PeakLightAllocations, used + 1U);
        }
        return true;
    }
    case kActorDrawEntry:
        if (visibility.BudgetWalk) {
            if (auto* entry = Reservation(visibility, state.r[1])) ReleaseReservation(visibility, *entry);
            else visibility.BudgetValid = false;
            if (state.r[14] == kActorDeferredDrawReturn) visibility.DeferredActor = state.r[1];
        }
        return true;
    case kActorCullingNext:
        if (visibility.BudgetWalk) {
            if (auto* entry = Reservation(visibility, state.r[4])) {
                if (state.r[5] == visibility.DeferredCountBefore) {
                    ReleaseReservation(visibility, *entry);
                    RestoreNativeCulling(memory, *entry);
                }
                // Otherwise the title enqueued this actor for a lens draw:
                // retain both its reservation and temporary culling state.
            } else visibility.BudgetValid = false;
        }
        return true;
    case kActorDeferredDrawReturn:
        if (visibility.BudgetWalk)
            if (auto* entry = Reservation(visibility, visibility.DeferredActor))
                RestoreNativeCulling(memory, *entry);
        visibility.DeferredActor = 0U;
        return true;
    case kActorCullingEnd:
        EndBudgetWalk(memory, visibility);
        return true;
    case kActorCullingEntry:
        // The culling matrix is fixed for the walk: resolve its view once.
        visibility.CullingVolume = PresentedVolume(memory, state.r[0], visibility);
        visibility.CullingVolumeValid = true;
        AssertObjMure3Distances(visibility);
        BeginBudgetWalk(state, memory, visibility);
        return true;
    case kActorCullingResultHook:
        ApplyActorCulling(state, memory, visibility);
        return true;
    case kActorUpdateGate:
        ApplyVrLiveActor(state, memory, visibility);
        return true;
    case kActorKillTrace:
        TraceWoodKill(state, memory, visibility);
        return true;
    case kObjMureSpawnEntry:
    case kObjMureActiveEntry:
        AssertObjMureDistances(visibility);
        return true;
    case kObjMure2SpawnEntry:
    case kObjMure2ActiveEntry:
        ApplyObjMure2(state, memory, visibility);
        return true;
    case kEnWood02SpawnZoneResult:
        ApplyEnWood02(state, memory, visibility);
        return true;
    case kEnKoFadeDistanceA:
    case kEnKoFadeDistanceB:
        // Distance 0 is inside any appear distance: the Kokiri fade in with
        // the title's own smoothing and stay.
        if (visibility.ExtendedDrawDistance) state.vfp[0] = 0U;
        return true;
    case kAlphaByDistanceCompare: {
        // Distance 0 takes the near branch: the title raises the alpha to
        // 255 with its own smoothing.
        uint16_t id = 0U;
        if (visibility.ExtendedDrawDistance && memory.Read16(state.r[4], &id) &&
            (id == kActorEnMd || id == kActorEnSa))
            state.vfp[0] = 0U;
        return true;
    }
    default:
        return false;
    }
}

} // namespace Oot3dNativeGame
