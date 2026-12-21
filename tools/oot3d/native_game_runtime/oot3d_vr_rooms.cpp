#include "oot3d_vr_rooms.h"

#include "fast/vr/vr_head.h"
#include "oot3d/actor_spawn.h"
#include "oot3d_vr_camera.h"
#include "oot3d_vr_randomizer_enemies.h"
#include "oot3d_vr_randomizer_handover.h"
#include "oot3d_vr_trials.h"

#include <algorithm>
#include <iterator>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace Oot3dA32Window {
namespace {

using oot3d::recomp::a32::ExecutionResult;
using oot3d::recomp::a32::ExitKind;
using oot3d::recomp::a32::FallbackReason;
using oot3d::recomp::a32::GuestState;
using oot3d::recomp::a32::MemoryBus;

// The play state's room context (Room_RequestNewRoom's r1, play + 0x4C30): the current room's struct,
// then the previous one's (0x3DC bytes each, the room's number their first byte, s8, -1 none), the
// context's status (0 idle, a load under way otherwise) at +0x7D1
constexpr uint32_t kRoomContext = 0x4C30U;
constexpr uint32_t kRoomSize = 0x3DCU;
constexpr uint32_t kPreviousRoom = kRoomContext + kRoomSize;
constexpr uint32_t kRoomStatus = kRoomContext + 0x7D1U;
// The scene's transition actors (doors, shutters, room planes): play + 0x5B8C its list, 0x10 bytes
// each - the front room s8 +0, the back room +2, the actor id s16 +4 (negated while it is spawned)
constexpr uint32_t kTransitionList = 0x5B8CU;
constexpr uint32_t kPlayScene = 0x104U;
constexpr uint16_t kFirstOverworldScene = 81U, kLastOverworldScene = 100U;   // spot00 Hyrule Field .. spot20 Lon Lon
// play + 0xF8 steps once a game frame (EnHoll_Draw keys its nearest plane on it)
constexpr uint32_t kPlayFrame = 0xF8U;
constexpr uint32_t kPlayActorContext = OOT3D_ACTOR_CONTEXT_PLAY_OFFSET;
constexpr uint32_t kListHeads = kPlayActorContext + offsetof(Oot3dActorContext, lists) +
                                offsetof(Oot3dActorListEntry, head);
constexpr uint32_t kPlayerHead = kListHeads + 2U * sizeof(Oot3dActorListEntry);
constexpr uint32_t kDoorHead = kListHeads + 10U * sizeof(Oot3dActorListEntry);   // Category 10: doors, planes
// Actor fields (oot3d/actor.h)
constexpr uint32_t kActorRoom = 0x3U, kActorParams = 0x1CU, kActorWorld = 0x28U, kActorShapeYaw = 0xBEU,
                   kActorNext = 0x130U;
// En_Holl: its black cover's alpha (s16; EnHoll_Draw draws nothing at 0) and its sound timer (s8: at 0
// EnHoll_Update calls 0x342230); type 0 sets the timer to 15 after a request, 1 after a swap
constexpr uint32_t kHollCover = 0x1A4U, kHollTimer = 0x1B0U;
constexpr uint16_t kEnHollId = 0x0023U;
// The game's room functions, tail-called from a plane's update as its own planes call them
constexpr uint32_t kRoomRequestNewRoom = 0x0033B6BCU;    // (play, roomCtx, room): loads it as current, the old kept as previous
constexpr uint32_t kRoomFinishRoomChange = 0x0036C520U;  // (play, roomCtx): the previous room let go, its actors with it
constexpr uint32_t kSpawnTransitionActors = 0x0032525CU; // (play, actorCtx): the loaded rooms' doors not yet spawned
constexpr uint32_t kMapInitRoomData = 0x00325114U;       // (play, room): the map's room
constexpr uint32_t kRoomRequestSounds = 0x0033B608U;     // (): the game's planes call it after a request
// The play state's object context (play + 0x3A58): the slots in use (u8 +0), the scene's own ones first
// (u8 +1, never taken by a room), then the slots, 0x80 bytes each, the object's id s16 +0 (negated while it
// loads). An actor's object is its slot (s8 +0x1E); the game stops an actor whose object went by clearing
// its update and draw functions (0x379C3C, over the 12 categories)
constexpr uint32_t kObjectContext = 0x3A58U, kObjectSlots = kObjectContext + 4U, kObjectSlotSize = 0x80U;
constexpr uint32_t kObjectSlotLimit = 19U;
constexpr uint32_t kActorObjectSlot = 0x1EU, kActorUpdate = 0x13CU, kActorDraw = 0x140U;
constexpr uint32_t kActorCategories = 12U;

// Where a passage's far room is wanted, in the plane's frame (Link's feet, game units, ~44 a metre):
// in front of the opening up to kLoadReach, within its halfwidth plus the distance (a 45-degree cone
// through it), its floor kLoadBelow..kLoadAbove (not a passage a floor above or below); kept within
// the looser kKeep* bounds; another passage's room taken instead only when that is much nearer
constexpr float kLoadReach = 800.0F, kKeepReach = 950.0F, kKeepWiden = 150.0F;
constexpr float kLoadBelow = -100.0F, kLoadAbove = 250.0F, kKeepBelow = -160.0F, kKeepAbove = 330.0F;
constexpr float kSwitchRatio = 0.6F;
// Crossed: past the plane by more than kCrossDepth, within the opening (its halfwidth + kCrossMargin)
// and its height
constexpr float kCrossDepth = 25.0F, kCrossMargin = 40.0F, kCrossBelow = -60.0F, kCrossAbove = 210.0F;
// ... and only while the head looks its way (the game draws all of a loaded room, wherever the head
// looks: a second big room costs about 25% of the eyes' time in the Water Temple's hall): its opening's
// middle within kLoadGaze of the head's forward (it comes into the headset's view at about 50 degrees,
// so the room is in before it shows), kept within kKeepGaze; nearer than kNearAlways (load) /
// kNearKeep (keep), whatever the head does
constexpr float kLoadGazeCos = 0.26F /* 75 degrees */, kKeepGazeCos = -0.10F /* 96 degrees */;
constexpr float kNearAlways = 250.0F, kNearKeep = 350.0F, kOpeningMiddle = 100.0F;

bool Trace() {
    static const bool trace = std::getenv("TRIAEVUM_VR_ROOM_TRACE") != nullptr;
    return trace;
}

bool PreloadEnabled() {
    static const bool enabled = [] {
        const char *text = std::getenv("TRIAEVUM_VR_ROOM_PRELOAD");
        return text == nullptr || std::strcmp(text, "0") != 0;
    }();
    return enabled;
}

struct Vec {
    float x = 0.0F, y = 0.0F, z = 0.0F;
};

bool ReadVec(MemoryBus &memory, uint32_t address, Vec *out) {
    uint32_t bits[3] = {};
    for (int i = 0; i < 3; ++i)
        if (!memory.Read32(address + 4U * static_cast<uint32_t>(i), &bits[i])) return false;
    std::memcpy(&out->x, &bits[0], 4);
    std::memcpy(&out->y, &bits[1], 4);
    std::memcpy(&out->z, &bits[2], 4);
    return true;
}

int ReadRoom(MemoryBus &memory, uint32_t address) {
    uint8_t value = 0xFFU;
    (void)memory.Read8(address, &value);
    return static_cast<int8_t>(value);
}

// A horizontal room plane and Link in its frame (the game's Actor_WorldToActorCoords: the actor's
// shape yaw; +z its front). Rooms[0] lies on its -z side, Rooms[1] on its +z side.
struct Plane {
    uint32_t Actor = 0U;
    int Rooms[2] = {-1, -1};
    float X = 0.0F, Y = 0.0F, Z = 0.0F, Half = 100.0F;
    float Gaze = 1.0F;   // the cosine between the head's forward and the way to the opening's middle
    int LinkSide() const { return Z >= 0.0F ? 1 : 0; }
    int LinkRoom() const { return Rooms[LinkSide()]; }
    int FarRoom() const { return Rooms[LinkSide() ^ 1]; }
    bool Joins(int room) const { return Rooms[0] == room || Rooms[1] == room; }
    float Score() const { return std::fabs(Z) + 0.5F * std::max(0.0F, std::fabs(X) - Half); }
    bool InLoad() const {
        return std::fabs(Z) < kLoadReach && std::fabs(X) < Half + std::fabs(Z) && Y > kLoadBelow && Y < kLoadAbove &&
               (std::fabs(Z) < kNearAlways || Gaze > kLoadGazeCos);
    }
    bool InKeep() const {
        return std::fabs(Z) < kKeepReach && std::fabs(X) < Half + std::fabs(Z) + kKeepWiden && Y > kKeepBelow &&
               Y < kKeepAbove && (std::fabs(Z) < kNearKeep || Gaze > kKeepGazeCos);
    }
    bool Crossed(int current, int scene) const {
        // Ice Cavern's passage from room 3 bends back beside its entrance.
        // Room 8's floor reaches the back side of the plane about 180 units
        // across, inside the usual 240-unit crossing limit.
        // The throat spans +/-100. Narrow only the crossing test here so the
        // wider approach can still preload the other room in either direction.
        const float opening = scene == 9 && Joins(3) && Joins(8) ? 100.0F : Half;
        return LinkRoom() != current && std::fabs(Z) > kCrossDepth && std::fabs(X) < opening + kCrossMargin &&
               Y > kCrossBelow && Y < kCrossAbove;
    }
};

// The head's forward in the game's world (unit; false without a head or outside first person)
bool HeadForward(Vec *out) {
    Fast::Vr::HeadState head;
    if (!Fast::Vr::LatestHead(&head)) return false;
    const float back[3] = {0.0F, 0.0F, -1.0F};
    float local[3], world[3];
    Fast::Vr::Rotate(head.Head.Orientation, back, local);
    if (!VrTrackingDirectionToWorld(local, world)) return false;
    const float length = std::sqrt(world[0] * world[0] + world[1] * world[1] + world[2] * world[2]);
    if (!(length > 1.0e-4F)) return false;
    *out = {world[0] / length, world[1] / length, world[2] / length};
    return true;
}

// Planes held apart from the game's own plane code: the actor lowered kHeldDrop below its place while the
// planes here serve it, so that the game's type 0 action, should it run for the plane at all, finds Link
// outside its height range (-50..200) and changes no room. Dodongo's Cavern (scene 1), the main hall's
// archway at ground level to the baby Dodongos' room (rooms 0|1, at 1140 0 -320): with both rooms in and
// Link's room current, the game's action there exchanges the slots within 150 of the plane and, 150..200
// from it, exchanges them and lets the previous room go - Link's own. Its place is read from the scene's
// transition list (s16 x, y, z at +6).
struct HeldPlane {
    int Scene, A, B;
};
constexpr HeldPlane kHeldPlanes[] = {{1, 0, 1}};
constexpr float kHeldDrop = 10000.0F;

bool Held(int scene, int a, int b) {
    return std::any_of(std::begin(kHeldPlanes), std::end(kHeldPlanes), [&](const HeldPlane &plane) {
        return plane.Scene == scene && ((plane.A == a && plane.B == b) || (plane.A == b && plane.B == a));
    });
}

// A held plane's transition list entry (0 when the actor is not one)
uint32_t HeldEntry(MemoryBus &memory, uint32_t play, uint32_t actor) {
    uint16_t id = 0U, params = 0U, scene = 0xFFFFU;
    uint32_t list = 0U;
    if (!memory.Read16(actor, &id) || id != kEnHollId || !memory.Read16(actor + kActorParams, &params) ||
        !memory.Read16(play + kPlayScene, &scene) || !memory.Read32(play + kTransitionList, &list) || list == 0U)
        return 0U;
    const uint32_t entry = list + 16U * (params >> 10U);
    return Held(static_cast<int16_t>(scene), ReadRoom(memory, entry), ReadRoom(memory, entry + 2U)) ? entry : 0U;
}

bool EntryPlace(MemoryBus &memory, uint32_t entry, Vec *out) {
    uint16_t xyz[3] = {};
    for (uint32_t i = 0U; i < 3U; ++i)
        if (!memory.Read16(entry + 6U + 2U * i, &xyz[i])) return false;
    *out = {static_cast<float>(static_cast<int16_t>(xyz[0])), static_cast<float>(static_cast<int16_t>(xyz[1])),
            static_cast<float>(static_cast<int16_t>(xyz[2]))};
    return true;
}

// A held plane's actor lowered (lowered) or put back at its place (the game's own planes serving it)
void PlaceHeldPlane(MemoryBus &memory, uint32_t play, uint32_t actor, bool lowered) {
    const uint32_t entry = HeldEntry(memory, play, actor);
    Vec at;
    if (entry == 0U || !EntryPlace(memory, entry, &at)) return;
    const float y = lowered ? at.y - kHeldDrop : at.y;
    uint32_t bits = 0U;
    std::memcpy(&bits, &y, 4);
    (void)memory.Write32(actor + kActorWorld + 4U, bits);
}

bool ReadPlane(MemoryBus &memory, uint32_t play, uint32_t actor, const Vec &link, Plane *out,
               const Vec *headForward = nullptr) {
    uint16_t id = 0U, params = 0U, yaw = 0U;
    uint32_t list = 0U;
    Vec at;
    if (!memory.Read16(actor, &id) || id != kEnHollId || !memory.Read16(actor + kActorParams, &params) ||
        !memory.Read16(actor + kActorShapeYaw, &yaw) || !ReadVec(memory, actor + kActorWorld, &at) ||
        !memory.Read32(play + kTransitionList, &list) || list == 0U)
        return false;
    const unsigned type = (params >> 6U) & 7U;
    if (type != 0U && type != 4U && type != 6U) return false;   // The vertical ones and the switch-flag cover: the game's
    const uint32_t entry = list + 16U * (params >> 10U);
    out->Actor = actor;
    out->Rooms[0] = ReadRoom(memory, entry);
    out->Rooms[1] = ReadRoom(memory, entry + 2U);
    if (out->Rooms[0] < 0 || out->Rooms[1] < 0 || out->Rooms[0] == out->Rooms[1]) return false;
    if (HeldEntry(memory, play, actor) != 0U && !EntryPlace(memory, entry, &at)) return false;   // Its actor lowered
    const float angle = static_cast<float>(static_cast<int16_t>(yaw)) * (6.28318530718F / 65536.0F);
    const float c = std::cos(angle), s = std::sin(angle);
    const float dx = link.x - at.x, dz = link.z - at.z;
    out->X = dx * c - dz * s;
    out->Z = dx * s + dz * c;
    out->Y = link.y - at.y;
    out->Half = type == 4U ? 200.0F : 100.0F;
    if (headForward != nullptr) {
        // From about Link's eyes to the opening's middle
        const Vec to{at.x - link.x, at.y + kOpeningMiddle - (link.y + 50.0F), at.z - link.z};
        const float length = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
        out->Gaze = length > 1.0F ? (to.x * headForward->x + to.y * headForward->y + to.z * headForward->z) / length : 1.0F;
    }
    return true;
}

// The two room slots exchanged, as the game's type 0 plane exchanges them (three copies of the struct)
void SwapRooms(MemoryBus &memory, uint32_t play) {
    for (uint32_t offset = 0U; offset < kRoomSize; offset += 4U) {
        uint32_t a = 0U, b = 0U;
        (void)memory.Read32(play + kRoomContext + offset, &a);
        (void)memory.Read32(play + kPreviousRoom + offset, &b);
        (void)memory.Write32(play + kRoomContext + offset, b);
        (void)memory.Write32(play + kPreviousRoom + offset, a);
    }
}

struct Rooms {
    uint32_t Play = 0U, Frame = 0xFFFFFFFFU;
    int Scene = -1;
    int Extra = -1;      // the room loaded for a passage (not Link's); -1 none
    int Home = -1;       // Link's room when it was asked for
    bool Sounds = false, Doors = false, FixDoors = false, Map = false;
    bool DropBehind = false;   // crossed into a room whose objects took those of the room left: let that go
};
Rooms gRooms;

void ForgetExtra() {
    gRooms.Extra = gRooms.Home = -1;
    gRooms.Sounds = gRooms.Doors = gRooms.FixDoors = gRooms.DropBehind = false;
}

// Passages whose far room may not be loaded early from the near one (its objects would take those of
// actors of the near room): kept for the session
struct BlockedPair {
    int Scene = -1, Near = -1, Far = -1;
};
std::vector<BlockedPair> gBlocked;

bool Blocked(int scene, int nearRoom, int farRoom) {
    return std::any_of(gBlocked.begin(), gBlocked.end(), [&](const BlockedPair &pair) {
        return pair.Scene == scene && pair.Near == nearRoom && pair.Far == farRoom;
    });
}

void Block(int scene, int nearRoom, int farRoom) {
    if (!Blocked(scene, nearRoom, farRoom)) gBlocked.push_back({scene, nearRoom, farRoom});
}

// Doors spawned for the extra room while Link's room is current take his room's number (the game's
// Actor_Spawn): those not joining his room are given the extra room, to go with it
void FixDoorRooms(MemoryBus &memory, uint32_t play, int current, int extra) {
    uint32_t list = 0U, actor = 0U;
    uint8_t count = 0U;
    if (!memory.Read32(play + kTransitionList, &list) || list == 0U || !memory.Read8(play + kTransitionList - 4U, &count))
        return;
    (void)memory.Read32(play + kDoorHead, &actor);
    for (int guard = 0; actor != 0U && guard < 128; ++guard) {
        uint16_t id = 0U, params = 0U, entryId = 0U;
        (void)memory.Read16(actor, &id);
        (void)memory.Read16(actor + kActorParams, &params);
        const uint32_t index = params >> 10U;
        const int room = ReadRoom(memory, actor + kActorRoom);
        if (index < count && memory.Read16(list + 16U * index + 4U, &entryId) &&
            static_cast<int16_t>(entryId) == -static_cast<int16_t>(id)) {
            const int a = ReadRoom(memory, list + 16U * index), b = ReadRoom(memory, list + 16U * index + 2U);
            if (room == current && a != current && b != current && (a == extra || b == extra)) {
                (void)memory.Write8(actor + kActorRoom, static_cast<uint8_t>(extra));
                if (Trace())
                    std::fprintf(stderr, "TRIAEVUM_VR rooms: door 0x%03X (rooms %d|%d) given to room %d\n", id, a, b, extra);
            }
        }
        if (!memory.Read32(actor + kActorNext, &actor)) break;
    }
}

} // namespace

bool ApplyVrRoomPlane(uint32_t pc, GuestState &state, MemoryBus &memory, ExecutionResult *result) {
    float stick[4];
    const uint32_t self = state.r[0], play = state.r[1];
    // The game's own action runs: a held plane put back at its place first
    const auto gameAction = [&] {
        PlaceHeldPlane(memory, play, self, false);
        return false;
    };
    if (!PreloadEnabled() || !VrFirstPersonStick(stick) || Fast::Vr::GameCinema()) return gameAction();
    // The trials hall: its waves' objects come after its room's - no other room loaded beside it
    if (VrTrialsHoldRooms()) return gameAction();
    // Dungeons and interiors only: the overworld's areas (scenes 81..100, which the game's own room
    // change also treats apart) keep the game's planes - two of their big rooms at once cost too much
    // frame time on the Quest (Kokiri Forest)
    uint16_t scene = 0xFFFFU;
    (void)memory.Read16(play + kPlayScene, &scene);
    if (scene >= kFirstOverworldScene && scene <= kLastOverworldScene) return gameAction();
    PlaceHeldPlane(memory, play, self, true);
    const auto done = [&] {
        state.r[15] = state.r[14];
        *result = {ExitKind::Branch, state.r[14], FallbackReason::None, pc};
        return true;
    };
    const auto call = [&](uint32_t target, uint32_t a0, uint32_t a1, uint32_t a2, const char *what) {
        if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR rooms: %s\n", what);
        state.r[0] = a0, state.r[1] = a1, state.r[2] = a2;
        state.r[15] = target;
        *result = {ExitKind::Branch, target, FallbackReason::None, pc};
        return true;
    };
    // No black cover in VR: the room behind it is in before it would hide anything
    (void)memory.Write16(self + kHollCover, 0U);

    if (play != gRooms.Play || static_cast<int16_t>(scene) != gRooms.Scene) {
        gRooms = {};
        gRooms.Play = play, gRooms.Scene = static_cast<int16_t>(scene);
        if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR rooms: the room planes run in scene %u\n", scene);
    }
    const int current = ReadRoom(memory, play + kRoomContext), previous = ReadRoom(memory, play + kPreviousRoom);
    // Each frame's first plane of Link's room decides; the others only return
    Plane own;
    Vec link;
    uint32_t player = 0U, frame = 0U;
    if (!memory.Read32(play + kPlayerHead, &player) || player == 0U || !ReadVec(memory, player + kActorWorld, &link) ||
        !ReadPlane(memory, play, self, link, &own) || !own.Joins(current))
        return done();
    (void)memory.Read32(play + kPlayFrame, &frame);
    if (frame == gRooms.Frame) return done();
    gRooms.Frame = frame;
    uint8_t status = 1U;
    (void)memory.Read8(play + kRoomStatus, &status);
    if (status != 0U) return done();   // A room still loading

    // The extra room gone (a door's own room change, a warp...)
    if (gRooms.Extra >= 0 && current != gRooms.Extra && previous != gRooms.Extra) ForgetExtra();
    // It is in: the slots exchanged so that Link's room is current again
    if (gRooms.Extra >= 0 && current == gRooms.Extra && previous == gRooms.Home) {
        SwapRooms(memory, play);
        (void)memory.Write8(self + kHollTimer, 1U);
        if (Blocked(gRooms.Scene, gRooms.Home, gRooms.Extra)) {
            // Its objects were not loaded, ApplyVrRoomObjects: let go at once
            const int home = gRooms.Home, extra = gRooms.Extra;
            const bool sounds = gRooms.Sounds;
            ForgetExtra();
            gRooms.Sounds = sounds;
            if (own.Joins(home)) (void)memory.Write8(self + kActorRoom, static_cast<uint8_t>(home));
            if (Trace())
                std::fprintf(stderr, "TRIAEVUM_VR rooms: room %d in beside room %d without its objects: let go\n", extra, home);
            return call(kRoomFinishRoomChange, play, play + kRoomContext, 0U, "finish the room change");
        }
        if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR rooms: room %d in beside room %d\n", gRooms.Extra, gRooms.Home);
        return done();
    }
    // Crossed into a room whose objects took those of the room left behind: that one let go (as the game does)
    if (gRooms.DropBehind && gRooms.Extra >= 0 && previous == gRooms.Extra && current == gRooms.Home) {
        const int left = gRooms.Extra;
        const bool sounds = gRooms.Sounds;
        ForgetExtra();
        gRooms.Sounds = sounds;
        (void)memory.Write8(self + kActorRoom, static_cast<uint8_t>(current));   // The plane itself stays
        if (Trace())
            std::fprintf(stderr, "TRIAEVUM_VR rooms: room %d in; room %d, its actors' objects taken, let go\n", current, left);
        return call(kRoomFinishRoomChange, play, play + kRoomContext, 0U, "finish the room change");
    }
    // The game's calls after a change, one a frame
    if (gRooms.Sounds) {
        gRooms.Sounds = false;
        return call(kRoomRequestSounds, 0U, 0U, 0U, "the request's sounds");
    }
    if (gRooms.Doors && gRooms.Extra >= 0 && previous == gRooms.Extra) {
        gRooms.Doors = false;
        gRooms.FixDoors = true;
        return call(kSpawnTransitionActors, play, play + kPlayActorContext, 0U, "the extra room's doors spawned");
    }
    if (gRooms.FixDoors) {
        gRooms.FixDoors = false;
        if (gRooms.Extra >= 0 && previous == gRooms.Extra) FixDoorRooms(memory, play, current, gRooms.Extra);
    }
    if (gRooms.Map) {
        gRooms.Map = false;
        return call(kMapInitRoomData, play, static_cast<uint32_t>(current), 0U, "the map's room");
    }

    // The planes of Link's room (with the head's gaze; without a head, as if it looked at each)
    Vec forward;
    const bool gazed = HeadForward(&forward);
    std::vector<Plane> planes;
    uint32_t actor = 0U;
    (void)memory.Read32(play + kDoorHead, &actor);
    for (int guard = 0; actor != 0U && guard < 128; ++guard) {
        Plane plane;
        PlaceHeldPlane(memory, play, actor, true);
        if (ReadPlane(memory, play, actor, link, &plane, gazed ? &forward : nullptr) && plane.Joins(current))
            planes.push_back(plane);
        if (!memory.Read32(actor + kActorNext, &actor)) break;
    }

    // Crossed into the room beyond one of them
    for (const Plane &plane : planes) {
        if (!plane.Crossed(current, scene)) continue;
        const int into = plane.LinkRoom();
        if (into == previous) {
            SwapRooms(memory, play);
            (void)memory.Write8(self + kHollTimer, 1U);
            gRooms.Extra = current, gRooms.Home = into;
            gRooms.Map = true;
            if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR rooms: crossed from room %d into room %d (kept behind)\n", current, into);
            return done();
        }
        // Not in: asked for as the game's own plane would (the slot freed first when the extra room holds it)
        if (previous < 0) {
            gRooms.Extra = current, gRooms.Home = into;
            gRooms.Sounds = gRooms.Doors = true;
            (void)memory.Write8(self + kHollTimer, 15U);
            return call(kRoomRequestNewRoom, play, play + kRoomContext, static_cast<uint32_t>(into),
                        "crossed into a room not in: asked for");
        }
        if (previous == gRooms.Extra) {
            ForgetExtra();
            (void)memory.Write8(self + kActorRoom, static_cast<uint8_t>(current));
            return call(kRoomFinishRoomChange, play, play + kRoomContext, 0U, "the extra room let go (crossed elsewhere)");
        }
        return done();
    }

    // Traced: every passage of Link's room each second - where it is from him, and whether it may load
    if (Trace()) {
        static uint32_t lastFrame = 0U;
        if (frame - lastFrame >= 30U) {
            lastFrame = frame;
            std::fprintf(stderr, "TRIAEVUM_VR rooms: scene %u, room %d (previous %d, ours %d), %zu passages%s\n", scene,
                         current, previous, gRooms.Extra, planes.size(), gazed ? "" : " (no head)");
            for (const Plane &plane : planes)
                std::fprintf(stderr, "TRIAEVUM_VR rooms:   to room %d: %.0f in front, %.0f across, %.0f up, gaze %.0f deg, load %d keep %d%s\n",
                             plane.FarRoom(), plane.Z, plane.X, plane.Y,
                             std::acos(std::clamp(plane.Gaze, -1.0F, 1.0F)) * 57.2958F, int(plane.InLoad()), int(plane.InKeep()),
                             Blocked(gRooms.Scene, current, plane.FarRoom()) ? " (not early: objects)" : "");
        }
    }
    // The room wanted: beyond the nearest passage Link is in front of (not one whose objects would take
    // those of his room's actors: that one only once he has crossed)
    // Tests: TRIAEVUM_VR_TEST_ROOM_WANT=<room> - that room beside Link's wherever he is, while a passage leads there
    static const int testWant = [] {
        const char *text = std::getenv("TRIAEVUM_VR_TEST_ROOM_WANT");
        return text != nullptr ? std::atoi(text) : -1;
    }();
    const Plane *best = nullptr;
    for (const Plane &plane : planes)
        if (plane.LinkRoom() == current && (plane.InLoad() || plane.FarRoom() == testWant) &&
            !Blocked(gRooms.Scene, current, plane.FarRoom()) && (best == nullptr || plane.Score() < best->Score()))
            best = &plane;
    const int wanted = best != nullptr ? best->FarRoom() : -1;
    float keepScore = -1.0F;
    for (const Plane &plane : planes)
        if (gRooms.Extra >= 0 && plane.Joins(gRooms.Extra) && plane.InKeep() &&
            (keepScore < 0.0F || plane.Score() < keepScore))
            keepScore = plane.Score();

    if (previous >= 0 && previous != gRooms.Extra) return done();   // The game's own change under way
    if (gRooms.Extra >= 0 && previous == gRooms.Extra) {
        const bool keep = wanted == gRooms.Extra ||
                          (keepScore >= 0.0F && (wanted < 0 || best->Score() > kSwitchRatio * keepScore));
        if (keep) return done();
        if (Trace())
            std::fprintf(stderr, "TRIAEVUM_VR rooms: room %d let go (Link at %.0f %.0f %.0f%s)\n", gRooms.Extra, link.x,
                         link.y, link.z, wanted >= 0 ? ", another passage nearer" : "");
        ForgetExtra();
        (void)memory.Write8(self + kActorRoom, static_cast<uint8_t>(current));   // The plane itself stays
        return call(kRoomFinishRoomChange, play, play + kRoomContext, 0U, "finish the room change");
    }
    if (wanted >= 0 && previous < 0) {
        gRooms.Extra = wanted, gRooms.Home = current;
        gRooms.Sounds = gRooms.Doors = true;
        (void)memory.Write8(self + kHollTimer, 15U);
        if (Trace())
            std::fprintf(stderr, "TRIAEVUM_VR rooms: room %d asked for beside room %d (Link %.0f in front of the passage, %.0f across, looking %.0f degrees off it)\n",
                         wanted, current, std::fabs(best->Z), best->X,
                         std::acos(std::clamp(best->Gaze, -1.0F, 1.0F)) * 57.2958F);
        return call(kRoomRequestNewRoom, play, play + kRoomContext, static_cast<uint32_t>(wanted), "request");
    }
    return done();
}

bool ApplyVrRoomObjects(uint32_t pc, GuestState &state, MemoryBus &memory, ExecutionResult *result) {
    if constexpr (Randomizer::Enabled) {
        Randomizer::Enemies::Apply(memory, state.r[0], state.r[1], state.r[2]);
        Randomizer::Hands.Objects(memory, state.r[0], state.r[1], state.r[2]);
        Randomizer::Hands.Models(memory, state.r[0], state.r[1], state.r[2]);
    }
    if (!PreloadEnabled() || gRooms.Extra < 0 || gRooms.Home < 0) return false;
    const uint32_t base = state.r[0], play = state.r[1], command = state.r[2];
    uint16_t scene = 0xFFFFU;
    (void)memory.Read16(play + kPlayScene, &scene);
    if (play != gRooms.Play || static_cast<int16_t>(scene) != gRooms.Scene) return false;
    const int current = ReadRoom(memory, play + kRoomContext), previous = ReadRoom(memory, play + kPreviousRoom);
    const bool early = current == gRooms.Extra && previous == gRooms.Home;    // a room loaded beside Link's
    const bool crossed = current == gRooms.Home && previous == gRooms.Extra;  // Link's new room, the one left kept
    if (!early && !crossed) return false;

    // The first slot the command takes: it walks the room's list beside the slots after the scene's own
    // and frees every slot from the first that differs (the list read as the game reads it)
    uint8_t count = 0U, persistent = 0U;
    uint32_t offset = 0U;
    if (!memory.Read8(play + kObjectContext, &count) || !memory.Read8(play + kObjectContext + 1U, &persistent) ||
        !memory.Read32(command + 4U, &offset))
        return false;
    const uint32_t list = base + offset;
    int first = -1;
    for (uint32_t slot = persistent; slot < count && slot < kObjectSlotLimit; ++slot) {
        uint16_t listed = 0U, held = 0U;
        if (!memory.Read16(list + 2U * (slot - persistent), &listed) ||
            !memory.Read16(play + kObjectSlots + kObjectSlotSize * slot, &held))
            return false;
        if (listed != held) {
            first = static_cast<int>(slot);
            break;
        }
    }
    if (first < 0) return false;   // Only added to

    // An actor still drawn or updated whose object is in one of the slots it takes
    uint32_t user = 0U;
    int userSlot = -1;
    for (uint32_t category = 0U; category < kActorCategories && user == 0U; ++category) {
        uint32_t actor = 0U;
        (void)memory.Read32(play + kListHeads + category * static_cast<uint32_t>(sizeof(Oot3dActorListEntry)), &actor);
        for (int guard = 0; actor != 0U && guard < 1024; ++guard) {
            uint8_t slot = 0xFFU;
            uint32_t update = 0U, draw = 0U;
            (void)memory.Read8(actor + kActorObjectSlot, &slot);
            (void)memory.Read32(actor + kActorUpdate, &update);
            (void)memory.Read32(actor + kActorDraw, &draw);
            const int used = static_cast<int8_t>(slot);
            if (used >= first && used < static_cast<int>(count) && (update != 0U || draw != 0U)) {
                user = actor, userSlot = used;
                break;
            }
            if (!memory.Read32(actor + kActorNext, &actor)) break;
        }
    }
    if (user == 0U) return false;   // None in use taken: the game's command
    uint16_t userId = 0U, userObject = 0U;
    (void)memory.Read16(user, &userId);
    (void)memory.Read16(play + kObjectSlots + kObjectSlotSize * static_cast<uint32_t>(userSlot), &userObject);

    if (early) {
        // Not loaded early: the command skipped (the room's actors needing its objects not spawned), the
        // room let go once in (ApplyVrRoomPlane), that passage's room loaded only once crossed into
        Block(gRooms.Scene, gRooms.Home, gRooms.Extra);
        if (Trace())
            std::fprintf(stderr,
                         "TRIAEVUM_VR rooms: room %d's objects would take object 0x%03X (slot %d) of actor 0x%04X in room %d: not loaded early\n",
                         gRooms.Extra, userObject, userSlot, userId, gRooms.Home);
        state.r[0] = 1U;
        state.r[15] = state.r[14];
        *result = {ExitKind::Branch, state.r[14], FallbackReason::None, pc};
        return true;
    }
    // Crossed: the new room needs its objects (the game's command); the room left is let go once it is in
    Block(gRooms.Scene, gRooms.Extra, gRooms.Home);
    gRooms.DropBehind = true;
    if (Trace())
        std::fprintf(stderr,
                     "TRIAEVUM_VR rooms: room %d's objects take object 0x%03X (slot %d) of actor 0x%04X in room %d: that room let go once in\n",
                     gRooms.Home, userObject, userSlot, userId, gRooms.Extra);
    return false;
}

} // namespace Oot3dA32Window
