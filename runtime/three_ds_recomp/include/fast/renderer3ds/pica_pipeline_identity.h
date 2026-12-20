#pragma once
#include "fast/renderer3ds/nri_pica_pipeline_bridge.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>

namespace Fast::Renderer3ds {
// Identity of the effective programs, not material/command-state identities.
// Each source identity contains its primary hash, secondary hash and size.
struct PicaPipelineProgramIdentity {
    std::array<uint64_t, 3> Vertex{}, Fragment{}, NriFragment{};
    bool NriDescriptorContract = false;
};

// A pipeline identity's bytes, built without allocating (every draw of every eye builds one to
// look its pipeline up; only a new pipeline keeps a copy)
struct PicaPipelineIdentityBuffer {
    std::array<uint8_t, 4096> Bytes{};
    size_t Size = 0;
    [[nodiscard]] std::span<const uint8_t> View() const noexcept { return {Bytes.data(), Size}; }
};

// Uses the same resolved fixed-function state as pipeline creation. The source
// vertex layout is retained for logical draw records and the Vulkan fallback.
// NRI device objects use a separate normalized-layout identity. Buffer contents
// and dynamic state are excluded.
template<class Draw>
void BuildPicaPipelineIdentityInto(
    const PicaPipelineProgramIdentity& programs, const Draw& draw,
    const NriPicaGraphicsPipelineDesc& state, bool dynamicRendering, PicaPipelineIdentityBuffer& key) {
    if (programs.Vertex[2] == 0 || programs.Fragment[2] == 0 ||
        (programs.NriDescriptorContract && programs.NriFragment[2] == 0))
        throw std::invalid_argument("PICA pipeline requires effective program identities");
    if (state.ColorAttachmentCount > state.Colors.size())
        throw std::invalid_argument("PICA pipeline attachment count exceeds its contract");
    key.Size = 0;
    // Little-endian words (the byte order the key has always had)
    const auto word = [&](uint32_t value) {
        if (key.Size + 4U > key.Bytes.size())
            throw std::length_error("PICA pipeline identity exceeds its buffer");
        uint8_t* out = key.Bytes.data() + key.Size;
        out[0] = static_cast<uint8_t>(value);
        out[1] = static_cast<uint8_t>(value >> 8);
        out[2] = static_cast<uint8_t>(value >> 16);
        out[3] = static_cast<uint8_t>(value >> 24);
        key.Size += 4U;
    };
    const auto source = [&](const auto& identity) {
        for (uint64_t value : identity) { word(uint32_t(value)); word(uint32_t(value>>32)); }
    };
    source(programs.Vertex); source(programs.Fragment);
    word(programs.NriDescriptorContract);
    if (programs.NriDescriptorContract) source(programs.NriFragment);
    word(dynamicRendering);
    word(static_cast<uint32_t>(draw.VertexBindings.size()));
    for (const auto& binding : draw.VertexBindings) {
        word(binding.Binding); word(binding.ByteStride); word(binding.PerInstance);
    }
    word(static_cast<uint32_t>(draw.VertexAttributes.size()));
    for (const auto& attribute : draw.VertexAttributes) {
        word(attribute.Location); word(attribute.Binding);
        word(static_cast<uint32_t>(attribute.Format));
        word(attribute.ComponentCount); word(attribute.ByteOffset);
    }
    word(state.Topology); word(state.CullMode); word(state.FrontFace);
    word(state.Samples); word(state.AlphaToCoverage);
    word(state.DepthTest); word(state.DepthWrite);
    if (state.DepthTest) word(state.DepthCompare);
    word(state.StencilTest);
    const auto stencil = [&](const VkStencilOpState& value) {
        word(value.failOp); word(value.passOp); word(value.depthFailOp);
        word(value.compareOp); word(value.compareMask); word(value.writeMask); word(value.reference);
    };
    // Disabled units do not consume their retained register values. Do not
    // compile new pipelines when only those dormant values change.
    if (state.StencilTest) { stencil(state.FrontStencil); stencil(state.BackStencil); }
    word(state.LogicOpEnabled);
    if (state.LogicOpEnabled) word(state.LogicOp);
    word(state.DepthStencilFormat); word(state.ColorAttachmentCount);
    for (uint32_t i=0;i<state.ColorAttachmentCount;++i) {
        const auto& color=state.Colors[i];
        word(state.ColorFormats[i]); word(color.blendEnable);
        if (color.blendEnable) {
            word(color.srcColorBlendFactor); word(color.dstColorBlendFactor); word(color.colorBlendOp);
            word(color.srcAlphaBlendFactor); word(color.dstAlphaBlendFactor); word(color.alphaBlendOp);
        }
        word(color.colorWriteMask);
    }
}

template<class Draw>
std::vector<uint8_t> BuildPicaPipelineIdentity(
    const PicaPipelineProgramIdentity& programs, const Draw& draw,
    const NriPicaGraphicsPipelineDesc& state, bool dynamicRendering) {
    PicaPipelineIdentityBuffer buffer;
    BuildPicaPipelineIdentityInto(programs, draw, state, dynamicRendering, buffer);
    return std::vector<uint8_t>(buffer.Bytes.begin(), buffer.Bytes.begin() + static_cast<std::ptrdiff_t>(buffer.Size));
}

// The pipelines' map: hashed eight bytes at a time, looked up by a buffer's bytes without
// copying them into a vector (heterogeneous lookup)
struct PicaPipelineIdentityHash {
    using is_transparent = void;
    size_t operator()(std::span<const uint8_t> key) const noexcept {
        uint64_t hash = 0x9E3779B97F4A7C15ULL ^ key.size();
        size_t index = 0;
        for (; index + 8U <= key.size(); index += 8U) {
            uint64_t word = 0;
            std::memcpy(&word, key.data() + index, sizeof(word));
            hash = (hash ^ word) * 0xFF51AFD7ED558CCDULL;
            hash ^= hash >> 32U;
        }
        for (; index < key.size(); ++index) hash = (hash ^ key[index]) * 0x100000001B3ULL;
        hash ^= hash >> 29U;
        return static_cast<size_t>(hash);
    }
    size_t operator()(const std::vector<uint8_t>& key) const noexcept {
        return (*this)(std::span<const uint8_t>(key.data(), key.size()));
    }
};
struct PicaPipelineIdentityEqual {
    using is_transparent = void;
    static bool Same(std::span<const uint8_t> a, std::span<const uint8_t> b) noexcept {
        return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
    }
    bool operator()(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) const noexcept { return a == b; }
    bool operator()(std::span<const uint8_t> a, const std::vector<uint8_t>& b) const noexcept {
        return Same(a, {b.data(), b.size()});
    }
    bool operator()(const std::vector<uint8_t>& a, std::span<const uint8_t> b) const noexcept {
        return Same({a.data(), a.size()}, b);
    }
};
} // namespace Fast::Renderer3ds
