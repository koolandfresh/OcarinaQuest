#pragma once
#include <cstdint>

namespace Oot3dA32Window {

// EU particle dispatcher. The defeat animation calls 365D20 from 139300
// once per droplet. 3356D4 copies both colours into its local spawn data.
inline constexpr uint32_t kVrParticleSpawn = 0x00342C10U;

template<class State, class Bus>
bool ApplyGanondorfBlood(const State& state, Bus& memory, bool red) {
    const auto sp = state.r[13];
    if (!red || state.r[14] != 0x0033578CU || state.r[4] != 0x00514F78U ||
        state.r[5] != 0x00514F7CU || !sp || sp > 0xFFFFFF58U || state.r[3] != sp + 4U) return false;

    // 0x70 bytes of spawn-wrapper frame, then the previous frame's saved LR.
    uint32_t caller = 0, fault = 0;
    uint64_t colours = 0;
    if (!memory.Read32(sp + 0x70U + 0x34U, &caller) || caller != 0x00139304U ||
        !memory.Read64(sp + 0x28U, &colours, &fault) || colours != 0xFF007800FF007800ULL) return false;
    // Only the ephemeral RGBA pair. Preserve opacity, intensity and the shared palette.
    return memory.Write64(sp + 0x28U, 0xFF000078FF000078ULL, &fault);
}

} // namespace Oot3dA32Window
