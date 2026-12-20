#pragma once

#include <atomic>

// VR foveation's on/off state without Vulkan (pica_vrs.h has the rest): the PICA fragment shader
// generator reads it to choose texture levels per pixel in coarse fragments.
namespace Fast::Renderer3ds::PicaVrs {

// VR foveation (data/config/vr.cfg foveation 1..3; off by default): a rate
// attachment on each eye's scene (dynamic rendering only), the eye's centre full rate and its
// edges coarser. Set once at device creation: true when the device enabled
// attachmentFragmentShadingRate (every PICA pipeline the renderer creates then carries
// VK_PIPELINE_CREATE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR). The eye scopes with the
// attachment are begun outside NRI (its pipelines have no such flag), so their draws take the
// renderer's own Vulkan pipelines.
inline std::atomic<bool> gFoveation{false};

inline bool Foveation() noexcept { return gFoveation.load(std::memory_order_relaxed); }

} // namespace Fast::Renderer3ds::PicaVrs
