#include "oot3d_vr_music.h"

#include "fast/vr/vr_head.h"
#include "oot3d_native_a32_dsp_hle.h"
#include "oot3d_native_a32_memory.h"
#include "oot3d_native_a32_process.h"
#include "oot3d_top_screen_button_labels.h"
#include "oot3d_vr_audio3d.h"

#include <opus.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace Oot3dA32Window {
namespace {

using Oot3dNativeGame::NativeA32DspHle;
using Oot3dNativeGame::NativeA32Memory;
using Oot3dNativeGame::NativeDspSpatialVoices;

constexpr uint32_t kRate = NativeA32DspHle::NativeSampleRate;
constexpr size_t kFrame = NativeA32DspHle::SamplesPerFrame;

// The sound archive player's music player (oot3d_vr_sound.cpp: ten players 0x48 apart, music the ninth): +0x00 how
// many sounds it plays, +0x04 the first in its list, linked by the pair at +0xDC of each BasicSound.
// BasicSound: +0x9C its archive id; +0x94 its updates since it was made; +0xB0 the volume the archive gives it;
// +0xF4 the sequence player inside it, whose +0x08 (+0xFC) is "active", +0x09 "started", +0x0A "paused" and +0x0C
// (+0x100) the volume it plays at: the archive's x the game's fades and scales x the music player's own level.
constexpr uint32_t kSoundPlayersPointer = 0x005BDE18U;
constexpr uint32_t kMusicPlayer = 8U * 0x48U;
constexpr uint32_t kSoundLink = 0xDCU;
constexpr uint32_t kSoundId = 0x9CU;
constexpr uint32_t kSoundUpdates = 0x94U;
constexpr uint32_t kSoundOwnVolume = 0xB0U;
constexpr uint32_t kSoundState = 0xFCU;
constexpr uint32_t kSoundVolume = 0x100U;
// The sequence player's first track (+0x1C its sequence's data, +0x20 where it reads now), its sixteen variables and
// the ticks it has played
constexpr uint32_t kSoundFirstTrack = 0x178U;
constexpr uint32_t kTrackData = 0x1CU;
constexpr uint32_t kTrackAt = 0x20U;
constexpr uint32_t kSoundVariables = 0x1B8U;
constexpr uint32_t kSoundTicks = 0x1D8U;
constexpr uint32_t kResumeVariable = 7U;

// A piece of the game's music and the file that stands in for it
struct Track {
    uint16_t Index;      // of the sound in the archive
    // Hyrule Field's one sequence picks its pieces itself, one after the other (by chance, and by whether Link
    // stands still or fights): a row for each, with where the piece begins in the sequence's data and its ticks
    uint16_t Section;
    uint16_t Ticks;
    const char *File;    // empty: its files are among the scores
    const char *Then;    // follows the first file without a gap
    float Seconds;       // how long the game's own lasts where it plays once (0: it loops until the game stops it)
    float GainDb;        // brings the file to the loudness of the game's own
    // Some music goes on where it left off when Link comes back out of a house: the game starts the sequence with its
    // variable 7 at 1, 2 or 3. These are those places in the file, in seconds
    std::array<float, 3> Resume;
};
constexpr Track kTracks[] = {
#include "oot3d_vr_music_tracks.inc"
};

// Music that comes as several files: each begins at its own second and rings out under what follows. A score can be
// for one scene, one age or one part of the day only; where several fit, the closest is played, and the part of the
// day is asked again wherever a file begins.
enum class Age : uint8_t { Any, Child, Adult };
enum class Day : uint8_t { Any, Morning, Noon, Evening, Night };
// Malon's song: her voice takes over the tune the nearer she is, as the game has it. What a file is of it; everything
// else is Rest, heard always
enum class Lane : uint8_t { Rest, Tune, NoTune, Voice }; // NoTune: heard as far as the tune is not
constexpr size_t kLanes = 4U;
constexpr uint16_t kAlone = 0xFFFFU; // as a score's section: she sings without the ranch's music
struct Part {
    const char *File;
    float At;            // seconds from the score's start
    uint8_t Levels = 0U; // the levels it is heard at, a bit each (0: always); see LevelOf
    float Into = 0.0F;   // seconds into the file it begins at
    float Until = 0.0F;  // and it is over at, gently (0: the file's end)
    Lane Of = Lane::Rest;
};
struct Score {
    uint16_t Index;      // of the sound in the archive
    int16_t Scene;       // -1: any
    Age For;
    Day When;
    float GainDb;
    float LoopAt, End;   // at End it goes on from LoopAt (End 0: it plays once)
    std::span<const Part> Parts;
    uint16_t Section = 0U; // of Hyrule Field's sequence, as in Track; or kAlone
};
#include "oot3d_vr_music_scores.inc"

bool Flag(const char *name) {
    const char *value = std::getenv(name);
    return value != nullptr && *value != '\0' && *value != '0';
}
bool Trace() {
    static const bool trace = Flag("TRIAEVUM_VR_MUSIC_TRACE");
    return trace;
}

// ---- A .bwav file --------------------------------------------------------------------------------------
// Header (little-endian): "BWAV", +0x0E channel count, then 0x4C bytes a channel from +0x10: +0x00 codec (1: DSP
// ADPCM, 2: Opus), +0x02 its place (0 left, 1 right, 2 centre, 3 the low one, 4 and 5 left and right behind), +0x04
// rate, +0x0C samples, +0x10 sixteen coefficients, +0x34 where its data starts, +0x3C the loop's end (all ones: it
// plays once), +0x40 the loop's start, +0x46 and +0x48 the two samples before the first. An ADPCM channel's data is
// one run of 8-byte frames of 14 samples.
// An Opus channel's: 0x80000001, +0x10 where its packets are from here, +0x1C the samples to leave out at the start;
// there 0x80000004, their size, then each packet of one channel after its size and the coder's last state (big-endian)
class BwavReader {
  public:
    bool Open(const std::filesystem::path &path) {
        mFile.open(path, std::ios::binary);
        std::array<uint8_t, 0x10U + kMaxChannels * 0x4CU> head{};
        if (!mFile) return false;
        mFile.seekg(0, std::ios::end);
        const auto end = static_cast<int64_t>(mFile.tellg());
        if (end < 0x5C) return false;
        mSize = static_cast<uint64_t>(end);
        mFile.seekg(0);
        mFile.read(reinterpret_cast<char *>(head.data()), static_cast<std::streamsize>(std::min<uint64_t>(head.size(), mSize)));
        mFile.clear();
        const auto u16 = [&](size_t at) { return Little16(head.data() + at); };
        const auto u32 = [&](size_t at) { return Little32(head.data() + at); };
        if (std::memcmp(head.data(), "BWAV", 4U) != 0) return false;
        const size_t channels = u16(0x0EU);
        if (channels == 0U || channels > kMaxChannels || 0x10U + channels * 0x4CU > mSize) return false;
        const uint16_t codec = u16(0x10U);
        mOpus = codec == 2U;
        mRate = u32(0x14U), mSamples = u32(0x1CU);
        mLoopEnd = u32(0x4CU), mLoopStart = u32(0x50U);
        if (mRate < 8000U || mRate > 96000U || mSamples == 0U) return false;
        mLoops = mLoopEnd != 0xFFFFFFFFU;
        if (mLoops && (mLoopEnd > mSamples || mLoopStart >= mLoopEnd)) return false;
        if (mOpus && (mLoops || mRate != 48000U)) return false;
        const uint64_t bytes = (static_cast<uint64_t>(mSamples) + 13U) / 14U * 8U;
        for (size_t index = 0; index < channels; ++index) {
            const size_t at = 0x10U + index * 0x4CU;
            Channel channel;
            if (u16(at) != codec || (codec != 1U && codec != 2U) || u32(at + 0x04U) != mRate || u32(at + 0x0CU) != mSamples) return false;
            channel.Start = u32(at + 0x34U);
            if (mOpus) {
                if (!OpenPackets(channel, index == 0U)) return false;
            } else {
                for (size_t i = 0; i < 16U; ++i) channel.Coefficients[i] = static_cast<int16_t>(u16(at + 0x10U + i * 2U));
                // The last frame may be written short
                if (channel.Start >= mSize || channel.Start + bytes > mSize + 7U) return false;
                channel.Last = {static_cast<int16_t>(u16(at + 0x46U)), static_cast<int16_t>(u16(at + 0x48U))};
            }
            // Its share of the left and the right: the centre (or a lone channel) in both at equal power, those behind
            // as far down, the low one's left out as in any mix to two
            constexpr float middle = 0.70710678F;
            constexpr std::array<std::pair<float, float>, 6> shares{{{1.0F, 0.0F}, {0.0F, 1.0F}, {middle, middle}, {0.0F, 0.0F}, {middle, 0.0F}, {0.0F, middle}}};
            const uint16_t place = channels == 1U ? 2U : u16(at + 0x02U);
            std::tie(channel.Left, channel.Right) = shares[place < shares.size() ? place : 0U];
            mChannels.push_back(std::move(channel));
        }
        return true;
    }
    [[nodiscard]] uint32_t Rate() const { return mRate; }
    [[nodiscard]] uint32_t Samples() const { return mSamples; }
    [[nodiscard]] bool Loops() const { return mLoops; }
    // A file that plays once is over there
    void Stop(uint64_t at) {
        if (!mLoops) mSamples = static_cast<uint32_t>(std::min<uint64_t>(mSamples, at));
    }

    void Skip(uint64_t to) {
        std::vector<float> left, right;
        if (mOpus) {   // whole packets unheard, but for a few before the place: the decoder settles in them
            to = std::min<uint64_t>(to, mSamples);
            const uint64_t first = to + mTrim, packets = first / mPacket > 5U ? first / mPacket - 5U : 0U;
            // Each packet tells only where the next one is: a channel's are gone through in few long reads
            const uint32_t ahead = std::exchange(mAhead, packets > 500U ? 1U << 20U : mAhead);
            for (Channel &channel : mChannels)
                for (uint64_t i = 0; i < packets && (channel.Left != 0.0F || channel.Right != 0.0F); ++i) {
                    std::array<uint8_t, 4> size{};
                    if (!Bytes(channel, channel.At, size)) break;
                    channel.At += 8U + Big32(size.data());
                }
            mAhead = ahead;
            for (Channel &channel : mChannels) channel.Piece = {};
            mTrim = static_cast<uint32_t>(first - packets * mPacket);
            mAt = static_cast<uint32_t>(to);
            return;
        }
        while (mAt + 14U <= to && Next(left, right)) left.clear(), right.clear();
    }

    // The next few samples as a stereo pair each, appended; false at the end of a file that plays once
    bool Next(std::vector<float> &left, std::vector<float> &right) {
        if (mOpus) return NextPacket(left, right);
        const uint32_t end = mLoops ? mLoopEnd : mSamples;
        if (mAt >= end) {
            if (!mLoops) return false;
            for (Channel &channel : mChannels) channel.Last = channel.AtLoop;
            mAt = mLoopStart - mLoopStart % 14U;
            mSkip = mLoopStart % 14U;
        }
        if (mLoops && mAt == mLoopStart - mLoopStart % 14U)
            for (Channel &channel : mChannels) channel.AtLoop = channel.Last;
        const uint32_t count = std::min(14U, end - mAt), skip = std::exchange(mSkip, 0U), frame = mAt / 14U;
        const size_t first = left.size();
        left.resize(first + count - skip, 0.0F), right.resize(first + count - skip, 0.0F);
        for (Channel &channel : mChannels) {
            std::array<uint8_t, 8> bytes{};
            if (!Bytes(channel, channel.Start + static_cast<uint64_t>(frame) * 8U, bytes)) return false;
            const int scale = 1 << (bytes[0] & 0xFU), pair = (bytes[0] >> 4U) & 7U;
            const int c1 = channel.Coefficients[static_cast<size_t>(pair) * 2U], c2 = channel.Coefficients[static_cast<size_t>(pair) * 2U + 1U];
            for (uint32_t i = 0; i < 14U; ++i) {
                int nibble = i % 2U == 0U ? bytes[1U + i / 2U] >> 4U : bytes[1U + i / 2U] & 0xFU;
                if (nibble > 7) nibble -= 16;
                const int value = std::clamp((nibble * scale * 2048 + 1024 + c1 * channel.Last[0] + c2 * channel.Last[1]) >> 11, -32768, 32767);
                channel.Last = {static_cast<int16_t>(value), channel.Last[0]};
                if (i < skip || i >= count) continue;
                left[first + i - skip] += channel.Left * static_cast<float>(value);
                right[first + i - skip] += channel.Right * static_cast<float>(value);
            }
        }
        mAt += count;
        return true;
    }

  private:
    static constexpr size_t kMaxChannels = 6U;
    static constexpr uint32_t kMostSamples = 5760U; // an Opus packet's, at most
    struct Close {
        void operator()(OpusDecoder *decoder) const { opus_decoder_destroy(decoder); }
    };
    struct Channel {
        std::array<int16_t, 16> Coefficients{};
        std::array<int16_t, 2> Last{}, AtLoop{};
        uint64_t Start = 0U;
        std::unique_ptr<OpusDecoder, Close> Decoder;
        uint64_t At = 0U, End = 0U; // the next packet, and where the packets end
        float Left = 0.0F, Right = 0.0F;
        std::vector<uint8_t> Piece; // of the file, from its byte PieceAt
        uint64_t PieceAt = 0U;
    };
    static uint16_t Little16(const uint8_t *at) { return static_cast<uint16_t>(at[0] | at[1] << 8U); }
    static uint32_t Little32(const uint8_t *at) { return static_cast<uint32_t>(Little16(at)) | static_cast<uint32_t>(Little16(at + 2)) << 16U; }
    static uint32_t Big32(const uint8_t *at) {
        return static_cast<uint32_t>(at[0]) << 24U | static_cast<uint32_t>(at[1]) << 16U | static_cast<uint32_t>(at[2]) << 8U | at[3];
    }

    // Bytes of the file at a place; past its end they are 0, false only with none there
    bool Bytes(Channel &channel, uint64_t at, std::span<uint8_t> out) {
        if (at >= mSize) return false;
        if (at < channel.PieceAt || at + out.size() > channel.PieceAt + channel.Piece.size()) {
            channel.Piece.assign(static_cast<size_t>(std::min<uint64_t>(std::max<uint64_t>(mAhead, out.size()), mSize - at)), 0U);
            mFile.clear();
            mFile.seekg(static_cast<std::streamoff>(at));
            mFile.read(reinterpret_cast<char *>(channel.Piece.data()), static_cast<std::streamsize>(channel.Piece.size()));
            if (mFile.gcount() <= 0) return false;
            channel.PieceAt = at;
        }
        const auto from = static_cast<size_t>(at - channel.PieceAt), count = std::min(out.size(), channel.Piece.size() - from);
        std::copy_n(channel.Piece.begin() + static_cast<std::ptrdiff_t>(from), count, out.begin());
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(count), out.end(), uint8_t{0});
        return true;
    }

    bool OpenPackets(Channel &channel, bool first) {
        std::array<uint8_t, 0x20> head{};
        std::array<uint8_t, 8> tag{};
        if (!Bytes(channel, channel.Start, head) || Little32(head.data()) != 0x80000001U) return false;
        const uint64_t packets = channel.Start + Little32(head.data() + 0x10);
        if (!Bytes(channel, packets, tag) || Little32(tag.data()) != 0x80000004U) return false;
        channel.At = packets + 8U, channel.End = std::min<uint64_t>(mSize, channel.At + Little32(tag.data() + 4));
        int error = OPUS_OK;
        channel.Decoder.reset(opus_decoder_create(static_cast<opus_int32>(mRate), 1, &error));
        if (error != OPUS_OK || channel.Decoder == nullptr) return false;
        std::array<uint8_t, 16> start{};
        if (!Bytes(channel, channel.At + 8U, start)) return false;
        const int samples = opus_packet_get_nb_samples(start.data(), static_cast<opus_int32>(start.size()), static_cast<opus_int32>(mRate));
        if (samples <= 0 || (!first && static_cast<uint32_t>(samples) != mPacket)) return false;
        mPacket = static_cast<uint32_t>(samples), mTrim = Little16(head.data() + 0x1C);
        return true;
    }

    bool NextPacket(std::vector<float> &left, std::vector<float> &right) {
        if (mAt >= mSamples) return false;
        const uint32_t skip = std::min(mTrim, mPacket), count = std::min(mPacket - skip, mSamples - mAt);
        const size_t first = left.size();
        left.resize(first + count, 0.0F), right.resize(first + count, 0.0F);
        for (Channel &channel : mChannels) {
            if (channel.Left == 0.0F && channel.Right == 0.0F) continue;
            std::array<uint8_t, 8> size{};
            if (channel.At + size.size() > channel.End || !Bytes(channel, channel.At, size)) return false;
            const uint32_t bytes = Big32(size.data());
            if (bytes > channel.End - channel.At - size.size() || bytes > kMostBytes) return false;
            mCoded.resize(bytes);
            if (bytes != 0U && !Bytes(channel, channel.At + size.size(), mCoded)) return false;
            channel.At += size.size() + bytes;
            const int got = opus_decode_float(channel.Decoder.get(), mCoded.data(), static_cast<opus_int32>(bytes), mSound.data(), static_cast<int>(mSound.size()), 0);
            if (got != static_cast<int>(mPacket)) return false;
            for (uint32_t i = 0; i < count; ++i) {
                left[first + i] += channel.Left * 32768.0F * mSound[skip + i];
                right[first + i] += channel.Right * 32768.0F * mSound[skip + i];
            }
        }
        mTrim -= skip, mAt += count;
        return true;
    }

    static constexpr uint32_t kMostBytes = 1275U * 6U + 7U;
    std::ifstream mFile;
    uint64_t mSize = 0U;
    std::vector<Channel> mChannels;
    uint32_t mRate = 0U, mSamples = 0U, mLoopStart = 0U, mLoopEnd = 0U, mAt = 0U, mSkip = 0U;
    bool mLoops = false, mOpus = false;
    uint32_t mAhead = 1U << 15U; // bytes read at a time: a second or so of a channel, for few trips to the disk
    uint32_t mPacket = 0U, mTrim = 0U; // samples a packet; samples still to be left out
    std::vector<uint8_t> mCoded;
    std::array<float, kMostSamples> mSound{};
};

// ---- To the game's rate ----------------------------------------------------------------------------------
// A windowed sinc, open to 0.45 of the lower rate, its phases interpolated
class Resampler {
  public:
    static constexpr int kHalf = 24, kPhases = 128;
    void Start(uint32_t from) {
        mStep = static_cast<double>(from) / kRate;
        const double cut = 0.45 * 2.0 * std::min(1.0, static_cast<double>(kRate) / from);
        for (int phase = 0; phase <= kPhases; ++phase) {
            double sum = 0.0;
            for (int tap = 0; tap < 2 * kHalf; ++tap) {
                const double x = tap - kHalf + 1 - static_cast<double>(phase) / kPhases;
                const double angle = 3.14159265358979323846 * x * cut, w = 0.5 * (x / kHalf + 1.0);
                const double window = w <= 0.0 || w >= 1.0 ? 0.0 : 0.42 - 0.5 * std::cos(6.28318530717958648 * w) + 0.08 * std::cos(12.5663706143591730 * w);
                const double value = (std::fabs(angle) < 1.0e-9 ? 1.0 : std::sin(angle) / angle) * window;
                mTaps[static_cast<size_t>(phase)][static_cast<size_t>(tap)] = static_cast<float>(value);
                sum += value;
            }
            for (float &tap : mTaps[static_cast<size_t>(phase)]) tap = static_cast<float>(tap / sum);
        }
        Left.assign(kHalf - 1, 0.0F), Right.assign(kHalf - 1, 0.0F);
        mAt = 0.0;
    }
    // The next sample, once enough of the file is in Left and Right
    [[nodiscard]] bool Ready() const { return static_cast<size_t>(mAt) + 2U * kHalf <= Left.size(); }
    std::pair<float, float> Take() {
        const auto whole = static_cast<size_t>(mAt);
        const double place = (mAt - static_cast<double>(whole)) * kPhases;
        const auto phase = static_cast<size_t>(place);
        const auto between = static_cast<float>(place - static_cast<double>(phase));
        const auto &a = mTaps[phase], &b = mTaps[phase + 1U];
        float left = 0.0F, right = 0.0F;
        for (size_t tap = 0; tap < 2U * kHalf; ++tap) {
            const float weight = a[tap] + (b[tap] - a[tap]) * between;
            left += weight * Left[whole + tap], right += weight * Right[whole + tap];
        }
        mAt += mStep;
        if (whole > 8192U) {
            Left.erase(Left.begin(), Left.begin() + static_cast<std::ptrdiff_t>(whole));
            Right.erase(Right.begin(), Right.begin() + static_cast<std::ptrdiff_t>(whole));
            mAt -= static_cast<double>(whole);
        }
        return {left, right};
    }
    std::vector<float> Left, Right;

  private:
    std::array<std::array<float, 2 * kHalf>, kPhases + 1> mTaps{};
    double mStep = 1.0, mAt = 0.0;
};

// ---- What a sound of the game's is played as: files, each from its place on ---------------------------------
struct Cue {
    std::filesystem::path File;
    double At = 0.0;     // seconds
    uint8_t Levels = 0U;
    double Into = 0.0, Until = 0.0;
    Lane Of = Lane::Rest;
};
struct Plan {
    std::vector<Cue> Cues;       // in the order of At; At below 0: once the one before is over
    double LoopAt = 0.0, End = 0.0;
    float Gain = 1.0F;
    Day When = Day::Any;
};
constexpr size_t kDays = 5U;
using Plans = std::array<std::shared_ptr<const Plan>, kDays>; // by the part of the day; the first is there always

// ---- Played ahead by the worker thread, taken by the game thread ---------------------------------------------
struct Stream {
    Plans Of;
    double From = 0.0; // seconds into it
    static constexpr uint32_t kFrames = 32768U; // a second
    std::array<std::vector<float>, kLanes> Ring; // a lane without files stays empty
    std::atomic<uint32_t> Written{0U}, Taken{0U};
    std::atomic<uint8_t> When{0U}, Level{0U};
    std::atomic<bool> Ended{false}, Failed{false}, Dropped{false};

    // The worker's
    struct Playing {
        std::unique_ptr<BwavReader> Reader;
        std::vector<float> Left, Right; // decoded, not yet out, from At on
        size_t At = 0U;
        size_t Of = 0U; // its lane
        uint8_t Levels = 0U;
        float Gain = 1.0F;
        float Edge = 1.0F; // up from 0 where it begins in the middle of its sound
        uint64_t Rest = UINT64_MAX; // samples left where it is over before the file's end
        bool Over = false;
    };
    std::vector<Playing> Files;
    const Plan *Now = nullptr;
    size_t Next = 0U;
    uint64_t Clock = 0U; // samples of the files' rate since the plan's start
    uint32_t FileRate = 0U;
    std::array<Resampler, kLanes> Rate; // in step with one another
    uint32_t Padding = 0U;

    // Which lanes the files are in, before the worker sees it
    void Prepare() {
        Ring[0].resize(kFrames * 2U);
        for (const auto &plan : Of) {
            if (plan == nullptr) continue;
            for (const Cue &cue : plan->Cues) Ring[static_cast<size_t>(cue.Of)].resize(kFrames * 2U);
        }
    }
    void StartRate(uint32_t rate) {
        FileRate = rate;
        for (size_t lane = 0; lane < kLanes; ++lane)
            if (!Ring[lane].empty()) Rate[lane].Start(rate);
    }

    [[nodiscard]] uint32_t Ready() const { return Written.load(std::memory_order_acquire) - Taken.load(std::memory_order_relaxed); }

    [[nodiscard]] const Plan *Wanted() const {
        const auto &there = Of[When.load() % kDays];
        return there != nullptr ? there.get() : Of[0].get();
    }
    [[nodiscard]] bool Heard(uint8_t levels) const { return levels == 0U || (levels >> Level.load() & 1U) != 0U; }
    [[nodiscard]] uint64_t Samples(double seconds) const { return static_cast<uint64_t>(std::llround(seconds * FileRate)); }

    bool Begin(const Cue &cue, uint64_t skip) {
        auto reader = std::make_unique<BwavReader>();
        if (!reader->Open(cue.File) || (FileRate != 0U && reader->Rate() != FileRate)) return false;
        if (FileRate == 0U) StartRate(reader->Rate());
        if (skip != 0U && !reader->Loops() && skip >= reader->Samples()) return true;
        Playing file;
        if (cue.Until > 0.0 && !reader->Loops()) {
            const uint64_t end = std::min<uint64_t>(Samples(cue.Until), reader->Samples()), from = skip + Samples(cue.Into);
            if (from >= end) return true;
            reader->Stop(end);
            file.Rest = end - from;
        }
        reader->Skip(skip + Samples(cue.Into));
        file.Reader = std::move(reader), file.Of = static_cast<size_t>(cue.Of), file.Levels = cue.Levels, file.Gain = Heard(cue.Levels) ? 1.0F : 0.0F;
        file.Edge = skip != 0U || cue.Into > 0.0 ? 0.0F : 1.0F;
        if (Trace() && Now != nullptr && Now->Cues.size() > 1U)
            std::fprintf(stderr, "TRIAEVUM_VR music part: %s at %.3f s of day %u's\n", cue.File.stem().string().c_str(), static_cast<double>(Clock) / FileRate,
                         static_cast<unsigned>(Now->When));
        Files.push_back(std::move(file));
        return true;
    }
    // From its beginning, or from a place inside it: what sounds there has begun before
    bool Start(const Plan *plan, double from) {
        Now = plan, Next = 0U, Clock = 0U;
        if (FileRate == 0U) {
            BwavReader first;
            if (!first.Open(plan->Cues.front().File)) return false;
            StartRate(first.Rate());
        }
        if (from <= 0.0 || (plan->End > 0.0 && from >= plan->End)) return true;
        // Another part of the day than the music the place was found in: the nearest beginning before it
        if (plan->When != Day::Any && plan->When != Day::Noon) {
            double nearest = 0.0;
            for (const Cue &cue : plan->Cues)
                if (cue.At <= from) nearest = std::max(nearest, cue.At);
            from = nearest;
        }
        Clock = Samples(from);
        for (; Next < plan->Cues.size(); ++Next) {
            const Cue &cue = plan->Cues[Next];
            if (cue.At < 0.0 || Samples(cue.At) >= Clock) break;
            if (!Begin(cue, Clock - Samples(cue.At))) return false;
        }
        return true;
    }
    void More(size_t count) {
        for (size_t lane = 0; lane < kLanes; ++lane)
            if (!Ring[lane].empty()) Rate[lane].Left.resize(Rate[lane].Left.size() + count, 0.0F), Rate[lane].Right.resize(Rate[lane].Right.size() + count, 0.0F);
    }
    // The files' next samples into Rate, at most `most`; false once there are no more, or one cannot be read
    bool Mix(size_t most) {
        while (true) {
            const bool ending = Now->End > 0.0 && Clock >= Samples(Now->End);
            const bool due = Next < Now->Cues.size() && (Now->Cues[Next].At >= 0.0 ? Clock >= Samples(Now->Cues[Next].At) : Files.empty() && Clock != 0U);
            if (!ending && !due) break;
            if (const Plan *wanted = Wanted(); wanted != Now && Clock != 0U) {   // the part of the day has changed
                std::erase_if(Files, [](const Playing &file) { return file.Reader->Loops(); });
                Now = wanted, Next = 0U, Clock = 0U;
                continue;
            }
            if (ending) {
                Clock = Samples(Now->LoopAt), Next = 0U;
                while (Next < Now->Cues.size() && Samples(Now->Cues[Next].At) < Clock) ++Next;
                continue;
            }
            if (!Begin(Now->Cues[Next], 0U)) {
                Failed.store(true);
                return false;
            }
            ++Next;
        }
        uint64_t count = most;
        if (Next < Now->Cues.size() && Now->Cues[Next].At >= 0.0) count = std::min(count, Samples(Now->Cues[Next].At) - Clock);
        if (Now->End > 0.0) count = std::min(count, Samples(Now->End) - Clock);
        else if (Files.empty() && Next >= Now->Cues.size()) return false;
        // One file after the other without a place of its own: no further than the first one's end
        for (Playing &file : Files) {
            while (!file.Over && file.Left.size() - file.At < count) file.Over = !file.Reader->Next(file.Left, file.Right);
            if (Now->End <= 0.0 && Files.size() == 1U && file.Over) count = std::min<uint64_t>(count, file.Left.size() - file.At);
        }
        const size_t at = Rate[0].Left.size();
        More(count);
        const float step = 1.0F / (1.5F * static_cast<float>(FileRate)); // a level comes and goes in a second and a half
        const float edge = 1.0F / (0.03F * static_cast<float>(FileRate)), out = 1.0F / (0.4F * static_cast<float>(FileRate));
        for (Playing &file : Files) {
            const size_t there = std::min<size_t>(count, file.Left.size() - file.At);
            const float target = Heard(file.Levels) ? 1.0F : 0.0F;
            Resampler &rate = Rate[file.Of];
            for (size_t i = 0; i < there; ++i) {
                if (file.Gain != target) file.Gain = target > file.Gain ? std::min(target, file.Gain + step) : std::max(target, file.Gain - step);
                if (file.Edge != 1.0F) file.Edge = std::min(1.0F, file.Edge + edge);
                const float gain = Now->Gain * file.Gain * file.Edge * (file.Rest == UINT64_MAX ? 1.0F : std::min(1.0F, static_cast<float>(file.Rest > i ? file.Rest - i : 0U) * out));
                rate.Left[at + i] += gain * file.Left[file.At + i];
                rate.Right[at + i] += gain * file.Right[file.At + i];
            }
            file.At += there;
            if (file.Rest != UINT64_MAX) file.Rest -= std::min<uint64_t>(file.Rest, there);
            if (file.At > 4096U) {
                file.Left.erase(file.Left.begin(), file.Left.begin() + static_cast<std::ptrdiff_t>(file.At));
                file.Right.erase(file.Right.begin(), file.Right.begin() + static_cast<std::ptrdiff_t>(file.At));
                file.At = 0U;
            }
        }
        std::erase_if(Files, [](const Playing &file) { return file.Over && file.At >= file.Left.size(); });
        Clock += count;
        return true;
    }
    // As much as there is room for, at most `most` frames
    void Fill(uint32_t most) {
        if (Ended.load() || Failed.load()) return;
        if (Now == nullptr && !Start(Wanted(), From)) {
            Failed.store(true);
            return;
        }
        uint32_t at = Written.load(std::memory_order_relaxed);
        uint32_t room = std::min(most, kFrames - (at - Taken.load(std::memory_order_acquire)));
        while (room != 0U) {
            while (FileRate == 0U || !Rate[0].Ready()) {
                if (Padding != 0U) {   // the last file is over and what is left of it is out
                    Written.store(at, std::memory_order_release);
                    Ended.store(true);
                    return;
                }
                if (Mix(256U)) continue;
                if (Failed.load()) return;
                Padding = Resampler::kHalf;
                More(Padding);
            }
            for (size_t lane = 0; lane < kLanes; ++lane) {
                if (Ring[lane].empty()) continue;
                const auto [left, right] = Rate[lane].Take();
                Ring[lane][at % kFrames * 2U] = left, Ring[lane][at % kFrames * 2U + 1U] = right;
            }
            ++at, --room;
        }
        Written.store(at, std::memory_order_release);
    }
};

// ---- What is playing ---------------------------------------------------------------------------------------
struct Voice {
    uint32_t Sound = 0U; // the game's BasicSound; 0 once it is over
    uint32_t Id = 0U, Updates = 0U;
    const Track *Of = nullptr;
    std::shared_ptr<Stream> File;
    bool Started = false, Seen = false, Paused = false;
    uint32_t Wait = 0U;       // DSP frames left before the first sample is heard
    uint32_t Frames = 0U;     // DSP frames since the game's own began
    uint32_t Late = 0U, Short = 0U;
    float Level = 0.0F;       // the game's volume of its own, 1 as the archive has it
    float Gain = 0.0F;        // reached at the last sample
    std::array<float, kLanes> Lanes{1.0F, 1.0F, 0.0F, 0.0F}, Reached = Lanes; // the same, for each lane
    float Fall = 0.0F;        // over a frame, once the game has cut its own; -1: it rings out
    float From = 0.0F;        // seconds into the file
};

// The piece Hyrule Field's sequence is in, and the tick it began at
struct Follow {
    uint32_t Sound = 0U, From = 0U;
    const Track *Piece = nullptr;
};

struct Player {
    std::map<const Track *, std::shared_ptr<const Plan>> Files;                 // a track's one file, or two
    std::vector<std::pair<const Score *, std::shared_ptr<const Plan>>> Scores; // those with every file there
    std::vector<Voice> Voices;
    float NightLevel = 0.0F;     // of the music the player's files have at night where the game has none
    uint32_t PlaceFrames = 0U;   // DSP frames Link has been in this scene
    uint16_t PlaceScene = 0xFFFFU;
    Follow Field;
    std::array<uint32_t, NativeDspSpatialVoices::Count> SilentChannel{};
    std::array<bool, NativeDspSpatialVoices::Count> Silent{};
    std::unique_ptr<NativeDspSpatialVoices> Own;
    uint32_t Over = 0U;

    std::mutex Lock;
    std::condition_variable Wake;
    std::vector<std::shared_ptr<Stream>> Streams;
    bool Stop = false;
    std::thread Worker;

    ~Player() {
        {
            const std::lock_guard lock(Lock);
            Stop = true;
        }
        Wake.notify_all();
        if (Worker.joinable()) Worker.join();
    }
    void Run() {
        std::vector<std::shared_ptr<Stream>> mine;
        while (true) {
            {
                std::unique_lock lock(Lock);
                Wake.wait_for(lock, std::chrono::milliseconds(Streams.empty() ? 1000 : 20));
                if (Stop) return;
                std::erase_if(Streams, [](const auto &stream) { return stream->Dropped.load(); });
                mine = Streams;
            }
            // The newest first and in short turns: a file about to be heard does not wait for the others
            for (bool more = true; more;) {
                more = false;
                for (auto stream = mine.rbegin(); stream != mine.rend(); ++stream) {
                    if ((*stream)->Dropped.load()) continue;
                    const uint32_t before = (*stream)->Written.load();
                    (*stream)->Fill(1024U);
                    more = more || (*stream)->Written.load() - before == 1024U;
                }
            }
            mine.clear();
        }
    }
    std::shared_ptr<Stream> Open(const Plans &plans, float from, Day when, uint8_t level) {
        auto stream = std::make_shared<Stream>();
        stream->Of = plans, stream->From = from;
        stream->Prepare();
        stream->When.store(static_cast<uint8_t>(when)), stream->Level.store(level);
        {
            const std::lock_guard lock(Lock);
            Streams.push_back(stream);
            if (!Worker.joinable()) Worker = std::thread([this] { Run(); });
        }
        Wake.notify_all();
        return stream;
    }
};
Player &P() {
    static Player player;
    return player;
}

uint32_t Read(NativeA32Memory &memory, uint32_t address) {
    uint32_t value = 0U;
    return address != 0U && memory.Read32(address, &value) ? value : 0U;
}

const Track *TrackOf(uint32_t id) {
    for (const Track &track : kTracks)
        if (0x01000000U + track.Index == id) return &track;
    return nullptr;
}

// Where the game is: what decides between the files a piece of music has
constexpr uint32_t kSaveContext = 0x00587958U; // +0x04 Link's age (0: adult), +0x08 the cutscene, +0x0C the time of day
constexpr uint32_t kSaveGameMode = kSaveContext + 0x14E4U; // 0: being played
constexpr uint32_t kPlayState = 0x005043E0U;
constexpr uint32_t kPlayScene = 0x104U, kPlayCutsceneState = 0x22A0U, kPlayPlayer = 0x20ACU, kActorHeight = 0x2CU;
struct Where {
    int16_t Scene = -1;
    bool Child = false, Night = false, Cutscene = false;
    Day When = Day::Noon;
    float Height = 0.0F;
};
constexpr uint16_t Hour(double hour) { return static_cast<uint16_t>(hour / 24.0 * 65536.0); }
Where WhereNow(NativeA32Memory &memory) {
    Where at;
    const uint32_t play = Read(memory, kPlayState), clock = Read(memory, kSaveContext + 0x0CU) & 0xFFFFU, cutscene = Read(memory, kSaveContext + 0x08U);
    uint8_t running = 0U;
    uint16_t scene = 0U;
    if (play == 0U || !memory.Read16(play + kPlayScene, &scene) || !memory.Read8(play + kPlayCutsceneState, &running)) return at;
    at.Scene = static_cast<int16_t>(scene);
    at.Child = Read(memory, kSaveContext + 0x04U) != 0U;
    // When the game starts no music in the open: from ten past five in the evening to seven in the morning. Music
    // that plays already goes on until six
    at.Night = clock < 0x4AABU || clock >= 0xB71DU;
    at.When = clock < Hour(5.0) || clock >= Hour(19.0) ? Day::Night : clock < Hour(9.0) ? Day::Morning : clock < Hour(16.0) ? Day::Noon : Day::Evening;
    at.Cutscene = running != 0U || (cutscene >= 0xFFF0U && cutscene != 0xFFFDU) || Read(memory, kSaveGameMode) != 0U;
    at.Height = std::bit_cast<float>(Read(memory, Read(memory, play + kPlayPlayer) + kActorHeight));
    return at;
}

// The level a score with levels is at: Ganon's Tower, by how high Link has climbed
uint8_t LevelOf(uint32_t id, const Where &at) {
    if (id != 0x0100059CU || !std::isfinite(at.Height)) return 0U;
    constexpr std::array<float, 4> floors{200.0F, 450.0F, 650.0F, 1000.0F};
    return static_cast<uint8_t>(std::count_if(floors.begin(), floors.end(), [&](float floor) { return at.Height >= floor; }));
}

// Link has the Ocarina's staff before him: the game holds its own music back for it
bool OcarinaOut(NativeA32Memory &memory) {
    static std::vector<Oot3dNativeGame::TopScreenHudLabelSlot> notes;
    static uint32_t frame = 0U;
    static bool out = false;
    if (frame++ % 16U == 0U) {
        notes.clear();
        out = Oot3dNativeGame::ReadTopScreenOcarinaStaffNotes(memory, &notes) && !notes.empty();
    }
    return out;
}

// Malon's song: the ranch's music, or she alone where the game has none (at the castle, and by night), started for her
// as the fourth of the game's pieces at a time and with everything but her voice held back
constexpr uint32_t kSong = 0x0100059DU;
constexpr uint32_t kPiecesPlaying = 0x005AF450U; // their BasicSounds
constexpr uint32_t kTrackVolume = 8U, kTrackMute = 0x48U;
constexpr uint32_t kRestTrack = 2U, kTuneTrack = 13U;  // her voice is on the first two
constexpr float kVoiceGain = 1.18F;                    // brings it to the loudness of the game's own against the rest
bool SheSingsAlone(NativeA32Memory &memory, uint32_t sound, uint32_t id) { return id == kSong && Read(memory, kPiecesPlaying + 3U * 4U) == sound; }
// How loud the game has her voice, the tune and the rest now
void ReadSong(NativeA32Memory &memory, uint32_t sound, std::array<float, kLanes> &lanes) {
    const auto level = [&](uint32_t index) {
        const uint32_t track = Read(memory, sound + kSoundFirstTrack + index * 4U);
        if (track == 0U) return -1.0F;
        const float volume = std::bit_cast<float>(Read(memory, track + kTrackVolume));
        return (Read(memory, track + kTrackMute) & 0xFFU) != 0U || !std::isfinite(volume) ? 0.0F : std::clamp(volume, 0.0F, 1.0F);
    };
    const float voice = level(0U), rest = level(kRestTrack), tune = level(kTuneTrack);
    if (voice < 0.0F || rest < 0.0F || tune < 0.0F) return;
    lanes = {rest, rest * tune, rest * (1.0F - tune), kVoiceGain * voice};
}

// The files for a sound here and now, for each part of the day; empty where there are none
Plans PlansFor(const Player &p, const Track &track, const Where &at, bool alone = false) {
    Plans plans;
    const auto own = alone ? p.Files.end() : p.Files.find(&track);
    const uint16_t section = alone ? kAlone : track.Section;
    for (size_t day = 1; day < kDays; ++day) {
        int closest = -1;
        for (const auto &[score, plan] : p.Scores) {
            const bool fits = score->Index == track.Index && score->Section == section && (score->Scene < 0 || score->Scene == at.Scene) &&
                              (score->For == Age::Any || (score->For == Age::Child) == at.Child) &&
                              (score->When == Day::Any || static_cast<size_t>(score->When) == day);
            const int close = (score->Scene >= 0 ? 4 : 0) + (score->For != Age::Any ? 2 : 0) + (score->When != Day::Any ? 1 : 0);
            if (fits && close > closest) closest = close, plans[day] = plan;
        }
        if (plans[day] == nullptr && own != p.Files.end()) plans[day] = own->second;
    }
    plans[0] = plans[static_cast<size_t>(Day::Noon)];
    for (size_t day = 1; day < kDays && plans[0] == nullptr; ++day) plans[0] = plans[day];
    return plans;
}

// Where the game leaves the night to the crickets and the files have music for it. At dawn the game waits half a
// minute before its own begins: the night's goes on until then
constexpr uint32_t kNightSound = 1U; // stands where the game's BasicSound would
const Track *NightMusic(const Player &p, const Where &at) {
    const bool playing = std::any_of(p.Voices.begin(), p.Voices.end(), [](const Voice &voice) { return voice.Sound == kNightSound; });
    if (!(at.Night || playing) || at.Cutscene || p.PlaceFrames < 200U) return nullptr;
    const uint32_t index = at.Scene == 0x52 ? (at.Child ? 0x0595U : 0x0587U) : at.Scene == 0x55 ? 0x05A9U : at.Scene == 0x5A || at.Scene == 0x5D ? 0x05CCU : 0U;
    if (index == 0U || std::none_of(p.Scores.begin(), p.Scores.end(), [&](const auto &entry) { return entry.first->Index == index && entry.first->When == Day::Night; }))
        return nullptr;
    return TrackOf(0x01000000U + index);
}

// The piece the sequence is in now; `began`: it has just begun
const Track *PieceOf(NativeA32Memory &memory, uint32_t sound, uint32_t id, Follow &follow, bool &began) {
    began = false;
    const uint32_t ticks = Read(memory, sound + kSoundTicks), track = Read(memory, sound + kSoundFirstTrack);
    const uint32_t data = Read(memory, track + kTrackData), at = Read(memory, track + kTrackAt);
    if (follow.Sound != sound || ticks < follow.From) follow = {.Sound = sound};
    if (track == 0U || data == 0U || at < data) return follow.Piece;
    const Track *now = nullptr;
    for (const Track &piece : kTracks)
        if (0x01000000U + piece.Index == id && piece.Section <= at - data) now = &piece;
    if (now == nullptr) return follow.Piece;
    if (now != follow.Piece) {
        follow.Piece = now, follow.From = ticks;
        began = true;
    } else if (ticks - follow.From >= now->Ticks) {   // the same one again
        follow.From += now->Ticks;
        began = true;
    }
    return follow.Piece;
}

bool Wanted() {
    static const int forced = [] {
        const char *value = std::getenv("TRIAEVUM_VR_MUSIC");
        return value != nullptr && *value != '\0' ? (*value != '0' ? 1 : 0) : -1;
    }();
    return forced >= 0 ? forced != 0 : Fast::Vr::CurrentSettings().Music2026;
}

// The first samples are heard this many DSP frames after the game's own begin, the same for every file, so that
// pieces following each other keep the game's time: what the worker needs to open a file
constexpr uint32_t kStartFrames = 8U;
constexpr uint32_t kReserve = 3072U; // samples a file has ready before it is heard: a tenth of a second
constexpr float kFrameSeconds = static_cast<float>(kFrame) / kRate;

// The music player's own level: the Sound page's, and the game's while it holds all music back
float MusicVolume(NativeA32Memory &memory) {
    const uint32_t array = Read(memory, kSoundPlayersPointer);
    const float volume = array != 0U ? std::bit_cast<float>(Read(memory, array + kMusicPlayer + 0x2CU)) : 1.0F;
    return std::isfinite(volume) ? std::clamp(volume, 0.0F, 4.0F) : 1.0F;
}

void Tell(const Voice &voice, const char *what) {
    if (!Trace()) return;
    std::fprintf(stderr, "TRIAEVUM_VR music: %08X %s (%s) level %.3f, %.2f s in, from %.2f s, updates %u, late %u, short %u\n", voice.Id, what,
                 voice.Of != nullptr ? voice.Of->File : "-", voice.Level, voice.Frames * kFrameSeconds, voice.From, voice.Updates, voice.Late,
                 voice.Short);
}

// Every sound of the game's music player, for the tests' trace: its state as it changes
void TraceSounds(NativeA32Memory &memory, const std::vector<uint32_t> &sounds) {
    static std::map<uint32_t, std::array<uint32_t, 3>> known;
    static uint32_t frame = 0U;
    ++frame;
    for (const uint32_t sound : sounds) {
        const std::array<uint32_t, 3> now{Read(memory, sound + kSoundId), Read(memory, sound + kSoundState), Read(memory, sound + kSoundVolume)};
        auto &before = known[sound];
        if (before == now) continue;
        const bool volumeOnly = before[0] == now[0] && before[1] == now[1];
        if (volumeOnly && frame % 40U != 0U) continue;
        before = now;
        std::fprintf(stderr, "TRIAEVUM_VR music state %.3f s: %08X id %08X state %08X updates %u volume %.3f own %.3f words %08X %08X %08X tick %u\n",
                     frame * kFrameSeconds, sound, now[0], now[1], Read(memory, sound + kSoundUpdates), std::bit_cast<float>(now[2]),
                     std::bit_cast<float>(Read(memory, sound + kSoundOwnVolume)), Read(memory, sound + 0x84U), Read(memory, sound + 0x88U),
                     Read(memory, sound + 0x8CU), Read(memory, sound + 0x1D8U));
    }
    static std::map<uint32_t, std::array<float, kLanes>> song;
    for (const uint32_t sound : sounds) {
        if (Read(memory, sound + kSoundId) != kSong) continue;
        std::array<float, kLanes> now{};
        ReadSong(memory, sound, now);
        auto &before = song[sound];
        if (std::fabs(now[0] - before[0]) + std::fabs(now[1] - before[1]) + std::fabs(now[3] - before[3]) < 0.1F) continue;
        before = now;
        std::fprintf(stderr, "TRIAEVUM_VR music song %.3f s: %08X%s rest %.2f tune %.2f voice %.2f\n", frame * kFrameSeconds, sound,
                     SheSingsAlone(memory, sound, kSong) ? ", hers alone," : "", now[0], now[1], now[3]);
    }
    std::erase_if(known, [&](const auto &entry) {
        if (std::find(sounds.begin(), sounds.end(), entry.first) != sounds.end()) return false;
        std::fprintf(stderr, "TRIAEVUM_VR music state %.3f s: %08X gone (id %08X)\n", frame * kFrameSeconds, entry.first, entry.second[0]);
        return true;
    });
}

} // namespace

void OpenVrMusic(const std::filesystem::path &folder) {
    Player &p = P();
    p.Files.clear();
    std::error_code error;
    std::map<std::string, std::filesystem::path> found; // by name in lower case
    const auto lower = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    };
    if (std::filesystem::is_directory(folder, error)) {
        std::filesystem::recursive_directory_iterator at(folder, std::filesystem::directory_options::skip_permission_denied, error), end;
        for (size_t seen = 0; !error && at != end && seen < 20000U; at.increment(error), ++seen) {
            if (at.depth() > 3) at.disable_recursion_pending();
            const std::string name = lower(at->path().filename().string());
            std::error_code kind;
            if (name.ends_with(".bwav") && at->is_regular_file(kind)) found.emplace(name.substr(0U, name.size() - 5U), at->path());
        }
    }
    for (const Track &track : kTracks) {
        const auto first = found.find(lower(track.File));
        if (first == found.end()) continue;
        std::vector<std::filesystem::path> files{first->second};
        if (track.Then != nullptr) {
            const auto then = found.find(lower(track.Then));
            if (then == found.end()) continue;
            files.push_back(then->second);
        }
        auto plan = std::make_shared<Plan>();
        for (const auto &file : files) plan->Cues.push_back({.File = file, .At = plan->Cues.empty() ? 0.0 : -1.0});
        plan->Gain = std::pow(10.0F, track.GainDb / 20.0F);
        p.Files.emplace(&track, std::move(plan));
    }
    p.Scores.clear();
    for (const Score &score : kScores) {
        auto plan = std::make_shared<Plan>();
        for (const Part &part : score.Parts) {
            const auto file = found.find(lower(part.File));
            if (file == found.end()) break;
            plan->Cues.push_back({.File = file->second, .At = part.At, .Levels = part.Levels, .Into = part.Into, .Until = part.Until, .Of = part.Of});
        }
        if (plan->Cues.size() != score.Parts.size()) continue;
        plan->LoopAt = score.LoopAt, plan->End = score.End, plan->When = score.When, plan->Gain = std::pow(10.0F, score.GainDb / 20.0F);
        p.Scores.emplace_back(&score, std::move(plan));
    }
    std::fprintf(stderr, "TRIAEVUM_VR music files: %zu of %zu tracks and %zu of %zu scores have theirs in %s\n", p.Files.size(),
                 static_cast<size_t>(std::count_if(std::begin(kTracks), std::end(kTracks), [](const Track &track) { return *track.File != '\0'; })),
                 p.Scores.size(), std::size(kScores), folder.string().c_str());
}

bool VrMusicFound() { return !P().Files.empty() || !P().Scores.empty(); }

NativeDspSpatialVoices *VrMusicBeginDspFrame(NativeA32Memory &memory, NativeDspSpatialVoices *voices) {
    Player &p = P();
    if (voices != nullptr) voices->Silent.fill(false);
    if (p.Files.empty() && p.Scores.empty() && !Trace()) return voices;
    std::vector<uint32_t> &sounds = [] () -> std::vector<uint32_t> & {
        static std::vector<uint32_t> list;
        return list;
    }();
    sounds.clear();
    if (const uint32_t array = Read(memory, kSoundPlayersPointer); array != 0U) {
        const uint32_t count = std::min(Read(memory, array + kMusicPlayer), 8U);
        for (uint32_t link = Read(memory, array + kMusicPlayer + 4U), i = 0U; i < count && link > kSoundLink; ++i, link = Read(memory, link))
            sounds.push_back(link - kSoundLink);
    }
    if (Trace()) TraceSounds(memory, sounds);

    for (Voice &voice : p.Voices) voice.Seen = false;
    const bool wanted = Wanted();
    const Where at = WhereNow(memory);
    if (static_cast<uint16_t>(at.Scene) != p.PlaceScene) p.PlaceScene = static_cast<uint16_t>(at.Scene), p.PlaceFrames = 0U;
    else ++p.PlaceFrames;
    const Track *const night = wanted ? NightMusic(p, at) : nullptr;
    bool others = false; // the game has music of its own besides the place's
    for (const uint32_t sound : sounds) {
        const uint32_t id = Read(memory, sound + kSoundId);
        const Track *track = TrackOf(id);
        others = others || track == nullptr || track != night;
        if (track == nullptr) continue;
        const uint32_t updates = Read(memory, sound + kSoundUpdates), state = Read(memory, sound + kSoundState);
        const bool started = (state & 0x0000FF00U) != 0U, pieces = track->Section != 0U;
        bool began = !pieces;
        if (pieces) track = PieceOf(memory, sound, id, p.Field, began);
        auto voice = std::find_if(p.Voices.begin(), p.Voices.end(), [&](const Voice &v) { return v.Sound == sound; });
        if (voice != p.Voices.end() && (voice->Of != track || updates < voice->Updates || (pieces && began))) {
            voice->Sound = 0U;   // the next piece, or another sound in the same place: this one is over
            voice = p.Voices.end();
        }
        if (!wanted) continue;
        if (voice == p.Voices.end() && !pieces)   // the night's own goes on as the game's begins again
            if (voice = std::find_if(p.Voices.begin(), p.Voices.end(), [&](const Voice &v) { return v.Sound == kNightSound && v.Of == track; });
                voice != p.Voices.end())
                voice->Sound = sound, voice->Id = id, voice->Updates = 0U;
        if (voice == p.Voices.end()) {
            // A piece of Hyrule Field's that has been playing already is left to the game, up to the next
            if (!began) continue;
            float from = 0.0F;
            if (track->Resume[0] != 0.0F) {
                if (!started) continue;   // the variable is the game's to set until then
                const uint32_t pair = Read(memory, sound + kSoundVariables + (kResumeVariable & ~1U) * 2U);
                const auto place = static_cast<int16_t>(kResumeVariable % 2U != 0U ? pair >> 16U : pair);
                if (place > 0 && updates < 8U) from = track->Resume[static_cast<size_t>(std::min<int>(place, 3)) - 1U];
            }
            const Plans plans = PlansFor(p, *track, at, SheSingsAlone(memory, sound, id));
            if (plans[0] == nullptr) continue;
            Voice made;
            made.Sound = sound, made.Id = id, made.Of = track, made.Wait = kStartFrames;
            made.File = p.Open(plans, from, at.When, LevelOf(id, at));
            made.From = from;
            // A scene's music can last longer than the game's own: what is left of it makes way for the next
            for (Voice &before : p.Voices)
                if (before.Sound == 0U && before.Fall < 0.0F && before.Id != id && *before.Of->File == '\0') before.Fall = std::max(before.Gain, 1.0e-3F) * kFrameSeconds / 1.5F;
            p.Voices.push_back(std::move(made));
            voice = p.Voices.end() - 1;
        }
        voice->Seen = true, voice->Updates = updates;
        voice->Paused = (state & 0x00FF0000U) != 0U;
        const float own = std::bit_cast<float>(Read(memory, sound + kSoundOwnVolume)), now = std::bit_cast<float>(Read(memory, sound + kSoundVolume));
        voice->Level = own > 0.0F && std::isfinite(now) ? std::clamp(now / own, 0.0F, 4.0F) : 0.0F;
        if (track == night) voice->Level = std::max(voice->Level, MusicVolume(memory)); // nightfall is not this music's end
        voice->File->When.store(static_cast<uint8_t>(at.When)), voice->File->Level.store(LevelOf(id, at));
        if (id == kSong) ReadSong(memory, sound, voice->Lanes);
        if (!voice->Started && started) {
            voice->Started = true;
            Tell(*voice, "starts");
        }
        if (voice->File->Failed.load()) {
            std::fprintf(stderr, "TRIAEVUM_VR music: %s cannot be read, the game's own music plays\n", voice->Of->File);
            p.Files.erase(track);
            std::erase_if(p.Scores, [&](const auto &entry) { return entry.first->Index == track->Index; });
        }
    }
    if (night != nullptr) {
        auto voice = std::find_if(p.Voices.begin(), p.Voices.end(), [&](const Voice &v) { return v.Sound != 0U && v.Of == night && (v.Seen || v.Sound == kNightSound); });
        if (voice == p.Voices.end()) {   // the day's, as the game lets go of it, goes on into the night
            voice = std::find_if(p.Voices.begin(), p.Voices.end(), [&](const Voice &v) { return v.Sound != 0U && v.Of == night; });
            if (voice != p.Voices.end()) voice->Sound = kNightSound, p.NightLevel = voice->Level;
        }
        const bool quiet = others || OcarinaOut(memory);
        if (voice == p.Voices.end() && !quiet) {
            if (const Plans plans = PlansFor(p, *night, at); plans[0] != nullptr) {
                Voice made;
                made.Sound = kNightSound, made.Id = 0x01000000U + night->Index, made.Of = night, made.Wait = kStartFrames, made.Started = true;
                made.File = p.Open(plans, 0.0F, at.When, 0U);
                p.Voices.push_back(std::move(made));
                voice = p.Voices.end() - 1;
                p.NightLevel = 1.0F;
                Tell(*voice, "starts, the night's");
            }
        }
        if (voice != p.Voices.end() && voice->Sound == kNightSound) {
            const float step = kFrameSeconds / 0.8F;
            p.NightLevel = quiet ? std::max(0.0F, p.NightLevel - step) : std::min(1.0F, p.NightLevel + step);
            voice->Seen = true, voice->Level = p.NightLevel * MusicVolume(memory);
            voice->Paused = quiet && p.NightLevel == 0.0F && voice->Gain == 0.0F;
            voice->File->When.store(static_cast<uint8_t>(at.When));
        }
    }
    for (Voice &voice : p.Voices) {
        if (voice.Seen || (voice.Sound == 0U && voice.Fall != 0.0F)) continue;
        if (voice.Fall != 0.0F) continue;
        const bool night = voice.Sound == kNightSound;
        voice.Sound = 0U;
        // Over: at the end of the game's own the file rings out; cut short, it goes in an eighth of a second
        const float in = static_cast<float>(voice.Frames) * kFrameSeconds;
        const bool whole = wanted && voice.Of->Seconds > 0.0F && in >= voice.Of->Seconds - 0.4F;
        voice.Fall = whole ? -1.0F : std::max(voice.Gain, 1.0e-3F) * kFrameSeconds / (night ? 0.8F : 0.12F);
        Tell(voice, whole ? "over, rings out" : "cut");
    }

    // The sources playing the sounds the files stand in for. A source's sound can be let go of while it still rings:
    // it stays silent until something else plays on it
    p.Silent.fill(false);
    if (p.Voices.empty() && std::all_of(p.SilentChannel.begin(), p.SilentChannel.end(), [](uint32_t channel) { return channel == 0U; }))
        return voices;
    bool any = false;
    for (uint32_t source = 0; source < NativeDspSpatialVoices::Count; ++source) {
        const DspSourceSound of = DspSourceSoundOf(memory, source);
        if (of.Channel == 0U) {
            p.SilentChannel[source] = 0U;
            continue;
        }
        bool silent = of.Owner == 0U && p.SilentChannel[source] == of.Channel;
        for (const Voice &voice : p.Voices) silent = silent || (voice.Sound != 0U && voice.Sound == of.Sound && !voice.File->Failed.load());
        p.SilentChannel[source] = silent ? of.Channel : 0U;
        p.Silent[source] = silent;
        any = any || silent;
    }
    if (!any) return voices;
    if (voices == nullptr) {
        if (p.Own == nullptr) {
            p.Own = std::make_unique<NativeDspSpatialVoices>();
            p.Own->SendScale.fill(1.0F);
        }
        voices = p.Own.get();
    }
    voices->Silent = p.Silent;
    return voices;
}

namespace {
void AddFiles(Player &p, std::span<int16_t> stereo);
}

void VrMusicEndDspFrame(std::span<int16_t> stereo) {
    Player &p = P();
    if (!p.Voices.empty()) AddFiles(p, stereo);
    static std::FILE *const raw = [] {
        const char *path = std::getenv("TRIAEVUM_VR_MUSIC_RAW");
        return path != nullptr && *path != '\0' ? std::fopen(path, "wb") : nullptr;
    }();
    if (raw != nullptr) std::fwrite(stereo.data(), sizeof(int16_t), stereo.size(), raw);
}

namespace {
void AddFiles(Player &p, std::span<int16_t> stereo) {
    static const bool quiet = Flag("TRIAEVUM_VR_MUSIC_QUIET");
    const size_t frames = stereo.size() / 2U;
    std::array<float, 2U * kFrame> sum{};
    if (frames > kFrame) return;
    bool heard = false, low = false;
    for (Voice &voice : p.Voices) {
        if (!voice.Started) continue;
        if (!voice.Paused) ++voice.Frames;
        if (voice.Paused && voice.Sound != 0U) continue;
        Stream &file = *voice.File;
        const uint32_t ready = file.Ready();
        low = low || (ready < Stream::kFrames / 2U && !file.Ended.load());
        if (voice.Wait != 0U) {
            --voice.Wait;
            continue;
        }
        if (voice.Gain == 0.0F && voice.Late == 0U && file.Taken.load() == 0U) {
            if (ready < kReserve && !file.Ended.load()) {   // not opened yet: heard as soon as there is a little to go on
                ++voice.Late;
                continue;
            }
        }
        const float target = voice.Fall > 0.0F ? std::max(0.0F, voice.Gain - voice.Fall)
                             : voice.Fall < 0.0F ? voice.Gain
                                                 : voice.Level;
        const bool first = file.Taken.load() == 0U;
        const float from = first ? target : voice.Gain;
        const uint32_t take = std::min<uint32_t>(ready, static_cast<uint32_t>(frames)), at = file.Taken.load(std::memory_order_relaxed);
        if (take < frames && !file.Ended.load()) ++voice.Short;
        for (size_t lane = 0; lane < kLanes; ++lane) {
            const std::vector<float> &ring = file.Ring[lane];
            const float start = from * (first ? voice.Lanes[lane] : voice.Reached[lane]), end = target * voice.Lanes[lane];
            voice.Reached[lane] = voice.Lanes[lane];
            if (ring.empty() || (start == 0.0F && end == 0.0F)) continue;
            for (uint32_t i = 0; i < take; ++i) {
                const float gain = start + (end - start) * static_cast<float>(i + 1U) / static_cast<float>(frames);
                const size_t place = (at + i) % Stream::kFrames * 2U;
                sum[i * 2U] += gain * ring[place], sum[i * 2U + 1U] += gain * ring[place + 1U];
            }
        }
        file.Taken.store(at + take, std::memory_order_release);
        voice.Gain = target;
        heard = true;
    }
    // The files have more between their quiet and their loudest than the game's own music has: at its loudness the
    // tops go past full scale now and then, and are bent over instead of cut off
    if (heard && !quiet) {
        constexpr float bend = 24000.0F, rest = 32767.0F - bend;
        for (size_t i = 0; i < frames * 2U; ++i) {
            const float value = static_cast<float>(stereo[i]) + sum[i], size = std::fabs(value);
            const float out = size <= bend ? value : std::copysign(bend + rest * std::tanh((size - bend) / rest), value);
            if (size > 32767.0F) ++p.Over;
            stereo[i] = static_cast<int16_t>(std::lrint(out));
        }
    }
    const size_t before = p.Voices.size();
    std::erase_if(p.Voices, [&](Voice &voice) {
        const bool out = voice.File->Ended.load() && voice.File->Ready() == 0U;
        const bool gone = voice.Sound == 0U && (!voice.Started || out || (voice.Fall > 0.0F && voice.Gain <= 0.0F) || voice.File->Failed.load());
        if (gone) {
            Tell(voice, "done");
            voice.File->Dropped.store(true);
        }
        return gone;
    });
    if (Trace() && before != p.Voices.size() && p.Over != 0U)
        std::fprintf(stderr, "TRIAEVUM_VR music: %u samples past full scale bent over\n", std::exchange(p.Over, 0U));
    if (low) p.Wake.notify_one();
}
} // namespace

void UpdateVrMusicTest(Oot3dNativeGame::NativeA32Process &process) {
    struct Step {
        double At = 0.0;
        uint32_t Id = 0U, Player = 0U;
    };
    static std::vector<Step> steps = [] {
        std::vector<Step> list;
        const char *text = std::getenv("TRIAEVUM_VR_TEST_MUSIC");
        while (text != nullptr && *text != '\0') {
            Step step;
            char *next = nullptr;
            step.At = std::strtod(text, &next);
            if (*next == ':') step.Id = static_cast<uint32_t>(std::strtoul(next + 1, &next, 16));
            if (*next == ':') step.Player = static_cast<uint32_t>(std::strtoul(next + 1, &next, 10));
            list.push_back(step);
            text = std::strchr(next, ',');
            if (text != nullptr) ++text;
        }
        return list;
    }();
    if (steps.empty()) return;
    static const auto started = std::chrono::steady_clock::now();
    if (std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() < steps.front().At) return;
    const Step step = steps.front();
    steps.erase(steps.begin());
    // The game's own start of a sequence on a player (0x0036EC40: player, sound, frames to fade in) and its stop
    // (0x003655D0: player, frames to fade out)
    auto state = process.PrimaryThreadState();
    state.r[13] = (state.r[13] - 0x40U) & ~7U;
    state.r[0] = step.Player, state.r[1] = step.Id, state.r[2] = 0U, state.r[3] = 0U;
    if (step.Id == 0U) state.r[1] = 0U;
    std::string error;
    const bool ok = process.InvokeFunctionWithState(step.Id != 0U ? 0x0036EC40U : 0x003655D0U, state, 0x60000000U, &error);
    std::fprintf(stderr, "TRIAEVUM_VR music test: %08X asked for on player %u%s\n", step.Id, step.Player, ok ? "" : " - refused");
}

} // namespace Oot3dA32Window
