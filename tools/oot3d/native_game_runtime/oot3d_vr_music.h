#pragma once

// The player's own music files in place of the game's: a folder named Music beside the game's program (a standalone
// headset: in the app's own files folder), filled by the player with .bwav files from their own copy of the 2026
// Ocarina of Time. No music and no download is part of this program; a track whose file is missing keeps the game's
// own music.
//
// The game's music goes on running as its clock and is only left out of the DSP's mix, so everything the game times by
// it (the pieces of Hyrule Field's music, the waits for a jingle) stays as it was. Before each DSP frame the sounds of
// the archive's music player are read from guest memory (no call into the game): a sound with a file starts it, and
// the file follows the volume the game gives its own - fades, the battle music's crossfade, the Sound page's Music
// level. When the game's sound is over, a file that has reached its end by the game's count rings out; one the game
// cut is faded quickly.
//
// Some pieces come as several files: sections that follow each other on the beat, phrases over a bed, or parts heard
// by how high Link has climbed. oot3d_vr_music_scores.inc has where each begins, and which are for one scene, one age
// or one part of the day (morning, day, evening, night). Where the game has no music at night and the files do, the
// night's plays from here until the game's own begins again.
//
// Tests: TRIAEVUM_VR_MUSIC_TRACE=1 (each start, change and end); TRIAEVUM_VR_MUSIC=0/1 (over vr.cfg music_2026);
// TRIAEVUM_VR_MUSIC_QUIET=1 (the files play silent: what is left of the game's own music is heard);
// TRIAEVUM_VR_MUSIC_RAW=<file> (every DSP frame's stereo as it leaves here, 16-bit samples without a header);
// TRIAEVUM_VR_TEST_MUSIC="<seconds>:<sound id hex>[:<sequence player>],..." (the game asked to play it; id 0: to stop).

#include <cstdint>
#include <filesystem>
#include <span>

namespace Oot3dNativeGame {
class NativeA32Memory;
class NativeA32Process;
struct NativeDspSpatialVoices;
} // namespace Oot3dNativeGame

namespace Oot3dA32Window {

// Once, as the game starts: which of the known files are in the folder (or in folders inside it)
void OpenVrMusic(const std::filesystem::path &folder);
// Whether any was found: the menu's row is offered only then
[[nodiscard]] bool VrMusicFound();

// Before each DSP frame (game thread): marks the sources playing music that a file stands in for. `voices`: the
// directional sound's, or nullptr without it; returns what the DSP is to be given (nullptr: mix everything)
Oot3dNativeGame::NativeDspSpatialVoices *VrMusicBeginDspFrame(Oot3dNativeGame::NativeA32Memory &memory,
                                                              Oot3dNativeGame::NativeDspSpatialVoices *voices);
// After it, before anything else is done to the frame: the files' music added to its stereo
void VrMusicEndDspFrame(std::span<int16_t> interleavedStereo);

// Tests (TRIAEVUM_VR_TEST_MUSIC), once a game frame
void UpdateVrMusicTest(Oot3dNativeGame::NativeA32Process &process);

} // namespace Oot3dA32Window
