#pragma once

// VR first person: what people say, in a bubble in the room by whoever says it (fast/vr/vr_dialogue.h).
// The game lays the page out, types it and draws it as ever - its letters, colours, buttons, choices - but without its
// box (a sign keeps its wooden boards, fitted to its words), and with the mark that waits for A brought to the bubble's lower edge. Where the page is on the top screen goes
// with the picture it is drawn in; who speaks is the actor the game's message manager was given, read every frame.
// The game's own box stays for a received item's text (held ahead with the item), for the Ocarina's staff, in the
// cinema, and for everything where the player prefers it (dialogue_position = head).

#include "oot3d_native_a32_process.h"

#include <array>
#include <cstdint>
#include <optional>

namespace Oot3dA32Window {

// Each frame, between the game's own: whether the bubble is to be used, and who speaks
void UpdateVrDialogue(Oot3dNativeGame::NativeA32Process &process);

// The page the message window draws now, on the top screen: the bubble (x, y, width, height), then the part of the
// picture that belongs to it. Nothing: no page, or the game's own box.
[[nodiscard]] std::optional<std::array<float, 8>> ReadVrDialoguePage(oot3d::recomp::a32::MemoryBus &memory);

// The part of the top screen the game's own message box takes now, where no page is for the bubble: x, y, width, height
[[nodiscard]] std::optional<std::array<float, 4>> ReadVrMessageBox(oot3d::recomp::a32::MemoryBus &memory);

// What there is to say about that page, as last read (Fast::Vr::DialoguePage)
struct VrDialogueState {
    uint32_t Number = 0U;     // Another number: another page
    bool Wood = false;        // A sign's, on the game's wooden boards
    bool Turning = false;     // Done with: the next one, or the window's end, is on its way
    bool Closing = false;     // ... the window's end
    bool Opening = false;     // No page yet, but one for the bubble will follow
};
[[nodiscard]] VrDialogueState ReadVrDialogueState();

// Around the message window's draw of its entries (r0 the window at the start)
void BeginVrDialogueDraw(oot3d::recomp::a32::MemoryBus &memory, uint32_t window);
void EndVrDialogueDraw(oot3d::recomp::a32::MemoryBus &memory);

} // namespace Oot3dA32Window
