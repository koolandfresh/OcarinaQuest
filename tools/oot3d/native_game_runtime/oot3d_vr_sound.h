#pragma once

// The VR menu's Sound page: volume sliders and toggles. The game plays its sounds through the NW4C
// sound archive player of /sound/QueenSound.bcsar, whose ten players keep its kinds of sound apart:
// 0 SE_PLAYER (Link), 1 SE_ITEM, 2 SE_ENVIROMENT (objects), 3 SE_ENEMY, 4 SE_SYSTEM (menus, messages,
// the low-health alarm), 5 SE_OCARINA, 6 SE_VOICE, 7 SE_DEMO (cutscenes), 8 BGM, 9 NATURE. Each
// player's volume is scaled by vr.cfg's sound_* levels; the alarm (the archive's sound 0x4A0,
// NA_SE_SY_HITPOINT_ALARM) is left out when turned off.

#include <cstdint>
#include <vector>

#include "oot3d_native_a32_window_shared.h"

namespace Oot3dA32Window {

// The game's sound request (Audio_PlaySfxGeneral as the N64 game names it): r0 the sound's archive item id
// 0x01000000 | its index in the archive
inline constexpr uint32_t kAudioPlaySfx = 0x0037547CU;

// The boot sequence, title demo and file selection use the original mix at full master volume.
bool VrTitleAudio(oot3d::recomp::a32::MemoryBus &memory);

// The title-to-file music handoff, on the game thread before mixing host UI sounds.
void BeginVrFileMusic();
void FadeVrFileMusic(std::vector<int16_t> &stereo, int32_t rate);

// Once a game frame (game thread): the ten players' volumes from the Sound page's levels
// muteGameplay: the players of the game's own happenings (all but the interface, music and nature) silent - a
// save's frames run unseen under the pause panel; the music and ambience go on
void UpdateVrSound(oot3d::recomp::a32::MemoryBus &memory, bool muteGameplay, bool titleAudio);

// At kAudioPlaySfx's entry (a guest patch): true when the request is left out (the low-health alarm turned
// off) - the function returns at once
bool ApplyVrSoundRequest(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory,
                         oot3d::recomp::a32::ExecutionResult *result);

} // namespace Oot3dA32Window
