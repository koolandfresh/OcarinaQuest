#pragma once

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace Fast::Vr {

// Recording is serial on the render thread. Begin each atlas scope empty, even if the command buffer
// handle was reused. Any other pipeline recorder in the scope must invalidate before returning.
struct EyeRecordingState {
    VkCommandBuffer Command = VK_NULL_HANDLE;
    VkPipeline Pipeline = VK_NULL_HANDLE;
    bool NriBound = false;
    std::array<float, 4> Blend{};
    std::array<float, 8> Push{};
    uint32_t Draws = 0, PipelinesSaved = 0, BlendsSaved = 0, PushesSaved = 0;

    void Invalidate() { Pipeline = VK_NULL_HANDLE; }

    // These are counts of omitted recording calls, independent of driver behaviour or GPU time.
    void Count(bool same, bool blend, bool push) {
        PipelinesSaved += same;
        BlendsSaved += blend;
        PushesSaved += push;
        if (++Draws < 60000U) return;
        std::fprintf(stderr, "TRIAEVUM_VR eye state: %u eligible draws, %u pipeline binds, %u blend constants, "
                             "%u pushes omitted\n", Draws, PipelinesSaved, BlendsSaved, PushesSaved);
        Draws = PipelinesSaved = BlendsSaved = PushesSaved = 0;
    }
};

inline EyeRecordingState* EyeState() {
    static const bool enabled = [] {
        const char* value = std::getenv("TRIAEVUM_VR_EYE_STATE");
        return value && std::string_view(value) == "1";
    }();
    if (!enabled) return nullptr;
    thread_local EyeRecordingState state;
    return &state;
}

} // namespace Fast::Vr
