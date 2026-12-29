#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Oot3dNativeGame {

// Part of the cache key of a generated font: raise it whenever the output of DrawQbfFont changes.
inline constexpr std::uint32_t kFontDrawnVersion = 2;

// Draws a sharper copy of a game font with even strokes, square ends and level lines.
//
// Input and output are those of UpscaleQbfFont: a QBF1 font with 16 x 16 cells, returned with
// cells of `cell` x `cell` pixels and its header, character directory and metrics unchanged.
//
// The letters, figures and common marks are drawn from stroke descriptions held in the source
// file. The input font gives everything that decides how a line of text looks and is spaced: the
// weight of the strokes, the heights of the capitals, small letters and tails, and the left and
// right edge of every glyph, found by fitting the strokes to its coverage. A glyph without a
// description, or one the strokes do not fit, is taken from UpscaleQbfFont.
//
// `drawn`, if given, receives the number of glyphs drawn from strokes.
std::vector<std::uint8_t> DrawQbfFont(std::span<const std::uint8_t> native, std::uint32_t cell = 64,
                                      std::string* error = nullptr, std::uint32_t* drawn = nullptr);

} // namespace Oot3dNativeGame
