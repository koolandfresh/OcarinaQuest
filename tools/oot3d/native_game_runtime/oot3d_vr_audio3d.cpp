// Directional sound in VR (oot3d_vr_audio3d.h). The approach follows TimeSplitters 2 VR's 3D sound
// (xboxrecomp/src/hle: hle_dsound_3d.c's distance cues, audio_output_sdl.c's ears placed again from the head's
// newest pose as the device takes the samples), on OoT3D's own positioned sounds.
#include "oot3d_vr_audio3d.h"

#include "oot3d_native_a32_dsp_hle.h"
#include "oot3d_native_a32_memory.h"
#include "oot3d_vr_audio3d_ears.h"
#include "oot3d_vr_camera.h"

#include "fast/vr/vr_head.h"
#include "oot3d_vr_morpha.h"
#include "ship/audio/AudioPlayer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <climits>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__ANDROID__) || defined(__linux__)
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace Oot3dA32Window {
namespace {

using Oot3dNativeGame::NativeA32Memory;
using Oot3dNativeGame::NativeDspSpatialVoices;
namespace A3 = Audio3d;

// The game's positioned sounds (EUR code.bin): the sound manager's bit mask of table entries in use (+0x14), the
// table of 32 entries 0xA0 apart (each an nw::snd::Sound3DActor, its +0x68 the position, then the game's own
// fields: +0x84 the position it follows - kUnplaced for a sound given none - and +0x9C its BasicSound), the
// listener (nw::snd::Sound3DListener: +0x00 its MTX34, the game's camera view, set at 0x004535D8 each frame).
constexpr uint32_t kSoundManager = 0x0054ABB4U;
constexpr uint32_t kSoundTable = 0x005AFE08U;
constexpr uint32_t kSoundEntrySize = 0xA0U;
constexpr uint32_t kEntryPosition = 0x68U;
constexpr uint32_t kEntryFollows = 0x84U;
constexpr uint32_t kEntrySound = 0x9CU;
constexpr uint32_t kUnplaced = 0x005B12B0U;
constexpr uint32_t kListener = 0x005B1244U;
constexpr uint32_t kSoundId = 0x9CU;   // BasicSound +0x9C: its archive id
// From a DSP source to its sound: the CTR SDK's nn::snd voices, one per DSP source (0x6C apart; +0x30 the
// user argument its owner allocated it with: NW4C's driver voice, whose +0x00 points back; +0x68 the SDK's
// own per-source object, 0x8C apart, whose +0x00 is the source's number), the driver voice's +0x10 channel
// (+0x134 back to the driver voice), the channel's +0x130 owner (a sequence track, whose +0xC0 is its player
// inside the BasicSound, or the player itself).
constexpr uint32_t kVoices = 0x005B79D8U;
constexpr uint32_t kVoiceSize = 0x6CU;
constexpr uint32_t kVoiceOwner = 0x30U;
constexpr uint32_t kVoiceSdk = 0x68U;
constexpr uint32_t kSdkVoices = 0x005B83F8U;
constexpr uint32_t kSdkVoiceSize = 0x8CU;
constexpr uint32_t kDriverChannel = 0x10U;
constexpr uint32_t kChannelDriver = 0x134U;
constexpr uint32_t kChannelOwner = 0x130U;
constexpr uint32_t kTrackPlayer = 0xC0U;
constexpr uint32_t kSequencePlayer = 0xF4U; // BasicSound to NW4C sequence player
constexpr uint32_t kIceDungeon = 0x010005C5U; // NA_BGM_ICE_DUNGEON
constexpr uint32_t kSoundSpan = 0x400U;   // a BasicSound and the players inside it
// Link: the play state (0x005043E0), its +0x20AC the player actor (0x2A4C bytes; +0x28 its world position)
constexpr uint32_t kPlayState = 0x005043E0U;
constexpr uint32_t kPlayPlayer = 0x20ACU;
constexpr uint32_t kPlayerSize = 0x2A4CU;
constexpr uint32_t kActorWorld = 0x28U;

constexpr size_t kSources = NativeDspSpatialVoices::Count;
constexpr size_t kDspFrames = NativeDspSpatialVoices::Frames;
constexpr size_t kTestVoice = kSources;            // the test tone's own ears
constexpr uint32_t kRate = Oot3dNativeGame::NativeA32DspHle::NativeSampleRate;
constexpr uint32_t kFlatFrames = 1024U;            // the most a block holds (other sound comes in pieces)
constexpr uint32_t kRingBlocks = 128U;             // about 0.6 s of DSP frames

// Distance cues (TimeSplitters 2 VR's): the low-pass open within kNearDistance, closing by log distance to
// kFarHz at kFarDistance; the send to the game's effects (its reverb) falls kWetSlope times the dry sound's
// free-field dB beyond kNearDistance, at most kWetLift dB wetter.
constexpr float kNearDistance = 2.0F;   // metres
constexpr float kFarDistance = 60.0F;
constexpr float kWetSlope = 0.7F;
constexpr float kWetLift = 6.0F;        // dB
// The ears' level against the game's dry level of the same sound (the measured responses keep a sound straight
// ahead at its loudness per ear; the game's pan puts 1/sqrt(2) of it in each ear at the middle)
constexpr float kEarGain = 0.7071F;

struct Voice {
    uint8_t Source = 0U;
    uint64_t Key = 0U;          // what is playing on the source (a new sound starts new ears)
    float At[3] = {};           // the game camera's view (x right, y up, -z ahead), game units
    bool Own = false;           // Link's own sound: at the head's mouth (kMouth), wherever the game has it
    float Mono[kDspFrames] = {};
};

struct Block {
    uint32_t Frames = 0U;
    uint32_t VoiceCount = 0U;
    bool Mirrored = false;
    float Units = 40.0F;
    int16_t Flat[2U * kFlatFrames] = {};
    Voice Voices[kSources + 1U];
};

struct HeadMotion {
    float R[3][3] = {{1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    float T[3] = {};   // game units
};

bool EnvOn(const char *name, bool fallback) {
    const char *value = std::getenv(name);
    if (value == nullptr || *value == '\0') return fallback;
    return *value != '0';
}

double EnvNumber(const char *name, double fallback) {
    const char *value = std::getenv(name);
    return value != nullptr && *value != '\0' ? std::atof(value) : fallback;
}

double Seconds() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

bool Trace() {
    static const bool trace = EnvOn("TRIAEVUM_VR_AUDIO3D_TRACE", false);
    return trace;
}

// The WAV tap (TRIAEVUM_VR_AUDIO3D_WAV): the output as the player gets it, from either thread (one at a time:
// whichever thread holds the audio player)
struct WavTap {
    std::mutex Mutex;
    FILE *File = nullptr;
    bool Done = false;
    double From = 0.0, Length = 30.0;
    uint32_t DataBytes = 0U;

    void Header() {
        const uint32_t rate = kRate, byteRate = kRate * 4U, riff = 36U + DataBytes;
        const uint16_t pcm = 1U, channels = 2U, align = 4U, bits = 16U;
        const uint32_t fmtSize = 16U;
        std::fseek(File, 0, SEEK_SET);
        std::fwrite("RIFF", 1, 4, File), std::fwrite(&riff, 4, 1, File), std::fwrite("WAVEfmt ", 1, 8, File);
        std::fwrite(&fmtSize, 4, 1, File), std::fwrite(&pcm, 2, 1, File), std::fwrite(&channels, 2, 1, File);
        std::fwrite(&rate, 4, 1, File), std::fwrite(&byteRate, 4, 1, File), std::fwrite(&align, 2, 1, File);
        std::fwrite(&bits, 2, 1, File), std::fwrite("data", 1, 4, File), std::fwrite(&DataBytes, 4, 1, File);
        std::fseek(File, 0, SEEK_END);
    }

    void Write(const int16_t *stereo, size_t frames) {
        static const char *path = std::getenv("TRIAEVUM_VR_AUDIO3D_WAV");
        if (path == nullptr || Done) return;
        std::scoped_lock lock(Mutex);
        if (File == nullptr) {
            From = EnvNumber("TRIAEVUM_VR_AUDIO3D_WAV_FROM", 0.0);
            Length = EnvNumber("TRIAEVUM_VR_AUDIO3D_WAV_SECONDS", 30.0);
            if (Seconds() < From) return;
            File = std::fopen(path, "wb");
            if (File == nullptr) {
                Done = true;
                return;
            }
            Header();
            std::fprintf(stderr, "TRIAEVUM_VR audio3d: the output to %s from %.1f s\n", path, Seconds());
        }
        std::fwrite(stereo, sizeof(int16_t) * 2U, frames, File);
        DataBytes += static_cast<uint32_t>(frames * 4U);
        if ((DataBytes / 4U) % kRate < frames) Header();
        if (DataBytes / 4U >= static_cast<uint32_t>(Length * kRate)) {
            Header();
            std::fclose(File);
            File = nullptr;
            Done = true;
            std::fprintf(stderr, "TRIAEVUM_VR audio3d: the output's WAV is complete (%.1f s)\n", Length);
        }
    }
};

struct Engine {
    // The ring of blocks from the game thread to the output thread (one writer, one reader)
    std::vector<Block> Ring = std::vector<Block>(kRingBlocks);
    std::atomic<uint32_t> Head{0U}, Tail{0U};
    std::atomic<uint32_t> RingFrames{0U};
    std::thread Worker;
    std::atomic<bool> Started{false}, Owned{false}, Stop{false}, Idle{true};
    std::shared_ptr<Ship::AudioPlayer> Player;
    int32_t Target = 0, Cushion = 0, OriginalDesired = 0;
    const A3::HrtfSet *Hrtf = nullptr;

    // Game thread
    NativeDspSpatialVoices Voices;
    std::array<uint64_t, kSources> Keys{};
    std::array<std::array<float, 3>, kSources> At{};
    std::array<uint32_t, kSources> Ids{};
    std::array<bool, kSources> Own{};
    bool Mirrored = false;
    float Units = 40.0F;
    uint32_t Noise = 0x12345678U;
    WavTap Tap;
    // This refresh's DSP frames, filled in the ring past Head but not yet handed over (VrAudio3dSubmit takes
    // them with the game thread's final stereo: the transitions' fades and holds applied)
    uint32_t Staged = 0U;
    float SubmitGain = 1.0F;
    // A fade-out asked for (VrAudio3dFadeOut): the blocks handed over before FadeCut fade over FadeFrames, the
    // rest of them is dropped, and the player's queue is cleared first
    std::atomic<bool> FadeRequest{false};
    std::atomic<uint32_t> FadeCut{0U};
    std::atomic<uint32_t> FadeFrames{0U};

    // Output thread
    std::array<A3::EarState, kSources + 1U> Ears{};
    std::array<uint64_t, kSources + 1U> EarKey{};
    std::array<bool, kSources + 1U> EarLive{};
    std::vector<float> Mix = std::vector<float>(2U * kFlatFrames);
    std::vector<int16_t> Out = std::vector<int16_t>(2U * kFlatFrames);

    // Measurements (output thread writes, the trace reads)
    std::atomic<uint64_t> VoiceBlocks{0U}, RenderNanoseconds{0U}, Blocks{0U}, Starves{0U}, Drops{0U}, Overflows{0U};
    std::atomic<uint64_t> DeviceStarves{0U}, DroppedFrames{0U};
    std::atomic<int32_t> DeviceLevel{0};
    uint32_t DeviceFrames = 0U;   // the device's own buffer, at the DSP's rate (0: not known)
    int PriorityResult = 0;
    std::atomic<float> LastDir[kSources + 1U][3];
    std::atomic<float> LastMetres[kSources + 1U];
    std::atomic<uint64_t> OwnBlocks{0U};
    std::atomic<float> OwnMaxOff{0.0F}, OwnMaxMetres{0.0F}, OwnMinMetres{1.0e9F};
};

// Never destroyed: the output thread may still run while the process exits
Engine &E() {
    static Engine *engine = new Engine();
    return *engine;
}

float Clamp01(float value) { return std::clamp(value, 0.0F, 1.0F); }

// 0 within kNearDistance, 1 at kFarDistance, by log distance
float DistanceFar(float metres) {
    if (!(metres > kNearDistance)) return 0.0F;
    return Clamp01(std::log(metres / kNearDistance) / std::log(kFarDistance / kNearDistance));
}

// The send to the game's effects for a sound `metres` away: its dry level falls 20 log10(d / near) dB in a free
// field; the send falls kWetSlope of that, so it is lifted the rest, at most kWetLift
float DistanceWet(float metres) {
    if (!(metres > kNearDistance)) return 1.0F;
    const float dryDb = 20.0F * std::log10(metres / kNearDistance);
    return std::pow(10.0F, std::min(kWetLift, (1.0F - kWetSlope) * dryDb) / 20.0F);
}

void QuaternionRotate(const float q[4], const float v[3], float out[3]) { Fast::Vr::Rotate(q, v, out); }

// The head's motion since the game's camera pose, in that camera's view (game units): a point the game's view
// puts at v is at R v + T from the head now. As the renderer's late look (Fast::Vr::BeginPresentedView), taken
// fresh for each run of the output thread.
HeadMotion SampleHead(float units) {
    HeadMotion motion;
    const auto &settings = Fast::Vr::CurrentSettings();
    Fast::Vr::HeadState now;
    if (!Fast::Vr::LatestRenderHead(&now)) return motion;
    const Fast::Vr::AppliedView applied = Fast::Vr::LastApplied();
    Fast::Vr::Pose camera = settings.GameCameraHead ? applied.Head : Fast::Vr::RecenterPose();
    const float *g = camera.Orientation, *n = now.Head.Orientation;
    const float inverse[4] = {-n[0], -n[1], -n[2], n[3]};
    const float q[4] = {inverse[3] * g[0] + inverse[0] * g[3] + inverse[1] * g[2] - inverse[2] * g[1],
                        inverse[3] * g[1] - inverse[0] * g[2] + inverse[1] * g[3] + inverse[2] * g[0],
                        inverse[3] * g[2] + inverse[0] * g[1] - inverse[1] * g[0] + inverse[2] * g[3],
                        inverse[3] * g[3] - inverse[0] * g[0] - inverse[1] * g[1] - inverse[2] * g[2]};
    for (int column = 0; column < 3; ++column) {
        float axis[3] = {}, turned[3];
        axis[column] = 1.0F;
        QuaternionRotate(q, axis, turned);
        for (int row = 0; row < 3; ++row) motion.R[row][column] = turned[row];
    }
    if (settings.Positional && units > 0.0F) {
        float lean[3] = {now.Head.Position[0] - camera.Position[0], now.Head.Position[1] - camera.Position[1],
                         now.Head.Position[2] - camera.Position[2]};
        if (!settings.GameCameraHead && applied.HasRoomOrigin)
            for (int axis = 0; axis < 3; ++axis) lean[axis] -= applied.RoomOrigin[axis];
        // A lean is at most an arm's length: what room-scale has not taken up as walking
        const float length = std::sqrt(lean[0] * lean[0] + lean[1] * lean[1] + lean[2] * lean[2]);
        if (length > 1.0F)
            for (float &axis : lean) axis /= length;
        const float moved[3] = {-lean[0] * units, -lean[1] * units, -lean[2] * units};
        QuaternionRotate(inverse, moved, motion.T);
    }
    return motion;
}

// Within half a metre of the game's camera a sound is the player's own: the lean is taken off it in full only
// from a metre out (TimeSplitters 2 VR's EAR_LEAN_IN / EAR_LEAN_OUT)
constexpr float kLeanIn = 0.5F, kLeanOut = 1.0F;

// Link's own sounds (his voice, steps, sword and gear): the game places them at his feet, where his body was when
// the game frame ran - in first person below and behind the head as he moves. They are heard from the mouth of
// the head as it is now (metres in the head's frame: x right, y up, -z ahead): within the near field's inner
// edge, so centred, with no delay between the ears and no distance cues.
constexpr float kMouth[3] = {0.0F, -0.08F, -0.08F};

void PlaceEars(const Voice &voice, const HeadMotion &head, float units, bool mirrored, A3::Ears *ears, float dir[3],
               float *metres) {
    static const bool ownAtMouth = EnvOn("TRIAEVUM_VR_AUDIO3D_OWN", true);
    if (voice.Own && ownAtMouth) {
        const float m = std::sqrt(kMouth[0] * kMouth[0] + kMouth[1] * kMouth[1] + kMouth[2] * kMouth[2]);
        dir[0] = kMouth[0] / m, dir[1] = kMouth[1] / m, dir[2] = -kMouth[2] / m;
        *metres = m;
        *ears = A3::MeasuredEars(dir[0], dir[1], dir[2], m);
        ears->Distant = 0.0F;
        return;
    }
    float p[3] = {voice.At[0], voice.At[1], voice.At[2]};
    // A mirrored world (Master Quest): heard where it is seen
    if (mirrored) p[0] = -p[0];
    const float distance = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]) / units;
    const float w = Clamp01((distance - kLeanIn) / (kLeanOut - kLeanIn));
    float q[3];
    for (int row = 0; row < 3; ++row)
        q[row] = head.R[row][0] * p[0] + head.R[row][1] * p[1] + head.R[row][2] * p[2] + w * head.T[row];
    const float m = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
    if (m > 0.0F) dir[0] = q[0] / m, dir[1] = q[1] / m, dir[2] = -q[2] / m;
    else dir[0] = 0.0F, dir[1] = 0.0F, dir[2] = 1.0F;
    *metres = m / units;
    *ears = A3::MeasuredEars(dir[0], dir[1], dir[2], *metres);
    ears->Distant = EnvOn("TRIAEVUM_VR_AUDIO3D_LOWPASS", true) ? DistanceFar(*metres) : 0.0F;
}

// One block heard: the flat mix plus each voice through its ears, as the player takes it
void Render(Engine &e, const Block &block, const HeadMotion &head) {
    const uint32_t frames = block.Frames;
    for (uint32_t index = 0; index < frames * 2U; ++index) e.Mix[index] = static_cast<float>(block.Flat[index]);
    std::array<bool, kSources + 1U> seen{};
    const auto begun = std::chrono::steady_clock::now();
    const float gain[2] = {kEarGain, kEarGain};
    for (uint32_t index = 0; index < block.VoiceCount; ++index) {
        const Voice &voice = block.Voices[index];
        const size_t source = voice.Source;
        if (source > kSources || frames != kDspFrames) continue;
        if (!e.EarLive[source] || e.EarKey[source] != voice.Key) e.Ears[source].Live = false;
        e.EarKey[source] = voice.Key;
        seen[source] = true;
        A3::Ears ears;
        float dir[3], metres = 0.0F;
        PlaceEars(voice, head, block.Units > 0.0F ? block.Units : 40.0F, block.Mirrored, &ears, dir, &metres);
        A3::RunEars(e.Ears[source], ears, gain, e.Hrtf, kRate, voice.Mono, e.Mix.data(), frames);
        for (int axis = 0; axis < 3; ++axis) e.LastDir[source][axis].store(dir[axis], std::memory_order_relaxed);
        e.LastMetres[source].store(metres, std::memory_order_relaxed);
        if (voice.Own) {   // The trace: where Link's own sounds were heard (furthest off the front, distances)
            const float off = std::fabs(std::atan2(dir[0], dir[2])) * 57.29578F;
            e.OwnBlocks.fetch_add(1U, std::memory_order_relaxed);
            if (off > e.OwnMaxOff.load(std::memory_order_relaxed)) e.OwnMaxOff.store(off, std::memory_order_relaxed);
            if (metres > e.OwnMaxMetres.load(std::memory_order_relaxed)) e.OwnMaxMetres.store(metres, std::memory_order_relaxed);
            if (metres < e.OwnMinMetres.load(std::memory_order_relaxed)) e.OwnMinMetres.store(metres, std::memory_order_relaxed);
        }
    }
    for (size_t source = 0; source <= kSources; ++source) {
        if (!seen[source]) e.Ears[source].Live = false;
        e.EarLive[source] = seen[source];
    }
    if (block.VoiceCount != 0U) {
        e.VoiceBlocks.fetch_add(block.VoiceCount, std::memory_order_relaxed);
        e.RenderNanoseconds.fetch_add(static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - begun).count()),
            std::memory_order_relaxed);
    }
    for (uint32_t index = 0; index < frames * 2U; ++index)
        e.Out[index] = static_cast<int16_t>(std::clamp(std::lrint(e.Mix[index]), -32768L, 32767L));
}

// The output thread's short waits: on Windows a high-resolution waitable timer (a plain sleep can last a whole
// 15.6 ms scheduler tick, long enough to leave the player's queue short), elsewhere a plain sleep
void ShortSleep(int milliseconds) {
#if defined(_WIN32)
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
    static thread_local HANDLE timer = [] {
        HANDLE made = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        return made != nullptr ? made : CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    }();
    LARGE_INTEGER due;
    due.QuadPart = -static_cast<LONGLONG>(milliseconds) * 10000;
    if (timer != nullptr && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
        (void)WaitForSingleObject(timer, INFINITE);
        return;
    }
#endif
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

// The output thread's priority: Windows' highest; on Android the platform's urgent-audio level (nice -19, as
// android.os.Process.THREAD_PRIORITY_URGENT_AUDIO), else -16. The result goes in the 10-second line.
void RaiseThreadPriority(Engine &e) {
#if defined(_WIN32)
    e.PriorityResult = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) ? 0 : -1;
#elif defined(__ANDROID__) || defined(__linux__)
    e.PriorityResult = setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), -19);
    if (e.PriorityResult != 0) e.PriorityResult = setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), -16);
    if (e.PriorityResult == 0) e.PriorityResult = getpriority(PRIO_PROCESS, static_cast<id_t>(gettid()));
    else e.PriorityResult = 100;   // not raised
#else
    (void)e;
#endif
}

// Every 10 s (always on Android, with TRIAEVUM_VR_AUDIO3D_TRACE elsewhere): the player's queue at its lowest and
// highest, how often the device found it empty, how often the ring ran dry, the bursts dropped, the blocks
// heard and the time a voice's block takes
struct OutputStats {
    std::chrono::steady_clock::time_point Next = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    int32_t LowLevel = INT32_MAX, HighLevel = 0;
    uint64_t Blocks = 0U, Starves = 0U, DeviceStarves = 0U, Drops = 0U, DroppedFrames = 0U, VoiceBlocks = 0U, Nanos = 0U;
    double LongestGapMs = 0.0, LongestPlayerMs = 0.0, LongestHeadMs = 0.0;
    std::chrono::steady_clock::time_point LastLoop = std::chrono::steady_clock::now();
};

void ReportOutput(Engine &e, OutputStats &s) {
#if defined(__ANDROID__)
    constexpr bool always = true;
#else
    constexpr bool always = false;
#endif
    if (!always && !Trace()) return;
    if (std::chrono::steady_clock::now() < s.Next) return;
    s.Next = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    const uint64_t blocks = e.Blocks.load(), starves = e.Starves.load(), device = e.DeviceStarves.load();
    const uint64_t drops = e.Drops.load(), dropped = e.DroppedFrames.load(), voices = e.VoiceBlocks.load();
    const uint64_t nanos = e.RenderNanoseconds.load();
    const double perVoice = voices > s.VoiceBlocks ? (nanos - s.Nanos) / 1000.0 / static_cast<double>(voices - s.VoiceBlocks) : 0.0;
    const double perBlock = blocks > s.Blocks ? (nanos - s.Nanos) / 1000.0 / static_cast<double>(blocks - s.Blocks) : 0.0;
    std::fprintf(stderr,
                 "TRIAEVUM_VR audio3d 10 s: player queue %d..%d frames (kept at %d, device buffer %u, ring %u), device "
                 "starved %llu, ring ran dry %llu, bursts dropped %llu (%llu frames), blocks %llu, voice blocks %llu, "
                 "%.1f us a voice block, %.1f us a block, longest wait %.1f ms (player calls %.1f, head %.1f), priority %d\n",
                 s.LowLevel == INT32_MAX ? 0 : s.LowLevel, s.HighLevel, e.Target, e.DeviceFrames, e.RingFrames.load(),
                 static_cast<unsigned long long>(device - s.DeviceStarves), static_cast<unsigned long long>(starves - s.Starves),
                 static_cast<unsigned long long>(drops - s.Drops), static_cast<unsigned long long>(dropped - s.DroppedFrames),
                 static_cast<unsigned long long>(blocks - s.Blocks), static_cast<unsigned long long>(voices - s.VoiceBlocks),
                 perVoice, perBlock, s.LongestGapMs, s.LongestPlayerMs, s.LongestHeadMs, e.PriorityResult);
    s.LowLevel = INT32_MAX, s.HighLevel = 0, s.LongestGapMs = 0.0, s.LongestPlayerMs = 0.0, s.LongestHeadMs = 0.0;
    s.Blocks = blocks, s.Starves = starves, s.DeviceStarves = device, s.Drops = drops, s.DroppedFrames = dropped;
    s.VoiceBlocks = voices, s.Nanos = nanos;
}

// The output thread: keeps the player's queue at Target frames from the ring, each block heard from the head's
// pose as it goes in; after the ring ran dry it waits for Cushion frames (the game's own prebuffer, less what
// the player holds) before going on. The player's queue is never left below one device buffer while there is
// sound in the ring: the device would then play silence for the rest of its buffer (the Quest's choppy sound
// with a queue shorter than SDL's 1024-frame buffer).
void WorkerMain() {
    Engine &e = E();
    RaiseThreadPriority(e);
    OutputStats stats;
    bool starving = true;
    auto waitingSince = std::chrono::steady_clock::now();
    uint32_t lowest = UINT32_MAX;
    auto windowEnd = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    // A fade-out in progress: the blocks before `cut` fade over `fadeFrames`, the rest of them dropped
    bool fading = false;
    uint32_t cut = 0U, fadeFrames = 0U, faded = 0U;
    while (!e.Stop.load()) {
        const auto now = std::chrono::steady_clock::now();
        stats.LongestGapMs = std::max(stats.LongestGapMs, std::chrono::duration<double, std::milli>(now - stats.LastLoop).count());
        stats.LastLoop = now;
        ReportOutput(e, stats);
        if (e.FadeRequest.exchange(false)) {
            e.Player->Flush();   // what the player still holds goes; the fade starts from the ring
            fading = true, cut = e.FadeCut.load(), fadeFrames = std::max(1U, e.FadeFrames.load()), faded = 0U;
        }
        const bool owned = e.Owned.load();
        const uint32_t queued = e.RingFrames.load();
        if (queued == 0U && !owned) {
            e.Idle.store(true);
            ShortSleep(2);
            stats.LastLoop = std::chrono::steady_clock::now();
            continue;
        }
        e.Idle.store(false);
        if (starving) {
            // Waits for the prebuffer, or for as long as the prebuffer lasts once something is waiting: sound that
            // comes alone (the pause panel's blips while the game is held) is not kept back
            const auto now = std::chrono::steady_clock::now();
            if (queued == 0U) waitingSince = now;
            const bool waitedLongEnough =
                std::chrono::duration<double>(now - waitingSince).count() * kRate >= static_cast<double>(e.Cushion);
            if (queued < static_cast<uint32_t>(e.Cushion) && owned && !fading && !waitedLongEnough) {
                ShortSleep(1);
                continue;
            }
            starving = false;
        }
        // The ring never below the prebuffer and 50 ms for a whole second (the game caught up in a burst after a
        // stall, or the clocks drift apart): the oldest blocks are dropped back to it, so the sound keeps its
        // time with the pictures
        lowest = std::min(lowest, e.RingFrames.load());
        if (std::chrono::steady_clock::now() >= windowEnd) {
            windowEnd = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            uint32_t surplus = lowest > static_cast<uint32_t>(e.Cushion) + kRate / 20U ? lowest - e.Cushion : 0U;
            lowest = UINT32_MAX;
            if (surplus >= kDspFrames) e.Drops.fetch_add(1U);
            while (surplus >= kDspFrames) {
                const uint32_t tail = e.Tail.load();
                if (tail == e.Head.load(std::memory_order_acquire)) break;
                const uint32_t frames = e.Ring[tail % kRingBlocks].Frames;
                surplus -= std::min(surplus, frames);
                e.RingFrames.fetch_sub(frames);
                e.DroppedFrames.fetch_add(frames);
                e.Tail.store(tail + 1U, std::memory_order_release);
            }
        }
        const auto askedAt = std::chrono::steady_clock::now();
        int32_t level = e.Player->Buffered();
        stats.LongestPlayerMs = std::max(stats.LongestPlayerMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - askedAt).count());
        e.DeviceLevel.store(level, std::memory_order_relaxed);
        stats.LowLevel = std::min(stats.LowLevel, level);
        stats.HighLevel = std::max(stats.HighLevel, level);
        // The device took everything: whatever it plays until the next block is silence
        if (level == 0 && e.Blocks.load() != 0U && !starving) e.DeviceStarves.fetch_add(1U);
        const float units = Fast::Vr::UnitsPerMetre();
        const auto headAt = std::chrono::steady_clock::now();
        const HeadMotion head = SampleHead(units > 0.0F ? units : 40.0F);
        stats.LongestHeadMs = std::max(stats.LongestHeadMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - headAt).count());
        while (level < e.Target) {
            const uint32_t tail = e.Tail.load(std::memory_order_relaxed);
            if (tail == e.Head.load(std::memory_order_acquire)) {
                if (level < static_cast<int32_t>(kDspFrames) && owned) {
                    starving = true;
                    e.Starves.fetch_add(1U);
                }
                break;
            }
            const Block &block = e.Ring[tail % kRingBlocks];
            const bool beforeCut = fading && static_cast<int32_t>(cut - tail) > 0;
            if (fading && !beforeCut) fading = false;
            if (beforeCut && faded >= fadeFrames) {   // past the fade: dropped
                e.RingFrames.fetch_sub(block.Frames);
                e.Tail.store(tail + 1U, std::memory_order_release);
                continue;
            }
            Render(e, block, head);
            if (beforeCut) {
                for (uint32_t frame = 0; frame < block.Frames; ++frame, ++faded) {
                    const float gain = faded < fadeFrames ? 1.0F - static_cast<float>(faded) / static_cast<float>(fadeFrames) : 0.0F;
                    e.Out[frame * 2U] = static_cast<int16_t>(e.Out[frame * 2U] * gain);
                    e.Out[frame * 2U + 1U] = static_cast<int16_t>(e.Out[frame * 2U + 1U] * gain);
                }
            }
            e.Tap.Write(e.Out.data(), block.Frames);
            const auto played = std::chrono::steady_clock::now();
            e.Player->Play(reinterpret_cast<const uint8_t *>(e.Out.data()), block.Frames * 2U * sizeof(int16_t));
            stats.LongestPlayerMs = std::max(stats.LongestPlayerMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - played).count());
            level += static_cast<int32_t>(block.Frames);
            e.RingFrames.fetch_sub(block.Frames);
            e.Blocks.fetch_add(1U);
            e.Tail.store(tail + 1U, std::memory_order_release);
        }
        // Not asked again before the queue can have lost a few milliseconds: each question takes the audio device's
        // lock, which SDL's own thread needs to take its next buffer (asked every millisecond, that thread misses some)
        ShortSleep(e.DeviceFrames != 0U ? 4 : 1);
    }
    e.Idle.store(true);
}

// A free block for the game thread to fill (past the staged ones), or nullptr when the ring is full
Block *BackBlock(Engine &e) {
    const uint32_t head = e.Head.load(std::memory_order_relaxed) + e.Staged;
    if (head - e.Tail.load(std::memory_order_acquire) >= kRingBlocks) {
        e.Overflows.fetch_add(1U);
        return nullptr;
    }
    return &e.Ring[head % kRingBlocks];
}

// Hands over the block BackBlock gave (no staged blocks may be pending)
void PushBlock(Engine &e, const Block &block) {
    e.RingFrames.fetch_add(block.Frames);
    e.Head.store(e.Head.load(std::memory_order_relaxed) + 1U, std::memory_order_release);
}

void StopOwning(Engine &e) {
    e.Owned.store(false);
    e.Staged = 0U;
    // The ring heard out before the game thread plays again itself (in order); a moment in the menu
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(600);
    while ((!e.Idle.load() || e.RingFrames.load() != 0U) && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (e.Player != nullptr && e.OriginalDesired > 0) e.Player->SetDesiredBuffered(e.OriginalDesired);
    std::fprintf(stderr, "TRIAEVUM_VR audio3d: off - the game's own stereo mix\n");
}

void StopAtExit() {
    Engine &e = E();
    if (!e.Started.load()) return;
    e.Owned.store(false);
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
    while (!e.Idle.load() && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    e.Stop.store(true);
    if (e.Worker.joinable()) e.Worker.detach();
}

void StartOwning(Engine &e, const std::shared_ptr<Ship::AudioPlayer> &player) {
    e.Player = player;
    e.Hrtf = A3::HrtfAt(kRate);   // the set at the DSP's rate, made here (a few ms) rather than on the output thread
    e.OriginalDesired = player->GetDesiredBuffered();
    // The player's queue: the device takes its sound a whole device buffer at a time (SDL: the negotiated
    // samples, 1024 at the game's 32728 Hz, about 31 ms; it converts to the device's own rate behind that, with
    // its own state), so the queue is kept at two device buffers and a DSP frame - one can go while the next is
    // made - and at least 40 ms; WASAPI (its engine takes 10 ms at a time) at 50 ms, which outlasts the output thread being kept off a busy CPU for 30-45 ms. The head's turn reaches the
    // ears through this queue; the rest of the game's prebuffer waits in the ring.
    e.DeviceFrames = 0U;
    if (const auto *sdl = dynamic_cast<const Ship::SDLAudioPlayer *>(player.get())) {
        const auto &negotiation = sdl->Negotiation();
        if (negotiation.ObtainedSamples != 0U && negotiation.ObtainedFrequency > 0)
            e.DeviceFrames = static_cast<uint32_t>(static_cast<uint64_t>(negotiation.ObtainedSamples) * kRate /
                                                   static_cast<uint32_t>(negotiation.ObtainedFrequency));
    }
    const double asked = EnvNumber("TRIAEVUM_VR_AUDIO3D_DEVICE_MS", 0.0);
    int32_t target = 0;
    if (e.DeviceFrames != 0U)
        target = std::max(static_cast<int32_t>(2U * e.DeviceFrames + kDspFrames), static_cast<int32_t>(0.040 * kRate));
    else
        target = static_cast<int32_t>(0.050 * kRate);
    if (asked > 0.0) target = std::max(target, static_cast<int32_t>(asked * kRate / 1000.0));
    e.Target = std::max(static_cast<int32_t>(kDspFrames) * 2, target);
    // At least 60 ms waits in the ring besides the queue, whatever the game's own prebuffer: a game frame late on the
    // Quest must not empty it
    e.Cushion = std::max(static_cast<int32_t>(0.060 * kRate), e.OriginalDesired - e.Target);
    // WASAPI starts its stream once this much is queued
    player->SetDesiredBuffered(e.Target);
    e.Staged = 0U;
    e.SubmitGain = 1.0F;
    e.Owned.store(true);
    if (!e.Started.exchange(true)) {
        e.Worker = std::thread(WorkerMain);
        std::atexit(StopAtExit);
    }
    std::fprintf(stderr,
                 "TRIAEVUM_VR audio3d: on - positioned sounds through measured ears (%s), the player kept at %d frames "
                 "(%.0f ms; device buffer %u frames), %d more waiting (the game's prebuffer)\n",
                 e.Hrtf != nullptr ? A3::HrtfSource() : "none: unfiltered", e.Target, e.Target * 1000.0 / kRate,
                 e.DeviceFrames, e.Cushion);
}

// The listener's matrix (the game camera's view): false while it is not a rigid view with a place
bool ReadListener(NativeA32Memory &memory, float m[12]) {
    for (uint32_t index = 0; index < 12U; ++index) {
        uint32_t bits = 0U;
        if (!memory.Read32(kListener + index * 4U, &bits)) return false;
        m[index] = std::bit_cast<float>(bits);
        if (!std::isfinite(m[index])) return false;
    }
    for (int row = 0; row < 3; ++row) {
        const float length = m[row * 4] * m[row * 4] + m[row * 4 + 1] * m[row * 4 + 1] + m[row * 4 + 2] * m[row * 4 + 2];
        if (std::fabs(length - 1.0F) > 0.05F || std::fabs(m[row * 4 + 3]) > 1.0e6F) return false;
    }
    return true;
}

constexpr float kListenerReach = 300.0F;   // game units

// The listener at VR's camera: the view it last submitted (eye, look-at point, up), as a view matrix laid out as
// the game's listener (rows right, up, back; x right, y up, -z ahead). Left alone when there is none.
void ViewListener(float m[12]) {
    float eye[3], at[3], up[3];
    if (!Oot3dA32Window::VrSubmittedView(eye, at, up)) return;
    // A view left from before (a scene change, a camera VR does not move): the game's own is kept
    float place[3];
    for (int axis = 0; axis < 3; ++axis)
        place[axis] = -(m[axis] * m[3] + m[4 + axis] * m[7] + m[8 + axis] * m[11]);
    const float apart[3] = {eye[0] - place[0], eye[1] - place[1], eye[2] - place[2]};
    if (!(apart[0] * apart[0] + apart[1] * apart[1] + apart[2] * apart[2] < kListenerReach * kListenerReach)) return;
    float f[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]};
    float r[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]};
    const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    const float rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    if (!(fl > 1.0e-4F) || !(rl > 1.0e-4F) || !std::isfinite(eye[0] + eye[1] + eye[2])) return;
    for (int axis = 0; axis < 3; ++axis) f[axis] /= fl, r[axis] /= rl;
    const float u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
    const float *rows[3] = {r, u, f};
    const float sign[3] = {1.0F, 1.0F, -1.0F};
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) m[row * 4 + column] = sign[row] * rows[row][column];
        m[row * 4 + 3] = -(m[row * 4] * eye[0] + m[row * 4 + 1] * eye[1] + m[row * 4 + 2] * eye[2]);
    }
}

uint32_t Read(NativeA32Memory &memory, uint32_t address) {
    uint32_t value = 0U;
    return address != 0U && memory.Read32(address, &value) ? value : 0U;
}

struct Placed {
    uint32_t Sound = 0U, Entry = 0U;
    float Position[3] = {};
    bool Own = false;
};

void Probe(NativeA32Memory &memory);

} // namespace

void UpdateVrAudio3d(NativeA32Memory &memory, const std::shared_ptr<Ship::AudioPlayer> &player, bool audioDisabled) {
    Engine &e = E();
    Probe(memory);
    const bool wanted = Fast::Vr::CurrentSettings().Sound3d && !audioDisabled && player != nullptr &&
                        player->IsInitialized() && Fast::Vr::Requested();
    if (wanted && !e.Owned.load()) StartOwning(e, player);
    else if (!wanted && e.Owned.load()) StopOwning(e);
    if (Trace() && !e.Owned.load() && player != nullptr && player->IsInitialized()) {
        static double nextOff = 0.0;
        if (Seconds() >= nextOff) {
            nextOff = Seconds() + 1.0;
            std::fprintf(stderr, "TRIAEVUM_VR audio3d %.1f s (off): player %d frames, the game thread's own stereo\n",
                         Seconds(), player->Buffered());
        }
    }
    if (Trace() && e.Owned.load()) {
        static double next = 0.0;
        if (Seconds() >= next) {
            next = Seconds() + 1.0;
            const uint64_t voices = e.VoiceBlocks.load(), nanos = e.RenderNanoseconds.load();
            static uint64_t lastVoices = 0U, lastNanos = 0U;
            const double perVoice = voices > lastVoices ? (nanos - lastNanos) / 1000.0 / (voices - lastVoices) : 0.0;
            // The share of one core a voice takes: its 160-frame block's time over the block's own 4.9 ms
            std::fprintf(stderr,
                         "TRIAEVUM_VR audio3d %.1f s: player %d frames, ring %u, blocks %llu, starved %llu, dropped %llu, "
                         "ring full %llu; %.1f us a voice block (%.2f%% of a core a voice)\n",
                         Seconds(), e.DeviceLevel.load(), e.RingFrames.load(),
                         static_cast<unsigned long long>(e.Blocks.load()), static_cast<unsigned long long>(e.Starves.load()),
                         static_cast<unsigned long long>(e.Drops.load()), static_cast<unsigned long long>(e.Overflows.load()),
                         perVoice, perVoice / (kDspFrames * 1.0e6 / kRate) * 100.0);
            lastVoices = voices, lastNanos = nanos;
            static uint64_t lastOwn = 0U;
            const uint64_t own = e.OwnBlocks.load();
            if (own != lastOwn)
                std::fprintf(stderr,
                             "TRIAEVUM_VR audio3d %.1f s: Link's own sounds %llu voice blocks, at most %.0f deg off the front, "
                             "%.2f .. %.2f m\n",
                             Seconds(), static_cast<unsigned long long>(own - lastOwn), e.OwnMaxOff.exchange(0.0F),
                             e.OwnMinMetres.exchange(1.0e9F), e.OwnMaxMetres.exchange(0.0F));
            lastOwn = own;
            for (size_t source = 0; source < kSources; ++source) {
                if (!e.Voices.Spatial[source] || !e.Voices.Live[source]) continue;
                const float x = e.LastDir[source][0].load(), y = e.LastDir[source][1].load(), z = e.LastDir[source][2].load();
                std::fprintf(stderr, "  source %2zu sound %08X: %.1f m, %+.0f deg right, %+.0f deg up%s\n", source,
                             e.Ids[source], e.LastMetres[source].load(), std::atan2(x, z) * 57.29578F,
                             std::asin(std::clamp(y, -1.0F, 1.0F)) * 57.29578F, e.Own[source] ? " (Link's own)" : "");
            }
        }
    }
}

DspSourceSound DspSourceSoundOf(NativeA32Memory &memory, uint32_t source) {
    DspSourceSound of;
    const uint32_t voice = kVoices + source * kVoiceSize;
    if (Read(memory, voice + kVoiceSdk) != kSdkVoices + source * kSdkVoiceSize) return of;
    const uint32_t driver = Read(memory, voice + kVoiceOwner);
    if (driver == 0U || Read(memory, driver) != voice) return of;
    const uint32_t channel = Read(memory, driver + kDriverChannel);
    if (channel == 0U || Read(memory, channel + kChannelDriver) != driver) return of;
    of.Channel = channel;
    of.Owner = Read(memory, channel + kChannelOwner);
    if (of.Owner == 0U) return of;
    of.Player = Read(memory, of.Owner + kTrackPlayer);
    if (of.Player >= kSequencePlayer) of.Sound = of.Player - kSequencePlayer;
    return of;
}

NativeDspSpatialVoices *VrAudio3dBeginDspFrame(NativeA32Memory &memory) {
    Engine &e = E();
    if (!e.Owned.load()) return nullptr;
    e.Voices.Spatial.fill(false);
    e.Voices.NarrowStereo.fill(false);
    e.Voices.SendScale.fill(1.0F);
    float m[12];
    // The cinema screen (the title, cutscenes on the screen): the game's own stereo, as a film's
    if (Fast::Vr::GameCinema() || !ReadListener(memory, m)) return &e.Voices;
    // The ears at the eyes: the game's listener stands about 50 units ahead of its camera (the 3DS camera is
    // behind Link, so the game hears from about where he is); VR's camera is at his eyes, so its listener
    // would be 1.3 m (adult) to 2 m (child) in front of the head - Link's own steps heard behind, everything
    // near misplaced. The view VR's camera submitted (the pose the head's motion is taken from) is used.
    // TRIAEVUM_VR_AUDIO3D_LISTENER=game (tests): the game's own listener.
    static const bool gameListener = [] {
        const char *value = std::getenv("TRIAEVUM_VR_AUDIO3D_LISTENER");
        return value != nullptr && std::strcmp(value, "game") == 0;
    }();
    if (!gameListener) ViewListener(m);
    e.Mirrored = Fast::Vr::WorldMirrored();
    e.Units = Fast::Vr::UnitsPerMetre();
    if (!(e.Units > 0.0F)) e.Units = 40.0F;
    // The positioned sounds this frame
    std::array<Placed, 32> placed;
    size_t count = 0U;
    const uint32_t mask = Read(memory, kSoundManager + 0x14U);
    // Link's own sounds: those that follow a position inside the player actor (his world position, +0x28).
    // TRIAEVUM_VR_AUDIO3D_OWN=0 (tests): placed where the game has them, as any other.
    const uint32_t play = Read(memory, kPlayState);
    // The wind is in the stereo sequence and continues even with no positioned sounds.
    const uint32_t scene = play ? Read(memory, play + 0x104U) & 0xFFFFU : 0U;
    const bool ice = scene == 9U;
    const uint32_t link = play != 0U ? Read(memory, play + kPlayPlayer) : 0U;
    for (uint32_t index = 0; index < 32U && mask != 0U; ++index) {
        if ((mask & (1U << index)) == 0U) continue;
        const uint32_t entry = kSoundTable + index * kSoundEntrySize;
        const uint32_t follows = Read(memory, entry + kEntryFollows), sound = Read(memory, entry + kEntrySound);
        if (follows == 0U || follows == kUnplaced || sound == 0U) continue;
        uint32_t position = entry + kEntryPosition;
        if (scene == Morpha::Arena)
            position = Morpha::SoundPosition(play, follows, position, [&](uint32_t a) { return Read(memory, a); });
        Placed &p = placed[count];
        p.Sound = sound, p.Entry = entry;
        p.Own = link != 0U && follows - link < kPlayerSize;
        bool ok = true;
        for (uint32_t axis = 0; axis < 3U; ++axis) {
            p.Position[axis] = std::bit_cast<float>(Read(memory, position + axis * 4U));
            ok = ok && std::isfinite(p.Position[axis]) && std::fabs(p.Position[axis]) < 1.0e6F;
        }
        if (ok) ++count;
    }
    const bool wet = EnvOn("TRIAEVUM_VR_AUDIO3D_WET", true);
    for (uint32_t source = 0; source < kSources && (count != 0U || ice); ++source) {
        const DspSourceSound of = DspSourceSoundOf(memory, source);
        const uint32_t owner = of.Owner, player = of.Player;
        if (owner == 0U) continue;
        if (ice && of.Sound != 0U && Read(memory, of.Sound + kSoundId) == kIceDungeon) {
            e.Voices.NarrowStereo[source] = true;
            continue;
        }
        for (size_t index = 0; index < count; ++index) {
            const Placed &p = placed[index];
            if (!(owner - p.Sound < kSoundSpan) && !(player - p.Sound < kSoundSpan)) continue;
            auto &at = e.At[source];
            for (int row = 0; row < 3; ++row)
                at[row] = m[row * 4] * p.Position[0] + m[row * 4 + 1] * p.Position[1] + m[row * 4 + 2] * p.Position[2] +
                          m[row * 4 + 3];
            e.Voices.Spatial[source] = true;
            e.Own[source] = p.Own;
            static const bool ownAtMouth = EnvOn("TRIAEVUM_VR_AUDIO3D_OWN", true);
            const float metres = p.Own && ownAtMouth ? 0.0F : std::sqrt(at[0] * at[0] + at[1] * at[1] + at[2] * at[2]) / e.Units;
            e.Voices.SendScale[source] = wet ? DistanceWet(metres) : 1.0F;
            e.Keys[source] = (static_cast<uint64_t>(p.Sound) << 8U) | source;
            e.Ids[source] = Read(memory, p.Sound + kSoundId);
            break;
        }
    }
    return &e.Voices;
}

void VrAudio3dEndDspFrame(std::span<const int16_t> stereo) {
    Engine &e = E();
    if (!e.Owned.load()) return;
    Block *block = BackBlock(e);
    if (block == nullptr) return;
    const uint32_t frames = static_cast<uint32_t>(std::min<size_t>(stereo.size() / 2U, kFlatFrames));
    block->Frames = frames;
    block->Mirrored = e.Mirrored;
    block->Units = e.Units;
    block->VoiceCount = 0U;
    static const bool testOnly = EnvOn("TRIAEVUM_VR_AUDIO3D_TEST_ONLY", false);
    if (testOnly) std::memset(block->Flat, 0, frames * 2U * sizeof(int16_t));
    else std::memcpy(block->Flat, stereo.data(), frames * 2U * sizeof(int16_t));
    if (frames == kDspFrames) {
        for (uint32_t source = 0; source < kSources; ++source) {
            if (!e.Voices.Spatial[source] || !e.Voices.Live[source] || testOnly) continue;
            Voice &voice = block->Voices[block->VoiceCount++];
            voice.Source = static_cast<uint8_t>(source);
            voice.Key = e.Keys[source];
            voice.Own = e.Own[source];
            std::memcpy(voice.At, e.At[source].data(), sizeof(voice.At));
            std::memcpy(voice.Mono, e.Voices.Mono[source].data(), sizeof(voice.Mono));
        }
        // Tests: TRIAEVUM_VR_AUDIO3D_TEST_TONE="x,y,z": noise from that many metres off the game's camera
        static const std::array<float, 4> tone = [] {
            std::array<float, 4> out{0.0F, 0.0F, 0.0F, 0.0F};
            if (const char *value = std::getenv("TRIAEVUM_VR_AUDIO3D_TEST_TONE"))
                out[3] = std::sscanf(value, "%f,%f,%f", &out[0], &out[1], &out[2]) == 3 ? 1.0F : 0.0F;
            return out;
        }();
        if (tone[3] != 0.0F && !Fast::Vr::GameCinema()) {
            Voice &voice = block->Voices[block->VoiceCount++];
            voice.Source = static_cast<uint8_t>(kTestVoice);
            voice.Key = 1U;
            voice.Own = false;
            voice.At[0] = tone[0] * e.Units, voice.At[1] = tone[1] * e.Units, voice.At[2] = -tone[2] * e.Units;
            for (float &sample : voice.Mono) {
                e.Noise = e.Noise * 1664525U + 1013904223U;
                sample = (static_cast<float>(static_cast<int32_t>(e.Noise) >> 16) / 32768.0F) * 6000.0F;
            }
        }
    }
    ++e.Staged;   // handed over by VrAudio3dSubmit, with the refresh's final stereo
}

void VrAudio3dSubmit(std::span<const int16_t> stereo) {
    Engine &e = E();
    const uint32_t staged = e.Staged;
    e.Staged = 0U;
    if (!e.Owned.load() || staged == 0U) return;
    const uint32_t head = e.Head.load(std::memory_order_relaxed);
    size_t total = 0U;
    for (uint32_t index = 0; index < staged; ++index) total += e.Ring[(head + index) % kRingBlocks].Frames * 2U;
    // The refresh's sound taken out (a hold that is not heard): its blocks are not handed over
    if (stereo.empty()) return;
    const bool matched = stereo.size() == total;
    size_t at = 0U;
    uint32_t frames = 0U;
    for (uint32_t index = 0; index < staged; ++index) {
        Block &block = e.Ring[(head + index) % kRingBlocks];
        const size_t samples = block.Frames * 2U;
        if (matched) {
            // The gain the game thread put on the block (a transition's fade): the voices take the same, gliding
            // from the last block's; the flat mix becomes the game thread's own
            double cross = 0.0, power = 0.0;
            for (size_t sample = 0; sample < samples; ++sample) {
                const double original = block.Flat[sample], final = stereo[at + sample];
                cross += original * final, power += original * original;
            }
            const float gain = power > 1.0e4 ? std::clamp(static_cast<float>(cross / power), 0.0F, 1.0F) : e.SubmitGain;
            if (gain != 1.0F || e.SubmitGain != 1.0F) {
                for (uint32_t voice = 0; voice < block.VoiceCount; ++voice) {
                    float *mono = block.Voices[voice].Mono;
                    for (uint32_t frame = 0; frame < kDspFrames; ++frame)
                        mono[frame] *= e.SubmitGain + (gain - e.SubmitGain) * static_cast<float>(frame + 1U) / kDspFrames;
                }
            }
            e.SubmitGain = gain;
            std::memcpy(block.Flat, stereo.data() + at, samples * sizeof(int16_t));
        }
        at += samples;
        frames += block.Frames;
    }
    e.RingFrames.fetch_add(frames);
    e.Head.store(head + staged, std::memory_order_release);
}

void VrAudio3dFadeOut(float seconds) {
    Engine &e = E();
    if (!e.Owned.load()) return;
    e.FadeCut.store(e.Head.load(std::memory_order_relaxed));
    e.FadeFrames.store(static_cast<uint32_t>(std::max(0.0F, seconds) * kRate));
    e.FadeRequest.store(true);
}

bool VrAudio3dOwnsOutput() { return E().Owned.load(); }

void VrAudio3dPlay(Ship::AudioPlayer &player, const uint8_t *stereo, size_t bytes) {
    Engine &e = E();
    if (!e.Owned.load()) {
        VrAudio3dTap(reinterpret_cast<const int16_t *>(stereo), bytes / 4U);
        player.Play(stereo, bytes);
        return;
    }
    const auto *samples = reinterpret_cast<const int16_t *>(stereo);
    size_t frames = bytes / 4U;
    while (frames != 0U) {
        Block *block = BackBlock(e);
        if (block == nullptr) return;
        const uint32_t take = static_cast<uint32_t>(std::min<size_t>(frames, kFlatFrames));
        block->Frames = take;
        block->VoiceCount = 0U;
        std::memcpy(block->Flat, samples, take * 2U * sizeof(int16_t));
        PushBlock(e, *block);
        samples += take * 2U;
        frames -= take;
    }
}

int32_t VrAudio3dBuffered(Ship::AudioPlayer &player) {
    Engine &e = E();
    return player.Buffered() + (e.Owned.load() ? static_cast<int32_t>(e.RingFrames.load()) : 0);
}

void VrAudio3dTap(const int16_t *stereo, size_t frames) { E().Tap.Write(stereo, frames); }

namespace {

void DumpMemory(NativeA32Memory &memory, const char *path) {
    FILE *file = std::fopen(path, "wb");
    if (file == nullptr) return;
    std::vector<uint8_t> chunk(0x10000U);
    size_t total = 0U;
    for (uint64_t address = 0U; address < 0x100000000ULL; address += chunk.size()) {
        const uint32_t at = static_cast<uint32_t>(address);
        if (!memory.IsMapped(at, chunk.size()) || !memory.ReadBytes(at, chunk)) continue;
        const uint32_t header[2] = {at, static_cast<uint32_t>(chunk.size())};
        std::fwrite(header, sizeof(header), 1, file);
        std::fwrite(chunk.data(), chunk.size(), 1, file);
        total += chunk.size();
    }
    std::fclose(file);
    std::fprintf(stderr, "TRIAEVUM_VR audio3d: guest memory dumped to %s (%zu MB)\n", path, total >> 20U);
}

// Tests: TRIAEVUM_VR_AUDIO3D_PROBE=1 - the table and the listener once a second while sounds are placed (every
// 10 s otherwise); TRIAEVUM_VR_AUDIO3D_DUMP=<seconds> - the guest's memory once, to _DUMP_PATH
void Probe(NativeA32Memory &memory) {
    static const bool probe = EnvOn("TRIAEVUM_VR_AUDIO3D_PROBE", false);
    static const double dumpAt = EnvNumber("TRIAEVUM_VR_AUDIO3D_DUMP", -1.0);
    static bool dumped = false;
    if (probe) {
        static double next = 0.0;
        const uint32_t mask = Read(memory, kSoundManager + 0x14U);
        if (Seconds() >= next && (mask != 0U || Seconds() >= next + 9.0)) {
            next = Seconds() + 1.0;
            std::fprintf(stderr, "TRIAEVUM_VR audio3d probe %.1f s: mask %08X listener", Seconds(), mask);
            for (uint32_t index = 0; index < 12U; ++index)
                std::fprintf(stderr, " %.3f", std::bit_cast<float>(Read(memory, kListener + index * 4U)));
            std::fprintf(stderr, "\n");
            const uint32_t play = Read(memory, kPlayState), link = play != 0U ? Read(memory, play + kPlayPlayer) : 0U;
            if (link != 0U)
                std::fprintf(stderr, "TRIAEVUM_VR audio3d probe  link %08X at %.1f %.1f %.1f\n", link,
                             std::bit_cast<float>(Read(memory, link + kActorWorld)),
                             std::bit_cast<float>(Read(memory, link + kActorWorld + 4U)),
                             std::bit_cast<float>(Read(memory, link + kActorWorld + 8U)));
            for (uint32_t index = 0; index < 32U; ++index) {
                if ((mask & (1U << index)) == 0U) continue;
                const uint32_t entry = kSoundTable + index * kSoundEntrySize, sound = Read(memory, entry + kEntrySound);
                const uint32_t follows = Read(memory, entry + kEntryFollows);
                std::fprintf(stderr,
                             "TRIAEVUM_VR audio3d probe  entry %u follows %08X (link%+d) [%.1f %.1f %.1f] at %.1f %.1f %.1f "
                             "sound %08X id %08X\n",
                             index, follows, static_cast<int>(follows - link),
                             std::bit_cast<float>(Read(memory, follows)), std::bit_cast<float>(Read(memory, follows + 4U)),
                             std::bit_cast<float>(Read(memory, follows + 8U)),
                             std::bit_cast<float>(Read(memory, entry + kEntryPosition)),
                             std::bit_cast<float>(Read(memory, entry + kEntryPosition + 4U)),
                             std::bit_cast<float>(Read(memory, entry + kEntryPosition + 8U)), sound,
                             Read(memory, sound + kSoundId));
            }
        }
    }
    if (!dumped && dumpAt >= 0.0 && Seconds() >= dumpAt) {
        dumped = true;
        const char *path = std::getenv("TRIAEVUM_VR_AUDIO3D_DUMP_PATH");
        DumpMemory(memory, path != nullptr ? path : "audio3d_memory.bin");
    }
}

} // namespace

} // namespace Oot3dA32Window
