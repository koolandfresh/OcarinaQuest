#pragma once

#include <cstdint>

namespace Fast::Renderer3ds {

// When the renderer's content caches give back device memory. A cached native
// texture or lighting LUT keyed by its guest content is released once no draw
// has sampled it for IdleFrames presentations; while the device-local heap is
// short of its budget, after PressureIdleFrames. A released entry is recreated
// from guest memory on its next use, so this changes residency, never content.
struct GpuMemoryResidencyPolicy {
    uint64_t IdleFrames = 600;
    uint64_t PressureIdleFrames = 30;
    // How often the budget is read and the caches are swept.
    uint64_t SweepIntervalFrames = 30;
    // Where the driver grants no budget (a standalone headset's reports none):
    // the cached textures' own bytes above which memory counts as short.
    // 0: no such limit.
#if defined(__ANDROID__)
    uint64_t UnbudgetedCacheBytes = 192ULL * 1024ULL * 1024ULL;
#else
    uint64_t UnbudgetedCacheBytes = 0U;
#endif
};

// The heap is short once its usage passes seven eighths of the budget the
// driver grants this process (VK_EXT_memory_budget). No budget: no pressure.
[[nodiscard]] constexpr bool DeviceLocalMemoryUnderPressure(uint64_t usage, uint64_t budget) noexcept {
    return budget != 0U && usage > budget - budget / 8U;
}

// The same without a budget: the cached textures' bytes against their limit.
[[nodiscard]] constexpr bool TextureCacheOverLimit(uint64_t cachedBytes, uint64_t limit) noexcept {
    return limit != 0U && cachedBytes > limit;
}

[[nodiscard]] constexpr bool GpuResourceIdle(uint64_t frame, uint64_t lastUsedFrame, bool pressure,
                                             const GpuMemoryResidencyPolicy& policy = {}) noexcept {
    const uint64_t idle = pressure ? policy.PressureIdleFrames : policy.IdleFrames;
    return frame > lastUsedFrame && frame - lastUsedFrame > idle;
}

} // namespace Fast::Renderer3ds
