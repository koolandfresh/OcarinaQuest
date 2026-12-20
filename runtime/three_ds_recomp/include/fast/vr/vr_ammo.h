#pragma once

#include <array>
#include <cstdint>

namespace Fast::Vr {

// Coverage only. The title supplies the same outlined figures to the wheel and OpenXR.
// Cells 0..9 are digits, 10 is the capacity separator. The second row holds the ink.
struct AmmoAtlas {
    static constexpr int Cell = 32, Width = 11 * Cell, Height = 2 * Cell;
    static constexpr float InkHeight = 25.8F, Advance = 19.84F;
    std::array<std::uint8_t, Width * Height> alpha{};
};

void SetAimGlyphs(const AmmoAtlas& atlas);

} // namespace Fast::Vr
