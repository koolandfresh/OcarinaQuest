#pragma once

namespace Oot3dNativeGame::Menu { class MenuFontTextureProvider; }

// VR first person's two wheels, drawn and picked as the TimeSplitters 2 VR hand wheel: a ring of icons
// round the hand (no text), only what this Link can use (adult and child each have their own); reach
// a hand's width towards one and let go to take it.
//
// The item wheel (the dominant hand's grip, as Majora's Mask VR's SelectorState): Link's items and
// bottles, an inner ring of tools round the middle and an outer ring of spells and bottles (reached
// farther). Let go on an item and it is in hand: it goes on Item II, as Majora's Mask VR puts it on
// C-down (the Items page's own move, the game's swap), and the dominant trigger uses it. Let go on
// nothing: an empty hand. A tap of the grip (let go before the wheel opens): an item in hand put away.
// The sword is sheathed only when an item is chosen, never by a tap or a let go on nothing.
//
// The gear wheel (the left hand, Y held): swords, shields, tunics, boots, the Ocarina, the Lens of Truth
// and the trade item or mask, in one ring, and Navi (her call: greyed unless she has something to say).
// What is picked acts at once: equipment put on, the Ocarina taken out to play, the Lens used, a mask
// worn, a trade item taken out.
//
// Both grow out while held (vr.cfg wheel_hold) and open at full size; let go early, they shrink back.
// Items the area does not allow (the game's own rules) are greyed and cannot be picked.

#include <cstdint>
#include <optional>
#include <vector>

#include "oot3d_native_a32_window_shared.h"
#include "oot3d_ui/ui_contract_types.h"
#include "oot3d_ui/ui_primitives.h"
#include "oot3d_native_a32_input.h"

namespace Oot3dA32Window {

void InitVrAmmoGlyphs(const Oot3dNativeGame::Menu::MenuFontTextureProvider& provider);

struct VrWheelState {
    bool Open = false;    // the item wheel
    int Hover = -1;       // the item wheel's wedge the hand is on (-1: none)
    int Selected = -1;    // the item button in hand (0 X, 1 I, 2 II, 3 Y; -1: none): the wheel's picks are Item II
    // Chosen with the trigger held: it uses the item only after it has been let go (VrWheelTriggerLetGo)
    bool TriggerRearm = false;
    // Counted up each time an item has actually been given to the hand's slot (the wheel's pick put on Item II by
    // ApplyVrWheelPick; a test's choice of a slot): a hookshot or the boomerang is taken out on that, once
    // (oot3d_vr_combat.cpp VrItemTrigger) - never because it merely sits on the slot
    unsigned PickSerial = 0;
    uint8_t PickedItem = 0xFFU;   // ... and the item given (the save's inventory byte of the picked slot; 0xFE: the slot's own, a test)
};

// Once per host frame (game thread), from the hands, the grips and Y; `memory` for the save's items
void UpdateVrWheel(bool allowed, oot3d::recomp::a32::MemoryBus &memory);
// Once per host frame between the game's frames, after UpdateVrWheel: an item wheel pick put on Item
// II, a gear wheel pick done (the game's own equipment change or use of the item)
void ApplyVrWheelPick(Oot3dNativeGame::NativeA32Process &process);
VrWheelState VrWheel();
// Navi picked on the gear wheel (greyed there unless she has something to say): her View held a moment
bool VrWheelNaviCall();
// A wheel is shown (open, or the gear wheel growing or shrinking): the HUD image's wheel picture
bool VrWheelShown();
// How long a wheel takes to grow out or shrink back, after vr.cfg wheel_hold (seconds)
double VrWheelGrowSeconds();
// A tap of the dominant grip (let go before the item wheel opened): what is in hand put away, once
bool VrTakeGripTap();
// The hand emptied (B put its item away)
void ClearVrWheelSelection();
// A short squeeze of the wheel's grip with the bow out, let go on nothing: the arrows' change (once)
bool VrTakeWheelTap();
// The dominant trigger let go since the last choice (it may use the item again)
void VrWheelTriggerLetGo();
// The trigger counts again only once let go (a grip squeezed or let go: oot3d_vr_input.cpp)
void VrWheelTriggerRearm();
// The dominant trigger uses no item now: from a squeeze of the item wheel's grip, through the wheel and its pick, until
// the trigger has been let go; and for the first moment of a press (a whole-hand squeeze pulls the trigger a moment
// ahead of the grip). Any item chosen is only equipped; the next press uses it. Read from the latest controllers.
bool VrWheelHoldsTrigger();
// The item button a slot uses.
bool VrWheelSlotButton(int slot, ThreeDsRecomp::Input::Button *button);
// The shown wheel's picture for the HUD image's wheel region (a 240 x 240 canvas for the wheel quad's
// Fast::Vr::kWheelQuadMetres, N64UiCanvasMode::RegionShape): `icons` the pause screens' item-icon
// atlas, `opacity` the wedges' and the middle's background (vr.cfg wheel_opacity; icons stay solid)
std::vector<oot3d::ui::UiPrimitive> BuildVrWheelPresentation(const std::optional<oot3d::ui::UiTextureIdentity> &icons,
                                                             float opacity);

// The bow's arrows beside its hand (VrArrowPicker), for the same square of the HUD image, Fast::Vr::kArrowPickerMetres
// across: their icons in an arc round the hand, the ones on the bow larger in a gold ring, those without magic greyed.
struct VrArrowPickerState;
std::vector<oot3d::ui::UiPrimitive> BuildVrArrowPicker(const std::optional<oot3d::ui::UiTextureIdentity> &icons,
                                                       const VrArrowPickerState &arrows);

} // namespace Oot3dA32Window
