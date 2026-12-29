#pragma once

// VR's ocarina staff notes: the message box's staff shows its notes with the 3DS's buttons (L, R, Y, X, A). Where the
// game's sheet of message icons is drawn, their five cells are painted with the VR controller's inputs instead (the A
// button, the right stick pushed one way), so the game itself draws those, wherever it shows the staff. The rest of the
// sheet stays as it is, the game's own or a texture pack's.
//   /message/parts.ctxb: the sheet; /message/sprite.qsp: the cells (40-byte records, one a sprite model)

#include "oot3d_native_a32_romfs_overlay.h"

#include <cstdint>

namespace Oot3dNativeGame {

// Finds the sheet and the cells in a RomFS level-3 view (`read` serves bytes [offset, offset + size) of it) and has the
// texture runtime paint them (AzaharTexturePackRuntime::PaintPictures). False when they are not where they are expected.
bool PaintVrStaffNotes(const NativeA32RomFsOverlay::BaseReader &read, uint64_t viewSize);

// The staff's notes are painted: nothing is to be drawn over them.
bool VrStaffNotesPainted();

} // namespace Oot3dNativeGame
