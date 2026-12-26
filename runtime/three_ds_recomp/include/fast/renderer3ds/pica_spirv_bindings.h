#pragma once
// Whether a pipeline layout has every resource a compiled program declares.
//
// Vulkan requires it of each pipeline: a program that names a binding its layout lacks is invalid use. Drivers
// answer it differently: one makes the pipeline, one refuses it, and one reads past the layout's own table and
// crashes. The shipped recipes include programs recorded with shadow maps that only the game's own pass binds, so
// the pipelines made ahead of play for the eyes ask this first (gfx_vulkan_pica_pipelines.cpp).
// Tests: tests/pica_spirv_bindings_tests.cpp.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

namespace Fast::Renderer3ds {

// `bindings`: the binding numbers of the layout's one descriptor set, set 0. False for what is not SPIR-V, too.
[[nodiscard]] inline bool PicaSpirvBindingsWithin(std::span<const uint32_t> spirv, std::span<const uint32_t> bindings) {
    enum : uint32_t { kOpDecorate = 71, kDecorationBinding = 33, kDecorationDescriptorSet = 34 };
    if (spirv.size() < 5U || spirv[0] != 0x07230203U) return false;
    for (size_t at = 5U; at < spirv.size();) {
        const uint32_t count = spirv[at] >> 16U, opcode = spirv[at] & 0xFFFFU;
        if (count == 0U || count > spirv.size() - at) return false;
        if (opcode == kOpDecorate && count >= 4U) {
            const uint32_t decoration = spirv[at + 2U], value = spirv[at + 3U];
            if (decoration == kDecorationDescriptorSet && value != 0U) return false;
            if (decoration == kDecorationBinding && std::ranges::find(bindings, value) == bindings.end()) return false;
        }
        at += count;
    }
    return true;
}

} // namespace Fast::Renderer3ds
