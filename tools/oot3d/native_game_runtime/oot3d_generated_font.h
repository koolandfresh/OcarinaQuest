#pragma once

// The dialogue font in a sharper form, made from the game's own font.
//
// The game's Latin font (rom:/message/<region>/ltn16.qbf) has 16 x 16 cells. When the game
// starts, a copy with 64 x 64 cells is drawn from it (oot3d_native_font_upscale.h) and handed to
// the HD font runtime, which shows it wherever the game draws text with that font. Nothing of the
// font is stored in the repository or in a package: the drawn copy exists only on the player's
// machine, in the cache directory, under a name made of the source font's hash and the generator's
// version.
//
// A player's own font: a file named ltn16.qbf in the fonts directory of the game's data folder,
// in the game's font format with 64 x 64 cells and the same characters and metrics as the game's
// font (a redraw of it), is shown in place of the drawn copy. A file that does not fit is named in
// the log and the drawn copy is shown instead.

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace Oot3dNativeGame {

// Each font found in the RomFS image paired with its drawn copy (first: the game's font, second:
// the drawn one). A drawn copy is taken from `cacheDirectory` when the file there is a valid font
// for the same source, and is otherwise drawn and written there; an empty `cacheDirectory` means
// no cache. A font that cannot be read or drawn is left out, and the game then shows its own.
// `log` receives one line per font saying what was done.
std::vector<std::pair<std::vector<std::uint8_t>, std::vector<std::uint8_t>>>
PrepareGeneratedFonts(const std::filesystem::path& romfs, std::uint64_t offset, std::uint64_t size,
                      const std::filesystem::path& cacheDirectory, std::vector<std::string>* log,
                      const std::filesystem::path& playerFontDirectory = {});

} // namespace Oot3dNativeGame
