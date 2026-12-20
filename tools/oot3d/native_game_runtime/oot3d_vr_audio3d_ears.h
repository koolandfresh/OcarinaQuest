#pragma once

// Measured ears for directional sound in VR: one mono voice in, two ears out. Ported from TimeSplitters 2 VR's
// head model (xboxrecomp/src/hle: audio_hrtf.c, audio_ears.h, audio_output_sdl.c's ears_run and
// far_coefficient), measured-ears path only:
//   - each ear hears the sound its own delay after it reached the head: Woodworth's extra way round a head of
//     kHeadRadius (the only interaural time difference; the measured responses are minimum-phase without it);
//   - each ear's filter is the measured response (sadie_hrtf/, 64 taps) for the sound's direction, blended from
//     the four nearest measurements, and blended toward no filter as the sound comes within kNearOut of the
//     head's middle (none at kNearIn): a sound that close has no side;
//   - a one-pole distance low-pass ahead of both ears, open near and closing toward kFarHz far away;
//   - delays, levels, the low-pass and the filters glide across each block: no zipper steps or clicks.

#include <cstdint>

namespace Oot3dA32Window::Audio3d {

inline constexpr uint32_t kHrtfTaps = 64U;
inline constexpr float kHeadRadius = 0.0875F;   // metres (Brown and Duda's)
inline constexpr float kSoundSpeed = 343.0F;    // metres a second
inline constexpr float kNearIn = 0.15F;         // metres: no side at all within this of the head's middle
inline constexpr float kNearOut = 0.5F;         // ... the whole measured filter from here out
inline constexpr float kOpenHz = 20000.0F;      // the distance low-pass: open
inline constexpr float kFarHz = 4000.0F;        // ... at the far end of the distance scale

// Where a sound is for the ears (MeasuredEars): each ear's delay (seconds), the direction from the head (unit
// vector, x right, y up, z ahead), how much of the measured filter applies (0 at the head's middle, 1 from
// kNearOut out) and how far off it is for the low-pass (0 near .. 1 far).
struct Ears {
    float Delay[2] = {0.0F, 0.0F};
    float Dir[3] = {0.0F, 0.0F, 1.0F};
    float Round = 0.0F;
    float Distant = 0.0F;
};

struct HrtfSet;

// Whether the table is usable, and where it came from (for the log).
bool HrtfPresent();
const char *HrtfSource();
// The set at a sample rate: the table's own within 2 %, else resampled once and kept. Takes a few milliseconds
// the first time for a rate: call it before the audio thread needs it. nullptr without a table.
const HrtfSet *HrtfAt(uint32_t rate);
// Each ear's filter for a sound from `dir` (unit vector: x right, y up, z ahead).
void HrtfFilters(const HrtfSet *set, const float dir[3], float left[kHrtfTaps], float right[kHrtfTaps]);

// The ears for a sound from the unit direction (x, y, z) `metres` from the head's middle (audio_ears.h).
Ears MeasuredEars(float x, float y, float z, float metres);

// One voice's state between blocks.
struct EarState {
    bool Live = false;
    uint32_t Pos = 0U;
    float Ring[128] = {};
    float Delay[2] = {}, Gain[2] = {};
    bool HaveFilter = false;
    uint32_t HistoryPos = 0U;
    float History[2][2 * kHrtfTaps] = {};
    float Filter[2][kHrtfTaps] = {};
    float Dir[3] = {}, Round = 0.0F;
    float LowY = 0.0F, LowA = 1.0F;
};

// `frames` of mono `in` heard by both ears, added (times each ear's level, gliding to `gainTo`) into the
// interleaved stereo `out`. Without a set (`hrtf` nullptr) both ears hear the sound unfiltered.
void RunEars(EarState &state, const Ears &ears, const float gainTo[2], const HrtfSet *hrtf, uint32_t rate,
             const float *in, float *out, uint32_t frames);

} // namespace Oot3dA32Window::Audio3d
