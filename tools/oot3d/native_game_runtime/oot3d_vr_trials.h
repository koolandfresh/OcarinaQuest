#pragma once
#include <filesystem>

// The trials cave (VR): in the adult's Hyrule Field, a hole hidden under a column in a corner nobody
// goes near (the field's south-east pocket, between the ways to the Kokiri Forest and to Lake Hylia).
// The Golden Gauntlets column (Bg_Heavy_Block type 1) uses the native
// wall grab, lift and throw. Its impact unlocks the entrance this session.
//
// The hole is the game's own grotto hole (Door_Ana 0x9B); where it leads is changed as Link falls in:
// Dampé's grave (scene 72: its walls, floors and pillars the cave's look), its landing room (room 0),
// the corridor on shut to him. There waves of the game's enemies come, one after another, then a
// reward; the room's own stone pad of light (a crypt's way out, as a grotto's) takes him back up
// out of the field's hole, any time.

//
// The landing room is changed for the trials only (Dampé's grave reached any other way is the game's own):
// its raised dais is taken down to the walkway's floor round it - its collision as the scene loads (a copy of
// the scene's collision with the dais's polygons lowered, a floor everywhere at one height), its drawn
// triangles as they are drawn (the dais's top, its pillars' feet, the stone pad and its light lowered with
// it) - and the corridor's archway is closed by a wall, drawn in the room's own rock, with collision.

#include "oot3d_native_a32_window_shared.h"
#include "oot3d_native_pica_vulkan_plan.h"

namespace Oot3dA32Window {

// EUR En_Ik update, its action return, and the two limb-14 transform returns.
inline constexpr uint32_t kKnightUpdate = 0x1008B4, kKnightMoved = 0x100ECC;
inline constexpr uint32_t kKnightQuad = 0x16EFE4, kKnightTrail = 0x16F024;
inline constexpr uint32_t kKnightDamage = 0x35DAAC, kKnightSweepStep = 0x1370D4;
// The branches after the native facing, distance and height checks.
inline constexpr uint32_t kKnightWalkChoice = 0x3E9D80, kKnightReadyChoice = 0x10B7D4;
uint32_t KnightAttackChoice(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &m);
void SetTrialGuardSource(const std::filesystem::path &romfs, uint64_t offset, uint64_t size);
bool VrKnightsActive();
void KnightCharge(uint32_t actor, int tier);
inline constexpr uint32_t kKnightHit = 0x1009EC; // after the native immunity checks
uint32_t KnightAttacker(unsigned index, uint32_t player, bool raised);
void ApplyKnightHook(uint32_t pc, oot3d::recomp::a32::GuestState &state,
                     oot3d::recomp::a32::MemoryBus &memory);
bool KnightShield(uint32_t actor, float advance, float coverage);

void VrTrialsLift(oot3d::recomp::a32::MemoryBus &memory, uint32_t camera);

// Once a game frame between its frames (game thread)
void UpdateVrTrials(Oot3dNativeGame::NativeA32Process &process);

// While the trials' crypt runs (game thread): VR's early room loading leaves the scene's room planes to the
// game - another room's objects would take the waves' ones (they come after the room's own in the bank)
bool VrTrialsHoldRooms();

// The scene's collision command as Dampé's grave loads for the trials (game thread; pc kSceneCommandCollision):
// the landing room's collision changed in a copy the command is pointed at
void ApplyVrTrialsCollision(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);

// Each scene draw as it is captured (game thread): the landing room's draws changed to match its collision
void VrTrialsMeshes(Oot3dNativeGame::Oot3dPicaVulkanDrawPlan &plan, oot3d::recomp::a32::MemoryBus &memory);

} // namespace Oot3dA32Window
