#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Oot3dNativeGame {

// Part of the cache key of a generated font: raise it whenever the generator's output changes.
inline constexpr std::uint32_t kFontUpscaleVersion = 1;

// Draws a sharper copy of a game font from the font itself.
//
// Input: a QBF1 font with 16 x 16 cells of 4-bit coverage. Output: the same font with cells of
// `cell` x `cell` pixels (a multiple of 16), the header, character directory and metrics copied
// unchanged, so text is laid out exactly as with the input. The result is empty and `error` is
// set if the input is not such a font.
//
// Each glyph is rebuilt as an outline of straight lines, sharp corners and smooth curves whose
// area inside every source pixel follows that pixel's coverage, then filled with exact-area
// anti-aliasing. The font's own horizontal lines (baseline, x-height, cap height) are found from
// all glyphs and each glyph is levelled on them. No data other than the input font is used.
std::vector<std::uint8_t> UpscaleQbfFont(std::span<const std::uint8_t> native, std::uint32_t cell = 64,
                                         std::string* error = nullptr);

} // namespace Oot3dNativeGame
