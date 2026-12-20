#pragma once
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace Oot3dA32Window {

// Bg_Dy_Yoseizo's limb override in the EU build. Both the first reward
// and return visit use this callback. The separate fountain effect does not.
inline constexpr uint32_t kGreatFairyLimb = 0x0025DEA4U;
inline constexpr uint32_t kGreatFairyHead = 14;

template<class Bus>
bool ApplyGreatFairyGaze(Bus& memory, int scene, uint32_t actor, uint32_t matrix) {
    if ((scene != 59 && scene != 61) || !actor || !matrix) return false;
    uint16_t id, turn, pitch;
    uint32_t draw, scaleBits;
    if (!memory.Read16(actor, &id) || id != 0x0B ||
        !memory.Read32(actor + 0x140, &draw) || draw != 0x00289AEC ||
        !memory.Read32(actor + 0xD48, &scaleBits) ||
        !memory.Read16(actor + 0xBE, &turn) || !memory.Read16(actor + 0xD74, &pitch)) return false;

    // She grows to 0.035 and spins to yaw zero. Ease in at the end of
    // that turn, following the game's own downward look (clamped at 6000).
    const float scale = std::bit_cast<float>(scaleBits);
    if (!(scale > 0.034F && scale <= 0.036F) || !pitch || pitch > 6000) return false;
    const float facing = 1.0F - std::abs(int(int16_t(turn))) / 1800.0F;
    if (facing <= 0) return false;
    const float t = std::min(facing, (scale - 0.034F) * 1000.0F);
    const float angle = (8.0F * 0.01745329252F) * (pitch / 6000.0F) * t*t*(3.0F - 2.0F*t);
    const float c = std::cos(angle), s = std::sin(angle);

    // Match the pitch plane of 34E01C. The skeleton rebuilds this local
    // matrix for each draw. Leave the pivot, tracking state and torso alone.
    uint64_t rows[3], tilted[3];
    uint32_t fault = 0;
    for (unsigned i = 0; i < 3; ++i) {
        if (!memory.Read64(matrix + 16*i, &rows[i], &fault)) return false;
        const float x = std::bit_cast<float>(uint32_t(rows[i]));
        const float y = std::bit_cast<float>(uint32_t(rows[i] >> 32));
        if (!std::isfinite(x) || !std::isfinite(y)) return false;
        tilted[i] = std::bit_cast<uint32_t>(c*x + s*y) |
                    (uint64_t(std::bit_cast<uint32_t>(c*y - s*x)) << 32);
    }
    for (unsigned i = 0; i < 3; ++i) {
        if (memory.Write64(matrix + 16*i, tilted[i], &fault)) continue;
        while (i) { --i; memory.Write64(matrix + 16*i, rows[i], &fault); }
        return false;
    }
    return true;
}

} // namespace Oot3dA32Window
