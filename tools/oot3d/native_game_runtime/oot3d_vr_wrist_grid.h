#pragma once

// VR's wrist item grid: the wrist screen's ITEMS tab (touched with the right controller's tip)
// opens this instead of the game's Items page, which is its pause menu. The grid is drawn by the
// VR layer from the save (the game's own age-specific 6x4 layout and its item icons) while the
// game keeps running: pick an item, then tap where it goes, or drag it there. The layout's last
// column is the item buttons (I, X, Y, II, top to bottom, as the bottom screen has them): an item
// put there is on that button (the item wheel's slot), as on the game's Items page.
// Back returns to the bottom screen. START's pause menu is unchanged.

#include <cstdint>
#include <optional>
#include <vector>

#include "oot3d_native_a32_window_shared.h"
#include "oot3d_ui/ui_primitives.h"

namespace Oot3dA32Window {

// The grid's canvas: 320 x 240 (N64UiCanvasMode::RegionShape in a 4:3 region of the HUD image)
inline constexpr float kVrWristGridWidth = 320.0F, kVrWristGridHeight = 240.0F;

bool VrWristGridOpen();
void SetVrWristGridOpen(bool open);
// The fingertip on the grid (canvas units) this input frame, touching or not (game thread)
void VrWristGridTouch(bool contact, float x, float y);
// Once per host frame (game thread): reads the save's items
void UpdateVrWristGrid(oot3d::recomp::a32::MemoryBus &memory);
// Once per host frame between the game's frames: a move made by touch, by the game's own swap
void ApplyVrWristGridMove(Oot3dNativeGame::NativeA32Process &process);
// An inventory slot's item put on an item button (`saveButton`: the save's 1 Y, 2 X, 3 I, 4 II) as the
// Items page does it: its cell in this age's layout changes places with the button's cell, by the
// game's own swap (which refreshes the buttons and their icons). The item wheel's pick (between the
// game's frames). False when that slot is not in this age's layout (or not this age's).
bool VrPutInventorySlotOnButton(Oot3dNativeGame::NativeA32Process &process, uint8_t inventorySlot, int saveButton);
// The grid's picture: `icons` and `digits` are the pause screens' item-icon and number atlases
std::vector<oot3d::ui::UiPrimitive> BuildVrWristGridPresentation(
    const std::optional<oot3d::ui::UiTextureIdentity> &icons,
    const std::optional<oot3d::ui::UiTextureIdentity> &digits);

// The wrist panel (Fast::Vr::HudWristRegion, canvas 240 x 240): the HUD's hearts, magic, rupees, small keys
// and A (from the gameplay HUD's primitives, `hud`) and the Ocarina's button (`ocarina` the item
// owned, 0 for none); its touches (canvas units, game thread); the Ocarina's use asked for by its
// button (the frame loop calls Player_UseItem with it between guest frames)
// Where the TopScreen HUD has its pieces: its scale and margins (the hearts scale about the top-left
// corner) and the A group's centre on the 400 x 240 canvas (ResolveTopScreenActionGroup)
struct VrWristHudPlacement {
  float HudScale = 0.7F;
  float MarginX = 4.0F, MarginY = 1.0F;
  float ActionX = 317.6F, ActionY = 17.8F;
  float Opacity = 1.0F;   // vr.cfg wrist_opacity
};
std::vector<oot3d::ui::UiPrimitive> BuildVrWristHudPresentation(const std::vector<oot3d::ui::UiPrimitive> &hud,
                                                                 const std::optional<oot3d::ui::UiTextureIdentity> &icons,
                                                                 uint8_t ocarina, const VrWristHudPlacement &placement);
void VrWristHudTouch(bool contact, float x, float y);
bool VrTakeWristUseItem(uint8_t *item);

} // namespace Oot3dA32Window
