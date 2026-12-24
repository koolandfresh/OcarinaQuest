#pragma once

// Every VR setting kept per save file: the Options panel's File 1 / File 2 / File 3 tabs.
//  - Each file (0..2, Master Quest's 3..5: the save's slot, + 3 for Master Quest) has its own complete set in a file of
//    vr.cfg's form next to the saves: ocarinaquest_settings_normal_1.cfg .. _3.cfg, ocarinaquest_settings_mq_1.cfg ..
//    _3.cfg (never in the game's save). Beside vr.cfg's keys it holds master_volume and mute (the runtime's audio
//    settings).
//  - vr.cfg stays the settings in effect: the set of the file played last (the record ocarinaquest_settings.txt). The
//    game still reads it at start, and the tools that edit it keep working: at start, and before another file's
//    set is put in effect, the set in effect is taken back from vr.cfg, so a change made there belongs to that file.
//  - A file loaded: its set is put in effect through Fast::Vr::SetSetting, a key at a time where it differs from
//    vr.cfg. Keys read only at start (Fast::Vr::SettingAppliesAtStart: eye resolution, refresh rate, SpaceWarp, Edge
//    detail, smooth motion, the cinema) are written to vr.cfg and wait for the next start, as a change in the menu
//    does; the Settings page's "Restart to apply" counts them.
//  - A file with no set of its own (new, erased, never loaded with per-file settings) shows the settings in effect, and
//    gets a copy of them when it is loaded or first changed: nothing changes for the player until they change
//    something.
// TRIAEVUM_VR_PER_FILE_SETTINGS=0 turns it off: no tabs, vr.cfg alone.

#include <filesystem>
#include <functional>
#include <string>

#include "fast/vr/vr_head.h"
#include "oot3d_native_a32_window_shared.h"

namespace Oot3dA32Window {

// The save folder, where the sets live
void SetVrFileSettingsFolder(const std::filesystem::path &folder);
// Once a host frame: the file in play read (SaveContext +0x14DC, +0x0E) and its set put in effect at its first frame of
// play; the file select's bank and slot read
void UpdateVrFileSettings(oot3d::recomp::a32::MemoryBus &memory);
// The runtime's master volume and mute, which are not vr.cfg's (the in-game menu's audio settings register them)
void SetVrFileSettingsAudio(std::function<bool(int *volume, bool *muted)> read, std::function<void(int volume, bool muted)> apply);

// The file whose set the settings rows show and change (0..5), -1 while there are no file tabs (then the rows are
// vr.cfg's)
int VrSettingsFileShown();
// The file whose set is in effect (loaded, or played last), -1 none yet
int VrSettingsFileInEffect();
// The panel opened: its tab is the file in play; outside play the file select's bank's file played last, else the
// file the file select has chosen
void ShowVrSettingsFileForPanel();
// A tab chosen (0..2: of the bank shown)
void ShowVrSettingsFile(int file);
// The panel closed: the rows show the set in effect again (the VR menu's floating panel)
void ShowVrSettingsFileInEffect();
// The tabs' bank: Master Quest's
bool VrSettingsBankMasterQuest();

// The rows: the shown file's settings (the settings in effect when it is the file in effect or has no set yet)
const Fast::Vr::Settings &VrShownSettings();
// A change on the shown file's tab: to its set; to the game too when that file is in effect. False: not a key.
// `live`: whether the running game took it
bool SetVrShownSetting(const std::string &key, const std::string &value, bool *live);
// The shown file's set is the one in effect (or there are no tabs): a change goes straight to the running game
bool VrShownSettingsLive();
// The set in effect taken again from vr.cfg and the audio settings (after a change made through them)
void SyncVrSettingsInEffect();
// The shown file's master volume and mute, when its set is not the one in effect (false: not kept, use the
// audio settings' own)
bool VrShownAudio(int *volume, bool *muted);
// A change of them on a file not in effect: to its set only
bool SetVrShownAudio(int volume, bool muted);

// The new-file prompts address the slot being created, independent of the Options panel's last tab.
bool SetVrNewFileCutscenes(int file, bool firstPerson);
// Expanded: the added field enemies and the Cave of Trials both on; original: both off
bool SetVrNewFileContent(int file, bool expanded);

// The file select's copy (its set copied) and erase or new file (its set dropped: it starts from the settings in
// effect again). 0..5.
void NoteVrFileSettingsCopied(int from, int to);
void NoteVrFileSettingsErased(int file);

} // namespace Oot3dA32Window
