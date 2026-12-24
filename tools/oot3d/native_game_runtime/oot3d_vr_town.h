#pragma once

// The town's missing walls (VR first person): the 3DS remade the N64's pre-rendered town as models
// of what its fixed camera sees and no more - in the ruined Market Entrance, roofs with no house
// under them. Seen from Link's eyes those gaps open onto nothing. The walls added here are extra
// triangles on one of the scene's own wall draws (its texture, lighting, fog and shader; the VR
// eyes' transform as every draw), placed by hand in the world under each roof.

#include "oot3d_native_a32_window_shared.h"
#include "oot3d_native_pica_vulkan_plan.h"

#include <filesystem>
#include <vector>

namespace Oot3dA32Window {

// Each scene draw as it is captured (game thread): the town's walls added to their wall draws, and
// the backdrops past its open ends as draws of their own to capture just after it (`extra`).
// TRIAEVUM_VR_MESH_TRACE=<folder>: each mesh of the play scene listed once (its textures, vertex
// layout, decoded ranges, the game's uniforms) to <folder>/meshes.txt, its vertex shader beside it.
void VrTownMeshes(Oot3dNativeGame::Oot3dPicaVulkanDrawPlan &plan, oot3d::recomp::a32::MemoryBus &memory,
                  std::vector<Oot3dNativeGame::Oot3dPicaVulkanDrawPlan> &extra);

// Tests (the backdrops' pictures without passers-by): TRIAEVUM_VR_TEST_NO_ACTORS="<hex id>,..." - the
// draws of actors of those ids are left out of the picture (true: leave this draw out)
bool VrTownTestHidden(const Oot3dNativeGame::Oot3dPicaVulkanDrawPlan &plan);
// The first-person town on (vr.cfg first_person_town, or TRIAEVUM_VR_TOWN_WALLS=1): everything this file adds
bool VrTownRebuild();
// The 3D models' thread ended, before the program is
void StopVrTownModels();
// Tests (TRIAEVUM_VR_TEST_WARP): the entrance to ask for - out of the Temple of Time (0x0472) the courtyard's arrival in
// the Market, as the door's (its respawn row set here); any other as it is
// Ways which are shuffled: the courtyard kept apart from the Market, and Link sent to it from anywhere
void SetVrTownApart(bool apart);
void EnterVrTownCourtyard(uint32_t play, oot3d::recomp::a32::MemoryBus &memory);
uint16_t VrTownTestWarpEntrance(uint16_t entrance, oot3d::recomp::a32::MemoryBus &memory);
// The joined Market's Temple courtyard walls as occluders for the actors (oot3d_vr_court_wall.h; game thread, each
// frame): in a merged Market, those found whole (bit k: kVrCourtWalls[k]; 0 none) and the box the eyes can be in round Link
uint8_t VrTownCourtWallEye(oot3d::recomp::a32::MemoryBus &memory, float low[3], float high[3]);

// The scene commands that set a scene's sky as it loads (block-entry hooks, r1 the play state, r2
// the command): the scene command table 0x0053CC84's entries 0x11 (skybox settings) and 0x12
// Skybox disables
inline constexpr uint32_t kSceneCommandSkyboxSettings = 0x0038A164U;
inline constexpr uint32_t kSceneCommandSkyboxDisables = 0x00381D18U;
void ApplyVrTownSceneCommand(uint32_t pc, oot3d::recomp::a32::GuestState &state,
                             oot3d::recomp::a32::MemoryBus &memory);

// The Market and the Temple of Time's courtyard as one area, with no transition between them (VR first
// person with the first-person town; TRIAEVUM_VR_TOWN_SEAMLESS=0 off). The Market already draws the
// courtyard where it stands (TownLinks: its frame + (520.1, 0, -130.5)); as a Market scene (32 by day, 33 by
// night, 34 ruined) loads, its collision is merged with the courtyard's own (35, 36, 37 - read from the
// game's RomFS, SetVrTownRomFs), moved into its frame: the Market's road end wall at x 1000 left out and its
// exit pad to the courtyard kept as a floor with no exit (the courtyard's pad back to the Market the same);
// the courtyard's door into the Temple of Time becomes the Market's next exit. The scene collision command
// (table 0x0053CC84's 0x03, 0x00273070) and exit list command (0x13, 0x002A9E2C) - block entries: r0 the
// scene file's base, r1 the play state, r2 the command; each takes its data at base + cmd[4] - are pointed
// at the merged copies in a guest region of their own (0x06400000); the collision's cameras and water boxes
// stay the Market's (the courtyard's surfaces take the Market's main camera).
inline constexpr uint32_t kSceneCommandCollision = 0x00273070U;
inline constexpr uint32_t kSceneCommandExitList = 0x002A9E2CU;
void ApplyVrTownCollision(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);
// Each host frame (game thread): maps that guest region once
void PrepareVrTownCollision(Oot3dNativeGame::NativeA32Process &process);
// The game's RomFS image (its level 3 at that offset), for the courtyard's collision (window setup)
void SetVrTownRomFs(const std::filesystem::path &image, uint64_t level3Offset);
// Out of the Temple of Time (its exit to the courtyard, entrance 0x0472): into the Market instead (entrance
// 0x025E), Link set down at the courtyard's own arrival there - the game's grotto-return respawn row
// (respawnFlag 2). Block entry: Player's exit handler (0x003365B0) right after it asked for the scene change
// and Scene_SetTransitionForNextEntrance (0x0035DA3C) set its fade (r10 the play state).
inline constexpr uint32_t kPlayerExitTransitionSet = 0x003367D8U;
void ApplyVrTownExit(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);
// The crowd at a Market stall (En_Mu) about to be posed (block entry: its update; r0 the actor, r1 the play state):
// on the PC, the blue stall's seller stood behind the wares and the red one's left where the game has him
inline constexpr uint32_t kStallCrowdUpdate = 0x001B7ED8U;
void ApplyVrStallCrowd(oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);
// Each host frame (game thread): the courtyard's four Gossip Stones in the merged Market, there only while
// Link is near the courtyard (spawned within 1400 units, gone past 1700, to keep the frame rate up). Their
// object takes a native slot of the object bank (night, ruined) or, with all 19 taken (the Market by day), an
// extra slot of the bank extension (ObjectBankExtension::RequestLoad)
void VrTownCourtyardActors(Oot3dNativeGame::NativeA32Process &process);

// The Market's music fades with the distance from the Temple of Time's courtyard, each host frame (game thread):
// in the merged Market its music (sequence 0x100058B by day) is scaled by Link's distance from the
// courtyard's edge - full in the square, nothing at the edge and in the courtyard. The game's own volume
// scales (Audio_SetVolumeScaleFade 0x00355FAC: player 0 the main music, its scale 0 - the one the game
// fades at a scene change), written as that function does; left alone while a scene change runs.
void UpdateVrTownMusic(oot3d::recomp::a32::MemoryBus &memory);

} // namespace Oot3dA32Window
