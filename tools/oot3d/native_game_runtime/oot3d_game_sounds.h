#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <vector>

namespace Oot3dNativeGame {
// A sound effect rendered to PCM so the host can play it while the game is held (its own audio
// thread does not run then).
struct GameSound {
  uint32_t SampleRate = 0;
  uint16_t Channels = 0;
  std::vector<int16_t> Samples; // interleaved
};

// OoT3D sound archive item ids (upper byte 0x01 = sound) of the system sounds.
namespace GameSoundId {
inline constexpr uint32_t WinOpen = 0x01000485;
inline constexpr uint32_t WinClose = 0x01000486;
inline constexpr uint32_t Error = 0x0100048B;
inline constexpr uint32_t Decide = 0x0100048D;
inline constexpr uint32_t Cursor = 0x0100048E;
inline constexpr uint32_t Cancel = 0x0100048F;
inline constexpr uint32_t PieceOfHeart = 0x010004A8;
inline constexpr uint32_t WinScrollLeft = 0x010004AA;
inline constexpr uint32_t WinScrollRight = 0x010004AB;
} // namespace GameSoundId

// Reads the RomFS image (path, offset, size as for DetectGameLanguages; size 0 = to the end of
// the file; an 'IVFC' header puts level 3 at 0x1000), finds the sound archive (the largest
// .bcsar, QueenSound.bcsar under /sound) and renders each requested sound id to 16-bit PCM.
// OoT3D's system sounds are short sequences (CSEQ) playing instruments of a bank (CBNK) whose
// samples live in wave archives (CWAR/CWAV, DSP-ADPCM or PCM); they are played through a small
// sequence interpreter with the bank's key/velocity regions, the track's bank select, envelope,
// pan, transpose, tie and portamento (every OoT3D sound is a sequence sound; wave and stream sounds are
// not rendered). Output is stereo at 48 kHz. Missing or unrenderable ids are left out; never
// throws.
std::map<uint32_t, GameSound> ReadOot3dGameSounds(const std::filesystem::path &romfs,
                                                  uint64_t offset, uint64_t size,
                                                  const std::vector<uint32_t> &soundIds);

// A decoded wave of the sound archive: mono, -1..1, at its own rate. LoopEnd is the frame count.
struct GameWave {
  uint32_t Rate = 0;
  bool Loop = false;
  uint32_t LoopStart = 0, LoopEnd = 0;
  std::vector<float> Samples;
};

// An envelope as the game's sound engine runs it, its constants taken from the game's own tables
// (NativeAudioEnvelopeProfile): levels in 0.1 dB, advanced per millisecond.
struct GameEnvelopeRates {
  double AttackMultiplier = 0.0; // the level is multiplied by this each millisecond of the attack
  double HoldMs = 0.0;
  double DecayPerMs = 0.0;
  double SustainLevel = 0.0;
  double ReleasePerMs = 0.0;
  double FloorLevel = -904.0;   // silence: the attack starts here and the release ends here
};

// The instrument a sequence sound plays: the wave and key region of its first note, the envelope
// that note uses (the track's overrides applied), and the key, velocity and volumes it is played with.
struct GameInstrument {
  GameWave Wave;
  int OriginalKey = 60; // the region's root key
  float Pitch = 1.0f;   // the region's pitch factor
  int Pan = 64;
  int RegionVolume = 127;
  int Attack = 127, Decay = 127, Sustain = 127, Hold = 0, Release = 127; // NW4C ADSHR values
  int Key = 60;         // the key the sequence plays, its transpose included
  int Velocity = 127;
  int TrackVolume = 127, TrackVolume2 = 127;
  int SoundVolume = 127; // the sound's own volume (127 = unity)
  int MainSend = 127;    // the track's main send (0xDB) and effect send A (0xD9), 0-127
  int FxSendA = 0;
  // The envelope as the game runs it (filled by the caller from the game's tables); empty: the
  // NW4C approximation of RenderOot3dInstrumentNote is used.
  std::optional<GameEnvelopeRates> GameEnvelope;
};

// Runs sequence sound `soundId` of the RomFS image's sound archive (arguments as for
// ReadOot3dGameSounds) with the given starting values of its sequence variables (index 0-47),
// up to its first note, and returns the instrument that note plays. Empty when the archive, the
// sound or its instrument cannot be read; never throws.
std::optional<GameInstrument> ReadOot3dSoundInstrument(const std::filesystem::path &romfs,
                                                       uint64_t offset, uint64_t size,
                                                       uint32_t soundId,
                                                       const std::map<int, int32_t> &variables);

// Renders one note of `instrument` at `key` into `stereo` (interleaved float at `rate`) from frame
// `startFrame`: held for `seconds` with the instrument's envelope (its GameEnvelope when set), then
// its release; or, with `stopAtEnd`, stopped there at once (as a sound stopped with no fade, a
// 2 ms ramp against a click). `gain` scales the wave's samples; the region's pan applies.
void RenderOot3dInstrumentNote(const GameInstrument &instrument, int key, double seconds,
                               float gain, uint32_t rate, size_t startFrame,
                               std::vector<float> &stereo, bool stopAtEnd = false);
} // namespace Oot3dNativeGame
