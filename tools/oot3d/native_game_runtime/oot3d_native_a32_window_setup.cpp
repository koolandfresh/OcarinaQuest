// Native A32 window session: setup (process image, host services, renderer, UI, initial state).
#include "triaevum_developer_overrides.h"
#include "oot3d_native_compiled_functions.h"
#include "oot3d_native_a32_window_session.h"
#include "oot3d_vr_camera.h"
#include "oot3d_vr_wheel.h"
#include "fast/vr/vr_head.h"
#include "oot3d_vr_combat.h"
#include "oot3d_vr_pause.h"
#include "oot3d_vr_sheikah_stones.h"
#include "oot3d_vr_item_get.h"
#include "oot3d_vr_dialogue.h"
#include "oot3d_vr_music.h"
#include "oot3d_vr_staff_notes.h"
#include "oot3d_vr_title_logo.h"
#include "oot3d_game_sounds.h"
#include "oot3d_native_audio_service.h"
#include "oot3d_vr_stone.h"
#include "oot3d_top_screen_ui_sheet.h"
#include "oot3d_generated_font.h"
#include "oot3d_top_screen_items_shortcuts.h"
#include "oot3d_vr_town.h"
#include "oot3d_vr_trials.h"
#include "oot3d_vr_court_wall.h"
#include "oot3d_native_a32_romfs_overlay.h"
#include "oot3d_native_a32_romfs_layers.h"
#include "oot3d_native_direct_aot.h"
#include "oot3d_title_grass_rules.h"
#include "triaevum_audio_settings_panel.h"
#include "triaevum_host_audio.h"
#include "oot3d_savestate_migration.h"
#include "fast/extension/graphics_settings_persistence.h"
#include "fast/extension/title_grass_rules_file.h"
#include "fast/renderer3ds/pica_native_fragment_binaries.h"
#include "fast/renderer3ds/title_shader_preparation.h"
#include "oot3d_native_vertex_binaries.h"
#include "oot3d/renderer/azahar_texture_pack.h"
#include "ship/config/Config.h"

#include <SDL2/SDL.h>
#include <spdlog/spdlog.h>
#include <stb_image.h>

#include <algorithm>
#include <fstream>
#include <iterator>

#if defined(__ANDROID__)
#include "android_host.h"
#endif
#include "triaevum_game_session_lock.h"

namespace Oot3dA32Window {

namespace {

std::vector<Oot3dNativeGame::Oot3dPicaPhysicalMemoryRegion>
BuildPicaMemoryRegions(
    const Oot3dNativeGame::NativeA32ProcessImageManifest &manifest) {
  std::vector<Oot3dNativeGame::Oot3dPicaPhysicalMemoryRegion> regions{
      {0x20000000U, manifest.LinearHeapBaseAddress, manifest.LinearHeapSize}};
  for (const auto &region : manifest.SystemRegions) {
    if (region.Name == "ctr_vram") {
      regions.push_back({0x18000000U, region.Address, region.MappedSize});
      break;
    }
  }
  return regions;
}

#if defined(TRIAEVUM_DEVELOPER_TOOLS)
// TRIAEVUM_A32_COVERAGE=PATH: the guest code the A32 registry does not
// translate (interpreted Thumb block entries, A32 PCs without a block), written
// as "pc,kind,count" lines when the process exits. A coverage oracle for
// function discovery: every listed PC is code the title reached in this run.
struct UntranslatedCodeLog {
  std::string Path;
  std::unordered_map<uint32_t, uint64_t> Thumb;
  std::unordered_map<uint32_t, uint64_t> Arm;
  ~UntranslatedCodeLog() {
    std::FILE *file = std::fopen(Path.c_str(), "w");
    if (file == nullptr) return;
    std::fprintf(file, "pc,kind,count\n");
    for (const auto *entries : {&Thumb, &Arm}) {
      std::vector<std::pair<uint32_t, uint64_t>> sorted(entries->begin(), entries->end());
      std::sort(sorted.begin(), sorted.end());
      for (const auto &[pc, count] : sorted)
        std::fprintf(file, "0x%08X,%s,%llu\n", pc, entries == &Thumb ? "thumb" : "arm",
                     static_cast<unsigned long long>(count));
    }
    std::fclose(file);
  }
};

void ObserveUntranslatedCode(uint32_t pc, bool thumb, void *user) {
  auto &log = *static_cast<UntranslatedCodeLog *>(user);
  ++(thumb ? log.Thumb : log.Arm)[pc];
}
#endif

#if !defined(__ANDROID__) && !defined(__SWITCH__)
// The desktop's file browser on a folder: SDL hands a file URL to the
// desktop's handler (Explorer, the Linux file manager, Finder).
bool OpenFolderInFileBrowser(const std::filesystem::path &folder, std::string *error) {
  std::error_code status;
  const auto absolute = std::filesystem::absolute(folder, status).lexically_normal();
  if (status) {
    *error = status.message();
    return false;
  }
  const auto utf8 = absolute.generic_u8string();
  std::string url = "file://";
#if defined(_WIN32)
  url += '/';
#endif
  static constexpr char kHex[] = "0123456789ABCDEF";
  for (const char8_t unit : utf8) {
    const auto c = static_cast<unsigned char>(unit);
    const bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '/' ||
                       c == '-' || c == '_' || c == '.' || c == '~' || c == ':';
    if (plain) {
      url += static_cast<char>(c);
    } else {
      url += '%';
      url += kHex[c >> 4U];
      url += kHex[c & 15U];
    }
  }
  if (SDL_OpenURL(url.c_str()) != 0) {
    *error = SDL_GetError();
    return false;
  }
  return true;
}
#endif

// VR: the HUD laid out the one way the headset's panels expect, on every device (the saved setting unchanged; the
// headset's menu does not offer these). The A ring with its word, the horseback bow's icon and Epona's carrots go to
// the wrists as parts cut from the HUD picture at the places the desktop's HUD (Optimized, 70%, margins 4 and 1) has
// them (gfx_vulkan_openxr.cpp actionRect, carrotRect), and the wrist's hearts and rupees are found there too. The
// Quest's own default, Native (100%), draws the A and the carrots elsewhere, so the cut would go through their
// middle and leave half on the panel ahead. No touch layout either: it moves the A into the touch screen's corner.
void FixVrTopScreenLayout(Oot3dNativeGame::TopScreenUiConfig &config) {
  if (!Fast::Vr::Requested()) return;
  config.TouchLayout = false;
  config.HudScale = Oot3dNativeGame::kTopScreenHudScaleOptimized;
  config.HudMarginX = 4;
  config.HudMarginY = 1;
}

} // namespace

void NativeA32WindowSession::InstallProductCrashDiagnostics() {
#if defined(OOT3D_WHOLE_AOT_PRODUCT_MODE) && defined(_WIN32)
  if (productCrashDiagnosticsInstalled) return;
  // --crash-directory (D/logs/crashes), else the earlier <save data>/crashes.
  std::string crashDiagnosticsError;
  if (!Oot3dNativeGame::InstallWholeAotCrashDiagnostics(
          launch.Routing.CrashDirectory.empty() ? saveDataDirectory / "crashes" : launch.Routing.CrashDirectory,
          &crashDiagnosticsError)) {
    throw std::runtime_error("whole-AOT crash diagnostics failed: " +
                             crashDiagnosticsError);
  }
  productCrashDiagnosticsInstalled = true;
#endif
}

void NativeA32WindowSession::Setup() {
  if (launch.Host.Renderer != "opengl" &&
      launch.Host.Renderer != "nri" &&
      launch.Host.Renderer != "vulkan") {
    throw std::runtime_error(
        "the native process requires the OpenGL or NRI/Vulkan backend");
  }

  topScreenConfigRuntime =
      std::make_shared<Oot3dNativeGame::TopScreenUiConfigRuntime>(
          launch.TopScreenConfigPath, launch.TopScreenConfig);
  controlConfigRuntime =
      std::make_shared<Oot3dNativeGame::NativeControlConfigRuntime>(
          launch.ControlConfigPath, launch.ControlConfig);
  activeTopScreenConfig =
      topScreenConfigRuntime->Snapshot().Config;
  FixVrTopScreenLayout(activeTopScreenConfig);
#if defined(__SWITCH__)
  gSwitchUiProfile = Oot3dNativeGame::Oot3dUiProfileName(launch.UiProfile);
  gSwitchGameplayTiming =
      Oot3dNativeGame::GameplayTimingModeName(launch.GameplayTiming);
  gSwitchControlProfile = Oot3dNativeGame::NativeControlProfileName(
      controlConfigRuntime->Snapshot().Config.Profile);
  gSwitchPresentationRateHz = launch.PresentationRateHz;
  gSwitchWholeAotBlockBudget = launch.WholeAotBlockBudget;
  gSwitchPicaGeometryCacheEnabled =
      !launch.DisableOpenGlPicaGeometryCache;
#endif

  manifest = Oot3dNativeGame::LoadNativeA32ProcessImageManifest(
      launch.A32ProcessManifestPath, &error);
  if (!manifest.has_value()) {
    throw std::runtime_error(error);
  }
  titleAdapter = Oot3dNativeGame::ResolveTitleAdapter(manifest->CodeBinSha256);
  if (titleAdapter != Oot3dNativeGame::TitleAdapter::Oot3dEur &&
      launch.UiProfile == Oot3dNativeGame::Oot3dUiProfile::TopScreen) {
    throw std::runtime_error(
        "the TopScreen UI profile belongs to OoT3D EUR; run this title with --ui-profile oot3d");
  }
  std::cerr << "TRIAEVUM_TITLE_ADAPTER " << Oot3dNativeGame::TitleAdapterName(titleAdapter)
            << " code_sha256=" << manifest->CodeBinSha256 << '\n';
  titleSession = Oot3dNativeGame::CreateTitleSession(titleAdapter);
  if (titleSession) picaPresentationScheduler.SetGameplayHudClassifier(
      [title=titleSession.get()](uint32_t pc,uint32_t value) { return title->IsGameplayHud(pc,value); });
  // Before any settings load: configurations older than schema 15 take the
  // title's shipped grass source and mask rules. OoT3D's rules are keyed by
  // its own textures; another title's configuration drops an unedited copy
  // that builds installing them for every title wrote there. The removal is
  // recorded, and OoT3D restores its rules from it when it loads the same
  // file (a developer launch without --config shares one for every title).
  if (titleAdapter == Oot3dNativeGame::TitleAdapter::Oot3dEur) {
    Fast::Extension::InstallTitleGrassRuleDefaults(Oot3dNativeGame::Oot3dTitleGrassRuleDefaults());
  } else {
    Fast::Extension::InstallTitleGrassRuleDefaults(Fast::Extension::TitleGrassRuleDefaults{
        titleSession ? titleSession->GrassRuleDefaults() : std::nullopt,
        {Oot3dNativeGame::Oot3dTitleGrassRuleDefaults()}});
  }
  // Static shadow actor catalogs are keyed by the title's own actor ids.
  picaPresentationScheduler.SetStaticShadowActorPolicy(
      titleAdapter == Oot3dNativeGame::TitleAdapter::Oot3dEur ? Oot3dNativeGame::Oot3dStaticShadowActorPolicy()
      : titleSession                                          ? titleSession->StaticShadowActors()
                                                              : Oot3dNativeGame::StaticShadowActorPolicy{});
#if defined(__SWITCH__)
  WriteSwitchBootStage("manifest_loaded");
#endif

  if (!launch.ScenarioId.empty()) {
    scenarioCatalog =
        Oot3dNativeGame::LoadNativeScenarioCatalog(launch.ScenarioCatalogPath);
    const auto *recipe = Oot3dNativeGame::FindNativeScenarioRecipe(
        *scenarioCatalog, launch.ScenarioId);
    if (recipe == nullptr) {
      throw std::runtime_error("unknown structural scenario: " +
                               launch.ScenarioId);
    }
    scenarioBootstrap.emplace(scenarioCatalog->Runtime, *recipe);
    std::cout << "oot3d_native_game: structural scenario " << recipe->Id
              << " selects " << recipe->ScenePath << " entrance "
              << recipe->EntranceIndex << '\n';
  }

  if (!launch.TitleRomFsLayerPath.empty()) {
    if (titleAdapter != Oot3dNativeGame::TitleAdapter::Mm3d)
      throw std::runtime_error("Prepared MM font cannot be mounted by another title");
    // A prepared layer carries no font of its own: MM shows its own GZFX font unless an earlier
    // preparation left a coverage pack beside the layer.
    const auto fontPath = launch.TitleRomFsLayerPath.parent_path() / "font_coverage.zip";
    if (std::filesystem::is_regular_file(fontPath)) {
      hdFontsLoaded = hdFonts.Load(fontPath, &error);
      if (!hdFontsLoaded || hdFonts.NeedsBlitObserver())
        throw std::runtime_error("Prepared MM GZFX font unavailable: " + error);
    }
  }
  if (titleAdapter == Oot3dNativeGame::TitleAdapter::Oot3dEur) {
    // The dialogue font is drawn sharper from the game's own font and kept in the cache
    // directory. TRIAEVUM_GENERATED_FONT=0 leaves the game's own font on screen. A prepared
    // font_coverage.zip of an earlier installation is not read. A player's own font in the data
    // folder's fonts directory (fonts/ltn16.qbf) is shown in its place when it fits.
    const char *choice = std::getenv("TRIAEVUM_GENERATED_FONT");
    if (choice != nullptr && choice[0] == '0') {
      std::cerr << "TRIAEVUM HD font: off (TRIAEVUM_GENERATED_FONT=0)\n";
    } else {
      std::vector<std::string> fontLog;
      auto fonts = Oot3dNativeGame::PrepareGeneratedFonts(
          manifest->RomFsImagePath, manifest->RomFsImageOffset, manifest->RomFsImageSize,
          launch.RendererCacheDirectory.empty() ? std::filesystem::path{} : launch.RendererCacheDirectory / "fonts",
          &fontLog,
          launch.SaveDataDirectory.empty() ? std::filesystem::path{} : launch.SaveDataDirectory.parent_path() / "fonts");
      for (const auto &line : fontLog) std::cerr << "TRIAEVUM HD font: " << line << '\n';
      if (!fonts.empty()) {
        hdFontsLoaded = hdFonts.LoadGenerated(std::move(fonts), &error);
        if (!hdFontsLoaded)
          std::cerr << "TRIAEVUM HD font: drawn font refused, the game's own font is shown (" << error << ")\n";
      }
    }
  }
  if (!launch.TopScreenTextureOverridePackPath.empty()) {
    if (!topScreenTextureOverridePack.Load(
            launch.TopScreenTextureOverridePackPath, &error)) {
      throw std::runtime_error("cannot load TopScreen texture overrides: " +
                               error);
    }
    topScreenTextureOverridePackPointer = &topScreenTextureOverridePack;
#if defined(__SWITCH__)
    gSwitchTopScreen30UiAtlas =
        topScreenTextureOverridePack.FindProfileTexture(
            "oot3d/topscreen/3.0/ui_atlas") != nullptr;
#endif
  }

  picaFrontend.SetDiagnosticHistoryEnabled(false);
  picaCompositionDomain =
      Oot3dNativeGame::Oot3dPicaCompositionDomain::Unknown;
  languageSettings = std::make_shared<Oot3dNativeGame::GameLanguageSettings>(
      std::filesystem::path(launch.Host.ConfigurationPath).parent_path() / "game_language.json",
      Oot3dNativeGame::DetectGameLanguages(manifest->RomFsImagePath,
          manifest->RomFsImageOffset, manifest->RomFsImageSize, titleAdapter));
  hostConfig.SystemLanguage = languageSettings->SystemId();
  // VR's pause panel: the pause screen's own item names and descriptions (messages 0x700 + item) and
  // the songs' names, in the game's language
  {
    // ... with VR's rewrite of the game's control lines (oot3d_vr_dialogue.h), as the game's own boxes read them
    auto pauseMessages = Oot3dNativeGame::ReadOot3dMessages(
        manifest->RomFsImagePath, manifest->RomFsImageOffset, manifest->RomFsImageSize, languageSettings->Selected(),
        {{0x0700U, 0x077FU}, {0x09ADU, 0x09B9U}});
    if (Fast::Vr::Requested()) Oot3dNativeGame::ApplyVrDialogueToMessages(pauseMessages);
    Oot3dA32Window::SetVrPauseMessages(std::move(pauseMessages));
  }
  // Its sounds, the 3DS pause's own, rendered from the game's sound archive (the host plays them
  // while the panel holds the game, when the game's own audio does not run)
  if (Fast::Vr::Requested()) {
    const auto started = std::chrono::steady_clock::now();
    const auto &pauseSoundIds = Oot3dA32Window::VrPauseSoundIds();
    auto sounds = Oot3dNativeGame::ReadOot3dGameSounds(manifest->RomFsImagePath, manifest->RomFsImageOffset,
                                                       manifest->RomFsImageSize, pauseSoundIds);
    std::fprintf(stderr, "TRIAEVUM_VR pause panel: %zu of %zu sounds from the game's sound archive (%.0f ms)\n",
                 sounds.size(), pauseSoundIds.size(),
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    for (auto &[id, sound] : sounds)
      Oot3dA32Window::SetVrPauseSoundPcm(id, sound.SampleRate, sound.Channels, std::move(sound.Samples));
    // The Ocarina's instrument for Quest Status's song demo: NA_SE_OC_OCARINA's sequence run with VAR7 = 0 (the
    // Ocarina; 1-5 pick the other ocarina instruments), VAR5 = 0 (no transpose), VAR6 = 0 (no vibrato)
    if (auto ocarina = Oot3dNativeGame::ReadOot3dSoundInstrument(manifest->RomFsImagePath, manifest->RomFsImageOffset,
                                                                 manifest->RomFsImageSize, Oot3dA32Window::kVrPauseOcarinaNote,
                                                                 {{7, 0}, {5, 0}, {6, 0}})) {
      // The game's own envelope constants and its effect bus A reverb (nn::snd FxReverb set up at 0x465AA0 and
      // appended to AUX A), both read from the player's code.bin (EUR rev 0 layouts; another code.bin fails their
      // checks and leaves the demo with the approximate envelope and dry)
      std::optional<Oot3dNativeGame::NativeAudioReverbEffect> reverb;
      try {
        std::ifstream codeFile(manifest->CodeBinPath, std::ios::binary);
        const std::vector<uint8_t> codeBin{std::istreambuf_iterator<char>(codeFile), std::istreambuf_iterator<char>()};
        const auto envelope =
            Oot3dNativeGame::ParseNativeAudioEnvelopeProfile(codeBin, Oot3dNativeGame::Oot3dEurRev0AudioEnvelopeLayout());
        Oot3dNativeGame::GameEnvelopeRates rates;
        rates.AttackMultiplier = envelope.AttackMultipliers[static_cast<size_t>(std::clamp(ocarina->Attack, 0, 127))];
        rates.HoldMs = envelope.HoldTicks(static_cast<uint8_t>(std::clamp(ocarina->Hold, 0, 127)));
        rates.DecayPerMs = envelope.DecayStep(static_cast<uint8_t>(std::clamp(ocarina->Decay, 0, 127)));
        rates.SustainLevel = envelope.SustainLevels[static_cast<size_t>(std::clamp(ocarina->Sustain, 0, 127))];
        rates.ReleasePerMs = envelope.ReleaseStep(static_cast<uint8_t>(std::clamp(ocarina->Release, 0, 127)));
        rates.FloorLevel = envelope.FloorDb / envelope.LevelToDbScale;
        ocarina->GameEnvelope = rates;
        reverb = Oot3dNativeGame::ParseNativeAudioReverbEffect(codeBin, Oot3dNativeGame::Oot3dEurRev0AudioReverbLayout());
      } catch (const std::exception &error) {
        std::fprintf(stderr, "TRIAEVUM_VR pause panel: the game's envelope or reverb not read (%s)\n", error.what());
      }
      std::fprintf(stderr, "TRIAEVUM_VR pause panel: the Ocarina's instrument: %zu frames at %u Hz (loop %u..%u), root key %d, "
                   "played at key %d, ADSHR %d %d %d %d %d, sound volume %d, sends main %d effect A %d\n",
                   ocarina->Wave.Samples.size(), ocarina->Wave.Rate, ocarina->Wave.LoopStart, ocarina->Wave.LoopEnd,
                   ocarina->OriginalKey, ocarina->Key, ocarina->Attack, ocarina->Decay, ocarina->Sustain, ocarina->Hold,
                   ocarina->Release, ocarina->SoundVolume, ocarina->MainSend, ocarina->FxSendA);
      if (ocarina->GameEnvelope)
        std::fprintf(stderr, "TRIAEVUM_VR pause panel: its envelope as the game runs it: attack x%.5f/ms, hold %.0f ms, decay "
                     "%.4f dB/s to %.1f dB, release %.4f dB/s\n", ocarina->GameEnvelope->AttackMultiplier,
                     ocarina->GameEnvelope->HoldMs, ocarina->GameEnvelope->DecayPerMs * 100.0,
                     ocarina->GameEnvelope->SustainLevel / 10.0, ocarina->GameEnvelope->ReleasePerMs * 100.0);
      if (reverb)
        std::fprintf(stderr, "TRIAEVUM_VR pause panel: effect bus A reverb: %u Hz, delays %u %u %u %u %u, feedback %d %d, "
                     "diffusion %d, damping %d, gains %d (fused) %d (early), of 128\n", reverb->NativeSampleRate,
                     reverb->DelayLengths[0], reverb->DelayLengths[1], reverb->DelayLengths[2], reverb->DelayLengths[3],
                     reverb->DelayLengths[4], reverb->Feedback0, reverb->Feedback1, reverb->Diffusion, reverb->Damping,
                     reverb->WetGain, reverb->DryGain);
      Oot3dA32Window::SetVrPauseOcarina(std::move(*ocarina), std::move(reverb));
    }
    // Its stone: the file select's marble made, its triforce backdrop read
    Oot3dA32Window::BuildVrStoneTextures(manifest->RomFsImagePath, manifest->RomFsImageOffset, manifest->RomFsImageSize);
  }
  if (!launch.UiTexturePackDirectory.empty()) {
    // Forge's UI texture pack beneath the user's pack: the boot language's
    // folders, then the language-neutral textures.
    std::vector<std::filesystem::path> directories;
    for (const auto &folder :
         Oot3dNativeGame::UiTexturePackLanguageFolders(languageSettings->SystemId())) {
      const auto directory = launch.UiTexturePackDirectory / "languages" / folder;
      if (std::filesystem::is_directory(directory)) directories.push_back(directory);
    }
    directories.push_back(launch.UiTexturePackDirectory / "common");
    Oot3d::Renderer::AzaharTexturePackRuntime::Instance().SetBaseDirectories(std::move(directories));
  }
  // Optional title-owned grass authoring files. OoT3D retains its existing
  // config storage and output; titles choosing a namespace cannot overwrite
  // its sources/masks even when they share the host configuration file.
  {
    auto& file = Fast::Extension::ActiveTitleGrassRulesFile();
    file.SetPath({});
    if (titleSession && !titleSession->GrassRuleNamespace().empty()) {
      const auto config = std::filesystem::absolute(
          launch.Host.ConfigurationPath.empty() ? "oot3d_native_game.json" : launch.Host.ConfigurationPath);
      file.SetPath(config.parent_path() / "grass" / titleSession->GrassRuleNamespace() / "rules.json");
    }
  }
  // The installed game's program ID and the managed custom texture folders
  // (UX plan WP-05C), kept across every settings reconfigure; the
  // environment and the F1 folders keep their precedence. Without them (an
  // older launch profile) the folders resolve as before. The settings file's
  // folder is always named: F1 folders inside the installation are stored
  // relative to it, so a moved installation keeps them (issue #124).
  {
    std::error_code settingsError;
    const auto settingsPath = std::filesystem::path(launch.Host.ConfigurationPath);
    const auto settingsDirectory = settingsPath.empty()
                                       ? std::filesystem::path{}
                                       : std::filesystem::absolute(settingsPath, settingsError).parent_path();
    auto textureLoadDirectory = launch.Routing.TextureLoadDirectory;
#if defined(_WIN32) || defined(__ANDROID__)
    // The player's own texture pack: a folder named Textures beside the game's program (a standalone
    // headset: in the app's own files folder, beside data), read once here.
    // The pack's own folder is found in it however much of its archive was copied (a title-ID folder,
    // the whole archive), so the region a pack names its folder by does not matter. It takes the place
    // of the launch profile's folder; the VR menu's HD textures row (vr.cfg hd_textures) draws with it
    // or with the game's own textures.
    if (Fast::Vr::Requested()) {
      std::error_code dataError;
      const auto data = std::filesystem::absolute(std::filesystem::u8path(Fast::Vr::DataDirectory()), dataError);
      const auto folder = (dataError ? std::filesystem::path(".") : data.lexically_normal().parent_path()) / "Textures";
      const auto pack = Oot3d::Renderer::FindAzaharTexturePackRoot(folder);
      if (!pack.empty()) textureLoadDirectory = pack;
      Fast::Vr::SetTexturePackFound(!pack.empty());
      std::fprintf(stderr, "TRIAEVUM_VR texture pack: %s%s\n",
                   pack.empty() ? "none in " : "found in ", (pack.empty() ? folder : pack).string().c_str());
      // The player's own music files, in a folder named Music in the same place
      OpenVrMusic(folder.parent_path() / "Music");
    }
#endif
    // Azahar names texture folders by the installed title's program ID:
    // --title-id, else the one the process image's exheader carries.
    Oot3d::Renderer::AzaharTexturePackRuntime::Instance().SetHostDefaults({
        .TitleId = launch.Routing.TitleId ? launch.Routing.TitleId : manifest->ProgramId,
        .LoadDirectory = textureLoadDirectory,
        .DumpDirectory = launch.Routing.TextureDumpDirectory,
        .SettingsDirectory = settingsError ? std::filesystem::path{} : settingsDirectory,
    });
  }
  hostConfig.ResourceLimitValues = manifest->ResourceLimitValues;
  // The game's graphics heap made bigger as it starts, oot3d_vr_camera.h: the memory it may commit - the
  // resource limit's second value - raised by the same, the main heap kept the game's own size
  if (titleAdapter == Oot3dNativeGame::TitleAdapter::Oot3dEur)
    hostConfig.ResourceLimitValues[1] += GraphicsHeapExtraBytes();
  hostConfig.ResourceCurrentValues = manifest->ResourceCurrentValues;
  hostConfig.LinearHeapBaseAddress = manifest->LinearHeapBaseAddress;
  hostConfig.LinearHeapSize = manifest->LinearHeapSize;
  hostConfig.HeapBaseAddress = manifest->HeapBaseAddress;
  hostConfig.HeapSize = manifest->HeapSize;
  hostConfig.RomFsImagePath = manifest->RomFsImagePath;
  hostConfig.RomFsImageOffset = manifest->RomFsImageOffset;
  // VR's town: the Temple of Time's courtyard's collision read from it into the Market, oot3d_vr_town.h
  SetVrTownRomFs(manifest->RomFsImagePath, manifest->RomFsImageOffset);
  // VR's sword against the shield in the other hand: the shields' shapes from Link's models, oot3d_vr_combat.h
  SetTrialGuardSource(manifest->RomFsImagePath, manifest->RomFsImageOffset, manifest->RomFsImageSize);
  BuildVrShieldShapes(manifest->RomFsImagePath, manifest->RomFsImageOffset, manifest->RomFsImageSize);
  BuildVrSwordBlades(manifest->RomFsImagePath, manifest->RomFsImageOffset, manifest->RomFsImageSize);   // only the blade hits
  hostConfig.RomFsImageSize = manifest->RomFsImageSize;
  if (!launch.RomFsOverlayPath.empty()) {
    // User-enabled RomFS mods: Forge built the overlay over this exact image.
    std::ifstream image(manifest->RomFsImagePath, std::ios::binary);
    const uint64_t imageOffset = manifest->RomFsImageOffset;
    hostConfig.RomFsOverlay = Oot3dNativeGame::NativeA32RomFsOverlay::Load(
        launch.RomFsOverlayPath, manifest->RomFsImageSize,
        [&](uint64_t offset, std::span<uint8_t> bytes) {
          image.clear();
          image.seekg(static_cast<std::streamoff>(imageOffset + offset), std::ios::beg);
          image.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
          return static_cast<bool>(image);
        },
        &error);
    if (!hostConfig.RomFsOverlay) throw std::runtime_error(error);
    std::cout << "oot3d_native_game: RomFS mods active ("
              << hostConfig.RomFsOverlay->PatchCount() << " metadata patches, "
              << (hostConfig.RomFsOverlay->ViewSize() - manifest->RomFsImageSize)
              << " appended bytes)\n";
  }
  if (!launch.TitleRomFsLayerPath.empty()) {
    if (titleAdapter != Oot3dNativeGame::TitleAdapter::Mm3d)
      throw std::runtime_error("Prepared MM UI layer cannot be mounted by another title");
    std::string layerError;
    auto base = Oot3dNativeGame::OpenNativeA32HostFileRange(
        manifest->RomFsImagePath, manifest->RomFsImageOffset, manifest->RomFsImageSize, &layerError);
    if (base && hostConfig.RomFsOverlay)
      base = Oot3dNativeGame::ComposeNativeA32RomFsOverlay(base, hostConfig.RomFsOverlay);
    const std::array layers{launch.TitleRomFsLayerPath};
    auto built = base ? Oot3dNativeGame::BuildNativeA32RomFsLayers(base, layers, &layerError) : std::nullopt;
    if (!built) throw std::runtime_error("Prepared MM UI: " + layerError);
    // The composite retains its O3RO reader; only one service view is mounted.
    hostConfig.RomFsOverlay.reset();
    hostConfig.RomFsLayers = built->File;
    std::fprintf(stderr, "Prepared MM UI: %zu replaced, %zu added\n", built->ReplacedFiles, built->AddedFiles);
  }
  if (const char *overlay = Oot3dNativeGame::DeveloperOverride("TRIAEVUM_ROMFS_OVERLAY")) {
    // Development: user-supplied RomFS files laid over the title's (a
    // directory per layer mirroring RomFS paths, ';'-separated, later
    // layers winning). Installed RomFS mods (Forge's overlay) are the
    // product path; the two never combine.
    if (hostConfig.RomFsOverlay || hostConfig.RomFsLayers)
      throw std::runtime_error("TRIAEVUM_ROMFS_OVERLAY cannot combine with installed RomFS mods/title UI");
    std::vector<std::filesystem::path> layers;
    for (std::string_view rest = overlay; !rest.empty();) {
      const size_t separator = rest.find(';');
      if (const auto layer = rest.substr(0, separator); !layer.empty()) {
        layers.emplace_back(std::filesystem::u8path(layer));
      }
      rest = separator == std::string_view::npos ? std::string_view{} : rest.substr(separator + 1U);
    }
    std::string layerError;
    auto base = Oot3dNativeGame::OpenNativeA32HostFileRange(
        manifest->RomFsImagePath, manifest->RomFsImageOffset, manifest->RomFsImageSize, &layerError);
    auto built = base != nullptr
                     ? Oot3dNativeGame::BuildNativeA32RomFsLayers(base, layers, &layerError)
                     : std::nullopt;
    if (!built.has_value()) {
      throw std::runtime_error("RomFS layers: " + layerError);
    }
    hostConfig.RomFsLayers = built->File;
    std::fprintf(stderr, "RomFS layers: %zu layer(s), %zu file(s) replaced, %zu added, %zu directories added\n",
                 layers.size(), built->ReplacedFiles, built->AddedFiles, built->AddedDirectories);
  }
  // VR: the game's control lines reworded for VR (oot3d_vr_dialogue.h) and the title's "3D" lettered "VR"
  // (oot3d_vr_title_logo.h), one overlay laid over whatever view the title gets - the image alone (then an overlay
  // of its own, so the view keeps its offset and size), or with RomFS mods or layers (then a composite).
  if (titleAdapter == Oot3dNativeGame::TitleAdapter::Oot3dEur && Fast::Vr::Requested()) {
    std::string dialogueError;
    std::shared_ptr<Oot3dNativeGame::NativeA32CtrFile> view = hostConfig.RomFsLayers;
    if (!view) {
      view = Oot3dNativeGame::OpenNativeA32HostFileRange(manifest->RomFsImagePath, manifest->RomFsImageOffset,
                                                         manifest->RomFsImageSize, &dialogueError);
      if (view && hostConfig.RomFsOverlay)
        view = Oot3dNativeGame::ComposeNativeA32RomFsOverlay(view, hostConfig.RomFsOverlay);
    }
    Oot3dNativeGame::VrDialogueStats dialogue;
    Oot3dNativeGame::VrTitleLogoStats lettering;
    std::shared_ptr<const Oot3dNativeGame::NativeA32RomFsOverlay> rewrite;
    bool dialogueOn = false, staffNotes = false;
    if (view) {
      const Oot3dNativeGame::NativeA32RomFsOverlay::BaseReader reader = [&](uint64_t offset, std::span<uint8_t> bytes) {
        uint32_t read = 0;
        return view->Read(offset, bytes, &read) && read == bytes.size();
      };
      Oot3dNativeGame::VrRomFsPatches patches;
      std::vector<uint8_t> tail;
      dialogueOn =
          Oot3dNativeGame::CollectVrDialoguePatches(reader, view->Size(), patches, tail, &dialogue, &dialogueError);
      Oot3dNativeGame::CollectVrTitleLogoPatches(reader, view->Size(), patches, &lettering);
      staffNotes = Oot3dNativeGame::PaintVrStaffNotes(reader, view->Size());
      std::sort(patches.begin(), patches.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
      if (!patches.empty() || !tail.empty()) {
        rewrite = Oot3dNativeGame::NativeA32RomFsOverlay::FromMemory(view->Size(), std::move(patches), std::move(tail));
        if (!rewrite) dialogueError = "overlay patches out of range or overlapping";
      }
      dialogueOn = dialogueOn && rewrite;
    }
    if (rewrite && !hostConfig.RomFsLayers && !hostConfig.RomFsOverlay) {
      hostConfig.RomFsOverlay = rewrite;
    } else if (rewrite) {
      hostConfig.RomFsLayers = Oot3dNativeGame::ComposeNativeA32RomFsOverlay(view, rewrite);
      hostConfig.RomFsOverlay.reset();
    }
    std::fprintf(stderr,
                 "TRIAEVUM_VR dialogue: %zu messages rewritten, %zu already so, %zu left as they are (other text), "
                 "%zu absent%s%s\n",
                 dialogue.Applied, dialogue.AlreadyApplied, dialogue.Different, dialogue.Missing,
                 dialogueOn ? "" : " - not applied: ", dialogueOn ? "" : dialogueError.c_str());
    std::fprintf(stderr,
                 "TRIAEVUM_VR title lettering: \"VR\" in %zu textures, %zu left as they are (other art), %zu absent%s\n",
                 lettering.Repainted, lettering.Different, lettering.Missing,
                 rewrite || lettering.Repainted == 0U ? "" : " - not applied");
    std::fprintf(stderr, "TRIAEVUM_VR staff notes: %s\n",
                 staffNotes ? "the controller's, painted into the game's sheet" : "another sheet, the controller's drawn over it");
  }
  hostConfig.PicaFrontend = &picaFrontend;
  hostConfig.PicaCompositionDomain = &picaCompositionDomain;
  Oot3dNativeGame::Oot3dPicaCommandListCompositionProvider *titleComposition =
      titleSession ? titleSession->CompositionProvider() : nullptr;
  hostConfig.PicaCompositionProvider =
      titleComposition != nullptr ? titleComposition : &picaCompositionTracker;
  hostConfig.SaveDataDirectory =
      launch.SaveDataDirectory.empty()
          ? launch.A32ProcessManifestPath.parent_path() /
                "oot3d_native_savedata"
          : launch.SaveDataDirectory;
  saveDataDirectory = hostConfig.SaveDataDirectory;
  // Save states default to a folder beside the executable on Windows and beside
  // the save data elsewhere; --quick-state pins one file for scripted runs.
#if defined(_WIN32)
  constexpr bool kSavestatesBesideExecutable = true;
#else
  constexpr bool kSavestatesBesideExecutable = false;
#endif
  const auto configurationDirectory = std::filesystem::path(launch.Host.ConfigurationPath).parent_path();
  const auto earlierSavestates = Oot3dNativeGame::DefaultSavestateDirectory(
      kSavestatesBesideExecutable,
      std::filesystem::path(std::u8string(
          reinterpret_cast<const char8_t *>(Ship::Context::GetAppBundlePath().c_str()))),
      hostConfig.SaveDataDirectory);
  auto defaultSavestates = earlierSavestates;
  if (!launch.Routing.SavestateDirectory.empty()) {
    // The managed default (D/savestates, UX plan WP-05C): states saved in the
    // earlier default folder are copied there first, verified, never deleted.
    const auto migration = Oot3dNativeGame::MigrateLegacySavestates({
        .PreferencesPath = configurationDirectory / "savestates.json",
        .MigrationsPath = configurationDirectory / "migrations.json",
        .LegacyDirectory = earlierSavestates,
        .ManagedDirectory = launch.Routing.SavestateDirectory,
        .FixedSlot = !launch.QuickStatePath.empty(),
    });
    defaultSavestates = migration.DefaultDirectory;
    savestateMigrationMessage = std::string("save-state migration ") +
                                Oot3dNativeGame::SavestateMigrationStatusName(migration.Status) + ": " +
                                migration.Message;
    std::cerr << "TRIAEVUM_SAVESTATE_MIGRATION " << savestateMigrationMessage << '\n';
  }
  savestateLibrary = std::make_shared<Oot3dNativeGame::SavestateLibrary>(
      configurationDirectory / "savestates.json", defaultSavestates, launch.QuickStatePath);
  quickStatePath = launch.QuickStatePath.empty() ? savestateLibrary->Directory()
                                                 : launch.QuickStatePath;
  savestateCompatibility = Oot3dNativeGame::NativeA32SavestateCompatibility{
      manifest->CodeBinSha256,
      manifest->ProcessName,
      std::string(oot3d::recomp::kA32SourceSnapshotId),
  };
  hostConfig.DetailedSvcDiagnostics = launch.ExtendedDiagnostics;
  // Extended diagnostics keep every SVC event; runtime.json then lists the
  // last 4096 instead of 32 (bring-up of a title's boot sequence).
  hostConfig.RetainFullSvcHistory = launch.ExtendedDiagnostics;
  hostConfig.ProfileRuntime = launch.ProfileA32Runtime;
  // Scripted runs must not depend on the host clock: the RTC starts at
  // 2011-06-16 00:00 (the title's release) and follows the virtual clock.
  if (!launch.Host.InputTimelinePath.empty()) {
    hostConfig.FixedDateTimeMilliseconds = 3517171200000ULL;
  }
  auto &hostServices = hostServicesStorage.emplace(std::move(hostConfig));
  // Development: TRIAEVUM_IR_NO_EXTRA_HID=1 presents an Old 3DS without a
  // Circle Pad Pro (titles then run their accessory prompts).
  if (const char *noExtraHid = std::getenv("TRIAEVUM_IR_NO_EXTRA_HID");
      noExtraHid != nullptr && std::string_view(noExtraHid) == "1") {
    hostServices.SetIrExtraHidAttached(false);
  }
  // Development: TRIAEVUM_TOUCH_ANCHORS lays out a touch overlay's controls
  // on a host without one ("A=l,t,r,b;DPAD=l,t,r,b", window fractions).
  if (const char *anchors = std::getenv("TRIAEVUM_TOUCH_ANCHORS"); anchors != nullptr && *anchors != '\0') {
    if (!ThreeDsRecomp::Input::ApplyTouchAnchorList(anchors, ThreeDsRecomp::Input::OverlayTouchAnchors()))
      std::cerr << "TRIAEVUM_TOUCH_ANCHORS ignored: expected NAME=l,t,r,b;... (A B X Y ZL ZR DPAD)" << std::endl;
  }
  // Development: TRIAEVUM_SWKBD_TEXT sets the text the system software
  // keyboard returns (ASCII; default "Link").
  if (const char *keyboardText = std::getenv("TRIAEVUM_SWKBD_TEXT");
      keyboardText != nullptr && *keyboardText != '\0') {
    std::u16string text;
    for (const char *character = keyboardText; *character != '\0'; ++character) {
      text.push_back(static_cast<char16_t>(static_cast<unsigned char>(*character)));
    }
    hostServices.SetSoftwareKeyboardText(std::move(text));
  }
  frameRateContract =
      Oot3dNativeGame::ResolveNativeFrameRateContract(
          launch.GameplayTiming, launch.PresentationRateHz);
  savestateCompatibility.GameplayTiming = frameRateContract.Mode;
#if defined(__SWITCH__)
  gSwitchVisualInterpolation = frameRateContract.VisualInterpolationAllowed;
#endif
  auto &frameRatePolicy = frameRatePolicyStorage.emplace(frameRateContract);
  widescreenProjection.HdFonts = hdFontsLoaded && hdFonts.NeedsBlitObserver() ? &hdFonts : nullptr;
  widescreenProjection.FrameRatePolicy = &frameRatePolicy;
  widescreenProjection.SceneViewProbe = &sceneViewProbe;
  widescreenProjection.PlayerTimingProbe = &playerTimingProbe;
  widescreenProjection.TemporalEventLedger = &temporalEventLedger;
  if (frameRateContract.Mode ==
      Oot3dNativeGame::GameplayTimingMode::Enhanced60) {
    widescreenProjection.PlayerTemporalBridge = &playerTemporalBridge;
  }
  widescreenProjection.CollectExtendedDiagnostics = launch.ExtendedDiagnostics;
  widescreenProjection.ProfileA32Blocks = launch.ProfileA32Blocks;
  widescreenProjection.TraceA32Blocks = !launch.A32BlockTracePath.empty();
  std::vector<uint32_t> callTraceEntries;
  if (const char *callTrace = std::getenv("TRIAEVUM_A32_CALL_TRACE")) {
    char path[512] = {};
    char entries[512] = {};
    unsigned first = 0, last = 0, word = 0;
    const int fields = std::sscanf(callTrace, "%511[^,],%u,%u,%x,%511[^,]", path,
                                   &first, &last, &word, entries);
    // Optional fifth field: a file of hex code addresses (function entries)
    // to observe as hooks, for code that runs compiled; without it, run with
    // --trace-a32-blocks.
    if (fields == 5) {
      std::ifstream list(entries);
      std::string line;
      while (std::getline(list, line))
        if (!line.empty()) callTraceEntries.push_back(static_cast<uint32_t>(std::stoul(line, nullptr, 16)));
    }
    if (fields >= 3) {
      widescreenProjection.CallTrace = std::fopen(path, "wb");
      widescreenProjection.CallTraceFirstFrame = first;
      widescreenProjection.CallTraceLastFrame = last;
      widescreenProjection.CallTraceWordAddress = word;
    }
    if (widescreenProjection.CallTrace == nullptr)
      throw std::runtime_error("TRIAEVUM_A32_CALL_TRACE: expected PATH,FIRST,LAST[,WORD]");
  }
  auto &blockTraceWriter = blockTraceWriterStorage.emplace(
      launch.A32BlockTracePath, widescreenProjection);
  blockEntryHooks = std::vector<uint32_t>{
      kMtx4x4BuildFrustum,
      kMtx4x4BuildOrthographicProjectionRotated,
      kGameStateUpdate,
      Oot3dNativeGame::kOot3dPlayerUpdateEntry,
      Oot3dNativeGame::kOot3dFramePacingBeginEntry,
      Oot3dNativeGame::kOot3dFramePacingDecisionEntry,
      Oot3dNativeGame::kOot3dFramePacingCommitEntry,
      Oot3dNativeGame::kOot3dMeshCommandPacketSubmitEntry,
  };
  // VR mode: the main camera's view submission (oot3d_vr_camera.h).
  const auto vrHooks = VrBlockEntryHooks();
  blockEntryHooks.insert(blockEntryHooks.end(), vrHooks.begin(), vrHooks.end());
  // VR leaves out the Sheikah Stones: oot3d_vr_sheikah_stones.h
  const auto sheikahStoneHooks = VrSheikahStoneHooks();
  blockEntryHooks.insert(blockEntryHooks.end(), sheikahStoneHooks.begin(), sheikahStoneHooks.end());
  // VR's received item in front of the head and the Gold Skulltula token's message: oot3d_vr_item_get.h
  const auto itemGetHooks = VrItemGetHooks();
  blockEntryHooks.insert(blockEntryHooks.end(), itemGetHooks.begin(), itemGetHooks.end());
  // The game's graphics heap made bigger as it starts, every mode: oot3d_vr_camera.h
  const auto graphicsHeapHooks = GraphicsHeapHooks();
  blockEntryHooks.insert(blockEntryHooks.end(), graphicsHeapHooks.begin(), graphicsHeapHooks.end());
  const auto actorVisibilityHooks =
      Oot3dNativeGame::NativeActorVisibilityHookPcs();
  blockEntryHooks.insert(blockEntryHooks.end(), actorVisibilityHooks.begin(),
                         actorVisibilityHooks.end());
  // Object bank extension (any UI profile): the block policy raises an
  // observable exit at these entries while the extension is active.
  const auto objectBankHooks = Oot3dNativeGame::ObjectBankExtension::HookPcs();
  blockEntryHooks.insert(blockEntryHooks.end(), objectBankHooks.begin(),
                         objectBankHooks.end());
  const auto rainHooks = Oot3dNativeGame::TopScreenRainAdapter::HookPcs();
  blockEntryHooks.insert(blockEntryHooks.end(), rainHooks.begin(), rainHooks.end());
  widescreenProjection.ActorVisibility.Diagnostics =
      std::getenv("OOT3D_ACTOR_VISIBILITY_DIAGNOSTICS") != nullptr;
  picaCompositionHooks =
      Oot3dNativeGame::Oot3dNativePicaCompositionHookPcs();
  blockEntryHooks.insert(blockEntryHooks.end(),
                         picaCompositionHooks.begin(),
                         picaCompositionHooks.end());
  if (widescreenProjection.PlayerTemporalBridge != nullptr) {
    const auto temporalHooks =
        Oot3dNativeGame::NativeA32PlayerTemporalHookPcs();
    blockEntryHooks.insert(blockEntryHooks.end(), temporalHooks.begin(),
                           temporalHooks.end());
  }
  typedGameplayObservableExitHooks =
      Oot3dNativeGame::Oot3dTypedGameplayObservableExitPoints();
#if !defined(OOT3D_WHOLE_AOT_PRODUCT_MODE)
  blockEntryHooks.insert(blockEntryHooks.end(),
                         typedGameplayObservableExitHooks.begin(),
                         typedGameplayObservableExitHooks.end());
#endif
  const auto &uiLifecycleEntries =
      Oot3dNativeGame::Oot3dNativeUiLifecycleBridge::GuestEntryPoints();
  blockEntryHooks.insert(blockEntryHooks.end(), uiLifecycleEntries.begin(),
                         uiLifecycleEntries.end());
  if (launch.UiProfile == Oot3dNativeGame::Oot3dUiProfile::TopScreen) {
    const std::array topScreenHooks{
        Oot3dNativeGame::kTopScreenQuestMaterializedHook,
        Oot3dNativeGame::kTopScreenQuestSubmitModelsHook,
        Oot3dNativeGame::kTopScreenQuestDrawHook,
        0x00300588U,
        0x002FEABCU,
        0x00311364U,
        kPauseProjectionPrepare,
        kPauseUiDraw,
        kPauseUiDrawReturn,
        kPauseRendererVisibilityNativeDraw,
        kPauseIconBuild};
    // Texture payloads are patched when the native pause owner has loaded
    // them, before its update can submit HUD or pause draws.
    blockEntryHooks.push_back(kPauseUiUpdate);
    blockEntryHooks.insert(blockEntryHooks.end(), topScreenHooks.begin(),
                           topScreenHooks.end());
    const std::array topScreenSourcePortHooks{
        kMessageWindowDraw,
        kMessageWindowEntriesDrawn,
        kPauseTouchButtonsDrawCall,
        kPauseTouchButtonsTouchBranch,
        kPauseLowerScreenBlock,
        kPauseDungeonMapCursorInput,
        kPauseSceneDimBranch,
        kPauseUiNativeUpdateCall,
        kPauseProjectionPrepareCall,
        kPauseAlternateViewportDrawCall,
        kPauseConditionalDrawCall,
        kPauseRoutedCommandCallA,
        kPauseRoutedCommandCallB,
        kPauseOverlayViewportDrawCall,
        kPauseAlternateRendererUpdateCall,
        kPauseSceneSevenDrawCall,
        kPauseSceneViewportDrawCall,
        kPauseSceneFiveDrawCall,
        Oot3dNativeGame::kTopScreenSystemPageBoundary,
        kPauseTouchButtonsHeldDownQuery,
        kPauseTouchCoordinateUpdateCall,
        kPauseRendererVisibilityCall,
        kPauseControllerDrawCall,
        kTopScreenCameraNormal1Scalar,
        kTopScreenCameraFovScalar,
        kTopScreenCameraUpdateEntry,
        kTopScreenCameraUpdatePatchSite,
        kTopScreenGameplayCompositionPrefix,
        Oot3dNativeGame::kTopScreenPageProjectionUploadCall,
        Oot3dNativeGame::kTopScreenItemsPageDrawCall,
        Oot3dNativeGame::kTopScreenItemsCursorDrawCallA,
        Oot3dNativeGame::kTopScreenItemsCursorDrawCallB,
        Oot3dNativeGame::kTopScreenItemsUpdateBoundary,
        Oot3dNativeGame::kTopScreenItemsShortcutCursorBoundary,
        Oot3dNativeGame::kTopScreenGearModelDrawCall,
        Oot3dNativeGame::kTopScreenViewModelTransformBlock,
    };
    blockEntryHooks.insert(blockEntryHooks.end(),
                           topScreenSourcePortHooks.begin(),
                           topScreenSourcePortHooks.end());
    const auto reframedFileHooks = Oot3dNativeGame::TopScreenReframedFileSelect::HookPcs();
    blockEntryHooks.insert(blockEntryHooks.end(), reframedFileHooks.begin(),
                           reframedFileHooks.end());
    for (const auto &contract :
         Oot3dNativeGame::TopScreenVerifiedControlFlowContracts()) {
      blockEntryHooks.push_back(contract.Entry);
    }
    for (const auto &contract :
         Oot3dNativeGame::TopScreenVerifiedFloatLoadContracts()) {
      blockEntryHooks.push_back(contract.Entry);
    }
    for (const auto pc : Oot3dNativeGame::TopScreenDungeonMapIconCoordinateSites())
      blockEntryHooks.push_back(pc);
    const auto itemHooks = Oot3dNativeGame::TopScreenItemDispatchEntries();
    blockEntryHooks.insert(blockEntryHooks.end(), itemHooks.begin(), itemHooks.end());
    blockEntryHooks.push_back(Oot3dNativeGame::kTopScreenInputUpdateBoundary);
    const auto gameplayHooks = Oot3dNativeGame::TopScreenGameplayRuntime::HookPcs();
    blockEntryHooks.insert(blockEntryHooks.end(), gameplayHooks.begin(), gameplayHooks.end());
  }
  if (launch.ExtendedDiagnostics) {
    const std::array diagnosticHooks{
        kEnMagInit,
        kEnMagUpdate,
        kEnMagDraw,
        kPauseUiUpdate,
        kPauseUiDraw,
        kFileSelectUpdate,
        kFileSelectInit,
        kFileChooseInit,
        kPlayTransitionUpdate,
        kFileSelectActivate,
        kBlockingQueuePop,
        kBlockingQueuePush,
        kRendererCommandQueueProcessPending,
        kBlockingQueueTryPush,
        kTaskQueueTakeFirstFromPriority,
        kTaskQueueEnqueuePriorityNode,
        kTaskQueueWorkerDrainPriorityNodes,
        kNngxP3dCallback,
        kNngxCommonInterruptHandler,
        kNngxCmdlistCompletionDispatch,
        kRendererGlobalCallbackAfterLookup,
    };
    blockEntryHooks.insert(blockEntryHooks.end(), diagnosticHooks.begin(),
                           diagnosticHooks.end());
  }
  std::sort(blockEntryHooks.begin(), blockEntryHooks.end());
  if (hdFontsLoaded && hdFonts.NeedsBlitObserver()) blockEntryHooks.push_back(Oot3dNativeGame::kNativeQbfA4Blit);
  std::sort(blockEntryHooks.begin(), blockEntryHooks.end());
  blockEntryHooks.erase(
      std::unique(blockEntryHooks.begin(), blockEntryHooks.end()),
      blockEntryHooks.end());
  if (titleAdapter != Oot3dNativeGame::TitleAdapter::Oot3dEur) {
    // Every hook above names OoT3D EUR code: another title has none.
    blockEntryHooks.clear();
    picaCompositionHooks = {};
    typedGameplayObservableExitHooks = {};
  }
  if (titleSession) {
    Oot3dNativeGame::TitleSessionHookSetup titleHooks{
        .BlockEntryHooks = blockEntryHooks,
        .PerspectiveFrustumEntry = widescreenProjection.Projection.PerspectiveFrustumEntry,
        .FrustumIsSceneView = widescreenProjection.Projection.FrustumIsSceneView,
        .SceneView = sceneViewProbe,
        .GuestClock = [this] {
          return hostServicesStorage
                     ? static_cast<std::int64_t>(hostServicesStorage->SystemTimeMicroseconds())
                     : std::int64_t{0};
        },
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
        .DevToolsTitle = &devToolsTitle,
#endif
        .FreeCamera = nativeCandidateDispatch.DevFreeCamera,
        .MessageEditsPath = launch.TitleMessageEditsPath};
    titleSession->InstallHooks(titleHooks);
    widescreenProjection.Title = titleSession.get();
  }
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
  if (const char *coverage = std::getenv("TRIAEVUM_A32_COVERAGE"); coverage != nullptr && *coverage != '\0') {
    static UntranslatedCodeLog untranslatedCode;
    untranslatedCode.Path = coverage;
    oot3d::recomp::a32::SetUntranslatedCodeObserver(&ObserveUntranslatedCode, &untranslatedCode);
    std::fprintf(stderr, "TRIAEVUM_A32_COVERAGE %s\n", coverage);
  }
#endif
  if (const char *pcDump = Oot3dNativeGame::DeveloperOverride("TRIAEVUM_A32_PC_DUMP")) {
    // Developer builds only; a malformed value is reported, never thrown.
    std::string pcDumpError;
    if (auto spec = Oot3dNativeGame::ParseA32PcDumpSpec(pcDump, &pcDumpError)) {
      widescreenProjection.PcDumpAddress = spec->Address;
      widescreenProjection.PcDumpFrame = spec->Frame;
      widescreenProjection.PcDumpDirectory = std::move(spec->Directory);
      widescreenProjection.PcDumpRanges = std::move(spec->Ranges);
      widescreenProjection.PcDumpDone = false;
      callTraceEntries.push_back(widescreenProjection.PcDumpAddress);
    } else {
      std::fprintf(stderr, "TRIAEVUM_A32_PC_DUMP ignored: %s\n", pcDumpError.c_str());
    }
  }
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
  if (const char *probe = std::getenv("TRIAEVUM_A32_PROBE"); probe != nullptr && *probe != '\0') {
    const std::string spec = probe;
    const auto comma = spec.rfind(',');
    if (comma == std::string::npos)
      throw std::runtime_error("TRIAEVUM_A32_PROBE: expected SPEC.json,OUT.jsonl");
    std::ifstream file(spec.substr(0, comma));
    if (!file) throw std::runtime_error("TRIAEVUM_A32_PROBE: cannot read " + spec.substr(0, comma));
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    readProbes = Oot3dNativeGame::A32ReadProbeSet::Parse(text);
    widescreenProjection.ReadProbeOut = std::fopen(spec.substr(comma + 1).c_str(), "w");
    if (widescreenProjection.ReadProbeOut == nullptr)
      throw std::runtime_error("TRIAEVUM_A32_PROBE: cannot write " + spec.substr(comma + 1));
    widescreenProjection.ReadProbes = &*readProbes;
    for (const uint32_t pc : readProbes->Pcs()) callTraceEntries.push_back(pc);
  }
#endif
  if (!callTraceEntries.empty()) {
    blockEntryHooks.insert(blockEntryHooks.end(), callTraceEntries.begin(), callTraceEntries.end());
    std::sort(blockEntryHooks.begin(), blockEntryHooks.end());
    blockEntryHooks.erase(std::unique(blockEntryHooks.begin(), blockEntryHooks.end()),
                          blockEntryHooks.end());
  }
#if defined(__SWITCH__)
  gSwitchBlockHookCount = blockEntryHooks.size();
  gSwitchBlockHooksSorted =
      std::is_sorted(blockEntryHooks.begin(), blockEntryHooks.end());
  gSwitchBlockHooksContainProcessEntry = std::binary_search(
      blockEntryHooks.begin(), blockEntryHooks.end(), 0x00100000U);
#endif
#if defined(OOT3D_WHOLE_AOT_PRODUCT_MODE)
  enableCompiledFunctions = true;
#else
  enableCompiledFunctions = !launch.DisableCompiledFunctions;
#endif
  wholeAotAvailable =
      Oot3dNativeGame::Oot3dWholeAotAvailable();
#if defined(OOT3D_WHOLE_AOT_PRODUCT_MODE)
  if (!wholeAotAvailable) {
    throw std::runtime_error(
        "whole-AOT product mode requires the audited generated backend");
  }
  enableWholeAot = true;
#else
  enableWholeAot = enableCompiledFunctions &&
                              !launch.DisableWholeAot &&
                              wholeAotAvailable;
#endif
  if (enableCompiledFunctions && !launch.DisableWholeAot &&
      !wholeAotAvailable) {
    std::cerr
        << "Warning: whole-AOT was requested but is not linked. "
           "Guest execution will use substantially slower fallback paths.\n";
  }
#if defined(OOT3D_WHOLE_AOT_PRODUCT_MODE)
  enableMassAot = false;
#else
  enableMassAot = enableCompiledFunctions &&
                             !launch.DisableMassAot &&
                             Oot3dNativeGame::Oot3dMassAotAvailable();
#endif
#if defined(OOT3D_WHOLE_AOT_PRODUCT_MODE)
  enableTrueAot = false;
#else
  enableTrueAot =
      enableCompiledFunctions && !launch.DisableTrueAotBlocks;
#endif
#if defined(OOT3D_WHOLE_AOT_PRODUCT_MODE)
  enableManualCompiledFunctions = true;
#else
  enableManualCompiledFunctions =
      !launch.DisableManualCompiledFunctions;
#endif
  const bool oot3dAdapter = titleAdapter == Oot3dNativeGame::TitleAdapter::Oot3dEur;
  if (!oot3dAdapter) {
    // Hand-written replacements, typed gameplay and the mass/true-AOT
    // block sets are OoT3D code; another title runs its own whole AOT.
    enableManualCompiledFunctions = false;
    enableMassAot = false;
    enableTrueAot = false;
  }
  trueAotEntries = oot3dAdapter ? Oot3dNativeGame::Oot3dTrueAotBlockEntryPoints()
                                : std::span<const uint32_t>{};
  compiledFunctionEntries =
      Oot3dNativeGame::Oot3dCompiledFunctionEntryPoints(
          enableWholeAot,
          enableCompiledFunctions && enableManualCompiledFunctions);
  typedGameplayEntries = oot3dAdapter ? Oot3dNativeGame::Oot3dTypedGameplayEntryPoints()
                                      : std::span<const uint32_t>{};
  if (enableMassAot) {
    const auto massAotEntries = Oot3dNativeGame::Oot3dMassAotBlockEntryPoints();
    nativeCandidateEntries.insert(nativeCandidateEntries.end(),
                                  massAotEntries.begin(), massAotEntries.end());
    Oot3dNativeGame::ResetOot3dMassAotStats();
  }
  if (enableCompiledFunctions) {
    nativeCandidateEntries.insert(nativeCandidateEntries.end(),
                                  typedGameplayEntries.begin(),
                                  typedGameplayEntries.end());
    nativeCandidateEntries.insert(nativeCandidateEntries.end(),
                                  compiledFunctionEntries.begin(),
                                  compiledFunctionEntries.end());
    Oot3dNativeGame::ResetOot3dTypedGameplayStats();
    Oot3dNativeGame::ResetOot3dCompiledFunctionStats();
    Oot3dNativeGame::SetOot3dCompiledFunctionProfilingEnabled(
        launch.ProfileA32Runtime);
  }
  if (enableTrueAot) {
    nativeCandidateEntries.insert(nativeCandidateEntries.end(),
                                  trueAotEntries.begin(), trueAotEntries.end());
    Oot3dNativeGame::ResetOot3dTrueAotBlockStats();
  }
#if !defined(OOT3D_WHOLE_AOT_PRODUCT_MODE)
  wholeAotObservableExitBlocks.push_back(
      Oot3dNativeGame::kOot3dMeshCommandPacketSubmitEntry);
  wholeAotObservableExitBlocks.insert(
      wholeAotObservableExitBlocks.end(), picaCompositionHooks.begin(),
      picaCompositionHooks.end());
#endif
#if !defined(OOT3D_WHOLE_AOT_PRODUCT_MODE)
  if (enableCompiledFunctions && !launch.DisableTypedGameplay) {
    wholeAotObservableExitBlocks.insert(
        wholeAotObservableExitBlocks.end(),
        typedGameplayObservableExitHooks.begin(),
        typedGameplayObservableExitHooks.end());
  }
#endif
  // Sorted TopScreen entries the product hook owns (product builds only).
  std::vector<uint32_t> productTopScreenBlocks;
  if (launch.UiProfile == Oot3dNativeGame::Oot3dUiProfile::TopScreen) {
    topScreenSourcePortBlocks = {
        kMessageWindowDraw,               kMessageWindowEntriesDrawn,
        kPauseTouchButtonsDrawCall,       kPauseTouchButtonsTouchBranch,
        kPauseTouchButtonsHeldDownQuery,
        kPauseLowerScreenBlock,           kPauseDungeonMapCursorInput,
        kPauseUiNativeUpdateCall,         kPauseProjectionPrepareCall,
        kPauseAlternateViewportDrawCall,  kPauseConditionalDrawCall,
        kPauseRoutedCommandCallA,         kPauseRoutedCommandCallB,
        kPauseOverlayViewportDrawCall,    kPauseAlternateRendererUpdateCall,
        kPauseSceneSevenDrawCall,         kPauseSceneViewportDrawCall,
        kPauseSceneFiveDrawCall,          kPauseUiDrawReturn,
        Oot3dNativeGame::kTopScreenSystemPageBoundary,
        kPauseTouchCoordinateUpdateCall,  kPauseRendererVisibilityCall,
        kPauseControllerDrawCall,         kTopScreenCameraNormal1Scalar,
        kTopScreenCameraFovScalar,
        kTopScreenCameraUpdateEntry,      kTopScreenCameraUpdatePatchSite,
        kTopScreenTitleLogoFadeHoldPrefix,
        Oot3dNativeGame::kTopScreenPageProjectionUploadCall,
        Oot3dNativeGame::kTopScreenItemsPageDrawCall,
        Oot3dNativeGame::kTopScreenItemsCursorDrawCallA,
        Oot3dNativeGame::kTopScreenItemsCursorDrawCallB,
        Oot3dNativeGame::kTopScreenItemsUpdateBoundary,
        Oot3dNativeGame::kTopScreenItemsShortcutCursorBoundary,
        Oot3dNativeGame::kTopScreenGearModelDrawCall,
        Oot3dNativeGame::kTopScreenViewModelTransformBlock,
        Oot3dNativeGame::kTopScreenQuestDrawHook,
        kPauseSceneDimBranch,
        Oot3dNativeGame::kTopScreenVisionsUpperDispatch,
        Oot3dNativeGame::kTopScreenVisionsLowerDispatch};
    const auto reframedFileSites = Oot3dNativeGame::TopScreenReframedFileSelect::HookPcs();
    topScreenSourcePortBlocks.insert(topScreenSourcePortBlocks.end(),
                                     reframedFileSites.begin(), reframedFileSites.end());
    for (const auto &contract :
         Oot3dNativeGame::TopScreenVerifiedControlFlowContracts()) {
      topScreenSourcePortBlocks.push_back(contract.Entry);
    }
    for (const auto &contract :
         Oot3dNativeGame::TopScreenVerifiedFloatLoadContracts()) {
      topScreenSourcePortBlocks.push_back(contract.Entry);
    }
    const auto mapIconSites =
        Oot3dNativeGame::TopScreenDungeonMapIconCoordinateSites();
    topScreenSourcePortBlocks.insert(topScreenSourcePortBlocks.end(),
                                    mapIconSites.begin(), mapIconSites.end());
    const auto itemEntries = Oot3dNativeGame::TopScreenItemDispatchEntries();
    topScreenSourcePortBlocks.insert(topScreenSourcePortBlocks.end(),
                                    itemEntries.begin(), itemEntries.end());
    topScreenSourcePortBlocks.push_back(kTopScreenGameplayCompositionPrefix);
    topScreenSourcePortBlocks.push_back(Oot3dNativeGame::kTopScreenInputUpdateBoundary);
    // SingleScreen 3.0 gameplay options leave compiled execution only while
    // enabled (TopScreenGameplayRuntime::ShouldObserve).
    const auto gameplayBlocks = Oot3dNativeGame::TopScreenGameplayRuntime::HookPcs();
    topScreenSourcePortBlocks.insert(topScreenSourcePortBlocks.end(),
                                    gameplayBlocks.begin(), gameplayBlocks.end());
    wholeAotObservableExitBlocks.insert(wholeAotObservableExitBlocks.end(),
                                        gameplayBlocks.begin(), gameplayBlocks.end());
    // These source ports are reached from inside large AOT regions. Make
    // their native entries observable so execution returns to the dispatcher
    // before applying the typed replacement. Keep this list sorted because
    // the whole-AOT block-entry callback uses binary_search.
    const std::array topScreenObservableExitBlocks{
        kTopScreenCameraNormal1Scalar,
        kTopScreenCameraUpdateEntry,
        kTopScreenGameplayCompositionPrefix,
        kTopScreenTitleLogoFadeHoldPrefix,
        // 3.0 0x005C91D0 skips the Quest draw in states the pause barrier
        // does not cover (pause camera, runtime scene latch).
        Oot3dNativeGame::kTopScreenQuestDrawHook,
    };
#if !defined(OOT3D_WHOLE_AOT_PRODUCT_MODE)
    wholeAotObservableExitBlocks.insert(
        wholeAotObservableExitBlocks.end(),
        topScreenObservableExitBlocks.begin(),
        topScreenObservableExitBlocks.end());
#else
    // The product runs the same TopScreen source port as developer builds:
    // every block is an observable exit of the whole-AOT graph, because the
    // product keeps whole-AOT execution through pause routes.
    wholeAotObservableExitBlocks.insert(wholeAotObservableExitBlocks.end(),
                                       topScreenObservableExitBlocks.begin(),
                                       topScreenObservableExitBlocks.end());
    wholeAotObservableExitBlocks.insert(wholeAotObservableExitBlocks.end(),
                                       topScreenSourcePortBlocks.begin(),
                                       topScreenSourcePortBlocks.end());
    productTopScreenBlocks = topScreenSourcePortBlocks;
    productTopScreenBlocks.push_back(kPauseRendererVisibilityNativeDraw);
    productTopScreenBlocks.insert(productTopScreenBlocks.end(), itemEntries.begin(),
                                  itemEntries.end());
    std::sort(productTopScreenBlocks.begin(), productTopScreenBlocks.end());
    // The whole-AOT graph reports only its block starts: a hook or resume pc
    // that is not an entry of the title module would silently never run.
    // tools/oot3d/native_a32_runtime/whole_aot_observed_sites.json makes the
    // generator start a block at each of them.
    {
      std::vector<uint32_t> required = productTopScreenBlocks;
      for (const auto &contract :
           Oot3dNativeGame::TopScreenVerifiedControlFlowContracts())
        required.push_back(contract.Target);
      for (const auto &contract :
           Oot3dNativeGame::TopScreenVerifiedFloatLoadContracts())
        required.push_back(contract.Entry + 4U);
      for (const auto pc : mapIconSites)
        required.push_back(pc + 4U);
      required.push_back(kTopScreenCameraFovScalar + 4U);
      const auto entries = Oot3dNativeGame::Oot3dWholeAotEntryPoints();
      std::vector<uint32_t> sortedEntries(entries.begin(), entries.end());
      std::sort(sortedEntries.begin(), sortedEntries.end());
      std::string missing;
      for (const uint32_t pc : required) {
        if (!std::binary_search(sortedEntries.begin(), sortedEntries.end(), pc)) {
          char text[16];
          std::snprintf(text, sizeof(text), " 0x%08X", pc);
          missing += text;
        }
      }
      if (!missing.empty())
        throw std::runtime_error(
            "the title module does not start a block at the TopScreen sites" + missing +
            "; rebuild it with whole_aot_observed_sites.json");
    }
#endif
    wholeAotObservableExitBlocks.push_back(Oot3dNativeGame::kTopScreenInputUpdateBoundary);
    wholeAotObservableExitBlocks.push_back(kPauseRendererVisibilityNativeDraw);
    wholeAotObservableExitBlocks.insert(wholeAotObservableExitBlocks.end(),
                                       itemEntries.begin(), itemEntries.end());
    nativeCandidateEntries.insert(nativeCandidateEntries.end(),
                                  topScreenSourcePortBlocks.begin(),
                                  topScreenSourcePortBlocks.end());
  }
  if (oot3dAdapter) {
    // Object bank extension, in every UI profile: its entries leave compiled
    // execution (while active) and reach the native-block dispatch. Its sites
    // (and SingleScreen's rain) name OoT3D EUR code: another title has none,
    // as for the block-entry hooks above (MM3D product F07 r15: the product
    // required them as MM title-module block starts and refused to start).
    const auto hooks = Oot3dNativeGame::ObjectBankExtension::HookPcs();
    wholeAotObservableExitBlocks.insert(wholeAotObservableExitBlocks.end(), hooks.begin(),
                                        hooks.end());
    nativeCandidateEntries.insert(nativeCandidateEntries.end(), hooks.begin(), hooks.end());
    // SingleScreen 3.0 rain, observed the same way.
    const auto rainHooks = Oot3dNativeGame::TopScreenRainAdapter::HookPcs();
    wholeAotObservableExitBlocks.insert(wholeAotObservableExitBlocks.end(), rainHooks.begin(),
                                        rainHooks.end());
    nativeCandidateEntries.insert(nativeCandidateEntries.end(), rainHooks.begin(),
                                  rainHooks.end());
#if defined(OOT3D_WHOLE_AOT_PRODUCT_MODE)
    // Hooks, resumes and native calls must start blocks of the title module.
    std::vector<uint32_t> required(hooks.begin(), hooks.end());
    const auto resumes = Oot3dNativeGame::ObjectBankExtension::ResumePcs();
    const auto calls = Oot3dNativeGame::ObjectBankExtension::NativeCallPcs();
    required.insert(required.end(), resumes.begin(), resumes.end());
    required.insert(required.end(), calls.begin(), calls.end());
    for (const auto pcs : {Oot3dNativeGame::TopScreenRainAdapter::HookPcs(),
                           Oot3dNativeGame::TopScreenRainAdapter::ResumePcs(),
                           Oot3dNativeGame::TopScreenRainAdapter::NativeCallPcs()})
      required.insert(required.end(), pcs.begin(), pcs.end());
    const auto entries = Oot3dNativeGame::Oot3dWholeAotEntryPoints();
    std::vector<uint32_t> sortedEntries(entries.begin(), entries.end());
    std::sort(sortedEntries.begin(), sortedEntries.end());
    std::string missing;
    for (const uint32_t pc : required) {
      if (!std::binary_search(sortedEntries.begin(), sortedEntries.end(), pc)) {
        char text[16];
        std::snprintf(text, sizeof(text), " 0x%08X", pc);
        missing += text;
      }
    }
    if (!missing.empty())
      throw std::runtime_error("the title module does not start a block at the object bank sites" +
                               missing + "; rebuild it with whole_aot_observed_sites.json");
#endif
  }
  std::sort(wholeAotObservableExitBlocks.begin(),
            wholeAotObservableExitBlocks.end());
  wholeAotObservableExitBlocks.erase(
      std::unique(wholeAotObservableExitBlocks.begin(),
                  wholeAotObservableExitBlocks.end()),
      wholeAotObservableExitBlocks.end());
  std::sort(nativeCandidateEntries.begin(), nativeCandidateEntries.end());
  nativeCandidateEntries.erase(
      std::unique(nativeCandidateEntries.begin(), nativeCandidateEntries.end()),
      nativeCandidateEntries.end());
  Oot3dNativeGame::ConfigureOot3dNativeA32Candidates(
      nativeCandidateEntries);
  auto &process = processStorage.emplace(
      Oot3dNativeGame::Oot3dNativeA32Registry(), hostServices);
  widescreenProjection.TraceMemory = &process.Memory();
  widescreenProjection.ActorVisibility.HostMemory = &process.Memory();
  process.Memory().EnableWriteTraceFingerprint(
      widescreenProjection.TraceA32Blocks);
  auto &uiLifecycleBridge = uiLifecycleBridgeStorage.emplace(
      process.Memory());
  uiLifecycleBridge.SetTopScreenConfig(activeTopScreenConfig);
  uiLifecycleBridge.SetVersionChoiceRevealRequired(
      launch.UiProfile == Oot3dNativeGame::Oot3dUiProfile::TopScreen);
  widescreenProjection.UiLifecycleBridge = &uiLifecycleBridge;
  widescreenProjection.PicaCompositionDomain = &picaCompositionDomain;
  widescreenProjection.PicaCompositionTracker = &picaCompositionTracker;
  widescreenProjection.TopScreenUiProfile =
      launch.UiProfile == Oot3dNativeGame::Oot3dUiProfile::TopScreen;
  widescreenProjection.TopScreenConfig = activeTopScreenConfig;
  nativeBlockEntryPcs =
      launch.ProfileA32Blocks || widescreenProjection.TraceA32Blocks
          ? std::span<const uint32_t>{}
          : std::span<const uint32_t>{blockEntryHooks};
  // The free camera outlives this reset: MM3D's camera site already holds it.
  auto devFreeCamera = std::move(nativeCandidateDispatch.DevFreeCamera);
  nativeCandidateDispatch = NativeCandidateDispatchState{
      &ApplyNativeWidescreenProjectionPolicy,
      &widescreenProjection,
      nativeBlockEntryPcs,
      Oot3dNativeGame::BuildOot3dMassAotPcFilter(nativeBlockEntryPcs,
                                                 nativeBlockEntryPcs.empty()),
      Oot3dNativeGame::BuildOot3dMassAotPcFilter(
          wholeAotObservableExitBlocks, false),
      &process.Memory(),
      {static_cast<float>(frameRateContract.NativeUpdateRate),
       &frameRatePolicy.GameplayClock().Context()},
      enableCompiledFunctions && !launch.DisableTypedGameplay,
      enableMassAot,
      enableCompiledFunctions,
      enableWholeAot,
      enableManualCompiledFunctions,
      enableTrueAot,
      launch.ProfileA32Runtime,
  };
  nativeCandidateDispatch.DevFreeCamera = std::move(devFreeCamera);
  nativeCandidateDispatch.TopScreenUiProfile =
      launch.UiProfile == Oot3dNativeGame::Oot3dUiProfile::TopScreen;
  // After the rebuild above, which would discard an earlier assignment.
  nativeCandidateDispatch.ProductTopScreenBlocks = std::move(productTopScreenBlocks);
  widescreenProjection.TopScreenInput =
      &nativeCandidateDispatch.TopScreenInput;
  widescreenProjection.TopScreenInputClock =
      &nativeCandidateDispatch.TopScreenInputClock;
  widescreenProjection.ObservedExitPc = &nativeCandidateDispatch.ObservedExitPc;
  nativeCandidateDispatch.TopScreenPausePageRedrawActive =
      &widescreenProjection.TopScreenPausePageRedrawActive;
  widescreenProjection.TopScreenItems = &nativeCandidateDispatch.TopScreenItems;
  // After the dispatch state is rebuilt: an earlier pointer would name the
  // free camera that assignment destroyed.
  widescreenProjection.DevFreeCamera = nativeCandidateDispatch.DevFreeCamera.get();
  nativeCandidateDispatch.TopScreenItems.TraceEnabled = launch.ExtendedDiagnostics;
  nativeCandidateDispatch.UiLifecycleBridge = &uiLifecycleBridge;
  nativeCandidateDispatch.PicaCompositionDomain = &picaCompositionDomain;
  nativeCandidateDispatch.TopScreenPauseProjection =
      &uiLifecycleBridge.TopScreenPauseProjection();
  nativeCandidateDispatch.TopScreenConfig = &activeTopScreenConfig;
  Oot3dNativeGame::ApplyTopScreenFreeCameraConfig(
      nativeCandidateDispatch.TopScreenCamera.Camera, activeTopScreenConfig);
  appliedTopScreenConfigRevision =
      topScreenConfigRuntime->Snapshot().Revision;
  widescreenProjection.TopScreenPauseTargetRoute =
      &nativeCandidateDispatch.TopScreenPauseRoute;
  widescreenProjection.TopScreenTouchCoordinateRoute =
      &nativeCandidateDispatch.TopScreenTouchCoordinateRoute;
  widescreenProjection.WholeAotObservableExitPcs =
      wholeAotObservableExitBlocks;
  process.SetTimingEnabled(launch.ProfileA32Runtime);
  process.SetManualCompiledFunctionsEnabled(enableManualCompiledFunctions);
#if !defined(OOT3D_WHOLE_AOT_PRODUCT_MODE)
  // Native candidates are experimental reconstruction aids.  The product
  // executes the audited whole-AOT graph and never substitutes source-native
  // or typed gameplay implementations for guest functions.
  if (!nativeCandidateEntries.empty()) {
    process.SetNativeBlockCallback(&ExecuteNativeCandidate,
                                   &nativeCandidateDispatch);
  }
#else
  // The object bank extension runs in every UI profile; TopScreen blocks
  // are still gated inside the hook.
  process.SetNativeBlockCallback(&ExecuteProductTopScreenHook,
                                 &nativeCandidateDispatch);
#endif
  // VR first person (oot3d_vr_combat.h): the game's own first-person item aim declined, as
  // Majora's Mask VR keeps Link free to move with an item ready
  if (Fast::Vr::Requested())
    process.SetNativeFunctionCallback(&ExecuteVrGuestPatch, nullptr, VrGuestPatchPcs());
  if (!Oot3dNativeGame::MountNativeA32ProcessImage(
          process, *manifest, std::filesystem::path{}, &error)) {
    throw std::runtime_error(error);
  }
  if (titleSession) titleSession->ImageMounted(process);
#if defined(__SWITCH__)
  WriteSwitchBootStage("process_image_mounted");
#endif

  picaMemoryRegions = BuildPicaMemoryRegions(*manifest);
  const auto &picaMemoryView = picaMemoryViewStorage.emplace(
      process.Memory(), picaMemoryRegions);
  if (topScreenTextureOverridePackPointer != nullptr) {
    topScreenTextureOverrideRuntime.emplace(topScreenTextureOverridePack,
                                            picaMemoryView);
    widescreenProjection.TopScreenTextureOverrides =
        &*topScreenTextureOverrideRuntime;
  }
  auto &submissionQueue = submissionQueueStorage.emplace(
      picaMemoryView, true);
  if(titleSession && titleSession->HasButtonOverlay())
    submissionQueue.SetDrawSubmissionObserver([this](uint64_t draw) {
      titleSession->ObserveButtonOverlayDraw(draw);
    });
  // Generated title code links its own checked memory helpers. Only a module
  // advertising the observer contract can preserve GPU/CPU byte ownership.
#if defined(OOT3D_NATIVE_DIRECT_AOT_PLUGIN)
  copyWritesObservable =
      Oot3dNativeGame::Oot3dWholeAotPluginObservesMemoryWrites();
#else
  copyWritesObservable = true;
#endif
  if (copyWritesObservable) {
    process.Memory().SetWriteObserver(
        [&](uint32_t address, size_t size) {
          if (!picaMemoryView.SynchronizeGuestWrite(process.Memory(), address, size))
            throw std::runtime_error("cannot make a guest write visible through its physical aliases");
          submissionQueue.NotifyGuestWrite(address, size);
        });
    submissionQueue.BindGuestWriteObservation(
        [&](uint32_t address, size_t size) {
          return process.Memory().ObserveWrites(address, size);
        });
  }
  copyWriteObserverLifetime.emplace(process.Memory());
  if (hdFontsLoaded) submissionQueue.SetTextureSnapshotTransform(
      [&](const Oot3dNativeGame::Oot3dPicaTextureState& texture,
          Oot3dNativeGame::Oot3dPicaResourceSnapshot& resource) {
        hdFonts.Resolve(picaMemoryView, texture, resource);
      });
  if (topScreenTextureOverrideRuntime.has_value()) {
    submissionQueue.SetTexturePayloadTransform(
        [&](const Oot3dNativeGame::Oot3dPicaTextureState &texture,
            std::span<std::uint8_t> payload) {
          topScreenTextureOverrideRuntime->Transform(texture, payload);
        });
  }
  submissionQueue.SetRuntimeProfilingEnabled(launch.ProfileA32Runtime);
  picaFrontend.SetPacketSink(&submissionQueue);
  picaFrontend.SetCommandBufferReader(
      [&picaMemoryView](uint32_t physicalAddress, uint32_t byteSize,
                        uint32_t *guestAddress, std::vector<uint32_t> *words) {
        return picaMemoryView.ReadCommandBuffer(physicalAddress, byteSize,
                                                guestAddress, words);
      });

  hostArgs = launch.Host;
  // The active title's window icon (OoT3D: none, the game icon).
  hostArgs.WindowIcon = titleSession ? titleSession->WindowIcon() : nullptr;
  if (const char* productName = Oot3dNativeGame::TitleProductName(titleAdapter)) {
    hostArgs.ApplicationName = productName;
  }
  hostArgs.AudioSampleRate = Oot3dNativeGame::NativeA32DspHle::NativeSampleRate;
  hostArgs.AudioSampleLength =
      Oot3dNativeGame::NativeA32DspHle::SamplesPerFrame;
  hostArgs.AudioDesiredBuffered = std::max<int32_t>(
      hostArgs.AudioDesiredBuffered,
      static_cast<int32_t>((static_cast<uint64_t>(hostArgs.AudioSampleRate) *
                                kMinimumHostAudioPrebufferMilliseconds +
                            999U) /
                           1000U));
  // The user's profiles beside the configuration; the release's defaults in
  // the runtime resources.
  // A title without authored tuning keeps its native lighting (D1 of the
  // alignment: OoT3D's base profile is OoT3D's), except in the groups whose
  // base its session supplies.
  Oot3dNativeGame::SceneEnvironmentFallback sceneEnvironmentBase(
      titleAdapter == Oot3dNativeGame::TitleAdapter::Oot3dEur
          ? Oot3dNativeGame::BaseSceneEnvironmentProfile()
          : Oot3dNativeGame::NativePreservingSceneEnvironmentProfile());
  if (titleSession) {
    for (size_t group = 0; group < sceneEnvironmentBase.Groups.size(); ++group) {
      Oot3dNativeGame::SceneEnvironmentProfile profile;
      if (titleSession->BaseSceneEnvironment(Oot3dNativeGame::SceneEnvironmentGroup(group), profile))
        sceneEnvironmentBase.Groups[group] = std::move(profile);
    }
  }
  // A release without this title's profiles (environments/<adapter key>) runs
  // on the built-in fallback; say so instead of degrading silently.
  {
    const auto releaseEnvironments =
        Oot3dNativeGame::TitleReleaseSceneEnvironmentDirectory(launch.Host.ResourceRoot, titleAdapter);
    std::error_code missing;
    if (!releaseEnvironments.empty() && !std::filesystem::is_directory(releaseEnvironments, missing))
      std::cerr << "TRIAEVUM_SCENE_ENVIRONMENT release profiles missing at " << releaseEnvironments.string()
                << "; using built-in fallback profiles\n";
  }
  sceneEnvironment = std::make_shared<Oot3dNativeGame::SceneEnvironmentRuntime>(
      Oot3dNativeGame::TitleSceneEnvironmentDirectory(launch.Host.ConfigurationPath, titleAdapter),
      [](const Fast::Renderer3ds::PicaEnvironmentLighting& environment) {
        Fast::Extension::GraphicsSettingsRuntime::Instance().PublishSceneEnvironment(environment);
      },
      Oot3dNativeGame::TitleReleaseSceneEnvironmentDirectory(launch.Host.ResourceRoot, titleAdapter),
      std::move(sceneEnvironmentBase));
  // F1 order: the scene lights join Lighting > Lights & Shadows; then
  // Controls, HUD and Game (Save states, Language) after the graphics tabs.
  // Only adapters with a typed scene provider expose scene profiles.
  if (titleAdapter == Oot3dNativeGame::TitleAdapter::Oot3dEur ||
      titleAdapter == Oot3dNativeGame::TitleAdapter::Mm3d) {
    applicationSettingsTabs.push_back(Oot3dNativeGame::CreateSceneEnvironmentPanel(
        sceneEnvironment, {.NativeFragmentLighting = titleSession && titleSession->NativeFragmentLighting(),
                           .CompanionLightName = titleSession ? std::string(titleSession->CompanionLightName()) : "Navi"}));
  }
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
  // The developer tours, lab and emitter inventory drive OoT3D's guest
  // (scenes, entrances, actors): unavailable for another title.
  const bool oot3dDeveloperTools = Oot3dNativeGame::TitleHasOot3dDeveloperTools(titleAdapter);
  if (const char *tour = std::getenv("TRIAEVUM_DEV_FREECAM_TOUR");
      oot3dDeveloperTools && tour != nullptr && *tour != '\0') {
    std::string text = tour;
    size_t start = 0;
    while (start < text.size()) {
      const size_t end = std::min(text.find(';', start), text.size());
      DevFreeCameraTourPose pose;
      std::string entry = text.substr(start, end - start);
      if (!entry.empty() && entry.front() == '@') {
        pose.Absolute = true;
        entry.erase(0, 1);
      }
      if (std::sscanf(entry.c_str(), "%f,%f,%f,%f,%f", &pose.Forward, &pose.Right, &pose.Up, &pose.Yaw,
                      &pose.Pitch) == 5)
        devTourPoses.push_back(pose);
      start = end + 1;
    }
    const char *out = std::getenv("TRIAEVUM_DEV_FREECAM_TOUR_OUT");
    devTourDirectory = out != nullptr ? std::filesystem::path(out) : std::filesystem::current_path();
    std::filesystem::create_directories(devTourDirectory);
    // A boot warp point is noticed when it is requested (UpdateDevFreeCameraTour).
    devTourAfterWarp = std::getenv("TRIAEVUM_DEV_WARP") != nullptr;
    std::fprintf(stderr, "TRIAEVUM_DEV_FREECAM_TOUR poses=%zu out=%s\n", devTourPoses.size(),
                 devTourDirectory.string().c_str());
  }
  // Another title with developer tools gets the lab's title-neutral ops only
  // (its own warp script, captures, the F1 window): UpdateDevLab rejects the rest.
  if (const char *lab = std::getenv("TRIAEVUM_DEV_LAB");
      (oot3dDeveloperTools || devToolsTitle) && lab != nullptr && *lab != '\0') {
    devLab = std::make_unique<Oot3dNativeGame::DevLabChannel>(lab);
    std::fprintf(stderr, "TRIAEVUM_DEV_LAB %s\n", lab);
  }
  if (const char *emitters = std::getenv("TRIAEVUM_DEV_EMITTERS");
      oot3dDeveloperTools && emitters != nullptr && *emitters != '\0') {
    devEmitterLog = std::make_unique<Oot3dNativeGame::NativeEmitterInventoryLog>(emitters);
    std::fprintf(stderr, "TRIAEVUM_DEV_EMITTERS %s\n", emitters);
  }
  if (const char *trace = std::getenv("TRIAEVUM_SURFACE_TRACE"); trace != nullptr && *trace != '\0') {
    // PATH,HOST_FRAME[,FRAMES]: a surface-lighting trace of any title.
    const std::string spec = trace;
    const auto first = spec.find(',');
    if (first == std::string::npos)
      throw std::runtime_error("TRIAEVUM_SURFACE_TRACE must be PATH,HOST_FRAME[,FRAMES]");
    const auto second = spec.find(',', first + 1);
    devSurfaceTracePath = spec.substr(0, first);
    devSurfaceTraceFrame = static_cast<uint32_t>(std::stoul(spec.substr(first + 1, second - first - 1)));
    if (second != std::string::npos)
      devSurfaceTraceFrames = static_cast<uint32_t>(std::stoul(spec.substr(second + 1)));
    devSurfaceTraceFrame = std::max(devSurfaceTraceFrame, 1U);
  }
  // Agents edit scene profiles on disk while the game runs.
  if (const char *reload = std::getenv("TRIAEVUM_ENVIRONMENT_HOT_RELOAD"); reload != nullptr && *reload != '0') {
    sceneEnvironment->SetHotReload(true);
    std::fprintf(stderr, "TRIAEVUM_ENVIRONMENT_HOT_RELOAD enabled\n");
  }
#endif
  applicationSettingsTabs.push_back(
      Oot3dNativeGame::CreateNativeControlsSettingsPanel(
          controlConfigRuntime,
          launch.UiProfile ==
                  Oot3dNativeGame::Oot3dUiProfile::TopScreen
              ? topScreenConfigRuntime
              : nullptr,
          titleSession ? titleSession->SupportedGameplayOptions() : Oot3dNativeGame::TitleGameplayOptionSet{},
          titleSession && titleSession->HasButtonOverlay()));
  if (launch.UiProfile ==
      Oot3dNativeGame::Oot3dUiProfile::TopScreen) {
    applicationSettingsTabs.push_back(
        Oot3dNativeGame::CreateTopScreenSettingsPanel(
            topScreenConfigRuntime));
  }
  applicationSettingsTabs.push_back(
      Oot3dNativeGame::CreateSavestatePanel(
          savestateLibrary, titleSession ? std::string(titleSession->SavestateSettingsNotice())
                                        : std::string{}));
  applicationSettingsTabs.push_back(Oot3dNativeGame::CreateGameLanguagePanel(languageSettings));
#if defined(__ANDROID__)
  constexpr bool kOfferAudioFocusMute = false;
#else
  constexpr bool kOfferAudioFocusMute = true;
#endif
  applicationSettingsTabs.push_back(
      Oot3dNativeGame::CreateAudioSettingsPanel(Oot3dNativeGame::HostAudioOutputPolicy, kOfferAudioFocusMute));
  applicationSettingsTabs.push_back(
      Oot3dNativeGame::CreatePhotoModePanel(nativeCandidateDispatch.DevFreeCamera, photoMode));
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
  // Shared developer tools; guest ABI and catalog are supplied by the title.
  if (titleAdapter == Oot3dNativeGame::TitleAdapter::Oot3dEur || devToolsTitle) {
  devWarp = std::make_shared<Oot3dNativeGame::DevWarpRuntime>(
      std::filesystem::path(launch.Host.ConfigurationPath).parent_path() /
          (devToolsTitle ? "developer-tools-mm3d.json" : "developer-tools.json"), devToolsTitle);
  applicationSettingsTabs.push_back(
      Oot3dNativeGame::CreateDevToolsPanel(devWarp, languageSettings->BootLanguage()));
  // Scripted check of the Better list without the menu:
  // TRIAEVUM_DEV_WARP=<scene>:<entrance>:<child|adult>:<day|night> (list
  // indices), requested when gameplay first starts.
  // TRIAEVUM_DEV_FREECAM=<x>,<y>,<z>,<yaw>,<pitch>: the free camera at a fixed
  // pose from the start (degrees; yaw 0 faces +Z, pitch positive up).
  if (const char *pose = std::getenv("TRIAEVUM_DEV_FREECAM")) {
    std::array<float, 3> eye{};
    float yaw = 0.0F, pitch = 0.0F;
    if (std::sscanf(pose, "%f,%f,%f,%f,%f", &eye[0], &eye[1], &eye[2], &yaw, &pitch) != 5)
      throw std::runtime_error("TRIAEVUM_DEV_FREECAM must be <x>,<y>,<z>,<yaw>,<pitch>");
    nativeCandidateDispatch.DevFreeCamera->SetPose(eye, yaw, pitch);
    std::fprintf(stderr, "TRIAEVUM_DEV_FREECAM pose=%.1f,%.1f,%.1f yaw=%.1f pitch=%.1f\n", eye[0], eye[1], eye[2], yaw, pitch);
  }
  if (devToolsTitle) {
    if (const char* script = std::getenv("TRIAEVUM_DEV_WARP"); script && titleSession)
      titleSession->RunDevWarpScript(script, *devWarp);
  } else if (const char *script = std::getenv("TRIAEVUM_DEV_WARP")) {
    int scene = -1, entrance = -1;
    char age[8]{}, time[8]{};
    const auto scenes = Oot3dNativeGame::DevWarpBetterScenes();
    if (std::sscanf(script, "%d:%d:%7[a-z]:%7[a-z]", &scene, &entrance, age, time) != 4 || scene < 0 ||
        scene >= static_cast<int>(scenes.size()) || entrance < 0 ||
        entrance >= static_cast<int>(scenes[static_cast<size_t>(scene)].Count)) {
      throw std::runtime_error("TRIAEVUM_DEV_WARP must be <scene>:<entrance>:<child|adult>:<day|night>");
    }
    devWarp->WarpTo(Oot3dNativeGame::DevWarpBetterEntrances()[scenes[static_cast<size_t>(scene)].First +
                                                               static_cast<size_t>(entrance)],
                    std::string_view(age) == "adult" ? Oot3dNativeGame::DevWarpAge::Adult
                                                     : Oot3dNativeGame::DevWarpAge::Child,
                    std::string_view(time) == "night");
  }
  // TRIAEVUM_DEV_WARP_ENTRANCE=<entrance>:<scene>:<child|adult>:<day|night>:
  // any native entrance, for oracle fixtures outside the Better list (0x28A,
  // the Lon Lon fence jump, spawns the adult player mounted on Epona).
  // OoT3D's entrance table: another title's dev tools ignore it.
  if (const char *script = devToolsTitle ? nullptr : std::getenv("TRIAEVUM_DEV_WARP_ENTRANCE")) {
    int entrance = -1, scene = -1;
    char age[8]{}, time[8]{};
    if (std::sscanf(script, "%i:%i:%7[a-z]:%7[a-z]", &entrance, &scene, age, time) != 4 || entrance < 0 ||
        entrance > 0xFFFF || scene < 0 || scene > 0xFF) {
      throw std::runtime_error("TRIAEVUM_DEV_WARP_ENTRANCE must be <entrance>:<scene>:<child|adult>:<day|night>");
    }
    const Oot3dNativeGame::DevWarpEntrance target{script, script, script, static_cast<uint16_t>(entrance),
                                                  static_cast<uint8_t>(scene), 0, -1};
    devWarp->WarpTo(target,
                    std::string_view(age) == "adult" ? Oot3dNativeGame::DevWarpAge::Adult
                                                     : Oot3dNativeGame::DevWarpAge::Child,
                    std::string_view(time) == "night");
  }
  }
#endif
  Fast::Extension::InstallGraphicsSettingsPanelTabs(
      std::move(applicationSettingsTabs));
  if (const char* title = Oot3dNativeGame::TitleGraphicsWindowTitle(titleAdapter)) {
    Fast::Extension::InstallGraphicsSettingsWindowTitle(title);
  }
  // A title session's built-in packs (MM3D), before anything reads the
  // families: its draws then find its programs, and the startup preparation
  // below prepares its family next to the shared pass programs, as OoT3D's.
  if (titleSession) {
    if (!Oot3dNativeGame::InstallTitleBuiltInVertexPack(titleSession->BuiltInVertexProgramPack()) ||
        !Fast::Renderer3ds::InstallTitleFragmentPack(titleSession->BuiltInFragmentProgramPack()))
      throw std::runtime_error("title shader packs installed after the renderer read its families");
  }
  // The renderer reads it when the context starts it.
  Fast::Renderer3ds::InstallTitleShaderPreparation(
      {Oot3dNativeGame::TitlePreparedShaders(titleAdapter, titleSession.get()),
       std::string(Oot3dNativeGame::TitlePipelineCacheNamespace(titleAdapter, titleSession.get())),
       titleSession != nullptr && titleSession->OpaqueDepthPrepass()});
  if (launch.StartupCheck) {
    // Every requirement above ran on the mounted image (title module ABI,
    // the product's block-start sites, the title session's own checks);
    // the product's crash diagnostics are the last one before the context.
    InstallProductCrashDiagnostics();
    std::cout << "TRIAEVUM_STARTUP_CHECK ok title_adapter=" << static_cast<int>(titleAdapter)
              << " title=\"" << (titleSession ? std::string(titleSession->GameName()) : std::string("OoT3D")) << "\""
#if defined(OOT3D_WHOLE_AOT_PRODUCT_MODE)
              << " product_mode=1"
#else
              << " product_mode=0"
#endif
              << " whole_aot_available=" << (wholeAotAvailable ? 1 : 0)
              << " whole_aot_enabled=" << (enableWholeAot ? 1 : 0)
              << " module_entry_points=" << Oot3dNativeGame::Oot3dCompiledFunctionEntryPoints(true, false).size()
              << " ui_profile=" << static_cast<int>(launch.UiProfile) << std::endl;
    return;
  }
  InitContextForDemo(hostArgs);
  // What the title itself provides to the graphics settings: the effects
  // that need a scene view, and the scene FOV, stay inactive without it.
  // After the context: it installs the settings' persistence first.
  {
    auto &settingsRuntime = Fast::Extension::GraphicsSettingsRuntime::Instance();
    const std::string titleName = titleSession ? titleSession->GameName() : "This game";
    settingsRuntime.SetCapability(
        Fast::Extension::GraphicsCapability::TitleSceneView,
        Oot3dNativeGame::TitlePublishesSceneView(titleAdapter),
        titleName + " does not publish its scene view yet.");
    settingsRuntime.SetCapability(
        Fast::Extension::GraphicsCapability::TitleSceneFov,
        Oot3dNativeGame::TitleAppliesSceneFov(titleAdapter),
        titleName + " has no scene projection hooks yet; the FOV has no effect.");
  }
#if defined(__SWITCH__)
  WriteSwitchBootStage("host_context_initialized");
#endif
  if (!savestateMigrationMessage.empty())
    SPDLOG_INFO("oot3d_native_game: {}", savestateMigrationMessage);
  InstallProductCrashDiagnostics();
  windowPointer = &GetActiveFast3dWindowForDemo();
  auto &window = *windowPointer;
  // Interactive presentation is paced by NativeRealtimeRefreshPacer, not by a
  // second software limiter in SDL. Bounded probes retain their existing policy.
  if (hostArgs.ThroughputBenchmark || hostArgs.FrameLimit == 0U) {
    window.SetTargetFps(0);
  }
  apiPointer = &GetActiveRenderingApiForDemo(window);
  auto &api = *apiPointer;
  const bool titleFragmentLighting = titleSession && titleSession->NativeFragmentLighting();
  api.SetNativePicaFragmentLightingOperand(titleFragmentLighting);
  api.SetNativePicaFragmentLitShadowReceivers(titleFragmentLighting);
  programPreparation =
      dynamic_cast<Fast::Renderer3ds::PicaProgramPreparationBackend *>(&api);
  alwaysAvailablePrograms =
      programPreparation != nullptr &&
      programPreparation->UsesAlwaysAvailablePrograms();
  if (programPreparation != nullptr) {
    programPreparation->SetFrameReproducibleProgramSelection(
        hostArgs.FrameReproducible());
  }
  // The title pass programs serve the shared renderer passes (shadow
  // casters among them) of every title: registering them is a lookup table,
  // and MM3D's draws hit them.
  if (programPreparation != nullptr)
    programPreparation->RegisterTitlePassPrograms(
        Oot3dNativeGame::NativePicaTitlePassPrograms());
  // Another title prepares only its publisher-provided vertex family, never
  // OoT's unrelated programs. Without such a pack it retains the old behavior.
  if (programPreparation != nullptr &&
      (launch.PicaParametricTev || alwaysAvailablePrograms)) {
    const auto family = Oot3dNativeGame::NativePicaVertexProgramFamily(
        titleAdapter != Oot3dNativeGame::TitleAdapter::Oot3dEur);
    // The title's startup uber modules (none listed: the whole family).
    if (titleSession) programPreparation->SetStartupUberModules(titleSession->StartupUberModules());
    if (!family.empty()) programPreparation->PrepareNativePicaPrograms(family);
  }
  // Initial preparation: from here until the renderer's startup work is ready
  // and the first frames run within budget, the window shows its progress.
  auto &preparationScreen = preparationScreenStorage.emplace(
      std::chrono::steady_clock::now());
  // The window stays responsive while this thread waits for the renderer
  // (a cold preparation keeps it waiting for minutes): every wait of the
  // render stream longer than 50 ms takes the OS's window messages. SDL
  // queues the events for the frame's own pump; nothing is consumed here.
  windowResponsiveness.emplace(std::chrono::steady_clock::now());
  preparationHeartbeat.emplace(std::chrono::steady_clock::now());
#if !defined(__ANDROID__) && !defined(__SWITCH__)
  pumpWindowEvents = [this] {
    SDL_PumpEvents();
    windowResponsiveness->Pumped(std::chrono::steady_clock::now());
  };
  renderStream.SetWaitPump(pumpWindowEvents, std::chrono::milliseconds(50));
#endif
  api.SetNativePicaGeometryCacheEnabled(
      !launch.DisableOpenGlPicaGeometryCache);
  // A title whose adapter widens the scene projection to the output aspect
  // fills the output; another title's top screen keeps its native view,
  // letterboxed.
  api.SetNativeTopScreenExtendsToOutput(
      Oot3dNativeGame::TitleAppliesSceneFov(titleAdapter));
  titleRenderBackend =
      dynamic_cast<Fast::Extension::TitleRenderBackend *>(&api);
  gui =
      Ship::Context::GetRawInstance()->GetWindow()->GetGui();
  if (gui == nullptr) {
    throw std::runtime_error("native PICA host has no renderer GUI");
  }
  // The in-game menu (Esc / R3): the controller-friendly subset, through the
  // same owners as the F1 tabs above. Built only now, after the renderer
  // window: its first snapshot creates the graphics settings runtime, which
  // reads the settings file through the persistence port the window's GUI
  // installs. Built earlier, the runtime would start without the port, run the
  // launch on the defaults ("session only") and never load or save the file.
  // The window host's part: its folders, the help card's record in the
  // runtime configuration, F1 and the normal exit.
  Oot3dNativeGame::InGameMenuHost menuHost;
  menuHost.SaveDataDirectory = saveDataDirectory;
  menuHost.LogsDirectory = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t *>(
      Ship::Context::GetLogDirectory().c_str())));
#if defined(__ANDROID__)
  menuHost.Controls = Oot3dNativeGame::Menu::HelpControls::Touch;
  menuHost.InstallerRoute = "Close the game, then the OcarinaQuest installer: Saves, Diagnostics";
  // "Export saves" / "Share diagnostics": the activity opens the installer's
  // page once the game has quit through the normal exit path (as Quit game).
  menuHost.OpenInstallerPage = [this](std::string_view page, std::string *error) {
    if (!RequestAndroidInstallerPage(page, error)) return false;
    menuQuitRequested = true;
    return true;
  };
#elif !defined(__SWITCH__)
  menuHost.OpenFolder = OpenFolderInFileBrowser;
#endif
  menuHost.HelpCardShown = [] {
    auto *context = Ship::Context::GetRawInstance();
    return context != nullptr && context->GetConfig() != nullptr && context->GetConfig()->GetBool("Help.Shown", false);
  };
  menuHost.RememberHelpCardShown = [](std::string *error) {
    auto *context = Ship::Context::GetRawInstance();
    if (context == nullptr || context->GetConfig() == nullptr) {
      *error = "no runtime configuration";
      return false;
    }
    context->GetConfig()->SetBool("Help.Shown", true);
    if (!context->GetConfig()->Save()) {
      *error = "the configuration file could not be written";
      return false;
    }
    return true;
  };
  menuHost.OpenAdvancedSettings = [this] {
    if (Fast::Vr::Requested()) return;
    if (auto f1 = FindSettingsWindow(*gui); f1 != nullptr) f1->Show();
  };
  // The pause panel's "Restart to apply" (the VR settings read at start): the game started again as this one quits
  // its normal way - on Windows a new process that waits for this one, on Android the activity once the game has
  // ended (as the installer's pages, android_host.cpp)
#if defined(__ANDROID__)
  Oot3dA32Window::SetVrPauseRestart([this](std::string *error) {
    if (!RequestAndroidInstallerPage("restart", error)) return false;
    menuQuitRequested = true;
    return true;
  });
#elif defined(_WIN32)
  Oot3dA32Window::SetVrPauseRestart([this](std::string *error) {
    if (!Oot3dNativeGame::RelaunchGameAfterExit(error)) return false;
    menuQuitRequested = true;
    return true;
  });
#endif
#if defined(_WIN32)
  // VR only: the headset's controllers are the game's controls. The PC takes no keyboard, mouse or gamepad input,
  // so nothing can be reached there that a Quest on its own cannot reach.
  if (Fast::Vr::Requested()) Fast::Vr::DesktopInputIgnored.store(true, std::memory_order_relaxed);
#endif
  // F1 (and VR's settings window, both stick clicks) quits the same way
  if (Fast::Vr::Requested()) {
    Fast::Extension::InstallGraphicsSettingsVrToggle(
        "Z-targeting in VR", "Off: Y does nothing and nothing locks on. On: a tap of Y on, another off. Saved to vr.cfg.",
        [] { return Fast::Vr::LockOnEnabled(); }, [](bool on) { Fast::Vr::SetLockOnEnabled(on); });
    Fast::Extension::InstallGraphicsSettingsVrToggle(
        "HUD panel in VR",
        "On (the default): the panel ahead of you shows the game's UI (file select, menus, pause screens, "
        "text boxes). Off: it is hidden entirely, all of that UI with it; the wrist and the item wheel stay. "
        "Saved to vr.cfg.",
        [] { return Fast::Vr::HudLayerShown(); }, [](bool on) { Fast::Vr::SetHudLayerShown(on); });
    // No enhanced lighting or shadows here: they crash the game on the Quest 3;
    // vr.cfg's vr_lighting / vr_shadows remain for a PC, and are ignored on Android
    // The settings window's VR tab: the ticks above, then every vr.cfg setting worth changing
    Fast::Extension::InstallGraphicsSettingsVrPanel(&Fast::Extension::DrawVrSettingsPanel);
  }
  Fast::Extension::InstallGraphicsSettingsQuitAction([this] {
    std::fprintf(stderr, "TRIAEVUM_MENU_QUIT requested from the settings window\n");
    menuQuitRequested = true;
  });
  inGameMenuStorage.emplace(Oot3dNativeGame::InGameMenuOwners{
      controlConfigRuntime,
      launch.UiProfile == Oot3dNativeGame::Oot3dUiProfile::TopScreen ? topScreenConfigRuntime : nullptr,
      languageSettings, savestateLibrary, nativeCandidateDispatch.DevFreeCamera, photoMode, std::move(menuHost),
      Oot3dNativeGame::HostAudioOutputPolicy(),
      titleSession ? titleSession->SupportedGameplayOptions() : Oot3dNativeGame::TitleGameplayOptionSet{},
      titleSession && titleSession->HasButtonOverlay()});
  // The first-play help card belongs to sessions a person plays: scripted
  // runs (captures, fixed steps, replays, the developer lab) never see it.
  // TRIAEVUM_HELP_CARD=1 or 0 overrides that, for qualification.
  helpCardEligible = !hostArgs.Scripted() && !Fast::Vr::Requested();
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
  if (std::getenv("TRIAEVUM_DEV_LAB") != nullptr) helpCardEligible = false;
#endif
  if (const char *override = std::getenv("TRIAEVUM_HELP_CARD"); override != nullptr && *override != '\0')
    helpCardEligible = std::string_view(override) == "1";
#if defined(__SWITCH__)
  WriteSwitchBootStage("opengl_renderer_initialized");
#endif
  auto &nativeUiTextureProvider = nativeUiTextureProviderStorage.emplace(
      picaMemoryView, topScreenTextureOverridePackPointer);
  // The single-screen HUD's sheet of small pictures, composed here from the game's own UI atlases
  // in the RomFS and the pieces the port draws itself (oot3d_top_screen_ui_sheet.h). A player's HD
  // redraw of the sheet (--topscreen-ui-atlas-hd, a PNG on the same 2:1 layout) takes its place
  // whole. UI coordinates are normalized, so the sheet's resolution is free.
  if (launch.UiProfile == Oot3dNativeGame::Oot3dUiProfile::TopScreen) {
    oot3d::ui::UiTexturePixels sheetPixels;
    if (!launch.TopScreenUiAtlasHdPath.empty()) {
      int width = 0, height = 0, channels = 0;
      stbi_uc *decoded = stbi_load(launch.TopScreenUiAtlasHdPath.string().c_str(), &width, &height, &channels, 4);
      if (decoded == nullptr)
        throw std::runtime_error("cannot decode the TopScreen HD UI atlas " + launch.TopScreenUiAtlasHdPath.string());
      const bool scaled = width >= 512 && width <= 8192 && width % 512 == 0 && width == height * 2;
      if (scaled)
        sheetPixels.rgba8.assign(decoded, decoded + static_cast<size_t>(width) * static_cast<size_t>(height) * 4U);
      stbi_image_free(decoded);
      if (!scaled)
        throw std::runtime_error("the TopScreen HD UI atlas is not a multiple of the 512 x 256 layout");
      sheetPixels.width = static_cast<std::uint16_t>(width);
      sheetPixels.height = static_cast<std::uint16_t>(height);
    } else {
      const auto started = std::chrono::steady_clock::now();
      auto folders = Oot3dNativeGame::UiTexturePackLanguageFolders(languageSettings->SystemId());
      for (const char *folder : {"02_EU_ENGLISH", "01_US_ENGLISH", "00_JP_JAPANESE"}) folders.emplace_back(folder);
      auto sheet = Oot3dNativeGame::ComposeTopScreenUiSheet(Oot3dNativeGame::ReadTopScreenUiSheetSources(
          manifest->RomFsImagePath, manifest->RomFsImageOffset, manifest->RomFsImageSize, folders));
      std::string missing;
      for (const auto &name : sheet.Missing) missing += (missing.empty() ? "; not found in the RomFS: " : ", ") + name;
      std::fprintf(stderr, "TRIAEVUM UI sheet: %u x %u, %u pieces from the game's files, %u drawn (%.0f ms)%s\n",
                   sheet.Picture.Width, sheet.Picture.Height, sheet.GamePieces, sheet.DrawnPieces,
                   std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(),
                   missing.c_str());
      // Tests: TRIAEVUM_UI_SHEET_DUMP=<file> writes the composed sheet as raw RGBA rows.
      if (const char *dump = std::getenv("TRIAEVUM_UI_SHEET_DUMP"); dump != nullptr && *dump != '\0') {
        std::ofstream file(dump, std::ios::binary);
        file.write(reinterpret_cast<const char *>(sheet.Picture.Rgba8.data()),
                   static_cast<std::streamsize>(sheet.Picture.Rgba8.size()));
      }
      sheetPixels.width = static_cast<std::uint16_t>(sheet.Picture.Width);
      sheetPixels.height = static_cast<std::uint16_t>(sheet.Picture.Height);
      sheetPixels.rgba8 = std::move(sheet.Picture.Rgba8);
    }
    nativeUiTextureProvider.SetHostTexture(std::string(Oot3dNativeGame::kTopScreen30UiAtlasSemantic),
                                           std::move(sheetPixels));
  }
  // The HUD the UI renderer draws resolves the user's texture pack exactly as
  // native PICA uploads do (same identity, same dumping, same async decode).
  nativeUiTextureProvider.SetCustomTextureSource({
      [](const Oot3dNativeGame::Oot3dNativeUiCustomTextureRequest &request) {
        using Oot3d::Renderer::AzaharTextureResolveState;
        const auto result = Oot3d::Renderer::AzaharTexturePackRuntime::Instance().ResolveOrQueue({
            .Width = request.width,
            .Height = request.height,
            .NativeFormat = request.native_pica_format,
            .MipLevel = 0U,
            .NativeBytes = request.encoded_base_level,
            .NativeRgba8 = request.rgba8,
        });
        Oot3dNativeGame::Oot3dNativeUiCustomTexture custom;
        if (result.State == AzaharTextureResolveState::Pending) {
          custom.state = Oot3dNativeGame::Oot3dNativeUiCustomTexture::State::Pending;
        } else if (result.State == AzaharTextureResolveState::Ready && result.Replacement &&
                   result.Replacement->Rgba8) {
          custom.state = Oot3dNativeGame::Oot3dNativeUiCustomTexture::State::Ready;
          custom.width = result.Replacement->Width;
          custom.height = result.Replacement->Height;
          custom.rgba8 = result.Replacement->Rgba8;
        }
        return custom;
      },
      [] { return Oot3d::Renderer::AzaharTexturePackRuntime::Instance().Generation(); },
  });
  if (hdFontsLoaded) nativeUiTextureProvider.SetGeneratedTextureTransform(
      [&](const Oot3dNativeGame::Oot3dPicaTextureState& texture,
          Oot3dNativeGame::Oot3dPicaResourceSnapshot& resource) {
        hdFonts.Resolve(picaMemoryView, texture, resource);
      });
  auto &ocarinaText = ocarinaTextStorage.emplace(process.Memory(), nativeUiTextureProvider);
  nativeCandidateDispatch.OcarinaText = &ocarinaText;
  widescreenProjection.OcarinaText = &ocarinaText;
  auto &pauseTransaction = pauseTransactionStorage.emplace(process.Memory());
  nativeCandidateDispatch.PauseTransaction = &pauseTransaction;
  widescreenProjection.PauseTransaction = &pauseTransaction;
  auto &systemPage = systemPageStorage.emplace(process.Memory());
  nativeCandidateDispatch.SystemPage = &systemPage;
  widescreenProjection.SystemPage = &systemPage;
  auto &itemDescription = itemDescriptionStorage.emplace(process.Memory());
  nativeCandidateDispatch.ItemDescription = &itemDescription;
  widescreenProjection.ItemDescription = &itemDescription;
  auto &wideItems = wideItemsStorage.emplace(process.Memory());
  nativeCandidateDispatch.WideItems = &wideItems;
  nativeCandidateDispatch.Visions = &visionsStorage.emplace(process.Memory());
  nativeCandidateDispatch.ReframedFileSelect = &reframedFileSelectStorage.emplace(process.Memory());
  widescreenProjection.WideItems = &wideItems;
  // SingleScreen 3.0 shortcut column: reordering previews the host config;
  // saving stays an explicit F1 action.
  wideItems.SetShortcutOrder(activeTopScreenConfig.ItemsShortcutOrder);
  wideItems.SetShortcutOrderChanged(
      [this](const Oot3dNativeGame::TopScreenItemsShortcutOrder &order) {
        auto config = topScreenConfigRuntime->Snapshot().Config;
        config.ItemsShortcutOrder = order;
        topScreenConfigRuntime->Preview(config);
      });
  // Hold A on a shortcut row: 3.0's in-page D-pad picker previews the
  // age's mapping; saving stays an explicit F1 action.
  wideItems.SetDpadAssignments(activeTopScreenConfig.ChildDpad,
                               activeTopScreenConfig.AdultDpad);
  wideItems.SetDpadAssignmentChanged(
      [this](bool child, const Oot3dNativeGame::TopScreenDpadAssignments &mapping) {
        auto config = topScreenConfigRuntime->Snapshot().Config;
        (child ? config.ChildDpad : config.AdultDpad) = mapping;
        topScreenConfigRuntime->Preview(config);
      });
  uiLifecycleBridge.SetTopScreenItemsShortcutSource(&wideItems);
  auto &gameplay = gameplayStorage.emplace(process.Memory());
  gameplay.SetConfig(activeTopScreenConfig);
  nativeCandidateDispatch.Gameplay = &gameplay;
  widescreenProjection.TopScreenGameplay = &gameplay;
  // Extended draw distance enables it (UpdateScenePresentation); its region
  // maps on first use.
  auto &objectBank = objectBankStorage.emplace(process.Memory());
  nativeCandidateDispatch.ObjectBank = &objectBank;
  widescreenProjection.ObjectBank = &objectBank;
  auto &rain = rainStorage.emplace(process.Memory());
  nativeCandidateDispatch.Rain = &rain;
  widescreenProjection.Rain = &rain;
  ApplyTopScreenRainConfig();
  auto &uiRenderBackend = uiRenderBackendStorage.emplace(api);
  // The in-game menu's baked fonts answer their own texture names; everything
  // else still resolves through the ocarina text and native providers.
  auto &menuFontProvider = menuFontProviderStorage.emplace(&ocarinaText);
  if (Fast::Vr::Requested()) Oot3dA32Window::InitVrAmmoGlyphs(menuFontProvider);
  auto &n64UiRenderer = n64UiRendererStorage.emplace(uiRenderBackend,
                                               &menuFontProvider);
  window.SetTextureFilter(Fast::FILTER_LINEAR);
  inputTimeline = Oot3dNativeGame::NativeA32InputTimeline::LoadFile(
      launch.Host.InputTimelinePath);
  graphicsSettingsSchedule =
      Oot3dNativeGame::GraphicsSettingsSchedule::LoadFile(
          launch.Host.GraphicsSettingsSchedulePath);
#if defined(__SWITCH__)
  WriteSwitchBootStage("ui_runtime_initialized");
#endif

  UpdateScenePresentation();
  process.SetBlockEntryCallback(
      &ApplyNativeWidescreenProjectionPolicy, &widescreenProjection,
      launch.ProfileA32Blocks || widescreenProjection.TraceA32Blocks
          ? std::vector<uint32_t>{}
          : blockEntryHooks);
#if defined(__SWITCH__)
  WriteSwitchBootStage("guest_callbacks_initialized");
#endif

  shaderSourceCache.TevMode = launch.PicaParametricTev
      ? Oot3dNativeGame::Oot3dPicaTevMode::Parametric
      : Oot3dNativeGame::Oot3dPicaTevMode::Specialized;
  shaderSourceCache.UberFragments = alwaysAvailablePrograms;
  if (const char *path = std::getenv("OOT3D_PICA_RAW_DRAWS"); path != nullptr && path[0] != '\0') {
    std::string recordError;
    if (!picaRawDrawRecorder.Configure(path, launch.PicaParametricTev, alwaysAvailablePrograms, &recordError))
      throw std::runtime_error(recordError);
  }
  auto &picaSemanticTrace = picaSemanticTraceStorage.emplace(
      launch.PicaSemanticTracePath);
  picaSemanticTrace.BeginSession(
      launch.Host.Renderer,
      Oot3dNativeGame::GameplayTimingModeName(launch.GameplayTiming),
      Oot3dNativeGame::Oot3dUiProfileName(launch.UiProfile));
  auto &dspHle = dspHleStorage.emplace(
      Oot3dNativeGame::BuildNativeA32DspPhysicalRegions(*manifest));
  context = Ship::Context::GetRawInstance();
  audio = context != nullptr ? context->GetAudio() : nullptr;
  audioPlayer = audio != nullptr ? audio->GetAudioPlayer() : nullptr;
#if defined(__SWITCH__)
  WriteSwitchBootStage("audio_runtime_initialized");
#endif
  phaseStart = std::chrono::steady_clock::now();
  const bool realtimeAudioClock =
      !launch.DisableAudio && hostArgs.FixedDeltaSeconds <= 0.0 &&
      !hostArgs.ThroughputBenchmark;
  auto &presentationScheduler = presentationSchedulerStorage.emplace(
      frameRateContract.SimulationRateHz,
      Oot3dNativeGame::ResolveNativeSimulationCatchUpPolicy(
          frameRateContract.Mode, realtimeAudioClock),
      Oot3dNativeGame::NativeAudioRefreshBatchLimit(realtimeAudioClock));
  if (const char* watchRange = std::getenv("TRIAEVUM_WATCH_GUEST_RANGE")) {
    unsigned long long start = 0, size = 0;
    const int parsed = std::sscanf(watchRange, "%llx:%llx", &start, &size);
    std::fprintf(stderr,
                 "TRIAEVUM_WATCH_GUEST_RANGE raw='%s' parsed=%d start=0x%llX size=0x%llX\n",
                 watchRange, parsed, start, size);
    if (parsed == 2 && size != 0) {
      rawCopyWatchRanges.emplace_back(static_cast<uint32_t>(start),
                                      static_cast<uint32_t>(start + size));
      process.Memory().SetRangeWatch(rawCopyWatchRanges);
      watchReportRequested = true;
      std::fprintf(stderr, "TRIAEVUM_WATCH_GUEST_RANGE active=%d ranges=%zu\n",
                   process.Memory().RangeWatchActive() ? 1 : 0,
                   process.Memory().WatchedRangeCount());
    }
  }
  if (!launch.LoadStatePath.empty()) {
#if defined(__SWITCH__)
    WriteSwitchBootStage("initial_savestate_loading");
#endif
    Oot3dNativeGame::NativeA32SavestateRuntimeState restoredRuntime;
    Oot3dNativeGame::NativeA32SavestateIoResult ioResult;
    if (!Oot3dNativeGame::LoadNativeA32State(
            launch.LoadStatePath, savestateCompatibility, restoredRuntime,
            process, hostServices, picaFrontend, submissionQueue, dspHle,
            &ioResult, &error)) {
      throw std::runtime_error("native savestate load failed: " + error);
    }
    ApplyLoadedSavestateSettings(restoredRuntime, launch.LoadStateWithSettings);
    if (restoredRuntime.HostSettingsAvailable)
      initialStateHostSettings = restoredRuntime.HostSettingsJson;
    Oot3dNativeGame::ResetOot3dTypedGameplayTransientState();
    hdFonts.Reset();
    const auto restoredGravity = hostServices.HidRuntimeProfile().LastAccelerometer;
    nativeControlPollingState.VirtualMotion.RestoreGravity(
        {static_cast<float>(restoredGravity[0]), static_cast<float>(restoredGravity[1]),
         static_cast<float>(restoredGravity[2])});
    nativeControlPollingState.PendingMouseDeltaX = 0;
    nativeControlPollingState.PendingMouseDeltaY = 0;
    nativeControlPollingState.PendingInputSeconds = 0.0;
    picaCompositionTracker.Reset();
    if (titleSession) titleSession->Reset();
    frameCount = restoredRuntime.FrameCount;
    refreshTickRemainder = restoredRuntime.RefreshTickRemainder;
    nextVblankTick = restoredRuntime.NextVblankTick;
    processResult.Kind = static_cast<Oot3dNativeGame::NativeA32ProcessRunKind>(
        restoredRuntime.ProcessRunKind);
    RestoreSavestateTiming(restoredRuntime);
    ApplySelectedUiProfile();
    if (!api.ResetPicaState(&error)) {
      throw std::runtime_error(
          "native PICA reset before initial savestate restore failed: " +
          error);
    }
    if (titleRenderBackend != nullptr &&
        !titleRenderBackend->ResetTitleState(&error)) {
      throw std::runtime_error(
          "OOT3D renderer reset before initial savestate restore failed: " +
          error);
    }
    RestoreSavestatePicaTextureCache(restoredRuntime);
    RestoreSavestatePicaColorTargets(restoredRuntime);
    RestoreSavestatePicaPresentationState(restoredRuntime);
    RestoreSavestatePicaVisualReplayState(restoredRuntime);
    RestoreSavestateTopScreenTemporalState(restoredRuntime);
    ++savestateStats.LoadCount;
    savestateStats.LoadBytes += ioResult.FileBytes;
    savestateStats.LoadSeconds += SecondsSince(phaseStart);
    savestateStats.ReadSeconds += ioResult.IoSeconds;
    savestateStats.DecodeSeconds += ioResult.DecodeSeconds;
    savestateStats.RestoreSeconds += ioResult.RestoreSeconds;
    std::cout << "oot3d_native_game: loaded initial state at frame "
              << frameCount << " from " << launch.LoadStatePath.string()
              << '\n';
  } else {
    ApplySelectedUiProfile();
#if defined(__SWITCH__)
    WriteSwitchBootStage("initial_guest_dispatch");
#endif
    processResult =
        RunUntilGuestWait(process, launch.WholeAotBlockBudget);
#if defined(__SWITCH__)
    WriteSwitchBootStage("initial_guest_wait");
#endif
    phaseTiming.GuestSeconds += SecondsSince(phaseStart);
    RequireRunnableGuest(processResult);
  }
  timing = WindowDemoTimingState{};  // its default members read the clock here
  presentationPacingPolicy =
      Fast::Vr::PresentationRateHz() != 0U
          ? Fast::Extension::ResolveHeadsetPresentationPacingPolicy(Fast::Vr::PresentationRateHz())
          : Fast::Extension::ResolvePresentationPacingPolicy(
                Fast::Extension::GraphicsSettingsRuntime::Instance()
                    .Snapshot()
                    .FrameRate);
  frameCompositionPolicy =
      ResolveFrameCompositionPolicy(presentationPacingPolicy);
  visualSampleCadence.Configure(
      frameCompositionPolicy.FixedMultiplier()
          ? frameCompositionPolicy.FixedSampleMultiplier
          : 0U);
  auto &realtimePacer = realtimePacerStorage.emplace(
      hostArgs.FrameLimit == 0U && !hostArgs.ThroughputBenchmark,
      presentationPacingPolicy.TargetRateHz);
  realtimePacer.Configure(presentationPacingPolicy.Enabled &&
                              !hostArgs.ThroughputBenchmark,
                          presentationPacingPolicy.TargetRateHz);
  visualInterpolationEnabled =
      Oot3dNativeGame::ShouldUseNativeVisualInterpolation(
          frameRateContract,
          frameCompositionPolicy.InterpolationEnabled());
  // The two values above belong to the renderer. The guest detects policy
  // changes against its own copies.
  guestCompositionPolicy = frameCompositionPolicy;
  guestInterpolationEnabled = visualInterpolationEnabled;
  lastPresentationTime = std::chrono::steady_clock::now();
  picaPresentationScheduler.SetTimingEnabled(launch.ExtendedDiagnostics);
  api.SetPicaPhysicalMemoryAccess(
      [&](uint32_t address, std::span<uint8_t> bytes) {
        RequireStoppedGuest("memory read");
        return picaMemoryView.Read(address, bytes);
      },
      [&](std::span<const Fast::Renderer3ds::PicaPhysicalMemoryWrite> writes) {
        RequireStoppedGuest("memory write");
        // The writeback is the renderer writing the copy itself, not a guest or
        // service access; keep it out of the guest-access counters. Scope, not
        // a pair of calls: an early return must not leave the watch suppressed.
        {
        const Oot3dNativeGame::NativeA32Memory::RangeWatchSuppression suppressed(
            process.Memory());
        for (const auto& write : writes) {
          if (!picaMemoryView.ForEachGuestAlias(write.Address, write.Bytes.size(),
              [&](uint32_t address, size_t size) { return process.Memory().IsWritable(address, size); }))
            return false;
        }
        for (const auto& write : writes) {
          if (!picaMemoryView.ForEachGuestAlias(write.Address, write.Bytes.size(),
              [&](uint32_t address, size_t) { return process.Memory().WriteBytes(address, write.Bytes); }))
            return false;
        }
        }
        return true;
      },
      [&](std::span<const Fast::Renderer3ds::PicaRawCopySpan> spans,
          Fast::Renderer3ds::PicaRenderBackend::PhysicalMemoryRead reader) {
        RequireStoppedGuest("raw copy");
        std::vector<std::pair<uint32_t, size_t>> ranges;
        for (const auto& span : spans) {
          if (!picaMemoryView.ForEachGuestAlias(span.DestinationAddress, span.ByteCount,
              [&](uint32_t address, size_t size) { ranges.emplace_back(address, size); return true; }))
            return false;
        }
        return process.Memory().DeferWrites(ranges,
            [&, reader = std::move(reader)](uint32_t address, std::span<uint8_t> bytes) {
              const auto physical = picaMemoryView.TranslateGuest(address, bytes.size());
              if (!physical) return false;
              // The bytes live in a renderer-owned GPU copy: a guest read
              // reaches it after every renderer command before it.
              if (renderStream.InCommand() ||
                  renderStream.CurrentMode() ==
                      Oot3dNativeGame::NativeRenderCommandStream::Mode::Inline) {
                return reader(*physical, bytes);
              }
              bool read = false;
              renderStream.Run([&] { read = reader(*physical, bytes); });
              return read;
            });
      },
      [&](uint64_t) {
        RequireStoppedGuest("PPF interrupt");
        if (!hostServices.SignalPicaInterrupt(process.Memory(), Oot3dNativeGame::Oot3dPicaInterruptId::Ppf)) return false;
        ++picaStats.CompletedPpfCount;
        ++picaStats.RecordedCompletionCount;
        return true;
      },
      [&]() {
        RequireStoppedGuest("deferred writes");
        return process.Memory().MaterializeDeferredWrites();
      });
  physicalMemoryAccessLifetime.emplace(api);
  rendererTiming = &phaseTiming;
  // Declared after every renderer-owned local the commands reference: leaving
  // the loop (normally or by exception) stops the worker before they die.
  renderStreamStop.emplace(renderStream);

  benchmark = NativeA32BenchmarkWindow{};  // its default members read the clock here
  pacingTrace = std::getenv("TRIAEVUM_PACING_TRACE");
  measurePacing = pacingTrace && std::string_view(pacingTrace) == "1";
  benchmarkFrameTimes = (hostArgs.ThroughputBenchmark || measurePacing)
      ? std::make_unique<Fast::Renderer::FrameTimeDistribution>() : nullptr;
  lastCompletedFrameTime = std::chrono::steady_clock::now();
  cpuProbeEnvironment = std::getenv("TRIAEVUM_PROFILE_CPU_LEDGER");
  cpuProbeRequested = CpuProbe::BuildEnabled && cpuProbeEnvironment &&
      std::string_view(cpuProbeEnvironment) == "1";

  {
    // The launch profile chooses the admission policy; harnesses override it:
    // TRIAEVUM_INPUT_ADMISSION=0 never admits (early sampling), =1 admits
    // without late sampling, on|off|auto select the policy itself.
    auto admissionMode = launch.InputAdmission;
    inputAdmissionLateSampling = true;
    if (const char *admission = std::getenv("TRIAEVUM_INPUT_ADMISSION")) {
      const std::string_view value(admission);
      if (value == "0") {
        admissionMode = Oot3dNativeGame::NativeInputAdmissionMode::Off;
      } else if (value == "1") {
        admissionMode = Oot3dNativeGame::NativeInputAdmissionMode::On;
        inputAdmissionLateSampling = false;
      } else {
        (void)Oot3dNativeGame::ParseNativeInputAdmissionMode(value, &admissionMode);
      }
    }
    inputAdmission = Oot3dNativeGame::NativeInputAdmissionController(admissionMode);
  }

  parallelPresentationEnvironment =
      std::getenv("TRIAEVUM_PARALLEL_PRESENTATION");
  // Harnesses override the launch choice: "0" serial, "1" parallel.
  parallelPresentation =
      parallelPresentationEnvironment != nullptr &&
              (std::string_view(parallelPresentationEnvironment) == "0" ||
               std::string_view(parallelPresentationEnvironment) == "1")
          ? std::string_view(parallelPresentationEnvironment) == "1"
          : launch.ParallelPresentation;
  fast3dGui = dynamic_cast<Fast::Fast3dGui*>(gui.get());
  if (parallelPresentation) {
    // Renderer timings accumulate apart and merge once the stream drains.
    rendererTiming = &workerPhaseTiming;
    renderStream.SetMode(
        Oot3dNativeGame::NativeRenderCommandStream::Mode::Worker);
    // The launch profile chooses how far the guest loop may run ahead of the
    // renderer; TRIAEVUM_RENDER_FRAMES_IN_FLIGHT (1-4) overrides it.
    uint32_t framesInFlight = launch.RenderFramesInFlight;
    // VR: the guest's refresh (each 30th of a second; on the Quest most of a headset frame) must
    // not hold up the pictures between: the loop may run up to two presentations ahead of the
    // render thread, which draws each with the head where it is then (late head), so only the
    // game's own content is that much older. Two rather than three: the loop always runs the whole
    // allowance ahead, which adds to the camera-to-headset delay, and two still leave a refresh of the
    // game's longest, 15 ms, a picture to spare. The launch profile's other choices stay.
    if (Fast::Vr::Requested() && framesInFlight == 1U) framesInFlight = 2U;
    if (const char *value = std::getenv("TRIAEVUM_RENDER_FRAMES_IN_FLIGHT");
        value != nullptr && value[0] >= '1' && value[0] <= '4' && value[1] == '\0')
      framesInFlight = static_cast<uint32_t>(value[0] - '0');
    renderStream.SetMaxFramesInFlight(framesInFlight);
    std::fprintf(stderr, "TRIAEVUM_RENDER_FRAMES_IN_FLIGHT frames=%u\n", framesInFlight);
    // The ImGui overlay (and the display composition it triggers) renders
    // in renderer order, from a copy of each frame's draw data.
    if (fast3dGui != nullptr) {
      fast3dGui->SetRendererRouting(
          {[&](std::function<void()> work) { renderStream.Run(std::move(work)); },
           [&](std::function<void()> work) {
             renderStream.Submit(std::move(work));
           }});
    }
  }
  // The routing refers to this loop's stream: removed on every exit.
  guiRendererRoutingReset.emplace(parallelPresentation ? fast3dGui : nullptr);

#if defined(__SWITCH__)
  WriteSwitchBootStage("runtime_loop");
#endif
}

// Rain is a TopScreen gameplay option: other UI profiles keep native rain.
void NativeA32WindowSession::ApplyTopScreenRainConfig() {
  if (!rainStorage) return;
  rainStorage->SetConfig(nativeCandidateDispatch.TopScreenUiProfile
                             ? Oot3dNativeGame::TopScreenRainConfig{
                                   activeTopScreenConfig.Rain3d,
                                   activeTopScreenConfig.Rain3dDensityPercent}
                             : Oot3dNativeGame::TopScreenRainConfig{});
}

void NativeA32WindowSession::ApplyTopScreenConfigSnapshot() {
  auto &uiLifecycleBridge = *uiLifecycleBridgeStorage;
  const auto snapshot = topScreenConfigRuntime->Snapshot();
  if (snapshot.Revision == appliedTopScreenConfigRevision) {
    return;
  }
  activeTopScreenConfig = snapshot.Config;
  FixVrTopScreenLayout(activeTopScreenConfig);
  appliedTopScreenConfigRevision = snapshot.Revision;
  PublishTopScreenUiConfig();
  widescreenProjection.TopScreenConfig = activeTopScreenConfig;
  if (gameplayStorage) gameplayStorage->SetConfig(activeTopScreenConfig);
  ApplyTopScreenRainConfig();
  if (wideItemsStorage) {
    wideItemsStorage->SetShortcutOrder(activeTopScreenConfig.ItemsShortcutOrder);
    wideItemsStorage->SetDpadAssignments(activeTopScreenConfig.ChildDpad,
                                         activeTopScreenConfig.AdultDpad);
  }
  Oot3dNativeGame::ApplyTopScreenFreeCameraConfig(
      nativeCandidateDispatch.TopScreenCamera.Camera,
      activeTopScreenConfig);
  if (!activeTopScreenConfig.FreeCameraEnabled) {
    nativeCandidateDispatch.TopScreenCameraInput.Reset();
  }
}

void NativeA32WindowSession::SetTopScreenSessionMinimapVisible(bool visible) {
  activeTopScreenConfig.MinimapVisible = visible;
  PublishTopScreenUiConfig();
  widescreenProjection.TopScreenConfig = activeTopScreenConfig;
}

void NativeA32WindowSession::PublishTopScreenUiConfig() {
  // Photo mode's Hide HUD is a session state over the saved configuration:
  // the TopScreen compositor sees render_hud off, the configuration keeps it.
  auto shown = activeTopScreenConfig;
  if (photoModeHudHidden) shown.RenderHud = false;
  uiLifecycleBridgeStorage->SetTopScreenConfig(shown);
}

void NativeA32WindowSession::ApplyPhotoModeHud() {
  const bool hidden = photoMode->HideHud.load(std::memory_order_relaxed);
  if (hidden != photoModeHudHidden) {
    photoModeHudHidden = hidden;
    PublishTopScreenUiConfig();
  }
  // The game's own gameplay HUD draws (the action icon, the minimap), which
  // the TopScreen compositor does not draw, follow render_hud as well.
  picaPresentationScheduler.SetNativeGameplayHudVisible(
      !hidden && (!nativeCandidateDispatch.TopScreenUiProfile || activeTopScreenConfig.RenderHud));
  if (titleSession) titleSession->SetGameplayHudVisible(!hidden);
}

void NativeA32WindowSession::ApplySelectedUiProfile() {
  auto &process = *processStorage;
  if (launch.UiProfile != Oot3dNativeGame::Oot3dUiProfile::TopScreen) {
    return;
  }
  Oot3dNativeGame::TopScreenLayoutApplyStats layoutStats;
  if (!Oot3dNativeGame::ApplyTopScreenVerifiedLayout(process.Memory(),
                                                     &layoutStats, &error)) {
    throw std::runtime_error(
        "TopScreen source-port layout rejected the process image: " + error);
  }
  Oot3dNativeGame::TopScreenRuntimeGeometryApplyStats geometryStats;
  if (layoutStats.WordsChanged != 0U &&
      !Oot3dNativeGame::RebindTopScreenVerifiedRuntimeGeometry(
          process.Memory(), &geometryStats, &error)) {
    throw std::runtime_error(
        "TopScreen source-port runtime geometry rejected the process "
        "image: " +
        error);
  }
  std::cout << "TopScreen source-port layout: contracts="
            << layoutStats.ContractsChecked
            << " words=" << layoutStats.WordsWritten
            << " changed_words=" << layoutStats.WordsChanged
            << " rebound_streams=" << geometryStats.StreamsRebound
            << " rebound_quads=" << geometryStats.QuadsRebound << '\n';
}

// VR: the wide visibility's reach as a multiple of each actor's own (UpdateScenePresentation; 0: the extended draw
// distance's 5)
constexpr float kVrActorDistanceDefault = 0.0F;

void NativeA32WindowSession::UpdateScenePresentation() {
  auto &window = *windowPointer;
  const auto graphics = Fast::Extension::GraphicsSettingsRuntime::Instance().Snapshot();
  // The picture is the aspect ratio's letterbox in the window; the scene's
  // FOV policy follows the picture's shape (the renderer sizes its targets
  // to the same picture), never the window's.
  // VR mode: the picture fills the (eye-shaped) window, as the renderer's does; in the cinema
  // (the title, the file select, cutscenes) it is the cinema screen's 16:9.
  presentationPicture = Fast::Extension::ResolvePresentationPicture(
      std::max<uint32_t>(1, window.GetWidth()),
      std::max<uint32_t>(1, window.GetHeight()),
      Fast::Vr::Active() ? (Fast::Vr::GameCinema() ? Fast::Extension::AspectRatioMode::Wide16x9
                                                   : Fast::Extension::AspectRatioMode::Free)
                         : graphics.Aspect);
  widescreenProjection.Projection.Presentation =
      Fast::Extension::ResolveScenePresentationPolicy(
          std::max<uint32_t>(1, presentationPicture.Width),
          std::max<uint32_t>(1, presentationPicture.Height));
  widescreenProjection.Projection.FovMultiplier = graphics.FovMultiplier;
  widescreenProjection.Projection.TitleOwnsSceneProjection = titleSession && titleSession->OwnsSceneProjection();
  if (titleSession) {
    const auto& presentation = widescreenProjection.Projection.Presentation;
    titleSession->SetPresentation({graphics.FovMultiplier, presentation.HorizontalFovExpansion,
                                   presentation.VerticalFovExpansion, graphics.ExtendedDrawDistance});
  }
  auto &visibility = widescreenProjection.ActorVisibility;
  // VR (not the cinema): actors are in view all round (the head turns the view anywhere, the
  // game's culling camera faces Link's way), through the extended draw distance's budgeted path
  // and its light records, as Majora's Mask VR's wide visibility
  visibility.VrWide = Fast::Vr::Running() && !Fast::Vr::GameCinema();
  // Within the head's view only (oot3d_native_a32_actor_visibility.h): where it looks as turned from the
  // recentre - in first person the game's camera faces Link's way, level, as the recentre does. A cone of
  // 65 degrees round it, just past the corners of the eyes' view (TRIAEVUM_VR_ACTOR_CONE=<degrees>; 0: all round)
  {
    static const float coneDegrees = [] {
      const char *text = std::getenv("TRIAEVUM_VR_ACTOR_CONE");
      const float degrees = text != nullptr ? std::strtof(text, nullptr) : 65.0F;
      return degrees > 0.0F && degrees < 180.0F ? degrees : 0.0F;
    }();
    // The cone is widened as the head turns: the game frame's pose (the culling camera's) is predicted for when its pictures
    // show, the eyes' each for its own, so in a turn - and most as it reverses, the prediction running on the old way -
    // the eyes look past the cone's edge, and what is there is missing till the game frame catches up (trees
    // would pop in as the head turns to and fro). The turn's rate times a tenth of a second is added,
    // easing off over a few frames, up to 60 degrees more (TRIAEVUM_VR_ACTOR_CONE_LEAD=<seconds>; 0: none)
    static const float coneLead = [] {
      const char *text = std::getenv("TRIAEVUM_VR_ACTOR_CONE_LEAD");
      const float seconds = text != nullptr ? std::strtof(text, nullptr) : 0.1F;
      return std::isfinite(seconds) ? std::clamp(seconds, 0.0F, 1.0F) : 0.1F;
    }();
    static float turnDegrees = 0.0F, lastTurn[4] = {0.0F, 0.0F, 0.0F, 1.0F};
    static bool haveTurn = false;
    static auto lastTurnAt = std::chrono::steady_clock::time_point{};
    float coneCos = -2.0F;
    if (coneDegrees > 0.0F) {
      Fast::Vr::HeadState turning;
      if (visibility.VrWide && coneLead > 0.0F && Fast::Vr::LatestHead(&turning)) {
        const auto now = std::chrono::steady_clock::now();
        const float *q = turning.Head.Orientation;
        const float seconds = std::chrono::duration<float>(now - lastTurnAt).count();
        if (haveTurn && seconds > 0.002F && seconds < 0.5F) {
          const float dot = std::fabs(q[0] * lastTurn[0] + q[1] * lastTurn[1] + q[2] * lastTurn[2] + q[3] * lastTurn[3]);
          const float turned = 2.0F * std::acos(std::min(dot, 1.0F)) * 180.0F / 3.14159265F;
          if (std::isfinite(turned))
            turnDegrees = std::min(60.0F, std::max(turned / seconds * coneLead, turnDegrees * std::pow(0.5F, seconds / 0.1F)));
        }
        for (int i = 0; i < 4; ++i) lastTurn[i] = q[i];
        haveTurn = true;
        lastTurnAt = now;
      }
      coneCos = std::cos(std::min(coneDegrees + turnDegrees, 179.0F) * 3.14159265F / 180.0F);
      visibility.VrHeadConeDegrees = std::min(coneDegrees + turnDegrees, 179.0F);
    }
    Fast::Vr::HeadState head;
    visibility.VrHeadValid = false;
    if (visibility.VrWide && coneCos > -1.5F && Fast::Vr::CurrentSettings().View == Fast::Vr::ViewMode::FirstPerson &&
        Fast::Vr::LatestHead(&head)) {
      const Fast::Vr::Pose centre = Fast::Vr::RecenterPose();
      const float inverse[4] = {-centre.Orientation[0], -centre.Orientation[1], -centre.Orientation[2], centre.Orientation[3]};
      const float ahead[3] = {0.0F, 0.0F, -1.0F};
      float absolute[3], local[3];
      Fast::Vr::Rotate(head.Head.Orientation, ahead, absolute);
      Fast::Vr::Rotate(inverse, absolute, local);
      // Master Quest: the game's world is the mirror image of the one seen - the head's turn the opposite
      const float mirrorX = Fast::Vr::WorldMirrored() ? -1.0F : 1.0F;
      visibility.VrHeadForward[0] = local[0] * mirrorX, visibility.VrHeadForward[1] = local[1], visibility.VrHeadForward[2] = -local[2];
      visibility.VrHeadConeCos = coneCos;
      visibility.VrHeadValid = std::isfinite(local[0]) && std::isfinite(local[1]) && std::isfinite(local[2]);
    }
    // With the game's view-projection turned to the head's gaze (oot3d_vr_camera.h ApplyVrGazeView) the
    // culling camera's view space is the head's own: it looks straight ahead in it, in every view mode
    if (visibility.VrWide && coneCos > -1.5F && VrGazeViewApplied()) {
      visibility.VrHeadForward[0] = 0.0F, visibility.VrHeadForward[1] = 0.0F, visibility.VrHeadForward[2] = 1.0F;
      visibility.VrHeadConeCos = coneCos;
      visibility.VrHeadValid = true;
    }
  }
  // Enemies and bosses kept running all round (oot3d_native_a32_actor_visibility.h; TRIAEVUM_VR_LIVE_ENEMIES=0:
  // the title's own rule)
  {
    static const bool liveEnemies = [] {
      const char *text = std::getenv("TRIAEVUM_VR_LIVE_ENEMIES");
      return text == nullptr || text[0] != '0';
    }();
    visibility.VrLiveEnemies = liveEnemies && visibility.VrWide;
  }
  // Bushes and trees kept while VR can draw them (oot3d_native_a32_actor_visibility.h; TRIAEVUM_VR_KEEP_WOOD=0:
  // the title's own rule)
  {
    static const bool keepWood = [] {
      const char *text = std::getenv("TRIAEVUM_VR_KEEP_WOOD");
      return text == nullptr || text[0] != '0';
    }();
    visibility.VrKeepWood = keepWood && visibility.VrWide;
  }
  // Actors wholly behind one of the Temple courtyard's walls from wherever the eyes can be are no candidates for the
  // wide visibility (oot3d_vr_court_wall.h; TRIAEVUM_VR_COURTYARD_OCCLUSION=0 off)
  visibility.VrWalls = visibility.VrWide && processStorage && Oot3dNativeGame::VrCourtOcclusionOn()
                           ? VrTownCourtWallEye(processStorage->Memory(), visibility.VrWallEyeLow, visibility.VrWallEyeHigh)
                           : uint8_t{0};
  {
    static auto since = std::chrono::steady_clock::now();
    static uint64_t before = 0U;
    if (std::chrono::steady_clock::now() - since >= std::chrono::seconds(10)) {
      since = std::chrono::steady_clock::now();
      if (visibility.VrWallHidden != before)
        std::fprintf(stderr, "TRIAEVUM_VR actors behind the Temple courtyard's walls (10 s): %llu left out of the wide "
                             "visibility's walks\n", static_cast<unsigned long long>(visibility.VrWallHidden - before));
      before = visibility.VrWallHidden;
    }
  }
  // The wide visibility's reach: TRIAEVUM_VR_ACTOR_DISTANCE=<multiple of an actor's own reach> (the extended draw
  // distance's 5 at most; 0 or 5: that)
  {
    static const float reach = [] {
      const char *text = std::getenv("TRIAEVUM_VR_ACTOR_DISTANCE");
      const float value = text != nullptr ? std::strtof(text, nullptr) : kVrActorDistanceDefault;
      return std::isfinite(value) && value >= 1.0F ? value : 0.0F;
    }();
    visibility.VrDistanceMultiplier = reach;
  }
  visibility.ExtendedDrawDistance = graphics.ExtendedDrawDistance || visibility.VrWide;
  visibility.Presentation = widescreenProjection.Projection.Presentation;
  visibility.FovMultiplier = graphics.FovMultiplier;
  // Off stops new extra loads; resident slots keep their hooks until they
  // retire (ObjectBankExtension::ShouldObserve).
  if (objectBankStorage) objectBankStorage->SetEnabled(graphics.ExtendedDrawDistance);
}

Fast::Renderer3ds::PicaFrameCompositionPolicy NativeA32WindowSession::ResolveFrameCompositionPolicy(const Fast::Extension::PresentationPacingPolicy& pacing) {
  auto policy = pacing.Composition;
  policy.NativeRateHz = frameRateContract.SimulationRateHz;
  if (!frameRateContract.VisualInterpolationAllowed) {
    policy.Interpolation =
        Fast::Extension::NativeVisualInterpolationMode::Disabled;
    policy.FixedSampleMultiplier = 1U;
  }
  return policy;
}

} // namespace Oot3dA32Window
