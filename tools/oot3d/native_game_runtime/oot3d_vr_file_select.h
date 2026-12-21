#pragma once

#include <filesystem>

// The VR file select: a panel in the pause panel's stone drawn over the game's own file select, on the cinema
// screen. The game's file-select state machine stays in charge of everything; the panel is a skin over it.
//  - Reading: each frame the file select's owner (0x00504FA0), the slots' validity words and buffers, the name
//    entry's and the version choice's owners and the save's busy byte are read; the screen shown follows the
//    game's state.
//  - Driving: a choice on the panel is given to the game as the input a 3DS player would give: a touch on the
//    control's own lower-screen rectangle, or A/B, one input at a time, each waiting for the game's state to move.
//    The game then does every save itself (copy, erase, start) in its own code; nothing here writes a slot, a
//    validity word or a save file.
// While the panel is up the game's lower-screen interface is not replayed on the upper picture (Reframed's
// finish pass), so only the panel's stones show where the game's board was; the logo, the pedestal Link and the
// caption stay the game's.
// Tests: TRIAEVUM_VR_FILESELECT_TRACE logs every change of the game's file-select state;
// TRIAEVUM_VR_TEST_FILESELECT="<screen>+<frames>:<x>,<y>;..." points at canvas x, y on that screen (files,
// actions, copy, confirm, result) <frames> after it came up, for 8 frames, pressed for the last 4
// ("<screen>+<frames>:B" presses B, "<screen>+<frames>:<x>,<y>:h" only points, for 90 frames). Each entry is used once, in
// order per screen; an entry begun on one visit of its screen ends with it. TRIAEVUM_VR_FILESELECT_GAME
// keeps the game's own screens (no panel).

#include <cstdint>
#include <vector>

#include "oot3d_native_a32_input.h"
#include "oot3d_native_a32_window_shared.h"
#include "oot3d_vr_pause.h"
#include "oot3d_ui/ui_contract_types.h"
#include "oot3d_ui/ui_primitives.h"

namespace Oot3dA32Window {

// EUR system data load and Master Quest availability query.
inline constexpr uint32_t kVrSystemDataLoad = 0x0042231CU;
inline constexpr uint32_t kVrQuestAvailable = 0x003487ECU;
void ApplyVrQuestAvailability(uint32_t pc, uint32_t owner, uint32_t caller,
                              oot3d::recomp::a32::MemoryBus &memory);

// Once per host frame, before the controllers are applied: the game's state read, the screen chosen. `vrActive`
// and `cinema`: VR is running and the title or file select is on the flat cinema screen; `blocked`: something
// else owns the view (the start-up preparation screen, the pause panel).
void UpdateVrFileSelect(oot3d::recomp::a32::MemoryBus &memory, bool vrActive, bool cinema, bool blocked);
// The play time of each file (its own small file in the save directory, never in the game's save): the directory,
// once at start
void SetVrPlayTimeDirectory(const std::filesystem::path &directory);
// The panel is up: the controllers are its (the menu input), the game gets only the driver's input
bool VrFileSelectShown();
bool VrFileFadeWaiting();
// The version choice's cards on the panel (its phases 3..8 while the panel is up)
bool VrVersionChoiceShown();
// The game's lower-screen interface is not replayed on the upper picture (the panel covers its place)
bool VrFileSelectHidesBoard();
// A copy, an erase or a new file is being written by the game: nothing may close the panel meanwhile
bool VrFileSelectWriting();
// The file select is up (the panel or the game's own screens): Options there are the panel's own (the pause
// panel's Settings page on its own, OpenVrOptionsPanel), never the VR menu's floating panel
bool VrFileSelectOwnsOptions();
// The panel's Options button chosen since the last call
bool TakeVrFileSelectOptions();
// A confirmed, idle file-list exit uses the host's normal settings flush and shutdown.
bool TakeVrFileSelectQuit();
// The panel's controls, as the pause panel's (canvas units, `canvasWidth` x 240)
void UpdateVrFileSelectPanel(const VrPauseInput &input, float canvasWidth);
// At the input site, after the player's own input was gathered: while the panel is up the game gets only the
// driver's input (a touch, A or B)
void DriveVrFileSelect(Oot3dNativeGame::NativeA32InputFrame &frame, oot3d::recomp::a32::MemoryBus &memory);
// The panel's picture on a canvas `canvasWidth` x 240 (N64UiCanvasMode::RegionShape)
std::vector<oot3d::ui::UiPrimitive> BuildVrFileSelectPresentation(float canvasWidth);

} // namespace Oot3dA32Window
