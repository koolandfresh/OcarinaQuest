#include "oot3d_vr_trials.h"
#include "fast/renderer3ds/pica_shader_source_identity.h"

#include "oot3d_native_a32_process.h"
#include "oot3d_vr_camera.h"
#include "oot3d_vr_town.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "oot3d_game_language.h"
#include "oot3d_vr_guard_model.h"
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Oot3dA32Window {
namespace {

using Memory = oot3d::recomp::a32::MemoryBus;
using Clock = std::chrono::steady_clock;
using Oot3dNativeGame::Oot3dPicaVertexFormat;

constexpr uint32_t kGamePlay = 0x005043E0U;          // the play state's pointer
constexpr uint32_t kActorContext = 0x208CU;          // play + : the actor context (Actor_Spawn's first argument)
constexpr uint32_t kActorLists = kActorContext + 0x0CU;   // play + : {count, head} per category, 8 bytes each
constexpr uint32_t kPlayerHead = kActorLists + 2U * 8U + 4U;
constexpr uint32_t kPlayRoom = 0x4C30U;               // play + : the room context, the current room's number first (s8)
// play + : the rooms cleared (a bit each); Actor_Spawn (0x373940) makes no enemy (category 5) in a cleared room
constexpr uint32_t kPlayClearFlags = 0x223CU;
// play + : a transition's entrance (s16, -1 none) and its type (u8; 0x3716F0 writes both, as an exit does)
constexpr uint32_t kPlayNextEntrance = 0x5C32U, kPlayTransitionType = 0x5C76U;
constexpr uint32_t kObjectBank = 0x3A58U;             // play + : the object bank (count, then 0x80-byte entries)
constexpr uint32_t kActorNext = 0x130U, kActorParams = 0x1CU, kActorWorld = 0x28U, kActorLastWorld = 0x108U,
                   kActorShapeYaw = 0xBEU;
constexpr uint32_t kSaveContext = 0x00587958U;
constexpr uint32_t kSaveAge = kSaveContext + 0x04U;   // 0 adult
// The respawn rows (oot3d_dev_warp.cpp): the RETURN row (a grotto's way back out: Play_SetupRespawnPoint
// writes it as Link falls into a hole - the place, yaw, his params, the entrance +0x10, room, data +0x13),
// and the flag that makes the next scene place him by a row (2: the RETURN row, as a grotto's exit sets it)
constexpr uint32_t kRespawnFlag = kSaveContext + 0x14ECU;   // s32
constexpr uint32_t kReturnRow = kSaveContext + 0x14F0U + 0x1CU;
constexpr uint32_t kRespawnRowSize = 0x1CU, kRespawnEntrance = 0x10U;
// The hole's return row's data byte: the low byte of the hole's params - the trials' mark there says the hole is the trials'
constexpr uint32_t kReturnData = kReturnRow + 0x13U;
constexpr uint32_t kActorSpawn = 0x003738D0U, kActorKill = 0x00374428U, kPlaySound = 0x0037547CU;
constexpr uint32_t kFloatOne = 0x0054AC20U, kFloatZero = 0x0054AC24U;
// The puzzle's chime (N64 NA_SE_SY_CORRECT_CHIME 0x4802; OoT3D's system sounds are 0x01000485 + the N64's
// low byte, as the pause's: oot3d_game_sounds.h)
constexpr uint32_t kCorrectChime = 0x01000487U;

constexpr int kFieldScene = 81, kGraveScene = 72;
constexpr uint16_t kColumn = 0x92U, kGrottoHole = 0x9BU, kItemDrop = 0x15U;
// A grotto's way out: the transition's type a white fade, and so the save's next one (+0x15AB) as it fades
// back in (0x33DE98, the game's)
constexpr uint32_t kSaveNextTransition = kSaveContext + 0x15ABU;
constexpr uint8_t kTransitionWhite = 3U;
// Bg_Heavy_Block type 1 shatters on impact. It uses the temporary Field
// switch 0x37. The emblem on the native lift face points west.
constexpr uint16_t kColumnParams = 0x3701U;
constexpr int kColumnObject = 0x9A;
constexpr int16_t kColumnYaw = -0x4000;
constexpr uint32_t kTemporarySwitches = 0x222CU, kColumnImpact = 1U << (0x37 - 0x20);
constexpr uint32_t kColumnAction = 0x1CCU, kColumnFlight = 0x0010F524U, kColumnIdle = 0x003F532CU;
// The hole: open (params & 0x300 zero), its destination its rot z + 1 into the game's grotto table
// (0x4D87DC: index 9 is entrance 0x05B4, the grottos' Wolfos room); its low byte the return row's data, the
// trials' mark. That entrance is changed to Dampé's grave's (0x044F: spawn 0, its landing room, as from the
// graveyard) as he falls in. The landing room's own way out - its stone pad of light, exit 0x0359 or
// 0x0351 (the scene's exit list: the graveyard, the windmill) - is changed to the field's return row.
constexpr uint8_t kTrialsMark = 0x5AU;
constexpr uint16_t kHoleParams = kTrialsMark;
constexpr int16_t kHoleRotZ = 8;
constexpr int16_t kGrottoEntrance = 0x05B4, kGraveEntrance = 0x044F;
constexpr std::array<int16_t, 2> kGraveExits{0x0359, 0x0351};

struct Place {
    float X, Y, Z;
    int16_t Yaw;
};
// Both rear edges sit seven units from the cliffs meeting at (2738,11853).
// The marked face, the throw and Link's return all point west into open ground.
constexpr Place kFieldPlace{2603.0F, -469.4F, 11868.0F, kColumnYaw};

// Dampé's grave's landing room (room 0; its collision): a dais x -240..120, z -2060..-1460 (y -469), six
// pillars along its sides, the way out's stone pad at its south end (x -99..-19, z -1641..-1561, its top
// y -460), a walkway 60 lower round it (y -529; walls x about -380 and 320) and the one way on north of
// that, a corridor through an archway at z -2296 (to room 1, the race). Link lands by the pad facing north
// (spawn 0: -56, -470, -1674). For the trials the dais is taken down to the walkway's floor (its top, the
// pillars' feet and the pad with it, kDaisDrop lower; the pillars' shafts drawn longer), so the whole room is
// one floor, and the archway is walled up. The reward appears in the middle of the former dais.
constexpr float kDaisDrop = 60.0F;
constexpr float kFloor = -529.0F;   // the walkway's, and the dais's once taken down
constexpr float kDaisMinX = -240.0F, kDaisMaxX = 120.0F, kDaisMinZ = -2060.0F, kDaisMaxZ = -1460.0F;
constexpr float kRoomMinZ = -2300.0F + 25.0F;
constexpr float kArenaSouth = kDaisMaxZ - 30.0F;   // One body radius inside the passage mouth
constexpr Place kPad{-59.0F, -460.0F - kDaisDrop, -1161.0F, 0};

// Where the dais's things go (collision corners and drawn vertices alike, so the two match and shared edges
// stay joined): inside its footprint, what stood on it - from its top (-470) to the pillars' plinths' top
// (-439) - kDaisDrop lower, the pillars' shafts above that stretched to keep their capitals (-248 and up)
// where they are; the walkway, the walls' feet and the ceilings as they are.
constexpr float kPlinthTop = -439.0F, kCapitalFoot = -248.0F;
bool InDaisFootprint(float x, float z) {
    return x >= kDaisMinX - 2.5F && x <= kDaisMaxX + 2.5F && z >= kDaisMinZ - 2.5F && z <= kDaisMaxZ + 2.5F;
}
float DaisDropped(float x, float y, float z) {
    if (!InDaisFootprint(x, z)) return y;
    if (y >= -473.0F && y <= kPlinthTop) return y - kDaisDrop;
    if (y > kPlinthTop && y < kCapitalFoot) return y - kDaisDrop * (kCapitalFoot - y) / (kCapitalFoot - kPlinthTop);
    return y;
}

// The archway's rim on the room's side (collision corners, the drawn ones within a few units): from its foot
// at the west side up round its pointed top and down to its foot at the east, on the north wall (z -2296; its
// top -2300). The wall across it faces the room (+z).
constexpr std::array<std::array<float, 3>, 7> kArchRim{{{-187.0F, -529.0F, -2296.0F},
                                                       {-187.0F, -408.0F, -2296.0F},
                                                       {-143.0F, -332.0F, -2296.0F},
                                                       {-60.0F, -290.0F, -2300.0F},
                                                       {20.0F, -332.0F, -2296.0F},
                                                       {67.0F, -408.0F, -2296.0F},
                                                       {67.0F, -529.0F, -2296.0F}}};
constexpr std::array<std::array<float, 3>, 9> kArchRimDrawn{{{-187.0F, -530.0F, -2296.4F},
                                                            {-187.0F, -429.0F, -2296.2F},
                                                            {-169.0F, -384.0F, -2296.2F},
                                                            {-128.0F, -332.0F, -2296.2F},
                                                            {-60.0F, -297.0F, -2300.0F},
                                                            {12.0F, -332.0F, -2296.2F},
                                                            {54.0F, -381.0F, -2296.2F},
                                                            {67.0F, -429.0F, -2296.2F},
                                                            {67.0F, -530.0F, -2296.4F}}};
// The room's changes asked for as the scene loaded (its collision copied and changed): its draws changed too
std::atomic<bool> gRoomChanged{false};
constexpr std::array<std::pair<float, float>, 6> kPillars{{{-210.0F, -1473.0F},
                                                          {-210.0F, -1745.0F},
                                                          {-210.0F, -2030.0F},
                                                          {90.0F, -1473.0F},
                                                          {90.0F, -1745.0F},
                                                          {90.0F, -2030.0F}}};

// One full pillar per corner. Indices 0 and 3 are the old south wall
// half-pillars. Recess their meshes into solid rock and omit their faces
// from the collision copy. The two north corners are diagonal walls.
constexpr std::array<std::pair<float, float>, 6> kCornerPillars{{
    {-338, -1390}, {-339, -1489}, {-290, -2230},
    { 218, -1390}, { 219, -1489}, { 170, -2230}}};

// The hexagonal bases and shafts are separate from the floor and ceiling.
// Only the decorative square capitals reach 31.8 units from the centre line.
// The adjoining roof beams at 30 units must stay where they are.
int TrialColumn(float x, float y, float z, bool drawn) {
    if (y < -471.0F || y > -219.0F) return -1;
    for (size_t i = 0; i < kPillars.size(); ++i) {
        const auto [px,pz] = kPillars[i];
        const float dx = std::fabs(x - px), dz = std::fabs(z - pz);
        if (dx > 32.3F || dz > 32.3F) continue;
        if (!drawn) {
            if (dx <= 23.0F && dz <= 27.0F && (y == -469.0F || y == -220.0F)) return static_cast<int>(i);
        } else if ((y < -221.0F && dx < 26.0F) ||
                   (y >= -228.0F && std::fabs(dx - 31.8F) < 0.5F)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}
void MoveTrialColumn(int column, float &x, float &z) {
    x += kCornerPillars[column].first - kPillars[column].first;
    z += kCornerPillars[column].second - kPillars[column].second;
}

struct Foe {
    uint16_t Actor, Params;
    int Object;
    float Angle;   // where it comes: degrees off Link's facing (kFoeReach from him, on open floor)
    bool Lurks;    // lies in wait out of its wake range (kLurkReach on): he has to come close
};
struct Wave {
    const char *Name;
    std::vector<Foe> Foes;
};
// Each foe's params are the game's own somewhere: the Wolfos 0xFF00 (Sacred Forest Meadow's grotto), the
// White Wolfos 0xFF01, Stalfos 0x0002 (Gerudo Training Ground), Dinolfos 0xFFFE and the Iron Knuckle
// 0xFF02 (Ganon's Tower), Redeads 0x7F01/0x7F02 (Kakariko's grotto). Each comes in front of Link wherever
// he stands, facing him. The Wolfos lie in wait further off, under the floor: the game's own rise out of
// it howling only once he is within 240 (EnWf_WaitToAppear) - he has to come close.
constexpr float kFoeReach = 230.0F, kLurkReach = 290.0F;
const std::array<Wave, 5> kWaves{{
    {"two Wolfos", {{0x1AFU, 0xFF00U, 0x183, -15.0F, true}, {0x1AFU, 0xFF00U, 0x183, 15.0F, true}}},
    {"two Stalfos", {{0x02U, 0x0002U, 0x32, -30.0F, false}, {0x02U, 0x0002U, 0x32, 30.0F, false}}},
    {"two Dinolfos", {{0x25U, 0xFFFEU, 0x1B, -30.0F, false}, {0x25U, 0xFFFEU, 0x1B, 30.0F, false}}},
    {"a White Wolfos and two Redeads",
     {{0x1AFU, 0xFF01U, 0x183, 0.0F, true}, {0x90U, 0x7F01U, 0x98, -45.0F, false}, {0x90U, 0x7F02U, 0x98, 45.0F, false}}},
    {"an Iron Knuckle", {{0x113U, 0xFF02U, 0x106, 0.0F, false}}},
}};

// The levelled room has walkable ground beyond the old dais. Rank open
// points by facing and preferred range, then fan out from prior spawn sites.
// Keep the northern row clear of the torches, and the passage clear for entry.
Place ArenaPlace(float lx, float lz, float facing, const Foe &foe, std::vector<std::pair<float, float>> &taken) {
    const float heading = facing + foe.Angle * (3.14159265F / 180.0F);
    const float dx = std::sin(heading), dz = std::cos(heading);
    const float reach = foe.Lurks ? kLurkReach + 20.0F : kFoeReach;
    float best = -1.0e9F;
    Place out{};
    for (float x = -285; x <= 165; x += 30) {
        for (float z = -2090; z <= -1550; z += 30) {
            const float distance = std::hypot(x - lx, z - lz);
            if (distance < (foe.Lurks ? kLurkReach : 165.0F)) continue;
            float separation = 300.0F;
            for (const auto &[tx, tz] : taken) separation = std::min(separation, std::hypot(x - tx, z - tz));
            const float alignment = ((x - lx) * dx + (z - lz) * dz) / distance;
            const float score = 2.0F * separation + 65.0F * alignment - std::abs(distance - reach);
            if (score > best) {
                best = score;
                out = {x, kFloor, z, 0};
            }
        }
    }
    taken.emplace_back(out.X, out.Z);
    out.Yaw = static_cast<int16_t>(std::lround(std::atan2(lx - out.X, lz - out.Z) * 32768.0F / 3.14159265F));
    return out;
}

// Open floor for a foe: on the dais, clear of its pillars, of the pad and of the foes already placed
bool OpenFloor(float x, float z, const std::vector<std::pair<float, float>> &taken) {
    if (x < kDaisMinX + 35.0F || x > kDaisMaxX - 35.0F || z < kDaisMinZ + 35.0F || z > kDaisMaxZ - 35.0F) return false;
    if (std::hypot(x - kPad.X, z - kPad.Z) < 90.0F) return false;
    for (const auto &[px, pz] : gRoomChanged.load() ? kCornerPillars : kPillars)
        if (std::hypot(x - px, z - pz) < 70.0F) return false;
    for (const auto &[tx, tz] : taken)
        if (std::hypot(x - tx, z - tz) < 110.0F) return false;
    return true;
}

// Where a foe comes: `angle` degrees off Link's facing, kFoeReach away (one lying in wait kLurkReach or
// more) - or the nearest open floor turning further out to that side, then back across, nearer or further.
// At worst the dais's north middle; one lying in wait the open floor furthest from him.
Place FoePlace(float lx, float lz, float facing, float angle, bool lurks, std::vector<std::pair<float, float>> *taken) {
    constexpr float kDegree = 3.14159265F / 180.0F;
    const float side = angle < 0.0F ? -1.0F : 1.0F;
    Place out{-60.0F, kFloor, -1950.0F, 0};
    if (lurks) {
        float furthest = -1.0F;
        for (float x = kDaisMinX; x <= kDaisMaxX; x += 15.0F)
            for (float z = kDaisMinZ; z <= kDaisMaxZ; z += 15.0F)
                if (const float d = std::hypot(x - lx, z - lz); d > furthest && OpenFloor(x, z, *taken))
                    furthest = d, out.X = x, out.Z = z;
    }
    const std::array<float, 4> reaches = lurks ? std::array<float, 4>{kLurkReach + 20.0F, kLurkReach, kLurkReach + 50.0F, kLurkReach + 80.0F}
                                               : std::array<float, 4>{kFoeReach, kFoeReach - 60.0F, kFoeReach + 80.0F, kFoeReach - 110.0F};
    bool found = false;
    for (int step = 0; step <= 24 && !found; ++step) {
        const float turn = (step % 2 == 0 ? 1.0F : -1.0F) * side * static_cast<float>((step + 1) / 2) * 15.0F;
        for (const float reach : reaches) {
            const float a = facing + (angle + turn) * kDegree;
            const float x = lx + std::sin(a) * reach, z = lz + std::cos(a) * reach;
            if (OpenFloor(x, z, *taken)) {
                out.X = x, out.Z = z, found = true;
                break;
            }
        }
    }
    taken->emplace_back(out.X, out.Z);
    out.Yaw = static_cast<int16_t>(std::lround(std::atan2(lx - out.X, lz - out.Z) * 32768.0F / 3.14159265F));
    return out;
}
// The room's own who would lead him on: Dampé's ghost (En_Po_Relay, by the corridor: his race)
constexpr uint16_t kDampeGhost = 0x122U;

bool Trace() {
    static const bool on = std::getenv("TRIAEVUM_VR_TRIALS_TRACE") != nullptr;
    return on;
}

uint32_t Signed(int value) { return static_cast<uint32_t>(static_cast<int32_t>(value)); }

// Actor_Spawn (actorCtx, play, id; rot x in r3; the place in s0..s2; on the stack rot y, rot z, params, 1)
uint32_t Spawn(Oot3dNativeGame::NativeA32Process &process, uint32_t play, uint16_t id, float x, float y, float z, int16_t yaw,
               int16_t rotZ, uint16_t params) {
    auto state = process.PrimaryThreadState();
    const uint32_t sp = (state.r[13] - 0x100U) & ~7U;
    state.r[13] = sp;
    state.r[0] = play + kActorContext, state.r[1] = play, state.r[2] = id, state.r[3] = 0U;
    state.vfp[0] = std::bit_cast<uint32_t>(x), state.vfp[1] = std::bit_cast<uint32_t>(y), state.vfp[2] = std::bit_cast<uint32_t>(z);
    auto &memory = process.Memory();
    std::string error;
    const bool ok = memory.Write32(sp, Signed(yaw)) && memory.Write32(sp + 4U, Signed(rotZ)) &&
                    memory.Write32(sp + 8U, Signed(static_cast<int16_t>(params))) && memory.Write32(sp + 0xCU, 1U) &&
                    process.InvokeFunctionWithState(kActorSpawn, state, 0x60000000U, &error);
    return ok ? state.r[0] : 0U;
}

// One of the game's functions with up to four word arguments
void Call(Oot3dNativeGame::NativeA32Process &process, uint32_t function, uint32_t a0, uint32_t a1, uint32_t a2,
          uint32_t a3 = 0U) {
    auto state = process.PrimaryThreadState();
    state.r[13] = (state.r[13] - 0x40U) & ~7U;
    state.r[0] = a0, state.r[1] = a1, state.r[2] = a2, state.r[3] = a3;
    std::string error;
    (void)process.InvokeFunctionWithState(function, state, 0x60000000U, &error);
}

void Kill(Oot3dNativeGame::NativeA32Process &process, uint32_t actor) { Call(process, kActorKill, actor, 0U, 0U); }

// Audio_PlaySoundGeneral (id, no place, 4, &1, &1, &0), as the pause's own sounds
void TrialSound(Oot3dNativeGame::NativeA32Process &process, uint32_t sound) {
    auto state = process.PrimaryThreadState();
    state.r[13] = (state.r[13] - 0x40U) & ~7U;
    auto &memory = process.Memory();
    (void)memory.Write32(state.r[13], kFloatOne);
    (void)memory.Write32(state.r[13] + 4U, kFloatZero);
    state.r[0] = sound, state.r[1] = 0U, state.r[2] = 4U, state.r[3] = kFloatOne;
    std::string error;
    (void)process.InvokeFunctionWithState(kPlaySound, state, 0x60000000U, &error);
}

template <typename Visit> void ForActors(Memory &memory, uint32_t play, Visit &&visit) {
    for (uint32_t category = 0; category < 12U; ++category) {
        uint32_t actor = 0U;
        if (!memory.Read32(play + kActorLists + category * 8U + 4U, &actor)) continue;
        for (int guard = 0; actor != 0U && guard < 256; ++guard) {
            uint32_t next = 0U;
            uint16_t id = 0U;
            if (!memory.Read32(actor + kActorNext, &next) || !memory.Read16(actor, &id)) break;
            visit(actor, id, category);
            actor = next;
        }
    }
}

bool ReadXZ(Memory &memory, uint32_t actor, float *x, float *z) {
    uint32_t bx = 0U, bz = 0U;
    if (!memory.Read32(actor + kActorWorld, &bx) || !memory.Read32(actor + kActorWorld + 8U, &bz)) return false;
    *x = std::bit_cast<float>(bx), *z = std::bit_cast<float>(bz);
    return true;
}

// Link put somewhere (where he was the frame before too: the game checks his move from there)
void PutLink(Memory &memory, uint32_t player, const Place &place) {
    for (const uint32_t at : {kActorWorld, kActorLastWorld}) {
        (void)memory.Write32(player + at, std::bit_cast<uint32_t>(place.X));
        (void)memory.Write32(player + at + 4U, std::bit_cast<uint32_t>(place.Y));
        (void)memory.Write32(player + at + 8U, std::bit_cast<uint32_t>(place.Z));
    }
    (void)memory.Write16(player + kActorShapeYaw, static_cast<uint16_t>(place.Yaw));
}

// The object bank (as the field's enemies queue theirs, oot3d_vr_camera.cpp VrFieldEnemies): 2 loaded,
// 1 being read, 0 not there; `loading`: anything in it still being read
int ObjectState(Memory &memory, uint32_t play, int object, bool *loading, uint8_t *count) {
    const uint32_t bank = play + kObjectBank;
    *loading = false;
    *count = 0U;
    if (!memory.Read8(bank, count) || *count == 0U || *count > 19U) return -1;
    int state = 0;
    for (uint32_t i = 0; i < *count; ++i) {
        uint16_t bits = 0U;
        (void)memory.Read16(bank + i * 0x80U + 4U, &bits);
        const int id = static_cast<int16_t>(bits);
        *loading = *loading || id < 0;
        if (id == object) state = 2;
        else if (id == -object && state == 0) state = 1;
    }
    return state;
}

// Asks the bank for an object (the next entry, minus its id, no buffer, no request: Object_UpdateBank
// reads its file over the next frames). true: it is there or on its way
bool WantObject(Memory &memory, uint32_t play, int object, const char *why) {
    bool loading = false;
    uint8_t count = 0U;
    const int state = ObjectState(memory, play, object, &loading, &count);
    if (state > 0) return true;
    if (state < 0 || loading || count >= 19U) return false;   // One at a time, once the rest have loaded
    const uint32_t entry = play + kObjectBank + count * 0x80U;
    (void)memory.Write16(entry + 4U, static_cast<uint16_t>(-object));
    (void)memory.Write32(entry + 0x10U, 0U);
    (void)memory.Write32(entry + 8U, 0U);
    (void)memory.Write8(play + kObjectBank, static_cast<uint8_t>(count + 1U));
    std::fprintf(stderr, "TRIAEVUM_VR trials: object 0x%X queued as the bank's object %u (%s)\n", static_cast<unsigned>(object),
                 static_cast<unsigned>(count), why);
    return true;
}

bool ObjectReady(Memory &memory, uint32_t play, int object) {
    bool loading = false;
    uint8_t count = 0U;
    return ObjectState(memory, play, object, &loading, &count) == 2;
}

// ---- The field: the column and the hole under it ----------------------------------------------------
int gTrialsFile = -1;   // Normal 0..2, Master Quest 3..5. Only valid for the current play session.
bool gOpened = false;   // Keep the entrance open across scene changes within this file.
// Into the hole: the next Dampé's grave is the trials' crypt; the field's return row as the hole left it
bool gToTrials = false;
std::array<uint8_t, kRespawnRowSize> gReturnRow{};
std::atomic<bool> gHoldRooms{false};
struct FieldState {
    uint32_t Player = 0U;
    int Frames = 0;
    bool Hole = false, Launched = false, Failed = false, CollisionOff = false;
    uint32_t BlockActor = 0U, HoleActor = 0U;
} gField;

Place FieldPlace() {
    static const Place place = [] {
        Place out = kFieldPlace;
        // Tests: TRIAEVUM_VR_TRIALS_AT="x,y,z" puts them elsewhere
        if (const char *at = std::getenv("TRIAEVUM_VR_TRIALS_AT"))
            (void)std::sscanf(at, "%f,%f,%f", &out.X, &out.Y, &out.Z);
        return out;
    }();
    return place;
}

// The Cave of Trials turned off (vr.cfg cave_of_trials, each save's own): its column or its hole taken out of the field.
// False while the column is in Link's hands, flies or breaks: UpdateField goes on with it until that is over.
bool CloseField(Oot3dNativeGame::NativeA32Process &process, uint32_t play, uint32_t player) {
    auto &memory = process.Memory();
    const auto present = [&](uint32_t actor, uint16_t id) {
        bool found = false;
        ForActors(memory, play, [&](uint32_t other, uint16_t otherId, uint32_t) { found |= other == actor && otherId == id; });
        return found;
    };
    if (gField.BlockActor != 0U) {
        uint32_t action = 0U;
        if (!present(gField.BlockActor, kColumn) || !memory.Read32(gField.BlockActor + kColumnAction, &action) ||
            action != kColumnIdle || gField.CollisionOff)
            return false;
        Kill(process, gField.BlockActor);
        std::fprintf(stderr, "TRIAEVUM_VR trials: turned off, the column taken away\n");
    }
    if (gField.HoleActor != 0U && present(gField.HoleActor, kGrottoHole)) {
        // Not from under Link: he may be on his way in
        const Place place = FieldPlace();
        float x = 0.0F, z = 0.0F;
        if (ReadXZ(memory, player, &x, &z) && std::hypot(x - place.X, z - place.Z) < 60.0F) return true;
        Kill(process, gField.HoleActor);
        std::fprintf(stderr, "TRIAEVUM_VR trials: turned off, the hole taken away\n");
    }
    gField = {};
    gField.Player = player;
    return true;
}

void UpdateField(Oot3dNativeGame::NativeA32Process &process, uint32_t play, uint32_t player) {
    auto &memory = process.Memory();
    if (player != gField.Player) gField = {}, gField.Player = player, gToTrials = false;
    // Falling into the trials' hole (the grottos' Wolfos room asked for, the return row marked): Dampé's grave instead
    uint16_t next = 0U;
    uint8_t mark = 0U;
    if (!gToTrials && memory.Read16(play + kPlayNextEntrance, &next) && static_cast<int16_t>(next) == kGrottoEntrance &&
        memory.Read8(kReturnData, &mark) && mark == kTrialsMark) {
        (void)memory.Write16(play + kPlayNextEntrance, static_cast<uint16_t>(kGraveEntrance));
        for (uint32_t i = 0; i < kRespawnRowSize; ++i) (void)memory.Read8(kReturnRow + i, &gReturnRow[i]);
        gToTrials = gOpened = true;
        std::fprintf(stderr, "TRIAEVUM_VR trials: into the hole - to Dampé's grave's landing room\n");
        return;
    }
    const bool open = Fast::Vr::CurrentSettings().CaveOfTrials;
    if (!open && CloseField(process, play, player)) return;
    if (++gField.Frames < 30) return;   // The field's own actors first
    const Place place = FieldPlace();
    if (!gOpened) {
        if (gField.Failed) return;
        uint32_t switches = 0U;
        if (!memory.Read32(play + kTemporarySwitches, &switches)) return;
        if (gField.BlockActor == 0U) {
            if (VrModelFactoryBusy(memory)) return;
            // Never put collision around Link, or reuse an already-set switch.
            float x = 0.0F, z = 0.0F;
            if ((switches & kColumnImpact) != 0U ||
                !WantObject(memory, play, kColumnObject, "Trials column") ||
                !ObjectReady(memory, play, kColumnObject) || !ReadXZ(memory, player, &x, &z) ||
                std::hypot(x - place.X, z - place.Z) < 130.0F) return;
            gField.BlockActor = Spawn(process, play, kColumn, place.X, place.Y, place.Z, kColumnYaw, 0, kColumnParams);
            gField.Failed = gField.BlockActor == 0U;
            std::fprintf(stderr, "TRIAEVUM_VR trials: Golden Gauntlets column %08X\n", gField.BlockActor);
            return;
        }
        const uint32_t actor = gField.BlockActor;
        uint16_t id = 0U, params = 0U;
        uint32_t action = 0U;
        const bool alive = memory.Read16(actor, &id) && id == kColumn &&
                           memory.Read16(actor + kActorParams, &params) && params == kColumnParams &&
                           memory.Read32(actor + kColumnAction, &action);
        // The VR hand pose can pull the pillar through Link. Once attached,
        // disable only this actor's solid hull using the same pair as native
        // moving platforms. Restore it on cancellation. Impact uses a floor
        // ray and the actor destructor removes the slot after the shatter.
        constexpr uint32_t held = 0x0010CC88U, idle = kColumnIdle;
        if (alive && (action == held || (action == idle && gField.CollisionOff))) {
            uint32_t owner = 0, bgId = 0, registered = 0;
            uint16_t flags = 0;
            constexpr uint32_t dyna = 0xAE8U;
            if (memory.Read32(actor + 0x124U, &owner) &&
                memory.Read32(actor + 0x1A4U, &bgId) && bgId < 50U &&
                memory.Read32(play + dyna + 4U + bgId * 0x6CU, &registered) && registered == actor &&
                memory.Read16(play + dyna + 0x151CU + 2U * bgId, &flags) && (flags & 3U) == 1U) {
                if (action == held && owner == player && (flags & 4U) == 0U) {
                    Call(process, 0x0036B940U, play, play + dyna, bgId);
                    gField.CollisionOff = true;
                    if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR trials: lifted hull %u detached\n", bgId);
                } else if (action == idle && !owner && gField.CollisionOff) {
                    Call(process, 0x0036D15CU, play, play + dyna, bgId);
                    gField.CollisionOff = false;
                }
            }
        }
        if (alive && action == kColumnFlight && (switches & kColumnImpact) == 0U) gField.Launched = true;
        // Wait for native impact AND actor cleanup (including dynamic collision).
        if ((switches & kColumnImpact) == 0U && alive) return;
        bool present = false;
        ForActors(memory, play, [&](uint32_t other, uint16_t otherId, uint32_t) {
            present |= other == actor && otherId == kColumn;
        });
        if (present) return;
        gField.BlockActor = 0U;
        if (!gField.Launched || (switches & kColumnImpact) == 0U) {
            gField.Failed = true;
            std::fprintf(stderr, "TRIAEVUM_VR trials: column lost before impact, entrance closed\n");
            return;
        }
        gOpened = true;
        std::fprintf(stderr, "TRIAEVUM_VR trials: column shattered, entrance open for this file session\n");
    }
    if (open && !gField.Hole) {
        if (VrModelFactoryBusy(memory)) return;
        // Not under Link: back out of the crypt he comes up out of it - not straight back in
        float x = 0.0F, z = 0.0F;
        if (ReadXZ(memory, player, &x, &z) && std::hypot(x - place.X, z - place.Z) < 60.0F) return;
        // Lifted a little off the floor: the hole's black middle is a flat disc at the actor's own height, drawn on
        // the ground it lies in - level with the field's grass here it loses to it and only the raised rim of soil
        // shows; TRIAEVUM_VR_TRIALS_HOLE_LIFT units
        static const float lift = [] {
            const char* value = std::getenv("TRIAEVUM_VR_TRIALS_HOLE_LIFT");
            return value != nullptr ? static_cast<float>(std::strtod(value, nullptr)) : 2.5F;
        }();
        const uint32_t hole = Spawn(process, play, kGrottoHole, place.X, place.Y + lift, place.Z, place.Yaw, kHoleRotZ, kHoleParams);
        // Fit the drawn rim to the local grass slope (dy/dx -0.051, dy/dz -0.084).
        // Door_Ana resets its visual yaw and roll on init. Leave the world rotation
        // intact as it carries the return direction and grotto destination.
        if (hole != 0U) {
            (void)memory.Write16(hole + 0xBCU, 874U);
            (void)memory.Write16(hole + 0xC0U, static_cast<uint16_t>(-532));
        }
        gField.Hole = hole != 0U;
        gField.HoleActor = hole;
        std::fprintf(stderr, "TRIAEVUM_VR trials: the hole at %.0f %.0f %.0f%s\n", place.X, place.Y, place.Z,
                     hole != 0U ? "" : " - the game made none");
    }
}

// ---- The crypt: Dampé's grave's landing room, its waves ---------------------------------------------

// The expanded Trials are on for every headset. TRIAEVUM_VR_TRIALS_GROUND=0 keeps the five waves.
bool GroundTrials() {
    static const bool enabled = [] {
        const char *v = std::getenv("TRIAEVUM_VR_TRIALS_GROUND");
        return !v || std::strcmp(v, "0") != 0;
    }();
    return enabled;
}

// One optional trap per encounter, separate from the enemy roster.
enum class Hazard { None, Blade, FireFloor, Rock, Jets, Spinner };
struct Trap {
    uint16_t Actor, Params, Object;
    float X, Y, Z;
    int16_t Yaw;
};
constexpr Trap TrapFor(Hazard kind) {
    switch (kind) {
    case Hazard::Blade: return {0x80, 0x210, 0x85, -60, kFloor, -1980, 16384};
    case Hazard::FireFloor: return {0x49, 0xFFF, 1, -218, kFloor, -1930, 0};
    case Hazard::Rock: return {0xB5, 1, 0x92, -190, kFloor + 174, -1940, 0};
    case Hazard::Jets: return {0x45, 0, 0x2C, -235, kFloor, -1960, 8192};
    case Hazard::Spinner: return {0x44, 0xFFFF, 0x2C, 62, kFloor, -2010, 0};
    default: return {};
    }
}

// A separate archive group prevents the fitted soldier from ever serving
// the regular Iron Knuckles later in the run.
constexpr unsigned kGuardGroup = 6;
struct GroundWave {
    const char *Name;
    std::vector<Foe> Foes;
    unsigned Group;
    bool Finale = false;
    Hazard Obstacle = Hazard::None;
};

#ifndef __ANDROID__
bool GroundProbeMode() {
    const char *fake = std::getenv("TRIAEVUM_VR_FAKE"), *hall = std::getenv("TRIAEVUM_VR_TRIALS_TEST_HALL");
    return fake && hall && std::strcmp(fake, "1") == 0 && std::strcmp(hall, "1") == 0;
}

uint16_t GroundProbeActor() {
    static const uint16_t actor = []() -> uint16_t {
        const auto *v = std::getenv("TRIAEVUM_VR_TRIALS_TEST_ENEMY");
        if (!v || !GroundProbeMode()) return 0;
        if (std::strcmp(v, "knight") == 0) return 0x113;
        if (std::strcmp(v, "larva") == 0) return 0x2B;
        if (std::strcmp(v, "floormaster") == 0) return 0x8E;
        if (std::strcmp(v, "stalchild") == 0) return 0x1B0;
        return 0;
    }();
    return actor;
}
#endif

const std::vector<GroundWave> &GroundWaves() {
    const auto build = [](bool masterQuest) {
        std::vector<GroundWave> list;
        const auto one = [](uint16_t actor, uint16_t params, int object, float angle = 0.0F) {
            return Foe{actor, params, object, angle, actor == 0x1AFU};
        };
        const auto pair = [&](const char *name, unsigned group, uint16_t actor, uint16_t params, int object) {
            const float angle = actor == 0x1AFU ? 15.0F : 30.0F;
            list.push_back({name, {one(actor, params, object, -angle), one(actor, params, object, angle)}, group});
        };
        // Use the native fight variants. The object numbers come from each actor's InitVars.
        // En_Firefly shares one archive for all three airborne variants.
        const auto keese = [&](float angle) { return one(0x13, 2, 0x0D, angle); };
        const auto ice = [&](float angle) { return one(0x13, 4, 0x0D, angle); };
        // Withered Babas regrow in place. Use the regular variant so the wave can clear.
        list.push_back({"Deku Babas", {one(0x55, 0, 0x39, -45), one(0x55, 0, 0x39, 45)}, 1});
        list.push_back({"Red Tektite and Keese", {one(0x1B, 0xFFFF, 0x16), keese(55)}, 1});
        list.push_back({"Red and blue Tektites with two Keese",
                        {one(0x1B, 0xFFFF, 0x16, -30), one(0x1B, 0xFFFE, 0x16, 30), keese(65), keese(-65)}, 1});
        list.push_back({"Blue Tektite, Deku Baba and Keese",
                        {one(0x1B, 0xFFFE, 0x16, -50), one(0x55, 0, 0x39, 50), keese(0)}, 1});
        list.push_back({"Two Torch Slugs and two Keese", {one(0x38, 0xFFFF, 0x25), keese(-50), keese(50), one(0x38, 0xFFFF, 0x25, 90)}, 1});
        list.push_back({"Floor Stinger, red Tektite and two Ice Keese",
                        {one(0x3A, 10, 0x26, -35), one(0x1B, 0xFFFF, 0x16, 35), ice(0), ice(85)}, 1});
        list.push_back({"Torch Slug, Floor Stinger, blue Tektite and Keese",
                        {one(0x38, 0xFFFF, 0x25, -50), one(0x3A, 10, 0x26), one(0x1B, 0xFFFE, 0x16, 50), keese(90)}, 1});
        list.push_back({"Two Floor Stingers, Keese and Ice Keese",
                        {one(0x3A, 10, 0x26, -30), one(0x3A, 10, 0x26, 30), keese(75), ice(-75)}, 1});

        list.push_back({"Gohma larva and Baby Dodongo", {one(0x2B, 8, 0x1E, -35), one(0x2F, 0xFFFF, 0x1F, 35)}, 2});
        list.push_back({"Baby Dodongos, Spike and Keese",
                        {one(0x2F, 0xFFFF, 0x1F, -50), one(0xEC, 0, 0xE5), one(0x2F, 0xFFFF, 0x1F, 50), keese(90)}, 2});
        list.push_back({"Dodongo, Baby Dodongo and two Keese",
                        {one(0x12, 0xFFFF, 0x0C, -40), one(0x2F, 0xFFFF, 0x1F, 40), keese(0), keese(-85)}, 2});
        list.push_back({"Freezard, Shell Blade and two Ice Keese",
                        {one(0x121, 0, 0x114, -30), one(0xC5, 0xFFFF, 0xB5, 30), ice(65), ice(-65)}, 2});
        list.push_back({"Spike, Baby Dodongo, Shell Blade and Keese",
                        {one(0xEC, 0, 0xE5, -50), one(0x2F, 0xFFFF, 0x1F), one(0xC5, 0xFFFF, 0xB5, 50), keese(-85)}, 2});
        list.push_back({"Shell Blade, Dodongo and two Keese", {one(0xC5, 0xFFFF, 0xB5, -40), one(0x12, 0xFFFF, 0x0C, 40), keese(-85), keese(85)}, 2});
        // Change banks before the Like Like. Its drops can outlive the fight.
        // Keep the same bank through wave 16, even with the nighttime Stalchild.
        list.push_back({"Like Like, Freezard and Ice Keese", {one(0xDD, 0xFFFF, 0xD4, -35), one(0x121, 0, 0x114, 35), ice(80)}, 3});

        list.push_back({"ReDead and Gibdo with a Stalchild at night", {one(0x90, 0x7F01, 0x98, -45), one(0x90, 0x7FFE, 0x98, 45),
                                      one(0x1B0, 0, 0x184)}, 3});
        // Spawn the ring leader last. Its two siblings are tracked after normal spawns.
        list.push_back({"Freezard, Ice Keese and Floormaster", {one(0x121, 0, 0x114, 75), ice(-85), one(0x8E, 0, 0xB)}, 3});
        list.push_back({"Gibdo, Armos and two Fire Keese",
                        {one(0x90, 0x7FFE, 0x98, -35), one(0x54, 0xFFFF, 0x38, 35), one(0x13, 0, 0x0D), one(0x13, 0, 0x0D, 85)}, 4});
        list.push_back({"Wolfos, Armos and Keese with optional Beamos",
                        {one(0x1AF, 0xFF00, 0x183, -15), one(0x54, 0xFFFF, 0x38, 50), one(0x8A, 0x0501, 0x8B, -50), keese(90)}, 4});
        list.push_back({"ReDead, Wolfos and two Keese", {one(0x90, 0x7F02, 0x98, -40), one(0x1AF, 0xFF00, 0x183, 15), keese(-80), keese(80)}, 4});
        list.push_back({"White Wolfos, Wolfos and two Ice Keese",
                        {one(0x1AF, 0xFF01, 0x183, -15), one(0x1AF, 0xFF00, 0x183, 15), ice(60), ice(-60)}, 4});

        list[3].Obstacle = Hazard::Blade;
        list[6].Obstacle = Hazard::Blade;
        list[10].Obstacle = Hazard::FireFloor;
        list[13].Obstacle = Hazard::FireFloor;
        list[15].Obstacle = Hazard::Rock;
        list[17].Obstacle = Hazard::Jets;
        list[20].Obstacle = Hazard::Spinner;
        // Group 5 uses the native mini-boss theme. Keep the Lizalfos pair together.
        pair("Stalfos", 5, 0x02, 0x0002, 0x32);
        // En_Zf_Init (0x16AB0C..0x16AC94): -3 starts an independent Lizalfos on
        // the ground. 0 uses Dodongo's platform routes, -1 waits above Link, -2 is a Dinolfos.
        pair("Lizalfos", 5, 0x25, 0xFFFD, 0x1B);
        list.push_back({"Dinolfos and Stalfos", {one(0x25, 0xFFFE, 0x1B, -35), one(0x02, 2, 0x32, 35)}, 5});
        list.push_back({"Flare Dancer and two Ice Keese", {one(0x99, 0xFFFF, 0x9E), ice(-80), ice(80)}, 5});
        // Dead Hand leads the wave so its four support hands can be placed.
        list.push_back({"Dead Hand and Keese", {one(0xA4, 0xFFFF, 0xA6), keese(80)}, 5});
        [[maybe_unused]] const auto guard = list.size();
        if (masterQuest) pair("Two possessed Hylian guards", kGuardGroup, 0x113, 0xFF02, 0x106);
        else list.push_back({"Possessed Hylian guard", {one(0x113, 0xFF02, 0x106)}, kGuardGroup});
        const GroundWave darkLink{"Fire Keese and Dark Link", {one(0x13, 0, 0x0D, -85), one(0x33, 0, 0x20)}, 5};
        if (!masterQuest) list.push_back(darkLink);
        list.push_back({"Silver Iron Knuckle and Stalfos", {one(0x113, 0xFF01, 0x106, -40), one(0x02, 2, 0x32, 40)}, 5});
        list.push_back({"Black Iron Knuckle and Dinolfos", {one(0x113, 0xFF02, 0x106, 40), one(0x25, 0xFFFE, 0x1B, -40)}, 5});
        // En_Ik draw 0x14BE70, colour table 0x4D86CC. Entry 3 is white, entry 2 is black.
        pair("Two white Iron Knuckles", 5, 0x113, 0xFF03, 0x106);
        if (masterQuest) list.push_back(darkLink);
        list.back().Finale = true;
#ifndef __ANDROID__
        const auto isOne = [](const char *key) {
            const char *v = std::getenv(key);
            return v && std::strcmp(v, "1") == 0;
        };
        // Explicit PC test hall only, including a real OpenXR session.
        if (GroundProbeMode()) {
            if (GroundProbeActor() == 0x113) return std::vector<GroundWave>{list[guard]};
            if (isOne("TRIAEVUM_VR_TRIALS_TEST_GUARDS"))
                return std::vector<GroundWave>{list[guard-1], list[guard], list[guard+(masterQuest ? 1 : 2)]};
            if (isOne("TRIAEVUM_VR_TRIALS_TEST_HAZARDS"))
                return std::vector<GroundWave>{list[3], list[10], list[15], list[17], list[20], list.back()};
            // Single encounter only. No reward, automatic kills or changes to time.
            switch (GroundProbeActor()) {
            case 0x2B: return std::vector<GroundWave>{{"Gohma larva probe", {one(0x2B, 8, 0x1E)}, 1}};
            case 0x8E: return std::vector<GroundWave>{{"Floormaster probe", {one(0x8E, 0, 0xB)}, 1}};
            case 0x1B0: return std::vector<GroundWave>{{"Stalchild probe", {one(0x1B0, 0, 0x184)}, 1}};
            }
            if (isOne("TRIAEVUM_VR_TRIALS_TEST_FINALE")) return std::vector<GroundWave>{list.back()};
            // Approach tests of the two: neither is in a wave.
            if (isOne("TRIAEVUM_VR_TRIALS_TEST_APPROACH"))
                return std::vector<GroundWave>{{"Club Moblin probe", {one(0x4B, 0x8000, 0x30)}, 1},
                                               {"Gerudo fighter probe", {one(0x197, 0x0A00, 0x169)}, 1}};
        }
#endif
        return list;
    };
    static const auto normal = build(false);
    static const auto master = build(true);
    return VrWorldMirrored() ? master : normal;
}

struct KnightDuel {
    uint32_t Actor = 0;
    unsigned Tick = 0, Steps = 0, Recovery = 0, GuardAge = 0;
    int Flank = 1, Patrol = 1;
    unsigned Charge = 0, ChargeTick = 0, Pattern = 0;
    unsigned Recoil = 0, Blocks = 0;
    bool Parried = false, Straight = false, Lunge = false, Active = false, Finished = false;
    bool ReleaseSound = false, Spent = false;
    float Blend = 0, Extension = 0, Range = 0;
    uint16_t Aim = 0;
    bool Alert = false, Steering = false;
    uint16_t Yaw = 0;
    uint32_t Distance = 0;
    uint8_t Phase = 0, Health = 0;
    bool Deflected = false, Quad = false, Trail = false;
};

struct GroundState {
    std::array<KnightDuel, 2> Knights{};
    enum class Phase { Prepare, Spawn, Fight, Reward, Done, Halted } Step = Phase::Prepare;
    uint8_t Base = 0, Persistent = 0, Count = 0;
    std::array<uint16_t, 19> Slots{};
    unsigned Group = 0, Confirmed = 0, Drop = 0;
    bool MusicActive = false, MusicMissing = false, ThemeLogged = false;
    int NextMusicCheck = 0;
    unsigned DiveFrames = 0;
    uint32_t TrapActor = 0;
    uint16_t TrapId = 0;
    bool TrapPresent = false, Alternate = false;
    Clock::time_point NextTrap{}, TrapEnd{};
    std::vector<uint32_t> Hands;
    unsigned Torches = 0;
    std::vector<Foe> Pending;
    std::vector<std::pair<float, float>> Taken;
    float X = 0, Z = 0, Facing = 0;
    Clock::time_point Quiet{}, NextSpawn{};
    bool Deferred = false;
};

struct CryptState {
    GroundState Ground;
    uint32_t Player = 0U;
    int Frames = 0;
    size_t Wave = 0;            // the next of kWaves to come
    std::vector<std::pair<uint32_t, uint16_t>> Foes;   // the wave's foes spawned here (actor, id)
    uint32_t Ghost = 0U;        // Dampé's ghost, taken away
    std::vector<uint32_t> Fallen;   // actors told of as under the floor
    Clock::time_point Landed{};   // his arrival in the room
    bool Entered = false;
    size_t PutsTold = 0U;
    bool Cleared = false, Rewarded = false, Out = false, TestPut = false;
    Clock::time_point At{};     // the landing, a wave cleared, the reward
    Clock::time_point WaveAt{};
} gCrypt;

// Use the loaded save, independently of which file is selected in the VR settings panel.
// A scene transition can temporarily lose the play state. Only the title or file select
// ends a session, and a direct switch to another slot or quest also starts a fresh one.
bool SyncTrialsFile(Memory &memory, int scene) {
    uint32_t mode = 0U;
    if (!memory.Read32(kSaveContext + 0x14E4U, &mode)) return false;
    int file = -1;
    if (mode == 0U) {
        if (scene < 0) return true;  // Allow ordinary scene cleanup without losing the return row.
        uint32_t slot = 0U;
        uint8_t mq = 0U;
        if (!memory.Read32(kSaveContext + 0x14DCU, &slot) || slot >= 3U ||
            !memory.Read8(kSaveContext + 0x0EU, &mq)) return false;
        file = static_cast<int>(slot) + (mq ? 3 : 0);
    } else if (mode != 1U && mode != 2U) {
        return false;  // Boss Challenge keeps the loaded file.
    }
    if (file != gTrialsFile) {
        gTrialsFile = file;
        gOpened = gToTrials = false;
        gReturnRow = {};
        gField = {};
        gCrypt = {};
        gHoldRooms = false;
    }
    return file >= 0;
}

void Reward(Oot3dNativeGame::NativeA32Process &process, uint32_t play) {
    // An orange (huge) rupee and three hearts in the dais's middle, each with a temporary collectible flag
    // 0x20..0x3F: cleared as the scene loads, so they are there again next time
    struct Drop {
        uint16_t Params;
        float X, Z;
    };
    constexpr std::array<Drop, 4> kDrops{{{0x3F13U, -60.0F, -1860.0F},
                                          {0x3E03U, -110.0F, -1860.0F},
                                          {0x3D03U, -10.0F, -1860.0F},
                                          {0x3C03U, -60.0F, -1800.0F}}};
    int made = 0;
    for (const auto &drop : kDrops)
        made += Spawn(process, play, kItemDrop, drop.X, kFloor + 60.0F, drop.Z, 0, 0, drop.Params) != 0U ? 1 : 0;
    std::fprintf(stderr, "TRIAEVUM_VR trials: all cleared - the reward (%d of %zu drops)\n", made, kDrops.size());
}

// Onto the pad (the game's own exit polygon asked for the graveyard or the windmill): instead the field's
// return row - put back as the hole left it -, the next scene placing Link by it (flag 2) with a white
// fade, as a grotto's way out does (Player's exit 0x7FFF)
bool LeaveByPad(Memory &memory, uint32_t play) {
    uint16_t next = 0U;
    if (!memory.Read16(play + kPlayNextEntrance, &next) ||
        std::find(kGraveExits.begin(), kGraveExits.end(), static_cast<int16_t>(next)) == kGraveExits.end())
        return false;
    for (uint32_t i = 0; i < kRespawnRowSize; ++i) (void)memory.Write8(kReturnRow + i, gReturnRow[i]);
    uint16_t entrance = 0U;
    std::memcpy(&entrance, &gReturnRow[kRespawnEntrance], sizeof(entrance));
    (void)memory.Write32(kRespawnFlag, 2U);
    (void)memory.Write16(play + kPlayNextEntrance, entrance);
    (void)memory.Write8(play + kPlayTransitionType, kTransitionWhite);
    (void)memory.Write8(kSaveNextTransition, kTransitionWhite);
    std::fprintf(stderr, "TRIAEVUM_VR trials: onto the pad (exit 0x%04X) - back up to the field (entrance 0x%04X)\n", next,
                 entrance);
    return true;
}

struct GuardSource {
    std::filesystem::path RomFs;
    uint64_t Offset = 0, Size = 0;
} gGuardSource;

// Only fit the freshly requested Trials slot, before either guard has created
// model handles. Both actors share geometry but own separate combat state.
bool InstallKnight(Memory &m, uint32_t play, const GroundState &s) {
    constexpr uint32_t size = 110848, modelOffset = 1944;
    if (s.Count <= s.Base || s.Slots[s.Count-1] != 0x106 ||
        std::find(s.Slots.begin(),s.Slots.begin()+s.Count-1,0x106) != s.Slots.begin()+s.Count-1) return false;
    const uint32_t entry = play + kObjectBank + 4U + (s.Count-1) * 0x80U;
    uint32_t zar = 0, magic = 0;
    if (!m.Read32(entry + 4, &zar) || !zar || !m.Read32(zar, &magic)) return false;
    std::fprintf(stderr, "TRIAEVUM_VR knight: archive %08X tag %08X\n", zar, magic);
    const auto matches = [&](uint32_t at, uint32_t expected) {
        uint32_t word = 0;
        return m.Read32(zar + at, &word) && word == expected;
    };
    if (magic != 0x0152415A || !matches(4, 0xDE0D8) || !matches(0x100, size) ||
        !matches(0x6FC, modelOffset) || !matches(modelOffset, 0x20626D63) ||
        !matches(modelOffset + 4, size) || !matches(modelOffset + 16, 0x6E6F7269)) return false;
    const auto archive = Oot3dNativeGame::ReadOot3dRomFsFile(gGuardSource.RomFs, gGuardSource.Offset,
                                                             gGuardSource.Size, "actor", "zelda_sd.zar");
    constexpr size_t soldier = 396, length = 40448;
    if (archive.size() < soldier + length) return false;
    std::vector<uint32_t> model(size/4);
    for (uint32_t i = 0; i < model.size(); ++i)
        if (!m.Read32(zar + modelOffset + i*4, &model[i])) return false;
    if (!TrialGuard::Fit(TrialGuard::Bytes(archive).subspan(soldier,length),
                         {reinterpret_cast<uint8_t *>(model.data()), size})) return false;
    for (uint32_t i = 0; i < model.size(); ++i)
        if (!m.Write32(zar + modelOffset + i * 4, model[i])) return false;
    std::fprintf(stderr, "TRIAEVUM_VR knight: fitted guard to En_Ik\n");
    return true;
}

#ifndef __ANDROID__
void TraceGroundProbe(Memory &m, uint32_t play, uint32_t actor) {
    uint32_t offset = 0;
    switch (GroundProbeActor()) {
    case 0x2B: offset = 0x708; break;
    case 0x8E: offset = 0x7D8; break;
    case 0x1B0: offset = 0xDF4; break;
    default: return;
    }
    uint32_t action = 0, update = 0, night = 0, y = 0;
    uint16_t id = 0, params = 0, hp = 0, next = 0;
    float x = 0, z = 0;
    if (!m.Read16(actor, &id) || !m.Read16(actor + kActorParams, &params) ||
        !m.Read32(actor + 0x13CU, &update) || !m.Read32(actor + offset, &action) ||
        !ReadXZ(m, actor, &x, &z) || !m.Read32(actor + kActorWorld + 4U, &y) ||
        !m.Read16(kSaveContext + 0x44U, &hp) || !m.Read32(kSaveContext + 0x10U, &night) ||
        !m.Read16(play + kPlayNextEntrance, &next)) return;
    std::fprintf(stderr, "TRIAEVUM_VR trials: probe frame %d ptr %08X id %03X:%04X xyz %.0f %.0f %.0f "
                         "update %08X action %08X LinkHP %u night %u next %04X\n",
                 gCrypt.Frames, actor, unsigned(id), unsigned(params), x, std::bit_cast<float>(y), z,
                 update, action, unsigned(hp), night, unsigned(next));
}

#endif

// Native Init at 0x22A4C4 creates two hidden 0x10 siblings. All three can take
// part in the split or recombination. Verify their ring before accepting them.
bool TrackFloormasterRing(Memory &m, uint32_t mainActor) {
    uint32_t a = 0, b = 0;
    if (!m.Read32(mainActor + 0x124U, &a) || !m.Read32(mainActor + 0x128U, &b) ||
        !a || !b || a == b || a == mainActor || b == mainActor) return false;
    for (const auto addr : {a, b}) {
        uint16_t id = 0, params = 0;
        uint32_t parent = 0, child = 0;
        if (!m.Read16(addr, &id) || id != 0x8E || !m.Read16(addr + kActorParams, &params) || params != 0x10 ||
            !m.Read32(addr + 0x124U, &parent) || parent != (addr == a ? b : mainActor) ||
            !m.Read32(addr + 0x128U, &child) || child != (addr == a ? mainActor : a)) return false;
    }
    gCrypt.Foes.emplace_back(a, 0x8E);
    gCrypt.Foes.emplace_back(b, 0x8E);
    return true;
}

// Only called for live list entries matching a foe spawned by this Trials run.
void UpdateTrialFoe(Memory &memory, uint32_t actor, uint16_t id) {
    if (id == 0x25 && gRoomChanged.load(std::memory_order_relaxed)) {
        // Both Lizalfos and Dinolfos can hop backwards into the exit passage.
        // Keep lateral and vertical movement intact, including during a jump.
        uint32_t z = 0;
        if (memory.Read32(actor + kActorWorld + 8U, &z) && std::bit_cast<float>(z) > kArenaSouth) {
            for (const uint32_t at : {kActorWorld, kActorLastWorld})
                (void)memory.Write32(actor + at + 8U, std::bit_cast<uint32_t>(kArenaSouth));
        }
    } else if (id == 0x90) {
        // En_Rd sets a 450-tick corpse timer on the fatal hit. The death action
        // waits for the fall to finish before counting it down, then releases
        // mourners, fades and removes the actor. Skip only the idle wait.
        uint32_t action = 0;
        uint16_t ticks = 0;
        if (memory.Read32(actor + 0x950U, &action) && action == 0x0024D5DCU &&
            memory.Read16(actor + 0x954U, &ticks) && ticks > 0 && ticks <= 450)
            (void)memory.Write16(actor + 0x954U, 0U);
    }
}

struct DuelActors {
    uint32_t DarkLink = 0, Keese = 0;
};

// A nonfatal hit sends En_Torch2 underground. Its native return (0x1E2F1C)
// requires a positive timer and a depth over 160 below the floor. If collision
// snaps it back up or the timer expires, it can stay in action 3 indefinitely.
// Restore those prerequisites only after a stalled dive. The game handles
// resurfacing, targetability and combat. Never infer defeat from invisibility.
void RecoverTrialDive(Memory &memory, uint32_t actor) {
    auto &frames = gCrypt.Ground.DiveFrames;
    uint8_t action = 0, health = 0;
    if (!actor || !gRoomChanged.load(std::memory_order_relaxed) ||
        !memory.Read8(actor + 0x2A9DU, &action) || action != 3 ||
        !memory.Read8(actor + 0xB7U, &health) || !health) {
        frames = 0;
        return;
    }
    if (++frames < 180) return;
    frames = 0;
    std::fprintf(stderr, "TRIAEVUM_VR trials: recovering a stalled Dark Link dive (%u HP)\n", unsigned(health));
    (void)memory.Write32(actor + 0x84U, std::bit_cast<uint32_t>(kFloor));
    for (const uint32_t at : {kActorWorld, kActorLastWorld})
        (void)memory.Write32(actor + at + 4U, std::bit_cast<uint32_t>(kFloor - 170.0F));
    (void)memory.Write8(actor + 0x2488U, 10U);
}

// Retire only the suffix this run requested. Actor_Spawn writes the slot at +0x1E,
// including for drops and children. Check all twelve lists, including dying actors.
bool GroundActors(Memory &memory, uint32_t play, size_t &alive, bool &usingSuffix, DuelActors *duel = nullptr) {
    auto &s = gCrypt.Ground;
    alive = 0;
    usingSuffix = false;
    s.TrapPresent = false;
    for (uint32_t category = 0; category < 12; ++category) {
        const uint32_t list = play + kActorLists + category * 8U;
        uint32_t actor = 0;
        if (!memory.Read32(list + 4U, &actor)) return false;
        for (unsigned guard = 0; actor != 0U; ++guard) {
            uint16_t id = 0;
            uint8_t slot = 0;
            uint32_t next = 0;
            if (guard >= 256 || !memory.Read16(actor, &id) || !memory.Read8(actor + 0x1EU, &slot) ||
                !memory.Read32(actor + kActorNext, &next)) return false;
            if (actor == s.TrapActor && id == s.TrapId) s.TrapPresent = true;
            // Unassigned slots (including -1) cannot pin a Trials archive.
            if (slot >= s.Base && slot < s.Count) {
                usingSuffix = true;
                if (s.Step == GroundState::Phase::Prepare && gCrypt.Frames % 150 == 0)
                    std::fprintf(stderr, "TRIAEVUM_VR trials: waiting on actor 0x%03X category %u slot %u at %08X\n",
                                 unsigned(id), unsigned(category), unsigned(slot), actor);
            }
            for (const auto &foe : gCrypt.Foes)
                if (foe.first == actor && foe.second == id) {
                    if (duel && id == 0x33) duel->DarkLink = actor;
                    if (duel && id == 0x13) duel->Keese = actor;
                    UpdateTrialFoe(memory, actor, id);
                    ++alive;
#ifndef __ANDROID__
                    if (Trace() && GroundProbeActor() && (s.Confirmed < 3 || gCrypt.Frames % 10 == 0))
                        TraceGroundProbe(memory, play, actor);
#endif
                    if (Trace() && gCrypt.Frames % 30 == 0) {
                        float x = 0, z = 0;
                        if (ReadXZ(memory, actor, &x, &z))
                            std::fprintf(stderr, "TRIAEVUM_VR trials: ground frame %d wave %zu actor 0x%03X at %.0f %.0f\n",
                                         gCrypt.Frames, gCrypt.Wave + 1, unsigned(id), x, z);
                    }
                }
            actor = next;
        }
    }
    return true;
}

void HaltGround(const char *why) {
    gCrypt.Ground.Step = GroundState::Phase::Halted;
    std::fprintf(stderr, "TRIAEVUM_VR trials: ground wave %zu stopped (%s), exit pad still available\n", gCrypt.Wave + 1, why);
}

// EU room object-list command 0x003A7558. Keep the scene and original room objects.
// A zero sentinel after the retained IDs triggers native suffix retirement at 0x3A75C4.
// Native Play_Main then releases the archives from its deferred queue. Never merely
// lower the count, or operate on a slot whose archive is still loading.
void RetireGroundGroup(Oot3dNativeGame::NativeA32Process &process, uint32_t play) {
    auto &s = gCrypt.Ground;
    auto &memory = process.Memory();
    uint16_t queued = 0;
    if (!memory.Read16(play + 0x43DCU, &queued) || queued != 0) {
        if (gCrypt.Frames % 150 == 0)
            std::fprintf(stderr, "TRIAEVUM_VR trials: waiting on native release, count %u\n", unsigned(queued));
        return;
    }
    auto state = process.PrimaryThreadState();
    const uint32_t cmd = (state.r[13] - 0x100U) & ~7U;
    const uint32_t kept = s.Base - s.Persistent;
    if (!memory.Write32(cmd, 0x0BU | (kept << 8)) || !memory.Write32(cmd + 4U, 8U)) return HaltGround("command");
    for (uint32_t i = 0; i < kept; ++i)
        if (!memory.Write16(cmd + 8U + i * 2U, s.Slots[s.Persistent + i])) return HaltGround("object list");
    if (!memory.Write16(cmd + 8U + kept * 2U, 0U)) return HaltGround("sentinel");
    state.r[13] = cmd;
    state.r[0] = cmd;
    state.r[1] = play;
    state.r[2] = cmd;
    std::string error;
    uint8_t count = 0;
    if (!process.InvokeFunctionWithState(0x003A7558U, state, 0x60000000U, &error) || state.r[0] != 1U ||
        !memory.Read8(play + kObjectBank, &count) || count != s.Base) return HaltGround("native object list");
    std::fprintf(stderr, "TRIAEVUM_VR trials: group %u retired, %u room slots kept\n", s.Group, unsigned(s.Base));
    s.Count = s.Base;
    s.Group = 0;
    s.Deferred = false;
}

// At most one new object requested in an update. Before any unload, validate the
// entire resident list against what the room and this run actually placed there.
bool PrepareGround(Oot3dNativeGame::NativeA32Process &process, uint32_t play, const GroundWave &wave, Clock::time_point now) {
    auto &m = process.Memory();
    auto &s = gCrypt.Ground;
    uint8_t count = 0, persistent = 0, room = 0, phase = 0;
    const uint32_t bank = play + kObjectBank;
    if (!m.Read8(play + kPlayRoom, &room) || room != 0 || !m.Read8(play + 0x101U, &phase) || phase != 2U ||
        !m.Read8(bank, &count) || !m.Read8(bank + 1U, &persistent) || count == 0 || count > s.Slots.size() ||
        persistent > count) return false;
    if (s.Base && (persistent != s.Persistent || count != s.Count)) {
        HaltGround("bank size changed");
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t entry = bank + 4U + i * 0x80U;
        uint16_t id = 0;
        uint32_t request = 0;
        if (!m.Read16(entry, &id) || static_cast<int16_t>(id) <= 0 ||
            !m.Read32(entry + 0xCU, &request) || request != 0U) return false;
        if (s.Base && s.Slots[i] != id) {
            HaltGround("bank contents changed");
            return false;
        }
        s.Slots[i] = id;
    }
    // Keep the two real, always-lit wooden Obj_Syokudai (like the dungeon
    // torches) and their archive in the room prefix across all groups.
    // En_Firefly looks up this actor, not just the flame effect.
    constexpr std::array<float, 2> torchX{-245.0F, 125.0F};
    if (s.Torches < torchX.size()) {
        if (!ObjectReady(m, play, 0xA4)) {
            if (count >= s.Slots.size()) HaltGround("no torch slot");
            else WantObject(m, play, 0xA4, "corner torches");
            return false;
        }
        if (!Spawn(process, play, 0x5E, torchX[s.Torches], kFloor, -2170.0F, 0, 0, 0x2400))
            HaltGround("corner torch spawn");
        else
            ++s.Torches;
        return false;
    }
    if (!s.Base) {
        s.Persistent = persistent;
        s.Base = s.Count = count;
        std::fprintf(stderr, "TRIAEVUM_VR trials: retained bank including torches %u slots, %u persistent\n", unsigned(count), unsigned(persistent));
    }
    if (s.Group && (s.Group != wave.Group || s.Deferred) && count > s.Base) {
        size_t alive = 0;
        bool inUse = false;
        if (!GroundActors(m, play, alive, inUse) || alive) {
            s.Quiet = {};
            return false;
        }
        if (!inUse) {
            if (s.Quiet == Clock::time_point{}) s.Quiet = now;
            if (now - s.Quiet >= std::chrono::seconds(1)) RetireGroundGroup(process, play);
            return false;
        }
        // A fitted object must be unloaded before any stock En_Ik can request it.
        if (s.Group == kGuardGroup) return false;
        // A lingering child or pickup may still own an archive. If the next
        // encounter fits alongside it, defer retirement to the next intermission.
        // Never evict an actor's data or start loading a wave that cannot fit.
        s.Quiet = {};
        auto slots = s.Slots;
        size_t needed = count;
        for (const auto &foe : wave.Foes) {
            if (std::find(slots.begin(), slots.begin() + needed, foe.Object) != slots.begin() + needed) continue;
            if (needed == slots.size()) return false;
            slots[needed++] = static_cast<uint16_t>(foe.Object);
        }
        if (!s.Deferred)
            std::fprintf(stderr, "TRIAEVUM_VR trials: retaining live archives into wave %zu\n", gCrypt.Wave + 1);
        s.Deferred = true;
    }
    s.Group = wave.Group;
    s.Quiet = {};
    for (const auto &foe : wave.Foes) {
        if (ObjectReady(m, play, foe.Object)) continue;
        if (count >= s.Slots.size()) {
            HaltGround("no free slot");
            return false;
        }
        if (WantObject(m, play, foe.Object, wave.Name)) {
            s.Slots[count] = static_cast<uint16_t>(foe.Object);
            ++s.Count;
        }
        return false;
    }
    // Leave the last slot free. Lingering actors take precedence.
    const auto trap = TrapFor(wave.Obstacle);
    if (trap.Object && !s.Deferred && count + 1U < s.Slots.size() &&
        !ObjectReady(m, play, trap.Object) && WantObject(m, play, trap.Object, wave.Name)) {
        s.Slots[count] = trap.Object;
        ++s.Count;
        return false;
    }
    return true;
}

// One native call per update. GroundActors protects the archive while the
// trap unlinks. Its children cannot hold the enemy count above zero.
bool UpdateTrap(Oot3dNativeGame::NativeA32Process &process, uint32_t play, uint32_t player,
                Hazard kind, bool fighting, Clock::time_point now) {
    auto &s = gCrypt.Ground;
    auto &m = process.Memory();
    if (kind == Hazard::None || !gRoomChanged.load()) return false;
    if (s.TrapPresent) {
        if (fighting && now < s.TrapEnd) return false;
        uint32_t update = 0;
        if (!m.Read32(s.TrapActor + 0x13CU, &update) || !update) return false;
        Kill(process, s.TrapActor);
        s.TrapActor = 0;
        std::fprintf(stderr, "TRIAEVUM_VR trials: trap %03X retired\n", unsigned(s.TrapId));
        return true;
    }
    s.TrapActor = 0;
    if (!fighting || now < s.NextTrap) return false;
    const auto trap = TrapFor(kind);
    if (!ObjectReady(m, play, trap.Object)) return false;
    const auto pc = process.PrimaryThreadState().r[15];
    if (pc == 0x004221CCU || pc == 0x004221C8U) return false;
    float x = 0, z = 0;
    const float tx = s.Alternate ? -120.0F - trap.X : trap.X;
    if (!ReadXZ(m, player, &x, &z) || z >= kArenaSouth || std::hypot(x - tx, z - trap.Z) < 145.0F)
        return false;
    s.TrapActor = Spawn(process, play, trap.Actor, tx, trap.Y, trap.Z, trap.Yaw, 0, trap.Params);
    s.TrapId = trap.Actor;
    const bool periodic = kind == Hazard::FireFloor || kind == Hazard::Rock;
    s.NextTrap = periodic && s.TrapActor ? now + std::chrono::seconds(7) : Clock::time_point::max();
    s.TrapEnd = periodic ? now + std::chrono::seconds(4) : Clock::time_point::max();
    s.Alternate = !s.Alternate;
    std::fprintf(stderr, "TRIAEVUM_VR trials: trap %03X at %.0f %.0f actor %08X\n",
                 unsigned(trap.Actor), tx, trap.Z, s.TrapActor);
    return true;
}

// Only the expanded Trials' room reaches this code. Player zero is a pointer, not
// the sequence itself. Leave fanfares and unrelated scene music alone.
bool TrialsMusic(Oot3dNativeGame::NativeA32Process &process, uint32_t play, bool fighting) {
    constexpr uint32_t cave = 0x01000586U, boss = 0x010005A5U;
    auto &s = gCrypt.Ground;
    if ((s.Group != 5 && s.Group != kGuardGroup) || (!fighting && !s.MusicActive)) return false;
    if (fighting && s.MusicActive && gCrypt.Frames < s.NextMusicCheck) return false;
    const bool first = !s.MusicActive;
    s.MusicActive = fighting;
    s.NextMusicCheck = gCrypt.Frames + 15;
    auto &m = process.Memory();
    uint32_t player = 0, current = 0, saved = 0;
    if (!m.Read32(0x005AF450U, &player) || !player || !m.Read32(player + 0x9CU, &current) ||
        !m.Read32(0x0054ACB8U, &saved)) return false;
    // Some actors start or restore this themselves. Use the matched native
    // pair so the mini-boss player flag follows the music on early exits too.
    // An Iron Knuckle may restore the cave before its partner's removal has
    // finished. Require two consecutive cave readings before restarting, but
    // play immediately on first appearance.
    const bool missing = fighting && current == cave && saved == 0xFFFFFFFFU;
    const bool start = missing && (first || s.MusicMissing);
    s.MusicMissing = missing && !start;
    const bool restore = !fighting && current == boss && saved == cave;
    if (first) s.ThemeLogged = false;
    if (fighting && !s.ThemeLogged && current == boss) {
        s.ThemeLogged = true;
        std::fprintf(stderr, "TRIAEVUM_VR trials: mini-boss theme active in wave %zu\n", gCrypt.Wave + 1);
    }
    if (first || !fighting || start)
        std::fprintf(stderr, "TRIAEVUM_VR trials: music wave %zu %s current %08X saved %08X\n",
                     gCrypt.Wave + 1, start ? "start" : restore ? "restore" : fighting ? "observed" : "end",
                     current, saved);
    if (!start && !restore) return false;
    Call(process, start ? 0x0034F724U : 0x00373D0CU, play, 0U, 0U);
    return true; // Keep the chime, spawns and test removals on separate frames.
}

void UpdateGround(Oot3dNativeGame::NativeA32Process &process, uint32_t play, uint32_t player, Clock::time_point now) {
    auto &memory = process.Memory();
    auto &s = gCrypt.Ground;
    using Phase = GroundState::Phase;
    const auto &waves = GroundWaves();
    if (s.Step == Phase::Fight) {
        for (auto &knight : s.Knights) if (knight.ReleaseSound) {
            knight.ReleaseSound = false;
            TrialSound(process, 0x01000399);
            break;
        }
    }
    if (s.Step == Phase::Halted) {
        TrialsMusic(process, play, false);
        return;
    }
    if (s.Step == Phase::Done) {
#ifndef __ANDROID__
        static const float testExit = [] {
            const auto *v = std::getenv("TRIAEVUM_VR_TRIALS_TEST_EXIT");
            return v && GroundProbeMode() ? std::strtof(v, nullptr) : 0.0F;
        }();
        if (testExit > 0.0F && !gCrypt.TestPut && std::chrono::duration<float>(now - gCrypt.At).count() > testExit) {
            gCrypt.TestPut = true;
            PutLink(memory, player, Place{kPad.X, kPad.Y + 10.0F, kPad.Z, static_cast<int16_t>(0x8000)});
        }
#endif
        return;
    }
    if (s.Step == Phase::Reward) {
        // Native item drop 0x13 gives item 0x88 (200 rupees). Separate temporary
        // collectible flags, one drop per frame, the normal wallet cap applies.
        const uint16_t params = s.Drop == 0 ? 0x3F13U : 0x3E13U;
        if (!Spawn(process, play, kItemDrop, s.Drop == 0 ? -100.0F : -20.0F, kFloor + 60.0F, -1860.0F, 0, 0, params))
            return HaltGround("reward drop failed");
        if (++s.Drop == 2) {
            std::fprintf(stderr, "TRIAEVUM_VR trials: all cleared - two gold rupees\n");
            s.Step = Phase::Done;
            gCrypt.At = now;
        }
        return;
    }
    const auto &wave = waves[gCrypt.Wave];
    if (s.Step == Phase::Prepare) {
        if (now - gCrypt.At > std::chrono::seconds(60)) return HaltGround("objects not ready or still in use");
        // The room itself is still installing its object list during the landing.
        if (!s.Base && now - gCrypt.At < std::chrono::seconds(3)) return;
        if (!PrepareGround(process, play, wave, now) || now - gCrypt.At < std::chrono::seconds(3)) return;
        uint16_t yaw = 0;
        if (!ReadXZ(memory, player, &s.X, &s.Z) || !memory.Read16(player + kActorShapeYaw, &yaw)) return;
        s.Facing = static_cast<float>(static_cast<int16_t>(yaw)) * 3.14159265F / 32768.0F;
        s.Pending = wave.Foes;
        // A Beamos needs explosives. Keep the Armos encounter without it.
        uint8_t item = 0, ammo = 0;
        if (!memory.Read8(kSaveContext + 0x8CU + 2U, &item) || item != 2U ||
            !memory.Read8(kSaveContext + 0xA6U + 2U, &ammo) || ammo == 0U || ammo > 99U)
            std::erase_if(s.Pending, [](const Foe &foe) { return foe.Actor == 0x8AU; });
        // En_Skb retreats during the day. Use the actual game clock.
        uint32_t night = 0;
        if (!memory.Read32(kSaveContext + 0x10U, &night) || !night)
            std::erase_if(s.Pending, [](const Foe &foe) { return foe.Actor == 0x1B0; });
        s.TrapActor = 0;
        s.Alternate = false;
        s.Taken.clear();
        const auto trap = TrapFor(wave.Obstacle);
        if (trap.Actor) s.Taken.emplace_back(trap.X, trap.Z);
        s.Hands.clear();
        s.Confirmed = 0;
        s.Step = Phase::Spawn;
    }
    if (s.Step == Phase::Spawn) {
        // A model upload can yield in the native wait loop even before the
        // factory publishes its context. Resume that work before spawning.
        const auto pc = process.PrimaryThreadState().r[15];
        if (pc == 0x004221CCU || pc == 0x004221C8U) return;
        if (now < s.NextSpawn) return;
        const auto &foe = s.Pending[gCrypt.Foes.size()];
        // Dead Hand relocates up to 300 units from its home at initialization.
        if (foe.Actor == 0xA4) s.Taken.emplace_back(-60.0F, -1860.0F);
        const auto place =
#ifndef __ANDROID__
                           GroundProbeActor() == 0x113 && foe.Actor == 0x113 && !VrWorldMirrored() ? Place{-190, kFloor, -1940, 0x4000} :
#endif
                           foe.Actor == 0xA4 ? Place{-60, kFloor, -1860, 0} :
                           gRoomChanged.load() ? ArenaPlace(s.X, s.Z, s.Facing, foe, s.Taken) :
                           FoePlace(s.X, s.Z, s.Facing, foe.Angle, foe.Lurks, &s.Taken);
        uint32_t clear = 0;
        uint8_t room = 0;
        if (!memory.Read8(play + kPlayRoom, &room) || room != 0 || !memory.Read32(play + kPlayClearFlags, &clear) ||
            !ObjectReady(memory, play, foe.Object)) return HaltGround("room changed");
        if (wave.Group == kGuardGroup && gCrypt.Foes.empty() && !InstallKnight(memory, play, s))
            return HaltGround("possessed guard model");
        if ((clear & 1U) && !memory.Write32(play + kPlayClearFlags, clear & ~1U)) return HaltGround("room flags");
        float height = foe.Actor == 0x13 ? kFloor + 105.0F : kFloor;
        uint16_t liveId = foe.Actor;
        if (foe.Actor == 0x2B) {
            // 0x02B:0008 is a hanging egg. The 02B profile at 0x525F24 writes 028
            // to this specific actor. Never search the room for other 028 actors.
            height += 110.0F;
            liveId = 0x28;
        }
        const uint32_t actor = Spawn(process, play, foe.Actor, place.X, height, place.Z, place.Yaw, 0, foe.Params);
        if ((clear & 1U) && !memory.Write32(play + kPlayClearFlags, clear)) return HaltGround("restore flags");
        if (!actor) return HaltGround("spawn failed");
        // Give the game an update to initialise the model between foes.
        s.NextSpawn = now + std::chrono::milliseconds(70);
        gCrypt.Foes.emplace_back(actor, liveId);
        if (wave.Group == kGuardGroup) {
            auto &guard = s.Knights[gCrypt.Foes.size()-1];
            guard.Actor = actor;
            guard.Flank = gCrypt.Foes.size() == 1 ? 1 : -1;
            // Both sentries meet the player immediately in the paired fight.
            guard.Alert = wave.Foes.size() == 2;
        }
        std::fprintf(stderr, "TRIAEVUM_VR trials: ground %zu/%zu %s, 0x%03X:%04X at %.0f %.0f (%zu/%zu)\n",
                     gCrypt.Wave + 1, waves.size(), wave.Name, unsigned(foe.Actor), unsigned(foe.Params),
                     place.X, place.Z, gCrypt.Foes.size(), s.Pending.size());
        if (gCrypt.Foes.size() == s.Pending.size()) {
#ifndef __ANDROID__
            if (Trace() && GroundProbeActor()) TraceGroundProbe(memory, play, actor);
#endif
            if (foe.Actor == 0x8E && !TrackFloormasterRing(memory, actor))
                return HaltGround("Floormaster sibling links");
            s.Step = Phase::Fight;
            gCrypt.WaveAt = now;
            s.NextTrap = now + std::chrono::seconds(2);
        }
        return;
    }
    size_t alive = 0;
    bool usingSuffix = false;
    DuelActors duel;
    const bool darkLinkDuel = s.Pending.size() == 2 && s.Pending[0].Actor == 0x13 && s.Pending[1].Actor == 0x33;
    if (!GroundActors(memory, play, alive, usingSuffix, darkLinkDuel ? &duel : nullptr)) return;
    if (darkLinkDuel && s.Confirmed >= 3) RecoverTrialDive(memory, duel.DarkLink);
    // The Fire Keese is support for the duel. Wait for activation and native
    // removal of Dark Link (his ordinary dive is not a win). Retire only the
    // bat matched by address and ID in this scan. Wait for unlink before the
    // normal music, chime and reward or next-wave path.
    if (s.Confirmed >= 3 && !duel.DarkLink && duel.Keese) {
        uint32_t update = 0;
        if (memory.Read32(duel.Keese + 0x13CU, &update) && update) {
            std::fprintf(stderr, "TRIAEVUM_VR trials: Dark Link gone, retiring his Fire Keese\n");
            Kill(process, duel.Keese);
        }
        return;
    }
    if (s.Confirmed >= 3 && UpdateTrap(process, play, player, wave.Obstacle, alive != 0, now)) return;
    if (TrialsMusic(process, play, alive != 0)) return;
    // The Well places four separate hands around the boss. They wake the
    // buried parent and retreat when it dies. Track the boss and Keese, not these hands.
    if (s.Pending.front().Actor == 0xA4 && alive && s.Hands.size() < 4) {
        constexpr std::array<std::pair<float, float>, 4> sites{{
            {-217, -2013}, {-217, -1700}, {96, -2017}, {96, -1703}}};
        const auto [x, z] = sites[s.Hands.size()];
        const auto hand = Spawn(process, play, 0xA5, x, kFloor, z, -16384, 0, 0xFFFF);
        if (!hand) return HaltGround("Dead Hand support");
        s.Hands.push_back(hand);
        if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR trials: Dead Hand support %zu at %.0f %.0f\n", s.Hands.size(), x, z);
        return;
    }
    // Never count a failed spawn or immediate self-removal as a win. Only the
    // original actors decide victory, not Dead Hand's hands or other effects.
    if (s.Confirmed < 3) {
        if (alive != gCrypt.Foes.size()) return HaltGround("actor vanished during activation");
        ++s.Confirmed;
        return;
    }
    if (alive) {
#ifndef __ANDROID__
        static const float testClear = [] {
            const auto *v = std::getenv("TRIAEVUM_VR_TRIALS_TEST_CLEAR");
            return v && GroundProbeMode() && !GroundProbeActor() ? std::strtof(v, nullptr) : 0.0F;
        }();
        if (testClear > 0.0F && std::chrono::duration<float>(now - gCrypt.WaveAt).count() >= testClear) {
            uint32_t victim = 0;
            ForActors(memory, play, [&](uint32_t actor, uint16_t id, uint32_t) {
                uint32_t update = 0;
                for (const auto &foe : gCrypt.Foes)
                    if (actor == foe.first && id == foe.second && memory.Read32(actor + 0x13CU, &update) && update)
                        victim = actor;
            });
            if (!s.Hands.empty()) {
                ForActors(memory, play, [&](uint32_t actor, uint16_t id, uint32_t) {
                    uint32_t update = 0;
                    if (id == 0xA5 && std::find(s.Hands.begin(), s.Hands.end(), actor) != s.Hands.end() &&
                        memory.Read32(actor + 0x13CU, &update) && update) victim = actor;
                });
            }
            if (victim) Kill(process, victim);
        }
#endif
        return;
    }
    s.Knights = {};
    gCrypt.Foes.clear();
    gCrypt.At = now;
    ++gCrypt.Wave;
    TrialSound(process, kCorrectChime);
    std::fprintf(stderr, "TRIAEVUM_VR trials: ground wave %zu of %zu cleared\n", gCrypt.Wave, waves.size());
    if (gCrypt.Wave < waves.size()) s.Step = Phase::Prepare;
    else if (wave.Finale) s.Step = Phase::Reward;
    else s.Step = Phase::Done;   // Standalone approach tests have no reward
}

void UpdateCrypt(Oot3dNativeGame::NativeA32Process &process, uint32_t play, uint32_t player) {
    auto &memory = process.Memory();
    if (player != gCrypt.Player) {
        gCrypt = {}, gCrypt.Player = player, gCrypt.At = gCrypt.Landed = Clock::now();
        std::fprintf(stderr, "TRIAEVUM_VR trials: in Dampé's grave's landing room - %zu waves\n",
                     GroundTrials() ? GroundWaves().size() : kWaves.size());
    }
    ++gCrypt.Frames;
    const auto now = Clock::now();
    if (gCrypt.Out) return;
    // Its pad: back up through the hole, any time (as a grotto's)
    if (LeaveByPad(memory, play)) {
        TrialsMusic(process, play, false);
        gCrypt.Out = true;
        return;
    }
    // Tests: TRIAEVUM_VR_TRIALS_TEST_PUT="<x>,<y>,<z>,<yaw degrees>@<seconds>;...": Link put there that long after
    // he landed (held there a third of a second)
    static const std::vector<std::pair<Place, float>> puts = [] {
        std::vector<std::pair<Place, float>> out;
        for (const char *text = std::getenv("TRIAEVUM_VR_TRIALS_TEST_PUT"); text != nullptr && *text != '\0';) {
            float px = 0.0F, py = 0.0F, pz = 0.0F, yaw = 0.0F, at = 0.0F;
            if (std::sscanf(text, "%f,%f,%f,%f@%f", &px, &py, &pz, &yaw, &at) == 5)
                out.push_back({Place{px, py, pz, static_cast<int16_t>(std::lround(yaw * 65536.0F / 360.0F))}, at});
            const char *end = std::strchr(text, ';');
            text = end != nullptr ? end + 1 : nullptr;
        }
        return out;
    }();
    const float sinceLanding = std::chrono::duration<float>(now - gCrypt.Landed).count();
    for (size_t i = 0; i < puts.size(); ++i)
        if (sinceLanding >= puts[i].second && sinceLanding < puts[i].second + 0.33F) {
            PutLink(memory, player, puts[i].first);
            if (i >= gCrypt.PutsTold) {
                gCrypt.PutsTold = i + 1U;
                std::fprintf(stderr, "TRIAEVUM_VR trials: test - Link put at %.0f %.0f %.0f (%.1f s after landing)\n", puts[i].first.X,
                             puts[i].first.Y, puts[i].first.Z, sinceLanding);
            }
        }
    // The corridor on shut: Link kept south of it (tests: TRIAEVUM_VR_TRIALS_TEST_NOCLAMP=1 leaves it to the wall)
    static const bool noClamp = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TRIALS_TEST_NOCLAMP");
        return value != nullptr && value[0] == '1';
    }();
    float x = 0.0F, z = 0.0F;
    if (ReadXZ(memory, player, &x, &z) && z < kRoomMinZ && !noClamp) {
        (void)memory.Write32(player + kActorWorld + 8U, std::bit_cast<uint32_t>(kRoomMinZ));
        z = kRoomMinZ;
    }
    // Dampé's ghost taken away (whenever he is there: the room's actors come in over its first frames; once
    // each - he stays in the lists a few frames more)
    uint32_t ghost = 0U;
    ForActors(memory, play, [&](uint32_t actor, uint16_t id, uint32_t) {
        if (id == kDampeGhost && actor != gCrypt.Ghost) ghost = actor;
    });
    if (ghost != 0U) {
        Kill(process, ghost);
        gCrypt.Ghost = ghost;
        if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR trials: Dampé's ghost taken away (frame %d)\n", gCrypt.Frames);
    }
    // The passage is a safe arrival area. The old pad is ordinary floor.
    // Start the countdown only after Link has stepped inside the battle room.
    if (gRoomChanged.load()) {
        if (Trace() && (gCrypt.Frames == 1 || gCrypt.Frames % 60 == 0)) {
            uint32_t bits = 0;
            if (memory.Read32(player + kActorWorld + 4U, &bits))
                std::fprintf(stderr, "TRIAEVUM_VR trials: Link at %.1f %.1f %.1f (%.2fs)\n",
                             x, std::bit_cast<float>(bits), z, sinceLanding);
        }
        if (!gCrypt.Entered) {
            if (z >= kArenaSouth || z < kRoomMinZ || x < -365.0F || x > 245.0F) return;
            gCrypt.Entered = true;
            gCrypt.At = now;
            std::fprintf(stderr, "TRIAEVUM_VR trials: entered arena, starting the waves\n");
        }
    }
    // The exit pad and room handling stay active. Defer the wave or its
    // reward before touching any spawn counters or consuming a drop.
    if (VrModelFactoryBusy(memory)) return;
    if (GroundTrials()) {
        if (!ghost) UpdateGround(process, play, player, now);
        return;
    }
    // The waves' objects, asked for one at a time from the start
    [&] {
        for (const auto &wave : kWaves)
            for (const auto &foe : wave.Foes)
                if (!WantObject(memory, play, foe.Object, wave.Name)) return;
    }();
    // Those still there (dying ones too, until the game deletes them)
    size_t alive = 0U;
    // Any enemy (category 5) or Link (2) under the room's floor: told once each (none should be: the room is one
    // floor). TRIAEVUM_VR_TRIALS_TRACE: where each of the wave's foes and Link are, each second
    const bool traceNow = Trace() && gCrypt.Frames % 30 == 0;
    std::string where;
    ForActors(memory, play, [&](uint32_t actor, uint16_t id, uint32_t category) {
        for (const auto &foe : gCrypt.Foes)
            if (foe.first == actor && foe.second == id) {
                UpdateTrialFoe(memory, actor, id);
                ++alive;
                break;
            }
        if (category != 5U && category != 2U) return;
        uint32_t bits[3] = {};
        if (!memory.Read32(actor + kActorWorld, &bits[0]) || !memory.Read32(actor + kActorWorld + 4U, &bits[1]) ||
            !memory.Read32(actor + kActorWorld + 8U, &bits[2]))
            return;
        const float ax = std::bit_cast<float>(bits[0]), ay = std::bit_cast<float>(bits[1]), az = std::bit_cast<float>(bits[2]);
        if (traceNow) {
            char text[64];
            std::snprintf(text, sizeof(text), " 0x%03X %.0f,%.0f,%.0f", id, ax, ay, az);
            where += text;
        }
        if (ay < kFloor - 40.0F && std::find(gCrypt.Fallen.begin(), gCrypt.Fallen.end(), actor) == gCrypt.Fallen.end()) {
            gCrypt.Fallen.push_back(actor);
            std::fprintf(stderr, "TRIAEVUM_VR trials: FELL - actor 0x%03X (category %u) at %.0f %.0f %.0f, under the floor (%.0f)\n", id,
                         category, ax, ay, az, kFloor);
        }
    });
    if (traceNow) std::fprintf(stderr, "TRIAEVUM_VR trials: frame %d, wave %zu:%s\n", gCrypt.Frames, gCrypt.Wave, where.c_str());
    // Tests: TRIAEVUM_VR_TRIALS_TEST_CLEAR=<seconds>: each wave's foes taken away that long after it came
    static const float testClear = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TRIALS_TEST_CLEAR");
        return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
    }();
    if (alive > 0U) {
        if (testClear > 0.0F && std::chrono::duration<float>(now - gCrypt.WaveAt).count() > testClear) {
            for (const auto &foe : gCrypt.Foes) Kill(process, foe.first);
            std::fprintf(stderr, "TRIAEVUM_VR trials: test - %zu foes taken away\n", alive);
            gCrypt.WaveAt = now;
        }
        return;
    }
    gCrypt.Foes.clear();
    if (gCrypt.Wave > 0U && !gCrypt.Cleared) {
        gCrypt.Cleared = true;
        gCrypt.At = now;
        TrialSound(process, kCorrectChime);
        std::fprintf(stderr, "TRIAEVUM_VR trials: wave %zu of %zu cleared\n", gCrypt.Wave, kWaves.size());
        if (gCrypt.Wave >= kWaves.size()) {
            gCrypt.Rewarded = true;
            Reward(process, play);
        }
        return;
    }
    const float waited = std::chrono::duration<float>(now - gCrypt.At).count();
    if (gCrypt.Rewarded) {
        // Tests: TRIAEVUM_VR_TRIALS_TEST_EXIT=<seconds>: that long after the reward Link put onto the pad once
        static const float testExit = [] {
            const char *value = std::getenv("TRIAEVUM_VR_TRIALS_TEST_EXIT");
            return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
        }();
        if (testExit > 0.0F && waited > testExit && !gCrypt.TestPut) {
            gCrypt.TestPut = true;
            PutLink(memory, player, Place{kPad.X, kPad.Y + 10.0F, kPad.Z, static_cast<int16_t>(0x8000)});
            std::fprintf(stderr, "TRIAEVUM_VR trials: test - Link put onto the pad\n");
        }
        return;
    }
    if (waited < 3.0F) return;   // A breath first: after the landing, between the waves
    const Wave &wave = kWaves[gCrypt.Wave];
    for (const auto &foe : wave.Foes)
        if (!ObjectReady(memory, play, foe.Object)) return;   // Still being read: next frame
    // The room's cleared bit lifted while the foes are made, then put back as the save had it
    uint32_t clear = 0U;
    uint8_t room = 0U;
    const bool lifted = memory.Read32(play + kPlayClearFlags, &clear) && memory.Read8(play + kPlayRoom, &room) &&
                        room < 32U && (clear & (1U << room)) != 0U;
    if (lifted) (void)memory.Write32(play + kPlayClearFlags, clear & ~(1U << room));
    // In front of Link as he faces: his body's heading
    uint16_t yawBits = 0U;
    (void)memory.Read16(player + kActorShapeYaw, &yawBits);
    const float facing = static_cast<float>(static_cast<int16_t>(yawBits)) * 3.14159265F / 32768.0F;
    std::vector<std::pair<float, float>> taken;
    for (const auto &foe : wave.Foes) {
        const Place at = FoePlace(x, z, facing, foe.Angle, foe.Lurks, &taken);
        if (const uint32_t actor = Spawn(process, play, foe.Actor, at.X, kFloor, at.Z, at.Yaw, 0, foe.Params); actor != 0U)
            gCrypt.Foes.emplace_back(actor, foe.Actor);
        if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR trials:   0x%03X at %.0f %.0f (Link at %.0f %.0f)\n", foe.Actor, at.X, at.Z, x, z);
    }
    if (lifted) (void)memory.Write32(play + kPlayClearFlags, clear);
    std::fprintf(stderr, "TRIAEVUM_VR trials: wave %zu of %zu - %s (%zu of %zu made)\n", gCrypt.Wave + 1U, kWaves.size(),
                 wave.Name, gCrypt.Foes.size(), wave.Foes.size());
    ++gCrypt.Wave;
    gCrypt.Cleared = false;
    gCrypt.WaveAt = now;
}

// Tests: TRIAEVUM_VR_TRIALS_TEST_HALL=1 (see UpdateVrTrials)
bool TestHall() {
    static const bool on = std::getenv("TRIAEVUM_VR_TRIALS_TEST_HALL") != nullptr;
    return on;
}
// TRIAEVUM_VR_TRIALS_ROOM=0: the landing room left as the game has it (comparisons)
bool RoomChangesOn() {
    static const bool on = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TRIALS_ROOM");
        return value == nullptr || value[0] != '0';
    }();
    return on;
}

// ---- The landing room's collision --------------------------------------------------------------------------
// The scene's collision (the 3DS's: a header of bounds, counts and offsets from the scene file's base - corners
// at +0x18, s16 x3; polygons at +0x1C, 0x14 bytes: type, corners a and b with flags in their top 3 bits, c, a
// marker, the normal s16 x3 of 0x7FFF, the plane's distance f32) copied into a region of its own with the
// dais's corners lowered, the polygons on them given their new planes (those left with no height or area -
// the dais's sides - left out) and the archway's wall added, then the scene's command pointed at the copy:
// the game builds its lookup of the polygons from it as the scene loads. The surface types, cameras and
// water boxes stay the scene's own.
constexpr uint32_t kTrialsCollisionBase = 0x06440000U;   // Free: the town's collision region is 0x06400000..+0x20000
constexpr uint32_t kTrialsCollisionSize = 0x20000U;
bool gCollisionRegion = false;

void PrepareTrialsCollision(Oot3dNativeGame::NativeA32Process &process) {
    static bool tried = false;
    if (tried) return;
    tried = true;
    std::string error;
    if (process.Memory().IsMapped(kTrialsCollisionBase, 1U) ||
        !process.Memory().MapRegion({"vr_trials_collision", kTrialsCollisionBase, kTrialsCollisionSize, true, false, {}}, &error)) {
        std::fprintf(stderr, "TRIAEVUM_VR trials: no guest region at 0x%08X (%s) - the landing room keeps its dais\n",
                     kTrialsCollisionBase, error.c_str());
        return;
    }
    gCollisionRegion = true;
}

struct Poly {
    uint16_t Type = 0U, A = 0U, B = 0U, C = 0U, Marker = 0U;
    int16_t Normal[3] = {};
    float Dist = 0.0F;
    uint32_t Index(int k) const { return k == 0 ? (A & 0x1FFFU) : k == 1 ? (B & 0x1FFFU) : static_cast<uint32_t>(C); }
};

// A polygon's plane from its corners: its normal (the old one's side kept; false: no area), its distance
bool PlaneOf(const std::vector<std::array<int16_t, 3>> &v, Poly *p) {
    const auto &a = v[p->Index(0)], &b = v[p->Index(1)], &c = v[p->Index(2)];
    const double u[3] = {double(b[0] - a[0]), double(b[1] - a[1]), double(b[2] - a[2])};
    const double w[3] = {double(c[0] - a[0]), double(c[1] - a[1]), double(c[2] - a[2])};
    double n[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
    const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (length < 1.0) return false;
    for (double &x : n) x /= length;
    if (n[0] * p->Normal[0] + n[1] * p->Normal[1] + n[2] * p->Normal[2] < 0.0)
        for (double &x : n) x = -x;
    for (int k = 0; k < 3; ++k) p->Normal[k] = static_cast<int16_t>(std::lround(n[k] * 32767.0));
    p->Dist = static_cast<float>(-(n[0] * a[0] + n[1] * a[1] + n[2] * a[2]));
    return true;
}

// In the EU grave the south wall spans x = -240..120 at z = -1460.
// Replace only that rectangle, leaving the side walls and four pillars intact.
// The room header's existing bounds already contain the full passage.
// A single stone shell for drawing and collision. Cross sections run from
// the west foot over the crown to the east foot. The first one overlaps the
// rock around the doorway. The last opens up into the light well.
using RockPoint = std::array<int16_t, 3>;
struct PassageStone {
    std::vector<RockPoint> Points;
    std::vector<std::array<uint16_t, 3>> Faces;
};
const PassageStone &PassageShell() {
    static const PassageStone shell = [] {
        PassageStone out;
        constexpr int width = 13;
        constexpr int depths[] = {-1454, -1481, -1463, -1424, -1387, -1345, -1302, -1263, -1226, -1207, -1142, -1056};
        // The wide lip overlaps the original stone. Staggered, sloping facets
        // keep the outline irregular even from the centre of the room.
        constexpr int xs[][width] = {
            {-215,-198,-206,-192,-172,-128,-80,-25, 42, 77, 87, 97, 90},
            {-166,-159,-173,-146,-122,-110,-72,-23, 18, 49, 56, 57, 47},
            {-129,-141,-137,-115, -96, -91,-59,-28,-11,  2, 20, 11, 22},
            {-140,-138,-128,-126,-108, -82,-49,-26,  3, 13, 11, 23, 15},
            {-145,-133,-137,-129,-118, -87,-57,-33, -6, 18, 13, 19, 24},
            {-131,-142,-142,-133,-105, -94,-70,-38, -7, 10, 21, 18,  8},
            {-140,-137,-127,-131,-114, -92,-58,-18,  6, 22, 15, 10, 14},
            {-135,-140,-135,-117,-109, -74,-44,-28, -2, 16, 22, 24, 18},
            {-142,-132,-140,-133,-122, -86,-61,-35,  2, 19,  9, 20, 13},
            {-136,-141,-137,-131,-122, -90,-60,-30,  1, 16, 15, 13, 22},
            {-135,-130,-141,-128,-116, -90,-60,-30, -1,  8, 21, 16, 19},
            {-147,-145,-146,-140,-128, -90,-60,-30,  7, 17, 24, 27, 22}};
        constexpr int ys[][width] = {
            {-532,-472,-391,-325,-242,-208,-194,-202,-214,-263,-352,-443,-532},
            {-532,-455,-387,-320,-299,-266,-246,-264,-282,-339,-386,-457,-532},
            {-532,-477,-422,-371,-356,-315,-304,-311,-324,-362,-398,-478,-532},
            {-532,-463,-408,-374,-334,-324,-310,-293,-326,-348,-410,-461,-532},
            {-532,-487,-418,-352,-327,-299,-294,-314,-318,-369,-414,-481,-532},
            {-532,-471,-423,-381,-343,-316,-286,-291,-302,-355,-403,-474,-532},
            {-532,-453,-396,-366,-322,-298,-302,-283,-320,-343,-409,-451,-532},
            {-532,-464,-411,-359,-300,-292,-267,-298,-315,-356,-407,-468,-532},
            {-532,-479,-397,-332,-271,-250,-261,-268,-289,-325,-406,-473,-532},
            {-532,-454,-390,-306,-216,-216,-216,-216,-216,-320,-416,-462,-532},
            {-532,-475,-388,-313,-216,-216,-216,-216,-216,-304,-412,-461,-532},
            {-532,-448,-410,-301,-216,-216,-216,-216,-216,-315,-396,-470,-532}};
        for (int i = 0; i < 12; ++i) {
            for (int j = 0; j < width; ++j) {
                const int stagger = i == 0 || i == 9 || i == 11 ? 0 : (i * 13 + j * 11 + i * j * 5) % 17 - 8;
                out.Points.push_back({static_cast<int16_t>(xs[i][j]), static_cast<int16_t>(ys[i][j]),
                                      static_cast<int16_t>(depths[i] + stagger)});
                if (!i || !j || (i > 9 && j >= 5 && j <= 8)) continue;
                const uint16_t c = static_cast<uint16_t>(out.Points.size() - 1);
                const uint16_t b = c - width, a = b - 1, d = c - 1;
                if ((i + j) & 1) {
                    out.Faces.push_back({a,b,c});
                    out.Faces.push_back({a,c,d});
                } else {
                    out.Faces.push_back({a,b,d});
                    out.Faces.push_back({b,c,d});
                }
            }
        }
        return out;
    }();
    return shell;
}

bool AddTrialPassage(std::vector<std::array<int16_t, 3>> &v, std::vector<Poly> &faces) {
    using Point = std::array<int16_t, 3>;
    // Verify the exact wall, old ceiling aperture and lowered exit pad before using their indices.
    if (v.size() != 1965 || v[4] != Point{120,-140,-1460} || v[19] != Point{-240,-140,-1460} ||
        v[20] != Point{120,-529,-1460} || v[21] != Point{-240,-529,-1460} ||
        v[28] != Point{-99,-140,-1641} || v[29] != Point{-99,-140,-1561} ||
        v[102] != Point{-19,-140,-1641} || v[103] != Point{-19,-140,-1561}) return false;
    constexpr Point pad[] = {{-19,-520,-1561}, {-19,-520,-1641}, {-99,-520,-1641}, {-99,-520,-1561},
                             {-99,-530,-1641}, {-19,-530,-1641}, {-99,-530,-1561}, {-19,-530,-1561}};
    for (size_t i = 0; i < 8; ++i) {
        auto &corner = v[i < 4 ? i : i + 26];
        if (corner != pad[i]) return false;
        corner[2] += 440;
    }
    // Preserve the two native exit triangles and eight step faces with their original surface flags.
    unsigned tops = 0, sides = 0;
    Poly wall{}, floor{};
    for (auto &p : faces) {
        int count = 0;
        for (int k = 0; k < 3; ++k) {
            const uint32_t index = p.Index(k);
            if (index < 4 || (index >= 30 && index <= 33)) ++count;
        }
        if (count) {
            if (count != 3 || !PlaneOf(v, &p)) return false;
            if (p.Type == 0 && p.Normal[1] == 32767) ++tops;
            else if (p.Type == 1 && p.Normal[1] == 0) ++sides;
            else return false;
        }
        if (p.Type == 3 && p.A == 22 && p.B == 25 && p.C == 26) floor = p;
    }
    const auto removed = std::erase_if(faces, [&](const Poly &p) {
        if (p.Type != 1 || p.A != 4 || !((p.B == 20 && p.C == 21) || (p.B == 21 && p.C == 19))) return false;
        wall = p;
        return true;
    });
    if (tops != 2 || sides != 8 || removed != 2 || floor.Type != 3) return false;

    // At each end: west/east feet, then west/east ceiling. Two more corners close the lintel.
    enum : uint16_t { W = 1965, E, WTop, ETop, BackW, BackE, BackWTop, BackETop, LintelW, LintelE };
    v.insert(v.end(), {{-150,-529,-1460}, {30,-529,-1460}, {-150,-220,-1460}, {30,-220,-1460},
                       {-150,-529,-1060}, {30,-529,-1060}, {-150,-220,-1060}, {30,-220,-1060},
                       {-150,-140,-1460}, {30,-140,-1460}});
    // Wind each face toward the playable space. Recalculate planes from the actual corners.
    auto triangle = [&](Poly p, uint16_t a, uint16_t b, uint16_t c) {
        p.A = a;
        p.B = b;
        p.C = c;
        p.Normal[0] = p.Normal[1] = p.Normal[2] = 0;
        if (!PlaneOf(v, &p)) return false;
        faces.push_back(p);
        return true;
    };
    auto quad = [&](const Poly &p, uint16_t a, uint16_t b, uint16_t c, uint16_t d) {
        return triangle(p, a, b, c) && triangle(p, a, c, d);
    };
    const auto &shell = PassageShell();
    const auto base = static_cast<uint16_t>(v.size());
    v.insert(v.end(), shell.Points.begin(), shell.Points.end());
    for (const auto &face : shell.Faces)
        if (!triangle(wall, base + face[0], base + face[1], base + face[2])) return false;
    return quad(wall, 21, 19, LintelW, W) && quad(wall, E, LintelE, 4, 20) &&
           quad(wall, WTop, LintelW, LintelE, ETop) && quad(wall, 28, 102, 103, 29) &&
           quad(floor, W, BackW, BackE, E) && quad(wall, WTop, ETop, BackETop, BackWTop) &&
           quad(wall, W, WTop, BackWTop, BackW) && quad(wall, E, BackE, BackETop, ETop) &&
           quad(wall, BackW, BackWTop, BackETop, BackE);
}

void ChangeRoomCollision(uint32_t base, uint32_t command, Memory &memory) {
    const uint32_t offsetAt = command + 4U;
    uint32_t headerOffset = 0U;
    if (!memory.Read32(offsetAt, &headerOffset)) return;
    const uint32_t header = base + headerOffset;
    uint16_t vertexCount = 0U, polyCount = 0U;
    uint32_t vertexOffset = 0U, polyOffset = 0U;
    if (!memory.Read16(header + 0x0CU, &vertexCount) || !memory.Read16(header + 0x0EU, &polyCount) ||
        !memory.Read32(header + 0x18U, &vertexOffset) || !memory.Read32(header + 0x1CU, &polyOffset) || vertexCount == 0U ||
        polyCount == 0U)
        return;
    std::vector<std::array<int16_t, 3>> vertices(vertexCount);
    for (uint32_t i = 0U; i < vertexCount; ++i)
        for (uint32_t k = 0U; k < 3U; ++k) {
            uint16_t value = 0U;
            if (!memory.Read16(base + vertexOffset + i * 6U + k * 2U, &value)) return;
            vertices[i][k] = static_cast<int16_t>(value);
        }
    std::vector<Poly> polys(polyCount);
    for (uint32_t i = 0U; i < polyCount; ++i) {
        const uint32_t at = base + polyOffset + i * 0x14U;
        auto &p = polys[i];
        uint16_t n[3] = {};
        uint32_t dist = 0U;
        if (!memory.Read16(at, &p.Type) || !memory.Read16(at + 2U, &p.A) || !memory.Read16(at + 4U, &p.B) ||
            !memory.Read16(at + 6U, &p.C) || !memory.Read16(at + 8U, &p.Marker) || !memory.Read16(at + 10U, &n[0]) ||
            !memory.Read16(at + 12U, &n[1]) || !memory.Read16(at + 14U, &n[2]) || !memory.Read32(at + 16U, &dist))
            return;
        for (int k = 0; k < 3; ++k) p.Normal[k] = static_cast<int16_t>(n[k]);
        p.Dist = std::bit_cast<float>(dist);
        if (p.Index(0) >= vertexCount || p.Index(1) >= vertexCount || p.Index(2) >= vertexCount) return;
    }
    // The dais's corners lowered (a corner a unit short of its edge put on it: the walkway's floor meets it there)
    std::vector<bool> moved(vertexCount, false);
    int movedCount = 0;
    std::array<int, 6> columnCount{};
    std::vector<bool> recessed(vertexCount, false);
    for (uint32_t i = 0U; i < vertexCount; ++i) {
        auto &v = vertices[i];
        const float y = DaisDropped(v[0], v[1], v[2]);
        const int column = TrialColumn(v[0], v[1], v[2], false);
        if (column >= 0) {
            float x = v[0], z = v[2];
            MoveTrialColumn(column, x, z);
            v[0] = static_cast<int16_t>(x);
            v[2] = static_cast<int16_t>(z);
            ++columnCount[column];
            recessed[i] = column == 0 || column == 3;
        }
        if (y == static_cast<float>(v[1]) && column < 0) continue;
        v[1] = static_cast<int16_t>(std::lround(y));
        for (const float edge : {kDaisMinX, kDaisMaxX})
            if (std::fabs(v[0] - edge) <= 1.5F) v[0] = static_cast<int16_t>(edge);
        moved[i] = true;
        ++movedCount;
    }
    // A partial match could leave an invisible obstacle. Keep the native room in that case.
    for (size_t i = 0; i < columnCount.size(); ++i)
        if (columnCount[i] != (i % 3 == 0 ? 10 : 12)) {
            std::fprintf(stderr, "TRIAEVUM_VR trials: unexpected pillar collision %zu (%d vertices)\n", i, columnCount[i]);
            return;
        }
    std::vector<Poly> kept;
    int replaned = 0, dropped = 0;
    int hiddenFaces = 0;
    for (Poly p : polys) {
        const int hidden = recessed[p.Index(0)] + recessed[p.Index(1)] + recessed[p.Index(2)];
        if (hidden) {
            if (hidden != 3) return;   // Never cut an adjoining room surface.
            ++hiddenFaces;
            continue;
        }
        if (moved[p.Index(0)] || moved[p.Index(1)] || moved[p.Index(2)]) {
            int16_t low = 32767, high = -32768;
            for (int k = 0; k < 3; ++k)
                low = std::min(low, vertices[p.Index(k)][1]), high = std::max(high, vertices[p.Index(k)][1]);
            const bool wall = std::abs(p.Normal[1]) < 16000;
            if ((wall && high - low < 2) || !PlaneOf(vertices, &p)) {
                ++dropped;
                continue;
            }
            ++replaned;
        }
        kept.push_back(p);
    }
    std::fprintf(stderr, "TRIAEVUM_VR trials: four corner pillars, %d half-column faces omitted\n", hiddenFaces);
    // The archway's wall: a fan from its west foot over its rim's corners, a wall of the room's north wall's
    // own type (one of the wall's polygons at the rim, facing the room)
    std::array<int, kArchRim.size()> rim{};
    bool found = true;
    for (size_t r = 0; r < kArchRim.size(); ++r) {
        rim[r] = -1;
        for (uint32_t i = 0U; i < vertexCount && rim[r] < 0; ++i)
            if (std::fabs(vertices[i][0] - kArchRim[r][0]) < 1.5F && std::fabs(vertices[i][1] - kArchRim[r][1]) < 1.5F &&
                std::fabs(vertices[i][2] - kArchRim[r][2]) < 1.5F)
                rim[r] = static_cast<int>(i);
        found = found && rim[r] >= 0;
    }
    const Poly *like = nullptr;
    for (const auto &p : kept)
        if (found && p.Normal[2] > 30000 && (p.Index(0) == uint32_t(rim[1]) || p.Index(1) == uint32_t(rim[1]) || p.Index(2) == uint32_t(rim[1])))
            like = &p;
    int arch = 0;
    if (found && like != nullptr) {
        const Poly wallType = *like;
        for (size_t r = 1; r + 1 < kArchRim.size(); ++r) {
            // Its corners in the order that turns to the room (seen from +z, anticlockwise), as the game's own walls
            const auto &a = vertices[rim[0]], &b = vertices[rim[r]], &c = vertices[rim[r + 1]];
            const double turn = double(b[0] - a[0]) * double(c[1] - a[1]) - double(b[1] - a[1]) * double(c[0] - a[0]);
            const uint32_t second = static_cast<uint32_t>(turn >= 0.0 ? rim[r] : rim[r + 1]);
            const uint32_t third = static_cast<uint32_t>(turn >= 0.0 ? rim[r + 1] : rim[r]);
            Poly p = wallType;
            p.A = static_cast<uint16_t>((wallType.A & 0xE000U) | static_cast<uint32_t>(rim[0]));
            p.B = static_cast<uint16_t>((wallType.B & 0xE000U) | second);
            p.C = static_cast<uint16_t>(third);
            p.Normal[0] = 0, p.Normal[1] = 0, p.Normal[2] = 32767;   // The side it faces: the room's
            if (!PlaneOf(vertices, &p)) continue;
            kept.push_back(p);
            ++arch;
        }
    }
    if (arch != 5 || !AddTrialPassage(vertices, kept)) {
        std::fprintf(stderr, "TRIAEVUM_VR trials: unexpected archway or south passage collision, retaining native room\n");
        return;
    }
    // The copy: the header (its counts and offsets changed: from the file's base, as the command expects),
    // the corners, the polygons
    const uint32_t newHeader = kTrialsCollisionBase, newVertices = newHeader + 0x40U;
    const uint32_t newPolys = newVertices + ((static_cast<uint32_t>(vertices.size()) * 6U + 15U) & ~15U);
    // This scene's spawn list follows the collision command. Redirect a private
    // copy so the entrance animation and the first camera frame start together.
    // Only start 0 belongs to this room. Keep the other two grave starts intact.
    constexpr uint32_t starts = kTrialsCollisionBase + kTrialsCollisionSize - 0x200U;
    uint32_t originalStarts = 0;
    uint16_t countAndType = 0, sx = 0, sy = 0, sz = 0;
    if (newPolys + kept.size() * 0x14U > starts ||
        !memory.Read16(command + 24U, &countAndType) || countAndType != 0x0300U ||
        !memory.Read32(command + 28U, &originalStarts) || originalStarts != 0x110FCU ||
        !memory.Read16(base + originalStarts + 2U, &sx) || static_cast<int16_t>(sx) != -56 ||
        !memory.Read16(base + originalStarts + 4U, &sy) || static_cast<int16_t>(sy) != -470 ||
        !memory.Read16(base + originalStarts + 6U, &sz) || static_cast<int16_t>(sz) != -1674) {
        std::fprintf(stderr, "TRIAEVUM_VR trials: unexpected start list, retaining native room\n");
        return;
    }
    for (uint32_t i = 0; i < 48; i += 4U) {
        uint32_t word = 0;
        if (!memory.Read32(base + originalStarts + i, &word) || !memory.Write32(starts + i, word)) return;
    }
    if (!memory.Write16(starts + 4U, static_cast<uint16_t>(-529)) ||
        !memory.Write16(starts + 6U, static_cast<uint16_t>(-1234))) return;

    bool ok = true;
    for (uint32_t i = 0U; i < 0x2CU; i += 4U) {
        uint32_t word = 0U;
        ok = ok && memory.Read32(header + i, &word) && memory.Write32(newHeader + i, word);
    }
    for (uint32_t i = 0U; i < vertices.size(); ++i)
        for (uint32_t k = 0U; k < 3U; ++k) ok = ok && memory.Write16(newVertices + i * 6U + k * 2U, static_cast<uint16_t>(vertices[i][k]));
    for (uint32_t i = 0U; i < kept.size(); ++i) {
        const auto &p = kept[i];
        const uint32_t at = newPolys + i * 0x14U;
        ok = ok && memory.Write16(at, p.Type) && memory.Write16(at + 2U, p.A) && memory.Write16(at + 4U, p.B) &&
             memory.Write16(at + 6U, p.C) && memory.Write16(at + 8U, p.Marker) &&
             memory.Write16(at + 10U, static_cast<uint16_t>(p.Normal[0])) && memory.Write16(at + 12U, static_cast<uint16_t>(p.Normal[1])) &&
             memory.Write16(at + 14U, static_cast<uint16_t>(p.Normal[2])) && memory.Write32(at + 16U, std::bit_cast<uint32_t>(p.Dist));
    }
    ok = ok && memory.Write16(newHeader + 0x0CU, static_cast<uint16_t>(vertices.size())) &&
         memory.Write16(newHeader + 0x0EU, static_cast<uint16_t>(kept.size())) &&
         memory.Write32(newHeader + 0x18U, newVertices - base) && memory.Write32(newHeader + 0x1CU, newPolys - base) &&
         memory.Write32(command + 28U, starts - base);
    if (ok && !memory.Write32(offsetAt, newHeader - base)) {
        (void)memory.Write32(command + 28U, originalStarts);
        ok = false;
    }
    gRoomChanged = ok;
    if (ok) std::fprintf(stderr, "TRIAEVUM_VR trials: sealed south passage, exit pad at -59 -520 -1161\n");
    std::fprintf(stderr, "TRIAEVUM_VR trials: the landing room's collision - %d corners of the dais lowered %.0f, %d polygons on them "
                         "re-planed, %d left out (no height), the archway walled (%d polygons%s)%s\n",
                 movedCount, kDaisDrop, replaned, dropped, arch, found ? "" : ": ITS RIM NOT FOUND", ok ? "" : " - A WRITE FAILED");
}

// ---- The landing room's draws ------------------------------------------------------------------------------
// A room draw laid out as the scene's: v0 f32 x3, v1 s8 x3, v2 u8 x4, v3 s16 x2, each per vertex in a binding of
// its own (the stride the size); false: some other layout
bool RoomLayout(Oot3dNativeGame::Oot3dPicaVulkanDrawPlan &plan, Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *(&bindings)[4]) {
    static constexpr struct {
        Oot3dPicaVertexFormat Format;
        uint8_t Components;
        uint16_t Stride;
    } kLayout[4] = {{Oot3dPicaVertexFormat::Float, 3, 12},
                    {Oot3dPicaVertexFormat::SignedByte, 3, 3},
                    {Oot3dPicaVertexFormat::UnsignedByte, 4, 4},
                    {Oot3dPicaVertexFormat::SignedShort, 2, 4}};
    for (int i = 0; i < 4; ++i) {
        bindings[i] = nullptr;
        for (const auto &a : plan.VertexAttributes) {
            if (a.Location != i || a.Format != kLayout[i].Format || a.ComponentCount != kLayout[i].Components || a.ByteOffset != 0U)
                continue;
            for (auto &b : plan.VertexBindings)
                if (b.Binding == a.Binding && b.ByteStride == kLayout[i].Stride &&
                    b.InputRate == Oot3dNativeGame::Oot3dPicaVertexInputRate::PerVertex)
                    bindings[i] = &b;
        }
        if (bindings[i] == nullptr) return false;
    }
    return true;
}

// A native round shadow in the Trials can read a newly loaded enemy's
// positions instead of its flat quad. The shadow UVs are then four vertices
// into that same mesh. Repair only this draw, never the shared guest bytes.
void RepairTrialShadow(Oot3dNativeGame::Oot3dPicaVulkanDrawPlan &plan) {
    if (plan.VertexCount != 6U || plan.BaseVertex != 0 || plan.Textures.size() != 1U ||
        plan.Textures.front().NativeContentHash != 0x7C58E128DB6663C9ULL) return;
    constexpr uint16_t order[] = {0, 1, 2, 1, 3, 2};
    const auto indices = plan.ResolvedIndexBytes();
    if (indices.size() != sizeof(order) || std::memcmp(indices.data(), order, sizeof(order)) != 0) return;
    const auto stream = [&](int location, Oot3dPicaVertexFormat format, int components, int stride)
        -> Oot3dNativeGame::Oot3dPicaVulkanVertexBinding * {
        for (const auto &a : plan.VertexAttributes) {
            if (a.Location != location || a.Format != format || a.ComponentCount != components || a.ByteOffset != 0U) continue;
            for (auto &b : plan.VertexBindings)
                if (b.Binding == a.Binding && b.InputRate == Oot3dNativeGame::Oot3dPicaVertexInputRate::PerVertex &&
                    b.ByteStride == stride && b.ResolvedBytes().size() == 4U * b.ByteStride) return &b;
        }
        return nullptr;
    };
    auto *positions = stream(0, Oot3dPicaVertexFormat::Float, 3, 12);
    auto *uvs = stream(3, Oot3dPicaVertexFormat::SignedShort, 2, 4);
    if (!positions || !uvs || positions->SourcePhysicalAddress + 48U != uvs->SourcePhysicalAddress) return;
    float xyz[4][3];
    std::memcpy(xyz, positions->ResolvedBytes().data(), sizeof(xyz));
    // Legitimate shadow size and slope come from the model transform.
    if (std::all_of(std::begin(xyz), std::end(xyz), [](const auto &p) {
            return std::fabs(p[1]) <= 1.0F && std::fabs(p[0]) <= 128.0F && std::fabs(p[2]) <= 128.0F;
        })) return;
    // Native dimensions, winding and signed UV range of the same shadow
    // with intact bindings. Keep the per-instance values and blend untouched.
    constexpr float h = 65.544F;
    constexpr float quad[] = {-h, 0, h, h, 0, h, -h, 0, -h, h, 0, -h};
    constexpr int16_t uv[] = {0, 0, 32767, 0, 0, 32767, 32767, 32767};
    const auto bytes = [](const auto &data) {
        const auto *p = reinterpret_cast<const uint8_t *>(data);
        return std::make_shared<const std::vector<uint8_t>>(p, p + sizeof(data));
    };
    static const auto flat = bytes(quad), mapped = bytes(uv);
    positions->SharedBytes = flat;
    uvs->SharedBytes = mapped;
    positions->ContentVersionAvailable = uvs->ContentVersionAvailable = false;
    plan.GeometryIdentity ^= 0x5452494C53484457ULL;   // Keep the corrected geometry separate in the draw cache.
    static const bool reported = [] {
        std::fprintf(stderr, "TRIAEVUM_VR trials: repaired a distorted native floor shadow\n");
        return true;
    }();
    (void)reported;
}

struct RoomVertex {
    float Position[3];
    int8_t Normal[3];
    uint8_t Colour[4];
    int16_t Uv[2];
};

// The south passage uses the landing room's own materials. Work on each original
// draw once, before it enters the room cache. A vertex count alone is not a draw
// identifier: check a landmark in the lowered geometry as well.
void DrawTrialPassage(std::vector<uint8_t> (&bytes)[4], size_t count, std::vector<RoomVertex> &extra) {
    constexpr float back = -1060.0F, mouth = -1460.0F, edge = -1460.14013672F;
    constexpr float floor = -530.0F, roof = -220.0F, west = -150.0F, east = 30.0F;
    constexpr float travel = 440.0F;
    const auto read = [&](size_t i) {
        RoomVertex v{};
        std::memcpy(v.Position, bytes[0].data() + i * 12U, 12U);
        std::memcpy(v.Normal, bytes[1].data() + i * 3U, 3U);
        std::memcpy(v.Colour, bytes[2].data() + i * 4U, 4U);
        std::memcpy(v.Uv, bytes[3].data() + i * 4U, 4U);
        return v;
    };
    const auto write = [&](size_t i, const RoomVertex &v) {
        std::memcpy(bytes[0].data() + i * 12U, v.Position, 12U);
        std::memcpy(bytes[1].data() + i * 3U, v.Normal, 3U);
        std::memcpy(bytes[2].data() + i * 4U, v.Colour, 4U);
    };
    const auto at = [&](size_t i, float x, float y, float z) {
        const auto v = read(i);
        return std::fabs(v.Position[0] - x) < 0.25F && std::fabs(v.Position[1] - y) < 0.25F &&
               std::fabs(v.Position[2] - z) < 0.25F;
    };
    const auto quad = [&](RoomVertex a, RoomVertex b, RoomVertex c, RoomVertex d) {
        extra.insert(extra.end(), {a, b, c, a, c, d});
    };
    // The stone dais and the transparent light column are independent draws.
    // Translate intact, including the shaft's upper rings and both light maps.
    if ((count == 61 && at(0, -24.02F, floor, -1637.78F)) ||
        (count == 31 && at(30, -19.4F, -20, -1642.32F))) {
        for (size_t i = 0; i < count; ++i) {
            auto v = read(i);
            v.Position[2] += travel;
            write(i, v);
        }
    } else if (count == 51 && at(23, -60, floor, edge) && at(39, -99.4F, -140, -1642.32F)) {
        // Seal the previous light well on its six original edges, retaining the ceiling UVs.
        quad(read(39), read(40), read(50), read(41));
        quad(read(40), read(38), read(26), read(50));
        // Remove the old white pool. Blend between the blue stone at the wall
        // and the next row of floor vertices instead of leaving a bright patch.
        const auto rim = read(23), mid = read(2), glow = read(6), halo = read(8);
        for (size_t i = 0; i < count; ++i) {
            auto v = read(i);
            if (v.Position[1] != floor || v.Colour[0] < 170) continue;
            const float f = std::clamp((v.Position[2] - edge) / (mid.Position[2] - edge), 0.0F, 1.0F);
            for (int c = 0; c < 3; ++c)
                v.Colour[c] = static_cast<uint8_t>(std::lround(rim.Colour[c] + f * (mid.Colour[c] - rim.Colour[c])));
            write(i, v);
        }
        // The tiled floor continues on the same three lines. Add three whole
        // repeats at the join to stay in the signed 16-bit UV domain. This
        // draw's scale is 1/11428.26, with roughly 156 units per repeat.
        const auto tile = [&](int x, float z) {
            auto v = read(x == 0 ? 12 : x == 1 ? 23 : 24);
            v.Position[2] = z;
            v.Normal[0] = v.Normal[2] = 0;
            v.Normal[1] = 127;
            v.Uv[1] = static_cast<int16_t>(std::lround(v.Uv[1] + 11428.26F * (3.0F - (z - edge) / 156.0F)));
            const float f = std::clamp(1.0F - std::fabs(z + 1162.0F) / 148.0F, 0.0F, 1.0F);
            const auto &lit = x == 1 ? glow : halo;
            for (int c = 0; c < 3; ++c)
                v.Colour[c] = static_cast<uint8_t>(std::lround(rim.Colour[c] + f * (lit.Colour[c] - rim.Colour[c])));
            return v;
        };
        float z0 = edge;
        for (const float z1 : {-1360.0F, -1260.0F, -1162.0F, back}) {
            for (int x = 0; x < 2; ++x)
                quad(tile(x, z0), tile(x, z1), tile(x + 1, z1), tile(x + 1, z0));
            z0 = z1;
        }
    } else if (count == 32 && at(0, 120, floor, edge) && at(31, -180, -140, mouth)) {
        // Keep the inscribed wall as a single square panel at the end of the
        // passage. Its native atlas and the carved writing stay together.
        for (size_t i = 0; i < count; ++i) {
            auto v = read(i);
            v.Position[0] = (v.Position[0] - 60.0F) * 0.5F;
            const float y = v.Position[1];
            const float sourceY = y == floor ? -470.0F : y >= roof ? y : -345.47F;
            v.Position[1] = -460.0F + (sourceY + 470.0F) * (180.0F / 330.0F);
            v.Position[2] = back;
            v.Normal[0] = v.Normal[1] = 0;
            v.Normal[2] = -127;
            const float light = 1.0F - std::fabs(v.Position[0] + 60.0F) / 90.0F;
            v.Colour[0] = static_cast<uint8_t>(88 + 55 * light);
            v.Colour[1] = static_cast<uint8_t>(108 + 46 * light);
            v.Colour[2] = static_cast<uint8_t>(141 + 38 * light);
            write(i, v);
        }
    } else if (count == 657 && at(65, -99.4F, -20, -1642.32F) && at(464, -180, roof, mouth)) {
        // The shaft liner and its closed top share the columns' buffer.
        for (size_t i = 0; i < count; ++i) {
            auto v = read(i);
            const auto *p = v.Position;
            if (p[0] < -100 || p[0] > -19 || p[2] < -1643 || p[2] > -1562 || p[1] < -141) continue;
            if (p[1] < -100) v.Position[1] = roof;
            v.Position[2] += travel;
            write(i, v);
        }
        // Bridge the two existing ceiling beams with their own carved faces.
        const auto lintel = [&](int i, float x) {
            auto v = read(i);
            v.Position[0] = x;
            v.Position[2] = mouth;
            v.Normal[0] = v.Normal[1] = 0;
            v.Normal[2] = -127;
            return v;
        };
        for (const float x : {-180.0F, -60.0F})
            quad(lintel(466, x), lintel(465, x), lintel(463, x + 120), lintel(464, x + 120));
    } else if (count == 346 && at(0, 480, -410, -3490.14F) && at(345, 480, -510, -3670.14F)) {
        // Same rock as the arena walls, with the texture's dark foot down.
        // Keep one continuous U around each side and light the portal end.
        const auto stone = [](float x, float y, float z, int axis, int sign, float u, float v) {
            RoomVertex p{{x, y, z}, {}, {77, 96, 135, 255}, {}};
            p.Normal[axis] = static_cast<int8_t>(127 * sign);
            p.Uv[0] = static_cast<int16_t>(std::lround(128 + 32639 * u));
            p.Uv[1] = static_cast<int16_t>(std::lround(128 + 32639 * v));
            const float glow = std::max(0.0F, 1.0F - std::fabs(z + 1162.0F) / 190.0F);
            const float shade = axis == 1 ? 0.33F : 1.0F - 0.37F * v;
            for (int c = 0; c < 3; ++c)
                p.Colour[c] = static_cast<uint8_t>(std::lround(p.Colour[c] * shade + glow * (axis == 1 ? 32 : 56)));
            return p;
        };
        const auto front = [&](float x, float y, float z) {
            return stone(x, y, z, 2, -1, (120.0F - x) / 360.0F, (y - floor) / 310.0F);
        };
        // Preserve the slight stagger of the original foot and mid-height seams.
        for (const float x : {-240.0F, east}) {
            const float mid = x == east ? 91.2F : -211.2F;
            const auto post = [&](float atX, float y) {
                // Carry the native rock colour and UVs across each jamb.
                const bool left = x != east;
                auto p = read(left ? (y == floor ? 20 : y == roof ? 27 : 54) :
                                     (y == floor ? 23 : y == roof ? 31 : 30));
                p.Position[0] = atX;
                p.Position[1] = y;
                p.Position[2] = atX == mid ? mouth : y == floor ? edge : y == roof ? mouth : -1460.07F;
                const float du = (atX - (left ? -240.0F : 120.0F)) * 134.35F;
                p.Uv[0] = static_cast<int16_t>(std::clamp(std::lround(p.Uv[0] - du), 0L, 32767L));
                return p;
            };
            float low = floor;
            for (const float high : {-376.085F, roof}) {
                quad(post(x, low), post(x, high), post(mid, high), post(mid, low));
                quad(post(mid, low), post(mid, high), post(x + 90, high), post(x + 90, low));
                low = high;
            }
        }
        for (const auto &band : {std::pair{floor, -460.0F}, std::pair{-280.0F, roof}})
            quad(front(west, band.first, back), front(west, band.second, back),
                 front(east, band.second, back), front(east, band.first, back));
        // Its old top corners butted into the two beams. In the narrower
        // alcove the surrounding rock closes those notches instead.
        constexpr float inset = -460.0F + 250.0F * (180.0F / 330.0F);
        for (const float x : {west, 0.0F})
            quad(front(x, inset, back), front(x, -280, back),
                 front(x + 30, -280, back), front(x + 30, inset, back));
        for (const float x : {west, east}) {
            const auto side = [&](float y, float z) {
                const float u = (z - edge) / (back - edge);
                if (z == edge) z = y == floor ? edge : y == roof ? mouth : -1460.07F;
                return stone(x, y, z, 0, x == west ? 1 : -1, x == west ? u : 1 - u, (y - floor) / 310.0F);
            };
            float start = edge;
            for (const float end : {-1360.0F, -1260.0F, -1162.0F, back}) {
                const float z0 = x == west ? start : end, z1 = x == west ? end : start;
                float low = floor;
                for (const float high : {-376.085F, roof}) {
                    quad(side(low, z0), side(high, z0), side(high, z1), side(low, z1));
                    low = high;
                }
                start = end;
            }
        }
        // Four strips around the relocated light well. The rim is inset by
        // less than 0.01 units so rounding never leaves a slit to the sky.
        const auto cover = [&](float x, float z) {
            return stone(x, roof, z, 1, -1, (x - west) / 180.0F, (z - mouth) / 400.0F);
        };
        const auto slab = [&](float a, float b, float z0, float z1) {
            quad(cover(a, z0), cover(b, z0), cover(b, z1), cover(a, z1));
        };
        slab(west, east, mouth, -1202.31F);
        slab(west, -99.39F, -1202.31F, -1122.32F);
        slab(-19.40F, east, -1202.31F, -1122.32F);
        slab(west, east, -1122.32F, back);
        // Use the surrounding rock material. Follow the perimeter in V and the
        // length of the tunnel in U, so even the underside has texture.
        const auto &shell = PassageShell();
        for (const auto &face : shell.Faces) {
            const auto &a = shell.Points[face[0]], &b = shell.Points[face[1]], &c = shell.Points[face[2]];
            float normal[3];
            for (int k = 0; k < 3; ++k) {
                const int i = (k + 1) % 3, j = (k + 2) % 3;
                normal[k] = float((b[i] - a[i]) * (c[j] - a[j]) - (b[j] - a[j]) * (c[i] - a[i]));
            }
            const float len = std::hypot(normal[0], normal[1], normal[2]);
            if (len < 1.0F) continue;
            for (auto &n : normal) n /= len;
            for (const auto i : face) {
                const auto &[x,y,z] = shell.Points[i];
                const float u = (i / 13) / 11.0F;
                const float v = (i % 13) / 12.0F;
                auto p = stone(x, y, z, 0, 1, u, v);
                const float light = 0.85F + 0.26F * normal[1] - 0.13F * normal[0] - 0.08F * normal[2];
                const float glow = std::max(0.0F, 1.0F - std::fabs(z + 1162.0F) / 240.0F);
                const float tint = 0.86F + 0.018F * ((i * 17U) % 13U);
                constexpr float rock[] = {96, 114, 147};
                for (int k = 0; k < 3; ++k) {
                    p.Normal[k] = static_cast<int8_t>(std::lround(127 * normal[k]));
                    p.Colour[k] = static_cast<uint8_t>(std::clamp(rock[k] * light * tint + 53 * glow, 0.0F, 255.0F));
                }
                extra.push_back(p);
            }
        }

    }
}

// The archway's wall drawn as the north wall's rock round it: the draw holding the rim's corners, the wall a fan
// of its own triangles over them; the texture laid as the wall's triangle at the west foot lays it (moved by
// whole repeats to sit in the coordinates' range), each corner's colour the nearest corner's of the wall
std::vector<RoomVertex> ArchWall(Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *const (&bindings)[4],
                                 const Oot3dNativeGame::Oot3dPicaVulkanDrawPlan &plan, size_t existing) {
    const auto positions = bindings[0]->ResolvedBytes();
    const auto read = [&](size_t i) {
        RoomVertex v{};
        std::memcpy(v.Position, positions.data() + i * 12U, 12U);
        std::memcpy(v.Normal, bindings[1]->ResolvedBytes().data() + i * 3U, 3U);
        std::memcpy(v.Colour, bindings[2]->ResolvedBytes().data() + i * 4U, 4U);
        std::memcpy(v.Uv, bindings[3]->ResolvedBytes().data() + i * 4U, 4U);
        return v;
    };
    const auto closeTo = [](const float *p, const std::array<float, 3> &q, float within) {
        return std::fabs(p[0] - q[0]) < within && std::fabs(p[1] - q[1]) < within && std::fabs(p[2] - q[2]) < within;
    };
    // The rim's corners, as drawn
    std::array<RoomVertex, kArchRimDrawn.size()> rim{};
    for (size_t r = 0; r < kArchRimDrawn.size(); ++r) {
        bool seen = false;
        for (size_t i = 0; i < existing && !seen; ++i) {
            float p[3];
            std::memcpy(p, positions.data() + i * 12U, 12U);
            if (closeTo(p, kArchRimDrawn[r], 1.0F)) rim[r] = read(i), seen = true;
        }
        if (!seen) return {};
    }
    // The wall's triangle at the west foot (all three corners on the wall's face, one of them the foot)
    const auto indices = plan.ResolvedIndexBytes();
    std::array<RoomVertex, 3> face{};
    bool faced = false;
    for (size_t i = 0; i + 6U <= indices.size() && i / 2U + 3U <= plan.VertexCount && !faced; i += 6U) {
        uint16_t t[3];
        std::memcpy(t, indices.data() + i, sizeof(t));
        bool onFace = true, foot = false;
        for (int k = 0; k < 3 && onFace; ++k) {
            const int64_t at = int64_t(t[k]) + plan.BaseVertex;
            if (at < 0 || size_t(at) >= existing) { onFace = false; break; }
            face[k] = read(size_t(at));
            onFace = face[k].Position[2] <= -2295.0F && face[k].Position[2] >= -2301.0F && face[k].Position[0] < -180.0F &&
                     face[k].Normal[2] > 64;
            foot = foot || closeTo(face[k].Position, kArchRimDrawn[0], 1.0F);
        }
        faced = onFace && foot;
    }
    if (!faced) return {};
    // s and t as affine functions of x and y from that triangle
    const double x0 = face[0].Position[0], y0 = face[0].Position[1];
    const double dx1 = face[1].Position[0] - x0, dy1 = face[1].Position[1] - y0;
    const double dx2 = face[2].Position[0] - x0, dy2 = face[2].Position[1] - y0;
    const double det = dx1 * dy2 - dx2 * dy1;
    if (std::fabs(det) < 1.0) return {};
    double coeff[2][3];   // s or t = c0 + c1 x + c2 y
    for (int c = 0; c < 2; ++c) {
        const double v0 = face[0].Uv[c], d1 = face[1].Uv[c] - v0, d2 = face[2].Uv[c] - v0;
        coeff[c][1] = (d1 * dy2 - d2 * dy1) / det;
        coeff[c][2] = (dx1 * d2 - dx2 * d1) / det;
        coeff[c][0] = v0 - coeff[c][1] * x0 - coeff[c][2] * y0;
    }
    std::array<double, kArchRimDrawn.size()> s{}, t{};
    double low[2] = {1e30, 1e30}, high[2] = {-1e30, -1e30};
    for (size_t r = 0; r < rim.size(); ++r) {
        s[r] = coeff[0][0] + coeff[0][1] * rim[r].Position[0] + coeff[0][2] * rim[r].Position[1];
        t[r] = coeff[1][0] + coeff[1][1] * rim[r].Position[0] + coeff[1][2] * rim[r].Position[1];
        low[0] = std::min(low[0], s[r]), high[0] = std::max(high[0], s[r]);
        low[1] = std::min(low[1], t[r]), high[1] = std::max(high[1], t[r]);
    }
    // Whole repeats (32768: one, as the room's coordinates count) off, to begin at or above 0 where it fits
    double shift[2];
    for (int c = 0; c < 2; ++c) {
        shift[c] = -std::floor(low[c] / 32768.0) * 32768.0;
        if (high[c] + shift[c] > 32767.0) shift[c] = -std::round((low[c] + high[c]) * 0.5 / 32768.0) * 32768.0;
    }
    std::array<RoomVertex, kArchRimDrawn.size()> corner{};
    for (size_t r = 0; r < rim.size(); ++r) {
        corner[r] = rim[r];
        corner[r].Normal[0] = 0, corner[r].Normal[1] = 0, corner[r].Normal[2] = 127;
        corner[r].Uv[0] = static_cast<int16_t>(std::clamp(std::lround(s[r] + shift[0]), -32768L, 32767L));
        corner[r].Uv[1] = static_cast<int16_t>(std::clamp(std::lround(t[r] + shift[1]), -32768L, 32767L));
        // Its colour: the nearest corner's on the wall's face (the rim's own may be the corridor's side's)
        float best = 1e30F;
        for (size_t i = 0; i < existing; ++i) {
            const RoomVertex v = read(i);
            if (v.Position[2] > -2295.0F || v.Position[2] < -2301.0F || v.Normal[2] < 64) continue;
            const float d = std::hypot(v.Position[0] - rim[r].Position[0], v.Position[1] - rim[r].Position[1]);
            if (d < best) best = d, std::memcpy(corner[r].Colour, v.Colour, 4U);
        }
    }
    // The fan, each triangle turned as the wall's own (its corners' turn seen from the room)
    const double faceTurn = dx1 * dy2 - dx2 * dy1;
    std::vector<RoomVertex> out;
    for (size_t r = 1; r + 1 < corner.size(); ++r) {
        const auto &a = corner[0], &b = corner[r], &c = corner[r + 1];
        const double turn = double(b.Position[0] - a.Position[0]) * double(c.Position[1] - a.Position[1]) -
                            double(b.Position[1] - a.Position[1]) * double(c.Position[0] - a.Position[0]);
        out.push_back(a);
        if ((turn > 0.0) == (faceTurn > 0.0)) out.push_back(b), out.push_back(c);
        else out.push_back(c), out.push_back(b);
    }
    return out;
}

} // namespace

// Native one-point camera 4020 has absolute castle coordinates. Relocate
// its three absolute keys, once, in private Field-only scratch. No changes
// to the source table, Field gameplay view or native castle encounters.
void VrTrialsLift(oot3d::recomp::a32::MemoryBus &memory, uint32_t camera) {
    uint32_t keys = 0U, count = 0U, target = 0U;
    uint16_t id = 0U;
    constexpr uint32_t castle = 0x005399B0U;
    if (!gField.BlockActor || !gCollisionRegion || VrCurrentScene(memory) != kFieldScene ||
        !memory.Read16(camera + 0x1B0U, &id) || id != 4020 ||
        !memory.Read32(camera + 0xF0U, &target) || target != gField.BlockActor ||
        !memory.Read32(camera, &count) || count != 4U ||
        !memory.Read32(camera + 4U, &keys) || keys != castle) return;
    const auto field = FieldPlace();
    constexpr uint32_t copy = kTrialsCollisionBase;
    for (uint32_t i = 0U; i < 4U * 40U; i += 4U) {
        uint32_t word = 0U;
        if (!memory.Read32(keys + i, &word) || !memory.Write32(copy + i, word)) return;
    }
    // Rotate the absolute keys 180 degrees, from east to west. Key 2 is relative.
    for (const auto index : {0U, 1U, 3U}) {
        for (const auto vector : {16U, 28U}) {
            const auto p = copy + 40U * index + vector;
            uint32_t a = 0U, b = 0U, c = 0U;
            if (!memory.Read32(p, &a) || !memory.Read32(p + 4U, &b) || !memory.Read32(p + 8U, &c)) return;
            const float x = std::bit_cast<float>(a) + 1212.0F, z = std::bit_cast<float>(c) + 840.0F;
            const float y = std::bit_cast<float>(b) + 240.0F;
            if (!memory.Write32(p, std::bit_cast<uint32_t>(field.X - x)) ||
                !memory.Write32(p + 4U, std::bit_cast<uint32_t>(field.Y + y + 16.0F)) ||
                !memory.Write32(p + 8U, std::bit_cast<uint32_t>(field.Z - z))) return;
        }
    }
    if (memory.Write32(camera + 4U, copy) && Trace())
        std::fprintf(stderr, "TRIAEVUM_VR trials: native lift aligned to the Field\n");
}


bool VrTrialsHoldRooms() { return gHoldRooms.load(std::memory_order_relaxed); }

void SetTrialGuardSource(const std::filesystem::path &romfs, uint64_t offset, uint64_t size) {
    gGuardSource = {romfs, offset, size};
}

bool VrKnightsActive() {
    return !gCrypt.Out && gCrypt.Ground.Group == kGuardGroup && gCrypt.Ground.Step == GroundState::Phase::Fight;
}

static KnightDuel *FindKnight(uint32_t actor) {
    if (actor && VrKnightsActive())
        for (auto &guard : gCrypt.Ground.Knights)
            if (guard.Actor == actor) return &guard;
    return nullptr;
}

// ChargeDamage has already checked the actual sword receiver, effect, magic
// payment and damage. Only the next En_Ik update can consume that charge.
void KnightCharge(uint32_t actor, int tier) {
    if (auto *guard = FindKnight(actor)) {
        guard->Charge = std::clamp(tier, 0, 2);
        guard->ChargeTick = guard->Tick + 1;
    }
}

uint32_t KnightAttacker(unsigned index, uint32_t player, bool raised) {
    if (index >= gCrypt.Ground.Knights.size()) return 0;
    auto &duel = gCrypt.Ground.Knights[index];
    duel.GuardAge = raised ? duel.GuardAge + 1 : 0;
    return raised && duel.Quad && !duel.Deflected && player == gCrypt.Player &&
           !gCrypt.Out && gCrypt.Ground.Step == GroundState::Phase::Fight ? duel.Actor : 0;
}

bool KnightShield(uint32_t actor, float advance, float coverage) {
    auto *guard = FindKnight(actor);
    if (!guard) return false;
    auto &duel = *guard;
    const bool parry = duel.GuardAge <= 12 || advance >= 0.055F;
    duel.Deflected = true;
    // First pull the spear back, then either stagger or cut across Link's guard.
    duel.Parried = parry;
    duel.Recoil = 5;
    duel.Recovery = parry ? 30 : 10;
    // After two successive held blocks, press the exposed side instead
    // of stepping back and forth into the same stationary guard. Link can
    // turn the shield to cover it. A parry breaks this sequence.
    duel.Blocks = parry ? 0 : duel.Blocks + 1;
    if (duel.Blocks == 1) duel.Flank *= -1;
    if (duel.Blocks >= 2) {
        if (std::abs(coverage) > 3) duel.Flank = coverage > 0 ? -1 : 1;
        if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR knight: flank %d coverage %.1f tick %u\n",
                                  duel.Flank, coverage, duel.Tick);
    }
    if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR knight: %s age %u advance %.3f tick %u\n",
                             parry ? "parry" : "block", duel.GuardAge, advance, duel.Tick);
    return parry;
}

namespace {
// Work in the same world-space matrices used to skin the guard. His arm
// lengths and grip are measured in the fitted CMB's local units.
struct SpearVec {
    float x, y, z;
    SpearVec operator+(SpearVec b) const { return {x+b.x, y+b.y, z+b.z}; }
    SpearVec operator-(SpearVec b) const { return {x-b.x, y-b.y, z-b.z}; }
    SpearVec operator*(float k) const { return {x*k, y*k, z*k}; }
    float dot(SpearVec b) const { return x*b.x + y*b.y + z*b.z; }
    SpearVec cross(SpearVec b) const { return {y*b.z-z*b.y, z*b.x-x*b.z, x*b.y-y*b.x}; }
    float length() const { return std::sqrt(dot(*this)); }
    SpearVec unit() const { return *this * (1.0F / std::max(0.00001F, length())); }
};
struct SpearBone {
    SpearVec x, y, z, origin;
    // Blend the two primary axes, then rebuild a rigid frame to avoid
    // shrinking the equipment during the transition.
    void aim(SpearVec axis, SpearVec normal, float mix) {
        x = (x*(1-mix) + axis*mix).unit();
        z = x.cross(y*(1-mix) + normal*mix).unit();
        y = z.cross(x);
    }
};
float SpearEase(float t) {
    t = std::clamp(t, 0.0F, 1.0F);
    return t*t*(3-2*t);
}

void PoseSpear(Memory &m, uint32_t socket, const KnightDuel &duel) {
    if (duel.Blend <= 0) return;
    const uint32_t base = socket - 14*48;
    SpearBone bones[15]{};
    float scale = 0;
    for (int id : {0,3,5,6,7,10,11,12}) {
        float a[12];
        for (unsigned i = 0; i < 12; ++i) {
            uint32_t bits = 0;
            if (!m.Read32(base + 48*id + 4*i, &bits)) return;
            a[i] = std::bit_cast<float>(bits);
            if (!std::isfinite(a[i])) return;
        }
        auto &b = bones[id];
        b = {{a[0],a[4],a[8]}, {a[1],a[5],a[9]}, {a[2],a[6],a[10]}, {a[3],a[7],a[11]}};
        if (!id) scale = b.x.length();
        if (!(scale > 0.009F && scale < 0.016F) || std::abs(b.x.length()-scale) > 0.001F) return;
        b.x = b.x.unit();
        b.y = b.y.unit();
        b.z = b.z.unit();
    }
    float x, z;
    if (!ReadXZ(m, duel.Actor, &x, &z)) return;
    const float mix = duel.Blend, reach = duel.Extension;
    const SpearVec up{0,1,0}, front = bones[0].z, side = bones[0].x;
    auto &chest = bones[3];
    const float lean = reach*(duel.Lunge ? 0.44F : 0.23F) - 0.06F;
    const SpearVec spine = (up + front*lean).unit();
    const SpearVec shoulders = (side + front*(0.48F - reach*0.76F)).unit();
    chest.aim(spine, shoulders.cross(spine).unit(), mix);

    // Solve the elbows in a plane through each shoulder and wrist. Keep
    // the free fist up during the draw, then pull it back for balance.
    for (int id : {5,10}) {
        const bool weapon = id == 10;
        const float sign = weapon ? -1.0F : 1.0F;
        auto &upper = bones[id], &lower = bones[id+1], &hand = bones[id+2];
        upper.origin = chest.origin + (chest.x*1562 - chest.y*100 + chest.z*(sign*1089))*scale;
        const float a = (weapon ? 799 : 807)*scale, b = (weapon ? 1079 : 1071)*scale;
        const SpearVec goal = weapon ? front*(-9 + 28*reach) + up*(-10 + 3*reach) + side*(3*reach)
                                     : front*(12 - 13*reach) + up*(-4 - 7*reach) + side*(-9 + 7*reach);
        const SpearVec arm = (hand.origin-upper.origin)*(1-mix) + goal*mix;
        const SpearVec axis = arm.unit();
        const float distance = std::clamp(arm.length(), b-a+0.1F, a+b-0.25F);
        const float along = (a*a - b*b + distance*distance)/(2*distance);
        const SpearVec pole = (lower.origin-upper.origin)*(1-mix) + (side*(sign*0.60F)-up-front*0.45F)*mix*8;
        const SpearVec bend = (pole-axis*axis.dot(pole)).unit();
        lower.origin = upper.origin + axis*along + bend*std::sqrt(std::max(0.0F,a*a-along*along));
        hand.origin = upper.origin + axis*distance;
        const SpearVec across = (up + side*sign).unit();
        upper.aim((lower.origin-upper.origin).unit(), (upper.y*(1-mix)+across*mix).unit(), 1);
        lower.aim((hand.origin-lower.origin).unit(), upper.y, 1);
        if (!weapon) {
            hand.aim((front+up*0.6F-side*0.6F).unit(), side, mix);
            continue;
        }
        // Local -Z runs down the shaft. Point inwards from the weapon
        // shoulder to the fixed line chosen before the step.
        // Counter the hip's lateral motion during the step. The aim line
        // belongs to the planted stance, independent of Link's later movement.
        const SpearVec aim{x, kFloor+45.0F, z};
        const float length = 5345*scale;
        const float lateral = std::clamp((aim-hand.origin).dot(side)/length, -0.45F, 0.45F);
        const float rise = std::clamp((aim.y-hand.origin.y+396*scale)/length, -0.3F, 0.3F);
        const SpearVec point = front*std::sqrt(1-lateral*lateral-rise*rise) + side*lateral + up*rise;
        const SpearVec grip = (point*point.y-up).unit();
        hand.aim(grip, grip.cross(point), mix);
        bones[13] = bones[14] = hand;
    }
    // Reject a degenerate blend before writing any of the actor's palette.
    constexpr int joints[] = {3,5,6,7,10,11,12,13,14};
    for (int id : joints)
        if (!(bones[id].y.dot(bones[id].y) > 0.99F)) return;
    for (int id : joints) {
        const auto &b = bones[id];
        const float a[] = {scale*b.x.x,scale*b.y.x,scale*b.z.x,b.origin.x,
                           scale*b.x.y,scale*b.y.y,scale*b.z.y,b.origin.y,
                           scale*b.x.z,scale*b.y.z,scale*b.z.z,b.origin.z};
        for (unsigned i = 0; i < 12; ++i)
            (void)m.Write32(base + 48*id + 4*i, std::bit_cast<uint32_t>(a[i]));
    }
}
} // namespace


// Both the spear and the actor's weapon socket share the right hand's transform.
// Set the points before the game's quad setter computes its two midpoints.
// The trail gets the same endpoints. Never change the shared axe constants.
static void KnightSpear(uint32_t pc, const oot3d::recomp::a32::GuestState &state, Memory &m, KnightDuel &duel) {
    const uint32_t matrix = state.r[6];
    if (pc == kKnightQuad) PoseSpear(m, matrix, duel);
    float rows[3][4];
    for (unsigned i = 0; i < 12; ++i) {
        uint32_t bits = 0;
        if (!m.Read32(matrix + 4*i, &bits) || !std::isfinite(std::bit_cast<float>(bits))) return;
        rows[i/4][i%4] = std::bit_cast<float>(bits);
    }
    const auto point = [&](uint32_t at, float across, float along) {
        for (const auto &row : rows) {
            const float value = row[0]*(396 + across) - row[1]*62 + row[2]*along + row[3];
            (void)m.Write32(at, std::bit_cast<uint32_t>(value));
            at += 4;
        }
    };
    if (pc == kKnightQuad) {
        // Only the leading section can stab. A brush with the shaft
        // while stepping past the player must not become a thrust hit.
        const float from = duel.Straight ? -3350.0F : -350.0F;
        point(duel.Actor + 0xECC, -150, from);
        point(duel.Actor + 0xED8, -240, -5345);
        point(duel.Actor + 0xEE4,  150, from);
        point(duel.Actor + 0xEF0,  240, -5345);
        if (Trace() && duel.Straight && duel.Blend > 0) {
            const float yaw = static_cast<int16_t>(duel.Aim) * (3.14159265F/32768);
            float x, z;
            if (ReadXZ(m, duel.Actor, &x, &z)) {
                const auto tip = [&](int i) { return rows[i][3]+396*rows[i][0]-62*rows[i][1]-5345*rows[i][2]; };
                const float dx = tip(0)-x, dz = tip(2)-z;
                std::fprintf(stderr, "TRIAEVUM_VR knight: point tick %u reach %.1f side %.1f y %.1f body %.1f %.1f aim %04X live %d\n",
                             duel.Tick, dx*std::sin(yaw)+dz*std::cos(yaw), dx*std::cos(yaw)-dz*std::sin(yaw),
                             tip(1)-kFloor, x, z, duel.Aim, duel.Active);
            }
        }
        if (!duel.Quad && Trace()) std::fprintf(stderr, "TRIAEVUM_VR knight: spear quad\n");
        duel.Quad = true;
    } else {
        point(state.r[13] + 0x4C, 0, -350);
        point(state.r[13] + 0x58, 0, -5345);
        if (!duel.Trail && Trace()) std::fprintf(stderr, "TRIAEVUM_VR knight: spear trail\n");
        duel.Trail = true;
    }
}

// Choose the native attack setup for this actor only. The original tests
// frame parity, which can stay constant when updating every other frame.
uint32_t KnightAttackChoice(uint32_t pc, oot3d::recomp::a32::GuestState &state, Memory &m) {
    auto *guard = FindKnight(state.r[4]);
    uint32_t update = 0;
    if (!guard || !guard->Alert || !guard->Health ||
        !m.Read32(guard->Actor + 0x13C, &update) || update != kKnightUpdate) return 0;
    auto &duel = *guard;
    // The straight attacks use the planted step of clip 0. The arm,
    // point, travel, hit window and recovery are controlled below.
    // From the third hit alternate a sidestepping sweep with the thrust.
    // Keep lunges for distant targets so a sweep cannot whiff at long range.
    const bool mix = duel.Health <= 18 && duel.Range < 99 && (duel.Pattern++ % 2 == 0);
    const bool sweep = mix || duel.Range < 42 || (duel.Blocks % 3 == 2 && duel.Range < 99);
    if (mix) duel.Flank *= -1;
    duel.Straight = !sweep;
    duel.Lunge = !sweep && duel.Range >= 99;
    duel.Blend = duel.Extension = 0;
    duel.Finished = duel.Active = duel.Spent = false;
    (void)m.Read16(duel.Actor + 0x92, &duel.Aim);
    if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR knight: choose %s tick %u range %.1f\n",
                             sweep ? "sweep" : duel.Lunge ? "lunge" : "thrust", duel.Tick, duel.Range);
    if (pc == kKnightWalkChoice) return sweep ? 0x3E9DE0 : 0x3E9D90;
    state.r[6] = 6; // mov r6, #6 in the skipped ready selector
    return sweep ? 0x10B834 : 0x10B7E8;
}

void ApplyKnightHook(uint32_t pc, oot3d::recomp::a32::GuestState &state, Memory &m) {
    const bool weapon = pc == kKnightQuad || pc == kKnightTrail;
    const uint32_t actor = state.r[weapon ? 7 : pc == kKnightUpdate ? 0 : 4];
    auto *guard = FindKnight(actor);
    if (!guard) return;
    auto &duel = *guard;
    uint16_t id = 0;
    uint32_t update = 0;
    if (!m.Read16(actor, &id) || id != 0x113 || !m.Read32(actor + 0x13C, &update) || update != kKnightUpdate) return;
    if (pc == kKnightHit) {
        // Native damage branch only, after blocks and immune effects. Three
        // HP per hit puts En_Ik's armour break (<=10) at the sixth hit.
        uint8_t damage = 0;
        if (m.Read8(actor + 0xB8, &damage) && damage) {
            const unsigned hits = 1 + (duel.ChargeTick == duel.Tick ? duel.Charge : 0);
            (void)m.Write8(actor + 0xB8, static_cast<uint8_t>(3 * hits));
            if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR knight: %08X hit x%u at %u HP\n", actor, hits, duel.Health);
        }
        duel.Charge = 0;
        return;
    }
    if (pc == kKnightDamage) {
        // Only En_Ik's direct strike, after the game's invincibility check.
        // Leave damage reductions, fairies and defeat to the normal health path.
        if (state.r[14] == 0x100F40 && state.r[1] == static_cast<uint32_t>(-64)) {
            state.r[1] = static_cast<uint32_t>(duel.Health <= 9 ? -128 : -112);
            if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR knight: strike %d tick %u\n",
                                     static_cast<int32_t>(state.r[1]), duel.Tick);
        }
        return;
    }
    if (pc == kKnightSweepStep) {
        // The sweep writes its own speed inside its action.
        const float rate = duel.Deflected ? 0.0F : duel.Health <= 9 ? 1.25F : 1.0F;
        (void)m.Write32(actor + 0x1E4, std::bit_cast<uint32_t>(rate));
        return;
    }
    if (weapon) return KnightSpear(pc, state, m, duel);
    uint8_t phase = 0, hp = 0, active = 0;
    uint32_t action = 0;
    float x, z, px, pz;
    if (!m.Read8(actor + 0xE0C, &phase) || !m.Read8(actor + 0xB7, &hp) ||
        !m.Read8(actor + 0xE12, &active) || !m.Read32(actor + 0xE1C, &action) ||
        !ReadXZ(m, actor, &x, &z) || !ReadXZ(m, gCrypt.Player, &px, &pz)) return;
    const float range = std::hypot(px-x, pz-z);
    const auto set = [&](uint32_t field, float value) {
        (void)m.Write32(actor + field, std::bit_cast<uint32_t>(value));
    };
    const auto impulse = [&](float ahead, float side) {
        uint16_t floor = 0;
        uint32_t bx = 0, bz = 0;
        if (!(range > 1) || !m.Read16(actor + 0x90, &floor) || (floor & 9) != 1 ||
            !m.Read32(actor + 0xA4, &bx) || !m.Read32(actor + 0xAC, &bz)) return;
        const float dx = (px-x)/range, dz = (pz-z)/range;
        const float sx = std::bit_cast<float>(bx), sz = std::bit_cast<float>(bz);
        if (!(std::hypot(sx, sz) < 1)) return;
        set(0xA4, sx + ahead*dx - side*dz);
        set(0xAC, sz + ahead*dz + side*dx);
    };
    if (pc == kKnightMoved) {
        if (duel.Steering) {
            (void)m.Write16(actor + 0x92, duel.Yaw);
            (void)m.Write32(actor + 0x98, duel.Distance);
            duel.Steering = false;
        }
        if (phase == 6 && duel.Straight) {
            // Read AT_HIT before En_Ik consumes it here. Let the native
            // hit resolve once, then keep the follow-through harmless.
            uint8_t flags = 0;
            uint32_t target = 0;
            if (m.Read8(actor + 0xE9C, &flags) && (flags & 2) &&
                m.Read32(actor + 0xE90, &target) && target == gCrypt.Player) {
                duel.Spent = true;
                if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR knight: landed tick %u\n", duel.Tick);
            }
            if (duel.Spent) duel.Active = false;
            (void)m.Write16(actor + 0x36, duel.Aim);
            (void)m.Write16(actor + kActorShapeYaw, duel.Aim);
            (void)m.Write8(actor + 0xE12, duel.Active && !duel.Deflected ? 1 : 0);
        }
        if ((duel.Deflected || duel.Finished) && phase == 6) {
            (void)m.Write8(actor + 0xE12, 0);
            if (!duel.Recovery) {
                duel.Straight = duel.Finished = false;
                duel.Blend = duel.Extension = 0;
                // End the interrupted attack at the native decision action.
                // Never play the blow through the shield or resume its second hit.
                (void)m.Write8(actor + 0xE13, 0);
                (void)m.Write8(actor + 0xE0C, 4);
                (void)m.Write32(actor + 0xE1C, 0x10B758);
                if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR knight: reset tick %u range %.1f\n", duel.Tick, range);
            }
        }
        return;
    }
    if (duel.Tick++ == 0 && hp == 30) {
        (void)m.Write8(actor + 0xB7, 27);
        hp = 27;
    }
    if (hp < duel.Health) duel.Alert = true;
    if (Trace() && (phase != duel.Phase || hp != duel.Health || duel.Tick % 30 == 0 || active == 1 || duel.Deflected)) {
        uint16_t life = 0;
        (void)m.Read16(kSaveContext + 0x44, &life);
        std::fprintf(stderr, "TRIAEVUM_VR knight: tick %u phase %u action %08X hp %u range %.1f weapon %u LinkHP %u stagger %u\n",
                     duel.Tick, phase, action, hp, range, active, life, duel.Recovery);
    }
    if (phase != duel.Phase) {
        duel.Steps = 0;
        if (duel.Phase == 6 && !duel.Deflected) duel.Blocks = 0;
        if (phase != 6) {
            duel.Deflected = duel.Straight = duel.Finished = duel.Active = false;
            duel.Blend = duel.Extension = 0;
            duel.Recoil = duel.Recovery = 0;
        }
    }
    duel.Range = range;
    duel.Phase = phase;
    duel.Health = hp;
    if (!hp) return;
    const bool enraged = hp <= 9;
    // Only this spear's AT toucher. Seven hearts, eight in the last half.
    // Double defence and other player-side reductions remain native.
    (void)m.Write8(actor + 0xE8C + 0x1D, enraged ? 128 : 112);
    // Start walking immediately. During patrol, supply a waypoint only for
    // this actor's walk action. Restore its real Link measurements afterwards.
    if (phase == 3) set(0x1E4, 2.0F);
    if (!duel.Alert && phase == 5 && action == 0x3E9BE4) {
        uint16_t facing = 0;
        if (!m.Read16(actor + kActorShapeYaw, &facing)) return;
        const float yaw = static_cast<int16_t>(facing) * (3.14159265F / 32768);
        const float forward = std::sin(yaw)*(px-x) + std::cos(yaw)*(pz-z);
        // The rectangular central floor is unobstructed. Exclude the corridor
        // and the recesses behind its wall even when close to the doorway.
        if (pz < -1520 && range < 300 && forward > 0.642788F*range) {
            duel.Alert = true;
            if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR knight: sight tick %u range %.1f cosine %.2f\n",
                                      duel.Tick, range, forward / range);
        } else {
            if (x > 65) duel.Patrol = -1;
            if (x < -205) duel.Patrol = 1;
            if (m.Read16(actor + 0x92, &duel.Yaw) && m.Read32(actor + 0x98, &duel.Distance)) {
                const float course = std::atan2((duel.Patrol > 0 ? 90.0F : -230.0F) - x, -1940.0F - z);
                (void)m.Write16(actor + 0x92, static_cast<uint16_t>(std::lround(course * 32768 / 3.14159265F)));
                set(0x98, 450);
                duel.Steering = true;
                set(0x6C, 1.8F);
                set(0x1E4, 1.25F);
            }
            return;
        }
    }
    if (duel.Deflected && duel.Recovery) {
        // Re-sample the current animation towards its wind-up. Zero speed
        // keeps native frame events from replaying during hit stop.
        set(0x1E4, 0);
        set(0x6C, 0);
        duel.Active = false;
        if (duel.Straight) {
            duel.Extension = std::max(0.0F, duel.Extension - 0.24F);
            duel.Blend = SpearEase(duel.Recovery/6.0F);
        }
        if (duel.Recoil) {
            uint32_t bits = 0;
            if (m.Read32(actor + 0x1E0, &bits)) {
                const float frame = std::bit_cast<float>(bits);
                const float back = action == 0x11C7E0 ? 2.0F : 1.2F;
                set(0x1E0, std::max(0.0F, frame - back));
                if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR knight: recoil tick %u frame %.1f\n", duel.Tick, frame);
            }
            impulse(duel.Parried ? -3.8F : -2.4F, 0);
            --duel.Recoil;
        } else if (!duel.Parried) {
            impulse(0, duel.Flank * (duel.Blocks >= 2 ? 6.0F : 4.0F));
        }

        --duel.Recovery;
        return;
    }
    if (phase == 7 || phase == 8) set(0x1E4, enraged ? 2.3F : 1.9F);
    if (phase == 5 && action == 0x3E9BE4) {
        // Pivot before advancing. Walking at chase speed with the original
        // 0x320 turn limit sent a close pursuer into a wide orbit.
        uint16_t facing = 0, target = 0;
        if (!m.Read16(actor + 0x36, &facing) || !m.Read16(actor + 0x92, &target)) return;
        const int delta = static_cast<int16_t>(target - facing);
        const bool turning = std::abs(delta) > 0x1800;
        // Start the longer attack before walking into stabbing distance.
        // Only this walk action sees the adjusted selection distance.
        if (!turning && range >= 99 && range < 150 && m.Read32(actor + 0x98, &duel.Distance)) {
            duel.Steering = true;
            duel.Yaw = target;
            set(0x98, 85);
        }
        (void)m.Write16(actor + 0x36, static_cast<uint16_t>(facing + std::clamp(delta, -0x1000, 0x1000)));
        set(0x6C, turning ? 0.0F : enraged ? 5.6F : 4.6F);
        set(0x1E4, turning ? 1.1F : enraged ? 1.9F : 1.6F);
    } else if (phase == 6 && duel.Straight && action == 0x11C7E0) {
        const unsigned step = ++duel.Steps;
        const unsigned draw = (duel.Lunge ? 17U : 10U) - (enraged ? 2U : 0U);
        const unsigned drive = duel.Lunge ? 9U : 5U;
        const unsigned peak = draw + drive;
        const unsigned end = peak + (duel.Lunge ? 23U : 13U) - (enraged ? 3U : 0U);
        // Track during the tell only. Native forward movement then uses a
        // fixed yaw, so crossing the point after commitment evades it.
        if (step + 3 < draw) {
            uint16_t target = 0;
            if (m.Read16(actor + 0x92, &target)) {
                const int delta = static_cast<int16_t>(target - duel.Aim);
                duel.Aim += std::clamp(delta, -0x600, 0x600);
            }
        }
        const float t = (float(step)-draw)/drive;
        const float attack = SpearEase(t);
        const float retract = SpearEase((float(step)-peak-2)/(duel.Lunge ? 12 : 7));
        duel.Extension = attack*(1-retract);
        duel.Blend = SpearEase(step/6.0F)*SpearEase((float(end)-step)/7);
        if (step == draw) duel.ReleaseSound = true;
        duel.Active = step > draw && step <= peak + 1;
        duel.Finished = step >= end;
        // Push off the back foot, then brake as the lead foot plants.
        const float stride = (duel.Lunge ? 65.7F : 7.0F)*(attack-SpearEase(t-1.0F/drive));
        set(0x6C, stride);
        // Use only the weight shift and plant, ending before the native
        // ground impact event. Draw the lead foot back on recovery.
        set(0x1E0, (6*SpearEase(float(step)/draw) + 16*attack)*(1-retract));
        set(0x1E4, 0);
    } else if (phase == 6 && action == 0x136FC8) {
        if (duel.Steps++ < 4 && range < 105) impulse(range < 46 ? -2.5F : 0, duel.Flank*2.8F);
    }
}

void ApplyVrTrialsCollision(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    if (pc != kSceneCommandCollision) return;
    const uint32_t base = state.r[0], play = state.r[1], command = state.r[2];
    uint16_t sceneBits = 0xFFFFU;
    if (!memory.Read16(play + 0x104U, &sceneBits)) return;
    gRoomChanged = false;
    // Dampé's grave as the trials' (into the hole, or a test warp with TRIAEVUM_VR_TRIALS_TEST_HALL)
    if (static_cast<int16_t>(sceneBits) != kGraveScene || !(gToTrials || TestHall()) || !gCollisionRegion || !RoomChangesOn())
        return;
    ChangeRoomCollision(base, command, memory);
}

// En_Item00 refills are small rigid meshes. A bad vertex can turn a single
// triangle into a sheet across both eyes for the whole life of the drop.
// Bound the final vertex relative to the pickup, before perspective division.
// This also catches bad fetches on the GPU, after CPU-side bounds checks.
static void GuardTrialPickup(Oot3dNativeGame::Oot3dPicaVulkanDrawPlan &plan) {
    using namespace Fast::Renderer3ds;
    auto &shader = plan.VertexShader;
    const auto &program = shader.TemporalProgram;
    if (!program || !shader.SourceIdentity.Available()) return;
    const auto &hooks = program->Hooks;
    if (!hooks.ValidFor(plan.ResolvedVertexShaderSource()) || !hooks.Has(PicaVertexShaderSemantic::TransformProgram)) return;
    const auto *transform = hooks.TransformProgram();
    if (!transform || transform->ModelFirstUniform != 20 || transform->ViewFirstUniform != 4) return;

    struct Variant {
        std::shared_ptr<const std::string> Source;
        std::shared_ptr<const Oot3dNativeGame::Oot3dPicaTemporalVertexProgram> Program;
        PicaShaderSourceIdentity Identity;
    };
    static std::map<uint64_t, Variant> variants;
    auto [it, added] = variants.try_emplace(shader.SourceIdentity.Id);
    auto &variant = it->second;
    if (added) {
        // The same limit must apply to SpaceWarp's previous position. A 40-unit
        // radius leaves room for the largest rupee and the entire arrow bundle.
        constexpr std::string_view guard = R"glsl(
    {
        vec4 origin = vec4(U.f[20].w, U.f[21].w, U.f[22].w, 1.0);
        vec4 eye = vec4(dot(U.f[4], origin), dot(U.f[5], origin), dot(U.f[6], origin), 1.0);
        vec4 centre = vec4(dot(U.f[0], eye), dot(U.f[1], eye), -dot(U.f[2], eye), dot(U.f[3], eye));
        centre.xy *= vec2(1.0) + U.clip_scale_delta;
        if (U.flip_viewport != 0) centre.y = -centre.y;
        vec4 limit = 40.0 * vec4(length(U.f[0].xyz), length(U.f[1].xyz), length(U.f[2].xyz), length(U.f[3].xyz));
        limit.xy *= abs(vec2(1.0) + U.clip_scale_delta);
        if (!all(lessThanEqual(abs(gl_Position - centre), limit))) gl_Position = centre;
    }
)glsl";
        const auto body = [&](const char *uniform) {
            std::string code(guard);
            for (size_t pos = 0; (pos = code.find("U.", pos)) != std::string::npos; ++pos)
                code.replace(pos, 1, uniform);
            return code;
        };
        auto copy = std::make_shared<Oot3dNativeGame::Oot3dPicaTemporalVertexProgram>(*program);
        auto source = std::make_shared<std::string>(plan.ResolvedVertexShaderSource());
        auto &end = copy->Hooks.Offsets[static_cast<size_t>(PicaVertexShaderHook::MainBodyEnd)];
        const auto current = body("uniforms");
        source->insert(end, current);
        end += current.size();
        copy->Hooks.SourceSize = source->size();
        copy->PreviousMainBody += body("uniforms_previous");
        variant = {source, copy, IdentifyPicaShaderSource(*source)};
    }
    plan.SharedVertexShaderSource = variant.Source;
    shader.TemporalProgram = variant.Program;
    shader.SourceIdentity = variant.Identity;
    shader.StateKey = variant.Identity.Id;
}

void VrTrialsMeshes(Oot3dNativeGame::Oot3dPicaVulkanDrawPlan &plan, oot3d::recomp::a32::MemoryBus &memory) {
    if (!gRoomChanged.load(std::memory_order_relaxed)) return;
    if (plan.CompositionDomain != Oot3dNativeGame::Oot3dPicaCompositionDomain::Scene) return;
    if ((plan.Composition.NativeActorIdentity >> 32U) == kItemDrop) {
        if (VrTrialsHoldRooms() && VrCurrentScene(memory) == kGraveScene) GuardTrialPickup(plan);
        return;
    }
    if (plan.Composition.NativeActorGeometry ||
        !plan.Indexed || !plan.IndicesAre16Bit || plan.Textures.empty() ||
        plan.State.Topology == Oot3dNativeGame::Oot3dPicaPrimitiveTopology::TriangleStrip ||
        plan.State.Topology == Oot3dNativeGame::Oot3dPicaPrimitiveTopology::TriangleFan)
        return;
    if (VrCurrentScene(memory) != kGraveScene) return;
    RepairTrialShadow(plan);
    Oot3dNativeGame::Oot3dPicaVulkanVertexBinding *bindings[4];
    if (!RoomLayout(plan, bindings)) return;
    const size_t existing = bindings[0]->ResolvedBytes().size() / 12U;
    for (int k = 1; k < 4; ++k)
        if (bindings[k]->ResolvedBytes().size() / bindings[k]->ByteStride != existing) return;
    // Made once for each of the room's geometries (its identity, content version and size) and shared from then on
    struct Built {
        bool Changed = false;
        std::shared_ptr<const std::vector<uint8_t>> Bytes[4], Indices;
        uint32_t VertexCount = 0U;
        uint64_t Identity = 0U, IndexVersion = 0U;
    };
    static std::map<std::tuple<uint64_t, uint64_t, uint32_t, uint32_t, size_t>, Built> cache;
    const bool keyed = plan.GeometryIdentityAvailable;
    const auto key = std::make_tuple(plan.GeometryIdentity, plan.GeometryContentVersion, plan.VertexCount,
                                     bindings[0]->SourcePhysicalAddress, existing);
    const auto apply = [&](const Built &built) {
        if (!built.Changed) return;
        for (int k = 0; k < 4; ++k)
            if (built.Bytes[k] != nullptr) {
                bindings[k]->Bytes.clear();
                bindings[k]->SharedBytes = built.Bytes[k];
                bindings[k]->ContentVersion = 0U;
                bindings[k]->ContentVersionAvailable = false;
            }
        if (built.Indices != nullptr) {
            plan.IndexBytes.clear();
            plan.SharedIndexBytes = built.Indices;
            plan.IndexContentVersion = built.IndexVersion;
            plan.IndexContentVersionAvailable = keyed;
            plan.VertexCount = built.VertexCount;
        }
        plan.GeometryIdentity = built.Identity;
        plan.GeometryIdentityAvailable = keyed;
    };
    if (keyed)
        if (const auto found = cache.find(key); found != cache.end()) return apply(found->second);
    Built built;
    // The dais's vertices lowered (as its collision)
    const auto positions = bindings[0]->ResolvedBytes();
    std::vector<uint8_t> moved(positions.begin(), positions.end());
    // The columns share one position buffer with the lintels. Identify it by the
    // six plinths, so nearby wall and floor vertices in other draws stay put.
    unsigned plinths = 0U;
    for (size_t i = 0; i < existing && plinths != 63U; ++i) {
        float p[3];
        std::memcpy(p, positions.data() + i * 12U, 12U);
        if (std::fabs(p[1] - kPlinthTop) < 1.0F) {
            const int column = TrialColumn(p[0], p[1], p[2], true);
            if (column >= 0) plinths |= 1U << column;
        }
    }
    size_t lowered = 0U;
    for (size_t i = 0; i < existing; ++i) {
        float p[3];
        std::memcpy(p, moved.data() + i * 12U, 12U);
        const float y = DaisDropped(p[0], p[1], p[2]);
        const int column = plinths == 63U ? TrialColumn(p[0], p[1], p[2], true) : -1;
        if (y == p[1] && column < 0) continue;
        if (column >= 0) MoveTrialColumn(column, p[0], p[2]);
        p[1] = y;
        std::memcpy(moved.data() + i * 12U, p, 12U);
        ++lowered;
    }
    // The archway's wall, on the draw that holds its rim
    auto wall = ArchWall(bindings, plan, existing);
    const bool arch = !wall.empty();
    if (lowered != 0U || !wall.empty()) {
        static uint64_t serial = 0x5452494C524F4F4DULL;   // "TRILROOM"
        built.Changed = true;
        built.Identity = (plan.GeometryIdentity * 0x9E3779B97F4A7C15ULL) ^ (++serial * 0xFF51AFD7ED558CCDULL) ^ 0x5452494CULL;
        std::vector<uint8_t> bytes[4];
        bytes[0] = std::move(moved);
        for (int k = 1; k < 4; ++k) {
            const auto own = bindings[k]->ResolvedBytes();
            bytes[k].assign(own.begin(), own.end());
        }
        const size_t before = wall.size();
        DrawTrialPassage(bytes, existing, wall);
        const int64_t first = static_cast<int64_t>(existing) - plan.BaseVertex;
        if (!wall.empty() && first >= 0 && first + static_cast<int64_t>(wall.size()) <= 0x10000) {
            std::vector<uint8_t> indices(plan.ResolvedIndexBytes().begin(), plan.ResolvedIndexBytes().end());
            indices.resize(static_cast<size_t>(plan.VertexCount) * 2U);
            for (size_t i = 0; i < wall.size(); ++i) {
                const auto &v = wall[i];
                const auto put = [](std::vector<uint8_t> &to, const void *data, size_t size) {
                    to.insert(to.end(), static_cast<const uint8_t *>(data), static_cast<const uint8_t *>(data) + size);
                };
                put(bytes[0], v.Position, 12U), put(bytes[1], v.Normal, 3U), put(bytes[2], v.Colour, 4U), put(bytes[3], v.Uv, 4U);
                const auto index = static_cast<uint16_t>(static_cast<int64_t>(existing + i) - plan.BaseVertex);
                put(indices, &index, 2U);
            }
            built.Indices = std::make_shared<const std::vector<uint8_t>>(std::move(indices));
            built.VertexCount = plan.VertexCount + static_cast<uint32_t>(wall.size());
            built.IndexVersion = built.Identity ^ 0x494E44ULL;
            for (int k = 0; k < 4; ++k) built.Bytes[k] = std::make_shared<const std::vector<uint8_t>>(std::move(bytes[k]));
        } else {
            // The end panel uses the old wall's indices with a brighter stone colour.
            for (int k = 0; k < (existing == 32 ? 3 : 1); ++k)
                built.Bytes[k] = std::make_shared<const std::vector<uint8_t>>(std::move(bytes[k]));
        }
        static std::map<uint64_t, size_t> told;   // Once per draw (its texture, its size)
        const uint64_t texture = plan.Textures.front().NativeContentHash;
        if (const auto [at, first] = told.emplace(texture ^ existing, existing); first)
            std::fprintf(stderr, "TRIAEVUM_VR trials: the landing room's draw of texture 0x%016llX - %zu of %zu vertices lowered%s, %zu passage triangles\n",
                         static_cast<unsigned long long>(texture), lowered, existing,
                         arch ? ", the archway's wall added" : "", (wall.size() - before) / 3U);
    }
    if (keyed) {
        if (cache.size() > 256U) cache.clear();
        cache.emplace(key, built);
    }
    apply(built);
}

void UpdateVrTrials(Oot3dNativeGame::NativeA32Process &process) {
    static const bool on = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TRIALS");
        return value == nullptr || value[0] != '0';
    }();
    if (!on) return;
    PrepareTrialsCollision(process);   // The region the landing room's collision is copied to, once
    auto &memory = process.Memory();
    const int scene = VrCurrentScene(memory);
    if (!SyncTrialsFile(memory, scene)) return;
    // Tests: TRIAEVUM_VR_TRIALS_TEST_HALL=1: Dampé's grave reached any way (a test warp to 0x044F) is the
    // trials' crypt, its pad out to whatever the return row holds
    const bool testHall = TestHall();
    if (testHall && scene == kGraveScene && !gToTrials) {
        gToTrials = true;
        for (uint32_t i = 0; i < kRespawnRowSize; ++i) (void)memory.Read8(kReturnRow + i, &gReturnRow[i]);
    }
    uint32_t play = 0U, player = 0U;
    const bool ours = scene == kFieldScene || (scene == kGraveScene && gToTrials);
    if (!ours || !memory.Read32(kGamePlay, &play) || play == 0U || !memory.Read32(play + kPlayerHead, &player) || player == 0U) {
        gField = {};
        gCrypt = {};
        gHoldRooms = false;
        // Elsewhere - not a moment between scenes, nor the grave's own way in: the trials are over
        if (scene >= 0 && scene != kFieldScene && scene != kGraveScene) gToTrials = false;
        return;
    }
    if (scene == kFieldScene) {
        gCrypt = {};
        gHoldRooms = false;
        uint32_t age = 1U;
        if (memory.Read32(kSaveAge, &age) && age == 0U) UpdateField(process, play, player);
        return;
    }
    gField = {};
    gHoldRooms = true;
    UpdateCrypt(process, play, player);
}

} // namespace Oot3dA32Window
