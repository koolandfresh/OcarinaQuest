#pragma once

// VR's title lettering: the "3D" after "Ocarina of Time" reads "VR" on the title screen's logo and on the file
// select's two title strips (normal and Master Quest). Nothing of the game's art is held here: the "V" and "R" are
// outlines made by this code, drawn at start-up into the copy of each texture read from the player's own RomFS, where the
// "3D" was (same texture size and format; only the pixels round the "3D" change). A texture is repainted only when
// it is the one this was written against (its bytes' hash); another (a mod's) is left as it is.
//   /actor/zelda_mag.zar: Model/title_logo_jpeu.cmb and Model/title_logo_us.cmb, texture "title_all" (128x64)
//   /misc/eu/<language>/menu_title_logo.ctxb and menu_title_logo_ura.ctxb (256x32), the five EU languages
// All are RGBA4444 in the 3DS's 8x8 tiles.

#include "oot3d_native_a32_romfs_overlay.h"

#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Oot3dNativeGame {

enum class VrTitleLogoTexture { Title, Strip, StripMasterQuest };

// One texture (its RGBA4444 tiled bytes, the size above) repainted in place; false (unchanged) when the bytes are
// not the ones written against, or the "3D" is not where it should be.
bool RepaintVrTitleLogo(VrTitleLogoTexture which, std::span<uint8_t> texture);

struct VrTitleLogoStats {
    size_t Repainted = 0;   // Textures given the "VR"
    size_t Different = 0;   // Another texture there (left alone)
    size_t Missing = 0;     // No such file or texture
};

using VrRomFsPatches = std::vector<std::pair<uint64_t, std::vector<uint8_t>>>;

// A RomFS level-3 view (`read` serves bytes [offset, offset + size) of it): the patches (view offset, new bytes; in
// place, the files keep their sizes) that repaint the textures above, appended to `patches`.
void CollectVrTitleLogoPatches(const NativeA32RomFsOverlay::BaseReader &read, uint64_t viewSize,
                               VrRomFsPatches &patches, VrTitleLogoStats *stats);

} // namespace Oot3dNativeGame
