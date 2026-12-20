#pragma once

// The single-screen HUD's sheet of small pictures (texture name
// "oot3d/topscreen/3.0/ui_atlas", laid out on 512 x 256 units): the round
// bases under the item buttons, the D-pad cross, the button labels, the view
// icons, the Ocarina's page arrows and the pause pages' hints and legends.
//
// The sheet is composed when the game starts. A piece the game has a picture
// of is taken from the game's own files in the player's RomFS (its HUD atlas,
// its touch-screen atlas, its message button glyphs, its Ocarina page); a
// piece the game has no picture of is drawn here, from plain shapes and the
// menu's own font. Nothing of the sheet is stored in the repository or in a
// package. The HUD's code addresses the sheet by rectangles of the 512 x 256
// layout, so each piece is placed in the rectangle its draw reads.

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace Oot3dNativeGame {

// A decoded picture, straight-alpha RGBA rows from the top; empty when unavailable.
struct TopScreenUiSheetPicture {
  std::uint32_t Width = 0U;
  std::uint32_t Height = 0U;
  std::vector<std::uint8_t> Rgba8;
  [[nodiscard]] bool Valid() const noexcept {
    return Width != 0U && Height != 0U && Rgba8.size() == static_cast<std::size_t>(Width) * Height * 4U;
  }
};

// The game's atlases the sheet takes its pieces from.
struct TopScreenUiSheetSources {
  TopScreenUiSheetPicture Hud;          // menu/<language>/hud_all00.ctxb, 256 x 256
  TopScreenUiSheetPicture TouchParts;   // menu/<language>/menu_top_parts00.ctxb, 512 x 256
  TopScreenUiSheetPicture MessageParts; // message/parts.ctxb, 256 x 128
  TopScreenUiSheetPicture OcarinaParts; // menu/<language>/menu_okarina_parts00.ctxb, 512 x 256
};

struct TopScreenUiSheet {
  TopScreenUiSheetPicture Picture;
  // Pieces taken from the game's files and pieces drawn here.
  unsigned GamePieces = 0U;
  unsigned DrawnPieces = 0U;
  // The game atlases that were not available; their pieces stay empty.
  std::vector<std::string> Missing;
};

// Texels of the sheet per layout unit.
inline constexpr std::uint32_t kTopScreenUiSheetScale = 4U;

// A CTXB file's base level, decoded; false when the file is not a CTXB the decoder knows.
bool DecodeTopScreenUiSheetCtxb(std::span<const std::uint8_t> file, TopScreenUiSheetPicture *picture);

// Reads the four atlases from the RomFS image (path, offset and size as for DetectGameLanguages),
// trying each language folder of the menu in turn.
TopScreenUiSheetSources ReadTopScreenUiSheetSources(const std::filesystem::path &romfs, std::uint64_t offset,
                                                    std::uint64_t size, const std::vector<std::string> &languageFolders);

// Composes the sheet. Never throws; pieces whose atlas is missing are left transparent.
TopScreenUiSheet ComposeTopScreenUiSheet(const TopScreenUiSheetSources &sources);

} // namespace Oot3dNativeGame
