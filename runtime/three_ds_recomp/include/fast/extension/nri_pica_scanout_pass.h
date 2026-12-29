#pragma once

#ifdef ENABLE_OOT3D_VULKAN

#include "fast/extension/effect_graph_pass_barriers.h"
#include "fast/extension/pica_scanout_effects.h"

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>

namespace Fast::Extension {

class NriInteropContext;

struct NriPicaScanoutDesc {
    uint32_t FrameSlot = 0;
    uint64_t FrameId = 0;
    VkCommandBuffer CommandBuffer = VK_NULL_HANDLE;
    VkImage TargetImage = VK_NULL_HANDLE;
    VkImageView TargetView = VK_NULL_HANDLE;
    VkFormat TargetFormat = VK_FORMAT_UNDEFINED;
    uint32_t TargetWidth = 0;
    uint32_t TargetHeight = 0;
    std::array<VkImage, 11> InputImages{};
    std::array<VkFormat, 11> InputFormats{};
    PicaScanoutPushConstants Push{};
    float ViewportX = 0.0F;
    float ViewportY = 0.0F;
    float ViewportWidth = 0.0F;
    float ViewportHeight = 0.0F;
    int32_t ScissorX = 0;
    int32_t ScissorY = 0;
    uint32_t ScissorWidth = 0;
    uint32_t ScissorHeight = 0;
    std::array<float, 4> ClearColor{};
    bool Overlay = false;
    // The target role decides both the pixel domain the pipeline samples and
    // the completion state it retires in: presentation scans out the packed
    // physical surface, an offscreen boundary materializes a surface-domain
    // image a native consumer samples.
    bool OffscreenTarget = false;
    // Keep the target outside the viewport (no clear): VR's right eye is scanned out into the
    // right half of a canvas whose left half already holds the left eye.
    bool LoadExisting = false;
    // VR's eye canvas: each eye's part scanned out under its own scissor (in place of the one above),
    // what lies between the parts left cleared.
    std::array<VkRect2D, 2> ScissorParts{};
    uint32_t ScissorPartCount = 0;
    // VR's eye canvas: the target already holds the clear colour everywhere outside the scissors and comes
    // in the presentable state its last frame left it in, so it is loaded, not cleared - on a tile-based
    // GPU a pass that draws little straight into the image then touches the scissors' pixels only.
    bool KeepTarget = false;
    // The same picture a second time in the same pass, at another place and size, cut to its own scissor (VR: a
    // dialogue page's larger copy under the HUD panel)
    bool Again = false;
    float AgainViewport[4] = {};   // x, y, width, height
    VkRect2D AgainScissor{};
};

class NriPicaScanoutPass final {
  public:
    NriPicaScanoutPass();
    ~NriPicaScanoutPass();
    NriPicaScanoutPass(const NriPicaScanoutPass&) = delete;
    NriPicaScanoutPass& operator=(const NriPicaScanoutPass&) = delete;

    bool Initialize(VkDevice device, NriInteropContext& interop);
    // Presentation target: the packed physical display surface.
    bool Configure(VkFormat targetFormat);
    // Offscreen target: the surface-domain image a native consumer samples. It
    // keeps its own pipeline so a boundary never disturbs scanout state.
    bool ConfigureOffscreen(VkFormat targetFormat);
    bool Execute(const NriPicaScanoutDesc& desc,
                 const EffectPassBarrierPlan& barrierPlan);
    void ResetTargets();
    void Shutdown();

    [[nodiscard]] bool Available() const;
    [[nodiscard]] bool PipelineOwnedByNri() const;
    [[nodiscard]] bool DescriptorsOwnedByNri() const;
    [[nodiscard]] const EffectPassBarrierExecution& LastBarrierExecution()
        const;
    [[nodiscard]] const std::string& UnavailableReason() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace Fast::Extension

#endif
