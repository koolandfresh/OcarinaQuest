#pragma once

// VR first person's neighbouring rooms (dungeons and other multi-room scenes).
//
// The game keeps at most two rooms loaded (its room context's current and previous slots), and its
// room planes (En_Holl, the open passages between rooms) were made for the third-person camera:
// the invisible kinds (types 4 and 6, e.g. the Water Temple's side passages) load the next room
// only once Link is 50..100 units past the opening and then unload the room he left at once; the
// visible kind (type 0) loads it 150 units out behind a black cover. A newly loaded room's doors
// (transition actors) appear only when the change finishes. In first person you look down the
// corridor at an unloaded room - black, with its doors missing - and straight after crossing, back
// at the room you left, gone. (Majora's Mask VR only drops the game's culling - its "wide
// visibility" - and loads no rooms early; the 3DS game culls nothing of a loaded room by view.)
//
// In VR first person (not the cinema) these planes' updates are replaced (native function patch
// at their action functions, the game's own calls made as tail calls): the room beyond a passage
// of Link's room is loaded into the second slot while he is in front of it (a cone through the
// opening, kLoadReach units), the slots swapped so the current room stays his (as the game's own
// type 0 swaps them), its doors spawned at once; crossing swaps the two, so the room left behind
// stays drawn; the extra room is let go once he is clear of every passage to it. A door opened by
// the game (its own room change) frees the second slot as usual. Dungeons and interiors only: the
// overworld's areas (scenes 81..100) keep the game's own planes (two of their big rooms at once cost
// too much frame time on the Quest). The Temple of Time's hall model already shows the Master Sword
// chamber's end, so it looks the same either way there; the Water Temple's side passages are where it shows.
//
// A room's objects (its models, the object list scene command) replace those of the room loaded before
// it from the first one the lists differ in, and the game then stops drawing and updating every actor
// whose object went (0x379C3C) - in the game's own changes those are the room left behind's. A room
// loaded early would take them from Link's room (the Temple of Time's hall: the pad Link arrives on
// would be gone for good once the Master Sword chamber comes in). So the object list of a room loaded early is
// checked first: if it would take an object an actor of Link's room still uses, its objects are not
// loaded (the command skipped), the room is let go at once and the room beyond that passage is loaded
// only once Link has crossed into it (as the game's invisible passages do; the pair kept for the
// session). The same check on crossing into a room: when its objects take those of actors of the room
// he left, that room is let go once the new one is in (as the game does) rather than kept behind.
//
// TRIAEVUM_VR_ROOM_PRELOAD=0 turns it off (the game's own planes); TRIAEVUM_VR_ROOM_TRACE=1 logs it.

#include <cstdint>

#include "oot3d_native_a32_window_shared.h"

namespace Oot3dA32Window {

// En_Holl's horizontal plane actions (the actor's +0x1A8 action, from EnHoll_Init's table
// 0x00526488 by (params >> 6) & 7): type 0 (visible, a black cover), types 4 and 6 (invisible:
// halfwidth 200, 100)
inline constexpr uint32_t kEnHollVisibleAction = 0x003F1D7CU;
inline constexpr uint32_t kEnHollInvisibleAction = 0x001EAC68U;

// The native function patch for those two (r0 the plane, r1 the play state): true when it took
// the call over (state and result set to return, or to tail-call one of the game's room functions).
bool ApplyVrRoomPlane(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory,
                      oot3d::recomp::a32::ExecutionResult *result);

// The scene command that loads a room's objects (r0 the room file, r1 the play state, r2 the command:
// its count byte +1, its list's offset +4; returns 1)
inline constexpr uint32_t kRoomObjectList = 0x003A7558U;

// Its native function patch: true when it skipped the command (a room loaded early whose objects would
// take those of Link's room; see above)
bool ApplyVrRoomObjects(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory,
                        oot3d::recomp::a32::ExecutionResult *result);

} // namespace Oot3dA32Window
