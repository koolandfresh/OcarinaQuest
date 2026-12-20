#pragma once

// A map of one frame's render passes, for checking what a tile-based GPU is asked to load, clear and store.
// TRIAEVUM_VR_PASS_MAP=<n>: every n-th frame (300 when the value is 1) each pass the renderer begins is
// printed in order: its target, size, and the load and store operation of its colour and depth. Off by default.

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace Fast::PassMap {

enum class Op : uint8_t { None, Load, Clear, DontCare, Store };

inline uint32_t Period() noexcept {
    static const uint32_t period = [] {
        const char* value = std::getenv("TRIAEVUM_VR_PASS_MAP");
        if (value == nullptr) return 0U;
        const unsigned long parsed = std::strtoul(value, nullptr, 10);
        return parsed <= 1UL ? (parsed == 1UL ? 300U : 0U) : static_cast<uint32_t>(parsed);
    }();
    return period;
}

inline std::atomic<bool> gFrameMapped{false};
inline std::atomic<uint32_t> gOrder{0U};
inline std::atomic<uint64_t> gFrame{0U};

// The renderer's frame start
inline void BeginFrame(uint64_t frame) noexcept {
    const uint32_t period = Period();
    if (period == 0U) return;
    const bool mapped = frame % period == 0U;
    gFrameMapped.store(mapped, std::memory_order_relaxed);
    gFrame.store(frame, std::memory_order_relaxed);
    gOrder.store(0U, std::memory_order_relaxed);
}

inline bool Mapped() noexcept { return gFrameMapped.load(std::memory_order_relaxed); }

inline const char* Name(Op op) noexcept {
    switch (op) {
        case Op::Load: return "LOAD";
        case Op::Clear: return "CLEAR";
        case Op::DontCare: return "DONT_CARE";
        case Op::Store: return "STORE";
        default: return "-";
    }
}

// A pass begun: what it is, its attachments' size and the area it covers, and the operations
inline void Pass(const char* what, uint32_t width, uint32_t height, uint32_t areaWidth, uint32_t areaHeight,
                 Op colorLoad, Op colorStore, Op depthLoad, Op depthStore, uint32_t samples = 1U) noexcept {
    if (!Mapped()) return;
    std::fprintf(stderr, "[pass-map] frame %llu #%u %s %ux%u area %ux%u samples %u colour %s/%s depth %s/%s\n",
                 static_cast<unsigned long long>(gFrame.load(std::memory_order_relaxed)),
                 gOrder.fetch_add(1U, std::memory_order_relaxed), what, width, height, areaWidth, areaHeight, samples,
                 Name(colorLoad), Name(colorStore), Name(depthLoad), Name(depthStore));
}

// Something else worth seeing between the passes: a transfer clear, a clear inside a pass, a copy
inline void Event(const char* what, uint32_t width = 0U, uint32_t height = 0U) noexcept {
    if (!Mapped()) return;
    std::fprintf(stderr, "[pass-map] frame %llu    %s %ux%u\n",
                 static_cast<unsigned long long>(gFrame.load(std::memory_order_relaxed)), what, width, height);
}

} // namespace Fast::PassMap
