#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>
#include <nlohmann/json_fwd.hpp>

namespace Oot3dNativeGame {

class NativeA32Memory;

struct NativeA32DspPhysicalRegion {
    uint32_t PhysicalAddress = 0;
    uint32_t VirtualAddress = 0;
    size_t Size = 0;
};

struct NativeDspMemoryAccess {
    std::function<bool(uint32_t, std::span<uint8_t>)> Read;
    std::function<bool(uint32_t, std::span<const uint8_t>)> Write;
    std::function<const uint8_t*(uint32_t, size_t)> ResolvePhysical;
};

// Directional sound in VR (oot3d_vr_audio3d): DSP sources whose dry sound is handed over, mono, to be heard
// through the ears, instead of being mixed. Their auxiliary sends (the game's own effects, its reverb) are
// mixed as before, scaled by SendScale; an auxiliary bus that does not go out to the game's effects is mixed
// straight into the output, so it counts as dry. Count matches the DSP's 24 sources; 160 its frame.
struct NativeDspSpatialVoices {
    static constexpr size_t Count = 24;
    static constexpr size_t Frames = 160;
    std::array<bool, Count> NarrowStereo{}; // in: tame wide stereo ambience before adding other sounds
    std::array<bool, Count> Spatial{};      // in
    std::array<bool, Count> Silent{};       // in: runs as ever, left out of the mix
    std::array<float, Count> SendScale{};   // in (1: as the game sends)
    std::array<bool, Count> Live{};         // out: the source played this frame
    std::array<std::array<float, Frames>, Count> Mono{};   // out: the game's dry levels and master volume applied
};

class NativeA32DspHle {
  public:
    static constexpr uint32_t NativeSampleRate = 32728;
    static constexpr uint32_t SamplesPerFrame = 160;

    explicit NativeA32DspHle(
        std::vector<NativeA32DspPhysicalRegion> physicalRegions);
    ~NativeA32DspHle();

    NativeA32DspHle(const NativeA32DspHle&) = delete;
    NativeA32DspHle& operator=(const NativeA32DspHle&) = delete;

    // `spatial`: nullptr mixes every source as the DSP does.
    bool ProcessFrame(NativeA32Memory& memory,
                      std::vector<int16_t>& interleavedStereo,
                      std::string* error = nullptr,
                      NativeDspSpatialVoices* spatial = nullptr);
    bool ProcessFrame(const NativeDspMemoryAccess& memory,
                      std::vector<int16_t>& interleavedStereo,
                      std::string* error = nullptr,
                      NativeDspSpatialVoices* spatial = nullptr);

    nlohmann::json CaptureState() const;
    bool RestoreState(const nlohmann::json& state,
                      std::string* error = nullptr);

    // The emulated memory's physical-to-virtual map (also used by savestates
    // to place render targets in VRAM).
    std::span<const NativeA32DspPhysicalRegion> PhysicalRegions() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace Oot3dNativeGame
