#include "oot3d_vr_sound.h"

#include "fast/vr/vr_head.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstdlib>

namespace Oot3dA32Window {
namespace {

using oot3d::recomp::a32::ExecutionResult;
using oot3d::recomp::a32::ExitKind;
using oot3d::recomp::a32::FallbackReason;
using oot3d::recomp::a32::GuestState;
using oot3d::recomp::a32::MemoryBus;

// The sound archive player's players: a static pointer to their array (found by their playable counts
// 3,3,5,4,2,1,2,1,6,16 - the archive's player table - in the linear heap, 0x48 apart, and the code's data
// pointing at it at 0x005BDE18, 0x005BE1B4 and 0x005BE22C). Each NW4C SoundPlayer: three lists (0x24),
// +0x24 its playable count, +0x28 its limit, +0x2C its volume (float, 1 full)
constexpr uint32_t kSoundPlayersPointer = 0x005BDE18U;
constexpr uint32_t kSoundPlayerSize = 0x48U;
constexpr uint32_t kPlayableCount = 0x24U;
constexpr uint32_t kVolume = 0x2CU;
constexpr std::array<uint32_t, 10> kPlayableCounts = {3U, 3U, 5U, 4U, 2U, 1U, 2U, 1U, 6U, 16U};

// The low-health alarm's archive item id (NA_SE_SY_HITPOINT_ALARM, the archive's sound 0x4A0: its system
// sounds keep the N64 game's order from 0x485, NA_SE_SY_WIN_OPEN; asked for at 0x00471774 and 0x00471798)
constexpr uint32_t kLowHealthAlarm = 0x010004A0U;

enum class Kind { Effects, Ambience, Voices, Interface, Music };
constexpr std::array<Kind, 10> kKinds = {Kind::Effects,   Kind::Effects, Kind::Effects, Kind::Effects, Kind::Interface,
                                         Kind::Effects,   Kind::Voices,  Kind::Effects, Kind::Music,   Kind::Ambience};
constexpr std::array<const char *, 10> kNames = {"Link",   "items", "objects", "enemies", "interface",
                                                 "ocarina", "voices", "cutscenes", "music", "nature"};

bool Trace() {
    static const bool trace = std::getenv("TRIAEVUM_VR_SOUND_TRACE") != nullptr;
    return trace;
}

// A level (percent) as a gain: squared, as the master volume's (AudioMasterVolumeGainQ16)
float Gain(int percent) {
    const float level = static_cast<float>(std::clamp(percent, 0, 100)) / 100.0F;
    return level * level;
}

struct Players {
    uint32_t Array = 0U;
    std::array<float, 10> Game{};      // the game's own volume of each (what it last set)
    std::array<float, 10> Written{};   // the scaled volume written over it
    std::array<bool, 10> Known{};
};
Players gPlayers;
int32_t gFileMusicFrame = -1;

} // namespace

void BeginVrFileMusic() { gFileMusicFrame = 0; }

void FadeVrFileMusic(std::vector<int16_t> &stereo, int32_t rate) {
    if (gFileMusicFrame < 0 || rate <= 0) return;
    // The incoming player starts at full volume for its first few blocks even
    // with a lowered archive gain. Shape the samples across the changeover so
    // neither DSP boundaries nor a slow loading frame can produce a gain step.
    constexpr float out = 0.30F, in = 0.82F;
    for (size_t i = 0; i + 1 < stereo.size(); i += 2) {
        const float seconds = static_cast<float>(gFileMusicFrame++) / static_cast<float>(rate);
        if (seconds >= out + in) {
            gFileMusicFrame = -1;
            break;
        }
        const float t = seconds < out ? 1.0F - seconds / out : (seconds - out) / in;
        const float gain = 0.12F + 0.88F * t * t * (3.0F - 2.0F * t);
        stereo[i] = static_cast<int16_t>(stereo[i] * gain);
        stereo[i + 1] = static_cast<int16_t>(stereo[i + 1] * gain);
    }
}

bool VrTitleAudio(MemoryBus &memory) {
    // The title demo also uses a play state. Keep the last decision through transient loading states,
    // including file select's mode 0 before the first gameplay frame and in-game room changes.
    static bool title = true;
    uint32_t game = 0U, mode = 0U;
    uint8_t kind = 0U;
    if (memory.Read32(0x00587958U + 0x14E4U, &mode)) {
        if (mode == 1U || mode == 2U) title = true;
        else if ((mode == 0U || mode == 4U) && memory.Read32(0x005043E0U, &game) && game != 0U &&
                 memory.Read8(game + 0x100U, &kind) && kind == 3U)
            title = false;
    }
    return title;
}

void UpdateVrSound(MemoryBus &memory, bool muteGameplay, bool titleAudio) {
    const auto &settings = Fast::Vr::CurrentSettings();
    uint32_t array = 0U, count = 0U;
    // The array checked by its last two players' counts: BGM 6, nature 16
    if (!memory.Read32(kSoundPlayersPointer, &array) || array == 0U ||
        !memory.Read32(array + 8U * kSoundPlayerSize + kPlayableCount, &count) || count != kPlayableCounts[8] ||
        !memory.Read32(array + 9U * kSoundPlayerSize + kPlayableCount, &count) || count != kPlayableCounts[9]) {
        gPlayers = {};
        return;
    }
    if (array != gPlayers.Array) gPlayers = {}, gPlayers.Array = array;
    for (size_t index = 0; index < kKinds.size(); ++index) {
        const uint32_t at = array + static_cast<uint32_t>(index) * kSoundPlayerSize + kVolume;
        uint32_t bits = 0U;
        if (!memory.Read32(at, &bits)) continue;
        const float now = std::bit_cast<float>(bits);
        // A value other than the one written here is the game's: its own volume, kept and scaled
        if (!gPlayers.Known[index] || now != gPlayers.Written[index]) gPlayers.Game[index] = now;
        const Kind kind = kKinds[index];
        const int percent = titleAudio                ? 100
                            : kind == Kind::Music       ? settings.SoundMusic
                            : kind == Kind::Ambience  ? settings.SoundAmbience
                            : kind == Kind::Voices    ? settings.SoundVoices
                            : kind == Kind::Interface ? settings.SoundInterface
                                                      : settings.SoundEffects;
        const bool muted = muteGameplay && kind != Kind::Interface && kind != Kind::Music && kind != Kind::Ambience;
        const float want = muted ? 0.0F : gPlayers.Game[index] * Gain(percent);
        if (want != now) {
            (void)memory.Write32(at, std::bit_cast<uint32_t>(want));
            if (Trace())
                std::fprintf(stderr, "TRIAEVUM_VR sound: %s player's volume %.3f (the game's %.3f x %d%%)\n", kNames[index], want,
                             gPlayers.Game[index], percent);
        }
        gPlayers.Written[index] = want;
        gPlayers.Known[index] = true;
    }
}

bool ApplyVrSoundRequest(uint32_t pc, GuestState &state, MemoryBus &memory, ExecutionResult *result) {
    (void)memory;
    if (state.r[0] != kLowHealthAlarm || Fast::Vr::CurrentSettings().LowHealthAlarm) return false;
    if (Trace()) {
        static int told = 0;
        if (told++ < 5) std::fprintf(stderr, "TRIAEVUM_VR sound: the low-health alarm left out\n");
    }
    state.r[15] = state.r[14];
    *result = {ExitKind::Branch, state.r[14], FallbackReason::None, pc};
    return true;
}

} // namespace Oot3dA32Window
