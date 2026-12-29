#include "oot3d_native_a32_dsp_hle.h"

#include "audio_core/hle/mixers.h"
#include "audio_core/hle/source.h"

#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <nlohmann/json.hpp>
#include <span>
#include <utility>

namespace Oot3dNativeGame {
namespace {

constexpr uint32_t kDspRegion0Address = 0x1FF50000U;
constexpr uint32_t kDspRegion1Address = 0x1FF70000U;

void SetError(std::string* error, const char* message) {
    if (error != nullptr) {
        *error = message;
    }
}

size_t CurrentRegionIndex(const AudioCore::HLE::SharedMemory& region0,
                          const AudioCore::HLE::SharedMemory& region1) {
    const uint16_t frame0 = region0.frame_counter;
    const uint16_t frame1 = region1.frame_counter;
    if (frame0 == 0xFFFFU && frame1 != 0xFFFEU) {
        return 1;
    }
    if (frame1 == 0xFFFFU && frame0 != 0xFFFEU) {
        return 0;
    }
    return frame0 > frame1 ? 0U : 1U;
}

// Directional sound in VR (NativeDspSpatialVoices): a positioned source's dry sound handed over as mono, at the
// level the game's dry gains give it (their power summed over the four outputs and over every mix that reaches
// the output directly, times that mix's volume: the game's pan taken out, its volume and distance fall kept),
// and its sends to the game's effects mixed as the DSP mixes them, scaled.
void MixSpatialSource(const AudioCore::HLE::Source& source,
                      const AudioCore::HLE::Mixers& mixers,
                      std::array<AudioCore::QuadFrame32, 3>& mixes,
                      NativeDspSpatialVoices& spatial, size_t index) {
    if (!source.Enabled()) {
        return;
    }
    const AudioCore::StereoFrame16& frame = source.Frame();
    float dryPower = 0.0F;
    for (size_t mix = 0; mix < mixes.size(); ++mix) {
        const std::array<float, 4>& gains = source.Gains(mix);
        const bool dry = mix == 0 || !mixers.AuxBusEnabled(mix - 1U);
        if (dry) {
            const float volume = mixers.IntermediateVolume(mix);
            dryPower += volume * volume *
                        (gains[0] * gains[0] + gains[1] * gains[1] +
                         gains[2] * gains[2] + gains[3] * gains[3]);
            continue;
        }
        if (gains[0] == 0.0F && gains[1] == 0.0F && gains[2] == 0.0F &&
            gains[3] == 0.0F) {
            continue;
        }
        const float scale = spatial.SendScale[index];
        const std::array<float, 4> scaled{gains[0] * scale, gains[1] * scale,
                                          gains[2] * scale, gains[3] * scale};
        for (size_t sample = 0; sample < frame.size(); ++sample) {
            mixes[mix][sample][0] += static_cast<s32>(scaled[0] * frame[sample][0]);
            mixes[mix][sample][1] += static_cast<s32>(scaled[1] * frame[sample][1]);
            mixes[mix][sample][2] += static_cast<s32>(scaled[2] * frame[sample][0]);
            mixes[mix][sample][3] += static_cast<s32>(scaled[3] * frame[sample][1]);
        }
    }
    const float level = std::sqrt(dryPower);
    if (!(level > 0.0F)) {
        return;
    }
    auto& mono = spatial.Mono[index];
    for (size_t sample = 0; sample < mono.size() && sample < frame.size(); ++sample) {
        mono[sample] = level * 0.5F *
                       (static_cast<float>(frame[sample][0]) +
                        static_cast<float>(frame[sample][1]));
    }
    spatial.Live[index] = true;
}

} // namespace

struct NativeA32DspHle::Impl {
    explicit Impl(std::vector<NativeA32DspPhysicalRegion> regions)
        : PhysicalRegions(std::move(regions)) {
        Sources.reserve(AudioCore::HLE::num_sources);
        for (size_t index = 0; index < AudioCore::HLE::num_sources; ++index) {
            Sources.emplace_back(index);
            Sources.back().SetMemoryResolver([this](uint32_t address, size_t size) {
                return CurrentMemory != nullptr && CurrentMemory->ResolvePhysical
                           ? CurrentMemory->ResolvePhysical(address, size)
                           : nullptr;
            });
        }
    }

    std::vector<NativeA32DspPhysicalRegion> PhysicalRegions;
    std::vector<AudioCore::HLE::Source> Sources;
    AudioCore::HLE::Mixers Mixers;
    const NativeDspMemoryAccess* CurrentMemory = nullptr;
};

NativeA32DspHle::NativeA32DspHle(
    std::vector<NativeA32DspPhysicalRegion> physicalRegions)
    : mImpl(std::make_unique<Impl>(std::move(physicalRegions))) {}

NativeA32DspHle::~NativeA32DspHle() = default;

std::span<const NativeA32DspPhysicalRegion>
NativeA32DspHle::PhysicalRegions() const {
    return mImpl->PhysicalRegions;
}

bool NativeA32DspHle::ProcessFrame(
    const NativeDspMemoryAccess& memory,
    std::vector<int16_t>& interleavedStereo, std::string* error,
    NativeDspSpatialVoices* spatial) {
    if (!memory.Read || !memory.Write || !memory.ResolvePhysical) {
        SetError(error, "native DSP memory contract is incomplete");
        return false;
    }
    AudioCore::HLE::SharedMemory region0{};
    AudioCore::HLE::SharedMemory region1{};
    auto region0Bytes = std::span<uint8_t>(
        reinterpret_cast<uint8_t*>(&region0), sizeof(region0));
    auto region1Bytes = std::span<uint8_t>(
        reinterpret_cast<uint8_t*>(&region1), sizeof(region1));
    if (!memory.Read(kDspRegion0Address, region0Bytes) ||
        !memory.Read(kDspRegion1Address, region1Bytes)) {
        SetError(error, "native DSP shared memory is not mapped");
        return false;
    }

    mImpl->CurrentMemory = &memory;

    const size_t readIndex = CurrentRegionIndex(region0, region1);
    auto& read = readIndex == 0U ? region0 : region1;
    auto& write = readIndex == 0U ? region1 : region0;
    std::array<AudioCore::QuadFrame32, 3> intermediateMixes{};
    // Collect only the selected stereo sequence, separately from effects and other music.
    std::array<AudioCore::QuadFrame32, 3> ambience;
    bool haveAmbience = false;
    for (size_t sourceIndex = 0; sourceIndex < mImpl->Sources.size();
         ++sourceIndex) {
        write.source_statuses.status[sourceIndex] =
            mImpl->Sources[sourceIndex].Tick(
                read.source_configurations.config[sourceIndex],
                read.adpcm_coefficients.coeff[sourceIndex]);
        if (spatial != nullptr && sourceIndex < NativeDspSpatialVoices::Count) {
            spatial->Live[sourceIndex] = false;
            if (spatial->Silent[sourceIndex]) continue;
            if (spatial->NarrowStereo[sourceIndex]) {
                if (!haveAmbience) {
                    ambience = {};
                    haveAmbience = true;
                }
                for (size_t mix = 0; mix < ambience.size(); ++mix)
                    mImpl->Sources[sourceIndex].MixInto(ambience[mix], mix);
                continue;
            }
            if (spatial->Spatial[sourceIndex]) {
                MixSpatialSource(mImpl->Sources[sourceIndex], mImpl->Mixers,
                                 intermediateMixes, *spatial, sourceIndex);
                continue;
            }
        }
        for (size_t mix = 0; mix < intermediateMixes.size(); ++mix) {
            mImpl->Sources[sourceIndex].MixInto(intermediateMixes[mix], mix);
        }
    }

    if (haveAmbience) {
        // 60/40 crossfeed on each pair keeps the centre unchanged, with
        // about 3.5 dB between ears for a fully panned wind sound.
        for (size_t mix = 0; mix < ambience.size(); ++mix) {
            for (size_t i = 0; i < ambience[mix].size(); ++i) {
                auto& out = intermediateMixes[mix][i];
                const auto& in = ambience[mix][i];
                for (unsigned ch : {0U, 2U}) {
                    const auto shift = static_cast<s32>(0.4F * (in[ch] - in[ch + 1]));
                    out[ch] += in[ch] - shift;
                    out[ch + 1] += in[ch + 1] + shift;
                }
            }
        }
    }
    write.dsp_status = mImpl->Mixers.Tick(
        read.dsp_configuration, read.intermediate_mix_samples,
        write.intermediate_mix_samples, intermediateMixes);
    // The mixer's frame is already interleaved stereo s16: both destinations are byte copies
    // (s16_le is the host order on every target).
    const AudioCore::StereoFrame16& output = mImpl->Mixers.Output();
    static_assert(sizeof(write.final_samples.pcm16) == sizeof(output));
    std::memcpy(&write.final_samples.pcm16, output.data(), sizeof(output));
    const size_t first = interleavedStereo.size();
    interleavedStereo.resize(first + output.size() * 2U);
    std::memcpy(interleavedStereo.data() + first, output.data(), sizeof(output));

    const auto readBytes = std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(&read), sizeof(read));
    const auto writeBytes = std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(&write), sizeof(write));
    const uint32_t readAddress =
        readIndex == 0U ? kDspRegion0Address : kDspRegion1Address;
    const uint32_t writeAddress =
        readIndex == 0U ? kDspRegion1Address : kDspRegion0Address;
    if (!memory.Write(readAddress, readBytes) ||
        !memory.Write(writeAddress, writeBytes)) {
        SetError(error, "native DSP shared memory is not writable");
        return false;
    }
    return true;
}

nlohmann::json NativeA32DspHle::CaptureState() const {
    nlohmann::json regions = nlohmann::json::array();
    for (const auto& region : mImpl->PhysicalRegions) {
        regions.push_back({
            {"physical_address", region.PhysicalAddress},
            {"virtual_address", region.VirtualAddress},
            {"size", region.Size},
        });
    }
    nlohmann::json sources = nlohmann::json::array();
    for (const auto& source : mImpl->Sources) {
        sources.push_back(source.CaptureState());
    }
    return {
        {"schema", "oot3d_native_dsp_hle_v1"},
        {"physical_regions", std::move(regions)},
        {"sources", std::move(sources)},
        {"mixers", mImpl->Mixers.CaptureState()},
    };
}

bool NativeA32DspHle::RestoreState(const nlohmann::json& state,
                                   std::string* error) {
    try {
        if (!state.is_object() ||
            state.value("schema", std::string{}) !=
                "oot3d_native_dsp_hle_v1") {
            SetError(error, "invalid native DSP HLE state schema");
            return false;
        }
        const auto& regions = state.at("physical_regions");
        const auto& sources = state.at("sources");
        if (!regions.is_array() ||
            regions.size() != mImpl->PhysicalRegions.size() ||
            !sources.is_array() ||
            sources.size() != AudioCore::HLE::num_sources) {
            SetError(error, "native DSP HLE state layout mismatch");
            return false;
        }
        for (size_t index = 0; index < regions.size(); ++index) {
            const auto& encoded = regions[index];
            const auto& expected = mImpl->PhysicalRegions[index];
            if (encoded.at("physical_address").get<uint32_t>() !=
                    expected.PhysicalAddress ||
                encoded.at("virtual_address").get<uint32_t>() !=
                    expected.VirtualAddress ||
                encoded.at("size").get<size_t>() != expected.Size) {
                SetError(error,
                         "native DSP HLE physical-memory layout mismatch");
                return false;
            }
        }

        std::vector<AudioCore::HLE::Source> restoredSources;
        restoredSources.reserve(AudioCore::HLE::num_sources);
        for (size_t index = 0; index < AudioCore::HLE::num_sources; ++index) {
            restoredSources.emplace_back(index);
            restoredSources.back().SetMemoryResolver([impl = mImpl.get()](
                                                          uint32_t address, size_t size) {
                return impl->CurrentMemory != nullptr &&
                               impl->CurrentMemory->ResolvePhysical
                           ? impl->CurrentMemory->ResolvePhysical(address, size)
                           : nullptr;
            });
            if (!restoredSources.back().RestoreState(sources[index], error)) {
                return false;
            }
        }
        AudioCore::HLE::Mixers restoredMixers;
        if (!restoredMixers.RestoreState(state.at("mixers"), error)) {
            return false;
        }

        mImpl->Sources.swap(restoredSources);
        mImpl->Mixers = std::move(restoredMixers);
        mImpl->CurrentMemory = nullptr;
        return true;
    } catch (const std::exception& exception) {
        if (error != nullptr) {
            *error = std::string("invalid native DSP HLE state: ") +
                     exception.what();
        }
        return false;
    }
}

} // namespace Oot3dNativeGame
