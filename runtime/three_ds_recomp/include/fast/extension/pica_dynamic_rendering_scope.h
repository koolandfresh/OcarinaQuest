#pragma once

#ifdef ENABLE_OOT3D_VULKAN

#include "fast/extension/pica_attachment_contract.h"

#include <vulkan/vulkan.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace Fast::Extension {

class NriInteropContext;

struct PicaDynamicRenderingTarget {
    std::array<VkImageView, kPicaColorAttachmentCount> Colors{};
    std::array<VkImageView, kPicaColorAttachmentCount> Resolves{};
    VkImageView Depth = VK_NULL_HANDLE;
    VkImageView DepthResolve = VK_NULL_HANDLE;
    std::array<VkImage, kPicaColorAttachmentCount> ColorImages{};
    std::array<VkImage, kPicaColorAttachmentCount> ResolveImages{};
    VkImage DepthImage = VK_NULL_HANDLE;
    VkImage DepthResolveImage = VK_NULL_HANDLE;
    std::array<VkFormat, kPicaColorAttachmentCount> ColorFormats{};
    VkFormat DepthFormat = VK_FORMAT_UNDEFINED;
    uint32_t ColorAttachmentCount =
        static_cast<uint32_t>(kPicaColorAttachmentCount);
    uint32_t Width = 0;
    uint32_t Height = 0;
    // The render area from the corner (0: the whole width / height): the VR eyes' atlas at a dynamic
    // resolution below the whole uses only its first part (TRIAEVUM_VR_ATLAS_AREA)
    uint32_t AreaWidth = 0;
    uint32_t AreaHeight = 0;
    VkSampleCountFlagBits Samples = VK_SAMPLE_COUNT_1_BIT;
    // VR foveation (pica_vrs.h): a fragment shading rate attachment (FRAGMENT_SHADING_RATE_
    // ATTACHMENT_OPTIMAL_KHR) and its texel size; the scope is then begun outside NRI
    VkImageView ShadingRateView = VK_NULL_HANDLE;
    // Begun by the renderer itself, never NRI (single-pass stereo's atlas: its draws are recorded once
    // per eye by the renderer's own path)
    bool RendererOwned = false;
    VkExtent2D ShadingRateTexel{0U, 0U};
    // A full fill as the scope begins, as its load operations: the colour (and every bound
    // guide) and/or the depth start cleared to these values instead of loaded - a tiler then
    // never reads their old contents back (both eyes' colour and depth: ~74 MB a picture).
    bool ClearColors = false;
    std::array<VkClearColorValue, kPicaColorAttachmentCount> ColorClears{};
    bool ClearDepth = false;
    VkClearDepthStencilValue DepthClear{};
};

// A guide attachment the layout leaves unbound has no view and
// VK_FORMAT_UNDEFINED: its writes are discarded. The scene colour is bound.
[[nodiscard]] inline bool PicaDynamicRenderingBinds(
    const PicaDynamicRenderingTarget& target, size_t index) {
    return index == 0U || target.Colors[index] != VK_NULL_HANDLE ||
           target.ColorFormats[index] != VK_FORMAT_UNDEFINED;
}

[[nodiscard]] inline bool ValidatePicaDynamicRenderingTarget(
    const PicaDynamicRenderingTarget& target,
    VkResolveModeFlagBits depthResolveMode) {
    if (target.Width == 0U || target.Height == 0U ||
        target.Depth == VK_NULL_HANDLE)
        return false;
    if (target.ColorAttachmentCount == 0U ||
        target.ColorAttachmentCount > kPicaColorAttachmentCount)
        return false;
    for (size_t index = 0; index < target.ColorAttachmentCount; ++index)
        if (PicaDynamicRenderingBinds(target, index) && target.Colors[index] == VK_NULL_HANDLE) return false;
    if (target.Samples == VK_SAMPLE_COUNT_1_BIT)
        return true;
    for (size_t index = 0; index < target.ColorAttachmentCount; ++index)
        if (PicaDynamicRenderingBinds(target, index) && target.Resolves[index] == VK_NULL_HANDLE) return false;
    return target.DepthResolve != VK_NULL_HANDLE &&
           depthResolveMode != VK_RESOLVE_MODE_NONE;
}

[[nodiscard]] inline bool ValidatePicaNriRenderingTarget(
    const PicaDynamicRenderingTarget& target,
    VkResolveModeFlagBits depthResolveMode) {
    if (!ValidatePicaDynamicRenderingTarget(target, depthResolveMode) ||
        target.DepthImage == VK_NULL_HANDLE ||
        target.DepthFormat == VK_FORMAT_UNDEFINED)
        return false;
    for (size_t index = 0; index < target.ColorAttachmentCount; ++index)
        if (PicaDynamicRenderingBinds(target, index) &&
            (target.ColorImages[index] == VK_NULL_HANDLE ||
             target.ColorFormats[index] == VK_FORMAT_UNDEFINED))
            return false;
    if (target.Samples == VK_SAMPLE_COUNT_1_BIT)
        return true;
    for (size_t index = 0; index < target.ColorAttachmentCount; ++index)
        if (PicaDynamicRenderingBinds(target, index) && target.ResolveImages[index] == VK_NULL_HANDLE)
            return false;
    return target.DepthResolveImage != VK_NULL_HANDLE;
}

class PicaDynamicRenderingScope final {
  public:
    PicaDynamicRenderingScope();
    ~PicaDynamicRenderingScope();
    PicaDynamicRenderingScope(const PicaDynamicRenderingScope&) = delete;
    PicaDynamicRenderingScope& operator=(
        const PicaDynamicRenderingScope&) = delete;

    bool Initialize(VkDevice device, NriInteropContext* interop,
                    VkFormat depthFormat,
                    VkResolveModeFlagBits depthResolveMode,
                    bool dynamicRenderingEnabled);
    bool Begin(uint32_t frameIndex, VkCommandBuffer command,
               const PicaDynamicRenderingTarget& target);
    void End(uint32_t frameIndex, VkCommandBuffer command);
    void Shutdown();

    [[nodiscard]] bool Available() const;
    [[nodiscard]] bool Active() const;
    [[nodiscard]] bool ActiveOwnedByNri() const;
    [[nodiscard]] uint32_t LastNriGlobalBarrierCount() const;
    [[nodiscard]] const std::string& UnavailableReason() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace Fast::Extension

#endif
