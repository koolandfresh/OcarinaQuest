#pragma once

// VR first person: what Link receives and the Gold Skulltula token's message.
// - Item gets: the model the game holds up over his head while the get-item text is up (Player_DrawGetItemImpl
//   0x4C47A8) is placed in front of the head instead, as Majora's Mask VR places its rewards, and kept in the eyes'
//   pictures (it is drawn with his own hidden model). Chests, gifts and pickups all draw it through that function.
//   The HUD panel, with the get-item text box, is placed with it from the same heading (Fast::Vr::SetItemGetPanel),
//   the box below the item.
// - Trade items: the item Link shows or holds out to someone (the same function, with the exchange item set) floats
//   just above the dominant hand (vr.cfg left_handed) and follows it, at a smaller size.
// - The spell in hand (Din's Fire, Farore's Wind, Nayru's Love chosen on the item wheel): its own crystal, the model the
//   game holds up as it is received, is held in the dominant hand and turns with it for as long as the trigger would cast
//   it. It is loaded into the place the game keeps for the one item it shows, between frames and only while the game uses
//   that place for nothing itself; the game is told to draw it from Link's last bone to the item's own draw in the same
//   frame, so that nothing else of the game's meets it.
// - A silver rupee (En_G_Switch 0x117) rises above the dominant hand as it is collected, as the other rupees do.
// - King Zora (En_Kz 0x164) takes Ruto's Letter from anyone turned to him, wherever they look: he asks to be on the top
//   screen, which the headset's view leaves him out of as it looks down. He is also kept running while he is out of view
//   (UpdateVrKingZora): left standing, he would miss the end of what he says and never set off.
// - The Gold Skulltula token (En_Si 0x19C): its message (0xB4, or 0xB5 by the game's own choice) closes by itself as
//   Navi's "it's hot" message (0x3040) does, by the same end code, and Link is not frozen while it shows.

#include "oot3d_native_a32_process.h"
#include "oot3d_native_a32_window_shared.h"

#include <cstdint>
#include <vector>

namespace Oot3dA32Window {

// Player_DrawGetItemImpl, at the block where the model's place is final: r5 play, r7 the player, s18 s20 s19 x y z
inline constexpr uint32_t kGetItemDrawPlace = 0x004C499CU;
// Its loop over the two models (a branch target): r7 the player, s20 the models' scale (0.175)
inline constexpr uint32_t kGetItemDrawModel = 0x004C4A6CU;
inline constexpr uint32_t kGetItemDrawPosed = 0x004C4CB4U;   // a model's whole matrix made (sp +0x60), about to be set
// En_Si's action as Link touches the token (actionFunc 0x3ADC80) and as it is brought to him by the boomerang or
// the hookshot (0x3AD218): r1 play at the entry; the returns of their Message_StartTextbox calls
inline constexpr uint32_t kEnSiTouch = 0x003ADC80U, kEnSiTouchTextReturn = 0x003ADDE8U;
inline constexpr uint32_t kEnSiBrought = 0x003AD218U, kEnSiBroughtTextReturn = 0x003AD2F4U;
// En_Si's wait for its message to close (0x3D0544, r1 play) and the block every path of it ends at (r4 the player)
inline constexpr uint32_t kEnSiWaitText = 0x003D0544U, kEnSiWaitTextEnd = 0x003D05C8U;

// The block-entry hooks to register: none outside VR
std::vector<uint32_t> VrItemGetHooks();
[[nodiscard]] bool IsVrItemGetHook(uint32_t pc);
void ApplyVrItemGetHook(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory);

// Each frame (game thread): the get-item models' renderers dropped once the get is over, and the token's message
// given its closing code while its text is loaded (memory reads and writes only)
void UpdateVrItemGet(oot3d::recomp::a32::MemoryBus &memory);

// The spell's crystal. Each frame, between the game's own: its file asked for as a spell is chosen
void UpdateVrSpellCrystal(Oot3dNativeGame::NativeA32Process &process);
// At Link's last bone: what is left of the frame before is taken back; then, in first person, the crystal is shown for
// this frame's draw of him, in `hand` (his hand bone's matrix, the world), and `renderers` given its models once it has them
void SettleVrSpellCrystal(oot3d::recomp::a32::MemoryBus &memory, uint32_t player);
void ShowVrSpellCrystal(oot3d::recomp::a32::MemoryBus &memory, uint32_t player, const float hand[12], uint64_t renderers[2]);
// A received item floats ahead, its text box with it
bool VrReceivedItemShown();
bool VrSpellCrystalHeld();   // it is shown this frame: his hand is closed on it

} // namespace Oot3dA32Window
