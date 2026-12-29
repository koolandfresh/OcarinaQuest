#include "oot3d_in_game_menu.h"

#include "oot3d_menu_audio.h"
#include "oot3d_menu_presentation.h"
#include "oot3d_menu_textures.h"
#include "oot3d_top_screen_controls.h"
#include "three_ds_touch_overlay_settings.h"

#include "fast/extension/graphics_settings_window.h"
#include "fast/extension/presentation_picture.h"
#include "oot3d/renderer/ui_presentation_layout.h"
#include "fast/vr/vr_head.h"
#include "fast/vr/vr_picture_scale.h"
#include "ship/audio/AudioOutputPolicy.h"
#include "oot3d_vr_camera.h"
#include "oot3d_vr_file_settings.h"
#include "oot3d_vr_music.h"
#include "oot3d_vr_test_sizes.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <optional>
#include <utility>

// The VR pause panel (oot3d_vr_pause.h): the resolution test's row closes it
namespace Oot3dA32Window {
void RequestVrPause();
bool VrPauseOpen();
} // namespace Oot3dA32Window

namespace Oot3dNativeGame {
namespace {

using Fast::Extension::GraphicsSettings;
using Menu::Row;
using Menu::RowKind;
using Menu::WriteResult;

constexpr double kLiveRefreshSeconds = 0.5;

// TRIAEVUM_MENU_SCALE=<factor> (developer runs): replaces the dp scale the
// display's physical size gives, to see a phone's or a handheld's menu on a
// desktop window.
std::optional<float> MenuScaleOverride() {
  static const std::optional<float> value = []() -> std::optional<float> {
    const char *text = std::getenv("TRIAEVUM_MENU_SCALE");
    if (text == nullptr || *text == '\0') return std::nullopt;
    char *end = nullptr;
    const float scale = std::strtof(text, &end);
    if (end == text || !std::isfinite(scale) || scale < 0.5F || scale > 4.0F) return std::nullopt;
    return scale;
  }();
  return value;
}

std::string Percent(int value) { return std::to_string(value) + "%"; }

std::string Multiplier(int percent) {
  std::array<char, 16> text{};
  std::snprintf(text.data(), text.size(), "%.2fx", static_cast<double>(percent) / 100.0);
  return text.data();
}

// A language's name with the accented letters that the shared ASCII labels (F1, the language report) leave out:
// the menus' fonts have them
std::string LanguageName(const std::string &label) {
  if (label == "Francais") return "Fran\xC3\xA7" "ais"; // ç
  if (label == "Espanol") return "Espa\xC3\xB1" "ol"; // ñ
  return label;
}

// The chosen language's place among the copy's languages
int LanguageIndex(const GameLanguageSettings &settings) {
  const auto &available = settings.Available();
  for (std::size_t index = 0; index < available.size(); ++index)
    if (available[index].Code == settings.Selected()) return static_cast<int>(index);
  return 0;
}

Row Heading(std::string key) {
  Row row;
  row.Key = std::move(key);
  row.Kind = RowKind::Heading;
  return row;
}

struct ResolutionPreset {
  const char *Label;
  std::uint32_t Width, Height;
};
constexpr std::array<ResolutionPreset, 8> kResolutions{{
    {"800 x 600 (4:3)", 800, 600},
    {"1280 x 960 (4:3)", 1280, 960},
    {"1600 x 1200 (4:3)", 1600, 1200},
    {"1280 x 720 (720p)", 1280, 720},
    {"1600 x 900 (900p)", 1600, 900},
    {"1920 x 1080 (1080p)", 1920, 1080},
    {"2560 x 1440 (1440p)", 2560, 1440},
    {"3840 x 2160 (4K)", 3840, 2160},
}};

// Photo mode free camera speeds (units per second) behind a 1..10 level.
constexpr std::array<float, 10> kPhotoSpeeds{25.0F, 50.0F, 100.0F, 200.0F, 400.0F,
                                              800.0F, 1200.0F, 2000.0F, 4000.0F, 8000.0F};

int PhotoSpeedLevel(float speed) {
  int best = 0;
  float bestDistance = 1.0e9F;
  for (std::size_t index = 0; index < kPhotoSpeeds.size(); ++index) {
    const float distance = std::abs(std::log(speed) - std::log(kPhotoSpeeds[index]));
    if (distance < bestDistance) {
      bestDistance = distance;
      best = static_cast<int>(index);
    }
  }
  return best + 1;
}

} // namespace

InGameMenu::InGameMenu(InGameMenuOwners owners)
    : mOwners(std::move(owners)), mPrompts(CurrentPromptSet()),
      mBaseline(Fast::Extension::ProductDefaultGraphicsSettings()), mModel((RefreshSnapshots(), BuildDocument())) {
  // The VR menu changes values in their rows (no list opens) and is drawn in its own look
  mModel.SetInlineValues(Fast::Vr::Requested());
  // The master volume and mute kept per save file as well (oot3d_vr_file_settings.h): read and put in effect through
  // the audio owner
  if (const auto audio = mOwners.Audio; audio && Fast::Vr::Requested()) {
    Oot3dA32Window::SetVrFileSettingsAudio(
        [audio](int *volume, bool *muted) {
          *volume = audio->Settings().MasterVolume;
          *muted = audio->Settings().Muted;
          return true;
        },
        [audio](int volume, bool muted) {
          auto settings = audio->Settings();
          settings.MasterVolume = volume, settings.Muted = muted;
          std::string error;
          if (!audio->Apply(settings, &error)) std::fprintf(stderr, "TRIAEVUM_VR file settings: audio not saved: %s\n", error.c_str());
        });
  }
}

Menu::PromptSet InGameMenu::CurrentPromptSet() const {
  if (mOwners.Controls) return mOwners.Controls->ActivePromptSet();
  return mOwners.Host.Controls == Menu::HelpControls::Touch ? Menu::PromptSet::Touch : Menu::PromptSet::Keyboard;
}

void InGameMenu::UpdatePrompts() {
  const auto prompts = CurrentPromptSet();
  if (prompts == mPrompts) return;
  mPrompts = prompts;
  // The Help tab's controls summary and an open help card follow the device.
  auto &tabs = mModel.Doc().Tabs;
  for (std::size_t index = 0; index < tabs.size(); ++index) {
    if (tabs[index].Title != Menu::kHelpTabTitle) continue;
    Menu::Document rebuilt;
    BuildHelpTab(rebuilt);
    if (!rebuilt.Tabs.empty()) mModel.ReplaceTab(index, std::move(rebuilt.Tabs.front()));
    break;
  }
  if (auto &modal = mModel.CurrentModal(); modal.has_value() && Menu::IsHelpCard(*modal))
    modal->Lines = Menu::HelpCardLines(HelpContent());
}

void InGameMenu::RefreshSnapshots() {
  auto &graphics = Fast::Extension::GraphicsSettingsRuntime::Instance();
  mGraphics = graphics.Snapshot();
  mCapabilities = graphics.Capabilities();
  if (mOwners.Controls) mControls = mOwners.Controls->Snapshot().Config;
  if (mOwners.TopScreen) mTopScreen = mOwners.TopScreen->Snapshot().Config;
}

void InGameMenu::Refresh() {
  RefreshSnapshots();
  mModel.Refresh();
}

// A save the owner could not write: the status line says so, and the
// question offers to retry through the same owner.
Menu::WriteResult InGameMenu::SaveFailed(std::string detail, std::function<bool(std::string *)> retry) {
  mModel.SetModal(Menu::SaveFailure(detail, [this, retry] {
    std::string error;
    const bool saved = retry && retry(&error);
    Refresh();
    // Still failing: the status line keeps offering it (the next change of
    // the row asks again).
    mModel.SetStatus(saved ? Menu::kStatusSaved : Menu::kStatusSaveFailed, !saved);
  }));
  return {Menu::kStatusSaveFailed, true};
}

Menu::WriteResult InGameMenu::DescribeGraphicsSave() {
  using Fast::Extension::GraphicsSettingsSaveState;
  auto &runtime = Fast::Extension::GraphicsSettingsRuntime::Instance();
  switch (runtime.SaveState()) {
  case GraphicsSettingsSaveState::Saved:
    return {Menu::kStatusSaved, false};
  case GraphicsSettingsSaveState::Pending:
    // Applied while F1 holds an edit (a slider still dragged): written when
    // F1 lets go of it.
    return {Menu::kStatusPreview, false};
  case GraphicsSettingsSaveState::WaitingForDisplay:
    return {"Applied. Keep or revert the display change.", false};
  case GraphicsSettingsSaveState::SessionOnly:
    // Not a failure: this launch does not save settings (F1 says "session only").
    return {std::string(Menu::kStatusSessionOnly) + ": this launch does not save settings", false};
  case GraphicsSettingsSaveState::Failed:
    return SaveFailed("The settings file could not be written.", [](std::string *) {
      return Fast::Extension::GraphicsSettingsRuntime::Instance().RetrySave();
    });
  }
  return {};
}

Menu::WriteResult InGameMenu::ApplyGraphics(GraphicsSettings settings, bool keepPreset) {
  auto &runtime = Fast::Extension::GraphicsSettingsRuntime::Instance();
  if (!keepPreset) settings.Preset = Fast::Extension::GraphicsPreset::Custom;
  const auto validation = runtime.Apply(settings, true);
  RefreshSnapshots();
  if (!validation.Accepted()) {
    std::string message = "Rejected";
    for (const auto &issue : validation.Issues) message += ": " + issue.Field + " " + issue.Message;
    return {message, true};
  }
  return DescribeGraphicsSave();
}

Menu::WriteResult InGameMenu::ApplyControls(const NativeControlConfig &config) {
  if (!mOwners.Controls) return {"Controls are not configurable", true};
  std::string error;
  const bool applied = mOwners.Controls->Apply(config, &error);
  RefreshSnapshots();
  if (!applied) {
    return SaveFailed(error, [this, config](std::string *retryError) {
      return mOwners.Controls->Apply(config, retryError);
    });
  }
  if (!mOwners.Controls->Persistent())
    return {std::string(Menu::kStatusSessionOnly) + ": no configuration file", false};
  return {Menu::kStatusSaved, false};
}

// The same write as F1's TopScreen controls: the whole configuration through
// the runtime, which validates and saves it (or previews it when this launch
// has no file).
Menu::WriteResult InGameMenu::ApplyTopScreen(const TopScreenUiConfig &config) {
  if (!mOwners.TopScreen) return {"TopScreen is not active", true};
  if (!mOwners.TopScreen->Persistent()) {
    mOwners.TopScreen->Preview(config);
    RefreshSnapshots();
    return {std::string(Menu::kStatusSessionOnly) + ": no configuration file", false};
  }
  std::string error;
  const bool applied = mOwners.TopScreen->Apply(config, &error);
  RefreshSnapshots();
  if (!applied) {
    return SaveFailed(error, [this, config](std::string *retryError) {
      return mOwners.TopScreen->Apply(config, retryError);
    });
  }
  return {Menu::kStatusSaved, false};
}

Menu::WriteResult InGameMenu::ApplyAudio(const Ship::AudioOutputSettings &settings, bool preview) {
  if (!mOwners.Audio) return {"Audio is not available", true};
  std::string error;
  const bool saved = mOwners.Audio->Apply(settings, &error);
  // The game is held behind the menu, so no game sound shows the new level:
  // the host plays its preview tone through the same output gain.
  if (preview && HoldsGame()) mOwners.Audio->RequestPreview();
  if (!mOwners.Audio->Persistent()) return {std::string(Menu::kStatusSessionOnly) + ": no configuration file", false};
  if (!saved) {
    return SaveFailed(error, [this](std::string *retryError) { return mOwners.Audio->Save(retryError); });
  }
  return {Menu::kStatusSaved, false};
}

namespace {
constexpr const char *kVrDeveloperTitle = "Developer";
// Tests and development: TRIAEVUM_VR_DEVELOPER_MENU=1 - the Developer page is in the VR settings from the start
bool VrDeveloperPageAtStart() {
#if OOT3D_VR_DEVELOPER_TAB
  static const bool shown = [] {
    const char *value = std::getenv("TRIAEVUM_VR_DEVELOPER_MENU");
    return value != nullptr && *value != '\0' && *value != '0';
  }();
  return shown;
#else
  return false;
#endif
}
} // namespace

void InGameMenu::ShowVrDeveloperPage() {
#if OOT3D_VR_DEVELOPER_TAB
  if (!Fast::Vr::Requested()) return;
  auto &tabs = mModel.Doc().Tabs;
  for (const auto &tab : tabs)
    if (tab.Title == kVrDeveloperTitle) return;
  Menu::Document built;
  BuildVrTab(built, true);
  if (built.Tabs.empty() || built.Tabs.back().Title != kVrDeveloperTitle) return;
  tabs.push_back(std::move(built.Tabs.back()));
  Fast::Vr::DeveloperSettingsShown.store(true, std::memory_order_relaxed);
  std::fprintf(stderr, "TRIAEVUM_VR menu: the Developer page is shown until the game closes\n");
#endif
}

Menu::Document InGameMenu::BuildDocument() {
  Menu::Document document;
  // In the headset: the VR menu's pages only (the flat game's tabs stay in the flat game)
  if (Fast::Vr::Requested()) {
    BuildVrTab(document, VrDeveloperPageAtStart());
    return document;
  }
  BuildVideoTab(document);
  BuildGraphicsTab(document);
  BuildControlsTab(document);
  BuildPhotoModeTab(document);
  BuildGameTab(document);
  BuildHelpTab(document);
  return document;
}

Menu::HelpContent InGameMenu::HelpContent() const {
  Menu::HelpContent content;
  content.Prompts = mPrompts;
  // The resolved folder, shown at runtime only (never stored anywhere).
  if (!mOwners.Host.SaveDataDirectory.empty()) {
    const auto text = std::filesystem::absolute(mOwners.Host.SaveDataDirectory).lexically_normal().u8string();
    content.SaveDataPath.assign(text.begin(), text.end());
  }
  return content;
}

void InGameMenu::ShowHelpCard(bool firstPlay) {
  // From the Help tab the prompts are current (each update follows them);
  // rebuilding that tab here would replace the row whose action runs.
  if (firstPlay) UpdatePrompts();
  if (!firstPlay) {
    mModel.SetModal(Menu::HelpCard(HelpContent(), nullptr));
    return;
  }
  RefreshSnapshots();
  mModel.OpenCard(Menu::HelpCard(HelpContent(), [this] {
    std::string error;
    if (mOwners.Host.RememberHelpCardShown && !mOwners.Host.RememberHelpCardShown(&error))
      std::fprintf(stderr, "TRIAEVUM_HELP_CARD could not be remembered: %s\n", error.c_str());
  }));
}

bool InGameMenu::ShowFirstPlayHelpCard() {
  if (!mOwners.Host.HelpCardShown || mOwners.Host.HelpCardShown()) return false;
  ShowHelpCard(true);
  std::fprintf(stderr, "TRIAEVUM_HELP_CARD shown (first play)\n");
  return true;
}

void InGameMenu::BuildHelpTab(Menu::Document &document) {
  const auto &host = mOwners.Host;
  Menu::HelpTabActions actions;
  actions.Content = HelpContent();
  actions.ShowHelpCard = [this]() -> WriteResult {
    ShowHelpCard(false);
    return {"Help card shown", false};
  };
  const auto openFolder = [this](std::filesystem::path folder, std::string name) {
    return [this, folder = std::move(folder), name = std::move(name)]() -> WriteResult {
      std::string error;
      std::error_code created;
      std::filesystem::create_directories(folder, created);
      if (!mOwners.Host.OpenFolder(folder, &error)) return {"Could not open the " + name + " folder: " + error, true};
      return {"Opened the " + name + " folder", false};
    };
  };
  if (host.OpenFolder && !host.SaveDataDirectory.empty())
    actions.OpenSavesFolder = openFolder(host.SaveDataDirectory, "saves");
  if (host.OpenFolder && !host.LogsDirectory.empty()) actions.OpenLogsFolder = openFolder(host.LogsDirectory, "logs");
  if (host.OpenInstallerPage) {
    // The installer's pages run while the game is closed: the game quits
    // first (as Quit game, after asking), then the installer opens the page.
    const auto installerPage = [this](std::string page) {
      return [this, page = std::move(page)]() -> WriteResult {
        Menu::Modal modal;
        modal.Title = "Close the game?";
        modal.Lines = {std::string("The game closes and the installer opens its ") +
                       (page == "saves" ? "Saves and backups page." : "Diagnostics page.") +
                       " Your settings are kept. The game's own progress is not saved by closing: save in the "
                       "game, or save a state, first."};
        modal.ConfirmLabel = "Close and open";
        modal.CancelLabel = "Cancel";
        modal.OnConfirm = [this, page] {
          std::string error;
          if (!mOwners.Host.OpenInstallerPage(page, &error))
            mModel.SetStatus("Could not open the installer: " + error, true);
        };
        mModel.SetModal(std::move(modal));
        return {"Close the game?", false};
      };
    };
    actions.ExportSavesInInstaller = installerPage("saves");
    actions.ShareDiagnosticsInInstaller = installerPage("diagnostics");
  } else {
    actions.InstallerRoute = host.InstallerRoute;
  }
  document.Tabs.push_back(Menu::BuildHelpTab(actions));
}

namespace {
// The presets of the VR tab, by headset (Fast::Vr::DetectedHeadset): the per-pixel lighting, shadows, ambient
// occlusion and reflections stay off in all of them (several times each eye's cost), Edge detail Full, even pacing
// and smooth motion on; on a Quest SpaceWarp at the refresh rate and dynamic resolution on below the eye resolution.
// From the Quest 3's measured GPU time per eyes' picture (resolution test, 545 MHz; the same at any rate): SpaceWarp
// at 120 Hz allows 12.2 ms, at 90 Hz 16.9, at 72 Hz 21.5. Lake Hylia: 11.0 ms (p95 12.0) at 0.80, 13.4 (p95 15.4)
// at 1.00. Kakariko: 16.5 (p95 17.2 to 18.4) at 0.70. The Market (child): 18.3 (p95 20.0 to 20.4) at 0.70. So 72 Hz
// at 0.75 holds every place measured, 90 Hz at 1.00 and 120 Hz at 0.80 only the open areas; 120 Hz starts from 1.00
// and dynamic resolution takes it down where a picture nears its time. The Quest 2 rows are not measured. The PC
// keeps its own.
struct VrQuestPreset {
  const char *Name;
  int ScalePercent;
  const char *Floor;   // dynamic_resolution_min, a part of ScalePercent
  std::uint32_t FrameRate;
  std::uint32_t SpaceWarpHz;   // 0: SpaceWarp off
  int Foveation;
  int CpuLevel, GpuLevel;   // 2 sustained high, 3 boost
  int Sharpening, Supersampling;
};
using VrPresetSet = std::array<VrQuestPreset, 3>;
// Quest 3 and 3S: Performance holds 72 Hz in every place measured, Balanced (the defaults) 120 Hz in open areas,
// Quality 90 Hz with the whole resolution held for longer
constexpr VrPresetSet kVrPresetsQuest3{{
    {"Performance", 75, "0.85", 72U, 72U, 0, 2, 2, 0, 0},
    {"Balanced", 100, "0.75", 120U, 120U, 0, 3, 3, 0, 0},
    {"Quality", 100, "0.85", 90U, 90U, 0, 3, 3, 0, 0},
}};
// Quest 2, Quest Pro and other Quests (not measured): 72 Hz, then the 90 Hz target at the smallest sizes
constexpr VrPresetSet kVrPresetsQuest2{{
    {"Performance", 75, "0.85", 72U, 72U, 0, 2, 2, 0, 0},
    {"Balanced", 75, "0.85", 90U, 90U, 0, 2, 2, 0, 0},
    {"Quality", 80, "0.85", 90U, 90U, 0, 3, 3, 0, 0},
}};
// The PC: without SpaceWarp
constexpr VrPresetSet kVrPresetsPc{{
    {"Performance", 90, "0.85", 72U, 0U, 0, 2, 2, 0, 0},
    {"Balanced", 100, "0.85", 90U, 0U, 0, 2, 2, 0, 0},
    {"Quality", 120, "0.85", 72U, 0U, 0, 3, 3, 0, 1},
}};
const VrPresetSet &VrPresets() {
  const auto headset = Fast::Vr::DetectedHeadset();
  return headset == Fast::Vr::Headset::Pc ? kVrPresetsPc
         : Fast::Vr::Headset120(headset) ? kVrPresetsQuest3
                                          : kVrPresetsQuest2;
}

constexpr const char *kEdgeDetailRebuild =
    "A change rebuilds the shaders at the next start: once, for several minutes (about 4 to 5 on a Quest 3), "
    "behind a progress screen.";

const char *VrLevelValue(int level) {
  return level <= 0 ? "power_savings" : level == 1 ? "sustained_low" : level == 2 ? "sustained_high" : "boost";
}

// A change on the file tab shown (oot3d_vr_file_settings.h): to the running game as well when that file's set is
// in effect, else to that file's set only
bool VrFileWrite(const char *key, const std::string &value) {
  return Oot3dA32Window::SetVrShownSetting(key, value, nullptr);
}

// What a change on a file not in effect says
std::string VrOtherFileSaved() {
  const int file = Oot3dA32Window::VrSettingsFileShown();
  std::string text = "Saved for ";
  if (file >= 3) text += "Master Quest ";
  text += "File " + std::to_string(file % 3 + 1) + ": it takes effect when that file is loaded";
  return text;
}

WriteResult VrWrite(const char *key, const std::string &value) {
  const bool live = Oot3dA32Window::VrShownSettingsLive();
  if (!VrFileWrite(key, value)) return {"Not a VR setting", true};
  if (!live) return {VrOtherFileSaved()};
  return {Fast::Vr::SettingAppliesAtStart(key) ? "Saved: after a restart" : ""};
}

int VrPresetIndex(const Fast::Vr::Settings &v) {
  for (std::size_t index = 0; index < VrPresets().size(); ++index) {
    const auto &p = VrPresets()[index];
    if (std::lround(v.ResolutionScale * 100.0F) == p.ScalePercent && v.FrameRateCap == p.FrameRate &&
        v.Foveation == p.Foveation && v.CpuLevel == p.CpuLevel && v.GpuLevel == p.GpuLevel &&
        v.Sharpening == p.Sharpening && v.Supersampling == p.Supersampling && v.AdaptiveRate && v.HeadsetRate &&
        v.SpaceWarpHz == p.SpaceWarpHz && v.DynamicResolution == (Fast::Vr::DetectedHeadset() != Fast::Vr::Headset::Pc) &&
#if !defined(_WIN32)
        !v.Grass && !v.Reflections &&
#endif
        !v.EnhancedLighting && !v.Shadows && !v.AmbientOcclusion)
      return static_cast<int>(index);
  }
  return static_cast<int>(VrPresets().size());   // Custom
}
} // namespace

// Shared by VR pause and file select. The row labels are independent of the persisted keys.
void InGameMenu::BuildVrTab(Menu::Document &document, bool developerPage) {
  using Oot3dA32Window::VrShownSettings;
  Menu::Tab *tab = nullptr;
  const auto page = [&](const char *title, const char *subtitle) {
    document.Tabs.push_back({});
    tab = &document.Tabs.back();
    tab->Title = title;
    tab->Subtitle = subtitle;
  };
  const auto card = [&](const char *heading) { tab->Rows.push_back(Heading(heading)); };
  const auto note = [](const char *key) {
    return Fast::Vr::SettingAppliesAtStart(key) ? std::string("after a restart") : std::string();
  };
  const auto toggle = [&](std::string label, const char *key, std::string help,
                          std::function<bool(const Fast::Vr::Settings &)> get) {
    Row row;
    row.Key = std::move(label);
    row.Kind = RowKind::Toggle;
    row.Help = std::move(help);
    row.Note = note(key);
    row.Read = [get] { return get(VrShownSettings()) ? 1 : 0; };
    row.Write = [key](int value) { return VrWrite(key, value != 0 ? "1" : "0"); };
    row.Restart = Fast::Vr::SettingAppliesAtStart(key);
    row.HasDefault = true, row.DefaultValue = get(Fast::Vr::DefaultSettings()) ? 1 : 0;
    row.DefaultText = row.DefaultValue != 0 ? "On" : "Off";
    tab->Rows.push_back(std::move(row));
  };
  // A choice of labels, each with its vr.cfg value; `get` the shown index
  const auto choice = [&](std::string label, const char *key, std::string help,
                          std::vector<std::pair<std::string, std::string>> options,
                          std::function<int(const Fast::Vr::Settings &)> get) {
    Row row;
    row.Key = std::move(label);
    row.Kind = RowKind::Choice;
    row.Help = std::move(help);
    row.Note = note(key);
    for (const auto &option : options) row.Choices.push_back(option.first);
    row.Read = [get] { return get(VrShownSettings()); };
    row.Write = [key, options](int value) {
      if (value < 0 || value >= static_cast<int>(options.size())) return WriteResult{"No such choice", true};
      return VrWrite(key, options[static_cast<std::size_t>(value)].second);
    };
    row.Restart = Fast::Vr::SettingAppliesAtStart(key);
    row.DefaultValue = get(Fast::Vr::DefaultSettings());
    row.HasDefault = row.DefaultValue >= 0 && row.DefaultValue < static_cast<int>(row.Choices.size());
    if (row.HasDefault) row.DefaultText = row.Choices[static_cast<std::size_t>(row.DefaultValue)];
    tab->Rows.push_back(std::move(row));
  };
  // A number kept as `value / divisor` in vr.cfg, shown as that times `shown` with `format` (printf)
  const auto number = [&](std::string label, const char *key, std::string help, int minimum, int maximum,
                          int step, float divisor, const char *format,
                          std::function<float(const Fast::Vr::Settings &)> get, float shown = 1.0F) {
    Row row;
    row.Key = std::move(label);
    row.Kind = RowKind::Number;
    row.Help = std::move(help);
    row.Note = note(key);
    row.Minimum = minimum, row.Maximum = maximum, row.Step = step;
    row.Format = [divisor, format, shown](int value) {
      std::array<char, 32> text{};
      std::snprintf(text.data(), text.size(), format, static_cast<double>(value) / divisor * shown);
      return std::string(text.data());
    };
    row.Read = [get, divisor] { return static_cast<int>(std::lround(get(VrShownSettings()) * divisor)); };
    row.Write = [key, divisor](int value) {
      std::array<char, 32> text{};
      std::snprintf(text.data(), text.size(), "%g", static_cast<double>(value) / divisor);
      return VrWrite(key, text.data());
    };
    row.Slider = true;
    row.Restart = Fast::Vr::SettingAppliesAtStart(key);
    row.HasDefault = true;
    row.DefaultValue = std::clamp(static_cast<int>(std::lround(get(Fast::Vr::DefaultSettings()) * divisor)), minimum, maximum);
    row.DefaultText = row.Format(row.DefaultValue);
    tab->Rows.push_back(std::move(row));
  };
  const auto action = [&](std::string label, std::string help, std::function<WriteResult()> activate) {
    Row row;
    row.Key = std::move(label);
    row.Kind = RowKind::Action;
    row.Help = std::move(help);
    row.Activate = std::move(activate);
    tab->Rows.push_back(std::move(row));
  };

  const auto tip = [&](std::string text) { tab->Rows.back().Tip = std::move(text); };
  const auto needs = [&](std::function<bool(const Fast::Vr::Settings &)> test, const char *reason) {
    auto &row = tab->Rows.back();
    row.Available = [test] { return test(VrShownSettings()); };
    row.UnavailableReason = reason;
  };

  page("Movement", "Turning, walking and your view");
  card("Walking & turning");
  choice("Turning style", "snap_turn",
         "Turn with the right stick. Choose Snap to turn in fixed steps if smooth turns feel uncomfortable.",
         {{"Smooth", "0"}, {"Snap 15\xC2\xB0", "15"}, {"Snap 30\xC2\xB0", "30"}, {"Snap 45\xC2\xB0", "45"}},
         [](const auto &v) {
           return v.SnapTurnDegrees <= 0.0F ? 0 : v.SnapTurnDegrees <= 20.0F ? 1 : v.SnapTurnDegrees <= 35.0F ? 2 : 3;
         });
  number("Turn speed", "smooth_turn_speed", "How fast you turn when you push the right stick all the way.", 60, 400, 20, 1.0F,
         "%.0f\xC2\xB0/s", [](const auto &v) { return v.SmoothTurnDegreesPerSecond; });
  needs([](const auto &v) { return v.SnapTurnDegrees <= 0.0F; }, "Choose Smooth under Turning style.");
  number("Turning dead zone", "turn_dead_zone",
         "Ignore small right stick movements near the centre. Raise this if your view turns by itself.",
         5, 50, 5, 1.0F, "%.0f%%", [](const auto &v) { return v.TurnDeadZonePercent; });
  needs([](const auto &v) { return v.SnapTurnDegrees <= 0.0F; }, "Choose Smooth under Turning style.");
  choice("Walk direction", "walk_direction",
         "Choose whether pushing the left stick forward follows your gaze or the direction of your left controller.",
         {{"Headset", "head"}, {"Left hand", "hand"}},
         [](const auto &v) { return v.WalkByHand ? 1 : 0; });
  toggle("Room-scale walking", "room_scale",
         "Walk in your play space to move Link. Walls and ledges stop him in the game.",
         [](const auto &v) { return v.RoomScale; });
  number("Climbing view offset", "climb_back",
         "Move your view back while climbing so you can see more of the wall.",
         0, 30, 1, 20.0F,
         "%.2f m", [](const auto &v) { return v.ClimbBack; });
  card("Height & scale");
  {
    // Two of vr.cfg's switches as one choice: world_scale fits the world at all, fit_height takes the height
    // below in place of the headset's floor
    Row row;
    row.Key = "Fit world to";
    row.Kind = RowKind::Choice;
    row.Help = "Match Link's eye level to yours. Stand upright and click the left stick to recentre after a change.";
    row.Tip = "Use Headset floor for automatic fitting or My height to enter your standing height.";
    row.Choices = {"Headset floor", "My height", "Off"};
    const auto index = [](const Fast::Vr::Settings &v) { return !v.WorldScale ? 2 : v.FitHeight ? 1 : 0; };
    row.Read = [index] { return index(VrShownSettings()); };
    row.Write = [](int value) {
      if (value < 0 || value > 2) return WriteResult{"No such choice", true};
      bool ok = VrFileWrite("world_scale", value == 2 ? "0" : "1");
      if (value != 2) ok = VrFileWrite("fit_height", value == 1 ? "1" : "0") && ok;
      if (!ok) return WriteResult{"Not a VR setting", true};
      return Oot3dA32Window::VrShownSettingsLive() ? WriteResult{} : WriteResult{VrOtherFileSaved()};
    };
    row.HasDefault = true, row.DefaultValue = index(Fast::Vr::DefaultSettings());
    row.DefaultText = row.Choices[static_cast<std::size_t>(row.DefaultValue)];
    tab->Rows.push_back(std::move(row));
  }
  number("My height", "player_height", "Enter your full standing height, then recentre while standing upright.",
         120, 230, 1, 100.0F, "%.0f cm", [](const auto &v) { return v.PlayerHeight; }, 100.0F);
  needs([](const auto &v) { return v.WorldScale && v.FitHeight; }, "Set Fit world to My height.");
  number("Fallback eye height", "standing_eye_height",
         "If the headset cannot find the floor, use this distance from the floor to your eyes. Recentre afterwards.", 40, 250, 1, 100.0F, "%.2f m",
         [](const auto &v) { return v.StandingEyeHeight; });
  needs([](const auto &v) { return v.WorldScale && !v.FitHeight; }, "Set Fit world to Headset floor.");
  toggle("Show Link's body", "show_body",
         "Look down to see Link's body instead of only his boots.",
         [](const auto &v) { return v.ShowBody; });
  toggle("Show Link's arms", "show_arms",
         "Show Link's arms, from his shoulders to your hands.",
         [](const auto &v) { return v.ShowArms; });
  card("Cutscenes & cinema");
  toggle("Immersive cutscenes", "first_person_cutscenes",
         "See most scenes through Link's eyes. Some follow the story camera to show events elsewhere.",
         [](const auto &v) { return v.FirstPersonCutscenes; });
  toggle("Cinema screen", "cinema",
         "Show the title, file selection and non-immersive scenes on a large virtual screen.",
         [](const auto &v) { return v.Cinema; });
  number("Screen distance", "cinema_distance", "Move the cinema screen closer or farther away.", 15, 120, 5, 10.0F, "%.1f m",
         [](const auto &v) { return v.CinemaDistance; });
  needs([](const auto &v) { return v.Cinema; }, "Turn on Cinema screen.");
  number("Screen width", "cinema_width", "Change the size of the cinema screen without moving it.", 10, 120, 2, 10.0F, "%.1f m",
         [](const auto &v) { return v.CinemaWidth; });
  needs([](const auto &v) { return v.Cinema; }, "Turn on Cinema screen.");

  page("Controls", "Hands, gestures and quick select");
  card("Hands & vibration");
  choice("Sword hand", "left_handed",
         "Swaps shoulder draws, wheels and shield hand. Sticks and face buttons stay put.",
         {{"Right", "0"}, {"Left", "1"}}, [](const auto &v) { return v.LeftHanded ? 1 : 0; });
  number("Vibration strength", "haptics",
         "Set the strength of controller vibrations. Choose 0% to disable vibration.",
         0, 10, 1, 10.0F, "%.0f%%",
         [](const auto &v) { return v.Haptics; }, 100.0F);
  toggle("Sword hit vibration", "contact_haptics", "Feel one pulse when you land a hit and two when an enemy blocks.",
         [](const auto &v) { return v.ContactHaptics; });
  needs([](const auto &v) { return v.Haptics > 0.0F; }, "Raise Vibration strength above 0%.");
  number("Hand smoothing", "hand_smoothing",
         "Reduce hand jitter. Higher values add a slight delay to your movements.",
         0, 40, 2, 1.0F,
         "%.0f ms", [](const auto &v) { return v.HandSmoothing; });
  tab->Rows.back().Format = [](int value) {   // 0: Off
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%d ms", value);
    return value == 0 ? std::string("Off") : std::string(text.data());
  };
  tab->Rows.back().DefaultText = tab->Rows.back().Format(tab->Rows.back().DefaultValue);
  number("Adult hand size", "hand_scale", "Resize adult Link's hands and the items they hold.", 50, 150, 5,
         100.0F, "%.2fx", [](const auto &v) { return v.HandScale; });
  number("Child hand size", "hand_scale_child", "Resize young Link's hands and the items they hold.", 50, 150,
         5, 100.0F, "%.2fx", [](const auto &v) { return v.HandScaleChild; });
  card("Gestures");
  toggle("Throw by hand", "hand_throw",
         "Hold the trigger, make a throwing motion and release to throw a bomb, Deku Nut or Bombchu.",
         [](const auto &v) { return v.HandThrow; });
  number("Throw strength", "throw_gain", "Increase this to throw farther with a shorter movement.", 50, 200, 5,
         100.0F, "%.2fx", [](const auto &v) { return v.ThrowGain; });
  needs([](const auto &v) { return v.HandThrow; }, "Turn on Throw by hand.");
  toggle("Hammer with trigger", "hammer_trigger",
         "Press the trigger to strike with the Megaton Hammer. Useful when playing seated.",
         [](const auto &v) { return v.HammerTrigger; });
  toggle("Bottles with trigger", "bottle_trigger",
         "Press the trigger to drink or pour out what a bottle holds, if shaking the controller is difficult for you.",
         [](const auto &v) { return v.BottleTrigger; });
  toggle("Climb by hand", "hand_climb", "Hold a trigger and pull yourself up ladders, vines and ledges.",
         [](const auto &v) { return v.HandClimb; });
  toggle("Show grab markers", "grab_cue", "Show where to grab movable objects with the trigger.",
         [](const auto &v) { return v.GrabCue; });
  needs([](const auto &v) { return v.HandThrow; }, "Turn on Throw by hand.");
  card("Quick select");
  number("Wheel hold time", "wheel_hold",
         "How long to hold the grip or Y to open a wheel. A quick grip tap puts an item away.",
         0, 5, 1, 10.0F, "%.1f s",
         [](const auto &v) { return v.WheelHold; });
  tab->Rows.back().Format = [](int value) {   // 0: Instant
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.1f s", static_cast<double>(value) / 10.0);
    return value == 0 ? std::string("Instant") : std::string(text.data());
  };
  tab->Rows.back().DefaultText = tab->Rows.back().Format(tab->Rows.back().DefaultValue);
  number("Background opacity", "wheel_opacity", "Adjust the wheel background. Items stay fully visible.", 10, 100, 5,
         100.0F, "%.0f%%", [](const auto &v) { return v.WheelOpacity; }, 100.0F);
#if defined(_WIN32)
  card("Pause menu");
  choice("Pause button", "pause_button",
         "Choose what opens and closes the pause menu. Both sticks means clicking the two sticks together. "
         "Choose it if the Menu button also opens your streaming app's menu.",
         {{"Both sticks", "sticks"}, {"Menu button", "menu"}}, [](const auto &v) { return v.PauseWithSticks ? 0 : 1; });
#endif
  card("Fishing");
  toggle("Reverse reel direction", "fishing_reverse_reel", "Change which way you turn the reel with your free hand.",
         [](const auto &v) { return v.FishingReverseReel; });

  page("Gameplay", "Language, combat, aiming and the world");
  // The languages of the player's own copy of the game; one language leaves nothing to choose
  if (mOwners.Language && mOwners.Language->Available().size() > 1U) {
    card("Language");
    Row row;
    row.Key = "Language";
    row.Kind = RowKind::Choice;
    row.Help = "Choose the language of the game's text. These are the languages in your copy of the game.";
    row.Tip = "Shared by every file in both quests. This menu stays in English.";
    row.Note = "after a restart";
    row.SharedAcrossFiles = true;
    row.Restart = true;
    for (const auto &language : mOwners.Language->Available()) row.Choices.push_back(LanguageName(language.Label));
    row.Read = [this] { return LanguageIndex(*mOwners.Language); };
    row.Write = [this](int value) -> WriteResult {
      const auto &available = mOwners.Language->Available();
      if (value < 0 || value >= static_cast<int>(available.size())) return {"No such language", true};
      if (!mOwners.Language->Select(available[static_cast<std::size_t>(value)].Code))
        return {"Not saved: " + mOwners.Language->Error(), true};
      return {mOwners.Language->Selected() != mOwners.Language->BootLanguage() ? "Saved: after a restart" : ""};
    };
    row.Waiting = [this] { return mOwners.Language->Selected() != mOwners.Language->BootLanguage(); };
    tab->Rows.push_back(std::move(row));
  }
  card("Combat");
  toggle("Z-targeting", "lock_on",
         "Tap B to lock on to an enemy. Tap B again to release the target.",
         [](const auto &v) { return v.LockOn; });
  choice("Follow target", "lock_on_orbit", "Turn with a locked enemy. Choose Off to control every turn yourself.",
         {{"Off", "0"}, {"Gentle", "1"}, {"Tight", "2"}}, [](const auto &v) { return v.LockOnOrbit; });
  tip("Gentle keeps your view still while the enemy is near the centre or behind you. "
      "Tight turns faster, up to a limit, and follows the enemy even as it passes behind you.");
  needs([](const auto &v) { return v.LockOn; }, "Turn on Z-targeting.");
  toggle("Draw sword with grip", "sword_button",
         "Tap the grip with your sword hand empty. You can still draw over your shoulder.",
         [](const auto &v) { return v.SwordButton; });
  card("Aiming");
  number("Aim smoothing", "aim_smoothing",
         "Steady small hand movements when you aim the bow, slingshot and Hookshot. Higher values are steadier and "
         "follow your hand a little later. Off follows your hand directly.",
         0, 75, 5, 1.0F, "%.0f%%", [](const auto &v) { return v.AimSmoothing; });
  tab->Rows.back().Format = [](int value) { return value == 0 ? std::string("Off") : std::to_string(value) + "%"; };
  tab->Rows.back().DefaultText = tab->Rows.back().Format(tab->Rows.back().DefaultValue);
  toggle("Bow & slingshot sight", "aim_reticle", "Show an aiming mark and your remaining ammunition.",
         [](const auto &v) { return v.AimReticle; });
  toggle("Hookshot aim dot", "hook_dot", "Show a dot where the Hookshot points.", [](const auto &v) { return v.HookDot; });
  card("World");
  choice("Ganondorf's blood", "red_ganondorf_blood",
         "Choose the colour of the blood Ganondorf coughs up after his defeat.",
         {{"Green", "0"}, {"Red", "1"}}, [](const auto &v) { return v.RedGanondorfBlood ? 1 : 0; });
  toggle("Extra field enemies", "field_enemies",
         "Meet added enemies in adult Link's Hyrule Field: Tektites, Octoroks, Mad Scrubs and Guays.",
         [](const auto &v) { return v.FieldEnemies; });
  toggle("Cave of Trials", "cave_of_trials",
         "Add the Cave of Trials under a stone column in adult Link's Hyrule Field. Turned off inside, it closes once you leave.",
         [](const auto &v) { return v.CaveOfTrials; });
  choice("King Zora's speed", "king_zora_speed",
         "Change how fast King Zora moves aside when you show him Ruto's letter.",
         {{"Normal", "1"}, {"2x", "2"}, {"3x", "3"}, {"5x", "5"}},
         [](const auto &v) { return v.KingZoraSpeed < 1.5F ? 0 : v.KingZoraSpeed < 2.5F ? 1 : v.KingZoraSpeed < 4.0F ? 2 : 3; });
  choice("Day/night speed", "day_speed",
         "Change how quickly day and night pass. Sleeping and the Sun's Song still advance the clock.",
         {{"0.25x", "0.25"}, {"0.5x", "0.5"}, {"Normal", "1"}, {"1.5x", "1.5"}, {"2x", "2"}},
         [](const auto &v) {
           return v.DaySpeed < 0.375F ? 0 : v.DaySpeed < 0.75F ? 1 : v.DaySpeed < 1.25F ? 2 : v.DaySpeed < 1.75F ? 3 : 4;
         });
  page("HUD & wrist", "Wrist displays, map and menus");
  card("Wrist display");
  choice("Display position", "lower_screen", "Choose where to see your wrist display or hide it.",
         {{"Left wrist", "wrist"}, {"Below view", "head"}, {"Off", "off"}},
         [](const auto &v) {
           return v.LowerScreen == Fast::Vr::LowerScreenAnchor::Wrist ? 0
                  : v.LowerScreen == Fast::Vr::LowerScreenAnchor::Head ? 1 : 2;
         });
  number("Display width", "lower_screen_width",
         "Adjust the width of the display. Use Minimap size to fine-tune the map.",
         8, 30, 1, 100.0F, "%.0f cm",
         [](const auto &v) { return v.LowerScreenWidth; }, 100.0F);
  number("Display opacity", "wrist_opacity", "Higher values make the display less transparent.", 20, 100, 5, 100.0F, "%.0f%%",
         [](const auto &v) { return v.WristOpacity; }, 100.0F);
  number("Left wrist height", "wrist_left_lift", "Raise the left display above your wrist or bring it closer.",
         -10, 15, 1, 100.0F, "%+.0f cm", [](const auto &v) { return v.WristLift[0]; }, 100.0F);
  needs([](const auto &v) { return v.LowerScreen == Fast::Vr::LowerScreenAnchor::Wrist; }, "Choose Left wrist under Display position.");
  number("Right wrist height", "wrist_right_lift",
         "Adjust how high the right display sits above your wrist.",
         -10, 15, 1, 100.0F, "%+.0f cm", [](const auto &v) { return v.WristLift[1]; }, 100.0F);
  card("Minimap & riding");
  choice("Minimap position", "wrist_map", "Place the minimap next to the wrist display or on the right wrist.",
         {{"Below", "below"}, {"Above", "above"}, {"Left", "left"}, {"Right", "right"}, {"Right wrist", "right_wrist"}},
         [](const auto &v) { return static_cast<int>(v.WristMap); });
  tip("Above, Below, Left and Right follow the main display. Choose Right wrist to place the map separately.");
  number("Minimap size", "wrist_map_size", "Resize the minimap independently of the wrist display.", 50, 200, 10, 100.0F, "%.0f%%",
         [](const auto &v) { return v.WristMapSize; }, 100.0F);
  number("Minimap opacity", "wrist_map_opacity",
         "Choose Hidden to hide the minimap without changing the rest of the wrist display.",
         0, 100, 10, 100.0F, "%.0f%%",
         [](const auto &v) { return v.WristMapOpacity; }, 100.0F);
  tab->Rows.back().Format = [](int value) { return value == 0 ? "Hidden" : std::to_string(value) + "%"; };
  tab->Rows.back().DefaultText = tab->Rows.back().Format(tab->Rows.back().DefaultValue);
  choice("Riding stamina", "riding_stamina", "Choose where Epona's carrots appear while riding.",
         {{"In front", "forward"}, {"Right wrist", "wrist"}},
         [](const auto &v) { return v.RidingStaminaWrist ? 1 : 0; });
  card("In front of you");
  choice("Dialogue position", "dialogue_position",
         "See what people say above their head, in front of them near your eye level, or in the game's own box, which stays "
         "ahead of you as you turn your head.",
         {{"Above speaker", "above"}, {"In front", "front"}, {"Follow head", "head"}},
         [](const auto &v) { return v.DialogueOnPanel ? 2 : v.DialogueInFront ? 1 : 0; });
  tip("Above speaker and In front stay off faces. With both, shopkeepers' text is always in front and a sign's always above it.");
  needs([](const auto &v) { return v.HudLayer; }, "Enable the dialogue layer first.");
  number("Dialogue size", "dialogue_size", "Resize dialogue, its words and background together.", 50, 200, 10, 100.0F, "%.0f%%",
         [](const auto &v) { return v.DialogueSize; }, 100.0F);
  constexpr const char *kBesideSpeaker = "For Above speaker and In front. Follow head uses Panel distance and Panel width.";
  const auto beside = [](const auto &v) { return v.HudLayer && !v.DialogueOnPanel; };
  needs(beside, kBesideSpeaker);
  number("Dialogue opacity", "dialogue_opacity",
         "Change how see-through the dark background is. The words and the wooden boards of signs stay the same.",
         0, 100, 10, 100.0F, "%.0f%%", [](const auto &v) { return v.DialogueOpacity; }, 100.0F);
  needs(beside, kBesideSpeaker);
  number("Panel distance", "hud_distance", "Move timers and other messages closer or farther away. Farther also makes dialogue smaller.", 75, 600, 25, 100.0F, "%.2f m",
         [](const auto &v) { return v.HudDistance; });
  needs([](const auto &v) { return v.HudLayer; }, "Enable the dialogue layer first.");
  number("Panel width", "hud_width", "Resize timers, messages and the letters of dialogue.", 100, 600, 25, 100.0F, "%.2f m",
         [](const auto &v) { return v.HudWidth; });
  needs([](const auto &v) { return v.HudLayer; }, "Enable the dialogue layer first.");
  number("Banner size", "area_name_size", "Resize area and boss names.", 50, 200, 10, 100.0F, "%.0f%%",
         [](const auto &v) { return v.AreaNameSize; }, 100.0F);
  card("Pause menu");
  number("Menu distance", "menu_distance", "Adjust how far ahead the menu appears.", 6, 40, 1, 10.0F, "%.1f m",
         [](const auto &v) { return v.MenuDistance; });
  number("Menu width", "menu_width", "Make the menu wider for larger text and controls.", 8, 40, 1, 10.0F, "%.1f m",
         [](const auto &v) { return v.MenuWidth; });

  page("Sound", "Volume, 3D audio and alerts");
  card("Sound & alerts");
  const auto percent = [&](std::string label, const char *key, std::string help,
                           std::function<float(const Fast::Vr::Settings &)> get) {
    number(std::move(label), key, std::move(help), 0, 100, 5, 1.0F, "%.0f%%", std::move(get));
  };
  if (mOwners.Audio) {
    // The runtime's own two, per file too: the audio settings' own while the file shown is the one in effect,
    // else that file's set (oot3d_vr_file_settings.h)
    const auto shown = [this] {
      std::pair<int, bool> out{mOwners.Audio->Settings().MasterVolume, mOwners.Audio->Settings().Muted};
      (void)Oot3dA32Window::VrShownAudio(&out.first, &out.second);
      return out;
    };
    const auto write = [this](int volume, bool muted, bool preview) -> WriteResult {
      if (!Oot3dA32Window::VrShownSettingsLive()) {
        if (!Oot3dA32Window::SetVrShownAudio(volume, muted)) return {"Could not save", true};
        return {VrOtherFileSaved()};
      }
      auto settings = mOwners.Audio->Settings();
      settings.MasterVolume = volume, settings.Muted = muted;
      auto result = ApplyAudio(settings, preview);
      Oot3dA32Window::SyncVrSettingsInEffect();
      return result;
    };
    Row volume;
    volume.Key = "Master volume";
    volume.Kind = RowKind::Number;
    volume.Help = "Adjust all game audio together.";
    volume.Minimum = 0, volume.Maximum = 100, volume.Step = 5;
    volume.Slider = true;
    volume.Format = [](int value) { return std::to_string(value) + "%"; };
    volume.Read = [shown] { return shown().first; };
    volume.Write = [shown, write](int value) { return write(value, shown().second, true); };
    volume.Available = [shown] { return !shown().second; };
    volume.UnavailableReason = "Turn off Mute all sound.";
    volume.HasDefault = true;
    volume.DefaultValue = Ship::kAudioMasterVolumeDefault;
    volume.DefaultText = volume.Format(volume.DefaultValue);
    tab->Rows.push_back(std::move(volume));
    Row mute;
    mute.Key = "Mute all sound";
    mute.Kind = RowKind::Toggle;
    mute.Help = "Silence the game and keep your volume settings.";
    mute.Read = [shown] { return shown().second ? 1 : 0; };
    mute.Write = [shown, write](int value) { return write(shown().first, value != 0, value == 0); };
    mute.HasDefault = true, mute.DefaultValue = 0, mute.DefaultText = "Off";
    tab->Rows.push_back(std::move(mute));
  }
  toggle("3D audio", "sound_3d", "Hear where sounds come from as you move and turn your head.",
         [](const auto &v) { return v.Sound3d; });
  toggle("Low-health warning", "low_health_alarm", "Play a warning tone when you have few hearts left.",
         [](const auto &v) { return v.LowHealthAlarm; });
#if defined(_WIN32) || defined(__ANDROID__)
  // One value for all files, as the texture pack's: offered only with music in the folder
  toggle("2026 music", "music_2026",
#if defined(_WIN32)
         "Play your own music files from the 2026 Ocarina of Time across all files. The game reads them from the Music "
         "folder next to OcarinaQuest-VR.exe when it starts. A track without a file keeps the original.",
#else
         "Play your own music files from the 2026 Ocarina of Time across all files. The game reads them from the Music "
         "folder in the app's files folder when it starts. A track without a file keeps the original.",
#endif
         [](const auto &v) { return v.Music2026; });
  {
    auto &row = tab->Rows.back();
    row.Read = [] { return Oot3dA32Window::VrMusicFound() && Fast::Vr::SavedSettings().Music2026 ? 1 : 0; };
    row.Write = [](int value) {
      return Fast::Vr::SetSetting("music_2026", value ? "1" : "0") ? WriteResult{} : WriteResult{"Could not change music", true};
    };
    row.Available = [] { return Oot3dA32Window::VrMusicFound(); };
#if defined(_WIN32)
    row.UnavailableReason = "No music found. Put your .bwav files in a folder named Music next to OcarinaQuest-VR.exe, then restart the game.";
#else
    row.UnavailableReason = "No music found. Put your .bwav files in a folder named Music in the app's files folder, then restart the game.";
#endif
    row.HasDefault = false;
    row.DefaultText.clear();
  }
#endif
  card("Volume by source");
  percent("Music", "sound_music", "Adjust background music.", [](const auto &v) { return static_cast<float>(v.SoundMusic); });
  percent("Sound effects", "sound_effects", "Adjust actions, items, enemies, ocarina notes and scene effects.",
          [](const auto &v) { return static_cast<float>(v.SoundEffects); });
  percent("Voices", "sound_voices", "Adjust Link, Navi and other characters' voices.",
          [](const auto &v) { return static_cast<float>(v.SoundVoices); });
  percent("Ambience", "sound_ambience", "Adjust wind, water, birds and other environmental sounds.",
          [](const auto &v) { return static_cast<float>(v.SoundAmbience); });
  percent("Menus & messages", "sound_interface", "Adjust menu sounds, messages and alerts.",
          [](const auto &v) { return static_cast<float>(v.SoundInterface); });

  page("Graphics", "Picture quality and performance");
  card("Picture");
  {
    Row row;
    row.Key = "Graphics preset";
    row.Kind = RowKind::Choice;
    row.Help = "Sets resolution, timing, effects and hardware levels. Custom shows your own mix.";
    const auto headset = Fast::Vr::DetectedHeadset();
    row.Tip = headset == Fast::Vr::Headset::Pc
        ? "Performance targets 72 Hz. Balanced targets 90 Hz at native resolution."
        : Fast::Vr::Headset120(headset)
        ? "SpaceWarp targets 36 fps at 72 Hz on Performance, 60 at 120 Hz on Balanced and 45 at 90 Hz on Quality. Rates can dip."
        : "Performance targets 72 Hz. Balanced and Quality target 90 Hz. Busy areas can run slower.";
    for (const auto &preset : VrPresets()) row.Choices.push_back(preset.Name);
    row.Choices.push_back("Custom");
    row.ChoiceAvailable = [](int value) { return value >= 0 && value < static_cast<int>(VrPresets().size()); };
    row.Read = [] { return VrPresetIndex(VrShownSettings()); };
    // A preset that changes the Edge detail rebuilds the shaders at the next start, as that row does: asked first
    row.ConfirmTitle = "Rebuild the shaders?";
    row.ConfirmLines = {"This preset changes peripheral detail, so the game rebuilds its shaders at the next start.",
                        "That happens once and takes several minutes (about 4 to 5 on a Quest 3), behind a progress "
                        "screen."};
    row.ConfirmLabel = "Change and rebuild at next start";
    row.ConfirmWhen = [](int value) {
      return value >= 0 && value < static_cast<int>(VrPresets().size()) &&
             VrPresets()[static_cast<std::size_t>(value)].Foveation != VrShownSettings().Foveation;
    };
    row.Write = [](int value) {
      if (value < 0 || value >= static_cast<int>(VrPresets().size())) return WriteResult{"Custom is your own mix", true};
      const auto &p = VrPresets()[static_cast<std::size_t>(value)];
      std::array<char, 16> scale{};
      std::snprintf(scale.data(), scale.size(), "%g", static_cast<double>(p.ScalePercent) / 100.0);
      bool ok = VrFileWrite("resolution_scale", scale.data());
      if (Fast::Vr::DetectedHeadset() != Fast::Vr::Headset::Pc) ok = VrFileWrite("dynamic_resolution_min", p.Floor) && ok;
      ok = VrFileWrite("frame_rate_cap", std::to_string(p.FrameRate)) && ok;
      ok = VrFileWrite("foveation", std::to_string(p.Foveation)) && ok;
      ok = VrFileWrite("spacewarp", std::to_string(p.SpaceWarpHz)) && ok;
      ok = VrFileWrite("dynamic_resolution", Fast::Vr::DetectedHeadset() == Fast::Vr::Headset::Pc ? "0" : "1") && ok;
      ok = VrFileWrite("adaptive_rate", "1") && ok;
      ok = VrFileWrite("headset_rate", "1") && ok;
      for (const char *key : {"vr_lighting", "vr_shadows", "vr_ambient_occlusion"
#if !defined(_WIN32)
                              , "vr_grass", "vr_reflections"
#endif
                             })
        ok = VrFileWrite(key, "0") && ok;
      ok = VrFileWrite("cpu_level", VrLevelValue(p.CpuLevel)) && ok;
      ok = VrFileWrite("gpu_level", VrLevelValue(p.GpuLevel)) && ok;
      ok = VrFileWrite("compositor_sharpening", std::to_string(p.Sharpening)) && ok;
      ok = VrFileWrite("compositor_supersampling", std::to_string(p.Supersampling)) && ok;
      if (ok && !Oot3dA32Window::VrShownSettingsLive()) return WriteResult{std::string(p.Name) + ": " + VrOtherFileSaved()};
      return ok ? WriteResult{std::string(p.Name) + " saved: resolution, refresh rate and SpaceWarp after a restart"}
                : WriteResult{"Not every setting was saved", true};
    };
    tab->Rows.push_back(std::move(row));
  }
  choice("Lighting contrast", "vr_vertex_lighting", "Increase the contrast between light and shade on surfaces lit by the game.",
         {{"Original", "0"}, {"Enhanced", "1"}}, [](const auto &v) { return v.VertexLighting ? 1 : 0; });
#if defined(_WIN32) || defined(__ANDROID__)
  // One value for all files
  const auto sharedEffect = [&](const char *label, const char *key, const char *help, bool Fast::Vr::Settings::*member) {
    toggle(label, key, help, [member](const auto &v) { return v.*member; });
    auto &row = tab->Rows.back();
    row.Read = [member] { return Fast::Vr::SavedSettings().*member ? 1 : 0; };
    row.Write = [key](int value) {
      return Fast::Vr::SetSetting(key, value ? "1" : "0") ? WriteResult{} : WriteResult{"Could not change effect", true};
    };
  };
#if defined(_WIN32)
  sharedEffect("Grass", "vr_grass",
           "Add moving grass across all files. Can reduce frame rate in open fields.",
           &Fast::Vr::Settings::Grass);
#endif
  sharedEffect("3D models", "models_3d",
           "Show fences, ladders, railings, bars and vines as 3D models across all files. Off shows the game's flat ones.",
           &Fast::Vr::Settings::Models3d);
#if defined(_WIN32)
  constexpr const char *kHdTexturesHelp =
      "Use your own texture pack across all files. The game reads it from the Textures folder next to "
      "OcarinaQuest-VR.exe when it starts. Large packs use more memory.";
  constexpr const char *kHdTexturesMissing =
      "No texture pack found. Put one in a folder named Textures next to OcarinaQuest-VR.exe, then restart the game.";
#else
  constexpr const char *kHdTexturesHelp =
      "Use your own texture pack across all files. The game reads it from the Textures folder in the app's files "
      "folder when it starts. Large packs use more memory.";
  constexpr const char *kHdTexturesMissing =
      "No texture pack found. Put one in a folder named Textures in the app's files folder, then restart the game.";
#endif
  sharedEffect("HD textures", "hd_textures", kHdTexturesHelp, &Fast::Vr::Settings::HdTextures);
  {
    // Offered only with a pack in the folder: without one the row reads Off whatever vr.cfg holds, and the
    // page's reset leaves the choice alone (it has no default of its own here)
    auto &row = tab->Rows.back();
    row.Read = [] { return Fast::Vr::TexturePackFound() && Fast::Vr::SavedSettings().HdTextures ? 1 : 0; };
    row.Available = [] { return Fast::Vr::TexturePackFound(); };
    row.UnavailableReason = kHdTexturesMissing;
    row.HasDefault = false;
    row.DefaultText.clear();
  }
#endif
  choice("Edge smoothing", "vr_aa",
         "Reduce jagged outlines. FXAA can make fine details look softer.",
         {{"Off", "off"}, {"FXAA", "fxaa"}},
         [](const auto &v) { return v.Fxaa || v.Msaa > 0 ? 1 : 0; });
  choice("Sharpening", "compositor_sharpening", "Increase fine detail as the headset displays each frame.",
         {{"Off", "0"}, {"Normal", "1"}, {"Quality", "2"}}, [](const auto &v) { return std::clamp(v.Sharpening, 0, 2); });
  toggle("Dynamic resolution", "dynamic_resolution",
         "Lower resolution in busy scenes to keep movement smooth. Set the range in Advanced graphics.",
         [](const auto &v) { return v.DynamicResolution; });
  const std::size_t advancedFrom = tab->Rows.size();
  card("Advanced graphics");
  choice("SpaceWarp target", "spacewarp",
         "The headset generates every second frame. At 120 Hz, the game targets 60 rendered frames per second.",
         {{"Off", "0"}, {"72 Hz", "72"}, {"90 Hz", "90"}, {"120 Hz", "120"}},
         [](const auto &v) {
           if (!Fast::Vr::SpaceWarpSupported()) return 0;
           return v.SpaceWarpHz == 0U ? 0 : v.SpaceWarpHz < 81U ? 1 : v.SpaceWarpHz < 105U ? 2 : 3;
         });
  tip("SpaceWarp sets the refresh rate and may step down in busy areas.");
  needs([](const auto &) { return Fast::Vr::SpaceWarpSupported(); }, "This runtime does not support SpaceWarp.");
  choice("Native refresh rate", "frame_rate_cap", "Choose the headset refresh rate when SpaceWarp is off.",
         {{"Auto", "0"}, {"72", "72"}, {"80", "80"}, {"90", "90"}, {"120", "120"}},
         [](const auto &v) {
           return v.FrameRateCap == 0U ? 0 : v.FrameRateCap <= 72U ? 1 : v.FrameRateCap <= 80U ? 2
                  : v.FrameRateCap <= 90U ? 3 : 4;
         });
  needs([](const auto &v) { return !Fast::Vr::SpaceWarpSupported() || v.SpaceWarpHz == 0U; },
        "Set SpaceWarp target to Off.");
  number("Render resolution", "resolution_scale",
         "Set the resolution for each eye. With dynamic resolution on, this is the upper limit.",
         75, 150, 5,
         100.0F, "%.2fx", [](const auto &v) { return v.ResolutionScale; });

  const auto resolutionRange = [] {
    const auto &v = VrShownSettings();
    if (!v.DynamicResolution) return std::string("Dynamic resolution is off.");
    const int floor = Fast::Vr::PictureScaleControl::FloorLevel(v.DynamicResolutionMin);
    char range[80];
    std::snprintf(range, sizeof range, "Selected range per eye, %.2fx to %.2fx native.",
                  v.ResolutionScale * Fast::Vr::kPictureScales[floor], v.ResolutionScale);
    return std::string(range);
  };
  tab->Rows.back().LiveTip = resolutionRange;
  if (const float recommended = Fast::Vr::RecommendedResolutionScale(); recommended > 0.0F) {
    // Guidance, not a limit: a marker on the slider and the caution in its help
    auto &row = tab->Rows.back();
    row.Recommended = static_cast<int>(std::lround(recommended * 100.0F));
    char text[48];
    std::snprintf(text, sizeof text, "%.2fx", static_cast<double>(recommended));
    row.RecommendedText = text;
  }
  choice("Minimum resolution", "dynamic_resolution_min", "Choose the smallest percentage of Render resolution allowed in busy scenes.",
         {{"75%", "0.75"}, {"80%", "0.8"}, {"85%", "0.85"}, {"90%", "0.9"}},
         [](const auto &v) {
           return v.DynamicResolutionMin < 0.775F ? 0 : v.DynamicResolutionMin < 0.825F ? 1
                  : v.DynamicResolutionMin < 0.875F ? 2 : 3;
         });
  tab->Rows.back().LiveTip = resolutionRange;
  needs([](const auto &v) { return v.DynamicResolution; }, "Turn on Dynamic resolution.");
  choice("Peripheral detail", "foveation",
         "Reduce detail at the edges of your view to improve performance.",
         {{"Full", "0"}, {"High", "1"}, {"Medium", "2"}, {"Low", "3"}},
         [](const auto &v) { return std::clamp(v.Foveation, 0, 3); });
  {
    // Every eye pipeline is compiled again for a new value at the next start (the driver's cache holds only the
    // variants it has seen): asked before the change, the caution in its help
    auto &row = tab->Rows.back();
    row.Warning = kEdgeDetailRebuild;
    row.ConfirmTitle = "Rebuild the shaders?";
    row.ConfirmLines = {"Changing peripheral detail rebuilds shaders at the next start.",
                        "That happens once and takes several minutes (about 4 to 5 on a Quest 3), behind a progress "
                        "screen."};
    row.ConfirmLabel = "Change and rebuild at next start";
  }
  for (std::size_t i = advancedFrom; i < tab->Rows.size(); ++i) tab->Rows[i].Advanced = true;

#if OOT3D_VR_DEVELOPER_TAB
  // Not in the menu until asked for (ShowVrDeveloperPage)
  if (!developerPage) return;

  page(kVrDeveloperTitle, "Diagnostics and internal tests");
  card("Diagnostics");
  toggle("Performance overlay", "show_performance",
         "Show performance measurements in the headset.",
         [](const auto &v) { return v.ShowPerformance; });
  action("Capture issue report",
         "Save the current location, head and hand poses, eye views, HUD, wrist and settings locally in data/issues.",
         []() -> WriteResult { return {"Saved in " + Oot3dA32Window::RequestVrIssueLog(), false}; });
  action("Resolution benchmark",
         "Run a one-minute test at several resolutions. Stand still after the menu closes. Select again to stop.",
         []() -> WriteResult {
           const bool was = Fast::Vr::ResolutionTestActive();
           Fast::Vr::StartResolutionTest("the VR menu");
           if (was) return {"Resolution test stopped", false};
           // The pause panel closes (its Menu button's request); the VR menu's own panel is closed by hand
           if (Oot3dA32Window::VrPauseOpen()) Oot3dA32Window::RequestVrPause();
           return {"Resolution test: close the menu and stand still", false};
         });
  card("Rendering");
  toggle("Market culling", "market_culling",
         "Test visibility optimisation for static daytime Market geometry.",
         [](const auto &v) { return v.MarketCulling; });
  toggle("Single-pass stereo", "single_pass", "Draw both eyes in a single pass.", [](const auto &v) { return v.SinglePass; });
  number("Culling margin", "cull_widening", "Adjust how much geometry outside the view is retained.", 10, 60, 5, 10.0F,
         "%.1fx", [](const auto &v) { return v.CullWidening; });
  choice("Compositor supersampling", "compositor_supersampling", "Test the headset's extra smoothing pass independently of render resolution.",
         {{"Off", "0"}, {"Normal", "1"}, {"Quality", "2"}}, [](const auto &v) { return std::clamp(v.Supersampling, 0, 2); });
  card("Timing & tracking");
  toggle("SpaceWarp reuse", "motion_reuse",
         "Test reuse of SpaceWarp rendering data.",
         [](const auto &v) { return v.MotionReuse; });
  toggle("Frame interpolation", "headset_rate", "Interpolate between the game's 30 frames per second.",
         [](const auto &v) { return v.HeadsetRate; });
  toggle("Adaptive half rate", "adaptive_rate", "Fall back to an even half rate when the headset target cannot be met.",
         [](const auto &v) { return v.AdaptiveRate; });
  toggle("Late head tracking", "late_head", "Update eye poses just before rendering.",
         [](const auto &v) { return v.LateHead; });
  card("Hardware");
  const std::vector<std::pair<std::string, std::string>> levels{
      {"Saver", "power_savings"}, {"Low", "sustained_low"}, {"High", "sustained_high"}, {"Boost", "boost"}};
  choice("CPU level", "cpu_level",
         "Override the headset's processor performance level. Presets can replace this value.",
         levels, [](const auto &v) { return std::clamp(v.CpuLevel, 0, 3); });
  tip("Boost is the fastest while the headset stays cool enough. It runs hotter and drains the battery sooner.");
  choice("GPU level", "gpu_level",
         "Override the headset's graphics performance level. Presets can replace this value.",
         levels, [](const auto &v) { return std::clamp(v.GpuLevel, 0, 3); });
  tip("Boost is the fastest while the headset stays cool enough. It runs hotter and drains the battery sooner.");
  card("Panels & scale");
  toggle("Dialogue & HUD layer", "hud_layer",
         "Turning this off can hide dialogue and game messages. Restore it before play.",
         [](const auto &v) { return v.HudLayer; });
  tab->Rows.back().ConfirmTitle = "Hide dialogue and messages?";
  tab->Rows.back().ConfirmLines = {"Turn this layer back on in Developer to restore dialogue."};
  tab->Rows.back().ConfirmLabel = "Hide layer";
  tab->Rows.back().ConfirmWhen = [](int value) { return value == 0; };
  choice("Banner render scale", "area_name_scale",
         "Adjust area and boss banner texture resolution without changing their visible size.",
         {{"1x", "1"}, {"2x", "2"}, {"4x", "4"}},
         [](const auto &v) { return v.AreaNameScale >= 4 ? 2 : v.AreaNameScale >= 2 ? 1 : 0; });
  number("Units per metre", "units_per_metre", "Set the raw scale when automatic world fitting is off.", 20, 80, 2,
         1.0F, "%.0f", [](const auto &v) { return v.UnitsPerMetre; });
  needs([](const auto &v) { return !v.WorldScale; }, "Set Fit world to Off in Movement.");
  card("Combat & physics");
  number("Throw gravity", "throw_gravity", "Adjust the fall rate of objects thrown by hand.", 5, 25, 1, 10.0F, "%.1fx",
         [](const auto &v) { return v.ThrowGravity; });
  toggle("Stalfos stagger test", "stalfos_poise",
         "Test the longer second hit reaction after two sword hits within three seconds.",
         [](const auto &v) { return v.StalfosPoise; });
  toggle("Trials shield recoil", "trial_shield_recoil",
         "Test pushing back a Stalfos in the Cave of Trials by meeting its strike with the shield.",
         [](const auto &v) { return v.TrialShieldRecoil; });
#if OOT3D_VR_TESTING_TAB
  card("Carried objects");
  const auto size = [&](std::string label, Oot3dA32Window::VrTestSizeKind kind, std::string help) {
    const int defaultValue = static_cast<int>(std::lround(Oot3dA32Window::VrTestSizeDefault(kind) * 1000.0F));
    Row row;
    row.Key = std::move(label);
    row.Kind = RowKind::Number;
    row.Help = std::move(help);
    row.SharedAcrossFiles = true;
    row.Tip = "Shared across all files and both quests.";
    row.Minimum = 200, row.Maximum = 1000, row.Step = 10;
    row.Slider = true;
    row.Format = [](int value) {
      std::array<char, 32> text{};
      std::snprintf(text.data(), text.size(), value % 10 == 0 ? "%.2fx" : "%.3fx", static_cast<double>(value) / 1000.0);
      return std::string(text.data());
    };
    row.Read = [kind, defaultValue] {
      bool isDefault = true;
      const float share = Oot3dA32Window::VrTestSize(kind, &isDefault);
      return isDefault ? defaultValue : static_cast<int>(std::lround(share * 1000.0F));
    };
    row.Write = [kind, defaultValue](int value) -> WriteResult {
      const bool saved = Oot3dA32Window::SetVrTestSize(kind, static_cast<float>(value) / 1000.0F, value == defaultValue);
      return saved ? WriteResult{"", false} : WriteResult{"Could not save vr_test_sizes.cfg", true};
    };
    row.Modified = [kind] {
      bool isDefault = true;
      (void)Oot3dA32Window::VrTestSize(kind, &isDefault);
      return !isDefault;
    };
    row.HasDefault = true, row.DefaultValue = defaultValue;
    row.DefaultText = row.Format(defaultValue);
    tab->Rows.push_back(std::move(row));
  };
  using Kind = Oot3dA32Window::VrTestSizeKind;
  size("Small rocks", Kind::SmallRock, "Scale rocks while carried and thrown.");
  size("Large boulders", Kind::BigBoulder, "Scale boulders while carried and thrown.");
  size("Bushes", Kind::Bush, "Scale bushes while carried and thrown.");
  size("Pots", Kind::Pot, "Scale pots while carried and thrown.");
  size("Small crates", Kind::Crate, "Scale small crates while carried and thrown.");
  size("Cuccos", Kind::Cucco, "Scale Cuccos while held.");
  card("Explosives");
  size("Bombs", Kind::Bomb, "Scale bombs while carried and thrown.");
  size("Bombchus", Kind::Bombchu, "Scale Bombchus while held and in motion.");
  size("Bomb Flower bombs", Kind::BombFlowerBomb, "Scale bombs from Bomb Flowers while carried and thrown.");
  card("Princess Ruto");
  const auto ruto = [&](std::string label, Kind kind, int minimum, int maximum, int step, const char *unit,
                        double scale, std::string help) {
    const int defaultValue = static_cast<int>(std::lround(Oot3dA32Window::VrTestSizeDefault(kind) * 1000.0F));
    Row row;
    row.Key = std::move(label);
    row.Kind = RowKind::Number;
    row.Help = std::move(help);
    row.SharedAcrossFiles = true;
    row.Tip = "Shared across all files and both quests.";
    row.Minimum = minimum, row.Maximum = maximum, row.Step = step;
    row.Slider = true;
    row.Format = [unit, scale](int value) {
      std::array<char, 32> text{};
      std::snprintf(text.data(), text.size(), "%.0f %s", static_cast<double>(value) * scale, unit);
      return std::string(text.data());
    };
    row.Read = [kind, defaultValue] {
      bool isDefault = true;
      const float value = Oot3dA32Window::VrTestSize(kind, &isDefault);
      return isDefault ? defaultValue : static_cast<int>(std::lround(value * 1000.0F));
    };
    row.Write = [kind, defaultValue](int value) -> WriteResult {
      const bool saved = Oot3dA32Window::SetVrTestSize(kind, static_cast<float>(value) / 1000.0F, value == defaultValue);
      return saved ? WriteResult{"", false} : WriteResult{"Could not save vr_test_sizes.cfg", true};
    };
    row.Modified = [kind] {
      bool isDefault = true;
      (void)Oot3dA32Window::VrTestSize(kind, &isDefault);
      return !isDefault;
    };
    row.HasDefault = true, row.DefaultValue = defaultValue;
    row.DefaultText = row.Format(defaultValue);
    tab->Rows.push_back(std::move(row));
  };
  ruto("Forward offset", Kind::RutoAhead, 0, 600, 10, "cm", 0.1,
       "Set the distance Ruto is held beyond the hands.");
  ruto("Minimum clearance", Kind::RutoClear, 100, 600, 10, "cm", 0.1,
       "Keep Ruto clear of the player's head and body.");
  ruto("Grip height", Kind::RutoSeat, 0, 1000, 50, "%", 0.1,
       "Place hands along Ruto's height from feet to head.");
#endif // OOT3D_VR_TESTING_TAB
#endif // OOT3D_VR_DEVELOPER_TAB
}

void InGameMenu::BuildVideoTab(Menu::Document &document) {
  using namespace Fast::Extension;
  Menu::Tab tab;
  tab.Title = "Video";
  // A graphics choice validated like F1's combos: the same validator decides
  // which values the renderer accepts right now. Host-owned settings (the
  // window, resolution, VSync) are outside every preset, so changing them
  // keeps the preset; anything else makes it Custom.
  const auto graphicsChoice = [this](std::string key, std::string help, std::vector<std::string> choices,
                                     std::function<int(const GraphicsSettings &)> get,
                                     std::function<void(GraphicsSettings &, int)> set, bool hostOwned = false) {
    Row row;
    row.Key = std::move(key);
    row.Kind = RowKind::Choice;
    row.Help = std::move(help);
    row.Choices = std::move(choices);
    row.Read = [this, get] { return get(mGraphics); };
    row.Write = [this, set, hostOwned](int value) {
      auto settings = mGraphics;
      set(settings, value);
      return ApplyGraphics(settings, hostOwned);
    };
    row.ChoiceAvailable = [this, get, set](int value) {
      auto candidate = mGraphics;
      candidate.Preset = GraphicsPreset::Custom;
      set(candidate, value);
      const auto validation = GraphicsSettingsService::Validate(candidate, mCapabilities);
      return validation.Accepted() && get(validation.Value) == value;
    };
    row.Modified = [this, get] { return get(mGraphics) != get(mBaseline); };
    return row;
  };
  const auto graphicsToggle = [this](std::string key, std::string help, std::function<bool(const GraphicsSettings &)> get,
                                     std::function<void(GraphicsSettings &, bool)> set, bool hostOwned = false) {
    Row row;
    row.Key = std::move(key);
    row.Kind = RowKind::Toggle;
    row.Help = std::move(help);
    row.Read = [this, get] { return get(mGraphics) ? 1 : 0; };
    row.Write = [this, set, hostOwned](int value) {
      auto settings = mGraphics;
      set(settings, value != 0);
      return ApplyGraphics(settings, hostOwned);
    };
    row.Modified = [this, get] { return get(mGraphics) != get(mBaseline); };
    return row;
  };

  tab.Rows.push_back(Heading("Display"));
  {
    Row row;
    row.Key = "Graphics preset";
    row.Kind = RowKind::Choice;
    const auto offered = Fast::Extension::BuiltInGraphicsPresets(Fast::Extension::kGraphicsPresetHost);
    const int customChoice = static_cast<int>(offered.size());
    row.Help = "Authentic keeps the original look. Enhanced adds the modern lighting, shadows and effects. ";
    if (Fast::Extension::kGraphicsPresetHost == Fast::Extension::GraphicsPresetHost::Mobile)
      row.Help += "Enhanced for Mobile is Enhanced at 30 fps, with a lower internal resolution, less grass and no "
                  "water reflections, so the phone stays cool. ";
    row.Help += "Toon applies the cel-shaded style. Any change below makes the preset Custom; the window, "
                "resolution, VSync and texture packs stay as they are.";
    for (const auto preset : offered) row.Choices.emplace_back(Fast::Extension::GraphicsPresetDisplayName(preset));
    row.Choices.emplace_back("Custom");
    row.Read = [this] {
      return Fast::Extension::GraphicsPresetChoiceIndex(Fast::Extension::kGraphicsPresetHost, mGraphics.Preset);
    };
    row.Write = [this, offered, customChoice](int value) -> WriteResult {
      if (value >= customChoice) return {"Custom is the result of changing any setting", false};
      return ApplyGraphics(GraphicsSettingsService::PresetForCurrent(offered[value], mGraphics), true);
    };
    row.ChoiceAvailable = [customChoice](int value) { return value != customChoice; };
    row.Modified = [this] { return mGraphics.Preset != mBaseline.Preset; };
    tab.Rows.push_back(std::move(row));
  }
  const auto hostWindow = [this] { return mCapabilities.Has(GraphicsCapability::HostWindowOutput); };
  const auto hostWindowReason = [this] { return mCapabilities.Get(GraphicsCapability::HostWindowOutput).Reason; };
  {
    auto row = graphicsChoice(
        "Window mode", "Windowed, borderless over the desktop, or exclusive fullscreen. A display change asks you to keep it within a few seconds.",
        {"Windowed", "Borderless", "Exclusive fullscreen"}, [](const auto &s) { return static_cast<int>(s.Window); },
        [](auto &s, int value) { s.Window = static_cast<WindowMode>(value); }, true);
    row.Available = hostWindow;
    row.UnavailableReason = hostWindowReason();
    tab.Rows.push_back(std::move(row));
  }
  tab.Rows.push_back(graphicsChoice(
      "Aspect ratio",
      "The shape of the picture. A fixed ratio is centred with black bars where the window or the screen is "
      "wider or taller; in a window it also resizes the window to that shape. Free fills the window as you "
      "shape it and the whole screen in fullscreen. The scene shows more at the sides as the picture widens, "
      "never stretched; the HUD keeps its place.",
      {"Original 3DS (5:3)", "16:9", "21:9", "Free"}, [](const auto &s) { return static_cast<int>(s.Aspect); },
      [](auto &s, int value) {
        s.Aspect = static_cast<Fast::Extension::AspectRatioMode>(value);
        (void)Fast::Extension::SnapWindowedOutputToAspect(s);
      },
      true));
  {
    Row row;
    row.Key = "Resolution";
    row.Kind = RowKind::Choice;
    row.Help = "The output size of the window or the fullscreen mode. Borderless uses the desktop resolution. "
               "Until you choose a size, the window opens at the largest 16:9 size that fits the screen.";
    for (const auto &preset : kResolutions) row.Choices.emplace_back(preset.Label);
    row.Choices.emplace_back("Custom");
    row.Read = [this] {
      for (std::size_t index = 0; index < kResolutions.size(); ++index) {
        if (kResolutions[index].Width == mGraphics.OutputWidth && kResolutions[index].Height == mGraphics.OutputHeight)
          return static_cast<int>(index);
      }
      return static_cast<int>(kResolutions.size());
    };
    row.Write = [this](int value) -> WriteResult {
      if (value >= static_cast<int>(kResolutions.size())) return {"A custom resolution is typed in F1 > Display", false};
      auto settings = mGraphics;
      settings.OutputWidth = kResolutions[static_cast<std::size_t>(value)].Width;
      settings.OutputHeight = kResolutions[static_cast<std::size_t>(value)].Height;
      return ApplyGraphics(settings, true);
    };
    row.ChoiceAvailable = [](int value) { return value < static_cast<int>(kResolutions.size()); };
    row.Available = [this, hostWindow] { return hostWindow() && mGraphics.Window != WindowMode::Borderless; };
    row.UnavailableReason = hostWindow() ? "Borderless uses the desktop resolution." : hostWindowReason();
    row.Modified = [this] { return mGraphics.OutputProvenance == Fast::WindowExtentProvenance::User; };
    tab.Rows.push_back(std::move(row));
  }
  tab.Rows.push_back(graphicsToggle(
      "VSync", "Waits for the display refresh: no tearing, a little more latency.",
      [](const auto &s) { return s.VSync; }, [](auto &s, bool value) { s.VSync = value; }, true));
  tab.Rows.push_back(graphicsChoice(
      "Frame rate", "The game runs at its original 30 frames per second; the interpolated modes present 60 or 90 by "
                    "interpolating the rendered frames. Uncapped presents every rendered frame as it is ready.",
      {"Original 30 FPS", "Interpolated 2x (60 FPS)", "Interpolated 3x (90 FPS)", "Uncapped"},
      [](const auto &s) { return static_cast<int>(s.FrameRate); },
      [](auto &s, int value) { s.FrameRate = static_cast<FrameRateMode>(value); }));
  {
    // Recovery from the pad when F1 is out of sight (#93, #109, #51): the
    // host-owned reset the safe presentation applies after a launch that
    // ended in its first minute.
    Row row;
    row.Key = "Reset display settings";
    row.Kind = RowKind::Action;
    row.Help = "Back to a window of the default size with native render scale and no anti-aliasing or "
               "upscaler, as after a failed start. The rest of the settings stay. A window mode change asks "
               "you to keep it.";
    row.Activate = [this]() -> WriteResult {
      const auto validation = Fast::Extension::GraphicsSettingsRuntime::Instance().ResetDisplay();
      RefreshSnapshots();
      if (!validation.Accepted()) return {"The display reset was rejected", true};
      return DescribeGraphicsSave();
    };
    tab.Rows.push_back(std::move(row));
  }

  tab.Rows.push_back(Heading("Rendering"));
  {
    Row row;
    row.Key = "Render scale";
    row.Kind = RowKind::Number;
    row.Help = "The scene is rendered at this fraction of the output and scaled. Above 100% it supersamples.";
    row.Minimum = 50;
    row.Maximum = 200;
    row.Step = 10;
    row.Format = Percent;
    row.Read = [this] { return static_cast<int>(std::lround(mGraphics.InternalResolutionScale * 100.0F)); };
    row.Write = [this](int value) {
      auto settings = mGraphics;
      settings.InternalResolutionScale = static_cast<float>(value) / 100.0F;
      return ApplyGraphics(settings, false);
    };
    row.Available = [this] { return mGraphics.AntiAliasing != AntiAliasingMode::Upscaler; };
    row.UnavailableReason = "The upscaler quality sets the render scale.";
    row.Modified = [this] { return mGraphics.InternalResolutionScale != mBaseline.InternalResolutionScale; };
    tab.Rows.push_back(std::move(row));
  }
  tab.Rows.push_back(graphicsChoice(
      "Anti-aliasing", "FXAA and SMAA smooth edges after rendering, MSAA samples the geometry, Temporal AA "
                       "accumulates frames, and NRI Upscaler renders smaller and reconstructs the image.",
      {"Off", "FXAA", "SMAA 1x (High)", "MSAA", "Temporal AA", "NRI Upscaler"},
      [](const auto &s) { return static_cast<int>(s.AntiAliasing); },
      [](auto &s, int value) { s.AntiAliasing = static_cast<AntiAliasingMode>(value); }));
  {
    auto row = graphicsChoice(
        "Upscaler", "The reconstruction used by NRI Upscaler: NIS and FSR run everywhere, XeSS and DLSS need their GPU.",
        {"NVIDIA Image Scaling (NIS)", "AMD FSR", "Intel XeSS", "NVIDIA DLSS"},
        [](const auto &s) { return static_cast<int>(s.Upscaler); },
        [](auto &s, int value) { s.Upscaler = static_cast<UpscalerProvider>(value); });
    row.Available = [this] { return mGraphics.AntiAliasing == AntiAliasingMode::Upscaler; };
    row.UnavailableReason = "Choose NRI Upscaler as anti-aliasing first.";
    tab.Rows.push_back(std::move(row));
    auto quality = graphicsChoice(
        "Upscaler quality", "How much smaller the scene is rendered before reconstruction: Native renders at full size.",
        {"Native", "Ultra quality", "Quality", "Balanced", "Performance", "Ultra performance"},
        [](const auto &s) { return static_cast<int>(s.UpscalerMode); },
        [](auto &s, int value) { s.UpscalerMode = static_cast<UpscalerQuality>(value); });
    quality.Available = [this] { return mGraphics.AntiAliasing == AntiAliasingMode::Upscaler; };
    quality.UnavailableReason = "Choose NRI Upscaler as anti-aliasing first.";
    tab.Rows.push_back(std::move(quality));
  }
  tab.Rows.push_back(graphicsChoice(
      "Anisotropic filtering",
      "Keeps textures sharp on surfaces seen at a slant (floors, roads, distant ground), the game's own textures "
      "and texture packs alike.",
      {"Off", "2x", "4x", "8x", "16x"},
      [](const auto &s) { return std::countr_zero(static_cast<unsigned>(s.Anisotropy)); },
      [](auto &s, int value) { s.Anisotropy = static_cast<uint8_t>(1U << value); }));
  {
    Row row;
    row.Key = "Scene FOV";
    row.Kind = RowKind::Number;
    row.Help = "Widens the game's field of view in every scene.";
    row.Minimum = 100;
    row.Maximum = 150;
    row.Step = 5;
    row.Format = Multiplier;
    row.Read = [this] { return static_cast<int>(std::lround(mGraphics.FovMultiplier * 100.0F)); };
    row.Write = [this](int value) {
      auto settings = mGraphics;
      settings.FovMultiplier = static_cast<float>(value) / 100.0F;
      return ApplyGraphics(settings, false);
    };
    row.Modified = [this] { return mGraphics.FovMultiplier != mBaseline.FovMultiplier; };
    tab.Rows.push_back(std::move(row));
  }
  tab.Rows.push_back(graphicsToggle(
      "Extended draw distance",
      "Draws and updates actors up to 5x farther, spawns bush, rock and tree groups farther away and removes the "
      "Kokiri fade. Distant actors keep moving, so gameplay can differ from the original.",
      [](const auto &s) { return s.ExtendedDrawDistance; }, [](auto &s, bool value) { s.ExtendedDrawDistance = value; }));
  if (mOwners.TopScreen) {
    // F1 > Display > TopScreen HUD: the standard profile fixes the layout,
    // the user chooses the size and the button labels.
    tab.Rows.push_back(Heading("HUD"));
    Row row;
    row.Key = "HUD size";
    row.Kind = RowKind::Choice;
    row.Help = "Native is the game's own HUD size; Optimized is the HUD sized for the single wide screen.";
    row.Choices = {"Native (100%)", "Optimized (70%)"};
    row.Read = [this] { return mTopScreen.HudScale == kTopScreenHudScaleNative ? 0 : 1; };
    row.Write = [this](int value) {
      auto config = mTopScreen;
      config.HudScale = value == 0 ? kTopScreenHudScaleNative : kTopScreenHudScaleOptimized;
      return ApplyTopScreen(config);
    };
    row.Modified = [this] { return mTopScreen.HudScale != kTopScreenHudScaleDefault; };
    tab.Rows.push_back(std::move(row));
    // F1 > Display > TopScreen HUD > HUD button labels.
    Row labels;
    labels.Key = "Button labels";
    labels.Kind = RowKind::Choice;
    labels.Help = "Controller shows the buttons and keys you bound to the 3DS buttons, for the device in use: on "
                  "the HUD, on the ocarina's notes and in the pause pages' hints (L, R, SELECT). Original 3DS shows "
                  "the 3DS letters. With touch controls the letters stay.";
    labels.Choices = {"Controller", "Original 3DS"};
    labels.Read = [this] { return mTopScreen.HudButtonLabels == TopScreenHudButtonLabels::Original ? 1 : 0; };
    labels.Write = [this](int value) {
      auto config = mTopScreen;
      config.HudButtonLabels = value == 1 ? TopScreenHudButtonLabels::Original : TopScreenHudButtonLabels::Controller;
      return ApplyTopScreen(config);
    };
    labels.Modified = [this] { return mTopScreen.HudButtonLabels != TopScreenHudButtonLabels::Controller; };
    tab.Rows.push_back(std::move(labels));
  }
  document.Tabs.push_back(std::move(tab));
}

void InGameMenu::BuildGraphicsTab(Menu::Document &document) {
  using namespace Fast::Extension;
  Menu::Tab tab;
  tab.Title = "Graphics";
  const auto choice = [this](std::string key, std::string help, std::vector<std::string> choices,
                             std::function<int(const GraphicsSettings &)> get,
                             std::function<void(GraphicsSettings &, int)> set) {
    Row row;
    row.Key = std::move(key);
    row.Kind = RowKind::Choice;
    row.Help = std::move(help);
    row.Choices = std::move(choices);
    row.Read = [this, get] { return get(mGraphics); };
    row.Write = [this, set](int value) {
      auto settings = mGraphics;
      set(settings, value);
      return ApplyGraphics(settings, false);
    };
    row.ChoiceAvailable = [this, get, set](int value) {
      auto candidate = mGraphics;
      candidate.Preset = GraphicsPreset::Custom;
      set(candidate, value);
      const auto validation = GraphicsSettingsService::Validate(candidate, mCapabilities);
      return validation.Accepted() && get(validation.Value) == value;
    };
    row.Modified = [this, get] { return get(mGraphics) != get(mBaseline); };
    return row;
  };

  tab.Rows.push_back(Heading("Lighting"));
  tab.Rows.push_back(choice(
      "Lighting model",
      "Native keeps the original shading (PBR on supported pack materials). Modern lights every surface per pixel "
      "from the scene lights, with PBR materials, shadows and global illumination. Scene lights, materials and "
      "texture packs are set in F1.",
      {"Native", "Modern"}, [](const auto &s) { return UsesFullSceneLighting(s.Effects.SurfaceLighting) ? 1 : 0; },
      [this](auto &s, int value) {
        s.Effects.SurfaceLighting = value == 1 ? SurfaceLightingMode::PerPixelPbr
                                    : mCapabilities.Has(GraphicsCapability::NativeSurfaceLighting)
                                        ? SurfaceLightingMode::NativePbr
                                        : SurfaceLightingMode::Native;
      }));
  tab.Rows.push_back(choice(
      "Global illumination", "Bounced light between surfaces: Brixelizer traces the scene's distance field, "
                             "Screen-space GI gathers from the rendered image. Modern lighting only.",
      {"Off", "Brixelizer GI", "Screen-space GI"},
      [](const auto &s) { return static_cast<int>(s.Effects.GlobalIllumination.Mode); },
      [](auto &s, int value) { s.Effects.GlobalIllumination.Mode = static_cast<GlobalIlluminationMode>(value); }));
  tab.Rows.push_back(choice(
      "Ambient occlusion", "Darkens creases and contact areas. Multiscale GTAO is the lightest, CACAO and MXAO are "
                           "the most detailed; their fine parameters are in F1.",
      {"Off", "Multiscale GTAO", "FidelityFX CACAO", "iMMERSE MXAO"},
      [](const auto &s) { return static_cast<int>(s.Effects.AmbientOcclusion); },
      [](auto &s, int value) { s.Effects.AmbientOcclusion = static_cast<AmbientOcclusionMode>(value); }));
  {
    auto row = choice("Shadows", "Virtual shadow maps cast the scene's sun or moon light from every actor and the "
                                 "world. Resolution and bias are in F1 > Lighting.",
                      {"Off", "Virtual Shadow Maps"},
                      [](const auto &s) { return static_cast<int>(s.Effects.DirectionalShadows.Mode); },
                      [](auto &s, int value) { s.Effects.DirectionalShadows.Mode = static_cast<DirectionalShadowMode>(value); });
    row.Available = [this] { return UsesFullSceneLighting(mGraphics.Effects.SurfaceLighting); };
    row.UnavailableReason = "Available with the Modern lighting model.";
    tab.Rows.push_back(std::move(row));
  }
  tab.Rows.push_back(choice(
      "Reflections", "Screen-space reflections on water and reflective materials: Hi-Z is the fast tracer, "
                     "FidelityFX SSSR the filtered one. Water keeps its own reflections when Off.",
      {"Off", "Hi-Z SSR", "FidelityFX SSSR"}, [](const auto &s) { return static_cast<int>(s.Effects.Reflections); },
      [](auto &s, int value) { s.Effects.Reflections = static_cast<ReflectionMode>(value); }));

  tab.Rows.push_back(Heading("Style"));
  tab.Rows.push_back(choice(
      "Toon", "Cel shading: the preview bands the lit image, the PICA material mode shades the materials "
              "themselves. Bands, outlines and tints are in F1 > Lighting > Toon.",
      {"Off", "Albedo-preserving preview", "PICA material toon"},
      [](const auto &s) { return static_cast<int>(s.Effects.Toon); },
      [](auto &s, int value) { s.Effects.Toon = static_cast<ToonMode>(value); }));
  {
    Row row;
    row.Key = "Grass";
    row.Kind = RowKind::Choice;
    row.Help = "Interactive grass on the fields: more blades and a longer draw distance at each level. "
               "Placement rules, masks, wind and appearance are F1 > Grass.";
    row.Choices = {"Off", "Low", "Medium", "High", "Custom"};
    row.Read = [this] { return static_cast<int>(mGraphics.Grass.Quality); };
    row.Write = [this](int value) -> WriteResult {
      if (value == static_cast<int>(GrassQuality::Custom)) return {"Custom grass is tuned in F1 > Grass", false};
      auto settings = mGraphics;
      ApplyGrassQualityPreset(settings.Grass, static_cast<GrassQuality>(value));
      return ApplyGraphics(settings, false);
    };
    row.ChoiceAvailable = [](int value) { return value != static_cast<int>(GrassQuality::Custom); };
    row.Modified = [this] { return mGraphics.Grass.Quality != mBaseline.Grass.Quality; };
    tab.Rows.push_back(std::move(row));
  }
  {
    Row row;
    row.Key = "Distant grass cards";
    row.Kind = RowKind::Toggle;
    row.Help = "Cut-out cards replace the blades beyond the blade distance: one per cluster, one per group "
               "and one per patch without end. The blades then stop at the blade distance. Distances are "
               "F1 > Grass > Performance.";
    row.Read = [this] { return mGraphics.Grass.CardLodEnabled ? 1 : 0; };
    row.Write = [this](int value) {
      auto settings = mGraphics;
      settings.Grass.CardLodEnabled = value != 0;
      return ApplyGraphics(settings, false);
    };
    row.Modified = [this] { return mGraphics.Grass.CardLodEnabled != mBaseline.Grass.CardLodEnabled; };
    row.Available = [this] { return mGraphics.Grass.Quality != GrassQuality::Off; };
    row.UnavailableReason = "Grass is off";
    tab.Rows.push_back(std::move(row));
  }

  // UX plan WP-07: the same owner as F1 > Materials > Texture packs' "Load
  // custom textures". Presets keep texture packs, so the preset stays.
  Menu::TextureRowBindings textures;
  textures.LoadCustomTextures = [this] { return mGraphics.TexturePacks.Azahar.LoadCustomTextures; };
  textures.BaselineLoadCustomTextures = [this] { return mBaseline.TexturePacks.Azahar.LoadCustomTextures; };
  textures.SetLoadCustomTextures = [this](bool value, bool keepPreset) {
    auto settings = mGraphics;
    settings.TexturePacks.Azahar.LoadCustomTextures = value;
    return ApplyGraphics(settings, keepPreset);
  };
  Menu::AppendTextureRows(tab, textures);
  document.Tabs.push_back(std::move(tab));
}

void InGameMenu::BuildControlsTab(Menu::Document &document) {
  Menu::Tab tab;
  tab.Title = "Controls";
  const auto controlToggle = [this](std::string key, std::string help, bool NativeControlConfig::*field) {
    Row row;
    row.Key = std::move(key);
    row.Kind = RowKind::Toggle;
    row.Help = std::move(help);
    row.Read = [this, field] { return mControls.*field ? 1 : 0; };
    row.Write = [this, field](int value) {
      auto config = mControls;
      config.*field = value != 0;
      return ApplyControls(config);
    };
    row.Modified = [this, field] { return mControls.*field != NativeControlConfig{}.*field; };
    return row;
  };
  // The TopScreen rows F1 > Controls > Camera offers (Gameplay camera, C-stick
  // aiming). "Modified" compares with the standard profile, the defaults.
  const auto topScreenToggle = [this](std::string key, std::string help, bool TopScreenUiConfig::*field) {
    Row row;
    row.Key = std::move(key);
    row.Kind = RowKind::Toggle;
    row.Help = std::move(help);
    row.Read = [this, field] { return mTopScreen.*field ? 1 : 0; };
    row.Write = [this, field](int value) {
      auto config = mTopScreen;
      config.*field = value != 0;
      return ApplyTopScreen(config);
    };
    row.Modified = [this, field] { return mTopScreen.*field != TopScreenUiConfig{}.*field; };
    return row;
  };
  const auto topScreenLevel = [this](std::string key, std::string help, std::uint8_t TopScreenUiConfig::*field, int minimum,
                                     int maximum, int step, std::function<std::string(int)> format) {
    Row row;
    row.Key = std::move(key);
    row.Kind = RowKind::Number;
    row.Help = std::move(help);
    row.Minimum = minimum;
    row.Maximum = maximum;
    row.Step = step;
    row.Format = std::move(format);
    row.Read = [this, field] { return static_cast<int>(mTopScreen.*field); };
    row.Write = [this, field](int value) {
      auto config = mTopScreen;
      config.*field = static_cast<std::uint8_t>(value);
      return ApplyTopScreen(config);
    };
    row.Modified = [this, field] { return mTopScreen.*field != TopScreenUiConfig{}.*field; };
    return row;
  };

  tab.Rows.push_back(Heading("Devices"));
  tab.Rows.push_back(controlToggle("Keyboard", "The keyboard drives the game.", &NativeControlConfig::KeyboardEnabled));
  tab.Rows.push_back(controlToggle("Mouse", "The mouse aims and drives its bound buttons.", &NativeControlConfig::MouseEnabled));
  tab.Rows.push_back(controlToggle("Controller", "The selected game controller drives the game.", &NativeControlConfig::ControllerEnabled));
  tab.Rows.push_back(controlToggle("Capture mouse", "Hides and locks the pointer while the mouse is used in gameplay.",
                                   &NativeControlConfig::CaptureMouseInGameplay));
  {
    // The same choice as F1 > Controls > Devices > Controller > Rumble (the
    // controls owner keeps it).
    Row row;
    row.Key = "Rumble";
    row.Kind = RowKind::Choice;
    row.Help = "The active controller rumbles when Link takes damage or lands hard. The 3DS has no rumble, so it "
               "is Off unless you choose it; a controller without a rumble motor stays still.";
    for (std::size_t index = 0; index < ThreeDsRecomp::Input::kRumbleStrengthCount; ++index)
      row.Choices.emplace_back(ThreeDsRecomp::Input::RumbleStrengthLabel(static_cast<NativeRumbleStrength>(index)));
    row.Read = [this] { return static_cast<int>(mControls.Rumble); };
    row.Write = [this](int value) {
      auto config = mControls;
      config.Rumble = static_cast<NativeRumbleStrength>(value);
      return ApplyControls(config);
    };
    row.Modified = [this] { return mControls.Rumble != NativeRumbleStrength::Off; };
    tab.Rows.push_back(std::move(row));
  }
  {
    // The same choice as F1 > Controls > Devices > Button prompts (the
    // controls owner keeps it).
    Row row;
    row.Key = "Button prompts";
    row.Kind = RowKind::Choice;
    row.Help = "The buttons this menu and its help show. Automatic follows the device you used last: the pad in "
               "your hands (Xbox, PlayStation, Nintendo, Steam Deck or generic labels), the keyboard, or touch.";
    for (std::size_t index = 0; index < ThreeDsRecomp::Input::kButtonPromptsCount; ++index)
      row.Choices.emplace_back(ThreeDsRecomp::Input::ButtonPromptsLabel(static_cast<NativeButtonPrompts>(index)));
    row.Read = [this] { return static_cast<int>(mControls.ButtonPrompts); };
    row.Write = [this](int value) {
      auto config = mControls;
      config.ButtonPrompts = static_cast<NativeButtonPrompts>(value);
      return ApplyControls(config);
    };
    row.Modified = [this] { return mControls.ButtonPrompts != NativeButtonPrompts::Automatic; };
    tab.Rows.push_back(std::move(row));
  }
  if (mOwners.NativeButtonOverlay) {
    Row row;
    row.Key = "Native button labels";
    row.Kind = RowKind::Choice;
    row.Help = "Controller glyphs on the native MM3D HUD and prompts. Original 3DS and touch keep native artwork.";
    row.Choices = {"Controller", "Original 3DS"};
    row.Read = [this] { return mControls.NativeButtonLabels ? 0 : 1; };
    row.Write = [this](int value) {
      auto config = mControls;
      config.NativeButtonLabels = value == 0;
      return ApplyControls(config);
    };
    row.Modified = [this] { return !mControls.NativeButtonLabels; };
    tab.Rows.push_back(std::move(row));
  }
  {
    Row row;
    row.Key = "Control preset";
    row.Kind = RowKind::Choice;
    row.Help = "Applies a complete set of bindings. Custom is what any edited binding becomes; bindings are "
               "edited in F1 > Controls, which keeps the selected controller and its calibration.";
    row.Choices = {"Keyboard", "Keyboard + mouse", "Controller", "Custom"};
    row.Read = [this] { return static_cast<int>(mControls.Profile); };
    row.Write = [this](int value) -> WriteResult {
      if (value == static_cast<int>(NativeControlProfile::Custom)) return {"Custom is the result of editing a binding in F1", false};
      const auto previous = mControls;
      auto config = NativeControlPreset(static_cast<NativeControlProfile>(value));
      config.PreferredControllerGuid = previous.PreferredControllerGuid;
      config.PreferredControllerSerial = previous.PreferredControllerSerial;
      config.CalibrationControllerGuid = previous.CalibrationControllerGuid;
      config.CalibrationControllerSerial = previous.CalibrationControllerSerial;
      config.GyroscopeBiasDegreesPerSecond = previous.GyroscopeBiasDegreesPerSecond;
      config.AccelerometerNeutral = previous.AccelerometerNeutral;
      config.ButtonPrompts = previous.ButtonPrompts;
      config.NativeButtonLabels = previous.NativeButtonLabels;
      config.Rumble = previous.Rumble;
      config.QuickPutAway = previous.QuickPutAway;
      config.RollDash = previous.RollDash;
      return ApplyControls(config);
    };
    row.ChoiceAvailable = [](int value) { return value != static_cast<int>(NativeControlProfile::Custom); };
    tab.Rows.push_back(std::move(row));
  }

#if defined(__ANDROID__)
  // The touch overlay owns and saves these; the rows ask it for changes.
  {
    using ThreeDsRecomp::Input::OverlayTouchSettings;
    using ThreeDsRecomp::Input::TouchOverlayValues;
    const auto present = [] { return OverlayTouchSettings().Present(); };
    const auto overlayToggle = [&](std::string key, std::string help, bool TouchOverlayValues::*field) {
      Row row;
      row.Key = std::move(key);
      row.Kind = RowKind::Toggle;
      row.Help = std::move(help);
      row.Read = [field] { return OverlayTouchSettings().Values().*field ? 1 : 0; };
      row.Write = [field](int value) -> WriteResult {
        auto values = OverlayTouchSettings().Values();
        values.*field = value != 0;
        OverlayTouchSettings().Request(values);
        return {};
      };
      row.Modified = [field] { return OverlayTouchSettings().Values().*field != TouchOverlayValues{}.*field; };
      row.Available = present;
      row.UnavailableReason = "The touch controls have not started";
      return row;
    };
    const auto overlayNumber = [&](std::string key, std::string help, int TouchOverlayValues::*field, int minimum,
                                   int maximum, int step) {
      Row row;
      row.Key = std::move(key);
      row.Kind = RowKind::Number;
      row.Help = std::move(help);
      row.Minimum = minimum;
      row.Maximum = maximum;
      row.Step = step;
      row.Format = Percent;
      row.Read = [field] { return OverlayTouchSettings().Values().*field; };
      row.Write = [field](int value) -> WriteResult {
        auto values = OverlayTouchSettings().Values();
        values.*field = value;
        OverlayTouchSettings().Request(values);
        return {};
      };
      row.Modified = [field] { return OverlayTouchSettings().Values().*field != TouchOverlayValues{}.*field; };
      row.Available = present;
      row.UnavailableReason = "The touch controls have not started";
      return row;
    };
    const auto overlayAction = [&](std::string key, std::string help, void (*request)(), std::string done) {
      Row row;
      row.Key = std::move(key);
      row.Kind = RowKind::Action;
      row.Help = std::move(help);
      row.Activate = [request, done]() -> WriteResult {
        request();
        return {done, false};
      };
      row.Available = present;
      row.UnavailableReason = "The touch controls have not started";
      return row;
    };
    tab.Rows.push_back(Heading("Touch controls"));
    tab.Rows.push_back(overlayToggle("Touch controls", "Shows the on-screen controls over the game.",
                                     &TouchOverlayValues::Visible));
    tab.Rows.push_back(overlayNumber("Opacity", "How opaque the on-screen controls are.",
                                     &TouchOverlayValues::OpacityPercent, 0, 100, 5));
    tab.Rows.push_back(overlayNumber("Size", "The on-screen controls' size.", &TouchOverlayValues::SizePercent, 50, 200,
                                     10));
    tab.Rows.push_back(overlayToggle("Vibration", "A short vibration when a control is pressed.",
                                     &TouchOverlayValues::Vibration));
    tab.Rows.push_back(overlayToggle("Hide with a controller",
                                     "Hides the on-screen controls while a game controller is used; a touch shows them.",
                                     &TouchOverlayValues::HideWithController));
    if (mOwners.TopScreen)
      tab.Rows.push_back(topScreenToggle("Game HUD on the controls",
                                         "Draws the HUD's own buttons and D-pad inside the on-screen controls and "
                                         "moves the minimap to the top-right corner.",
                                         &TopScreenUiConfig::TouchLayout));
    tab.Rows.push_back(overlayAction(
        "Edit layout", "Close the menu, then drag the controls; Done keeps the layout, Reset restores the default.",
        [] { OverlayTouchSettings().RequestLayoutEditing(); }, "Close the menu to edit the layout"));
    tab.Rows.push_back(overlayAction("Reset layout", "Puts every on-screen control back in its default place.",
                                     [] { OverlayTouchSettings().RequestLayoutReset(); }, "Layout reset"));
  }
#endif

  tab.Rows.push_back(Heading("Aiming"));
  {
    Row row;
    row.Key = "Aim source";
    row.Kind = RowKind::Choice;
    row.Help = "What moves the first-person aim: the mouse, the right stick, the controller's motion sensors, "
               "or Automatic, which follows the device in use.";
    for (int source = 0; source <= static_cast<int>(NativeMotionSource::Automatic); ++source) {
      // The configuration's lowercase names, capitalised like the other values.
      std::string label = NativeMotionSourceName(static_cast<NativeMotionSource>(source));
      if (!label.empty()) label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
      row.Choices.push_back(std::move(label));
    }
    row.Read = [this] { return static_cast<int>(mControls.NativeAimSource); };
    row.Write = [this](int value) {
      auto config = mControls;
      config.NativeAimSource = static_cast<NativeMotionSource>(value);
      return ApplyControls(config);
    };
    row.Modified = [this] { return mControls.NativeAimSource != NativeControlConfig{}.NativeAimSource; };
    tab.Rows.push_back(std::move(row));
  }
  tab.Rows.push_back(controlToggle("Invert aim X", "Mirrors the horizontal aim.", &NativeControlConfig::NativeAimInvertX));
  tab.Rows.push_back(controlToggle("Invert aim Y", "Mirrors the vertical aim.", &NativeControlConfig::NativeAimInvertY));

  if (mOwners.TopScreen) {
    tab.Rows.push_back(Heading("Camera"));
    tab.Rows.push_back(topScreenToggle("Gameplay camera", "The right stick orbits the camera around Link during gameplay (the free camera).",
                                       &TopScreenUiConfig::FreeCameraEnabled));
    tab.Rows.push_back(topScreenLevel("Gameplay camera speed", "How fast the gameplay camera turns.", &TopScreenUiConfig::FreeCameraSpeedLevel,
                                      0, 6, 1, [](int value) { return std::to_string(value + 1) + " / 7"; }));
    {
      Row row;
      row.Key = "Gameplay camera smoothing";
      row.Kind = RowKind::Choice;
      row.Help = "Smooths the gameplay camera's response to the stick.";
      row.Choices = {"Off", "Light", "Medium", "Default", "Heavy"};
      row.Read = [this] { return static_cast<int>(mTopScreen.FreeCameraSmoothing); };
      row.Write = [this](int value) {
        auto config = mTopScreen;
        config.FreeCameraSmoothing = static_cast<TopScreenFreeCameraSmoothing>(value);
        return ApplyTopScreen(config);
      };
      row.Modified = [this] { return mTopScreen.FreeCameraSmoothing != TopScreenUiConfig{}.FreeCameraSmoothing; };
      tab.Rows.push_back(std::move(row));
    }
    tab.Rows.push_back(topScreenToggle("Invert gameplay camera X", "Mirrors the gameplay camera's horizontal turn.",
                                       &TopScreenUiConfig::FreeCameraInvertX));
    tab.Rows.push_back(topScreenToggle("Invert gameplay camera Y", "Mirrors the gameplay camera's vertical turn.",
                                       &TopScreenUiConfig::FreeCameraInvertY));
    tab.Rows.push_back(topScreenLevel("Camera zoom", "The gameplay camera's distance from Link; 100% is the game's own.",
                                      &TopScreenUiConfig::CameraZoomPercent, kTopScreenCameraZoomMinimum,
                                      kTopScreenCameraZoomMaximum, 5, Percent));
    tab.Rows.push_back(topScreenLevel("Camera FOV", "The gameplay camera's field of view; 100% is the game's own.",
                                      &TopScreenUiConfig::CameraFovPercent, kTopScreenCameraFovMinimum,
                                      kTopScreenCameraFovMaximum, 5, Percent));

    tab.Rows.push_back(Heading("C-Stick aiming"));
    const int aimLevels = static_cast<int>(kTopScreenCStickAimSpeeds.size());
    tab.Rows.push_back(topScreenLevel("C-Stick aim speed", "How fast the right stick aims in first person.",
                                      &TopScreenUiConfig::CStickAimSpeedLevel, 0, aimLevels - 1, 1,
                                      [aimLevels](int value) { return std::to_string(value + 1) + " / " + std::to_string(aimLevels); }));
    tab.Rows.push_back(topScreenToggle("Invert C-Stick X", "Mirrors the right stick's horizontal aim.",
                                       &TopScreenUiConfig::CStickAimInvertX));
    tab.Rows.push_back(topScreenToggle("Invert C-Stick Y", "Mirrors the right stick's vertical aim.",
                                       &TopScreenUiConfig::CStickAimInvertY));
  }
  document.Tabs.push_back(std::move(tab));
}

void InGameMenu::BuildPhotoModeTab(Menu::Document &document) {
  Menu::Tab tab;
  tab.Title = "Photo mode";
  if (!mOwners.FreeCamera || !mOwners.PhotoMode) {
    document.Tabs.push_back(std::move(tab));
    return;
  }
  tab.Rows.push_back(Heading("Camera"));
  {
    Row row;
    row.Key = "Photo camera (F6)";
    row.Kind = RowKind::Toggle;
    row.Help = "A camera detached from Link: the game draws from it and Link stays still, for this session. "
               "Close the menu and drive it with the controls listed below.";
    row.Read = [this] { return mOwners.FreeCamera->Active() ? 1 : 0; };
    row.Write = [this](int value) {
      mOwners.FreeCamera->SetActive(value != 0);
      return WriteResult{value != 0 ? "Photo camera on for this session" : "Photo camera off", false};
    };
    row.Modified = [this] { return mOwners.FreeCamera->Active(); };
    tab.Rows.push_back(std::move(row));
  }
  {
    Row row;
    row.Key = "Hide HUD";
    row.Kind = RowKind::Toggle;
    row.Help = "Hides hearts, magic, rupees, buttons, the action icon and the minimap for this session. "
               "Dialogue and menus stay.";
    row.Read = [this] { return mOwners.PhotoMode->HideHud.load(std::memory_order_relaxed) ? 1 : 0; };
    row.Write = [this](int value) {
      mOwners.PhotoMode->HideHud.store(value != 0, std::memory_order_relaxed);
      return WriteResult{value != 0 ? "HUD hidden for this session" : "HUD shown", false};
    };
    row.Modified = [this] { return mOwners.PhotoMode->HideHud.load(std::memory_order_relaxed); };
    tab.Rows.push_back(std::move(row));
  }
  {
    Row row;
    row.Key = "Photo camera speed";
    row.Kind = RowKind::Number;
    row.Help = "How fast the camera moves, from a slow glide to a fast flight. Shift and Ctrl change it while driving.";
    row.Minimum = 1;
    row.Maximum = static_cast<int>(kPhotoSpeeds.size());
    row.Step = 1;
    row.Format = [](int value) {
      return std::to_string(static_cast<int>(kPhotoSpeeds[static_cast<std::size_t>(value - 1)])) + " units/s";
    };
    row.Read = [this] { return PhotoSpeedLevel(mOwners.FreeCamera->Speed()); };
    row.Write = [this](int value) {
      mOwners.FreeCamera->SetSpeed(kPhotoSpeeds[static_cast<std::size_t>(std::clamp(value, 1, static_cast<int>(kPhotoSpeeds.size())) - 1)]);
      return WriteResult{"Speed set for this session", false};
    };
    tab.Rows.push_back(std::move(row));
  }
  {
    Row row;
    row.Key = "Back to the game's view";
    row.Kind = RowKind::Action;
    row.Help = "Returns the photo camera to where the game's camera is now.";
    row.Activate = [this] {
      mOwners.FreeCamera->ResetToGame();
      return WriteResult{"Camera reset to the game's view", false};
    };
    row.Available = [this] { return mOwners.FreeCamera->Active(); };
    row.UnavailableReason = "Turn the photo camera on first.";
    tab.Rows.push_back(std::move(row));
  }

  // The camera's controls, read from the devices themselves (not the game's
  // bindings), as oot3d_native_a32_window_frame.cpp UpdateDevFreeCamera reads
  // them.
  tab.Rows.push_back(Heading("Controls"));
  const auto info = [](std::string key, std::string text) {
    Row row;
    row.Key = std::move(key);
    row.Kind = RowKind::Info;
    row.Text = std::move(text);
    return row;
  };
  tab.Rows.push_back(info("Camera on / off", "F6"));
  tab.Rows.push_back(info("Move", "W A S D \xC2\xB7 left stick"));           // ·
  tab.Rows.push_back(info("Down / up", "Q / E \xC2\xB7 L / R shoulders"));
  tab.Rows.push_back(info("Look", "Mouse drag (any button) \xC2\xB7 right stick"));
  tab.Rows.push_back(info("Faster / slower", "Shift / Ctrl"));
  tab.Rows.push_back(info("Hide HUD", "This tab, or F1 > Photo mode"));
  document.Tabs.push_back(std::move(tab));
}

void InGameMenu::BuildGameTab(Menu::Document &document) {
  Menu::Tab tab;
  tab.Title = "Game";
  if (mOwners.TopScreen) {
    // F1 > Controls > Gameplay and the SELECT action of Shortcuts. The
    // D-pad bindings and the minimap stay in F1 with the other bindings.
    const auto topScreenToggle = [this](std::string key, std::string help, bool TopScreenUiConfig::*field) {
      Row row;
      row.Key = std::move(key);
      row.Kind = RowKind::Toggle;
      row.Help = std::move(help);
      row.Read = [this, field] { return mTopScreen.*field ? 1 : 0; };
      row.Write = [this, field](int value) {
        auto config = mTopScreen;
        config.*field = value != 0;
        return ApplyTopScreen(config);
      };
      row.Modified = [this, field] { return mTopScreen.*field != TopScreenUiConfig{}.*field; };
      return row;
    };
    tab.Rows.push_back(Heading("Gameplay"));
    tab.Rows.push_back(topScreenToggle("Quick put away", "Items can be put away immediately instead of after one second.",
                                       &TopScreenUiConfig::QuickPutAway));
    tab.Rows.push_back(topScreenToggle("Landing roll", "Roll when holding forward after a fall, as on the N64.",
                                       &TopScreenUiConfig::LandingRollFix));
    tab.Rows.push_back(topScreenToggle("Roll dash", "Hold the action button after a roll to dash.", &TopScreenUiConfig::RollDash));
    tab.Rows.push_back(topScreenToggle("Aiming reticle", "Show a reticle while aiming the bow or slingshot.",
                                       &TopScreenUiConfig::AimingReticle));
    tab.Rows.push_back(topScreenToggle("3D rain", "Rain falls in the world around the camera and stops at roofs.",
                                       &TopScreenUiConfig::Rain3d));
    {
      Row row;
      row.Key = "Rain density";
      row.Kind = RowKind::Number;
      row.Help = "How many drops the 3D rain draws.";
      row.Minimum = kTopScreenRainDensityMinimum;
      row.Maximum = kTopScreenRainDensityMaximum;
      row.Step = kTopScreenRainDensityStep;
      row.Format = Percent;
      row.Read = [this] { return static_cast<int>(mTopScreen.Rain3dDensityPercent); };
      row.Write = [this](int value) {
        auto config = mTopScreen;
        config.Rain3dDensityPercent = static_cast<std::uint16_t>(value);
        return ApplyTopScreen(config);
      };
      row.Available = [this] { return mTopScreen.Rain3d; };
      row.UnavailableReason = "Turn 3D rain on first.";
      row.Modified = [this] { return mTopScreen.Rain3dDensityPercent != TopScreenUiConfig{}.Rain3dDensityPercent; };
      tab.Rows.push_back(std::move(row));
    }
    {
      Row row;
      row.Key = "SELECT button";
      row.Kind = RowKind::Choice;
      row.Help = "What the SELECT button does: open the Save screen, or show and hide the minimap.";
      row.Choices = {"Open Save screen", "Toggle minimap"};
      row.Read = [this] { return static_cast<int>(mTopScreen.SelectAction); };
      row.Write = [this](int value) {
        auto config = mTopScreen;
        config.SelectAction = static_cast<TopScreenSelectAction>(value);
        return ApplyTopScreen(config);
      };
      row.Modified = [this] { return mTopScreen.SelectAction != TopScreenUiConfig{}.SelectAction; };
      tab.Rows.push_back(std::move(row));
    }
  }
  else if (mOwners.TitleGameplay.Any() && mOwners.Controls) {
    // The rows the title implements itself (MM3D), kept by the controls owner
    // so F1 > Controls > Gameplay shows the same state.
    tab.Rows.push_back(Heading("Gameplay"));
    if (mOwners.TitleGameplay.QuickPutAway) {
      Row row;
      row.Key = "Quick put away";
      row.Kind = RowKind::Toggle;
      row.Help = "Items can be put away immediately instead of after the native cooldown.";
      row.Read = [this] { return mControls.QuickPutAway ? 1 : 0; };
      row.Write = [this](int value) {
        auto config = mControls;
        config.QuickPutAway = value != 0;
        return ApplyControls(config);
      };
      row.Modified = [this] { return mControls.QuickPutAway != NativeControlConfig{}.QuickPutAway; };
      tab.Rows.push_back(std::move(row));
    }
    if (mOwners.TitleGameplay.RollDash) {
      Row row;
      row.Key = "Roll dash";
      row.Kind = RowKind::Toggle;
      row.Help = "Holding A after a roll keeps running at the faster dash speed.";
      row.Read = [this] { return mControls.RollDash ? 1 : 0; };
      row.Write = [this](int value) {
        auto config = mControls;
        config.RollDash = value != 0;
        return ApplyControls(config);
      };
      row.Modified = [this] { return mControls.RollDash != NativeControlConfig{}.RollDash; };
      tab.Rows.push_back(std::move(row));
    }
  }

  if (mOwners.Language && !mOwners.Language->Available().empty()) {
    tab.Rows.push_back(Heading("Language"));
    Row row;
    row.Key = "Game language";
    row.Kind = RowKind::Choice;
    row.Help = "The game's text and voice language. It applies at the next full start of the game.";
    for (const auto &language : mOwners.Language->Available()) row.Choices.push_back(LanguageName(language.Label));
    row.Read = [this] { return LanguageIndex(*mOwners.Language); };
    row.Write = [this](int value) -> WriteResult {
      const auto &available = mOwners.Language->Available();
      if (value < 0 || value >= static_cast<int>(available.size())) return {"Unknown language", true};
      if (!mOwners.Language->Select(available[static_cast<std::size_t>(value)].Code)) {
        return {"Not saved: " + mOwners.Language->Error(), true};
      }
      if (mOwners.Language->Selected() != mOwners.Language->BootLanguage()) return {"Saved. Restart the game to apply it.", false};
      return {};
    };
    row.Modified = [this] { return mOwners.Language->Selected() != mOwners.Language->BootLanguage(); };
    tab.Rows.push_back(std::move(row));
  }

  if (mOwners.Audio) {
    // F1 > Game > Audio's settings, through the host audio policy.
    Menu::AudioRowBindings audio;
    audio.Volume = [this] { return mOwners.Audio->Settings().MasterVolume; };
    audio.SetVolume = [this](int value) {
      auto settings = mOwners.Audio->Settings();
      settings.MasterVolume = value;
      return ApplyAudio(settings, true);
    };
    audio.Muted = [this] { return mOwners.Audio->Settings().Muted; };
    audio.SetMuted = [this](bool value) {
      auto settings = mOwners.Audio->Settings();
      settings.Muted = value;
      return ApplyAudio(settings, !value);
    };
#if !defined(__ANDROID__)
    // An Android activity pauses in the background instead.
    audio.MuteWhenUnfocused = [this] { return mOwners.Audio->Settings().MuteWhenUnfocused; };
    audio.SetMuteWhenUnfocused = [this](bool value) {
      auto settings = mOwners.Audio->Settings();
      settings.MuteWhenUnfocused = value;
      return ApplyAudio(settings, false);
    };
#endif
    Menu::AppendAudioRows(tab, audio);
  }

  if (mOwners.Savestates) {
    tab.Rows.push_back(Heading("Save states"));
    const auto action = [this](std::string key, std::string help, SavestateRequestKind kind, bool withSettings) {
      Row row;
      row.Key = std::move(key);
      row.Kind = RowKind::Action;
      row.Help = std::move(help);
      row.Activate = [this, kind, withSettings] {
        mOwners.Savestates->Request({kind, withSettings, {}});
        // The game is held while the menu is open: a loaded state shows once
        // the menu closes, so loading resumes the game at once.
        if (kind == SavestateRequestKind::Load) mModel.Close();
        return WriteResult{kind == SavestateRequestKind::Save ? "Saving the state" : "Loading the last state", false};
      };
      return row;
    };
    tab.Rows.push_back(action("Save state (F5)", "Saves the game moment to a new file in the save-state folder.",
                              SavestateRequestKind::Save, false));
    tab.Rows.push_back(action("Save state + settings", "Saves the game moment with the current host settings beside it.",
                              SavestateRequestKind::Save, true));
    tab.Rows.push_back(action("Load last state (F8)", "Loads the most recent save state and resumes the game.",
                              SavestateRequestKind::Load, false));
    tab.Rows.push_back(action("Load last state + settings",
                              "Loads the most recent save state, applies the settings it carries and resumes the game.",
                              SavestateRequestKind::Load, true));
  }

  // The session: F1 for everything this menu has no row for, and quitting.
  const auto &host = mOwners.Host;
  if (host.OpenAdvancedSettings) tab.Rows.push_back(Heading("Session"));
  if (host.OpenAdvancedSettings) {
    Row row;
    row.Key = "Advanced settings (F1)";
    row.Kind = RowKind::Action;
    row.Help = "Opens F1, the window with every setting (grass rules, materials, scene lights, bindings, texture "
               "packs). F1 is made for a mouse; this menu closes while it is open.";
    row.Activate = [this]() -> WriteResult {
      mOwners.Host.OpenAdvancedSettings();
      return {"Opening F1", false};
    };
    tab.Rows.push_back(std::move(row));
  }
  document.Tabs.push_back(std::move(tab));
}

void InGameMenu::UpdateDisplayConfirmation() {
  using Fast::Extension::PresentationTransactionPhase;
  auto &runtime = Fast::Extension::GraphicsSettingsRuntime::Instance();
  const auto status = runtime.PresentationStatus();
  const bool awaiting = status.Phase == PresentationTransactionPhase::AwaitingConfirmation;
  if (awaiting) {
    runtime.PresentationConfirmationVisible();
    const auto metrics = runtime.DisplayMetrics();
    std::vector<std::string> lines;
    if (metrics.OutputWidth != 0U) {
      lines.push_back("Output: " + std::to_string(metrics.OutputWidth) + " x " + std::to_string(metrics.OutputHeight));
    }
    lines.push_back("Reverting in " + std::to_string((status.RemainingMilliseconds + 999U) / 1000U) + " seconds");
    if (!mConfirmationModal) {
      Menu::Modal modal;
      modal.Title = "Keep display settings?";
      modal.ConfirmLabel = "Keep";
      modal.CancelLabel = "Revert";
      modal.OnConfirm = [this] {
        Fast::Extension::GraphicsSettingsRuntime::Instance().ConfirmPresentation();
        mConfirmationModal = false;
        Refresh();
        mModel.SetStatus("Display settings kept", false);
      };
      modal.OnCancel = [this] {
        Fast::Extension::GraphicsSettingsRuntime::Instance().RollbackPresentation();
        mConfirmationModal = false;
        Refresh();
        mModel.SetStatus("Display settings reverted", false);
      };
      modal.Lines = lines;
      mModel.SetModal(std::move(modal));
      mConfirmationModal = true;
    } else if (auto &modal = mModel.CurrentModal(); modal.has_value()) {
      modal->Lines = std::move(lines);
    }
  } else if (mConfirmationModal) {
    // Timed out or decided elsewhere.
    mConfirmationModal = false;
    mModel.SetModal(std::nullopt);
    Refresh();
    const auto rejection = runtime.LastPresentationRejection();
    if (!rejection.empty()) mModel.SetStatus("Display change reverted: " + rejection, true);
  }
}

void InGameMenu::UpdateSavestateOutcome() {
  if (!mOwners.Savestates) return;
  const auto outcome = mOwners.Savestates->LastOutcome();
  if (!outcome.has_value()) return;
  if (mSeenSavestateOutcome.has_value() && *mSeenSavestateOutcome == outcome->When) return;
  const bool first = !mSeenSavestateOutcome.has_value();
  mSeenSavestateOutcome = outcome->When;
  if (!first) mModel.SetStatus(outcome->Message, !outcome->Success);
}

void InGameMenu::Update(const InGameMenuHostInput &input, bool hostGuiOwnsInput, double elapsedSeconds) {
  const bool toggle = input.Toggle && !mToggleHeld;
  mToggleHeld = input.Toggle;
  if (hostGuiOwnsInput) {
    if (mModel.IsOpen()) mModel.Close();
    mConfirmationModal = false;
    Fast::Extension::DeferDisplayConfirmation(false);
    return;
  }
  if (toggle) {
    if (mModel.CardOnly()) {
      mModel.DismissCard();
    } else if (mModel.IsOpen()) {
      mModel.Close();
    } else {
      RefreshSnapshots();
      mModel.Open();
      mRefreshTimer = 0.0;
      if (mOwners.Savestates) {
        const auto outcome = mOwners.Savestates->LastOutcome();
        mSeenSavestateOutcome = outcome.has_value() ? std::optional(outcome->When) : std::nullopt;
      }
    }
  }
  // The ImGui confirmation stays away while this menu asks the question.
  Fast::Extension::DeferDisplayConfirmation(mModel.IsOpen());
  if (!mModel.IsOpen()) {
    mConfirmationModal = false;
    return;
  }
  UpdatePrompts();
  // The canvas takes the picture's shape, and the dp grows on a small screen
  // held close (a phone, a handheld): the display's physical size decides.
  if (input.PictureWidth != 0U && input.PictureHeight != 0U) {
    mCanvasWidth = kCanvasHeight * static_cast<float>(input.PictureWidth) / static_cast<float>(input.PictureHeight);
  }
  mMetrics.Dp = Menu::kDp * MenuScaleOverride().value_or(Menu::MenuDensityScale(input.PictureHeightMillimetres));
  mMetrics.Touch = mPrompts == Menu::PromptSet::Touch;
  Menu::Input held;
  held.Up = input.Up;
  held.Down = input.Down;
  held.Left = input.Left;
  held.Right = input.Right;
  held.Confirm = input.Confirm;
  held.Back = input.Back;
  held.TabPrevious = input.TabPrevious;
  held.TabNext = input.TabNext;
  // The mouse or a finger, on the canvas the menu is drawn on: the same fit
  // the UI renderer applies to the presentation picture, so the mapping is
  // the picture's and not the window's.
  Menu::Pointer pointer;
  if (input.PointerPresent) {
    const auto point = Oot3d::Renderer::MapUiPresentationPoint(
        input.PictureWidth, input.PictureHeight, mCanvasWidth, kCanvasHeight,
        input.PointerX - static_cast<float>(input.PictureX), input.PointerY - static_cast<float>(input.PictureY));
    pointer.Present = point.Inside;
    pointer.X = point.X;
    pointer.Y = point.Y;
    pointer.Pressed = input.PointerPressed;
    pointer.Wheel = input.PointerWheel;
    pointer.Touch = mMetrics.Touch;
  }
  mModel.Update(held, pointer, elapsedSeconds);
  if (!mModel.IsOpen()) {
    Fast::Extension::DeferDisplayConfirmation(false);
    return;
  }
  UpdateDisplayConfirmation();
  UpdateSavestateOutcome();
  mRefreshTimer += elapsedSeconds;
  if (mRefreshTimer >= kLiveRefreshSeconds) {
    mRefreshTimer = 0.0;
    Refresh();
  }
}

std::vector<oot3d::ui::UiPrimitive> InGameMenu::BuildPresentation() {
  std::vector<oot3d::ui::UiPrimitive> primitives;
  if (mModel.InlineValues())
    Menu::AppendGlassMenuPresentation(mModel, mCanvasWidth, kCanvasHeight, primitives);
  else
    Menu::AppendMenuPresentation(mModel, mCanvasWidth, kCanvasHeight, primitives, {}, Menu::HintsFor(mPrompts),
                                 mMetrics);
  return primitives;
}

} // namespace Oot3dNativeGame
