#pragma once

// Directional (binaural) sound in VR: the game's positioned sounds heard from where they are around the head.
//
// Where the places come from (game thread, each DSP frame, guest memory reads only - no call into game code):
// the game keeps its positioned sounds in a table of 32 NW4C Sound3DActors (0x005AFE08, 0xA0 apart; each entry's
// +0x68 the world position the game last gave it, +0x84 the position it follows, +0x9C its BasicSound), and the
// listener it hears them from (nw::snd::Sound3DListener 0x005B1244: +0x00 the view matrix the game sets it from
// its camera each sound frame). Each of the DSP's 24 sources is traced back to its sound through NW4C's own
// objects: nn::snd voice 0x005B79D8 + i * 0x6C (+0x30 its NW4C driver voice), the driver voice's +0x10 channel,
// the channel's +0x130 sequence track (or wave player) and the track's +0xC0 player, inside the BasicSound.
// A source whose sound is a table entry with a place of its own is positioned; everything else (music, menus,
// the game's unplaced sounds) is mixed as before.
//
// How it is heard (oot3d_native_a32_dsp_hle: NativeDspSpatialVoices): a positioned source's dry sound leaves the
// DSP's stereo mix and is handed over mono at the level the game gave it (its volume and distance fall kept, its
// pan taken out); its sends to the game's own effects (the game's reverb, run by the game itself) stay. Each DSP
// frame's stereo mix and mono voices go to an audio output thread, which hears each voice through measured ears
// (oot3d_vr_audio3d_ears) from the head's newest pose as it hands the samples to the device: a head turn moves
// the sounds within the device's own short buffer, not the game's frame or the output queue.
//
// The output thread owns the audio player while directional sound is on (vr.cfg sound_3d, default on; the Sound
// page's "3D sound"; TRIAEVUM_VR_SOUND_3D=0/1 for a run). Off, nothing of this runs: the DSP mixes every source
// and the game thread plays its stereo as before.
//
// Tests: TRIAEVUM_VR_AUDIO3D_TRACE=1 (once a second: the positioned voices, where each is from the head, the
// output's levels and the thread's cost per voice); TRIAEVUM_VR_AUDIO3D_WAV=<path> (the final output to a WAV
// file, either way: _WAV_FROM=<seconds>, _WAV_SECONDS=<length>); TRIAEVUM_VR_AUDIO3D_TEST_TONE="x,y,z" (a noise
// source that many metres from the game's camera, x right, y up, z ahead; _TEST_ONLY=1 silences the game);
// TRIAEVUM_VR_AUDIO3D_PROBE=1 and _DUMP=<seconds> (the table each second; guest memory to _DUMP_PATH once).

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace Oot3dNativeGame {
class NativeA32Memory;
struct NativeDspSpatialVoices;
}
namespace Ship {
class AudioPlayer;
}

namespace Oot3dA32Window {

// Once a game frame (game thread): starts or stops the output thread with the setting.
void UpdateVrAudio3d(Oot3dNativeGame::NativeA32Memory &memory, const std::shared_ptr<Ship::AudioPlayer> &player,
                     bool audioDisabled);

// What one of the DSP's 24 sources is playing (guest memory reads only): its NW4C channel (0: nothing), the channel's
// sequence track or wave player (0: let go of, still ringing), the player inside its sound, and that sound where the
// player is a sequence's
struct DspSourceSound {
    uint32_t Channel = 0U, Owner = 0U, Player = 0U, Sound = 0U;
};
DspSourceSound DspSourceSoundOf(Oot3dNativeGame::NativeA32Memory &memory, uint32_t source);

// Before each DSP frame (game thread): the sources to hear by the ears, or nullptr (mix them all as the DSP does)
Oot3dNativeGame::NativeDspSpatialVoices *VrAudio3dBeginDspFrame(Oot3dNativeGame::NativeA32Memory &memory);
// After it: the frame's stereo mix (the positioned voices' dry sound left out of it), staged for the output thread
void VrAudio3dEndDspFrame(std::span<const int16_t> interleavedStereo);
// Once a refresh, where the game thread would play its sound (always while the output thread owns the player):
// the refresh's staged frames go to the output thread with the game thread's final stereo of them - whatever it
// did to it after the DSP (a transition's fade-in) is applied to the positioned voices too; an empty span (the
// refresh's sound not heard) drops them
void VrAudio3dSubmit(std::span<const int16_t> interleavedStereo);
// A transition's fade-out while the output thread owns the player: the player's queue cleared, the sound handed
// over so far faded out over `seconds` and the rest of it dropped; sound handed over later (the pause panel's)
// plays as usual
void VrAudio3dFadeOut(float seconds);

// Whether the output thread plays the game's sound (the game thread must then not hand it to the player)
bool VrAudio3dOwnsOutput();
// Any other sound for the player (the pause panel's, the volume's preview tone): through the output thread
// while it owns the player, else straight to it; and how much is queued, the output thread's share included
void VrAudio3dPlay(Ship::AudioPlayer &player, const uint8_t *interleavedStereo, size_t bytes);
int32_t VrAudio3dBuffered(Ship::AudioPlayer &player);
// Tests (TRIAEVUM_VR_AUDIO3D_WAV): the game thread's own output while the output thread does not own the player
void VrAudio3dTap(const int16_t *interleavedStereo, size_t frames);

} // namespace Oot3dA32Window
