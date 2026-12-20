#pragma once

// VR leaves out the 3DS-only Sheikah Stones (actor 0x1D9, object 0x194 zelda_hintstone; the stones that play the
// hint videos): they are taken out of a room's actor list as the list is read, so the game never spawns them.
// TRIAEVUM_VR_SHEIKAH_STONES=1 keeps them. The Gossip Stones (actor 0x1B9) are unchanged.

#include "oot3d_native_a32_window_shared.h"

#include <cstdint>
#include <vector>

namespace Oot3dA32Window {

// The room's actor list scene command (0x01): r0 the scene or room file, r1 play, r2 the command
inline constexpr uint32_t kSceneCommandActorList = 0x0023447CU;

// The block-entry hooks to register: none outside VR or with the stones kept
std::vector<uint32_t> VrSheikahStoneHooks();

// At kSceneCommandActorList's entry, before it reads the command: the Sheikah Stones removed from the list
void ApplyVrSheikahStones(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);

} // namespace Oot3dA32Window
