#pragma once

// The VR pause panel, in place of the
// 3DS pause pages, which the two hand wheels make unnecessary (items and gear are chosen there). The
// Menu button opens it on the HUD panel, fixed in the room, the game held; either hand points with
// its laser. Tabs:
//  - Game: where Link is and how he is (hearts, magic, rupees, Skulltulas, the place's keys), whether a save was
//    made this session, and Continue, Save, Recentre view, Quit to title (which asks first)
//  - Map: Hyrule's map (the 3DS page's picture, its clouds and points) beside the list of its places visited and,
//    in a dungeon, the dungeon's floors drawn from the game's own map tables and pictures (the places with keys
//    but no floors in those tables: Hyrule's map and their keys). The 3DS pause pages are never shown or used.
//  - Quest Status: medallions, spiritual stones, the Stone of Agony, the Gerudo Card, tokens and heart pieces in
//    one box, equipment, upgrades, songs - every one the game's own 3DS icon, pointed at for its name and
//    description; a song chosen plays, its notes shown as they sound
//  - Items: the game's 24 slots to look at, and how each item is used by hand
//  - Settings: every VR setting, in six categories, with what each does (the VR menu's own rows)
//  - How to play: eight topics of the hands' controls
// Drawn as the wheel is: UiPrimitives on a 240-unit-high canvas, the icons from the pause screens'
// item atlas, text in the VR menu's fonts.

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "oot3d_native_a32_window_shared.h"
#include "oot3d_native_audio_dsp.h"
#include "oot3d_ui/ui_contract_types.h"
#include "oot3d_ui/ui_primitives.h"

namespace Oot3dNativeGame::Menu {
class Model;
}
namespace Oot3dNativeGame {
struct GameInstrument;
struct PreparationView;
}

namespace Oot3dA32Window {

// What the panel asks the window host to do (once)
enum class VrPauseAction : uint8_t {
    None, Save, Continue, QuitToTitle, OpenVrMenu,
    // The Boss Challenge's (oot3d_boss_challenge memory): fight the chosen boss (VrBossChoice), back to Link's
    // House, mid-fight try the same fight again or quit it to the boss list
    BossBattle, BossBack, BossTryAgain, BossQuit,
    // The game over's question answered on the panel (VrPanelMode::GameOver): the game's own choice - its first or
    // second button
    GameOverYes, GameOverNo, ReturnAsChild,
    // The randomizer: Link carries the next of the trade items that he owns (NextVrTradeItem)
    NextTradeItem
};
void NextVrTradeItem(oot3d::recomp::a32::MemoryBus &memory);

// The panel's modes: the pause, and the Boss Challenge's three (choose a boss - its menu at Link's bed; the Menu
// button during a replayed fight; the fight's result) in place of the 3DS screens
enum class VrPanelMode : uint8_t { Pause, BossSelect, BossFight, BossResult, GameOver };
struct VrBossChallenge {
    bool Available[9] = {};   // 0..7 the bosses in the challenge's order, 8 the Gauntlet
    uint32_t Clears[9] = {}, Best[9] = {};   // Times in game frames, 30 a second
    int Entry = -1;           // The fight's (or the one to show first)
    uint32_t Time = 0;        // The fight's time (BossFight: so far; BossResult: its end)
    bool Cleared = false, NewRecord = false;
    uint32_t BestBefore = 0;
};
void OpenVrBossPanel(VrPanelMode mode, const VrBossChallenge &boss);
VrPanelMode VrPauseMode();
int VrBossChoice();
// The game over (Link has died), in place of its 3DS page: the panel shows the game's own question as the game asks
// it - "GAME OVER" while it comes up, then save?, then continue? - and its answers are given to the game as its own
// choice (VrPauseAction::GameOverYes / No). The game is not held. The window host reads the game's state and calls this
// each frame while the game over runs; CloseVrPause when it is over.
enum class VrGameOverQuestion : uint8_t { None, Save, Saving, Continue };
void ShowVrGameOverPanel(VrGameOverQuestion question);
// The Boss Challenge's menu while the panel is not up on it (its fades in and out, the loads, between the
// Gauntlet's fights): the game's own 3DS list would show there - the panel's stone and title cover it instead, not
// pointed at, the game running. Set by the window host each frame.
void SetVrBossCover(bool cover);
bool VrBossCoverShown();

// Its controls, from ApplyVrControllers' menu input: the pointer on the panel in canvas units
struct VrPauseInput {
    bool PointerPresent = false;
    float X = 0.0F, Y = 0.0F;
    bool Pressed = false;   // The trigger or A held
    bool Back = false, TabPrevious = false, TabNext = false, Left = false, Right = false;
    int PointerHand = 1;
    float Scroll = 0.0F;    // The right stick's notches this frame (+ up): the VR settings' rows
};
// Options' "All VR settings": the VR menu's own pages and rows (the in-game menu's model, read and written through
// its rows' callbacks) on a page of the panel, in its stone, in place of the menu's own panel. The window host gives
// the model each frame.
void SetVrPauseSettingsMenu(Oot3dNativeGame::Menu::Model *model);
// Settings' "Restart to apply" (shown while changes wait for a restart): closes the game and starts it again, where
// the host can (after the panel has asked); false with a reason when it could not. Unset: no such button.
void SetVrPauseRestart(std::function<bool(std::string *error)> restart);
// Settings' Developer page is not in the menu until it is asked for: the grip pressed ten times with the pointer on
// the rail's Graphics stone. The host adds the page to the model then. Unset: nothing to ask for.
void SetVrPauseDeveloperUnlock(std::function<void()> unlock);
// That page shown (the panel open): both stick clicks in play
void ShowVrPauseSettings();
bool VrPauseSettingsShown();
// Options on their own (the file select's Options button and stick clicks): the panel opened outside play on the
// Settings page alone, with its name in place of the tabs and Done; B or Done closes it (VrPauseAction::Continue).
// False without the settings menu.
bool OpenVrOptionsPanel();
bool VrOptionsPanelOpen();

// The panel's sounds (the 3DS pause's own, played by the window host), queued as they happen
enum class VrPauseSound : uint8_t { Open, Close, PageLeft, PageRight, Cursor, Select, Back, SaveDone, Error };
std::vector<VrPauseSound> TakeVrPauseSounds();
// The game's sound id for each (its own NA_SE_SY_* names: WIN_OPEN, WIN_CLOSE, WIN_SCROLL_LEFT/RIGHT, CURSOR,
// DECIDE, CANCEL, PIECE_OF_HEART - the save's chime - and ERROR)
uint32_t VrPauseSoundId(VrPauseSound sound);
// The sounds decoded from the game's own sound archive at start (the host plays them while the game is
// held: its own audio does not run then), and each resampled for the output (stereo PCM16 at `rate`)
void SetVrPauseSoundPcm(uint32_t id, uint32_t rate, uint16_t channels, std::vector<int16_t> samples);
const std::vector<int16_t> *VrPauseSoundForOutput(uint32_t id, uint32_t rate);
inline const std::vector<uint32_t> &VrPauseSoundIds() {
    static const std::vector<uint32_t> ids{0x01000485U, 0x01000486U, 0x010004AAU, 0x010004ABU, 0x0100048EU,
                                           0x0100048DU, 0x0100048FU, 0x010004A8U, 0x0100048BU};
    return ids;
}
// Quest Status's song demo (a song chosen plays, its notes shown as they sound) plays the instrument of the
// game's Ocarina note NA_SE_OC_OCARINA, read at start (ReadOot3dSoundInstrument with VAR7 = 0, the Ocarina) and
// handed over with SetVrPauseOcarina, with the game's effect bus A reverb (empty: the demo is dry). Without the
// instrument the demo shows its notes silently.
inline constexpr uint32_t kVrPauseOcarinaNote = 0x010004E0U;
void SetVrPauseOcarina(Oot3dNativeGame::GameInstrument instrument,
                       std::optional<Oot3dNativeGame::NativeAudioReverbEffect> reverb);
// The demo's whole sound, stereo PCM16 at `rate`, while one plays (nullptr: none). `serial` changes with
// every start and stop: the window host plays it as a voice of its own, mixed with the panel's own sounds - which
// it never cuts off or holds up - and drops that voice when the serial changes.
const std::vector<int16_t> *VrPauseSongDemoPcm(uint32_t rate, uint64_t *serial);
// The game's own messages (ReadOot3dMessages: 0x700-0x77F, 0x9AD-0x9B9), read once at start
void SetVrPauseMessages(std::map<uint32_t, std::string> messages);
// The game in play (the play state running: no title, file select or transition), so the Menu button
// opens the panel
void SetVrPauseAvailable(bool available);
bool VrPauseAvailable();
// In play at all (the play state, the save's game mode 0 - running or not): the Menu button never reaches
// the game as START there, so the 3DS pause pages never open (outside play, the title's and the file
// select's START)
void SetVrInPlay(bool inPlay);
bool VrInPlay();
// Each frame, the game's open pause page (-1 none, 0 Gear, 1 Items, 2 the map, 3 the file select)
void NoteVrGamePause(int pausePage);
int VrGamePausePage();   // The last noted: -1 none
// The Menu button's request (ApplyVrControllers), taken once by the window host
void RequestVrPause();
bool TakeVrPauseRequest();
// Opened with the save's state read now (the game is held while it is open); false (not opened)
// outside play (a title, file select, a transition)
bool OpenVrPause(oot3d::recomp::a32::MemoryBus &memory);
void CloseVrPause();
bool VrPauseOpen();
// Open and holding the game (it lets the game run while a save it asked for is written)
bool VrPauseHoldsGame();
void SetVrPauseRunsGame(bool runs);
// Once per host frame while open
VrPauseAction UpdateVrPause(const VrPauseInput &input, float canvasWidth);
// The save's outcome, for the Pause tab (`ok` false: failed, `text` why)
void SetVrPauseSaveResult(bool ok, const std::string &text);
// A save the panel asked for is being written (from VrPauseAction::Save until SetVrPauseSaveResult): nothing may
// close the panel or quit meanwhile. The panel refuses its own buttons and B; the window host asks here before it
// closes the panel for the Menu button or the stick clicks, and refuses with RefuseVrPauseClose (the Error sound;
// `what` was refused, for the log).
bool VrPauseSaving();
void RefuseVrPauseClose(const char *what);
// The panel's picture on a canvas `canvasWidth` x 240 (N64UiCanvasMode::RegionShape): `icons` the
// pause screens' item atlas
// `songs` the Ocarina page's parts: the songs' plaques; the map page's parts and the field map's clouds
struct VrPauseAtlases {
    std::optional<oot3d::ui::UiTextureIdentity> Icons, Songs, Map00, Map01, Clouds, Cursor;
};
std::vector<oot3d::ui::UiPrimitive> BuildVrPausePresentation(const VrPauseAtlases &atlases, float canvasWidth);
// The start-up preparation screen (oot3d_native_preparation_screen.h) in the panel's stone, on the same canvas: its
// title, a line under it, a card with the progress bar, "N of M" and the time left, and its notes. Empty when the
// stone is not available (VrStonesReady): the screen is then drawn plainly by ImGui.
std::vector<oot3d::ui::UiPrimitive> BuildVrPreparationPresentation(const Oot3dNativeGame::PreparationView &view,
                                                                   float canvasWidth);

} // namespace Oot3dA32Window
