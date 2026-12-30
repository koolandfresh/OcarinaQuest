// Native A32 window session: one frame of the loop and the renderer-side work it schedules.
#include "oot3d_native_a32_window_session.h"
#include "oot3d_overlay_acceptance_driver.h"
#include "fast/vr/vr_dialogue.h"
#include "fast/vr/vr_head.h"
#include "oot3d_hang_watchdog.h"
#include "oot3d_vr_staff_notes.h"
#include "oot3d_vr_camera.h"
#include "oot3d_vr_combat.h"
#include "oot3d_vr_wheel.h"
#include "oot3d_vr_input.h"
#include "oot3d_vr_pause.h"
#include "oot3d_vr_randomizer_handover.h"
#include "oot3d_vr_file_select.h"
#include "oot3d_vr_stone.h"
#include "oot3d_vr_wrist_grid.h"
#include "oot3d_vr_town.h"
#include "oot3d_vr_trials.h"
#include "oot3d_vr_file_settings.h"
#include "oot3d_vr_sound.h"
#include "oot3d_vr_audio3d.h"
#include "oot3d_vr_music.h"
#include "oot3d_vr_dialogue_bubble.h"
#include "oot3d_vr_item_get.h"

#include <chrono>
#include <filesystem>
#include <map>
#include <utility>
#include "fast/extension/visual_clock.h"
#include "fast/extension/presentation_freeze.h"
#include "fast/renderer3ds/pica_surface_debug.h"
#include "fast/renderer3ds/pica_vrs_state.h"
#include "oot3d/renderer/ui_presentation_layout.h"
#include "oot3d_hud_button_labels.h"
#include "oot3d_native_room_shadow_shell.h"
#include "oot3d_vr_arms.h"
#include "ship/config/Config.h"
#include "three_ds_touch_overlay_settings.h"
#if defined(__ANDROID__)
#include "android_host.h"
#include <sys/resource.h>
#endif

namespace Oot3dA32Window {
static_assert(kVrHudRenderTargetNamespace == Fast::Vr::kHudRenderTargetNamespace);
static_assert(kVrDialogueRenderTargetNamespace == Fast::Vr::kDialogueRenderTargetNamespace);

namespace {

// VR's smooth transitions in the window host (Fast::Vr::SmoothTransitions):
// - vrQuitFade: the pause panel's Quit to title chosen at this time - the view fading to black, the game held as the
//   panel left it; the game's own quit once it is black
// - vrVisualHold: the panel's save running the game's frames (their file work needs them) - those frames' pictures are
//   not taken, so the eyes keep the held one; their sound is not played and they get no input. Until the panel closes.
// - VrGameAudioFade: the game's sound faded out as a hold begins (the panel, a quit) and in as it ends, not cut
std::optional<std::chrono::steady_clock::time_point> vrQuitFade;
bool vrVisualHold = false;
// - vrHudNamespace (render thread): the target the panel's last replay was drawn into - the HUD's own, or the finer one
//   while a dialogue page is shown - and so the one its picture is shown again from
uint64_t vrHudNamespace = kVrHudRenderTargetNamespace;
// The dialogue page of the game's frame shown, for its bubble (none: not shown)
Fast::Vr::DialoguePage VrShownDialogue(const std::optional<Oot3dNativeGame::TopScreenNativeLabelRecord> &labels) {
  Fast::Vr::DialoguePage dialogue;
  if (!labels) return dialogue;
  dialogue.Number = labels->DialogueNumber;
  dialogue.Turning = labels->DialogueTurning, dialogue.Closing = labels->DialogueClosing, dialogue.Opening = labels->DialogueOpening;
  if (!labels->DialoguePage && !labels->MessageBox) return dialogue;
  if (labels->DialoguePage) {
    dialogue.Shown = true;
    std::copy_n(labels->DialoguePage->begin(), 4, dialogue.Bubble);
    std::copy_n(labels->DialoguePage->begin() + 4, 4, dialogue.Image);
    dialogue.Wood = labels->DialogueWood;
  } else {
    dialogue.OnPanel = true;
    std::copy_n(labels->MessageBox->begin(), 4, dialogue.Image);
  }
  // Its larger copy goes where the wheels' pictures are, so never with one of those
  Fast::Vr::Pose pose;
  dialogue.Fine = !VrWheelShown() && !VrWristGridOpen() && !Fast::Vr::ArrowPickerPose(&pose);
  return dialogue;
}
// The dialogue's place in the frame whose draws are being made
void RecordVrDialogue(oot3d::recomp::a32::MemoryBus &memory, Oot3dNativeGame::TopScreenNativeLabelRecord *record) {
  record->DialoguePage = ReadVrDialoguePage(memory);
  const auto state = ReadVrDialogueState();
  record->DialogueNumber = state.Number, record->DialogueWood = state.Wood;
  record->DialogueTurning = state.Turning, record->DialogueClosing = state.Closing;
  record->DialogueOpening = state.Opening && !record->DialoguePage;
  if (!record->DialoguePage && !record->DialogueOpening) record->MessageBox = ReadVrMessageBox(memory);
}
// - the game over's page (vrGameOver): the VR panel shows its question; the player's own input is withheld from the game
//   and an answer chosen on the panel is given as the game's own - its cursor put on it, then A
struct VrGameOverDrive {
  bool Page = false;            // The game's game-over page is up (its question, or its way to one)
  uint32_t Controller = 0U;     // The lower screen's controller ([0x5C588C]) the page runs on
  uint8_t Step = 0U;            // Its step (+0x8): 4 asks save?, 10 continue?
  int Answer = -1;              // Being given: 0 the first answer (yes), 1 the second
  uint8_t AnsweredStep = 0U;    // The step it answers
  int AnswerFrames = 0, Tries = 0;
  bool SaveChosen = false;      // Save? answered yes: the steps after it are its saving
  // Continue? answered no - to the title: the view fades to black (as a quit's) and stays so until that play state has
  // ended (its game, and when); the game goes from its page straight to the title, its game mode never left 0
  uint32_t QuitGame = 0U;
  std::chrono::steady_clock::time_point QuitAt{};
} vrGameOver;
struct VrGameAudioFade {
  std::vector<int16_t> Recent;   // The game's last sound queued, stereo, at most kKeep frames
  uint32_t FadeInDone = 0U, FadeInFrames = 0U;
  static constexpr double kKeep = 0.25, kFade = 0.1;   // Seconds
} vrAudioFade;

// The game's sound on its way to the output (the DSP's mix of a refresh): faded in after a hold, kept for a fade-out
void NoteVrGameAudio(std::vector<int16_t> &samples, int32_t rate) {
  auto &fade = vrAudioFade;
  if (fade.FadeInDone < fade.FadeInFrames) {
    for (size_t at = 0; at + 1U < samples.size() && fade.FadeInDone < fade.FadeInFrames; at += 2U, ++fade.FadeInDone) {
      const float gain = static_cast<float>(fade.FadeInDone) / static_cast<float>(fade.FadeInFrames);
      samples[at] = static_cast<int16_t>(samples[at] * gain);
      samples[at + 1U] = static_cast<int16_t>(samples[at + 1U] * gain);
    }
  }
  fade.Recent.insert(fade.Recent.end(), samples.begin(), samples.end());
  const size_t keep = static_cast<size_t>(VrGameAudioFade::kKeep * rate) * 2U;
  if (fade.Recent.size() > keep) fade.Recent.erase(fade.Recent.begin(), fade.Recent.end() - static_cast<std::ptrdiff_t>(keep));
}

// A hold begins: what of the game's sound is still queued goes out fading over its first tenth of a second (then
// silence), in place of the hard stop where the queue ran dry
void FadeOutVrGameAudio(Ship::AudioPlayer &player) {
  auto &fade = vrAudioFade;
  fade.FadeInDone = fade.FadeInFrames = 0U;
  // Directional sound's output thread owns the player: it fades out what it holds itself (the player's queue and
  // its ring, positioned voices included); the panel's own sounds after this play as usual
  if (VrAudio3dOwnsOutput()) {
    VrAudio3dFadeOut(VrGameAudioFade::kFade);
    fade.Recent.clear();
    return;
  }
  const int32_t rate = player.GetSampleRate();
  const size_t queued = static_cast<size_t>(std::max(0, player.Buffered()));
  const size_t frames = std::min(queued, fade.Recent.size() / 2U);
  if (frames == 0U || rate <= 0) return;
  std::vector<int16_t> tail(fade.Recent.end() - static_cast<std::ptrdiff_t>(frames * 2U), fade.Recent.end());
  const size_t length = std::min(frames, static_cast<size_t>(VrGameAudioFade::kFade * rate));
  for (size_t frame = 0; frame < frames; ++frame) {
    const float gain = frame < length ? 1.0F - static_cast<float>(frame) / static_cast<float>(length) : 0.0F;
    tail[frame * 2U] = static_cast<int16_t>(tail[frame * 2U] * gain);
    tail[frame * 2U + 1U] = static_cast<int16_t>(tail[frame * 2U + 1U] * gain);
  }
  tail.resize(length * 2U);
  player.Flush();
  if (!tail.empty()) player.Play(reinterpret_cast<const uint8_t *>(tail.data()), tail.size() * sizeof(int16_t));
  fade.Recent.clear();
}

void FadeInVrGameAudio(int32_t rate) {
  vrAudioFade.FadeInDone = 0U;
  vrAudioFade.FadeInFrames = rate > 0 ? static_cast<uint32_t>(VrGameAudioFade::kFade * rate) : 0U;
}

// The host's menus over a held game (the pause panel, the in-game menu, the VR settings window): the game's frames stop,
// its sound does not. The game's main thread (the guest's primary thread: its frames, its actors, its requests for
// sounds) is parked, while the guest clock keeps going and the DSP's frames are still mixed, so the game's sound
// threads go on playing what they play - the music's sequences, the ambience, the tails of sounds already started.
// Nothing the game would start in a frame is started. TRIAEVUM_PAUSE_SOUND=0: no game sound while
// held, faded out as the hold begins. TRIAEVUM_PAUSE_SOUND_TRACE=1: a line a second while it runs, and the open
// and close.
bool HeldGameSoundEnabled() {
  static const bool enabled = [] {
    const char *value = std::getenv("TRIAEVUM_PAUSE_SOUND");
    return value == nullptr || std::string_view(value) != "0";
  }();
  return enabled;
}
bool HeldGameSoundTrace() {
  static const bool enabled = [] {
    const char *value = std::getenv("TRIAEVUM_PAUSE_SOUND_TRACE");
    return value != nullptr && *value != '\0' && *value != '0';
  }();
  return enabled;
}
bool vrHeldGameSound = false;   // This host frame: the game held under a host menu, its sound running

// The host's own sounds over the game's (the pause panel's sounds, its song demo, the volume's preview tone) while
// the game's sound runs on under a menu: mixed into the game's samples on their way to the output, so they neither
// wait behind the game's sound nor cut it
struct HostVoice {
  const std::vector<int16_t> *Pcm = nullptr;   // Stereo at the output's rate; owned elsewhere (Own when empty)
  std::vector<int16_t> Own;
  size_t At = 0U;
  bool Demo = false, Cursor = false;
};
std::vector<HostVoice> vrHostVoices;

void MixVrHostVoices(std::vector<int16_t> &samples) {
  if (vrHostVoices.empty() || samples.empty()) return;
  for (auto &voice : vrHostVoices) {
    const auto &pcm = voice.Pcm != nullptr ? *voice.Pcm : voice.Own;
    const size_t count = std::min(samples.size(), pcm.size() - std::min(voice.At, pcm.size()));
    for (size_t index = 0; index < count; ++index)
      samples[index] = static_cast<int16_t>(std::clamp(static_cast<int32_t>(samples[index]) + pcm[voice.At + index], -32768, 32767));
    voice.At += count;
  }
  std::erase_if(vrHostVoices, [](const HostVoice &voice) {
    return voice.At >= (voice.Pcm != nullptr ? voice.Pcm->size() : voice.Own.size());
  });
}

// Tests: TRIAEVUM_VR_TEST_SAMPLE_ALPHA=<0..1> takes every sample between two game frames at that point between
// them (where the presentation clock would put it otherwise): a fixed in-between picture to measure against the
// frames' own (first person's hands held still must not move between them)
float TestSampleAlpha(float alpha) {
  static const float forced = [] {
    const char *value = std::getenv("TRIAEVUM_VR_TEST_SAMPLE_ALPHA");
    return value != nullptr ? std::strtof(value, nullptr) : -1.0F;
  }();
  return forced > 0.0F && forced < 1.0F && alpha < 1.0F ? forced : alpha;
}

// VR pacing switches (oot3d_vr_pacing.h), each on unless set to 0:
// TRIAEVUM_VR_PACE_CLOCK: the presentation clock counted in picture slots (0: the game thread's wall clock);
// TRIAEVUM_VR_PACE_SAMPLES: interpolation samples placed on the game's refresh timeline (0: the scheduler's
// 30 Hz sample phase, which is not tied to when a game frame arrives).
// TRIAEVUM_VR_PACE_TRACE=1 adds a line per picture to the 10-second pacing line.
bool VrPaceSwitch(const char *name) {
  const char *value = std::getenv(name);
  return value == nullptr || std::string_view(value) != "0";
}
bool VrPictureClockEnabled() {
  static const bool enabled = VrPaceSwitch("TRIAEVUM_VR_PACE_CLOCK");
  return enabled;
}
bool VrSampleClockEnabled() {
  static const bool enabled = VrPaceSwitch("TRIAEVUM_VR_PACE_SAMPLES");
  return enabled;
}
bool VrPaceTrace() {
  static const bool enabled = [] {
    const char *value = std::getenv("TRIAEVUM_VR_PACE_TRACE");
    return value != nullptr && std::string_view(value) != "0";
  }();
  return enabled;
}

uint64_t HashDiagnosticBytes(std::span<const uint8_t> bytes) noexcept {
  uint64_t hash = 14695981039346656037ULL;
  for (const uint8_t byte : bytes) {
    hash ^= byte;
    hash *= 1099511628211ULL;
  }
  return hash;
}

bool IsNativeFrontendOpaqueTargetInitializationDraw(
    const Oot3dNativeGame::Oot3dPicaDrawSubmission &draw) {
  const auto &state = draw.State;
  const auto &blend = state.OutputMerger.Blend;
  const auto &depth = state.OutputMerger.Depth;
  const bool hasTexture =
      std::any_of(state.Textures.begin(), state.Textures.end(),
                  [](const auto &texture) { return texture.Enabled; });
  // Native UI targets include rotated/padded storage outside the logical
  // viewport, so framebuffer dimensions cannot establish whether this copy
  // quad initializes the frontend canvas. The replacement blend/depth state
  // identifies that operation; its association with CommonBackground00's
  // target AND viewport is checked by the caller, preserving the scene clear.
  return !hasTexture && state.VertexInput.Indexed &&
         state.VertexInput.VertexCount == 4U &&
         state.OutputMerger.ColorWriteMask == 0x0FU &&
         state.OutputMerger.LogicOperation ==
             Oot3dNativeGame::Oot3dPicaLogicOperation::Copy &&
         blend.Enabled &&
         blend.SourceColor == Oot3dNativeGame::Oot3dPicaBlendFactor::One &&
         blend.DestinationColor ==
             Oot3dNativeGame::Oot3dPicaBlendFactor::Zero &&
         blend.SourceAlpha == Oot3dNativeGame::Oot3dPicaBlendFactor::One &&
         blend.DestinationAlpha ==
             Oot3dNativeGame::Oot3dPicaBlendFactor::Zero &&
         depth.TestEnabled && depth.WriteEnabled &&
         depth.Compare == Oot3dNativeGame::Oot3dPicaCompareFunction::Always;
}

Oot3dNativeGame::NativeGuestClockDeadlineResolution AdvanceGuestClockTo(
    Oot3dNativeGame::NativeA32Process &process,
    Oot3dNativeGame::NativeA32CtrHostServices &hostServices,
    Oot3dNativeGame::NativeA32ProcessRunResult &processResult,
    uint64_t deadline, uint32_t wholeAotBlockBudget) {
  auto resolution = Oot3dNativeGame::ResolveNativeGuestClockDeadline(
      hostServices.SystemTicks(), deadline);
  if (resolution.OvershootTicks != 0U) {
    return resolution;
  }
  while (processResult.Kind !=
         Oot3dNativeGame::NativeA32ProcessRunKind::Terminated) {
    const auto wakeTick = hostServices.NextSleepWakeTick();
    if (!wakeTick.has_value() || *wakeTick > deadline) {
      break;
    }
    const uint64_t currentTick = hostServices.SystemTicks();
    hostServices.AdvanceSystemTicks(
        *wakeTick > currentTick ? *wakeTick - currentTick : 0U);
    processResult = RunUntilGuestWait(process, wholeAotBlockBudget);
    RequireRunnableGuest(processResult);
    resolution = Oot3dNativeGame::ResolveNativeGuestClockDeadline(
        hostServices.SystemTicks(), deadline);
    if (resolution.OvershootTicks != 0U) {
      return resolution;
    }
  }
  resolution = Oot3dNativeGame::ResolveNativeGuestClockDeadline(
      hostServices.SystemTicks(), deadline);
  if (resolution.AdvanceTicks != 0U) {
    hostServices.AdvanceSystemTicks(resolution.AdvanceTicks);
  }
  return resolution;
}

// A guest run ends when every guest thread waits - but the game's thread asleep for a moment in the middle of its
// frame has not finished it. Its mesh uploads (0x348BE4: effects' trails and sparks, arrows, enemies' parts) sleep
// 100 us between their GL steps and go on filling whichever buffer is bound when they wake. The host calls into
// the game between its frames (the VR hands' line tests, the sword's sparks, an arrow put on the string, the
// trials' spawns), and several of those calls upload a mesh themselves. Made while the game's thread sleeps inside
// an upload, such a call leaves its own - smaller - buffer bound; the game's glBufferSubData (0x2D14C4) checks no
// bounds, so the rest of the first mesh goes over the end of that buffer and over the graphics heap's block
// headers. The heap's free list is lost, its next allocation returns nothing, and the game faults on the
// missing buffer record (pc 0x002C156C, lr 0x00348EA8) or wherever it meets the damage first.
// So a guest run is carried on through such short sleeps, on the guest clock, until the game's thread waits for
// something else: up to `deadlineTick` - the sleeps the next refresh's clock advance would have run anyway, only
// run before the host's calls instead of after them. TRIAEVUM_GUEST_SLEEP_SETTLE=0: not carried on (tests).
struct GuestSleepSettle {
  uint32_t Sleeps = 0;
  uint64_t Ticks = 0;
  bool StillAsleep = false;   // the game's thread sleeps on: a long sleep, or the deadline reached
};

GuestSleepSettle RunGuestThroughShortSleeps(
    Oot3dNativeGame::NativeA32Process &process,
    Oot3dNativeGame::NativeA32CtrHostServices &hostServices,
    Oot3dNativeGame::NativeA32ProcessRunResult &processResult,
    uint64_t deadlineTick, uint32_t wholeAotBlockBudget) {
  static const bool enabled = [] {
    const char *value = std::getenv("TRIAEVUM_GUEST_SLEEP_SETTLE");
    return value == nullptr || value[0] != '0';
  }();
  constexpr uint64_t kShortSleepTicks = kCtrArm11TicksPerSecond / 1000U;   // 1 ms: ten of the uploads' sleeps
  constexpr uint32_t kMostSleeps = 4000U;
  GuestSleepSettle settle;
  if (!enabled) return settle;
  while (processResult.Kind != Oot3dNativeGame::NativeA32ProcessRunKind::Terminated &&
         !process.PrimaryThreadParked() &&
         process.PrimaryThreadStatus() == Oot3dNativeGame::NativeA32ThreadStatus::Waiting) {
    const auto wakeTick = hostServices.SleepWakeTick(process, 0U);
    if (!wakeTick.has_value()) break;   // It waits for an event (the VBlank, a GPU completion): not asleep
    const uint64_t currentTick = hostServices.SystemTicks();
    const uint64_t sleepTicks = *wakeTick > currentTick ? *wakeTick - currentTick : 0U;
    if (sleepTicks > kShortSleepTicks || *wakeTick > deadlineTick || settle.Sleeps >= kMostSleeps) {
      settle.StillAsleep = true;
      break;
    }
    hostServices.AdvanceSystemTicks(sleepTicks);
    settle.Ticks += sleepTicks;
    ++settle.Sleeps;
    processResult = RunUntilGuestWait(process, wholeAotBlockBudget);
    RequireRunnableGuest(processResult);
  }
  return settle;
}

// Past what a refresh can carry the game's thread through - while the game loads, its uploads run for many
// refreshes on end - a host call can still be made while that thread sleeps in the middle of its work. Such a
// call must not change what the work goes on with: the uploads (the effects' 0x348BE4, the models' 0x31FF64) fill
// "the bound buffer" across their sleeps, and a host call that uploads something of its own (an enemy spawned,
// the sword's sparks) binds its own. So the game's GL buffer bindings - the array and the element buffer, each
// its name in the GL state and its object in the name table, as glBindBuffer 0x2D15D8 stores them - are noted
// before a host call made while the game's thread sleeps, and put back after it. Only for OoT3D's code as this
// runtime knows it (the instructions that store the bindings are checked): nothing is done for another game.
// TRIAEVUM_HOST_CALL_GL_BINDINGS=0: not kept (tests).
struct HostCallGlBindings {
  Oot3dNativeGame::NativeA32Process *Process = nullptr;
  Oot3dNativeGame::NativeA32CtrHostServices *HostServices = nullptr;
  bool Held = false;
  std::array<uint32_t, 4> Address{}, Value{};
};

void HostCallGlBindingsScope(bool begin, uint32_t entryAddress, void *user) {
  auto &held = *static_cast<HostCallGlBindings *>(user);
  if (held.Process == nullptr || held.HostServices == nullptr) return;
  auto &memory = held.Process->Memory();
  if (begin) {
    held.Held = false;
    static const bool enabled = [] {
      const char *value = std::getenv("TRIAEVUM_HOST_CALL_GL_BINDINGS");
      return value == nullptr || value[0] != '0';
    }();
    // Asleep (SleepThread), not waiting for an event - the VBlank's, between its frames, is where a call belongs
    if (!enabled || held.Process->PrimaryThreadStatus() != Oot3dNativeGame::NativeA32ThreadStatus::Waiting ||
        !held.HostServices->SleepWakeTick(*held.Process, 0U).has_value())
      return;
    // glBindBuffer's own stores: the array buffer's name (state + 0x50C) and object (table + 0x808), the element
    // buffer's (state + 0x508, table + 0x80C)
    static constexpr std::array<std::pair<uint32_t, uint32_t>, 5> kCode{{{0x002D15D8U, 0xE92D4FF8U},
                                                                         {0x002D17E0U, 0x0584550CU},
                                                                         {0x002D17E8U, 0x05806808U},
                                                                         {0x002D17F4U, 0x05845508U},
                                                                         {0x002D17FCU, 0x0580680CU}}};
    for (const auto &[address, expected] : kCode) {
      uint32_t word = 0U;
      if (!memory.Read32(address, &word) || word != expected) return;
    }
    uint32_t stateAt = 0U, state = 0U, tableAt = 0U, table = 0U;
    if (!memory.Read32(0x002D19F0U, &stateAt) || !memory.Read32(stateAt, &state) || state == 0U ||
        !memory.Read32(0x002D19F4U, &tableAt) || !memory.Read32(tableAt, &table) || table == 0U)
      return;
    held.Address = {table + 0x808U, table + 0x80CU, state + 0x50CU, state + 0x508U};
    for (size_t i = 0; i < held.Address.size(); ++i)
      if (!memory.Read32(held.Address[i], &held.Value[i])) return;
    held.Held = true;
    return;
  }
  if (!held.Held) return;
  held.Held = false;
  unsigned changed = 0U;
  for (size_t i = 0; i < held.Address.size(); ++i) {
    uint32_t now = 0U;
    if (memory.Read32(held.Address[i], &now) && now != held.Value[i] && memory.Write32(held.Address[i], held.Value[i]))
      ++changed;
  }
  static unsigned shown = 0U;
  if (changed != 0U && shown < 20U) {
    ++shown;
    std::fprintf(stderr, "TRIAEVUM a host call (the game's 0x%08X) was made while the game's thread slept in the "
                         "middle of its work: the buffers that work had bound are bound again (array %08X, element "
                         "%08X)\n",
                 entryAddress, held.Value[0], held.Value[1]);
  }
}

// The hold rings (0x005CCA90): the D-pad picker's X clear and the shortcut
// row's A open. Black sectors, then the yellow fill, as free quads of the
// OcarinaPage texture under their layer-38 glyphs.
void AppendTopScreenDpadPickerHoldRings(
    const Oot3dNativeGame::Oot3dNativeUiLifecycleBridge &bridge,
    std::vector<oot3d::ui::UiPrimitive> &primitives) {
  const auto &clear = bridge.TopScreenDpadPickerCursor();
  const auto &open = bridge.TopScreenItemsShortcutCursor();
  if (clear.Count == 0U && open.Count == 0U) {
    return;
  }
  const auto texture = bridge.NativePauseSharedTextureIdentity(
      oot3d::ui::UiPauseSharedTextureSlot::OcarinaPage);
  if (!texture.has_value()) {
    return;
  }
  unsigned sourceQuad = 0U;
  for (const auto *ring : {&clear, &open}) {
    const unsigned count = std::min<unsigned>(ring->Count, ring->Quads.size());
    for (unsigned index = 0; index < count; ++index) {
      const auto &quad = ring->Quads[index];
      oot3d::ui::UiPrimitive primitive;
      primitive.subsystem = oot3d::ui::UiSubsystem::Items;
      primitive.role = oot3d::ui::UiPrimitiveRole::PauseCursor;
      primitive.owner_address = 0x005CCA90U;
      primitive.source_quad = sourceQuad++;
      primitive.texture = *texture;
      // 0x005CBD64's material: RGB is the vertex colour; alpha is the
      // filtered texel alpha (the opaque 425..426 line) times the vertex
      // alpha, scaled by 2 and saturated.
      primitive.texture_alpha_only = true;
      primitive.texture_alpha_scale = ring->TextureAlphaScale;
      primitive.color = quad.Color;
      primitive.layer = 37U;
      std::array<oot3d::ui::UiVertex, 4> corners{};
      float left = quad.Vertices[0].X, right = left;
      float top = quad.Vertices[0].Y, bottom = top;
      for (std::size_t corner = 0; corner < corners.size(); ++corner) {
        const auto &vertex = quad.Vertices[corner];
        corners[corner] = {vertex.X, vertex.Y, vertex.U, vertex.V};
        left = std::min(left, vertex.X);
        right = std::max(right, vertex.X);
        top = std::min(top, vertex.Y);
        bottom = std::max(bottom, vertex.Y);
      }
      primitive.destination = {left, top, right - left, bottom - top};
      primitive.corners = corners;
      primitives.push_back(std::move(primitive));
    }
  }
}

} // namespace

bool NativeA32WindowSession::RunFrame() {
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
  if(controlConfigRuntime) Oot3dNativeGame::DriveOverlayAcceptance(presentationFrameCount,*controlConfigRuntime);
#endif
  auto &process = *processStorage;
  auto &uiLifecycleBridge = *uiLifecycleBridgeStorage;
  auto &window = *windowPointer;
  auto &api = *apiPointer;
  auto &preparationScreen = *preparationScreenStorage;
  auto &ocarinaText = *ocarinaTextStorage;
  auto &n64UiRenderer = *n64UiRendererStorage;
  auto &inGameMenu = *inGameMenuStorage;
  auto &picaSemanticTrace = *picaSemanticTraceStorage;
  auto &presentationScheduler = *presentationSchedulerStorage;
  auto &realtimePacer = *realtimePacerStorage;
  {
    // The game's GL buffer bindings kept across a host call made in the middle of its work (HostCallGlBindingsScope)
    static HostCallGlBindings glBindings;
    glBindings.Process = &process;
    glBindings.HostServices = &*hostServicesStorage;
    process.SetHostCallScope(&HostCallGlBindingsScope, &glBindings);
  }
  const auto phaseBeforeFrame = phaseTiming.Values();
  const double nestedGuestBeforeFrame = phaseTiming.GuestInsidePicaSubmitSeconds;
  const double guestClockBeforeFrame = phaseTiming.GuestClockSeconds;
  // PERF profile: the frame's waits and (profile runs) its guest work, as
  // deltas of these, for the benchmark window and its longest frame.
  const auto waitsBeforeFrame = FrameWaitValues();
  const uint64_t vblanksBeforeFrame = vblankCount;
  const auto processTimingBeforeFrame = launch.ProfileA32Runtime
      ? process.TimingStats() : Oot3dNativeGame::NativeA32ProcessTimingStats{};
  const auto ctrTimingBeforeFrame = launch.ProfileA32Runtime
      ? hostServicesStorage->RuntimeProfile() : Oot3dNativeGame::NativeA32CtrRuntimeProfile{};
  widescreenProjection.CurrentHostFrame =
      static_cast<uint32_t>(presentationFrameCount);
  WindowDemoFrameTiming frameTiming;
  // Input sampling waits come first. With parallel presentation the next
  // frame starts only once the previous one has ended (presented); then it
  // begins its renderer frame (frame slot fence and swapchain image
  // acquisition, where VSync waits) and only then pumps events and polls
  // input. Sampled before those waits, the input aged behind them: at 60 Hz
  // with VSync, 33 ms median parallel and 16 serial, now 8-10 ms at the same
  // frame rate (docs/TRIAEVUM_PARALLEL_PRESENTATION.md).
  // TRIAEVUM_INPUT_ADMISSION=1 keeps only the wait for the previous frame and
  // =0 restores the early sampling, for comparisons.
  // Admission policy (oot3d_native_input_admission.h): auto suspends it while
  // admitted refresh frames keep missing their presentation deadline.
  {
    const uint64_t paced = admittedRefreshFramesPaced.load(std::memory_order_acquire);
    const uint64_t late = admittedRefreshFramesLate.load(std::memory_order_acquire);
    inputAdmission.ObserveRefreshFrames(paced - admittedRefreshFramesPacedSeen,
                                        late - admittedRefreshFramesLateSeen);
    admittedRefreshFramesPacedSeen = paced;
    admittedRefreshFramesLateSeen = late;
    const uint64_t overlappedPaced =
        overlappedRefreshFramesPaced.load(std::memory_order_acquire);
    const uint64_t overlappedLate =
        overlappedRefreshFramesLate.load(std::memory_order_acquire);
    inputSampleDelay.ObserveRefreshFrames(
        overlappedPaced - overlappedRefreshFramesPacedSeen,
        overlappedLate - overlappedRefreshFramesLateSeen);
    overlappedRefreshFramesPacedSeen = overlappedPaced;
    overlappedRefreshFramesLateSeen = overlappedLate;
  }
  const bool frameAdmitted = inputAdmission.BeginFrame();
  if (frameAdmitted) inputSampleDelay.Reset();
  const bool lateInputSample = frameAdmitted && inputAdmissionLateSampling;
  if (frameAdmitted) {
    const auto inFlightWaitStart = std::chrono::steady_clock::now();
    renderStream.WaitForFramesInFlight(0U);
    framesInFlightWaitSeconds += SecondsSince(inFlightWaitStart);
  }
  const bool windowFrameReady = PrepareNextWindowDemoFrame(hostArgs, window, timing, frameTiming);
  // PrepareNextWindowDemoFrame pumped the window's events.
  windowResponsiveness->Pumped(std::chrono::steady_clock::now());
  if (!windowFrameReady) {
    return true;
  }
  // Main-thread work of this presentation, reported to the performance hint
  // session without the admission wait and any input sample delay.
  const auto mainWorkStart = std::chrono::steady_clock::now();
  std::chrono::steady_clock::duration mainWorkIdle{};
  // The SDL events just pumped are the physical input this frame polls.
  auto inputPumpTime = std::chrono::steady_clock::now();
  // VR: paced to the headset's refresh rate instead of the frame-rate setting
  const uint32_t vrPresentationRate = Fast::Vr::PresentationRateHz();
  const auto requestedPresentationPolicy =
      vrPresentationRate != 0U
          ? Fast::Extension::ResolveHeadsetPresentationPacingPolicy(vrPresentationRate)
          : Fast::Extension::ResolvePresentationPacingPolicy(
                Fast::Extension::GraphicsSettingsRuntime::Instance()
                    .Snapshot()
                    .FrameRate);
  if (Fast::Extension::PresentationPacingPolicyChanged(
          presentationPacingPolicy, requestedPresentationPolicy)) {
    const auto requestedCompositionPolicy =
        ResolveFrameCompositionPolicy(requestedPresentationPolicy);
    const bool previousInterpolationEnabled = guestInterpolationEnabled;
    const bool requestedInterpolationEnabled =
        Oot3dNativeGame::ShouldUseNativeVisualInterpolation(
            frameRateContract,
            requestedCompositionPolicy.InterpolationEnabled());
    const bool compositionModeChanged =
        guestCompositionPolicy.Interpolation !=
            requestedCompositionPolicy.Interpolation ||
        guestCompositionPolicy.FixedSampleMultiplier !=
            requestedCompositionPolicy.FixedSampleMultiplier;
    presentationPacingPolicy = requestedPresentationPolicy;
    guestCompositionPolicy = requestedCompositionPolicy;
    guestInterpolationEnabled = requestedInterpolationEnabled;
    renderStream.Submit([&, requestedPresentationPolicy,
                         requestedCompositionPolicy,
                         requestedInterpolationEnabled,
                         previousInterpolationEnabled,
                         compositionModeChanged] {
    frameCompositionPolicy = requestedCompositionPolicy;
    realtimePacer.Configure(requestedPresentationPolicy.Enabled &&
                                !hostArgs.ThroughputBenchmark,
                            requestedPresentationPolicy.TargetRateHz);
    visualSampleCadence.Configure(
        frameCompositionPolicy.FixedMultiplier()
            ? frameCompositionPolicy.FixedSampleMultiplier
            : 0U);
    visualInterpolationEnabled = requestedInterpolationEnabled;
    if (compositionModeChanged) {
      ++visualContinuityEpoch;
    }
    if (previousInterpolationEnabled != visualInterpolationEnabled) {
      preparedVisualTransition.Reset();
      visualContinuityTracker = {};
      previousVisualFrame.reset();
      latestVisualFrame.reset();
      latestVisualTransitionContinuous = false;
      visualSampleCadence.Reset();
    }
    });
  }
  const uint32_t presentationPeriodMicroseconds =
      presentationPacingPolicy.Enabled && presentationPacingPolicy.TargetRateHz != 0U &&
              !hostArgs.ThroughputBenchmark
          ? 1000000U / presentationPacingPolicy.TargetRateHz
          : 0U;
  inputSampleDelay.Configure(presentationPeriodMicroseconds);
  if (presentationPeriodMicroseconds != 0U) {
    const std::chrono::nanoseconds period(
        static_cast<int64_t>(presentationPeriodMicroseconds) * 1000);
    if (!mainPerformanceHintTried) {
      mainPerformanceHintTried = true;
      (void)mainPerformanceHint.Open(
          {Oot3dNativeGame::NativePerformanceHintSession::CurrentThreadId()}, period);
    }
    mainPerformanceHint.UpdateTarget(period);
  }
  const auto presentationTime = std::chrono::steady_clock::now();
  renderStream.Submit([&, presentationTime] {
    realtimePacer.ObservePresentation(presentationTime);
  });
  const double wallElapsedSeconds =
      hostArgs.FixedDeltaSeconds > 0.0
          ? hostArgs.FixedDeltaSeconds
          : std::chrono::duration<double>(presentationTime -
                                          lastPresentationTime)
                .count();
  // VR: replaced below by the picture clock's step once the hold is known
  double presentationElapsedSeconds = wallElapsedSeconds;
  lastPresentationTime = presentationTime;
  // The hang watchdog's progress: a host frame that got this far (held or not)
  Oot3dNativeGame::NoteHangWatchdogProgress();
  const auto presentationStateBeforeFrame = presentationScheduler.CaptureState();
  // The in-game menu holds the game (UX decision 3b): while it is open the
  // presentation clock does not run, so no guest refresh is due (no game
  // time, input, audio or physics) and the frame presents the last scene
  // again at the interpolation sample it last showed, with the menu over it.
  // Decided from the menu as the previous frame left it, so a frame never
  // changes its mind halfway; closing resumes from the same clock phase.
  // With the menu closed this is the unchanged schedule.
  // TRIAEVUM_FREEZE_FRAME=N (diagnostic, default off): from guest refresh N
  // on the game is held as by the menu; the last guest frame is presented
  // again (presentation_freeze.h).
  // N counts the guest refreshes after the first presented frame (the
  // loaded state's own count is the base).
  static const uint64_t freezeAfter = Fast::Extension::PresentationFreezeFrame();
  static uint64_t freezeBase = ~0ULL;
  if (freezeAfter != 0U && freezeBase == ~0ULL) freezeBase = frameCount;
  const uint64_t freezeFrame = freezeAfter != 0U ? freezeBase + freezeAfter : 0U;
  static bool freezeReported = false;
  if (freezeFrame != 0U && frameCount >= freezeFrame && !freezeReported) {
    freezeReported = true;
    std::fprintf(stderr, "[freeze] guest held at frame %llu (base %llu, +%llu), presentation %llu\n",
                 static_cast<unsigned long long>(frameCount), static_cast<unsigned long long>(freezeBase),
                 static_cast<unsigned long long>(freezeAfter), static_cast<unsigned long long>(runFrameCount));
  }
  // If an explicit developer tool has opened a host window, hold gameplay while it owns input.
  const auto vrSettingsWindow = Fast::Vr::Active() && gui ? FindSettingsWindow(*gui) : nullptr;
  const bool vrSettingsHold = vrSettingsWindow != nullptr && vrSettingsWindow->IsVisible();
  // The in-game menu too: its panel fixed in the room ahead, for its pointer, shown with the
  // HUD panel hidden
  if (Fast::Vr::Active()) Fast::Vr::SetMenuOpen(vrSettingsHold || inGameMenu.IsOpen() || VrPauseOpen() || VrFileSelectShown());
  static bool vrSettingsHeld = false;
  if (vrSettingsHold != std::exchange(vrSettingsHeld, vrSettingsHold))
    std::fprintf(stderr, "TRIAEVUM_VR settings window %s (host frame %llu)\n",
                 vrSettingsHold ? "open: the game is held" : "closed: the game runs",
                 static_cast<unsigned long long>(runFrameCount));
  // VR: the game holds while the headset's session is not focused (asleep, taken off, its system
  // menu up), and resumes when it is (no menu opens for it)
  // Also while the shader screen is up after the first frames (oot3d_native_preparation_screen.h): the game
  // does not run until every shader is made, the headset still shown the screen's notice and bar
  const bool guestHeld = inGameMenu.HoldsGame() || vrSettingsHold || Fast::Vr::HeadsetUnfocused() || VrPauseHoldsGame() ||
                         vrQuitFade.has_value() ||
                         (Fast::Vr::Requested() &&
                          preparationScreen.CurrentPhase() == Oot3dNativeGame::NativePreparationScreen::Phase::Shaders) ||
                         (freezeFrame != 0U && frameCount >= freezeFrame);
  // Held by one of the host's menus alone: the game's sound runs on (RunHeldGameSound) - not while the headset is away,
  // a quit fades out, the shader screen is up or a test freeze holds it
  {
    const bool menuHold = inGameMenu.HoldsGame() || vrSettingsHold || VrPauseHoldsGame();
    const bool heldSound = HeldGameSoundEnabled() && guestHeld && menuHold && !launch.DisableAudio &&
                           !Fast::Vr::HeadsetUnfocused() && !vrQuitFade.has_value() &&
                           !(Fast::Vr::Requested() &&
                             preparationScreen.CurrentPhase() == Oot3dNativeGame::NativePreparationScreen::Phase::Shaders) &&
                           !(freezeFrame != 0U && frameCount >= freezeFrame);
    if (heldSound != vrHeldGameSound && HeldGameSoundTrace())
      std::fprintf(stderr, "TRIAEVUM_PAUSE_SOUND %s (host frame %llu, game frame %llu, %.3f s)\n",
                   heldSound ? "held: the game's frames stop, its sound runs on" : "released: the game's frames run",
                   static_cast<unsigned long long>(runFrameCount), static_cast<unsigned long long>(frameCount),
                   std::chrono::duration<double>(presentationTime.time_since_epoch()).count());
    vrHeldGameSound = heldSound;
    if (!heldSound && guestHeld) vrHostVoices.clear();   // No game sound to carry them
    // Traced: the output's queue every tenth of a second (held or not) - a gap in the sound shows as a queue run dry
    static auto queueTraceAt = presentationTime;
    if (HeldGameSoundTrace() && audioPlayer != nullptr && audioPlayer->IsInitialized() &&
        presentationTime - queueTraceAt >= std::chrono::milliseconds(100)) {
      queueTraceAt = presentationTime;
      std::fprintf(stderr, "TRIAEVUM_PAUSE_SOUND queue %.3f s held=%d menu=%d queued=%d frames\n",
                   std::chrono::duration<double>(presentationTime.time_since_epoch()).count(), guestHeld ? 1 : 0,
                   menuHold ? 1 : 0, VrAudio3dBuffered(*audioPlayer));
    }
  }
  // VR: the scheduler advances by the picture clock (oot3d_vr_pacing.h): a picture period a host frame plus
  // the slots the render thread missed, so the game's refreshes and the interpolation samples follow the
  // headset's picture slots, not the game thread's own start times
  if (vrPresentationRate != 0U) {
    const double period = 1.0 / static_cast<double>(vrPresentationRate);
    Oot3dNativeGame::VrPictureClock::Step clockStep;
    clockStep.Elapsed = wallElapsedSeconds;
    if (guestHeld || hostArgs.FixedDeltaSeconds > 0.0 || !VrPictureClockEnabled()) {
      vrPictureClock.Reset();
    } else {
      clockStep = vrPictureClock.Advance(wallElapsedSeconds, period, Fast::Vr::MissedPictureSlots(),
                                         Fast::Vr::PacedByHeadsetFrames());
      presentationElapsedSeconds = clockStep.Elapsed;
    }
    Oot3dNativeGame::VrPacingMonitor::HostFrame hostFrame;
    hostFrame.Gap = wallElapsedSeconds;
    hostFrame.Period = period;
    hostFrame.WallElapsed = wallElapsedSeconds;
    hostFrame.ClockElapsed = presentationElapsedSeconds;
    hostFrame.ClockError = clockStep.Error;
    hostFrame.SlotsAdded = clockStep.SlotsAdded;
    hostFrame.Resynchronised = clockStep.Resynchronised && VrPictureClockEnabled() && !guestHeld;
    hostFrame.Stages = vrHostStages;
    if (vrHostFrameEnd != std::chrono::steady_clock::time_point{} && presentationTime > vrHostFrameEnd)
      hostFrame.Stages[Oot3dNativeGame::VrPacingMonitor::kBetweenFrames] =
          std::chrono::duration<double>(presentationTime - vrHostFrameEnd).count();
    if (!guestHeld) vrPacing.NoteHostFrame(hostFrame);
  }
  const auto presentationStep =
      guestHeld ? Oot3dNativeGame::NativePresentationStep{}
                : presentationScheduler.Advance(presentationElapsedSeconds);
  const uint32_t guestRefreshesDue = presentationStep.GuestRefreshesDue;
  // VR: where this host frame's picture lies on the game's refresh timeline (refreshes run once this frame's
  // are, plus the phase towards the next); held, the picture keeps the last one
  // (and while a save's frames run under the panel: their pictures are not taken - vrVisualHold)
  if (!guestHeld && !vrVisualHold)
    vrSamplePosition = static_cast<double>(frameCount + guestRefreshesDue) + presentationStep.GuestRefreshPhase;
  const float visualInterpolationAlpha =
      guestHeld || vrVisualHold ? heldVisualInterpolationAlpha
                : static_cast<float>(std::clamp(presentationStep.InterpolationAlpha, 0.0, 1.0));
  heldVisualInterpolationAlpha = visualInterpolationAlpha;
  // The host audio policy (docs/TRIAEVUM_AUDIO_SETTINGS.md): the window's
  // focus for "Mute when unfocused", and the preview tone of a volume change
  // made while the menu holds the game (no game sound runs then). The tone is
  // the host's own, played through the same output gain; it is queued only
  // while the player's queue is short, so a held arrow never piles tones up.
  // A fixed-delta run queues game audio faster than real time, so there the
  // tone waits only for the previous tone of the hold to drain
  // (Ship::AudioPreviewToneMayQueue); game audio is untouched either way.
  if (!guestHeld) {
    previewToneQueueMark = -1;
  }
  if (const auto audioPolicy = audio != nullptr ? audio->GetOutputPolicy() : nullptr) {
#if !defined(__ANDROID__)
    audioPolicy->SetWindowFocused(SDL_GetKeyboardFocus() != nullptr);
#endif
    const bool previewRequested = audioPolicy->TakePreviewRequest();
    if (previewRequested && vrHeldGameSound && audioPlayer != nullptr && audioPlayer->IsInitialized()) {
      // Over the game's running sound: mixed into it, one tone at a time
      std::erase_if(vrHostVoices, [](const HostVoice &voice) { return voice.Pcm == nullptr; });
      HostVoice tone;
      tone.Own = Ship::GenerateAudioPreviewTone(static_cast<uint32_t>(audioPlayer->GetSampleRate()));
      vrHostVoices.push_back(std::move(tone));
    } else if (previewRequested && guestHeld && !launch.DisableAudio && audioPlayer != nullptr &&
        audioPlayer->IsInitialized() &&
        Ship::AudioPreviewToneMayQueue(VrAudio3dBuffered(*audioPlayer), audioPlayer->GetSampleRate(),
                                       previewToneQueueMark, hostArgs.FixedDeltaSeconds > 0.0)) {
      const auto tone = Ship::GenerateAudioPreviewTone(static_cast<uint32_t>(audioPlayer->GetSampleRate()));
      VrAudio3dPlay(*audioPlayer, reinterpret_cast<const uint8_t *>(tone.data()), tone.size() * sizeof(int16_t));
      previewToneQueueMark = VrAudio3dBuffered(*audioPlayer);
    }
  }
  // Effects that keep their own time (the grass wind and bending) hold with
  // the game, in the render order of this frame; false with the menu closed.
  renderStream.Submit([guestHeld] { Fast::Extension::VisualClock::Instance().SetHostHold(guestHeld); });
  ApplyTopScreenConfigSnapshot();
  // Gameplay rows a title implements itself (MM3D) come from the controls
  // owner; titles without such rows ignore them (OoT3D: TopScreen runtime).
  if (titleSession && controlConfigRuntime) {
    const auto controls = controlConfigRuntime->Snapshot().Config;
    titleSession->SetGameplayOptions({.QuickPutAway = controls.QuickPutAway, .RollDash = controls.RollDash});
  }
  ApplyPhotoModeHud();
  uiLifecycleBridge.BeginHostFrame(
      static_cast<uint32_t>(presentationFrameCount));
  if (topScreenTextureOverrideRuntime.has_value()) {
    topScreenTextureOverrideRuntime->Observe(uiLifecycleBridge);
  }

  uint32_t width = std::max<uint32_t>(1, window.GetWidth());
  uint32_t height = std::max<uint32_t>(1, window.GetHeight());
#if defined(__APPLE__)
  // SDL window dimensions are points on macOS. Render into drawable pixels;
  // pointer mapping keeps using the unchanged logical window size.
  const auto framebufferScale = ImGui::GetIO().DisplayFramebufferScale;
  if (framebufferScale.x >= 1.0f && framebufferScale.x <= 4.0f &&
      framebufferScale.y >= 1.0f && framebufferScale.y <= 4.0f) {
    width = static_cast<uint32_t>(std::lround(width * framebufferScale.x));
    height = static_cast<uint32_t>(std::lround(height * framebufferScale.y));
  }
#endif
  hdFonts.SetOutputHeight(height);
  // VR's cinema (the title, the file select, cutscenes): decided for this frame before its
  // presentation is laid out; the render thread draws the frame with the same state
  const bool vrCinema = UpdateVrCinema(process.Memory());
  // VR first person's sword and items (Majora's Mask VR's gestures) from the controllers' samples
  UpdateVrCombat(process.Memory());
  // The received item held in front of the head, and the Gold Skulltula token's message closing by itself
  UpdateVrItemGet(process.Memory());
  // What someone says, in a bubble by them
  UpdateVrDialogue(process);
  if constexpr (Randomizer::Enabled) {
    Randomizer::Wallet.Update(process.Memory());
    Randomizer::Hands.Update(process);
    // The page for the host's own message texts, before the process's thread runs
    static bool mapped = false;
    if (!mapped) {
      std::string error;
      mapped = true;
      if (!process.Memory().MapRegion({"vr_randomizer_text", Randomizer::Handover::Page, Randomizer::Handover::RegionSize, true, false, {}}, &error))
        std::fprintf(stderr, "TRIAEVUM_VR randomizer: no page for its messages (%s)\n", error.c_str());
    }
  }
  // Link walked by the player's steps in the room (room-scale), and the view kept out of walls and water
  UpdateVrRoomScale(process, !VrStoryCutscene() && !inGameMenu.IsOpen());
  UpdateVrViewBounds(process);
  UpdateVrDaySpeed(process.Memory());   // vr.cfg day_speed
  UpdateVrKingZora(process.Memory());   // vr.cfg king_zora_speed
  PlantVrLakeSign(process.Memory());    // Lake Hylia's arrow sign on its grass
  VrTestBolts(process.Memory());        // Tests: TRIAEVUM_VR_TEST_BOLTS
  // Directional sound (vr.cfg sound_3d): the output thread that hears the positioned sounds by the ears
  if (Fast::Vr::Requested()) UpdateVrAudio3d(process.Memory(), audioPlayer, launch.DisableAudio);
  TraceVrGraphicsHeap(process.Memory());   // The game's graphics heap in the log: when it runs low, and every 10 s
  PrepareVrTownCollision(process);   // The guest region the merged Market's collision is written to, once
  VrTownCourtyardActors(process);    // The courtyard's Gossip Stones in the merged Market
  UpdateVrTownMusic(process.Memory());   // The Market's music by the Temple courtyard
  UpdateVrMusicTest(process);
  VrTestWarp(process);
  VrTestItems(process);
  VrTestSpawn(process);
  VrFieldEnemies(process);
  UpdateVrTrials(process);   // The trials cave: its block and hole in the adult field, its waves in the grotto
  // Every setting per save file: a loaded file's set put in effect (oot3d_vr_file_settings.h)
  if (Fast::Vr::Requested()) {
    SetVrFileSettingsFolder(saveDataDirectory);
    UpdateVrFileSettings(process.Memory());
    // Use the loaded file's levels from the first frame of play. The title override belongs only to
    // playback, so changing or copying a file while the title is up still sees the configured levels.
    const bool titleAudio = VrTitleAudio(process.Memory());
    if (const auto policy = audio != nullptr ? audio->GetOutputPolicy() : nullptr)
      policy->SetUnityMasterVolume(titleAudio);
    UpdateVrSound(process.Memory(), vrVisualHold && HeldGameSoundEnabled(), titleAudio);
  }
  UpdateVrIssueLog(process);   // The VR menu's Log an issue
  ApplyVrWristGridMove(process);   // The wrist item grid's move, by the game's own swap
  {
    float stickMatrix[4];
    // And, as Majora's Mask VR's, not with a pause page, text box or the Ocarina up, nor while Link
    // carries something, climbs by hand or the grip is the shoulder holster's
    UpdateVrWheel(!VrStoryCutscene() && VrFirstPersonStick(stickMatrix) && !vrCinema && !inGameMenu.IsOpen() &&
                  !(vrSettingsWindow != nullptr && vrSettingsWindow->IsVisible()) && !VrWheelContextBlocked() &&
                  !VrWheelBlockedByPlayer(),
                  process.Memory());
    ApplyVrWheelPick(process);   // The wheel's pick put on Item II, by the game's own swap
    UpdateVrSpellCrystal(process);   // A spell's: its crystal in the hand
  }
  UpdateScenePresentation();
#if defined(__APPLE__)
  // Input uses window points, but UI draws share the scene's drawable-pixel
  // viewport. Fitting them to the logical picture shrinks and displaces the
  // HUD and menus on Retina displays.
  const auto uiPicture = Fast::Extension::ResolvePresentationPicture(
      width, height, Fast::Extension::GraphicsSettingsRuntime::Instance().Snapshot().Aspect);
#else
  const auto &uiPicture = presentationPicture;
#endif
  // The presentation picture every UI canvas is fitted into this frame. VR's HUD panel
  // (fast/vr/vr_head.h): the renderer draws the host UI into the panel's own image instead,
  // which this region then is.
  // The preparation screen's panel is drawn on from its first frame (Fast::Vr::SetPreparationCover, set again below
  // each frame): set before the region is chosen, so that the region is the panel's from that frame on
  if (Fast::Vr::Requested() && !preparationScreen.Done()) Fast::Vr::SetPreparationCover(true);
  uint32_t vrHudWidth = 0U, vrHudHeight = 0U;
  const bool vrHudPanel = Fast::Vr::HudExtent(vrCinema, &vrHudWidth, &vrHudHeight);
  const oot3d::ui::N64UiOutputRegion uiRegion =
      vrHudPanel ? oot3d::ui::N64UiOutputRegion{0U, 0U, vrHudWidth, vrHudHeight}
                 : oot3d::ui::N64UiOutputRegion{uiPicture.X, uiPicture.Y, uiPicture.Width, uiPicture.Height};
  // A menu drawn there in a flat cinema is pointed at on the cinema's screen: Fast::Vr::SetMenuOnScreen
  // below, once the game's pause page is known

  // The preparation screen (oot3d_native_preparation_screen.h) in VR's pause panel's stone, drawn by the host UI on
  // the HUD panel's canvas (the headset) or over the picture (a window, the rest of the window black). Drawn plainly
  // by ImGui instead while the stone is not made, and in a window while the guest is held before its first picture
  // (the host UI then has no picture to draw over). `held`: a frame of the guest's wait, ended early.
  const auto drawPreparationScreen = [&](bool held, const Fast::Renderer3ds::PicaPreparationStatus &status) {
    if (preparationScreen.Done()) return;
    const bool stone = Oot3dA32Window::VrStonesReady() && (vrHudPanel || !held);
    static bool toldPlain = false;
    if (!stone) {
      if (!Oot3dA32Window::VrStonesReady() && !std::exchange(toldPlain, true))
        std::fprintf(stderr, "TRIAEVUM_PREPARATION_SCREEN drawn plainly: the pause panel's stone is not made yet\n");
      preparationScreen.Draw(status);
      return;
    }
    const float canvasWidth =
        240.0F * static_cast<float>(std::max(1U, uiRegion.Width)) / static_cast<float>(std::max(1U, uiRegion.Height));
    // Tests: TRIAEVUM_VR_TEST_PREPARATION_VIEW=programs|upscaler|first_frames|shaders|first_start|new_settings shows
    // that step's screen, with made-up numbers, for as long as the screen is up (with
    // TRIAEVUM_VR_TEST_SHADER_SCREEN_SECONDS to hold it)
    static const std::string testView = [] {
      const char *value = std::getenv("TRIAEVUM_VR_TEST_PREPARATION_VIEW");
      return std::string(value != nullptr ? value : "");
    }();
    Oot3dNativeGame::PreparationView view = preparationScreen.Describe(status);
    if (!testView.empty()) {
      using Screen = Oot3dNativeGame::NativePreparationScreen;
      Fast::Renderer3ds::PicaPreparationStatus fake;
      fake.Parts = 55U, fake.PreparedParts = 23U, fake.ProgramsReady = testView != "programs";
      fake.PipelinesTotal = 3428U, fake.PipelinesDone = 1234U, fake.PipelinesFirstStart = testView == "first_start";
      const Screen::Phase phase = testView == "programs" || testView == "upscaler" ? Screen::Phase::Programs
                                  : testView == "first_frames"                    ? Screen::Phase::FirstFrames
                                                                                  : Screen::Phase::Shaders;
      view = Screen::DescribePhase(phase, fake, testView == "first_start" || testView == "new_settings", 5.0);
    }
    auto primitives = Oot3dA32Window::BuildVrPreparationPresentation(view, canvasWidth);
    if (!vrHudPanel) {
      // A window: black round the picture, as the plain screen covers the whole window
      const ImGuiViewport *viewport = ImGui::GetMainViewport();
      ImDrawList *draw = ImGui::GetForegroundDrawList(const_cast<ImGuiViewport *>(viewport));
      const float x0 = viewport->Pos.x, y0 = viewport->Pos.y, x1 = x0 + viewport->Size.x, y1 = y0 + viewport->Size.y;
      const float rx0 = x0 + static_cast<float>(uiRegion.X), ry0 = y0 + static_cast<float>(uiRegion.Y);
      const float rx1 = rx0 + static_cast<float>(uiRegion.Width), ry1 = ry0 + static_cast<float>(uiRegion.Height);
      const ImU32 black = IM_COL32(0, 0, 0, 255);
      draw->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, ry0), black);
      draw->AddRectFilled(ImVec2(x0, ry1), ImVec2(x1, y1), black);
      draw->AddRectFilled(ImVec2(x0, ry0), ImVec2(rx0, ry1), black);
      draw->AddRectFilled(ImVec2(rx1, ry0), ImVec2(x1, ry1), black);
    }
    auto prepared = n64UiRenderer.PrepareTextures(primitives);
    renderStream.Submit([&, primitives = std::move(primitives), uiRegion, prepared = std::move(prepared)]() mutable {
      if (rendererFrameSkipped) {
        n64UiRenderer.Stage(std::move(prepared));
        return;
      }
      if (!n64UiRenderer.Render(primitives, uiRegion, oot3d::ui::N64UiCanvasMode::RegionShape, std::move(prepared),
                                &renderError))
        throw std::runtime_error("preparation screen presentation failed: " + renderError);
    });
  };
  phaseStart = std::chrono::steady_clock::now();
  Fast::Renderer3ds::SlowStepTrace hostStartSteps("host_frame_start");
  window.GetMouseStateManager()->StartFrame();
  hostStartSteps.Mark("mouse");
  gui->StartDraw();
  hostStartSteps.Mark("gui_start_draw");
  const bool vrCinemaTitle = vrCinema && Fast::Vr::CinemaTitle();
  renderStream.Submit([&, vrCinema, vrCinemaTitle] {
    Fast::Vr::SetRenderCinemaTitle(vrCinemaTitle);
    Fast::Vr::SetRenderCinema(vrCinema);
    window.StartFrame();
  });
  hostStartSteps.Mark("render_start_frame");
  phaseTiming.HostFrameStartSeconds += SecondsSince(phaseStart);
  // Developer qualification: scheduled settings take the F1 commit path
  // (applied, not persisted) before this frame is rendered.
  for (const auto *step : graphicsSettingsSchedule.TakeDue(runFrameCount)) {
    if (!step->Audio.is_null() || step->PreviewTone) {
      // Audio steps take the one owner's Preview path (applied, not saved),
      // the same call a dragged F1 slider makes.
      const auto audioPolicy = audio != nullptr ? audio->GetOutputPolicy() : nullptr;
      if (audioPolicy == nullptr)
        throw std::runtime_error("audio settings schedule step at frame " +
                                 std::to_string(step->Frame) +
                                 " has no audio output owner");
      if (!step->Audio.is_null()) {
        auto block = Ship::SerializeAudioOutputSettings(audioPolicy->Settings());
        block.merge_patch(step->Audio);
        audioPolicy->Preview(Ship::ParseAudioOutputSettings(block));
      }
      if (step->PreviewTone) audioPolicy->RequestPreview();
      const auto applied = audioPolicy->Settings();
      std::fprintf(stderr,
                   "TRIAEVUM_AUDIO_SETTINGS_SCHEDULE frame=%u master=%d muted=%d "
                   "mute_unfocused=%d preview_tone=%d target_gain_q16=%u revision=%llu\n",
                   step->Frame, applied.MasterVolume, applied.Muted ? 1 : 0,
                   applied.MuteWhenUnfocused ? 1 : 0, step->PreviewTone ? 1 : 0,
                   audioPolicy->TargetGainQ16(),
                   static_cast<unsigned long long>(audioPolicy->Revision()));
    }
    if (step->Graphics.is_null()) continue;
    auto &graphicsSettings = Fast::Extension::GraphicsSettingsRuntime::Instance();
    const auto current = graphicsSettings.Snapshot();
    const auto decoded = Fast::Extension::DeserializeGraphicsSettings(
        Oot3dNativeGame::MergeScheduledGraphics(
            Fast::Extension::SerializeGraphicsSettings(current), step->Graphics),
        current);
    const auto applied = graphicsSettings.Apply(decoded.Value, false);
    std::fprintf(stderr,
                 "TRIAEVUM_GRAPHICS_SETTINGS_SCHEDULE frame=%u accepted=%d "
                 "decode_issues=%zu apply_issues=%zu\n",
                 step->Frame, applied.Accepted() ? 1 : 0,
                 decoded.Issues.size(), applied.Issues.size());
    if (decoded.UnsupportedFutureVersion || !applied.Accepted())
      throw std::runtime_error(
          "graphics settings schedule step at frame " +
          std::to_string(step->Frame) + " was rejected");
  }
  // The renderer frame begin; false when the frame ended early (no image
  // was acquired, or the guest waits for the preparation screen).
  Fast::Renderer3ds::PicaPreparationStatus preparationStatus{};
  const auto beginGuestFrame = [&](bool forceSynchronous) -> bool {
    const auto rendererFrameStart = std::chrono::steady_clock::now();
    CpuProbe::Scope cpuRendererStart(CpuProbe::Phase::RendererStart);
    const auto beginRendererFrame = [&, width, height,
                                     presentationSerial =
                                         presentationFrameCount] {
      api.UpdateFramebufferParameters(0, width, height, 1, false, true, true,
                                      true);
      if (titleRenderBackend != nullptr) {
        // Display settings are window operations: applied only by a frame
        // begun on the window's thread.
        titleRenderBackend->SetPresentationSettingsHeld(
            !renderStream.InSynchronousCommand());
      }
      const auto beginStart = std::chrono::steady_clock::now();
      api.StartFrame();
      workerFrameAcquireEnd = std::chrono::steady_clock::now();
      // VR pacing: the picture's render-thread time starts here (VrPacingMonitor)
      vrRenderBegin = beginStart;
      vrRenderStartSeconds = std::chrono::duration<double>(workerFrameAcquireEnd - beginStart).count();
      vrRenderPictureSeconds = 0.0;
      rendererStartFrameNanoseconds.fetch_add(
          static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
              workerFrameAcquireEnd - beginStart).count()),
          std::memory_order_relaxed);
      rendererStartFrames.fetch_add(1U, std::memory_order_relaxed);
      inputLatencyTrace.ObserveBegin(presentationSerial, beginStart,
                                     workerFrameAcquireEnd);
      rendererFrameSkipped = !api.HasActiveFrame();
      if (rendererFrameSkipped) {
        rendererFrameWasInactive.store(true);
        return;
      }
      picaPresentationScheduler.BeginPresentation(presentationSerial);
      api.StartDrawToFramebuffer(0, 1.0F);
      api.SetClearColor(0.0F, 0.0F, 0.0F, 1.0F);
      api.ClearFramebuffer(true, true);
      api.SetViewport(0, 0, static_cast<int>(width), static_cast<int>(height));
      api.SetScissor(0, 0, static_cast<int>(width), static_cast<int>(height));
    };
    // A frame begin may recreate targets (and so read back GPU copies into
    // guest memory) after a resize or a graphics settings change, may apply
    // display settings (window operations), and an inactive frame must not
    // advance the guest: those begin synchronously, on this thread.
    // Otherwise the guest goes on while the renderer finishes the previous
    // frame.
    const auto renderSettings = Fast::Extension::GraphicsSettingsRuntime::Instance()
                                    .SnapshotWithRevision()
                                    .Revision;
    const bool renderNativePresentation =
        Fast::Extension::GraphicsSettingsRuntime::Instance()
            .NativePresentationOverrideActive();
    const bool presentationTransactionActive =
        Fast::Extension::GraphicsSettingsRuntime::Instance()
            .PresentationStatus()
            .Phase != Fast::Extension::PresentationTransactionPhase::Idle;
    const bool previousRendererFrameInactive =
        rendererFrameWasInactive.exchange(false);
    const bool synchronousFrameBegin =
        forceSynchronous ||
        renderStream.CurrentMode() ==
            Oot3dNativeGame::NativeRenderCommandStream::Mode::Inline ||
        presentationTransactionActive || previousRendererFrameInactive ||
        width != guestFrameBeginWidth ||
        height != guestFrameBeginHeight ||
        renderSettings != guestFrameBeginSettings ||
        renderNativePresentation != guestFrameBeginNativePresentation;
    guestFrameBeginWidth = width;
    guestFrameBeginHeight = height;
    guestFrameBeginSettings = renderSettings;
    guestFrameBeginNativePresentation = renderNativePresentation;
    bool rendererFrameActive = true;
    if (synchronousFrameBegin) {
      const uint64_t drainBefore = renderStream.Waits().DrainNanoseconds;
      renderStream.Run(beginRendererFrame);
      frameStartDrainSeconds +=
          static_cast<double>(renderStream.Waits().DrainNanoseconds - drainBefore) * 1.0e-9;
      ++synchronousFrameStarts;
      // The renderer is idle after Run: its frame state is readable.
      rendererFrameActive = !rendererFrameSkipped;
    } else {
      renderStream.Submit(beginRendererFrame);
    }
    if (!rendererFrameActive) {
      // A minimized or changing surface is not a guest/PICA failure. Keep events
      // and UI balanced, but do not consume guest time without an acquired frame.
      if (!presentationScheduler.Restore(presentationStateBeforeFrame, &error)) {
        throw std::runtime_error("cannot restore suspended presentation clock: " + error);
      }
      gui->EndDraw();
      inputLatencyTrace.DiscardPending(presentationFrameCount);
      renderStream.Submit([&] { window.EndFrame(); }, true);
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      renderStream.Submit([&] { realtimePacer.ResetDeadline(); });
      lastPresentationTime = std::chrono::steady_clock::now();
      vrPictureClock.Reset();
      return false;
    }
    preparationStatus = programPreparation != nullptr
        ? programPreparation->PreparationStatus()
        : Fast::Renderer3ds::PicaPreparationStatus{};
    if (preparationScreen.HoldsGuest(preparationStatus,
                                     std::chrono::steady_clock::now())) {
      // The guest waits for the initial preparation: its clock does not run
      // and the frame shows the progress instead of a game image.
      if (!presentationScheduler.Restore(presentationStateBeforeFrame, &error)) {
        throw std::runtime_error("cannot restore the presentation clock during preparation: " + error);
      }
      drawPreparationScreen(true, preparationStatus);
      gui->EndDraw();
      inputLatencyTrace.DiscardPending(presentationFrameCount);
      renderStream.Submit([&] { window.EndFrame(); }, true);
      const auto holdNow = std::chrono::steady_clock::now();
      if (preparationHeartbeat->Due(holdNow)) {
        std::fprintf(stderr,
                     "TRIAEVUM_PREPARATION_PROGRESS prepared=%zu parts=%zu upscaler_ready=%u shaders=%zu/%zu "
                     "compiled=%zu longest_unpumped_ms=%.0f\n",
                     preparationStatus.PreparedParts, preparationStatus.Parts,
                     preparationStatus.UpscalerReady ? 1U : 0U, preparationStatus.PipelinesDone,
                     preparationStatus.PipelinesTotal, preparationStatus.PipelinesCompiled,
                     windowResponsiveness->LongestGapSeconds() * 1000.0);
      }
      // The screen redraws at a low rate (about 20 per second) while the
      // workers prepare; the window's messages are taken meanwhile.
      if (pumpWindowEvents) {
        Oot3dNativeGame::PumpedSleepUntil(rendererFrameStart + std::chrono::milliseconds(50),
                                          std::chrono::milliseconds(10), pumpWindowEvents);
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
      }
      renderStream.Submit([&] { realtimePacer.ResetDeadline(); });
      lastPresentationTime = std::chrono::steady_clock::now();
      vrPictureClock.Reset();
      lastCompletedFrameTime = lastPresentationTime;
      return false;
    }
    phaseTiming.RendererFrameStartSeconds += SecondsSince(rendererFrameStart);
    cpuRendererStart.Stop();
    return true;
  };
  if (lateInputSample) {
    // Synchronous, so the image is acquired when the input is sampled; the
    // frame's events are pumped again for it.
    if (!beginGuestFrame(true)) return true;
    window.HandleEvents();
    inputPumpTime = std::chrono::steady_clock::now();
  }
  // Auto admission without admission: sample the refresh frame's input as late
  // as its measured slack allows (NativeInputSampleDelayController).
  if (!frameAdmitted && guestRefreshesDue != 0U &&
      inputAdmission.Mode() == Oot3dNativeGame::NativeInputAdmissionMode::Auto) {
    const uint32_t delayMicroseconds = inputSampleDelay.DelayMicroseconds();
    if (delayMicroseconds != 0U) {
      const auto sleepStart = std::chrono::steady_clock::now();
      std::this_thread::sleep_for(std::chrono::microseconds(delayMicroseconds));
      window.HandleEvents();
      inputPumpTime = std::chrono::steady_clock::now();
      mainWorkIdle += inputPumpTime - sleepStart;
    }
  }
  const auto inputPhaseStart = std::chrono::steady_clock::now();
  // F5 saves the game moment and F8 loads the last state; with Shift, the
  // settings are saved beside it / applied from it.
  const bool quickSaveKeyDown = window.IsKeyDown(Ship::KbScancode::LUS_KB_F5);
  const bool quickLoadKeyDown = window.IsKeyDown(Ship::KbScancode::LUS_KB_F8);
  const bool shiftDown = window.IsKeyDown(Ship::KbScancode::LUS_KB_SHIFT) ||
                         window.IsKeyDown(Ship::KbScancode::LUS_KB_RSHIFT);
  if (quickLoadKeyDown && !quickLoadKeyWasDown) {
    savestateLibrary->Request(
        {Oot3dNativeGame::SavestateRequestKind::Load, shiftDown, {}});
  } else if (quickSaveKeyDown && !quickSaveKeyWasDown) {
    savestateLibrary->Request(
        {Oot3dNativeGame::SavestateRequestKind::Save, shiftDown, {}});
  }
  quickSaveKeyWasDown = quickSaveKeyDown;
  quickLoadKeyWasDown = quickLoadKeyDown;
  bool nativeFrontendTouchEnabled = ResolveNativeA32TouchInputEnabled(
      process.Memory(), uiLifecycleBridge,
      nativeCandidateDispatch.TopScreenUiProfile);
  nativeCandidateDispatch.TopScreenHostTouchPage = nativeFrontendTouchEnabled;
  uint32_t topScreenNativeGameMode = UINT32_MAX;
  const bool topScreenGameplayInputMode =
      process.Memory().Read32(kNativeGameMode, &topScreenNativeGameMode) &&
      Oot3dNativeGame::IsTopScreenGameplayInputMode(topScreenNativeGameMode);
  picaCompositionDomain =
      topScreenGameplayInputMode
          ? Oot3dNativeGame::Oot3dPicaCompositionDomain::Scene
          : Oot3dNativeGame::Oot3dPicaCompositionDomain::Unknown;
  bool topScreenStartRoutingEligible =
      uiLifecycleBridge.NativeGameplayPresentationActive() &&
      topScreenGameplayInputMode &&
      Oot3dNativeGame::IsTopScreenStartRoutingMode(topScreenNativeGameMode);
  Oot3dNativeGame::NativeAimProfileTransform aimProfileTransform;
  if (nativeCandidateDispatch.TopScreenUiProfile) {
    const auto topScreenAim =
        Oot3dNativeGame::ResolveTopScreenCStickAimPolicy(
            activeTopScreenConfig);
    aimProfileTransform.RightStickScale = topScreenAim.SpeedMultiplier;
    aimProfileTransform.RightStickSmoothingCoefficient =
        Oot3dNativeGame::ResolveTopScreenCStickSmoothingCoefficient(
            activeTopScreenConfig.FreeCameraSmoothing);
    aimProfileTransform.RightStickInvertX = topScreenAim.InvertX;
    aimProfileTransform.RightStickInvertY = topScreenAim.InvertY;
  }
  // The in-game menu withholds the game's input like an ImGui window; F1
  // (or the menu bar) owns the input over it and closes it.
  const auto f1Window = FindSettingsWindow(*gui);
  const bool imGuiOwnsInput =
      gui->GetMenuOrMenubarVisible() || (f1Window != nullptr && f1Window->IsVisible());
  const bool hostGuiVisible =
      gui->GetMenuOrMenubarVisible() || gui->GetAnyGuiWindowVisible() || inGameMenu.IsOpen();
  // A touch maps through the rectangle the lower screen is drawn in on the
  // upper screen: Reframed's file interface on the left, else the relocated
  // menu's last placement (centred at native width, or widened).
  const auto &reframedViewport = Oot3dNativeGame::kReframedFileInterfaceViewport;
  const bool reframedTouch = nativeCandidateDispatch.ReframedFileSelect != nullptr &&
                             Oot3dNativeGame::TopScreenReframedFileSelect::Active(process.Memory());
  const auto topScreenTouchSurface =
      reframedTouch ? std::optional(Oot3dNativeGame::TopScreenTouchSurfaceForViewport(
                          reframedViewport[0], reframedViewport[1], reframedViewport[2], reframedViewport[3], 480))
                    : widescreenProjection.TopScreenLowerMenuTouchSurface;
  auto physicalInputFrame =
      PollNativeA32Input(window, presentationPicture, nativeFrontendTouchEnabled,
                         hostGuiVisible,
                         nativeCandidateDispatch.TopScreenUiProfile,
                         activeTopScreenConfig.FreeCameraEnabled,
                         topScreenTouchSurface ? &*topScreenTouchSurface : nullptr,
                         *controlConfigRuntime, aimProfileTransform,
                         presentationElapsedSeconds,
                         guestRefreshesDue != 0U,
                         nativeControlPollingState);
  // VR: the Touch controllers in the Majora's Mask VR layout (oot3d_vr_input.h)
  static VrControlState vrControlState;
  if (Fast::Vr::Active()) {
    Oot3dNativeGame::TopScreenTouchSituation vrSituation = Oot3dNativeGame::TopScreenTouchSituation::Gameplay;
    const bool vrOcarina =
        Oot3dNativeGame::ReadTopScreenTouchSituation(process.Memory(), false, &vrSituation) &&
        vrSituation == Oot3dNativeGame::TopScreenTouchSituation::Ocarina;
    // A text box (shops, dialogue): B stays the game's (the message context's state)
    uint32_t vrTextbox = 0U;
    const bool vrTextboxOpen = process.Memory().Read32(0x005C1878U + 0xF38U, &vrTextbox) && vrTextbox != 0U;
    // Navi has something to say: the play state's Navi text (+0x2DD4, what the View button tells)
    uint32_t vrGame = 0U;
    uint8_t vrGameKind = 0U;
    uint16_t vrNaviText = 0U;
    const bool vrNaviPrompting = process.Memory().Read32(0x005043E0U, &vrGame) && vrGame != 0U &&
                                 process.Memory().Read8(vrGame + 0x100U, &vrGameKind) && vrGameKind == 3U &&
                                 process.Memory().Read16(vrGame + 0x2DD4U, &vrNaviText) && vrNaviText != 0U;
    // VR's pause panel only in play: the play state running, no transition under way
    {
      uint8_t kind = 0U, running = 0U, transition = 1U;
      uint32_t mode = 1U;   // The save's game mode: 0 gameplay; the title's demo is a play state too
      const bool inPlay = vrGame != 0U && process.Memory().Read32(0x00587958U + 0x14E4U, &mode) && mode == 0U &&
                          process.Memory().Read8(vrGame + 0x100U, &kind) && kind == 3U;
      SetVrInPlay(inPlay);   // In play the Menu button never reaches the game as START: no 3DS pause pages
      // Nor while Link dies or the game over runs: his health (SaveContext +0x44) at 0, or the play state's game-over
      // state (+0x318C) under way - Save and Quit there would run over the game's own flow
      int16_t health = 1;
      uint16_t gameOver = 0U;
      const bool dying = vrGame != 0U && ((process.Memory().Read16(0x00587958U + 0x44U, reinterpret_cast<uint16_t *>(&health)) &&
                                           health <= 0) ||
                                          (process.Memory().Read16(vrGame + 0x318CU, &gameOver) && gameOver != 0U));
      SetVrPauseAvailable(inPlay && !dying && process.Memory().Read8(vrGame + 0x101U, &running) && running == 2U &&
                          process.Memory().Read8(vrGame + 0x5C2DU, &transition) && transition == 0U &&
                          VrLinkCanMove(process.Memory(), vrGame));
    }
    // TRIAEVUM_VR_GAMEOVER_TRACE=1 (RE aid): the game-over state (play +0x318C), the lower screen's controller
    // ([0x5C588C], its first 0x40 bytes) and the pause context (0x5043D4) whenever they change
    if (static const bool goTrace = std::getenv("TRIAEVUM_VR_GAMEOVER_TRACE") != nullptr; goTrace && vrGame != 0U) {
      auto &memory = process.Memory();
      uint16_t sequence = 0U;
      uint32_t controller = 0U;
      (void)memory.Read16(vrGame + 0x318CU, &sequence);
      (void)memory.Read32(0x005C588CU, &controller);
      std::string text;
      char part[32];
      std::snprintf(part, sizeof(part), "seq %u ctrl %08X:", unsigned(sequence), controller);
      text += part;
      for (uint32_t at = 0; controller != 0U && at < 0x40U; at += 4U) {
        uint32_t word = 0U;
        (void)memory.Read32(controller + at, &word);
        std::snprintf(part, sizeof(part), " %08X", word);
        text += part;
      }
      text += " | pause:";
      for (uint32_t at = 0; at < 0x40U; at += 4U) {
        uint32_t word = 0U;
        (void)memory.Read32(0x005043D4U + at, &word);
        std::snprintf(part, sizeof(part), " %08X", word);
        text += part;
      }
      static std::string last;
      if (text != last) {
        last = text;
        Fast::Vr::HandSample clock;
        std::fprintf(stderr, "TRIAEVUM_VR game over trace t=%.2f %s\n",
                     Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : -1.0, text.c_str());
      }
    }
    // The game over's page (EUR code.bin): the play state's game-over state (+0x318C) is 3..6 while it runs (1, 2
    // Link dying); its page runs on the lower screen's controller ([0x5C588C]), whose step (+0x8) goes 1-3 as "GAME OVER"
    // comes up, 4 asks save?, 5-9 its answer's work (the save), 10 asks continue?, 11 on its answer's way out; its cursor
    // (+0x10, s32) 0 on the first answer - yes - and A takes the answer under it. The 3DS draws it on the lower screen,
    // which VR never shows: the VR panel asks instead (ShowVrGameOverPanel), the answer given as the game's own
    {
      auto &memory = process.Memory();
      auto &drive = vrGameOver;
      uint16_t state = 0U;
      uint8_t kind = 0U;
      drive.Page = false;
      if (Fast::Vr::SmoothTransitions() && vrGame != 0U && memory.Read8(vrGame + 0x100U, &kind) && kind == 3U &&
          memory.Read16(vrGame + 0x318CU, &state) && state >= 3U && state <= 6U &&
          memory.Read32(0x005C588CU, &drive.Controller) && drive.Controller != 0U &&
          memory.Read8(drive.Controller + 0x8U, &drive.Step))
        drive.Page = drive.Step >= 1U && drive.Step <= 10U;
      if (drive.Page) {
        if (drive.Answer < 0) {
          const VrGameOverQuestion question = drive.Step == 4U   ? VrGameOverQuestion::Save
                                              : drive.Step == 10U ? VrGameOverQuestion::Continue
                                              : drive.Step >= 5U && drive.Step <= 9U && drive.SaveChosen ? VrGameOverQuestion::Saving
                                                                                                      : VrGameOverQuestion::None;
          // (an answered question not asked again while the game takes its answer)
          const VrGameOverQuestion shown = drive.Step == drive.AnsweredStep ? VrGameOverQuestion::None : question;
          if (!VrPauseOpen() || VrPauseMode() != VrPanelMode::GameOver) {
            if (VrPauseOpen()) CloseVrPause();
            VrDumpEvent("gameover");
          }
          ShowVrGameOverPanel(shown);
        }
      } else {
        if (VrPauseOpen() && VrPauseMode() == VrPanelMode::GameOver) {
          std::fprintf(stderr, "TRIAEVUM_VR game over panel closed (game-over state %u, step %u)\n", unsigned(state),
                       unsigned(drive.Step));
          CloseVrPause();
        }
        if (state == 0U) drive.SaveChosen = false;
        drive.Answer = -1;
        drive.AnsweredStep = 0U;
      }
      // The game over's way to the title: the curtain kept closed until its play state has ended (at most 6 s)
      if (drive.QuitGame != 0U) {
        uint32_t game = 0U;
        uint8_t running = 0U;
        (void)memory.Read32(0x005043E0U, &game);
        const bool same = game == drive.QuitGame && game != 0U && memory.Read8(game + 0x101U, &running) && running == 2U;
        if (!same || std::chrono::steady_clock::now() - drive.QuitAt > std::chrono::seconds(6)) {
          drive.QuitGame = 0U;
          HoldVrCurtain(false);
          std::fprintf(stderr, "TRIAEVUM_VR game over: its play state ended, the curtain waits for the title\n");
        }
      }
    }
    // The pause menu's page: its pages' states (Gear 0x00504484, Items 0x0050672C, the map
    // 0x00506CE8), non-zero while open; another page (Quest Status) while the pause's own state
    // (0x005043D4 + 0x14, PauseContext_GetState) is
    int vrPausePage = -1;
    uint32_t vrPauseState = 0U;
    {
        constexpr uint32_t kPages[3] = {0x00504484U, 0x0050672CU, 0x00506CE8U};
        for (int page = 0; page < 3 && vrPausePage < 0; ++page) {
            uint32_t pageState = 0U;
            if (process.Memory().Read32(kPages[page], &pageState) && pageState != 0U) vrPausePage = page;
        }
        if (process.Memory().Read32(0x005043D4U + 0x14U, &vrPauseState) && vrPauseState != 0U && vrPausePage < 0)
            vrPausePage = 3;
    }
    {
      static const bool pageTrace = std::getenv("TRIAEVUM_VR_PANEL_TRACE") != nullptr;
      static int tracedPage = -2;
      if (pageTrace && vrPausePage != tracedPage) {
        uint8_t kind = 0xFFU;
        uint32_t mode = 0xFFFFFFFFU;
        if (vrGame != 0U) (void)process.Memory().Read8(vrGame + 0x100U, &kind);
        (void)process.Memory().Read32(0x00587958U + 0x14E4U, &mode);
        std::fprintf(stderr, "TRIAEVUM_VR pause page %d (pause state %u, game kind %u, game mode %u, cinema %d, file select %d, touch %d)\n",
                     vrPausePage, unsigned(vrPauseState), unsigned(kind), unsigned(mode), int(vrCinema),
                     int(Oot3dNativeGame::TopScreenReframedFileSelect::Active(process.Memory())),
                     int(nativeFrontendTouchEnabled));
        tracedPage = vrPausePage;
      }
    }
    // The VR file select's panel over the game's own (oot3d_vr_file_select.h)
    SetVrPlayTimeDirectory(saveDataDirectory);
    UpdateVrFileSelect(process.Memory(), Fast::Vr::Active(), vrCinema, VrPauseOpen() || !preparationScreen.Done());
    Fast::Vr::SetPanelFixed(vrPausePage >= 0);
    // A menu drawn in a flat cinema (the Boss Challenge's list at Link's bed, the file select's cards in
    // the flat title) is pointed at on the cinema's screen, not on a panel in the room; the settings
    // window still draws on the HUD panel
    Fast::Vr::SetMenuOnScreen(vrCinema && !vrHudPanel && !vrSettingsHold &&
                              (VrPauseOpen() || inGameMenu.IsOpen() || vrPausePage >= 0 || VrFileSelectShown()));
    // The Ocarina Link owns (its inventory slot), for the mouth gesture
    uint8_t vrOcarinaOwned = 0U;
    (void)process.Memory().Read8(0x00587958U + 0x8CU + 7U, &vrOcarinaOwned);
    SetVrOcarinaOwned(vrOcarinaOwned == 0x07U || vrOcarinaOwned == 0x08U ? vrOcarinaOwned : 0U);
    if constexpr (Randomizer::Enabled) SetVrOcarinaNotes(Randomizer::Hands.Notes(process.Memory()));
    // Discard desktop Escape, Back and stick shortcuts before processing headset input.
    // Pause and File Select own the two in-game paths to VR settings.
    nativeControlPollingState.Menu.Toggle = false;
    (void)ApplyVrControllers(physicalInputFrame, nativeControlPollingState.Menu,
                             inGameMenu.IsOpen() || VrPauseOpen() || VrFileSelectShown(), vrOcarina,
                             f1Window != nullptr && f1Window->IsVisible(), vrTextboxOpen, vrNaviPrompting,
                             vrPausePage, vrControlState);
    // A door being opened (VrDoorBusy): the item buttons are not pressed until Link moves again (not in a text
    // box or the Ocarina, whose notes they are)
    if (VrDoorBusy() && !vrTextboxOpen && !vrOcarina && vrPausePage < 0)
      for (const auto button : {ThreeDsRecomp::Input::Button::X, ThreeDsRecomp::Input::Button::Y,
                                ThreeDsRecomp::Input::Button::Zl, ThreeDsRecomp::Input::Button::Zr})
        ThreeDsRecomp::Input::SetButtonHeld(physicalInputFrame, button, false);
    // The pause screens' pointer: the HUD panel shows the top screen in a picture of its own
    // (the 400 x 240 canvas fitted inside it, as in the window), the pause screens (the 3DS touch
    // screen, drawn on the top screen) touched through it as the flat game's mouse touches them
    if (vrControlState.PanelPointing && vrControlState.PanelTouching && nativeFrontendTouchEnabled) {
      const auto touch = Oot3dNativeGame::MapHostPointerToNativeA32Touch(
          static_cast<int32_t>(std::lround(vrControlState.PanelX)),
          static_cast<int32_t>(std::lround(vrControlState.PanelY)),
          static_cast<uint32_t>(std::lround(vrControlState.PictureWidth)),
          static_cast<uint32_t>(std::lround(vrControlState.PictureHeight)), true,
          Oot3dNativeGame::NativeA32TouchPresentation::TopScreen400x240,
          topScreenTouchSurface ? &*topScreenTouchSurface : nullptr);
      if (touch.Pressed) {
        physicalInputFrame.Hid.TouchX = touch.X;
        physicalInputFrame.Hid.TouchY = touch.Y;
        physicalInputFrame.Hid.TouchPressed = true;
      }
      static const bool panelTrace = std::getenv("TRIAEVUM_VR_PANEL_TRACE") != nullptr ||
                                     std::getenv("TRIAEVUM_VR_PANEL_TEST") != nullptr;
      if (panelTrace)
        std::fprintf(stderr, "TRIAEVUM_VR panel touch at %.0f, %.0f of %.0f x %.0f -> touch %d inside %d (%u, %u) surface %s %.1f %.1f %.1f %.1f\n",
                     vrControlState.PanelX, vrControlState.PanelY, vrControlState.PictureWidth,
                     vrControlState.PictureHeight, int(touch.Pressed), int(touch.Inside),
                     unsigned(touch.X), unsigned(touch.Y), topScreenTouchSurface ? "yes" : "none",
                     topScreenTouchSurface ? topScreenTouchSurface->X : 0.0F,
                     topScreenTouchSurface ? topScreenTouchSurface->Y : 0.0F,
                     topScreenTouchSurface ? topScreenTouchSurface->Width : 0.0F,
                     topScreenTouchSurface ? topScreenTouchSurface->Height : 0.0F);
    }
    NoteVrGamePause(vrPausePage);
    // The wrist screen's VIEW button (collapsed): live while the lower screen has its normal
    // layout (play in first person, no pause page, no Ocarina, no text box), else a snapshot of
    // it, taken once that layout has held a second with Navi quiet (the button not glowing)
    {
      float vrStick[4];
      const bool normal = vrSituation == Oot3dNativeGame::TopScreenTouchSituation::Gameplay && vrPausePage < 0 &&
                          !vrTextboxOpen && VrFirstPersonStick(vrStick);
      // The HUD panel ahead split round the wrists' parts: the same, the game's cutscene mode too - every
      // area's walk-in is one, and the minimap and the A ring would show ahead through it. Whole while a Boss
      // Challenge's result is up in play (its manager 0x5C3F58 in states 9..12, a challenge active at +0x3EC):
      // the game's "Challenge Cleared" banner and its time are drawn across the panel, the wrists' parts hidden.
      uint8_t vrBossResultState = 0U;
      uint32_t vrBossActive = 0xFFFFFFFFU;
      (void)process.Memory().Read8(0x005C3F58U + 0x8U, &vrBossResultState);
      (void)process.Memory().Read32(0x005C3F58U + 0x3ECU, &vrBossActive);
      const bool vrBossResultUp = static_cast<int32_t>(vrBossActive) >= 0 && vrBossResultState >= 9U && vrBossResultState <= 12U;
      if (static bool lastResultUp = false; vrBossResultUp != lastResultUp) {
        lastResultUp = vrBossResultUp;
        std::fprintf(stderr, "TRIAEVUM_VR boss challenge: the result %s - the HUD panel ahead %s\n", vrBossResultUp ? "up" : "over",
                     vrBossResultUp ? "whole" : "split round the wrists' parts again in play");
      }
      Fast::Vr::SetHudOnWrists((vrSituation == Oot3dNativeGame::TopScreenTouchSituation::Gameplay ||
                                vrSituation == Oot3dNativeGame::TopScreenTouchSituation::Cutscene) &&
                               vrPausePage < 0 && !vrTextboxOpen && !vrBossResultUp &&
                               (VrFirstPersonStick(vrStick) || VrCutsceneCamera()));
      // (TRIAEVUM_VR_PANEL_TRACE: each change, with what made it)
      if (static bool lastNormal = false; normal != lastNormal) {
        lastNormal = normal;
        static const bool trace = std::getenv("TRIAEVUM_VR_PANEL_TRACE") != nullptr;
        if (trace)
          std::fprintf(stderr, "TRIAEVUM_VR plain play %s: situation %u, pause page %d, text box %u, first person %d\n",
                       normal ? "on" : "off", static_cast<unsigned>(vrSituation), vrPausePage, vrTextbox,
                       int(VrFirstPersonStick(vrStick)));
      }
      static auto plainSince = std::chrono::steady_clock::time_point::max();
      const auto now = std::chrono::steady_clock::now();
      if (!normal || vrNaviPrompting) plainSince = std::chrono::steady_clock::time_point::max();
      else if (plainSince == std::chrono::steady_clock::time_point::max()) plainSince = now;
      Fast::Vr::SetWristScreenNormal(normal, plainSince != std::chrono::steady_clock::time_point::max() &&
                                                 now - plainSince > std::chrono::seconds(1));
      // The item grid (oot3d_vr_wrist_grid.h) is START's: in front while its Items page is
      // open, worked with the right controller's pointer (aim, pull the trigger, drag, let go); the
      // wrist only has the HUD and the Ocarina's button. Its assignment is written here.
      // Off: the 3DS's own Items page is the one item selection, worked with the pause screens'
      // pointer; TRIAEVUM_VR_ITEM_GRID=1 turns this grid on, for comparison
      static const bool itemGrid = std::getenv("TRIAEVUM_VR_ITEM_GRID") != nullptr;
      const bool pauseGrid = itemGrid && vrPausePage == kVrPauseItems && VrFirstPersonStick(vrStick);
      SetVrWristGridOpen(pauseGrid);
      Fast::Vr::SetPauseGrid(pauseGrid);
      UpdateVrWristGrid(process.Memory());
      Fast::Vr::SetWristGrid(false);
    }
    // TRIAEVUM_VR_WHEEL_TRACE: the item buttons (the save's B, Y, X, I, II items) and the pause
    // page when they change
    static const bool vrAssignTrace = std::getenv("TRIAEVUM_VR_WHEEL_TRACE") != nullptr;
    if (vrAssignTrace) {
        static std::string lastButtons;
        char text[96];
        uint8_t items[5] = {};
        for (uint32_t index = 0; index < 5U; ++index) (void)process.Memory().Read8(0x00587958U + 0x80U + index, &items[index]);
        std::snprintf(text, sizeof(text), "B %02X Y %02X X %02X I %02X II %02X, pause page %d (%u)", items[0],
                      items[1], items[2], items[3], items[4], vrPausePage, vrPauseState);
        if (lastButtons != text) {
            lastButtons = text;
            std::fprintf(stderr, "TRIAEVUM_VR item buttons: %s\n", text);
        }
    }
    // TRIAEVUM_VR_SWORD_TRACE=1: the player's held item and sword-attack fields when they change
    // Player fields: heldItemAction 0x1A9, heldItemId 0x1AA, itemAction 0x1AC,
    // meleeWeaponAnimation 0x2226, meleeWeaponState 0x2227, stateFlags1 0x1710
    if (static const bool swordTrace = std::getenv("TRIAEVUM_VR_SWORD_TRACE") != nullptr; swordTrace) {
      auto &guest = process.Memory();
      uint32_t game = 0U, player = 0U, flags1 = 0U;
      uint8_t held = 0U, heldItem = 0U, action = 0U, animation = 0U, state = 0U;
      if (guest.Read32(0x005043E0U, &game) && game != 0U && guest.Read32(game + 0x20ACU, &player) && player != 0U &&
          guest.Read8(player + 0x1A9U, &held) && guest.Read8(player + 0x1AAU, &heldItem) &&
          guest.Read8(player + 0x1ACU, &action) && guest.Read8(player + 0x2226U, &animation) &&
          guest.Read8(player + 0x2227U, &state) && guest.Read32(player + 0x1710U, &flags1)) {
        static std::string last;
        char text[160];
        std::snprintf(text, sizeof(text), "held %u item %u action %u meleeAnim %d meleeState %d flags1 %08X", held,
                      heldItem, action, int(int8_t(animation)), int(int8_t(state)), flags1);
        if (last != text) {
          last = text;
          std::fprintf(stderr, "TRIAEVUM_VR sword: %s\n", text);
        }
      }
    }
    // TRIAEVUM_VR_ANIM_TRACE=1: Link's action function (player+0x1708, Player_SetActionFunc 0x36055C)
    // and animation (skelAnime +0x254, its animation +0x284) when they change, with stateFlags2's
    // idle fidget bit (0x10000000): what starts on its own while he stands still
    if (static const bool animTrace = std::getenv("TRIAEVUM_VR_ANIM_TRACE") != nullptr; animTrace) {
      auto &guest = process.Memory();
      uint32_t game = 0U, player = 0U, action = 0U, animation = 0U, flags2 = 0U;
      if (guest.Read32(0x005043E0U, &game) && game != 0U && guest.Read32(game + 0x20ACU, &player) && player != 0U &&
          guest.Read32(player + 0x1708U, &action) && guest.Read32(player + 0x284U, &animation) &&
          guest.Read32(player + 0x1714U, &flags2)) {
        static uint32_t lastAction = 0U, lastAnimation = 0U;
        static bool lastFidget = false;
        static const auto start = std::chrono::steady_clock::now();
        const bool fidget = (flags2 & 0x10000000U) != 0U;
        if (action != lastAction || animation != lastAnimation || fidget != lastFidget) {
          lastAction = action, lastAnimation = animation, lastFidget = fidget;
          std::fprintf(stderr, "TRIAEVUM_VR anim: %.1f s action 0x%08X animation 0x%08X%s\n",
                       std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), action,
                       animation, fidget ? " (idle fidget)" : "");
        }
      }
    }
    // Drop queued uses during scripted scenes and on the first frame back. Stow only at the
    // boundaries so a sword drawn by the native animation stays drawn while the story runs.
    static bool wasStory = false, stowAfterArrow = false;
    const bool story = VrStoryCutscene();
    const bool stowForStory = story != wasStory;
    wasStory = story;
    if (VrDoorBusy() || story || stowForStory) {
      uint8_t dropped = 0xFFU;
      int droppedSword = 0;
      (void)VrTakeSwordToggle(), (void)VrTakeEmptyHands(), (void)VrTakeBootsCycle();
      (void)VrTakeSpinCharge(&droppedSword);
      (void)VrTakeUseItem(&dropped), (void)VrTakeUseItem(&dropped), (void)VrTakeWristUseItem(&dropped),
          (void)VrTakeOcarinaUse(&dropped);
    }
    if (std::exchange(stowAfterArrow, false)) VrRequestEmptyHands();
    if (stowForStory) {
      ClearVrWheelSelection();
      // Removing the nocked arrow already invokes Actor_Kill this frame. Put away the bow next frame.
      stowAfterArrow = VrRemoveArrowBeforeStow();
      if (!stowAfterArrow) VrRequestEmptyHands();
      std::fprintf(stderr, "TRIAEVUM_VR cutscene %s: cancel item actions and stow equipment\n", story ? "start" : "end");
    }
    // First person's B: the sword drawn or stowed (or what is in hand put away) by the game's own
    // Player_UseItem, between guest frames
    if (VrTakeSwordToggle()) {
      auto &guest = process.Memory();
      uint32_t game = 0U, player = 0U;
      uint8_t kind = 0U, held = 0U, heldItem = 0xFFU, swordItem = 0xFFU;
      if (guest.Read32(0x005043E0U, &game) && game != 0U && guest.Read8(game + 0x100U, &kind) && kind == 3U &&
          guest.Read32(game + 0x20ACU, &player) && player != 0U && guest.Read8(player + 0x1A9U, &held) &&
          guest.Read8(player + 0x1AAU, &heldItem) && guest.Read8(player + 0x1A5U, &swordItem)) {
        // Something in hand: put away by the use of no item, 0xFF - the game ignores the use of
        // the bow it holds; else the sword drawn
        // On horseback, stateFlags1 0x800000, the game's B does nothing: no sword drawn there; a
        // thing in hand is still put away
        uint32_t flags1 = 0U;
        const bool riding = guest.Read32(player + 0x1710U, &flags1) && (flags1 & 0x800000U) != 0U;
        if (std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr) {
          uint8_t bItem = 0U;
          uint16_t equipment = 0U;
          uint32_t buttonsLow = 0U, buttonsHigh = 0U;
          (void)guest.Read8(0x00587958U + 0x80U, &bItem);
          (void)guest.Read16(0x00587958U + 0x8AU, &equipment);
          (void)guest.Read32(0x00588EC8U, &buttonsLow);
          (void)guest.Read32(0x00588ECCU, &buttonsHigh);
          std::fprintf(stderr, "TRIAEVUM_VR B: held action %u, Link's sword item 0x%02X, the B button's 0x%02X, equipment "
                       "0x%04X, button states %08X %08X\n", held, swordItem, bItem, equipment, buttonsLow, buttonsHigh);
        }
        // The sword to draw: Link's own (+0x1A5) - or, that one empty, the B button's (the save's
        // equips, +0x80: what the game's B itself uses). Link's is only set as an area loads: left empty
        // by a house, where the game allows no sword, it stays empty outside until the next area. Not
        // where the game turns every item button off and Link's sword is empty: indoors.
        uint8_t bItem = 0xFFU;
        uint32_t itemButtons = 0U;
        (void)guest.Read8(0x00587958U + 0x80U, &bItem);
        (void)guest.Read32(0x00588EC8U, &itemButtons);
        const auto isSword = [](uint8_t value) { return (value >= 0x3BU && value <= 0x3DU) || value == 0x55U; };   // 0x55: the broken knife
        const uint8_t sword = isSword(swordItem) ? swordItem
                              : isSword(bItem) && itemButtons != 0xFFFFFFFFU ? bItem : static_cast<uint8_t>(0xFFU);
        // Nor with the Hylian Shield in a child's hand: the sword cannot be used while that shield is drawn
        const uint32_t item = held != 0U ? 0xFFU : riding || VrBigShieldUp() ? 0U : sword;
        (void)heldItem;
        std::string useError;
        // Drawing: the sword is first recorded as the held item (heldItemId 0x1AA). Player_UseItem
        // then equips it at once (Player_InitItemActionWithAnim) instead of starting a held-item
        // change, whose end (Player_FinishHeldItemChange) uses the item a second time - for a
        // sword that second use is the game's B: a slash with its voice and sound.
        if (held == 0U && item != 0xFFU && item != 0U) (void)guest.Write8(player + 0x1AAU, static_cast<uint8_t>(item));
        if (held != 0U || (item != 0xFFU && item != 0U)) {
          const std::array<uint32_t, 3> arguments{game, player, item};
          if (!process.InvokeFunction(kPlayerUseItem, arguments, 0x60000000U, &useError)) {
            std::fprintf(stderr, "TRIAEVUM_VR sword toggle failed: %s\n", useError.c_str());
          } else if (held == 0U && item != 0xFFU && item != 0U) {
            // Drawn at once, the game's draw - whose sound it is - skipped: its sound played on Link, Actor_PlaySfx
            // 0x36F59C with the draw's own 0x1000036, as Player_FinishHeldItemChange and Player_UseItem play it
            const std::array<uint32_t, 2> sound{player, 0x01000036U};
            (void)process.InvokeFunction(0x0036F59CU, sound, 0x60000000U, &useError);
          }
          else if (std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr)
            std::fprintf(stderr, "TRIAEVUM_VR B: item %u %s\n", item, held != 0U ? "put away" : "drawn");
        }
      }
    }
    // Majora's Mask VR's empty hands (the wheel let go away from its slots, or another item chosen):
    // what is in hand put away by the game's Player_UseItem with no item (0xFF), between frames.
    // Choosing the bow, slingshot or a hookshot needs none: taking it out swaps what is in hand.
    if (VrTakeEmptyHands()) {
      auto &guest = process.Memory();
      uint32_t game = 0U, player = 0U;
      uint8_t kind = 0U, held = 0U, chosen = 0xFFU;
      constexpr uint32_t kSlotButton[4] = {2U, 3U, 4U, 1U};   // X up, I right, II down, Y left
      const int slot = VrWheel().Selected;
      if (slot >= 0 && slot < 4) (void)guest.Read8(0x00587958U + 0x80U + kSlotButton[slot], &chosen);
      const bool swaps = chosen == 0x03U || chosen == 0x06U || chosen == 0x0AU || chosen == 0x0BU;
      if (!swaps && guest.Read32(0x005043E0U, &game) && game != 0U && guest.Read8(game + 0x100U, &kind) &&
          kind == 3U && guest.Read32(game + 0x20ACU, &player) && player != 0U &&
          guest.Read8(player + 0x1A9U, &held) && held != 0U) {
        if (slot < 0) VrBowStow();
        std::string useError;
        const std::array<uint32_t, 3> arguments{game, player, 0xFFU};
        if (!process.InvokeFunction(kPlayerUseItem, arguments, 0x60000000U, &useError))
          std::fprintf(stderr, "TRIAEVUM_VR empty hands failed: %s\n", useError.c_str());
        else if (std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr)
          std::fprintf(stderr, "TRIAEVUM_VR wheel: hands emptied (action %u put away)\n", held);
      }
    }
    // An item to take out: the game's own use of it (Player_UseItem), between frames
    if (uint8_t useItem = 0xFFU; VrTakeUseItem(&useItem) || VrTakeWristUseItem(&useItem) || VrTakeOcarinaUse(&useItem)) {
      auto &guest = process.Memory();
      uint32_t game = 0U, player = 0U;
      uint8_t kind = 0U;
      if (guest.Read32(0x005043E0U, &game) && game != 0U && guest.Read8(game + 0x100U, &kind) && kind == 3U &&
          guest.Read32(game + 0x20ACU, &player) && player != 0U) {
        std::string useError;
        const std::array<uint32_t, 3> arguments{game, player, useItem};
        if (!process.InvokeFunction(kPlayerUseItem, arguments, 0x60000000U, &useError))
          std::fprintf(stderr, "TRIAEVUM_VR mask use failed: %s\n", useError.c_str());
      }
    }
    // The boots gesture (oot3d_vr_input.h): the next boots Link owns - normal, Iron, Hover, normal -
    // by the game's own use of a boots item (Player_UseItem: 0x45 the Iron Boots and 0x46 the Hover
    // Boots each put on, or off if worn; 0x44 the Kokiri Boots). The boots worn: the save's equipment
    // (0x587958+0x8A, bits 12-15: 1 Kokiri, 2 Iron, 3 Hover); owned: its equipment owned
    // (0x587958+0xB6: Iron 0x2000, Hover 0x4000); a child wears only his own.
    if (VrTakeBootsCycle()) {
      auto &guest = process.Memory();
      uint32_t game = 0U, player = 0U, age = 1U;
      uint16_t equipment = 0U, owned = 0U;
      uint8_t kind = 0U;
      if (guest.Read32(0x005043E0U, &game) && game != 0U && guest.Read8(game + 0x100U, &kind) && kind == 3U &&
          guest.Read32(game + 0x20ACU, &player) && player != 0U && guest.Read16(0x00587958U + 0x8AU, &equipment) &&
          guest.Read16(0x00587958U + 0xB6U, &owned) && guest.Read32(0x00587958U + 0x04U, &age)) {
        const unsigned worn = (equipment >> 12U) & 0xFU;
        const bool iron = age == 0U && (owned & 0x2000U) != 0U, hover = age == 0U && (owned & 0x4000U) != 0U;
        uint8_t boots = 0U;
        if (worn == 2U) boots = hover ? 0x46U : 0x44U;
        else if (worn == 3U) boots = 0x44U;
        else boots = iron ? 0x45U : hover ? 0x46U : 0U;
        std::string useError;
        const std::array<uint32_t, 3> arguments{game, player, boots};
        const bool used = boots != 0U && process.InvokeFunction(kPlayerUseItem, arguments, 0x60000000U, &useError);
        uint16_t after = equipment;
        (void)guest.Read16(0x00587958U + 0x8AU, &after);
        std::fprintf(stderr, "TRIAEVUM_VR boots gesture: worn %u (equipment 0x%04X, owned 0x%04X, %s) -> item 0x%02X: %s, now %u\n",
                     worn, equipment, owned, age == 0U ? "adult" : "child", boots,
                     boots == 0U ? "no other boots" : used ? "put on" : useError.c_str(), (after >> 12U) & 0xFU);
      }
    }
    // Tests: TRIAEVUM_VR_TEST_EQUIP_SWORD=<1..3> equips that sword once in play (3: the Biggoron Sword)
    // with the game's own Inventory_ChangeEquipment (0x33187C: type 0, value) and
    // Player_SetEquipmentData (0x34913C: play, player)
    if (static const char *equipSword = std::getenv("TRIAEVUM_VR_TEST_EQUIP_SWORD"); equipSword != nullptr) {
      static bool equipped = false;
      static auto playSince = std::chrono::steady_clock::time_point{};
      auto &guest = process.Memory();
      uint32_t game = 0U, player = 0U;
      uint8_t kind = 0U;
      const bool playing = guest.Read32(0x005043E0U, &game) && game != 0U && guest.Read8(game + 0x100U, &kind) &&
                           kind == 3U && guest.Read32(game + 0x20ACU, &player) && player != 0U;
      if (playing && playSince == std::chrono::steady_clock::time_point{}) playSince = std::chrono::steady_clock::now();
      // 10 s into play, and again whenever the sword is not that one - a test warp restores the
      // age's own equipment - at most every 5 s
      static auto lastTry = std::chrono::steady_clock::time_point{};
      uint16_t current = 0U;
      if (equipped && guest.Read16(0x00587958U + 0x8AU, &current) &&
          (current & 0xFU) != std::strtoul(equipSword, nullptr, 10) && std::chrono::steady_clock::now() - lastTry > std::chrono::seconds(5))
        equipped = false;
      if (!equipped && playing && std::chrono::steady_clock::now() - playSince > std::chrono::seconds(10)) {
        lastTry = std::chrono::steady_clock::now();
        equipped = true;
        std::string equipError;
        const std::array<uint32_t, 2> change{0U, static_cast<uint32_t>(std::strtoul(equipSword, nullptr, 10))};
        const std::array<uint32_t, 2> data{game, player};
        // And the B button's item, as the game's menu sets it: 0x3B Kokiri, 0x3C Master, 0x3D Biggoron
        const uint32_t sword = static_cast<uint32_t>(std::strtoul(equipSword, nullptr, 10));
        if (sword >= 1U && sword <= 3U) (void)guest.Write8(0x00587958U + 0x80U, static_cast<uint8_t>(0x3AU + sword));
        const bool ok = process.InvokeFunction(0x0033187CU, change, 0x60000000U, &equipError) &&
                        process.InvokeFunction(0x0034913CU, data, 0x60000000U, &equipError);
        uint16_t equipment = 0U;
        (void)guest.Read16(0x00587958U + 0x8AU, &equipment);
        std::fprintf(stderr, "TRIAEVUM_VR test: sword %s equipped (%s): equipment 0x%04X\n", equipSword,
                     ok ? "done" : equipError.c_str(), equipment);
      }
    }
    // Tests: TRIAEVUM_VR_TEST_EQUIP_SHIELD=<1..3> equips that shield (1 Deku, 2 Hylian, 3 Mirror) the
    // same way (Inventory_ChangeEquipment type 1), 12 s into play and again after a test warp
    if (static const char *equipShield = std::getenv("TRIAEVUM_VR_TEST_EQUIP_SHIELD"); equipShield != nullptr) {
      static auto playSince = std::chrono::steady_clock::time_point{}, lastTry = std::chrono::steady_clock::time_point{};
      auto &guest = process.Memory();
      uint32_t game = 0U, player = 0U;
      uint8_t kind = 0U;
      uint16_t current = 0U;
      const uint32_t shield = static_cast<uint32_t>(std::strtoul(equipShield, nullptr, 10));
      const bool playing = guest.Read32(0x005043E0U, &game) && game != 0U && guest.Read8(game + 0x100U, &kind) &&
                           kind == 3U && guest.Read32(game + 0x20ACU, &player) && player != 0U;
      const auto nowShield = std::chrono::steady_clock::now();
      if (playing && playSince == std::chrono::steady_clock::time_point{}) playSince = nowShield;
      if (playing && nowShield - playSince > std::chrono::seconds(12) && nowShield - lastTry > std::chrono::seconds(5) &&
          guest.Read16(0x00587958U + 0x8AU, &current) && ((current >> 4U) & 0xFU) != shield) {
        lastTry = nowShield;
        std::string equipError;
        const std::array<uint32_t, 2> change{1U, shield};
        const std::array<uint32_t, 2> data{game, player};
        const bool ok = process.InvokeFunction(0x0033187CU, change, 0x60000000U, &equipError) &&
                        process.InvokeFunction(0x0034913CU, data, 0x60000000U, &equipError);
        uint16_t equipment = 0U;
        (void)guest.Read16(0x00587958U + 0x8AU, &equipment);
        std::fprintf(stderr, "TRIAEVUM_VR test: shield %s equipped (%s): equipment 0x%04X (was 0x%04X)\n", equipShield,
                     ok ? "done" : equipError.c_str(), equipment, current);
      }
    }
    // The sword's charge has begun: the game's charging actor (EnMThunder, id 0x57) at Link, for its glow and
    // hum. It never spins (stateFlags2 0x20000 stays clear): oot3d_vr_combat.cpp's gSpinGlow.
    // Actor_Spawn(actorCtx, play, id, s0-s2 pos, rotX, [sp] rotY, rotZ, params (the sword | the magic << 8), 1)
    int chargedSword = 0;
    // A model load can sleep with its actor's render state in the shared factory.
    // EnMThunder_Init uses that slot and clears it. Leave both requests queued
    // until the interrupted model load has finished using the factory.
    const bool factoryBusy = VrModelFactoryBusy(process.Memory());
    if (!factoryBusy && VrTakeSpinCharge(&chargedSword)) {
      auto &guest = process.Memory();
      uint32_t game = 0U, player = 0U, flags2 = 0U, bits[3] = {};
      uint16_t yaw = 0U;
      if (guest.Read32(0x005043E0U, &game) && game != 0U && guest.Read32(game + 0x20ACU, &player) && player != 0U &&
          guest.Read32(player + 0x1714U, &flags2) && guest.Read16(player + 0xBEU, &yaw) &&
          guest.Read32(player + 0x28U, &bits[0]) && guest.Read32(player + 0x2CU, &bits[1]) &&
          guest.Read32(player + 0x30U, &bits[2])) {
        auto state = process.PrimaryThreadState();
        const uint32_t sp = (state.r[13] - 0x100U) & ~7U;
        state.r[13] = sp;
        state.r[0] = game + 0x208CU;
        state.r[1] = game;
        state.r[2] = 0x57U;
        state.r[3] = 0U;
        state.vfp[0] = bits[0];
        state.vfp[1] = std::bit_cast<uint32_t>(std::bit_cast<float>(bits[1]) + 30.0F);
        state.vfp[2] = bits[2];
        std::string spawnError;
        if (guest.Write32(sp, yaw) && guest.Write32(sp + 4U, 0U) &&
            guest.Write32(sp + 8U, static_cast<uint32_t>(chargedSword) | 0x200U) && guest.Write32(sp + 0xCU, 1U) &&
            guest.Write32(player + 0x1714U, flags2 & ~0x20000U)) {
          const bool spawned = process.InvokeFunctionWithState(0x003738D0U, state, 0x60000000U, &spawnError);
          if (std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr)
            std::fprintf(stderr, "TRIAEVUM_VR the sword's charging glow: %s (actor 0x%08X)%s\n", spawned ? "spawned" : "failed",
                         state.r[0], spawnError.c_str());
        }
      }
    }
    // The physical bow's arrow (put on the string, shot, taken off), between guest frames
    ApplyVrBowArrow(process);
    ApplyVrThrow(process);   // What a hand lets go of: a bomb, a thing lifted, a Bombchu, the boomerang
    ApplyVrAimMarker(process);
    ApplyVrClimbGrab(process);
  }
  // A double tap on the game surface hands the view back to the game's camera.
  if (nativeControlPollingState.TouchCameraReleaseRequested) {
    nativeControlPollingState.TouchCameraReleaseRequested = false;
    nativeCandidateDispatch.TopScreenCamera.Camera.Active = false;
  }
#if defined(__ANDROID__)
  // Leaving the app (Home, another app, the screen off) is a pause through
  // the menu's hold: the menu opens, never closes from this, so the game
  // waits for the player when they come back. The renderer rebuilds the
  // lost surface meanwhile (gfx_vulkan_android_surface.cpp).
  // VR: the headset's focus holds the game instead; the menu would open in the room unseen
  if (TakeAndroidPauseRequest() && !inGameMenu.HoldsGame() && !Fast::Vr::Requested())
    nativeControlPollingState.Menu.Toggle = true;
  // VR on a standalone headset: the runtime ended the session (its own Quit, a lost session):
  // the game quits as the menu's Quit game does (there is no window to carry on in)
  if (Fast::Vr::Requested() && Fast::Vr::RuntimeEndedSession() && !menuQuitRequested) {
    std::fprintf(stderr, "TRIAEVUM_VR the headset ended the session: the game quits\n");
    menuQuitRequested = true;
  }
#endif
  // The VR pause panel (oot3d_vr_pause.h): the Menu button's request opens or closes it; while it
  // is open the controllers' menu input is its (pointer mapped onto its 240-unit canvas), the
  // in-game menu takes only its own toggle (both stick clicks)
  // The Boss Challenge (the bed in Link's House): its manager 0x5C3F58 - +0x8 the menu's
  // state (3 choosing), +0xB cleared, +0xC the menu done, +0x10 the fight's time (frames), +0x19 the 3DS prompt,
  // +0x1C clears[9], +0x40 best[9], +0x3E8 the entry, +0x3EC the challenge (-1 none). Its menu (game state kind 6)
  // is the panel's once it is choosing; the Menu button mid-fight opens the panel; a fight's result is shown by the
  // panel when the game is back at the menu; every choice is the game's own call
  constexpr uint32_t kBossMgr = 0x005C3F58U;
  static int vrBossPending = 0;             // at the menu next: 1 fight vrBossPendingEntry (0: the boss list)
  static int vrBossPendingEntry = -1, vrBossEntry = -1;
  static uint32_t vrBossBestBefore = 0U;
  static bool vrBossResultSeen = false, vrBossResultReady = false;
  static VrBossChallenge vrBossResult;
  auto &bossMemory = process.Memory();
  const auto readBoss = [&](VrBossChallenge *boss) {
    uint32_t quest = 0U;
    (void)bossMemory.Read32(0x00587958U + 0xBCU, &quest);
    static constexpr int kQuestBits[8] = {18, 19, 20, 0, 1, 2, 4, 3};   // Stones, then medallions
    for (int i = 0; i < 9; ++i) {
      (void)bossMemory.Read32(kBossMgr + 0x1CU + 4U * i, &boss->Clears[i]);
      (void)bossMemory.Read32(kBossMgr + 0x40U + 4U * i, &boss->Best[i]);
    }
    for (int i = 0; i < 8; ++i) boss->Available[i] = (quest >> kQuestBits[i] & 1U) != 0U;
    // The Gauntlet: open once Gohma is beaten in the story (the Kokiri Emerald); the challenge's clear counts
    // are not asked
    boss->Available[8] = boss->Available[0];
  };
  // The Gauntlet's bosses: those beaten in the story (the stones and medallions, kQuestBits' order), read from
  // the save as it was at the menu - the game's copy 0x5844A8 (the save in play during a fight is the challenge's)
  const auto gauntletBeaten = [&]() {
    uint32_t quest = 0U;
    (void)bossMemory.Read32(0x005844A8U + 0xBCU, &quest);
    static constexpr int kQuestBits[8] = {18, 19, 20, 0, 1, 2, 4, 3};
    uint32_t beaten = 0U;
    for (int i = 0; i < 8; ++i)
      if ((quest >> kQuestBits[i] & 1U) != 0U) beaten |= 1U << i;
    return beaten;
  };
  uint32_t bossGame = 0U, bossActiveBits = 0xFFFFFFFFU, bossEntryBits = 0xFFFFFFFFU;
  uint8_t bossKind = 0U, bossRunning = 0U, bossBetween = 1U, bossState = 0U, bossDone = 1U, bossPrompt = 0U;
  (void)bossMemory.Read32(0x005043E0U, &bossGame);
  if (bossGame != 0U) {
    (void)bossMemory.Read8(bossGame + 0x100U, &bossKind);
    (void)bossMemory.Read8(bossGame + 0x101U, &bossRunning);
    (void)bossMemory.Read8(bossGame + 0x104U, &bossBetween);
  }
  (void)bossMemory.Read8(kBossMgr + 0x8U, &bossState);
  (void)bossMemory.Read8(kBossMgr + 0xCU, &bossDone);
  (void)bossMemory.Read8(kBossMgr + 0x19U, &bossPrompt);
  (void)bossMemory.Read32(kBossMgr + 0x3ECU, &bossActiveBits);
  (void)bossMemory.Read32(kBossMgr + 0x3E8U, &bossEntryBits);
  const bool bossFight = bossKind == 3U && static_cast<int32_t>(bossActiveBits) >= 0;
  const auto bossCall = [&](uint32_t function, std::initializer_list<uint32_t> arguments) {
    std::string error;
    const std::vector<uint32_t> list(arguments);
    if (!process.InvokeFunction(function, list, 0x60000000U, &error))
      std::fprintf(stderr, "TRIAEVUM_VR boss challenge: 0x%08X failed: %s\n", function, error.c_str());
  };
  const auto bossStart = [&](int entry) {
    VrBossChallenge records;
    readBoss(&records);
    vrBossEntry = entry;
    vrBossBestBefore = entry >= 0 && entry < 9 && records.Clears[entry] > 0U ? records.Best[entry] : 0U;
    vrBossResultSeen = vrBossResultReady = false;
    bossCall(0x00429624U, {kBossMgr, static_cast<uint32_t>(entry)});   // The boss's button
    bossCall(0x00429624U, {kBossMgr, 10U});                            // Battle
    std::fprintf(stderr, "TRIAEVUM_VR boss challenge: fight %d started\n", entry);
  };
  // Each fight's result is captured once: armed again as a fight comes up (a Gauntlet's stages included)
  {
    static bool lastFight = false;
    if (bossFight && !lastFight) vrBossResultSeen = false;
    lastFight = bossFight;
  }
  // The Gauntlet runs the game's own flow, steered to the bosses beaten in the story. The game counts its stage in
  // +0x3EC: a stage's blue warp asks for the result when the count is 7 (0x34AD10), or else stops the timer
  // (0x34AC54) and play ends; the menu state's start (0x44F650) adds one to the count (0x468F9C) and, below 8, starts
  // that stage's fight at once (0x45CAF8, the Gauntlet's entrances 0x4D839C). So once a stage's fight is up (after
  // its play has read the count), the count is set to the next beaten boss's stage less one, or to 7 when no beaten
  // boss is left: the warp then ends the run with the game's own result. A memory write, no call.
  {
    static bool steered = false;
    static int fightFrames = 0;
    const bool gauntletFight = bossFight && bossEntryBits == 8U && bossRunning == 2U && bossActiveBits <= 7U;
    fightFrames = gauntletFight ? fightFrames + 1 : 0;
    if (!bossFight) steered = false;
    if (gauntletFight && !steered && fightFrames >= 30 && bossState == 0U) {
      steered = true;
      const uint32_t beaten = gauntletBeaten();
      const int stage = static_cast<int>(bossActiveBits);
      int next = stage + 1;
      while (next < 8 && (beaten >> next & 1U) == 0U) ++next;
      const uint32_t count = next < 8 ? static_cast<uint32_t>(next - 1) : 7U;
      if (count != bossActiveBits) (void)bossMemory.Write32(kBossMgr + 0x3ECU, count);
      std::fprintf(stderr, "TRIAEVUM_VR boss challenge: Gauntlet stage %d (bosses beaten 0x%02X): %s%s\n", stage, beaten,
                   next < 8 ? "next stage " : "the last stage - its warp gives the result",
                   next < 8 ? std::to_string(next).c_str() : "");
    }
  }
  // A fight's end: the game's result states 9..12
  if (bossFight && bossState >= 9U && bossState <= 12U && !vrBossResultSeen) {
    vrBossResultSeen = vrBossResultReady = true;
    uint8_t cleared = 0U;
    uint32_t time = 0U;
    (void)bossMemory.Read8(kBossMgr + 0xBU, &cleared);
    (void)bossMemory.Read32(kBossMgr + 0x10U, &time);
    vrBossResult = {};
    vrBossResult.Entry = vrBossEntry >= 0 ? vrBossEntry : static_cast<int32_t>(bossEntryBits);
    vrBossResult.Cleared = cleared != 0U;
    vrBossResult.Time = time;
    vrBossResult.BestBefore = vrBossBestBefore;
    vrBossResult.NewRecord = vrBossResult.Cleared && (vrBossBestBefore == 0U || time < vrBossBestBefore);
    std::fprintf(stderr, "TRIAEVUM_VR boss challenge: fight %d %s in %u frames%s\n", vrBossResult.Entry,
                 vrBossResult.Cleared ? "cleared" : "failed", time, vrBossResult.NewRecord ? " (a new record)" : "");
  }
  // The bed's menu, choosing: the panel's, or the pending choice done
  if (bossKind == 6U && bossRunning == 2U && bossBetween == 0U && bossDone == 0U && bossState == 3U && !VrPauseOpen() &&
      !inGameMenu.IsOpen()) {
    if (vrBossPending == 1) {
      vrBossPending = 0;
      bossStart(vrBossPendingEntry);
    } else {
      VrBossChallenge boss;
      readBoss(&boss);
      if (vrBossResultReady) {
        vrBossResultReady = false;
        for (int i = 0; i < 9; ++i) vrBossResult.Available[i] = boss.Available[i], vrBossResult.Clears[i] = boss.Clears[i],
                                    vrBossResult.Best[i] = boss.Best[i];
        OpenVrBossPanel(VrPanelMode::BossResult, vrBossResult);
      } else {
        boss.Entry = vrBossEntry;
        OpenVrBossPanel(VrPanelMode::BossSelect, boss);
      }
    }
  }
  // Tests: TRIAEVUM_VR_TEST_BOSS=1 - in Link's House (scene 0x34) after 3 s of play, the bed's "Relive a battle"
  {
    static const bool bossTest = std::getenv("TRIAEVUM_VR_TEST_BOSS") != nullptr;
    static int bossTestFrames = 0;
    uint16_t scene = 0U;
    if (bossTest && bossKind == 3U && bossRunning == 2U && bossMemory.Read16(bossGame + 0x104U, &scene) && scene == 0x34U &&
        static_cast<int32_t>(bossActiveBits) < 0 && ++bossTestFrames == 180) {
      std::fprintf(stderr, "TRIAEVUM_VR boss challenge test: the bed's Relive a battle\n");
      bossCall(0x00367BFCU, {bossGame, 2U});
      bossCall(0x0036C494U, {bossGame, 1U, 0xDFFU});
      bossCall(0x0034536CU, {bossGame});
    }
    // Tests: TRIAEVUM_VR_TEST_BOSS_WIN=<frames> - that many frames into a fight, its result as won (0x34ACB0(mgr, 1),
    // the game's own result call), for the result's banner and panel
    static const int bossWinFrames = [] {
      const char *value = std::getenv("TRIAEVUM_VR_TEST_BOSS_WIN");
      return value != nullptr ? std::atoi(value) : 0;
    }();
    static int bossFightFrames = 0;
    bossFightFrames = bossFight ? bossFightFrames + 1 : 0;
    if (bossWinFrames > 0 && bossFightFrames == bossWinFrames && bossState == 0U) {
      std::fprintf(stderr, "TRIAEVUM_VR boss challenge test: the fight won\n");
      bossCall(0x0034ACB0U, {kBossMgr, 1U});
    }
    // Tests: TRIAEVUM_VR_TEST_BOSS_TRACE=1 - the game state's kind, its between-stages flag, the challenge's state,
    // entry and count logged as they change
    static const bool bossTrace = std::getenv("TRIAEVUM_VR_TEST_BOSS_TRACE") != nullptr;
    if (bossTrace) {
      static uint64_t last = ~0ULL;
      const uint64_t now = static_cast<uint64_t>(bossKind) | static_cast<uint64_t>(bossBetween) << 8 |
                           static_cast<uint64_t>(bossState) << 16 | static_cast<uint64_t>(bossEntryBits & 0xFFU) << 24 |
                           static_cast<uint64_t>(bossActiveBits) << 32;
      if (now != last) {
        last = now;
        std::fprintf(stderr, "TRIAEVUM_VR boss challenge trace: kind %u running %u between %u state %u entry %d count %d\n",
                     bossKind, bossRunning, bossBetween, bossState, static_cast<int32_t>(bossEntryBits),
                     static_cast<int32_t>(bossActiveBits));
      }
    }
    // Tests: TRIAEVUM_VR_TEST_BOSS_WARP=<frames> - that many frames into each fight, the boss's blue warp as the
    // game's warps decide it: in a Gauntlet with the count below 7 the timer stopped (0x34AC54(mgr, 1)), else the
    // result (0x34ACB0(mgr, 1)) and its screens waited out (10 s at most); then play ended to the challenge's menu
    // state as the 3DS quit does (0x34536C(play), 0x367BFC(play, 2)), the count left as the game has it. One call a
    // frame.
    static const int bossWarpFrames = [] {
      const char *value = std::getenv("TRIAEVUM_VR_TEST_BOSS_WARP");
      return value != nullptr ? std::atoi(value) : 0;
    }();
    static int warpStep = 0, warpWait = 0, warpFightFrames = 0;
    warpFightFrames = bossFight ? warpFightFrames + 1 : 0;
    if (bossWarpFrames > 0) {
      if (!bossFight) {
        warpStep = 0;
      } else if (warpStep == 0 && warpFightFrames == bossWarpFrames && bossState == 0U) {
        uint32_t count = 0U;
        (void)bossMemory.Read32(kBossMgr + 0x3ECU, &count);
        const bool nextStage = bossEntryBits == 8U && count != 7U;
        std::fprintf(stderr, "TRIAEVUM_VR boss challenge test: the blue warp (count %u): %s\n", count,
                     nextStage ? "the next stage" : "the result");
        bossCall(nextStage ? 0x0034AC54U : 0x0034ACB0U, {kBossMgr, 1U});
        warpStep = nextStage ? 2 : 1;
        warpWait = 0;
      } else if (warpStep == 1) {   // The result's screens
        if ((bossState < 9U || bossState > 13U) || ++warpWait >= 900) {
          std::fprintf(stderr, "TRIAEVUM_VR boss challenge test: the result's screens over (state %u, %d frames)\n",
                       bossState, warpWait);
          warpStep = 2;
        }
      } else if (warpStep == 2) {
        bossCall(0x0034536CU, {bossGame});
        warpStep = 3;
      } else if (warpStep == 3) {
        bossCall(0x00367BFCU, {bossGame, 2U});
        std::fprintf(stderr, "TRIAEVUM_VR boss challenge test: play ended to the challenge's menu state\n");
        warpStep = 4;
      }
    }
  }
  // The challenge's menu state while the panel is not up on it: its fades, its loads - covered, VrBossCover
  SetVrBossCover(Fast::Vr::Active() && bossKind == 6U);
  {
    static bool vrMenuFromPause = false;
    // A save the panel queued: its write checked once a frame (0x2FDAA4, which also moves the file
    // system's work on), the game held; after 10 frames the game's frames run too (its file work needs
    // them: the write waits on them); then 0x2FDA7C frees the request. Given up after 15 s.
    static int vrPauseSaveFrames = 0;
    // The save's proof: the game's save files on the host's disk (name -> time, size) before it and after
    // it - one of them rewritten (the host writes each block straight through to the file). The game's
    // "this file is good" flag is not the proof: it is a word a file, not a byte.
    using SaveFileStamp = std::pair<std::filesystem::file_time_type, std::uintmax_t>;
    const auto readSaveFiles = [&]() {
      std::map<std::string, SaveFileStamp> files;
      std::error_code error;
      if (saveDataDirectory.empty()) return files;
      for (auto at = std::filesystem::directory_iterator(saveDataDirectory, error);
           !error && at != std::filesystem::directory_iterator(); at.increment(error)) {
        const std::string name = at->path().filename().string();
        if (name.rfind("save", 0) != 0 || at->path().extension() != ".bin") continue;
        std::error_code timeError, sizeError;
        const auto time = at->last_write_time(timeError);
        const auto size = at->file_size(sizeError);
        if (!timeError && !sizeError) files[name] = {time, size};
      }
      return files;
    };
    static std::map<std::string, SaveFileStamp> vrSaveFilesBefore;
    if (vrPauseSaveFrames > 0) {
      auto &memory = process.Memory();
      const std::array<uint32_t, 0> none{};
      std::string saveError;
      uint32_t written = 0U;
      const bool polled = process.InvokeFunctionWithResult(0x002FDAA4U, none, 0x60000000U, &written, &saveError);
      ++vrPauseSaveFrames;
      if (vrPauseSaveFrames == 10) {   // The write takes ~75 of the game's frames on a PC, none while held
        std::fprintf(stderr, "TRIAEVUM_VR pause panel: the save is slow: the game's frames run while it is written\n");
        SetVrPauseRunsGame(true);
      }
      if ((polled && written != 0U) || !polled || vrPauseSaveFrames > 900) {
        bool saved = false;
        const char *why = "The save did not finish";
        if (polled && written != 0U && process.InvokeFunction(0x002FDA7CU, none, 0x60000000U, &saveError)) {
          uint32_t slot = 0U, pending = 1U, valid = 0U;
          (void)memory.Read32(0x0050BB58U, &pending);
          (void)memory.Read32(0x00587958U + 0x14DCU, &slot);
          // The game's own "this file is good" flag, FileSelect_IsSlotValid(slot): a word a file, Master
          // Quest's three after the others - logged only: the game's own pause menu's save checks only that
          // the write ended
          const std::array<uint32_t, 1> slotArgument{slot};
          std::string validError;
          (void)process.InvokeFunctionWithResult(0x002EEEC4U, slotArgument, 0x60000000U, &valid, &validError);
          std::string file;
          for (const auto &[name, stamp] : readSaveFiles()) {
            const auto before = vrSaveFilesBefore.find(name);
            if (before == vrSaveFilesBefore.end() || before->second != stamp) file += (file.empty() ? "" : ", ") + name;
          }
          const bool rewritten = !file.empty() || saveDataDirectory.empty();
          saved = pending == 0U && rewritten;
          if (pending != 0U) why = "The save is still being written";
          else if (!rewritten) why = "The save file was not written";
          std::fprintf(stderr, "TRIAEVUM_VR pause panel: %s: file %u after %d frames (request %08X, the game's file flag %u, "
                       "written on disk: %s)\n", saved ? "saved" : "NOT saved", slot + 1U, vrPauseSaveFrames, pending, valid,
                       file.empty() ? (saveDataDirectory.empty() ? "no save folder known" : "none") : file.c_str());
        } else {
          std::fprintf(stderr, "TRIAEVUM_VR pause panel: the save did not finish (%d frames) %s\n", vrPauseSaveFrames,
                       saveError.c_str());
        }
        (void)memory.Write8(0x005C58B1U, 0U);
        SetVrPauseSaveResult(saved, saved ? "" : why);
#if defined(__ANDROID__)
        struct rusage mem{};
        getrusage(RUSAGE_SELF, &mem);
        std::fprintf(stderr, "OQ_MEM1 save result=%d peak_rss_kib=%ld\n", int(saved), static_cast<long>(mem.ru_maxrss));
#endif
        SetVrPauseRunsGame(false);
        vrPauseSaveFrames = 0;
      }
    }
    // VR: Quit to title's fade (vrQuitFade): once the view is black (or after 2 s), the game's own quit - game mode 1,
    // its transition started (play +0x5C2D = 20) - and the game runs again, unseen: UpdateVrCinema keeps play
    // first person to its end and holds the curtain until the title is up. The transition is the instant one
    // (+0x5C76 = 11, TRANS_TYPE_INSTANT): the curtain is already black, so the game's own 0.9 s fade to black
    // (type 2) would only add a wait before the title.
    if (vrQuitFade.has_value() &&
        (Fast::Vr::CurtainLevel() >= 0.999F || std::chrono::steady_clock::now() - *vrQuitFade > std::chrono::seconds(2))) {
      vrQuitFade.reset();
      auto &memory = process.Memory();
      uint32_t play = 0U;
      uint8_t kind = 0U, running = 0U, transition = 1U;
      if (memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read8(play + 0x100U, &kind) && kind == 3U &&
          memory.Read8(play + 0x101U, &running) && running == 2U && memory.Read8(play + 0x5C2DU, &transition) &&
          transition == 0U) {
        (void)memory.Write32(0x00587958U + 0x14E4U, 1U);
        // Tests: TRIAEVUM_VR_QUIT_TRANSITION=<type> - another transition type (2: the game's own fade)
        static const uint8_t quitTransition = [] {
          const char *value = std::getenv("TRIAEVUM_VR_QUIT_TRANSITION");
          return static_cast<uint8_t>(value != nullptr ? std::strtoul(value, nullptr, 10) : 11UL);
        }();
        (void)memory.Write8(play + 0x5C2DU, 20U);
        (void)memory.Write8(play + 0x5C76U, quitTransition);
        std::fprintf(stderr, "TRIAEVUM_VR pause panel: quit to the title (the view black, transition type %u)\n", quitTransition);
      } else {
        std::fprintf(stderr, "TRIAEVUM_VR pause panel: the quit could not start after its fade (play %08X kind %u running %u "
                     "transition %u): the view comes back\n", play, kind, running, transition);
      }
      HoldVrCurtain(false);
    }
    if (!VrPauseOpen()) vrVisualHold = false;
    if (std::exchange(vrMenuFromPause, false) && !inGameMenu.IsOpen()) nativeControlPollingState.Menu.Toggle = true;
    // The VR menu's pages, drawn by the panel's VR settings page: the menu's own model
    SetVrPauseSettingsMenu(&inGameMenu.Model());
    // Its Developer page, not in the menu until the panel is asked for it (ten grip presses on Graphics)
    SetVrPauseDeveloperUnlock([&inGameMenu] { inGameMenu.ShowVrDeveloperPage(); });
    // Route an explicit settings request through the pause panel during play.
    if (nativeControlPollingState.Menu.Toggle && Fast::Vr::Active() && !VrPauseOpen() && !inGameMenu.IsOpen() &&
        VrPauseAvailable() && VrGamePausePage() < 0 && !bossFight &&
        OpenVrPause(process.Memory())) {
      ShowVrPauseSettings();
      nativeControlPollingState.Menu.Toggle = false;
    }
    if (TakeVrPauseRequest()) {
      if (vrQuitFade.has_value() || VrLeavingPlay()) {
        // Quitting: nothing opens over the fade
      } else if (VrPauseMode() == VrPanelMode::GameOver && VrPauseOpen()) {
        // The game over's question: the Menu button does not close it (only its answers end it)
      } else if (VrPauseSaving()) {
        RefuseVrPauseClose("the Menu button");   // while a save is written the panel stays up, until its result
      } else if (VrPauseOpen()) {
        CloseVrPause();
      } else if (!inGameMenu.IsOpen()) {
        if (bossFight) {
          // Mid-fight: the challenge's panel, not the pause - no saving in a replayed fight - unless its result
          // or the 3DS prompt is under way
          if (bossState == 0U && bossPrompt == 0U) {
            VrBossChallenge boss;
            readBoss(&boss);
            boss.Entry = vrBossEntry >= 0 ? vrBossEntry : static_cast<int32_t>(bossEntryBits);
            (void)bossMemory.Read32(kBossMgr + 0x10U, &boss.Time);
            OpenVrBossPanel(VrPanelMode::BossFight, boss);
          }
        } else {
          (void)OpenVrPause(process.Memory());
        }
      }
    }
    if (VrPauseOpen()) {
      auto &menuState = nativeControlPollingState.Menu;
      const float pictureWidth = static_cast<float>(std::max(1U, menuState.PictureWidth));
      const float pictureHeight = static_cast<float>(std::max(1U, menuState.PictureHeight));
      // The pointer's place on its picture, as a share of it, on the canvas the panel is drawn on - the HUD
      // panel's 5:3, or a flat cinema's picture: the cinema's 16:9
      const float canvasWidth =
          240.0F * static_cast<float>(std::max(1U, uiRegion.Width)) / static_cast<float>(std::max(1U, uiRegion.Height));
      VrPauseInput pauseInput;
      pauseInput.PointerPresent = menuState.PointerPresent;
      pauseInput.PointerHand = vrControlState.MenuHoverHand;
      pauseInput.X = (menuState.PointerX - static_cast<float>(menuState.PictureX)) / pictureWidth * canvasWidth;
      pauseInput.Y = (menuState.PointerY - static_cast<float>(menuState.PictureY)) / pictureHeight * 240.0F;
      pauseInput.Pressed = menuState.PointerPressed || menuState.Confirm;
      pauseInput.Back = menuState.Back;
      pauseInput.TabPrevious = menuState.TabPrevious, pauseInput.TabNext = menuState.TabNext;
      pauseInput.Left = menuState.Left, pauseInput.Right = menuState.Right;
      pauseInput.Scroll = menuState.PointerWheel;
      const VrPauseAction pauseAction = UpdateVrPause(pauseInput, canvasWidth);
      switch (pauseAction) {
      case VrPauseAction::Continue: CloseVrPause(); break;
      case VrPauseAction::NextTradeItem: NextVrTradeItem(process.Memory()); break;
      case VrPauseAction::ReturnAsChild: {
        uint32_t play = 0;
        if (!VrRiding() && !VrDoorBusy() && !VrStoryCutscene() &&
            process.Memory().Read32(0x005043e0U, &play) && play && VrLinkCanMove(process.Memory(), play) &&
            Randomizer::ReturnToChild(process)) {
          Randomizer::Travels.Home();
          CloseVrPause();
        }
        break;
      }
      case VrPauseAction::OpenVrMenu:
        CloseVrPause();
        vrMenuFromPause = true;
        break;
      case VrPauseAction::Save: {
#if defined(__ANDROID__)
        struct rusage mem{};
        getrusage(RUSAGE_SELF, &mem);
        std::fprintf(stderr, "OQ_MEM1 save begin peak_rss_kib=%ld\n", static_cast<long>(mem.ru_maxrss));
#endif
        // The game's own save (its pause menu's Save, PauseSystemMenu_UpdateSaveFlow states 8-9), the
        // game held: 0x2FDAC8(play, 0) - the scene's flags, the saved scene (where the file restarts),
        // the checksum, the slot's copy and its write queued (handle 0x50BB58) - then 0x2FDAA4 polled
        // until written and 0x2FDA7C (waits, frees the request); 0x5C58B1 the game's busy flag round it
        auto &memory = process.Memory();
        std::string saveError;
        const char *why = "";
        bool saved = false;
        uint32_t play = 0U, pending = 1U;
        uint8_t kind = 0U, running = 0U;
        if (!memory.Read32(0x005043E0U, &play) || play == 0U || !memory.Read8(play + 0x100U, &kind) || kind != 3U ||
            !memory.Read8(play + 0x101U, &running) || running != 2U) {
          why = "Can't save just now";
        } else if (!memory.Read32(0x0050BB58U, &pending) || pending != 0U) {
          why = "Another save is still being written";
        } else {
          (void)memory.Write8(0x005C58B1U, 1U);
          vrSaveFilesBefore = readSaveFiles();   // The proof's "before", above
          const std::array<uint32_t, 2> saveArguments{play, 0U};
          if (!process.InvokeFunction(0x002FDAC8U, saveArguments, 0x60000000U, &saveError)) {
            why = "The save failed";
            (void)memory.Write8(0x005C58B1U, 0U);
          } else {
            saved = true;   // Queued: written as the frames go by, below
            vrPauseSaveFrames = 1;
#if defined(__ANDROID__)
            std::fprintf(stderr, "OQ_MEM1 save queued\n");
#endif
            // VR: the frames the write needs run unseen and unheard - the held picture stays, until the panel closes
            vrVisualHold = Fast::Vr::Active() && Fast::Vr::SmoothTransitions();
            VrDumpEvent("save");
          }
        }
        if (!saved) {
          std::fprintf(stderr, "TRIAEVUM_VR pause panel: save failed: %s %s\n", why, saveError.c_str());
          SetVrPauseSaveResult(false, why);
        }
        break;
      }
      case VrPauseAction::QuitToTitle: {
        // The game's own Quit (its pause menu's state 16): game mode 1 (the title), the transition
        // started as a fade to black (play +0x5C2D = 20, +0x5C76 = 2); the game runs the fade and
        // makes the title
        auto &memory = process.Memory();
        uint32_t play = 0U;
        uint8_t kind = 0U, running = 0U, transition = 1U;
        if (memory.Read32(0x005043E0U, &play) && play != 0U && memory.Read8(play + 0x100U, &kind) && kind == 3U &&
            memory.Read8(play + 0x101U, &running) && running == 2U && memory.Read8(play + 0x5C2DU, &transition) &&
            transition == 0U) {
          if (Fast::Vr::SmoothTransitions()) {
            // First the fade to black, the game still held as the panel left it (the world still, its sound
            // silent): the curtain over the whole view, as slow as the N64's quit; the game's own quit once it is
            // black (vrQuitFade, below) - its fade and the title's start unseen behind it
            vrQuitFade = std::chrono::steady_clock::now();
            HoldVrCurtain(true);
            Fast::Vr::SetCurtain(true, VrPlayEndFade());
            Fast::Vr::NoteSceneChange();
            VrDumpEvent("quit");
            std::fprintf(stderr, "TRIAEVUM_VR pause panel: quit to the title - the view fades to black first (%.1f s)\n",
                         VrPlayEndFade());
          } else {
            (void)memory.Write32(0x00587958U + 0x14E4U, 1U);
            (void)memory.Write8(play + 0x5C2DU, 20U);
            (void)memory.Write8(play + 0x5C76U, 2U);
            std::fprintf(stderr, "TRIAEVUM_VR pause panel: quit to the title\n");
          }
          CloseVrPause();
        } else {
          std::fprintf(stderr, "TRIAEVUM_VR pause panel: can't quit now (play %08X kind %u running %u transition %u)\n",
                       play, kind, running, transition);
        }
        break;
      }
      case VrPauseAction::BossBattle: {   // At the bed's menu: the chosen fight
        const int entry = VrBossChoice();
        CloseVrPause();
        if (entry >= 0) bossStart(entry);
        break;
      }
      case VrPauseAction::BossBack:   // At the bed's menu: Return, to Link's bed
        CloseVrPause();
        bossCall(0x00441390U, {kBossMgr});
        std::fprintf(stderr, "TRIAEVUM_VR boss challenge: back to Link's House\n");
        break;
      case VrPauseAction::BossTryAgain:
      case VrPauseAction::BossQuit: {
        // Mid-fight: the game's own quit from its prompt (0x41D61C: the prompt's touch off, the challenge marked
        // over, the transition started to the challenge's menu). There the same fight starts again (Try again) or
        // the boss list opens (Quit); the list's Cancel returns to Link's House.
        uint8_t transition = 1U;
        (void)bossMemory.Read8(bossGame + 0x5C2DU, &transition);
        CloseVrPause();
        if (!bossFight || bossRunning != 2U || transition != 0U || bossState != 0U) {
          std::fprintf(stderr, "TRIAEVUM_VR boss challenge: can't leave the fight now (state %u, transition %u)\n",
                       bossState, transition);
          break;
        }
        vrBossPendingEntry = vrBossEntry >= 0 ? vrBossEntry : static_cast<int32_t>(bossEntryBits);
        vrBossPending = pauseAction == VrPauseAction::BossTryAgain ? 1 : 0;
        vrBossResultReady = false;
        bossCall(0x002FD84CU, {0U, 0U});
        (void)bossMemory.Write32(kBossMgr + 0x3ECU, 7U);
        bossCall(0x0034536CU, {bossGame});
        bossCall(0x00367BFCU, {bossGame, 2U});
        std::fprintf(stderr, "TRIAEVUM_VR boss challenge: fight %d left (%s)\n", vrBossPendingEntry,
                     vrBossPending == 1 ? "to try again" : "to the boss list");
        break;
      }
      case VrPauseAction::GameOverYes:
      case VrPauseAction::GameOverNo:
        // The game over's answer: given to the game as its own over the next frames (vrGameOver, at the input)
        if (vrGameOver.Page && (vrGameOver.Step == 4U || vrGameOver.Step == 10U)) {
          vrGameOver.Answer = pauseAction == VrPauseAction::GameOverYes ? 0 : 1;
          vrGameOver.AnsweredStep = vrGameOver.Step;
          vrGameOver.AnswerFrames = 0, vrGameOver.Tries = 0;
          if (vrGameOver.Step == 4U) vrGameOver.SaveChosen = vrGameOver.Answer == 0;
          if (vrGameOver.Step == 10U && vrGameOver.Answer == 1) {
            (void)process.Memory().Read32(0x005043E0U, &vrGameOver.QuitGame);
            vrGameOver.QuitAt = std::chrono::steady_clock::now();
            HoldVrCurtain(true);
            Fast::Vr::SetCurtain(true, VrPlayEndFade());
            VrDumpEvent("quit");
            std::fprintf(stderr, "TRIAEVUM_VR game over: back to the title - the view fades to black (%.1f s)\n", VrPlayEndFade());
          }
        }
        break;
      case VrPauseAction::None: break;
      }
      // A settings request from the pause panel stays on its own page.
      bool toggle = menuState.Toggle;
      if (toggle && VrPauseSaving()) RefuseVrPauseClose("settings"), toggle = false;
      if (toggle && VrPauseOpen() && VrPauseMode() == VrPanelMode::Pause) {
        if (VrPauseSettingsShown()) CloseVrPause();
        else ShowVrPauseSettings();
        if (VrPauseSettingsShown() || !VrPauseOpen()) toggle = false;
      }
      if (toggle && VrPauseMode() != VrPanelMode::GameOver) CloseVrPause();
      const auto picture = std::make_tuple(menuState.PictureX, menuState.PictureY, menuState.PictureWidth,
                                           menuState.PictureHeight);
      menuState = {};
      menuState.Toggle = toggle;
      std::tie(menuState.PictureX, menuState.PictureY, menuState.PictureWidth, menuState.PictureHeight) = picture;
    }
    // The VR file select's panel: the menu input, on the cinema's picture (as the pause panel's there)
    if (VrFileSelectShown() && !VrPauseOpen()) {
      auto &menuState = nativeControlPollingState.Menu;
      const float pictureWidth = static_cast<float>(std::max(1U, menuState.PictureWidth));
      const float pictureHeight = static_cast<float>(std::max(1U, menuState.PictureHeight));
      const float canvasWidth =
          240.0F * static_cast<float>(std::max(1U, uiRegion.Width)) / static_cast<float>(std::max(1U, uiRegion.Height));
      VrPauseInput fileInput;
      fileInput.PointerPresent = menuState.PointerPresent;
      fileInput.PointerHand = vrControlState.MenuHoverHand;
      fileInput.X = (menuState.PointerX - static_cast<float>(menuState.PictureX)) / pictureWidth * canvasWidth;
      fileInput.Y = (menuState.PointerY - static_cast<float>(menuState.PictureY)) / pictureHeight * 240.0F;
      fileInput.Pressed = menuState.PointerPressed || menuState.Confirm;
      fileInput.Back = menuState.Back;
      UpdateVrFileSelectPanel(fileInput, canvasWidth);
      if (TakeVrFileSelectQuit() && !VrFileSelectWriting()) menuQuitRequested = true;
      // Never open settings during a copy or erase.
      const bool toggle = menuState.Toggle && !menuQuitRequested && !VrFileSelectWriting();
      const auto picture = std::make_tuple(menuState.PictureX, menuState.PictureY, menuState.PictureWidth,
                                           menuState.PictureHeight);
      menuState = {};
      menuState.Toggle = toggle;
      std::tie(menuState.PictureX, menuState.PictureY, menuState.PictureWidth, menuState.PictureHeight) = picture;
    }
    // File Select uses the pause panel's Settings page on its own.
    if (Fast::Vr::Active() && VrFileSelectOwnsOptions() && !VrPauseOpen() && !inGameMenu.IsOpen()) {
      auto &menuState = nativeControlPollingState.Menu;
      const bool wanted = TakeVrFileSelectOptions() || menuState.Toggle;
      menuState.Toggle = false;
      if (wanted && !VrFileSelectWriting()) (void)OpenVrOptionsPanel();
    }
    // Its sounds, the 3DS pause's own: while the game is held (its audio does not run then) the host
    // plays the copy decoded from the game's sound archive through the same player and gain, as the
    // menu's preview tone; while it runs (closing, a save's frames) the game's own call plays it,
    // Audio_PlaySoundGeneral 0x37547C(id, null, 4, &1.0f, [&1.0f, &0]) as the pause's calls
    // The song demo (Quest Status) is a voice of its own: while it sounds, it and the panel's sounds are mixed here
    // a twelfth of a second ahead of the output, a sound starting in that mix at once - so the demo never cuts a
    // menu sound off or holds it up behind itself (queued whole, a sound waits for what is queued before it)
    struct PanelVoice {
      const std::vector<int16_t> *Pcm;
      size_t At;
      bool Demo;
    };
    static std::vector<PanelVoice> panelVoices;
    static uint64_t panelDemoSerial = 0;
    const bool panelAudio = !launch.DisableAudio && audioPlayer != nullptr && audioPlayer->IsInitialized();
    // The panel up now (it may have opened in this frame, after the hold was decided): the game's sound runs on under
    // it, so the panel's sounds are mixed into it
    const bool panelOverGameSound = panelAudio && HeldGameSoundEnabled() && VrPauseHoldsGame() && !Fast::Vr::HeadsetUnfocused() &&
                                    !vrQuitFade.has_value();
    if (panelAudio && VrPauseHoldsGame()) {
      uint64_t serial = 0;
      const auto *demo = VrPauseSongDemoPcm(static_cast<uint32_t>(audioPlayer->GetSampleRate()), &serial);
      if (serial != panelDemoSerial) {   // A demo begun or stopped: the old one's voice goes at once
        panelDemoSerial = serial;
        auto dropped = std::erase_if(panelVoices, [](const PanelVoice &voice) { return voice.Demo; });
        dropped += std::erase_if(vrHostVoices, [](const HostVoice &voice) { return voice.Demo; });
        if (demo != nullptr && !demo->empty()) {
          if (panelOverGameSound) {   // Over the game's running sound
            HostVoice voice;
            voice.Pcm = demo, voice.Demo = true;
            vrHostVoices.push_back(std::move(voice));
          } else {
            panelVoices.push_back({demo, 0U, true});
          }
        }
        if (std::getenv("TRIAEVUM_VR_PANEL_SOUND_TRACE") != nullptr)
          std::fprintf(stderr, "TRIAEVUM_VR pause panel: song demo voice %s%s\n", dropped != 0 ? "dropped" : "none before",
                       demo != nullptr && !demo->empty() ? ", new demo voice started" : "");
      }
    } else {
      panelVoices.clear();
    }
    // Tests: TRIAEVUM_VR_PANEL_SOUND_TRACE=1 logs each panel sound the host plays while it holds the game
    static const bool panelSoundTrace = [] {
      const char *value = std::getenv("TRIAEVUM_VR_PANEL_SOUND_TRACE");
      return value != nullptr && *value != '\0' && *value != '0';
    }();
    // The game's sound out as a hold begins (before the panel's own sounds of the frame are queued) and in as it ends.
    // With the game's sound running on under the host's menus (HeldGameSoundEnabled) only a quit's fade takes it out: the
    // panel's hold and a save's frames under it keep it (a save's frames with their effects muted: UpdateVrSound)
    if (Fast::Vr::Active() && Fast::Vr::SmoothTransitions() && panelAudio) {
      static bool soundHeld = false;
      const bool held = vrQuitFade.has_value() || (!HeldGameSoundEnabled() && (VrPauseHoldsGame() || vrVisualHold));
      if (held && !soundHeld) FadeOutVrGameAudio(*audioPlayer);
      else if (!held && soundHeld) FadeInVrGameAudio(audioPlayer->GetSampleRate());
      soundHeld = held;
    }
    for (const auto sound : TakeVrPauseSounds()) {
      const uint32_t id = VrPauseSoundId(sound);
      if (VrPauseHoldsGame()) {
        if (!panelAudio) continue;
        const auto rate = audioPlayer->GetSampleRate();
        const auto *pcm = VrPauseSoundForOutput(id, static_cast<uint32_t>(rate));
        if (pcm == nullptr || pcm->empty()) continue;
        if (panelOverGameSound) {
          // Mixed into the game's running sound; a cursor's blip replaces one still sounding (no pile of them)
          if (sound == VrPauseSound::Cursor) std::erase_if(vrHostVoices, [](const HostVoice &voice) { return voice.Cursor; });
          HostVoice voice;
          voice.Pcm = pcm, voice.Cursor = sound == VrPauseSound::Cursor;
          vrHostVoices.push_back(std::move(voice));
          if (panelSoundTrace) std::fprintf(stderr, "TRIAEVUM_VR pause panel: sound %08X mixed into the game's sound\n", id);
          continue;
        }
        if (panelSoundTrace)
          std::fprintf(stderr, "TRIAEVUM_VR pause panel: sound %08X played%s\n", id,
                       std::any_of(panelVoices.begin(), panelVoices.end(), [](const PanelVoice &voice) { return voice.Demo; })
                           ? " (mixed with the song demo)"
                           : "");
        if (!panelVoices.empty()) {   // Mixed with the demo
          panelVoices.push_back({pcm, 0U, false});
          continue;
        }
        // A cursor's blip not queued behind another sound still playing: no pile of them
        if (sound == VrPauseSound::Cursor && VrAudio3dBuffered(*audioPlayer) > rate / 20) continue;
        VrAudio3dPlay(*audioPlayer, reinterpret_cast<const uint8_t *>(pcm->data()), pcm->size() * sizeof(int16_t));
      } else {
        auto soundState = process.PrimaryThreadState();
        soundState.r[13] = (soundState.r[13] - 64U) & ~7U;
        (void)process.Memory().Write32(soundState.r[13], 0x0054AC20U);
        (void)process.Memory().Write32(soundState.r[13] + 4U, 0x0054AC24U);
        soundState.r[0] = id, soundState.r[1] = 0U, soundState.r[2] = 4U, soundState.r[3] = 0x0054AC20U;
        std::string soundError;
        if (!process.InvokeFunctionWithState(0x0037547CU, soundState, 0x60000000U, &soundError))
          std::fprintf(stderr, "TRIAEVUM_VR pause panel: sound %08X failed: %s\n", id, soundError.c_str());
      }
    }
    if (!panelVoices.empty() && panelAudio) {
      const int32_t rate = audioPlayer->GetSampleRate();
      const int32_t frames = std::min(rate / 12 - VrAudio3dBuffered(*audioPlayer), rate / 10);
      if (frames > 0) {
        static std::vector<int32_t> sum;
        static std::vector<int16_t> mixed;
        sum.assign(static_cast<size_t>(frames) * 2U, 0);
        for (auto &voice : panelVoices) {
          const size_t count = std::min(sum.size(), voice.Pcm->size() - std::min(voice.At, voice.Pcm->size()));
          for (size_t index = 0; index < count; ++index) sum[index] += (*voice.Pcm)[voice.At + index];
          voice.At += count;
        }
        mixed.resize(sum.size());
        for (size_t index = 0; index < sum.size(); ++index) mixed[index] = static_cast<int16_t>(std::clamp(sum[index], -32768, 32767));
        VrAudio3dPlay(*audioPlayer, reinterpret_cast<const uint8_t *>(mixed.data()), mixed.size() * sizeof(int16_t));
        std::erase_if(panelVoices, [](const PanelVoice &voice) { return voice.At >= voice.Pcm->size(); });
      }
    }
  }
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
  // A dev lab "menu" command replaces the host controls with its presses.
  {
    auto menuInput = devLabMenuDriving ? devLabMenuInput : nativeControlPollingState.Menu;
    ApplyScriptedMenuStep(menuInput);
    inGameMenu.Update(menuInput, imGuiOwnsInput, presentationElapsedSeconds);
  }
  // The lab's wheel is a delta for one menu update; the lab command advances
  // per guest refresh, this update per presented frame.
  devLabMenuInput.PointerWheel = 0.0F;
#else
  {
    auto menuInput = nativeControlPollingState.Menu;
    ApplyScriptedMenuStep(menuInput);
    inGameMenu.Update(menuInput, imGuiOwnsInput, presentationElapsedSeconds);
  }
#endif
  if (nativeControlPollingState.ScriptedMenu.PressesApplied != 0U && inGameMenu.IsOpen()) ++nativeControlPollingState.ScriptedMenu.OpenFrames;
  // The first-play help card, once per installation, when the game is first
  // shown (after the preparation screen) and no other host surface is up.
  if (!helpCardConsidered && (!helpCardEligible || (preparationScreen.Done() && !imGuiOwnsInput &&
                                                    !inGameMenu.IsOpen()))) {
    helpCardConsidered = true;
    if (helpCardEligible) inGameMenu.ShowFirstPlayHelpCard();
  }
  // In VR settings are reached through Pause or File Select. Leave both sticks for gameplay.
  if (!Fast::Vr::Requested() && nativeControlPollingState.SettingsToggleRequested && f1Window != nullptr) {
    f1Window->ToggleVisibility();
  }
  if (menuQuitRequested) {
    // The menu's Quit game: what the host owners still hold is written (a
    // graphics change F1 deferred, the window's own configuration), then the
    // normal exit path runs, which also clears the launch marker.
    Fast::Extension::GraphicsSettingsRuntime::Instance().SavePending();
    if (auto *context = Ship::Context::GetRawInstance(); context != nullptr && context->GetConfig() != nullptr)
      (void)context->GetConfig()->Save();
    std::fprintf(stderr, "TRIAEVUM_MENU_QUIT host settings flushed; closing the window\n");
    window.Close();
    return false;
  }
  // The shader screen (oot3d_native_preparation_screen.h) in a headset: the notice and its bar and nothing else,
  // and play begins once every pipeline is built. The game is held (guestHeld, above) from the end
  // of its first frames; the headset shows no picture of it (Fast::Vr::SetPreparationCover), its sound is muted
  // and it is given no input at all. The game's own soft reset (L + R + START) is not usable for a game run on
  // beneath the screen: at the title it is only START, which brings up the mode select.
  {
    using Phase = Oot3dNativeGame::NativePreparationScreen::Phase;
    static bool covered = false;
    static std::optional<Ship::AudioOutputSettings> audioBefore;
    // Tests: TRIAEVUM_VR_TEST_SHADER_SCREEN_SECONDS=<s> keeps the shaders' wait up at least that long
    static const double shadersAtLeast = [] {
      const char *value = std::getenv("TRIAEVUM_VR_TEST_SHADER_SCREEN_SECONDS");
      return value != nullptr ? std::max(0.0, std::atof(value)) : 0.0;
    }();
    preparationScreen.SetShadersAtLeast(shadersAtLeast);
    const Phase phase = preparationScreen.CurrentPhase();
    // From the start: the programs' wait too (a cold renderer cache) shows the screen, not the headset's black
    const bool cover = Fast::Vr::Requested() && phase != Phase::Done;
    // Each step of the preparation in the log, and its progress every few seconds while the game is held for the
    // shaders: one log tells where a start that shows nothing for long has got to
    static Phase phaseLogged = Phase::Programs;
    static auto phaseSince = std::chrono::steady_clock::now();
    static auto progressTold = phaseSince;
    const auto phaseNow = std::chrono::steady_clock::now();
    const auto phaseName = [](Phase value) {
      return value == Phase::Programs ? "programs" : value == Phase::FirstFrames ? "first_frames"
                                                   : value == Phase::Shaders     ? "shaders" : "done";
    };
    if (phase != phaseLogged || (phase == Phase::Shaders && phaseNow - progressTold >= std::chrono::seconds(5))) {
      // (this frame's preparationStatus is read later, as the renderer frame begins)
      const auto status = programPreparation != nullptr ? programPreparation->PreparationStatus()
                                                        : Fast::Renderer3ds::PicaPreparationStatus{};
      std::fprintf(stderr,
                   "TRIAEVUM_PREPARATION_PHASE %s %s (%s %.1f s): shaders=%zu/%zu compiled=%zu busy=%u started=%u "
                   "first_start=%u foveation=%u guest_frames=%u cover=%u\n",
                   phase != phaseLogged ? "now" : "still", phaseName(phase),
                   phase != phaseLogged ? "the step before took" : "for",
                   std::chrono::duration<double>(phaseNow - phaseSince).count(), status.PipelinesDone,
                   status.PipelinesTotal, status.PipelinesCompiled,
                   status.PipelinesBusy ? 1U : 0U, status.PipelinesStarted ? 1U : 0U,
                   status.PipelinesFirstStart ? 1U : 0U,
                   Fast::Renderer3ds::PicaVrs::Foveation() ? 1U : 0U, preparationScreen.FirstFrames(), cover ? 1U : 0U);
      if (phase != phaseLogged) phaseSince = phaseNow;
      phaseLogged = phase;
      progressTold = phaseNow;
    }
    const auto audioPolicy = audio != nullptr ? audio->GetOutputPolicy() : nullptr;
    if (cover && !covered && audioPolicy != nullptr) {
      audioBefore = audioPolicy->Settings();
      auto muted = *audioBefore;
      muted.Muted = true;
      audioPolicy->Preview(muted);
    } else if (!cover && covered && audioPolicy != nullptr && audioBefore.has_value()) {
      audioPolicy->Preview(*audioBefore);
      audioBefore.reset();
    }
    covered = cover;
    Fast::Vr::SetPreparationCover(cover);
    // (VR: and none while a save's frames run under the panel, a quit fades, or the game over's page is up - its answers
    // are the panel's)
    if (cover || vrVisualHold || vrQuitFade.has_value() || vrGameOver.Page) {
      physicalInputFrame.Hid.Buttons = 0U;
      physicalInputFrame.Hid.CirclePadX = physicalInputFrame.Hid.CirclePadY = 0;
      physicalInputFrame.Hid.TouchPressed = false;
    }
    // The game over's answer chosen on the panel, given as the game's own: its cursor put on it, A held 6 frames (two of
    // the game's); again (at most 3 times) if the game has not taken it half a second on
    auto &drive = vrGameOver;
    if (drive.Page && drive.Answer >= 0) {
      auto &memory = process.Memory();
      // Taken: the page's press point set (+0x18, 0x7FFF while none: the answer's button, its countdown running), or the step on
      uint32_t pressX = 0x7FFFU;
      (void)memory.Read32(drive.Controller + 0x18U, &pressX);
      if ((drive.Step != drive.AnsweredStep || pressX != 0x7FFFU) && drive.AnswerFrames > 0) {
        std::fprintf(stderr, "TRIAEVUM_VR game over: answer %d taken (step %u -> %u, press at %u)\n", drive.Answer,
                     unsigned(drive.AnsweredStep), unsigned(drive.Step), pressX);
        drive.Answer = -1;
      } else {
        if (drive.AnswerFrames < 6) {
          (void)memory.Write32(drive.Controller + 0x10U, static_cast<uint32_t>(drive.Answer));
          ThreeDsRecomp::Input::SetButtonHeld(physicalInputFrame, ThreeDsRecomp::Input::Button::A, true);
        }
        if (++drive.AnswerFrames >= 45) {
          drive.AnswerFrames = 0;
          if (++drive.Tries >= 3) {
            std::fprintf(stderr, "TRIAEVUM_VR game over: answer %d not taken at step %u - asked again\n", drive.Answer,
                         unsigned(drive.Step));
            drive.Answer = -1;
            drive.AnsweredStep = 0U;
          }
        }
      }
    }
    // The VR file select's input to the game: only its driver's while the panel is up
    DriveVrFileSelect(physicalInputFrame, process.Memory());
  }
  if (physicalInputFrame.Exit || devLabQuit) {
    window.Close();
    return false;
  }
  inputLatencyTrace.ObserveInput(presentationFrameCount, inputPumpTime,
                                 std::chrono::steady_clock::now(),
                                 visualInterpolationAlpha);
  if (!inputTimeline.Enabled()) {
    const uint32_t start = Oot3dNativeGame::NativeA32HidButtonMask(
        Oot3dNativeGame::NativeA32HidButton::Start);
    const bool physicalStartHeld =
        (physicalInputFrame.Hid.Buttons & start) != 0U;
    Oot3dNativeGame::ObserveNativeA32PolledButton(
        physicalStartHeld, nativeCandidateDispatch.StartButtonLatch);
    Oot3dNativeGame::ReleaseTopScreenStartRoutingLatch(
        physicalStartHeld, nativeCandidateDispatch.TopScreenStartRouting);
  }
  Oot3dNativeGame::NativeA32InputFrame inputFrame;
  phaseTiming.InputPollSeconds += SecondsSince(inputPhaseStart);
  if (!lateInputSample && !beginGuestFrame(false)) return true;
  phaseTiming.FrameStartSeconds += SecondsSince(phaseStart);
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
  // The developer lab advances at guest refresh boundaries; while the menu
  // holds the game there are none, so it advances once per presented frame
  // (its menu presses, waits and captures keep working over the held game).
  if (guestHeld && devWarp != nullptr && devLab) UpdateDevLab(frameCount);
#endif
  // Held under a host menu: the game's sound for this host frame's time, its frames still held
  if (vrHeldGameSound) RunHeldGameSound(wallElapsedSeconds);
  uint32_t guestRefreshIterations =
      std::max<uint32_t>(1U, guestRefreshesDue);
  // VR: refreshes of a host frame that fell behind may wait for the next picture (VrRefreshBatch)
  static const bool vrBatchLimit = [] {
    const char *value = std::getenv("TRIAEVUM_VR_BATCH_LIMIT");
    return value == nullptr || value[0] != '0';
  }();
  const bool vrLimitsBatch = vrPresentationRate != 0U && vrBatchLimit && frameRatePolicyStorage.has_value();
  uint32_t vrRefreshesPutOff = 0U;
  vrRefreshBatch.Begin(vrHostFrameWaited > 0.002);
  for (uint32_t guestRefreshIndex = 0;
       guestRefreshIndex < guestRefreshIterations; ++guestRefreshIndex) {
    const bool advanceGuest = guestRefreshIndex < guestRefreshesDue &&
        !(freezeFrame != 0U && frameCount >= freezeFrame);
    bool presentHostFrame =
        guestRefreshIndex + 1U == guestRefreshIterations;
    if (advanceGuest) {
      if (!SampleGuestRefreshInput(
              guestRefreshIndex,
              nativeFrontendTouchEnabled,
              topScreenNativeGameMode,
              topScreenStartRoutingEligible,
              physicalInputFrame,
              inputFrame)) {
        break;
      }
      if (!UpdateGuestServicesForRefresh(topScreenStartRoutingEligible, inputFrame)) {
        break;
      }
      const auto refreshStarted = std::chrono::steady_clock::now();
      const uint64_t updatesBefore = vrLimitsBatch ? frameRatePolicyStorage->Stats().GameStateUpdatesObserved : 0U;
      RunGuestRefresh();
      if (vrLimitsBatch) {
        vrRefreshBatch.Ran(SecondsSince(refreshStarted),
                           frameRatePolicyStorage->Stats().GameStateUpdatesObserved != updatesBefore);
        const uint32_t left = guestRefreshIterations - guestRefreshIndex - 1U;
        if (left != 0U && vrRefreshBatch.StopHere(left + presentationStep.DeferredGuestRefreshes,
                                                  1.0 / static_cast<double>(vrPresentationRate))) {
          presentationScheduler.ReturnRefreshes(left);
          vrRefreshesPutOff = left;
          guestRefreshIterations -= left;
          presentHostFrame = true;
        }
      }
      // VR: the refresh a new top-screen frame completed in (its display transfer is the one the screen
      // shows now): the game time of that frame for the interpolation samples (VrSampleClock)
      if (vrPresentationRate != 0U) {
        if (const auto top = hostServicesStorage->TopFramebuffer(); top.has_value()) {
          auto shown = displayTransfersByOutput.find(top->AddressLeft);
          if (shown == displayTransfersByOutput.end() && top->AddressRight != top->AddressLeft)
            shown = displayTransfersByOutput.find(top->AddressRight);
          if (shown != displayTransfersByOutput.end() && shown->second.CompletionId != vrTopCompletionSeen) {
            vrTopCompletionSeen = shown->second.CompletionId;
            vrFrameRefresh = frameCount + 1U;
          }
        }
      }
    }
    if (presentHostFrame) {
      PresentVisualFrame(presentationElapsedSeconds, visualInterpolationAlpha);
    }
    frameCount += advanceGuest ? 1U : 0U;
  }

  if (launch.ExtendedDiagnostics) {
    inputConsumerDiagnostics.Observe(process.Memory(), frameCount);
  }

  // The touch overlay's controls, drawn by the game over the whole window
  // (the overlay may place them beside the picture) with the HUD's content
  // for its buttons and cross.
  Oot3dNativeGame::TopScreenTouchControlsPresentation touchControls;
#if defined(__APPLE__)
  const oot3d::ui::N64UiOutputRegion windowRegion{0U, 0U, width, height};
#else
  const oot3d::ui::N64UiOutputRegion windowRegion =
      vrHudPanel ? uiRegion
                 : oot3d::ui::N64UiOutputRegion{0U, 0U, std::max<uint32_t>(1, window.GetWidth()),
                                                std::max<uint32_t>(1, window.GetHeight())};
#endif
  const float touchCanvasWidth =
      240.0F * static_cast<float>(windowRegion.Width) / static_cast<float>(windowRegion.Height);
  const auto touchAnchors = ThreeDsRecomp::Input::OverlayTouchAnchors().Snapshot();
  const bool drawsTouchControls = launch.UiProfile == Oot3dNativeGame::Oot3dUiProfile::TopScreen &&
                                  activeTopScreenConfig.TouchLayout &&
                                  ThreeDsRecomp::Input::AnyTouchAnchored(touchAnchors);
  bool horseStamina = false;
  for (std::size_t subsystemIndex = 0;
       subsystemIndex < oot3d::ui::kUiSubsystemCount; ++subsystemIndex) {
    const auto subsystem =
        static_cast<oot3d::ui::UiSubsystem>(subsystemIndex);
    const bool topScreenProfile =
        launch.UiProfile == Oot3dNativeGame::Oot3dUiProfile::TopScreen;
    if (topScreenProfile &&
        subsystem != oot3d::ui::UiSubsystem::GameplayHud &&
        subsystem != oot3d::ui::UiSubsystem::TouchControls) {
      continue;
    }
    const bool topScreenPresentation = topScreenProfile;
    if (!topScreenPresentation && !uiLifecycleBridge.Runtime()
                                       .PlanFrame(subsystem)
                                       .run_host_presentation) {
      continue;
    }
    auto primitives =
        topScreenPresentation
            ? uiLifecycleBridge.BuildTopScreenPresentation(subsystem)
            : uiLifecycleBridge.BuildShadowPresentation(subsystem);
    if (topScreenPresentation &&
        subsystem == oot3d::ui::UiSubsystem::GameplayHud) {
      Oot3dNativeGame::AppendTopScreenFreeCameraOptionPresentation(
          nativeCandidateDispatch.TopScreenCamera.Camera, primitives);
      AppendTopScreenDpadPickerHoldRings(uiLifecycleBridge, primitives);
      touchControls = Oot3dNativeGame::ExtractTopScreenTouchControls(primitives, activeTopScreenConfig,
                                                                     touchAnchors, touchCanvasWidth);
      // The HUD's button labels as the glyphs of the bound inputs, in the
      // prompts of the device in use (labels the touch controls took are
      // gone already). Off (Original) or with touch, the HUD is untouched.
      if (controlConfigRuntime) {
        const auto prompts = controlConfigRuntime->ActivePromptSet();
        if (Oot3dNativeGame::TopScreenHudButtonGlyphsActive(activeTopScreenConfig.HudButtonLabels, prompts)) {
          // Native letters (the A ring's, the Items page's slot labels) are
          // covered where the presented native frame drew them: the record
          // read when that frame's draws were submitted, not the latest
          // guest state, which the presented frame lags.
          static const std::vector<Oot3dNativeGame::TopScreenHudLabelSlot> kNoLabels;
          const auto &presented = presentedNativeLabels;
          const bool hudComposed = uiLifecycleBridge.TopScreenComposedActionLetter().has_value();
          const auto canvas = Oot3d::Renderer::FitUiPresentationViewport(
              std::max<uint32_t>(1U, uiRegion.Width), std::max<uint32_t>(1U, uiRegion.Height), 400.0F, 240.0F);
          (void)Oot3dNativeGame::ApplyTopScreenHudButtonGlyphs(
              primitives,
              presented && hudComposed ? presented->ActionLetter
                                       : std::optional<Oot3dNativeGame::TopScreenHudLabelSlot>{},
              Oot3dNativeGame::ResolveTopScreenHudButtonGlyphs(prompts, controlConfigRuntime->Snapshot().Config),
              static_cast<float>(std::max<uint32_t>(1U, canvas.Height)) / 240.0F,
              presented ? presented->ItemsLabels : kNoLabels);
        }
      }
    }
    if (topScreenPresentation && subsystem == oot3d::ui::UiSubsystem::TouchControls) {
      ocarinaText.Append(primitives);
      // The ocarina's notes as the glyphs of the bound inputs: the song box's
      // notes in place, the native message staff's notes covered (read only).
      // Off (Original) or with touch, nothing is read and nothing changes.
      // In VR the notes are always the Quest controller's (below): the PC's own prompts (a pad's, the
      // keyboard's blank discs) are not what plays them there.
      if (controlConfigRuntime) {
        const auto prompts = controlConfigRuntime->ActivePromptSet();
        if (!Fast::Vr::Running() &&
            Oot3dNativeGame::TopScreenHudButtonGlyphsActive(activeTopScreenConfig.HudButtonLabels, prompts)) {
          // The staff notes of the presented native frame (see the HUD's).
          static const std::vector<Oot3dNativeGame::TopScreenHudLabelSlot> kNoNotes;
          const auto &staffNotes = presentedNativeLabels ? presentedNativeLabels->StaffNotes : kNoNotes;
          const auto canvas = Oot3d::Renderer::FitUiPresentationViewport(
              std::max<uint32_t>(1U, uiRegion.Width), std::max<uint32_t>(1U, uiRegion.Height), 400.0F, 240.0F);
          (void)Oot3dNativeGame::ApplyTopScreenHudButtonGlyphs(
              primitives, std::nullopt,
              Oot3dNativeGame::ResolveTopScreenHudButtonGlyphs(prompts, controlConfigRuntime->Snapshot().Config),
              static_cast<float>(std::max<uint32_t>(1U, canvas.Height)) / 240.0F, staffNotes);
        } else if (Fast::Vr::Running()) {
          // VR: the Ocarina's notes as the Quest controller plays them (the right stick for the four
          // C notes, A for the A note): a stick pushed that way,
          // the A button; the song box's notes in place, the staff's drawn over them. Only the notes:
          // every other label stays the game's.
          using Oot3dNativeGame::TopScreenHudButton;
          using Oot3dNativeGame::Menu::ButtonGlyph;
          using Oot3dNativeGame::Menu::ButtonGlyphIcon;
          Oot3dNativeGame::TopScreenHudButtonGlyphs glyphs{};
          glyphs[static_cast<std::size_t>(TopScreenHudButton::L)] = ButtonGlyph::Symbol(ButtonGlyphIcon::VrButtonA);
          glyphs[static_cast<std::size_t>(TopScreenHudButton::R)] = ButtonGlyph::Symbol(ButtonGlyphIcon::VrStickDown);
          glyphs[static_cast<std::size_t>(TopScreenHudButton::Y)] = ButtonGlyph::Symbol(ButtonGlyphIcon::VrStickRight);
          glyphs[static_cast<std::size_t>(TopScreenHudButton::X)] = ButtonGlyph::Symbol(ButtonGlyphIcon::VrStickLeft);
          glyphs[static_cast<std::size_t>(TopScreenHudButton::A)] = ButtonGlyph::Symbol(ButtonGlyphIcon::VrStickUp);
          static const std::vector<Oot3dNativeGame::TopScreenHudLabelSlot> kNoNotes;
          // The staff's own are the controller's already where the game's sheet is painted with them.
          const auto &nativeStaff = presentedNativeLabels && !Oot3dNativeGame::VrStaffNotesPainted()
                                        ? presentedNativeLabels->StaffNotes : kNoNotes;
          const auto canvas = Oot3d::Renderer::FitUiPresentationViewport(
              std::max<uint32_t>(1U, uiRegion.Width), std::max<uint32_t>(1U, uiRegion.Height), 400.0F, 240.0F);
          const float pixels = static_cast<float>(std::max<uint32_t>(1U, canvas.Height)) / 240.0F;
          // The staff's notes are read where the game puts them on its own 400 x 240 screen, but in VR
          // the game's UI (the text box with its staff) is drawn into a picture of the eye's shape that
          // the HUD panel shows fitted (Fast::Vr::HudCanvas) - its 5:3 screen across that picture's
          // width, about 0.57 of this canvas round the middle. Drawn at the read places, the glyphs
          // would be 1.75 times too large and below the box: they take the same mapping.
          // Until the HUD has been shown once the mapping is unknown: the game's own notes show.
          // On the flat cinema's screen there is no panel: the game's UI is in the picture itself, which this
          // canvas covers (uiRegion), so the notes are where they were read.
          std::vector<Oot3dNativeGame::TopScreenHudLabelSlot> staffNotes;
          static const bool trace = std::getenv("TRIAEVUM_VR_STAFF_TRACE") != nullptr;
          float hud[4];
          if (!nativeStaff.empty() && !vrHudPanel) {
            staffNotes = nativeStaff;
            if (trace)
              std::fprintf(stderr, "TRIAEVUM_VR staff: %zu notes on the cinema's screen, first %.1f %.1f\n",
                           staffNotes.size(), staffNotes.front().CenterX, staffNotes.front().CenterY);
          } else if (!nativeStaff.empty() && Fast::Vr::HudCanvas(hud)) {
            const float panelWidth = static_cast<float>(std::max<uint32_t>(1U, uiRegion.Width));
            const float panelHeight = static_cast<float>(std::max<uint32_t>(1U, uiRegion.Height));
            const float pictureWidth = hud[2] * panelWidth, pictureHeight = hud[3] * panelHeight;
            const float native = std::min(pictureWidth / 400.0F, pictureHeight / 240.0F);
            const float nativeX = hud[0] * panelWidth + 0.5F * (pictureWidth - 400.0F * native);
            const float nativeY = hud[1] * panelHeight + 0.5F * (pictureHeight - 240.0F * native);
            const float host = std::min(panelWidth / 400.0F, panelHeight / 240.0F);
            const float hostX = 0.5F * (panelWidth - 400.0F * host), hostY = 0.5F * (panelHeight - 240.0F * host);
            staffNotes.reserve(nativeStaff.size());
            for (auto slot : nativeStaff) {
              slot.CenterX = (nativeX + slot.CenterX * native - hostX) / host;
              slot.CenterY = (nativeY + slot.CenterY * native - hostY) / host;
              slot.Height *= native / host;
              staffNotes.push_back(slot);
            }
            if (trace)
              std::fprintf(stderr, "TRIAEVUM_VR staff: %zu notes, the game's UI at %.4f of the HUD canvas, "
                           "first %.1f %.1f -> %.1f %.1f\n", staffNotes.size(), native / host,
                           nativeStaff.front().CenterX, nativeStaff.front().CenterY, staffNotes.front().CenterX,
                           staffNotes.front().CenterY);
          }
          (void)Oot3dNativeGame::ReplaceTopScreenHudButtonLabels(
              primitives, std::nullopt,
              [&](const Oot3dNativeGame::TopScreenHudLabelSlot &slot, std::vector<oot3d::ui::UiPrimitive> &output) {
                const auto index = static_cast<std::size_t>(slot.Button);
                if (!Oot3dNativeGame::TopScreenOcarinaNoteSlot(slot) || index >= glyphs.size() || !glyphs[index])
                  return false;
                // The Quest 3 controller's pale shell for the ring and the marks; its cap black
                Oot3dNativeGame::Menu::ButtonGlyphColors colors;
                colors.Body = {0.86F, 0.87F, 0.89F, 1.0F};
                // A little larger than the 3DS's disc it covers
                const float height = slot.Height * 1.12F;
                Oot3dNativeGame::Menu::AppendButtonGlyph(output, *glyphs[index], slot.CenterX, slot.CenterY, height,
                                                          slot.Color.alpha, slot.Layer,
                                                          Oot3dNativeGame::Menu::ButtonGlyphCellForPixels(height * pixels),
                                                          colors);
                return true;
              },
              staffNotes);
        }
      }
    }
    if (topScreenPresentation) {
      lastTopScreenPrimitivesBySubsystem[subsystemIndex] = primitives;
      // TRIAEVUM_VR_HUD_TRACE=<seconds>: the HUD's primitives (role, texture, where) once, after that long
      static const double hudTraceAfter = [] {
        const char *text = std::getenv("TRIAEVUM_VR_HUD_TRACE");
        return text != nullptr ? std::atof(text) : -1.0;
      }();
      static const auto hudTraceStart = std::chrono::steady_clock::now();
      static bool hudTraced[16] = {};
      if (hudTraceAfter >= 0.0 && subsystemIndex < 16U && !hudTraced[subsystemIndex] && !primitives.empty() &&
          std::chrono::duration<double>(std::chrono::steady_clock::now() - hudTraceStart).count() > hudTraceAfter) {
        hudTraced[subsystemIndex] = true;
        for (const auto &primitive : primitives)
          std::fprintf(stderr, "TRIAEVUM_VR hud %u: owner %08X role %d texture '%s' at %.1f %.1f size %.1f %.1f layer %u\n",
                       static_cast<unsigned>(subsystemIndex), primitive.owner_address, static_cast<int>(primitive.role),
                       primitive.texture.semantic_name.c_str(), primitive.destination.x, primitive.destination.y,
                       primitive.destination.width, primitive.destination.height, primitive.layer);
      }
    }
    // Tag the picture, not the current head pose. Spent carrots still have native art.
    if (vrHudPanel && subsystem == oot3d::ui::UiSubsystem::GameplayHud && VrRiding()) {
      horseStamina = std::any_of(primitives.begin(), primitives.end(), [](const auto &p) {
        return p.role == oot3d::ui::UiPrimitiveRole::HorseStamina && p.visible;
      });
    }
    // In VR the gameplay HUD is not drawn ahead (the wrist display has it) but its timers and the
    // horse's carrots (the item wheel still reads its icons above)
    if (subsystem == oot3d::ui::UiSubsystem::GameplayHud && Fast::Vr::Running()) {
      using oot3d::ui::UiPrimitiveRole;
      std::erase_if(primitives, [](const oot3d::ui::UiPrimitive &primitive) {
        return primitive.role != UiPrimitiveRole::Timer && primitive.role != UiPrimitiveRole::MinigameScore &&
               primitive.role != UiPrimitiveRole::HorseStamina;
      });
    }
    // Also the touch layer's HUD (the A ring, the touch buttons): its Ocarina text stays
    if (subsystem == oot3d::ui::UiSubsystem::TouchControls && Fast::Vr::Running()) {
      using oot3d::ui::UiPrimitiveRole;
      std::erase_if(primitives, [](const oot3d::ui::UiPrimitive &primitive) {
        // The Ocarina staff's note glyphs stay: drawn as touch controls, they are not the HUD's
        if (primitive.texture.semantic_name.starts_with(Oot3dNativeGame::Menu::kButtonGlyphTexturePrefix)) return false;
        switch (primitive.role) {
        case UiPrimitiveRole::Heart: case UiPrimitiveRole::MagicFrame: case UiPrimitiveRole::MagicFill:
        case UiPrimitiveRole::RupeeIcon: case UiPrimitiveRole::SmallKeyIcon: case UiPrimitiveRole::CounterDigit:
        case UiPrimitiveRole::ActionButton: case UiPrimitiveRole::AssignedItem: case UiPrimitiveRole::AmmoCounter:
        case UiPrimitiveRole::Minimap: case UiPrimitiveRole::TouchControl:
          return true;
        default:
          return false;
        }
      });
    }
    const auto canvasMode =
        topScreenPresentation
            ? oot3d::ui::N64UiCanvasMode::NativeTopScreen400x240
            : oot3d::ui::N64UiCanvasMode::Widescreen16x9;
    // Texture payloads are read from guest memory here; the renderer
    // only uploads them.
    auto preparedTextures = n64UiRenderer.PrepareTextures(primitives);
    renderStream.Submit([&, primitives = std::move(primitives), uiRegion,
                         canvasMode,
                         prepared = std::move(preparedTextures)]() mutable {
      if (rendererFrameSkipped) {
        n64UiRenderer.Stage(std::move(prepared));
        return;
      }
      if (!n64UiRenderer.Render(primitives, uiRegion, canvasMode,
                                std::move(prepared), &renderError)) {
        throw std::runtime_error("integrated N64 UI presentation failed: " +
                                 renderError);
      }
    });
  }
  // VR first person's item wheel: its picture in the HUD image's wheel square (the headset shows
  // it at the hand), the item icons from the pause screens' atlas
  const auto arrowPicker = VrArrowPicker();   // The bow's arrows by its hand: in the same square, never with a wheel
  if (vrHudPanel && (VrWheelShown() || arrowPicker)) {
    uint32_t wheelX = 0U, wheelY = 0U, wheelSide = 0U;
    if (Fast::Vr::HudWheelRegion(&wheelX, &wheelY, &wheelSide)) {
      const auto itemIcons = uiLifecycleBridge.NativePauseSharedTextureIdentity(oot3d::ui::UiPauseSharedTextureSlot::ItemIcons);
      auto wheelPrimitives = arrowPicker ? BuildVrArrowPicker(itemIcons, *arrowPicker)
                                         : BuildVrWheelPresentation(itemIcons, Fast::Vr::CurrentSettings().WheelOpacity);
      auto wheelTextures = n64UiRenderer.PrepareTextures(wheelPrimitives);
      const oot3d::ui::N64UiOutputRegion wheelRegion{wheelX, wheelY, wheelSide, wheelSide};
      renderStream.Submit([&, primitives = std::move(wheelPrimitives), wheelRegion,
                           prepared = std::move(wheelTextures)]() mutable {
        if (rendererFrameSkipped) {
          n64UiRenderer.Stage(std::move(prepared));
          return;
        }
        if (!n64UiRenderer.Render(primitives, wheelRegion, oot3d::ui::N64UiCanvasMode::RegionShape,
                                  std::move(prepared), &renderError))
          throw std::runtime_error("VR item wheel presentation failed: " + renderError);
      });
    }
  }
  // VR's wrist panel: the HUD's hearts, magic, keys and A with the Ocarina's button, in the HUD
  // image's wrist square (the headset shows it on the left wrist)
  if (vrHudPanel && Fast::Vr::Running()) {
    uint32_t wristX = 0U, wristY = 0U, wristSide = 0U;
    if (Fast::Vr::HudWristRegion(&wristX, &wristY, &wristSide)) {
      uint8_t ocarina = 0U;
      (void)process.Memory().Read8(0x00587958U + 0x8CU + 7U, &ocarina);   // The Ocarina's inventory slot
      if (ocarina != 0x07U && ocarina != 0x08U) ocarina = 0U;
      VrWristHudPlacement wristPlacement;
      wristPlacement.HudScale = activeTopScreenConfig.HudScale;
      wristPlacement.MarginX = static_cast<float>(activeTopScreenConfig.HudMarginX);
      wristPlacement.MarginY = static_cast<float>(activeTopScreenConfig.HudMarginY);
      const auto actionGroup = Oot3dNativeGame::ResolveTopScreenActionGroup(activeTopScreenConfig);
      wristPlacement.ActionX = actionGroup.X, wristPlacement.ActionY = actionGroup.Y;
      wristPlacement.Opacity = Fast::Vr::CurrentSettings().WristOpacity;
      auto wristPrimitives = BuildVrWristHudPresentation(
          lastTopScreenPrimitivesBySubsystem[static_cast<std::size_t>(oot3d::ui::UiSubsystem::GameplayHud)],
          uiLifecycleBridge.NativePauseSharedTextureIdentity(oot3d::ui::UiPauseSharedTextureSlot::ItemIcons), ocarina,
          wristPlacement);
      auto wristTextures = n64UiRenderer.PrepareTextures(wristPrimitives);
      const oot3d::ui::N64UiOutputRegion wristRegion{wristX, wristY, wristSide, wristSide};
      renderStream.Submit([&, primitives = std::move(wristPrimitives), wristRegion,
                           prepared = std::move(wristTextures)]() mutable {
        if (rendererFrameSkipped) {
          n64UiRenderer.Stage(std::move(prepared));
          return;
        }
        if (!n64UiRenderer.Render(primitives, wristRegion, oot3d::ui::N64UiCanvasMode::RegionShape,
                                  std::move(prepared), &renderError))
          throw std::runtime_error("VR wrist panel presentation failed: " + renderError);
      });
    }
  }
  // VR's item grid (START's Items page, in front): its picture in the HUD image's grid region,
  // drawn from the pause screens' item icons and digits
  if (vrHudPanel && VrWristGridOpen()) {
    uint32_t gridX = 0U, gridY = 0U, gridWidth = 0U, gridHeight = 0U;
    if (Fast::Vr::HudGridRegion(&gridX, &gridY, &gridWidth, &gridHeight)) {
      auto gridPrimitives = BuildVrWristGridPresentation(
          uiLifecycleBridge.NativePauseSharedTextureIdentity(oot3d::ui::UiPauseSharedTextureSlot::ItemIcons),
          uiLifecycleBridge.NativePauseSharedTextureIdentity(oot3d::ui::UiPauseSharedTextureSlot::NumberGlyphs));
      auto gridTextures = n64UiRenderer.PrepareTextures(gridPrimitives);
      const oot3d::ui::N64UiOutputRegion gridRegion{gridX, gridY, gridWidth, gridHeight};
      renderStream.Submit([&, primitives = std::move(gridPrimitives), gridRegion,
                           prepared = std::move(gridTextures)]() mutable {
        if (rendererFrameSkipped) {
          n64UiRenderer.Stage(std::move(prepared));
          return;
        }
        if (!n64UiRenderer.Render(primitives, gridRegion, oot3d::ui::N64UiCanvasMode::RegionShape,
                                  std::move(prepared), &renderError))
          throw std::runtime_error("VR wrist item grid presentation failed: " + renderError);
      });
    }
  }
  if (titleSession && titleSession->HasButtonOverlay()) {
    const auto canvas = Oot3d::Renderer::FitUiPresentationViewport(
        std::max<uint32_t>(1U, uiRegion.Width), std::max<uint32_t>(1U, uiRegion.Height), 1280.f / 3.f, 240.f);
    // The same presentation policy as native gameplay HUD spans. Do not
    // blanket-hide dialogue/menu labels or change their native execution.
    const bool gameplayHudVisible = !photoModeHudHidden &&
        (!nativeCandidateDispatch.TopScreenUiProfile || activeTopScreenConfig.RenderHud);
    auto primitives = titleSession->ButtonOverlay(float(canvas.Height) / 240.f, gameplayHudVisible);
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
    if(std::getenv("TRIAEVUM_OVERLAY_ACCEPTANCE"))
      Oot3dNativeGame::ObserveOverlayAcceptanceNative(primitives.size(),titleSession->CompositionSummary());
#endif
    auto prepared = n64UiRenderer.PrepareTextures(primitives);
    renderStream.Submit([&, primitives = std::move(primitives), prepared = std::move(prepared), uiRegion]() mutable {
      if (rendererFrameSkipped) { n64UiRenderer.Stage(std::move(prepared)); return; }
      if (!n64UiRenderer.Render(primitives, uiRegion, oot3d::ui::N64UiCanvasMode::Widescreen16x9,
                                std::move(prepared), &renderError))
        throw std::runtime_error("native button overlay failed: " + renderError);
    });
  }
  // The game draws every anchored control in every scene, so a control never
  // switches between the overlay's art and the game's; the overlay draws its
  // own only while the game does not (touch layout off, layout editing).
  ThreeDsRecomp::Input::OverlayTouchAnchors().SetTitleDrawsControls(drawsTouchControls);
  // A shows the text's "next" on the controls: the textbox's own icon goes.
  nativeCandidateDispatch.TopScreenSuppressTextboxIcon =
      drawsTouchControls && touchAnchors[static_cast<std::size_t>(ThreeDsRecomp::Input::TouchAnchor::A)].Present;
  if (drawsTouchControls) {
    // The situation: the HUD's own fade, a native page or the HOME menu
    // taking touches, and whether the player did anything this frame.
    Oot3dNativeGame::TopScreenTouchContext touchContext;
    touchContext.Content = touchControls.Content;
    touchContext.HudAlpha = touchControls.HudAlpha;
    touchContext.HudExpected = activeTopScreenConfig.RenderHud;
    if (!Oot3dNativeGame::ReadTopScreenTouchSituation(process.Memory(),
                                                      nativeFrontendTouchEnabled || inGameMenu.IsOpen(),
                                                      &touchContext.Situation))
      touchContext.Situation = Oot3dNativeGame::TopScreenTouchSituation::Gameplay;
    touchContext.Active = physicalInputFrame.Hid.Buttons != 0U || physicalInputFrame.Hid.CirclePadX != 0 ||
                          physicalInputFrame.Hid.CirclePadY != 0 || physicalInputFrame.Hid.TouchPressed ||
                          nativeControlPollingState.GameplayTouchLookOwned;
    Oot3dNativeGame::AdvanceTopScreenTouchSkin(touchSkinState, touchContext, presentationElapsedSeconds);
    Oot3dNativeGame::TopScreenTouchSkinInput skin;
    skin.Anchors = touchAnchors;
    skin.CanvasWidth = touchCanvasWidth;
    skin.HeldButtons = physicalInputFrame.Hid.Buttons;
    constexpr float kStick = static_cast<float>(ThreeDsRecomp::Input::kNativeStickMaximum);
    skin.CirclePadX = static_cast<float>(physicalInputFrame.Hid.CirclePadX) / kStick;
    skin.CirclePadY = static_cast<float>(physicalInputFrame.Hid.CirclePadY) / kStick;
    const auto &overlaySettings = ThreeDsRecomp::Input::OverlayTouchSettings();
    if (overlaySettings.Present()) skin.Opacity = static_cast<float>(overlaySettings.Values().OpacityPercent) / 100.0F;
    Oot3dNativeGame::AppendTopScreenTouchSkin(skin, touchSkinState, touchControls.Primitives);
  } else {
    touchControls.Primitives.clear();
  }
  if (!touchControls.Primitives.empty()) {
    auto touchTextures = n64UiRenderer.PrepareTextures(touchControls.Primitives);
    renderStream.Submit([&, primitives = std::move(touchControls.Primitives), windowRegion,
                         prepared = std::move(touchTextures)]() mutable {
      if (rendererFrameSkipped) {
        n64UiRenderer.Stage(std::move(prepared));
        return;
      }
      if (!n64UiRenderer.Render(primitives, windowRegion, oot3d::ui::N64UiCanvasMode::RegionShape,
                                std::move(prepared), &renderError)) {
        throw std::runtime_error("touch controls presentation failed: " + renderError);
      }
    });
  }
  // The in-game menu draws last in the UI domain, over the HUD and the
  // native text, on a canvas of the picture's own shape so its dim covers
  // the picture and a phone's long screen is used whole.
  if (inGameMenu.IsOpen()) {
    auto menuPrimitives = inGameMenu.BuildPresentation();
    auto menuTextures = n64UiRenderer.PrepareTextures(menuPrimitives);
    renderStream.Submit([&, primitives = std::move(menuPrimitives), uiRegion,
                         prepared = std::move(menuTextures)]() mutable {
      if (rendererFrameSkipped) {
        n64UiRenderer.Stage(std::move(prepared));
        return;
      }
      if (!n64UiRenderer.Render(primitives, uiRegion, oot3d::ui::N64UiCanvasMode::RegionShape,
                                std::move(prepared), &renderError)) {
        throw std::runtime_error("in-game menu presentation failed: " + renderError);
      }
    });
  }
  // VR: this frame's HUD picture tagged with the menu state it is drawn with (the panels above and below decided by
  // now), in its render order: the headset places the panel by its picture's state (Fast::Vr::SetRenderMenu)
  if (Fast::Vr::Active()) {
    const bool menuNow = vrSettingsHold || inGameMenu.IsOpen() || VrPauseOpen() || VrFileSelectShown();
    Fast::Vr::SetMenuOpen(menuNow);
    const uint8_t menuBits = static_cast<uint8_t>((menuNow ? Fast::Vr::kRenderMenuOpen : 0U) |
                                                  (VrGamePausePage() >= 0 ? Fast::Vr::kRenderPanelFixed : 0U) |
                                                  (Fast::Vr::HudOnWrists() ? Fast::Vr::kRenderHudOnWrists : 0U) |
                                                  (Fast::Vr::WorldMirrored() ? Fast::Vr::kRenderHudMirrored : 0U) |
                                                  (horseStamina ? Fast::Vr::kRenderHorseStamina : 0U));
    // ... and with the dialogue page of the game's frame it shows
    const auto dialogue = VrShownDialogue(presentedNativeLabels);
    renderStream.Submit([menuBits, dialogue] {
      Fast::Vr::SetRenderMenu(menuBits);
      Fast::Vr::SetRenderDialogue(dialogue);
    });
  }
  // The VR pause panel, on the same canvas (the HUD panel's picture), its icons the pause
  // screens' item atlas (or the Boss Challenge's cover over its menu between its screens)
  if (VrPauseOpen() || VrBossCoverShown()) {
    const float pauseCanvasWidth =
        240.0F * static_cast<float>(std::max(1U, uiRegion.Width)) / static_cast<float>(std::max(1U, uiRegion.Height));
    VrPauseAtlases pauseAtlases;
    pauseAtlases.Icons = uiLifecycleBridge.NativePauseSharedTextureIdentity(oot3d::ui::UiPauseSharedTextureSlot::ItemIcons);
    pauseAtlases.Songs = uiLifecycleBridge.NativePauseSharedTextureIdentity(oot3d::ui::UiPauseSharedTextureSlot::OcarinaPage);
    pauseAtlases.Map00 = uiLifecycleBridge.NativePauseSharedTextureIdentity(oot3d::ui::UiPauseSharedTextureSlot::MapPage00);
    pauseAtlases.Map01 = uiLifecycleBridge.NativePauseSharedTextureIdentity(oot3d::ui::UiPauseSharedTextureSlot::MapPage01);
    pauseAtlases.Clouds = uiLifecycleBridge.NativePauseSharedTextureIdentity(oot3d::ui::UiPauseSharedTextureSlot::FieldMapClouds);
    pauseAtlases.Cursor = uiLifecycleBridge.NativePauseSharedTextureIdentity(oot3d::ui::UiPauseSharedTextureSlot::Cursor);
    auto pausePrimitives = BuildVrPausePresentation(pauseAtlases, pauseCanvasWidth);
    auto pauseTextures = n64UiRenderer.PrepareTextures(pausePrimitives);
    renderStream.Submit([&, primitives = std::move(pausePrimitives), uiRegion,
                         prepared = std::move(pauseTextures)]() mutable {
      if (rendererFrameSkipped) {
        n64UiRenderer.Stage(std::move(prepared));
        return;
      }
      if (!n64UiRenderer.Render(primitives, uiRegion, oot3d::ui::N64UiCanvasMode::RegionShape,
                                std::move(prepared), &renderError))
        throw std::runtime_error("VR pause panel presentation failed: " + renderError);
    });
  }
  // The VR file select's panel, on the same canvas
  if (VrFileSelectShown() && !VrPauseOpen()) {
    const float fileCanvasWidth =
        240.0F * static_cast<float>(std::max(1U, uiRegion.Width)) / static_cast<float>(std::max(1U, uiRegion.Height));
    auto filePrimitives = BuildVrFileSelectPresentation(fileCanvasWidth);
    auto fileTextures = n64UiRenderer.PrepareTextures(filePrimitives);
    renderStream.Submit([&, primitives = std::move(filePrimitives), uiRegion,
                         prepared = std::move(fileTextures)]() mutable {
      if (rendererFrameSkipped) {
        n64UiRenderer.Stage(std::move(prepared));
        return;
      }
      if (!n64UiRenderer.Render(primitives, uiRegion, oot3d::ui::N64UiCanvasMode::RegionShape,
                                std::move(prepared), &renderError))
        throw std::runtime_error("VR file select panel presentation failed: " + renderError);
    });
  }

  phaseStart = std::chrono::steady_clock::now();
  CpuProbe::Scope cpuPresent(CpuProbe::Phase::Present);
  Fast::Renderer3ds::SlowStepTrace presentSteps("present");
  // The first frames render under the preparation screen.
  drawPreparationScreen(false, preparationStatus);
  gui->EndDraw();
  presentSteps.Mark("gui_end_draw");
  renderStream.Submit([&, width, height,
                       presentationSerial = presentationFrameCount,
                       admittedRefreshFrame = frameAdmitted && guestRefreshesDue != 0U,
                       overlappedRefreshFrame = !frameAdmitted && guestRefreshesDue != 0U,
                       forcedScreenshot = std::exchange(pendingForcedScreenshot, {})] {
    if (!forcedScreenshot.empty()) screenshotState.ForcedPath = forcedScreenshot;
    if (rendererFrameSkipped) {
      capturedTemporalSample.reset();
      window.EndFrame();
      realtimePacer.ResetDeadline();
      inputLatencyTrace.DiscardPending(presentationSerial);
      return;
    }
    MaybeWriteFramebufferScreenshot(
        hostArgs, api, width, height,
        static_cast<uint32_t>(presentationSerial), screenshotState,
        capturedTemporalSample ? &*capturedTemporalSample : nullptr);
    capturedTemporalSample.reset();
    // VR paced by the headset: the picture goes to the GPU before the wait for the headset's frame,
    // not after it (Fast::Vr::SubmitBeforeHeadsetWait): its drawing on the GPU overlaps the wait, so
    // it reaches the headset a picture sooner
    const bool submitFirst = realtimePacer.Enabled() && Fast::Vr::SubmitBeforeHeadsetWait();
    const auto endBegin = std::chrono::steady_clock::now();
    if (submitFirst) window.EndFrame();
    const auto waitStart = std::chrono::steady_clock::now();
    if (realtimePacer.Enabled() && realtimePacer.TargetRateHz() != 0U) {
      // The render thread's work of this presentation: from the acquired
      // image to the pacing wait.
      const std::chrono::nanoseconds period(1000000000LL / realtimePacer.TargetRateHz());
      if (!workerPerformanceHintTried) {
        workerPerformanceHintTried = true;
        (void)workerPerformanceHint.Open(
            {Oot3dNativeGame::NativePerformanceHintSession::CurrentThreadId()}, period);
      }
      workerPerformanceHint.UpdateTarget(period);
      if (waitStart > workerFrameAcquireEnd) {
        workerPerformanceHint.ReportActual(
            std::chrono::duration_cast<std::chrono::nanoseconds>(waitStart - workerFrameAcquireEnd));
      }
    }
    CpuProbe::Scope cpuPacing(CpuProbe::Phase::Pacing);
    const uint64_t missesBeforeWait = realtimePacer.Stats().DeadlineMisses;
    // VR: paced by the headset's own frames (fast/vr/vr_head.h), the pacer only without them
    static bool headsetPaced = false;
    const bool pacedByHeadset = realtimePacer.Enabled() && Fast::Vr::WaitForHeadsetFrame();
    if (!pacedByHeadset) {
      if (headsetPaced) realtimePacer.ResetDeadline();
      realtimePacer.WaitForNextRefresh();
    }
    headsetPaced = pacedByHeadset;
    if ((admittedRefreshFrame || overlappedRefreshFrame) && realtimePacer.Enabled()) {
      const bool late = realtimePacer.Stats().DeadlineMisses != missesBeforeWait;
      auto &lateCounter = admittedRefreshFrame ? admittedRefreshFramesLate
                                               : overlappedRefreshFramesLate;
      auto &pacedCounter = admittedRefreshFrame ? admittedRefreshFramesPaced
                                                : overlappedRefreshFramesPaced;
      if (late) lateCounter.fetch_add(1U, std::memory_order_relaxed);
      pacedCounter.fetch_add(1U, std::memory_order_release);
    }
    cpuPacing.Stop();
    const auto waitEnd = std::chrono::steady_clock::now();
    rendererTiming->PacingWaitSeconds +=
        std::chrono::duration<double>(waitEnd - waitStart).count();
    if (!submitFirst) window.EndFrame();
    // VR pacing: the picture's render-thread stages and the wait after it (VrPacingMonitor)
    if (Fast::Vr::Active() && vrRenderBegin != std::chrono::steady_clock::time_point{}) {
      using Monitor = Oot3dNativeGame::VrPacingMonitor;
      const auto seconds = [](auto from, auto to) {
        return std::max(0.0, std::chrono::duration<double>(to - from).count());
      };
      const double endSeconds =
          submitFirst ? seconds(endBegin, waitStart) : seconds(waitEnd, std::chrono::steady_clock::now());
      const double busy = seconds(vrRenderBegin, waitStart) + (submitFirst ? 0.0 : endSeconds);
      std::array<double, Monitor::kRenderStageCount> stages{};
      stages[Monitor::kRenderStart] = vrRenderStartSeconds;
      stages[Monitor::kRenderPicture] = vrRenderPictureSeconds;
      stages[Monitor::kRenderEnd] = endSeconds;
      stages[Monitor::kRenderOther] = std::max(0.0, busy - vrRenderStartSeconds - vrRenderPictureSeconds - endSeconds);
      // Its work alone: not the waits for the GPU and an image, nor for the game thread's part of the picture
      static std::chrono::steady_clock::time_point lastRenderEnd{};
      if (lastRenderEnd != std::chrono::steady_clock::time_point{})
        Fast::Vr::NoteRenderThreadTime(vrRenderPictureSeconds + endSeconds, seconds(lastRenderEnd, waitEnd));
      lastRenderEnd = waitEnd;
      if (!vrPacing.HasPendingPicture()) vrPacing.Interrupt();
      vrPacing.EndPicture(stages, seconds(waitStart, waitEnd), VrPaceTrace());
      vrRenderBegin = {};
    }
    inputLatencyTrace.ObserveFrameEnd(presentationSerial, waitStart, waitEnd,
                                      submitFirst ? waitStart : std::chrono::steady_clock::now());
  }, true);
  presentSteps.Mark("render_end_frame");
  picaSemanticTrace.RecordFrameBoundary(
      presentationFrameCount, frameCount, guestRefreshesDue != 0U);
  phaseTiming.PresentSeconds += SecondsSince(phaseStart);
  cpuPresent.Stop();
  if (mainPerformanceHint.Active()) {
    const auto mainWork = std::chrono::steady_clock::now() - mainWorkStart - mainWorkIdle;
    mainPerformanceHint.ReportActual(
        std::chrono::duration_cast<std::chrono::nanoseconds>(mainWork));
  }
  ++presentationFrameCount;
  ++runFrameCount;
  if (vrPresentationRate != 0U) {
    // VR: how busy this thread was: all of the time since the last host frame's end but its waits
    const auto waits = renderStream.Waits();
    const uint64_t waited =
        waits.DrainNanoseconds + waits.FramesInFlightNanoseconds + waits.FrameEndBackPressureNanoseconds;
    const auto end = std::chrono::steady_clock::now();
    vrHostFrameWaited = static_cast<double>(waited - vrStreamWaitNanoseconds) * 1.0e-9;
    if (vrThreadTimeEnd != std::chrono::steady_clock::time_point{}) {
      const double gap = std::chrono::duration<double>(end - vrThreadTimeEnd).count();
      const double idle = vrHostFrameWaited + std::chrono::duration<double>(mainWorkIdle).count();
      Fast::Vr::NoteGameThreadTime(gap - idle, gap, guestHeld);
    }
    vrThreadTimeEnd = end;
    vrStreamWaitNanoseconds = waited;
    // Every ten seconds with any: the host frames that ran several refreshes, and those that put some off
    struct CatchUp {
      uint32_t Two = 0U, Three = 0U, PutOff = 0U, Behind = 0U;
      std::chrono::steady_clock::time_point Since = std::chrono::steady_clock::now();
    };
    static CatchUp catchUp;
    if (guestRefreshesDue != 0U && !guestHeld) {
      const uint32_t ran = guestRefreshesDue - vrRefreshesPutOff;
      catchUp.Two += ran == 2U ? 1U : 0U;
      catchUp.Three += ran > 2U ? 1U : 0U;
      catchUp.PutOff += vrRefreshesPutOff != 0U ? 1U : 0U;
      catchUp.Behind = std::max(catchUp.Behind, presentationStep.DeferredGuestRefreshes + vrRefreshesPutOff);
    }
    if (end - catchUp.Since >= std::chrono::seconds(10)) {
      if (catchUp.Three != 0U || catchUp.PutOff != 0U)
        std::fprintf(stderr,
                     "TRIAEVUM_VR catch-up (10 s): %u pictures after two refreshes, %u after three, %u with refreshes "
                     "put off to the next; %u refreshes behind at most\n",
                     catchUp.Two, catchUp.Three, catchUp.PutOff, catchUp.Behind);
      catchUp = CatchUp{};
    }
  }
  // VR pacing: this host frame's stages, given to the next one's start gap (VrPacingMonitor)
  if (vrPresentationRate != 0U) {
    using Monitor = Oot3dNativeGame::VrPacingMonitor;
    const auto phasesNow = phaseTiming.Values();
    const auto delta = [&](size_t index) { return std::max(0.0, phasesNow[index] - phaseBeforeFrame[index]); };
    const double nestedGuest = std::max(0.0, phaseTiming.GuestInsidePicaSubmitSeconds - nestedGuestBeforeFrame);
    vrHostFrameEnd = std::chrono::steady_clock::now();
    vrHostStages = {};
    vrHostStages[Monitor::kGameCode] = delta(0);
    vrHostStages[Monitor::kDrawLists] = std::max(0.0, delta(7) - nestedGuest);
    vrHostStages[Monitor::kPictureHandOff] = delta(11);
    vrHostStages[Monitor::kFrameEnd] = delta(13);
    vrHostStages[Monitor::kFrameStart] = delta(1);
    vrHostStages[Monitor::kAudio] = delta(5) + delta(6);
    double counted = 0.0;
    for (int stage = 0; stage < Monitor::kOther; ++stage) counted += vrHostStages[static_cast<size_t>(stage)];
    vrHostStages[Monitor::kOther] =
        std::max(0.0, std::chrono::duration<double>(vrHostFrameEnd - presentationTime).count() - counted);
  }
#if defined(__SWITCH__)
  gSwitchRuntimeHostFrames = runFrameCount;
  gSwitchRuntimeGuestFrames = frameCount;
  // Write once at the first frame and at most once more when a persistent
  // geometry is first observed. Periodic receipt writes would put
  // synchronous SD filesystem work directly in the presentation loop.
  if (runFrameCount == 1U || !gSwitchPicaGeometryCacheObserved) {
    const auto wholeAotStats =
        Oot3dNativeGame::GetOot3dCompiledFunctionStats();
    gSwitchWholeAotBlockLimitExits =
        wholeAotStats.WholeAotBlockLimitExits;
    const auto picaBackend = api.GetNativePicaBackendStats();
    gSwitchPicaGeometryCacheEnabled =
        picaBackend.GeometryCacheEnabled;
    gSwitchPicaGeometryPersistentDraws =
        picaBackend.GeometryPersistentDraws;
    gSwitchPicaGeometryPersistentUploads =
        picaBackend.GeometryPersistentUploads;
    gSwitchPicaGeometryRegistryEntries =
        picaBackend.GeometryRegistryEntries;
    gSwitchPicaGeometryCacheObserved =
        gSwitchPicaGeometryPersistentDraws != 0U &&
        gSwitchPicaGeometryPersistentUploads != 0U &&
        gSwitchPicaGeometryRegistryEntries != 0U;
    if (runFrameCount == 1U || gSwitchPicaGeometryCacheObserved) {
      WriteSwitchBootStage("runtime_running");
    }
  }
#endif
  const auto completedFrameTime = std::chrono::steady_clock::now();
  {
    if (!preparationScreen.Done())
      preparationScreen.ObserveFrame(
          std::chrono::duration<double, std::milli>(completedFrameTime - lastCompletedFrameTime).count(),
          completedFrameTime);
    // Ended by a frame, or by the shaders' wait: oot3d_native_preparation_screen.h
    if (preparationScreen.TakeEnded()) {
      std::fprintf(stderr, "TRIAEVUM_SHADER_PREPARATION_SCREEN seconds=%.1f first_time=%u\n",
                   preparationScreen.ShadersSeconds(), preparationScreen.FirstTime() ? 1U : 0U);
      std::fprintf(stderr,
                   "TRIAEVUM_INITIAL_PREPARATION parts=%zu startup_seconds=%.3f wait_seconds=%.3f "
                   "first_frames=%u first_frames_seconds=%.3f\n",
                   preparationScreen.Parts(), preparationScreen.StartupSeconds(),
                   preparationScreen.WaitSeconds(),
                   preparationScreen.FirstFrames(), preparationScreen.FirstFramesSeconds());
      std::fprintf(stderr,
                   "TRIAEVUM_WINDOW_RESPONSIVENESS phase=preparation longest_unpumped_ms=%.0f pumps=%llu "
                   "wait_pumps=%llu\n",
                   windowResponsiveness->LongestGapSeconds() * 1000.0,
                   static_cast<unsigned long long>(windowResponsiveness->Pumps()),
                   static_cast<unsigned long long>(renderStream.Waits().WaitPumps));
    }
  }
  // Tests: TRIAEVUM_VR_FRAME_PHASES=1 logs every ten seconds
  // the game thread's frames - how many, the guest refreshes they ran, the frames over 33.3 ms, each
  // phase's and wait's mean ms a frame, and the longest frame with its phases and waits
  if (static const bool framePhases = [] {
        const char *value = std::getenv("TRIAEVUM_VR_FRAME_PHASES");
        return value != nullptr && value[0] == '1';
      }();
      framePhases && preparationScreen.Done()) {
    static constexpr const char *kPhaseNames[15] = {
        "guest", "frame_start", "host_frame_start", "input_poll", "renderer_frame_start", "dsp_mix",
        "audio_output", "pica_submit", "pica_plan", "pica_backend", "pica_diagnostics", "visual_presentation",
        "visual_replay", "present", "pacing_wait"};
    static std::array<double, 15> phaseSum{}, longestPhases{};
    static NativeA32FrameWaits waitSum{}, longestWaits{};
    static double wallSum = 0.0, longestWall = 0.0;
    static uint64_t frames = 0U, over = 0U, refreshes = 0U, longestRefreshes = 0U;
    static auto since = completedFrameTime;
    const double wall = std::chrono::duration<double>(completedFrameTime - lastCompletedFrameTime).count();
    const auto phasesNow = phaseTiming.Values();
    auto waits = FrameWaitValues();
    std::array<double, 15> phases{};
    for (size_t i = 0; i < phases.size(); ++i) phases[i] = phasesNow[i] - phaseBeforeFrame[i], phaseSum[i] += phases[i];
    for (size_t i = 0; i < waits.size(); ++i) waits[i] -= waitsBeforeFrame[i], waitSum[i] += waits[i];
    const uint64_t frameRefreshes = vblankCount - vblanksBeforeFrame;
    refreshes += frameRefreshes, wallSum += wall, ++frames;
    if (wall > 0.0334) ++over;
    if (wall > longestWall) longestWall = wall, longestPhases = phases, longestWaits = waits, longestRefreshes = frameRefreshes;
    if (const double window = std::chrono::duration<double>(completedFrameTime - since).count(); window >= 10.0 && frames != 0U) {
      const double n = static_cast<double>(frames);
      std::string line = "TRIAEVUM_FRAME_PHASES " + std::to_string(frames) + " frames in " +
                         std::to_string(static_cast<int>(window)) + " s, " + std::to_string(refreshes) + " guest refreshes, " +
                         std::to_string(over) + " over 33.3 ms; ms a frame (mean / longest frame):";
      char text[96];
      std::snprintf(text, sizeof text, " wall %.1f/%.1f", wallSum / n * 1000.0, longestWall * 1000.0);
      line += text;
      for (size_t i = 0; i < phases.size(); ++i) {
        if (phaseSum[i] / n < 0.00005 && longestPhases[i] < 0.0005) continue;
        std::snprintf(text, sizeof text, " %s %.2f/%.1f", kPhaseNames[i], phaseSum[i] / n * 1000.0, longestPhases[i] * 1000.0);
        line += text;
      }
      line += "; waits:";
      for (size_t i = 0; i < 10U; ++i) {
        if (waitSum[i] / n < 0.00005 && longestWaits[i] < 0.0005) continue;
        std::string name = kNativeA32FrameWaitNames[i];
        if (const auto cut = name.rfind("_seconds"); cut != std::string::npos) name.erase(cut);
        std::snprintf(text, sizeof text, " %s %.2f/%.1f", name.c_str(), waitSum[i] / n * 1000.0, longestWaits[i] * 1000.0);
        line += text;
      }
      std::snprintf(text, sizeof text, "; longest frame ran %llu refreshes", static_cast<unsigned long long>(longestRefreshes));
      line += text;
      std::fprintf(stderr, "%s\n", line.c_str());
      phaseSum = {}, longestPhases = {}, waitSum = {}, longestWaits = {};
      wallSum = longestWall = 0.0, frames = over = refreshes = longestRefreshes = 0U, since = completedFrameTime;
    }
  }
  lastCompletedFrameTime = completedFrameTime;
  if (!benchmarkMeasurementStarted && preparationScreen.Done() &&
      runFrameCount >= hostArgs.BenchmarkWarmupFrames) {
    benchmark.MeasurementStart = completedFrameTime;
    benchmark.MeasurementEnd = completedFrameTime;
    benchmarkMeasurementStarted = true;
    if (cpuProbeRequested) CpuProbe::Thread.StartAt(CpuProbe::Read());
  } else if (benchmarkMeasurementStarted &&
             runFrameCount > hostArgs.BenchmarkWarmupFrames) {
    const auto currentPhases = phaseTiming.Values();
    std::array<double, 15> delta{};
    for (size_t i=0; i<delta.size(); ++i) {
      delta[i]=currentPhases[i]-phaseBeforeFrame[i];
      benchmark.PhaseSeconds[i]+=delta[i];
    }
    const double nestedGuest=phaseTiming.GuestInsidePicaSubmitSeconds-nestedGuestBeforeFrame;
    benchmark.NestedGuestSeconds+=nestedGuest;
    benchmark.GuestClockSeconds+=phaseTiming.GuestClockSeconds-guestClockBeforeFrame;
    const Oot3dNativeGame::PreBackendBudget budget{
      delta[0],delta[7],nestedGuest,delta[8],delta[2],delta[3],delta[5],delta[6]};
    if(budget.Valid()) benchmark.PreBackendTimes.RecordMilliseconds(budget.Total()*1000.0);
    else ++benchmark.InvalidPreBackendIntervals;
    // Present includes pacing. Visual presentation includes backend/replay.
    // Remove each inclusive scope once; keep unclassified host/UI work visible.
    const double envelope=std::chrono::duration<double>(completedFrameTime-benchmark.MeasurementEnd).count()
        -delta[4]-delta[11]-delta[13];
    benchmark.PreBackendEnvelopeTimes.RecordMilliseconds(envelope*1000.0);
    benchmark.UnattributedSeconds+=envelope-budget.Total();
    // PERF profile: the waits of this frame, and the frame with the longest
    // pre-backend time with what the guest did in it.
    auto frameWaits = FrameWaitValues();
    for (size_t i = 0; i < frameWaits.size(); ++i) {
      frameWaits[i] -= waitsBeforeFrame[i];
      benchmark.Waits[i] += frameWaits[i];
    }
    if (budget.Valid() && (!benchmark.LongestPreBackendFrame.Valid ||
                           budget.Total() > benchmark.LongestPreBackendFrame.PreBackendSeconds)) {
      auto& longest = benchmark.LongestPreBackendFrame;
      longest = {};
      longest.Valid = true;
      longest.RunFrame = runFrameCount;
      longest.WindowSeconds =
          std::chrono::duration<double>(completedFrameTime - benchmark.MeasurementStart).count();
      longest.PreBackendSeconds = budget.Total();
      longest.EnvelopeSeconds = envelope;
      longest.FrameSeconds =
          std::chrono::duration<double>(completedFrameTime - benchmark.MeasurementEnd).count();
      longest.NestedGuestSeconds = nestedGuest;
      longest.GuestClockSeconds = phaseTiming.GuestClockSeconds - guestClockBeforeFrame;
      longest.PhaseSeconds = delta;
      longest.Waits = frameWaits;
      longest.GuestRefreshes = vblankCount - vblanksBeforeFrame;
      if (launch.ProfileA32Runtime) {
        const auto now = process.TimingStats();
        const auto& before = processTimingBeforeFrame;
        longest.Profiled = true;
        longest.ProcessRunCalls = now.ProcessRunCalls - before.ProcessRunCalls;
        longest.DispatchCalls = now.DispatchCalls - before.DispatchCalls;
        longest.DispatchNanoseconds = now.DispatchNanoseconds - before.DispatchNanoseconds;
        for (size_t i = 0; i < longest.DispatchCallsByThread.size(); ++i) {
          longest.DispatchCallsByThread[i] = now.DispatchCallsByThread[i] - before.DispatchCallsByThread[i];
          longest.DispatchNanosecondsByThread[i] =
              now.DispatchNanosecondsByThread[i] - before.DispatchNanosecondsByThread[i];
        }
        longest.ClockDispatchCalls = now.ClockDispatchCalls - before.ClockDispatchCalls;
        longest.ClockDispatchNanoseconds = now.ClockDispatchNanoseconds - before.ClockDispatchNanoseconds;
        longest.SvcCalls = now.SvcCalls - before.SvcCalls;
        longest.SvcNanoseconds = now.SvcNanoseconds - before.SvcNanoseconds;
        for (size_t i = 0; i < longest.SvcCallsByImmediate.size(); ++i) {
          longest.SvcCallsByImmediate[i] = now.SvcCallsByImmediate[i] - before.SvcCallsByImmediate[i];
          longest.SvcNanosecondsByImmediate[i] =
              now.SvcNanosecondsByImmediate[i] - before.SvcNanosecondsByImmediate[i];
        }
        longest.PatchExitRequests = now.PatchExitRequests - before.PatchExitRequests;
        longest.WholeAotBlocksConsumed = now.WholeAotBlocksConsumed - before.WholeAotBlocksConsumed;
        const auto ctr = hostServicesStorage->RuntimeProfile();
        longest.RomFsStreamOpenCalls = ctr.RomFsStreamOpenCalls - ctrTimingBeforeFrame.RomFsStreamOpenCalls;
        longest.RomFsReadCalls = ctr.RomFsReadCalls - ctrTimingBeforeFrame.RomFsReadCalls;
        longest.RomFsReadBytes = ctr.RomFsReadBytes - ctrTimingBeforeFrame.RomFsReadBytes;
        longest.RomFsReadNanoseconds = ctr.RomFsReadNanoseconds - ctrTimingBeforeFrame.RomFsReadNanoseconds;
        longest.GspTriggerCalls = ctr.TriggerCommandQueueCalls - ctrTimingBeforeFrame.TriggerCommandQueueCalls;
        longest.GspTriggerNanoseconds =
            ctr.TriggerCommandQueueNanoseconds - ctrTimingBeforeFrame.TriggerCommandQueueNanoseconds;
        longest.GspCommandPackets = ctr.CommandPackets - ctrTimingBeforeFrame.CommandPackets;
      }
    }
    if (benchmarkFrameTimes) {
      auto phases = phaseTiming.Values();
      for (size_t i = 0; i < phases.size(); ++i)
        phases[i] = (phases[i] - phaseBeforeFrame[i]) * 1000.0;
      benchmark.SlowFrames.Record(runFrameCount, std::chrono::duration<double, std::milli>(
          completedFrameTime - benchmark.MeasurementEnd).count(), phases);
      benchmarkFrameTimes->RecordMilliseconds(
          std::chrono::duration<double, std::milli>(
              completedFrameTime - benchmark.MeasurementEnd).count());
    }
    benchmark.MeasurementEnd = completedFrameTime;
    ++benchmark.MeasuredFrames;
    if (cpuProbeRequested) benchmarkCpuPhases = CpuProbe::Thread.Snapshot();
  }
  for (const auto &action : launch.SavestateActions) {
    if (runFrameCount == static_cast<uint64_t>(action.RunFrame) + 1U) {
      savestateLibrary->Request(
          {action.Load ? Oot3dNativeGame::SavestateRequestKind::Load
                       : Oot3dNativeGame::SavestateRequestKind::Save,
           action.WithSettings, action.Path});
    }
  }
  ServiceSavestateRequests();
  {
    if (Oot3dNativeGame::ShouldCaptureNativeA32AutomatedState(
            launch.SaveStateFrameAvailable,
            automatedStateSaved || automatedStateSaveFailed, runFrameCount,
            launch.SaveStateFrame)) {
      const auto outcome =
          SaveState(launch.SaveStatePath, launch.SaveStateWithSettings);
      if (outcome == SaveStateOutcome::Saved) {
        automatedStateSaved = true;
        automatedStateSavedAtRunFrame = runFrameCount - 1U;
        automatedStateSavedAtGuestFrame = frameCount;
      } else if (outcome == SaveStateOutcome::Failed) {
        automatedStateSaveFailed = true;
      }
    }
  }
  ApplyWindowDemoFrameLimit(hostArgs, window, runFrameCount);
  return true;
}

// The guest input of one refresh: touch and TopScreen routing state, the input timeline or the polled
// frame. False when the input asked to close the window.
bool NativeA32WindowSession::SampleGuestRefreshInput(
    const uint32_t &guestRefreshIndex,
    bool &nativeFrontendTouchEnabled,
    uint32_t &topScreenNativeGameMode,
    bool &topScreenStartRoutingEligible,
    Oot3dNativeGame::NativeA32InputFrame &physicalInputFrame,
    Oot3dNativeGame::NativeA32InputFrame &inputFrame) {
  auto &process = *processStorage;
  auto &uiLifecycleBridge = *uiLifecycleBridgeStorage;
  auto &window = *windowPointer;
  if (guestRefreshIndex != 0U) {
    nativeFrontendTouchEnabled = ResolveNativeA32TouchInputEnabled(
        process.Memory(), uiLifecycleBridge,
        nativeCandidateDispatch.TopScreenUiProfile);
    nativeCandidateDispatch.TopScreenHostTouchPage = nativeFrontendTouchEnabled;
    topScreenNativeGameMode = UINT32_MAX;
    const bool refreshedTopScreenGameplayInputMode =
        process.Memory().Read32(kNativeGameMode,
                                &topScreenNativeGameMode) &&
        Oot3dNativeGame::IsTopScreenGameplayInputMode(
            topScreenNativeGameMode);
    topScreenStartRoutingEligible =
        uiLifecycleBridge.NativeGameplayPresentationActive() &&
        refreshedTopScreenGameplayInputMode &&
        Oot3dNativeGame::IsTopScreenStartRoutingMode(topScreenNativeGameMode);
    picaCompositionDomain =
        refreshedTopScreenGameplayInputMode
            ? Oot3dNativeGame::Oot3dPicaCompositionDomain::Scene
            : Oot3dNativeGame::Oot3dPicaCompositionDomain::Unknown;
  }
  // Re-arm after any state restore: RestoreState replaces the memory
  // image, and the watch is diagnostic state that must not disappear with
  // it. Cheap when the trapped page set is unchanged.
  if (!rawCopyWatchRanges.empty() &&
      !process.Memory().RangeWatchActive()) {
    process.Memory().SetRangeWatch(rawCopyWatchRanges);
  }
  inputFrame = ResolveNativeA32GuestInput(
      physicalInputFrame, inputTimeline, frameCount, runFrameCount,
      nativeFrontendTouchEnabled, topScreenStartRoutingEligible,
      nativeCandidateDispatch.TopScreenUiProfile,
      nativeCandidateDispatch.StartButtonLatch,
      nativeCandidateDispatch.TopScreenStartRouting);
  // The VR panel's version cards are shown from the moment they come in (Vr::SideCards): the reframed screen's
  // first press that reveals the game's own (and is eaten) is not asked for, whether START brought them in or the
  // title's wait did - the pointer's first touch is the choice's
  if (nativeCandidateDispatch.TopScreenUiProfile && VrVersionChoiceShown())
    uiLifecycleBridge.RevealNativeVersionChoice();
  if (nativeCandidateDispatch.TopScreenUiProfile &&
      Oot3dNativeGame::ApplyTopScreenVersionChoiceReveal(
          inputFrame, uiLifecycleBridge.NativeVersionChoiceAwaitingReveal(),
          uiLifecycleBridge.NativeVersionChoicePrompting(),
          nativeCandidateDispatch.TopScreenVersionChoiceReveal)) {
    uiLifecycleBridge.RevealNativeVersionChoice();
  }
  inputDiagnostics.Observe(inputFrame);
  if (inputFrame.Exit) {
    window.Close();
    return false;
  }
  return true;
}

// Before the guest runs a refresh: TopScreen input routing, the structural scenario, the guest clock to the
// next vblank, HID and DSP audio. False when the scenario closed the window.
bool NativeA32WindowSession::UpdateGuestServicesForRefresh(
    bool &topScreenStartRoutingEligible,
    Oot3dNativeGame::NativeA32InputFrame &inputFrame) {
  auto &hostServices = *hostServicesStorage;
  auto &process = *processStorage;
  auto &uiLifecycleBridge = *uiLifecycleBridgeStorage;
  auto &window = *windowPointer;
  auto &dspHle = *dspHleStorage;
  // Scripted runs only: a timeline's host_frame_delay_ms stalls the host to
  // stress the frame limiter; a live (unscripted) frame never carries it.
  if (inputFrame.Scripted && inputFrame.HostFrameDelayMs != 0U)
    std::this_thread::sleep_for(std::chrono::milliseconds(inputFrame.HostFrameDelayMs));
  QueueScriptedMenuPresses(inputFrame);
  UpdateDevFreeCamera(inputFrame);
  const uint32_t topScreenButtons = inputFrame.Hid.Buttons;
  const uint32_t topScreenPressed =
      topScreenButtons &
      ~nativeCandidateDispatch.PreviousTopScreenButtons;
  const auto topScreenButton =
      [](Oot3dNativeGame::NativeA32HidButton value) {
        return Oot3dNativeGame::NativeA32HidButtonMask(value);
      };
  Oot3dNativeGame::TopScreenDpadActionState topScreenDpadActions;
  Oot3dNativeGame::TopScreenOcarinaState ocarinaOwner;
  const bool ocarinaOwnsDpad = nativeCandidateDispatch.TopScreenUiProfile &&
      Oot3dNativeGame::ReadTopScreenOcarinaState(process.Memory(), &ocarinaOwner) &&
      ocarinaOwner.Active;
  // Gameplay D-pad mappings apply only while the native controller is in
  // gameplay (2); in the pause pages the D-pad navigates the native cursor.
  std::uint32_t topScreenController = 0U;
  const bool topScreenGameplayDpad =
      process.Memory().Read32(kTopScreenPauseState, &topScreenController) &&
      topScreenController == 2U;
  if (nativeCandidateDispatch.TopScreenUiProfile &&
      topScreenStartRoutingEligible && topScreenGameplayDpad && !ocarinaOwnsDpad) {
    bool childLink = false;
    std::string childLinkError;
    if (!Oot3dNativeGame::ReadTopScreenChildLink(
            process.Memory(), &childLink, &childLinkError)) {
      throw std::runtime_error("TopScreen Link age decode failed: " +
                               childLinkError);
    }
    Oot3dNativeGame::TopScreenDpadPhysicalState dpadPhysical;
    dpadPhysical.ChildLink = childLink;
    constexpr std::array<Oot3dNativeGame::NativeA32HidButton, 4>
        kDpadButtons{Oot3dNativeGame::NativeA32HidButton::DpadUp,
                     Oot3dNativeGame::NativeA32HidButton::DpadDown,
                     Oot3dNativeGame::NativeA32HidButton::DpadLeft,
                     Oot3dNativeGame::NativeA32HidButton::DpadRight};
    for (std::size_t direction = 0U;
         direction < kDpadButtons.size(); ++direction) {
      const auto mask = topScreenButton(kDpadButtons[direction]);
      dpadPhysical.Pressed[direction] =
          (topScreenPressed & mask) != 0U;
      dpadPhysical.Held[direction] =
          (topScreenButtons & mask) != 0U;
    }
    topScreenDpadActions = Oot3dNativeGame::ResolveTopScreenDpadActions(
        activeTopScreenConfig, dpadPhysical);
  }
  const bool zrHeld = ThreeDsRecomp::Input::IsButtonHeld(
      inputFrame, ThreeDsRecomp::Input::Button::Zr);
  const bool zlHeld = ThreeDsRecomp::Input::IsButtonHeld(
      inputFrame, ThreeDsRecomp::Input::Button::Zl);
  Oot3dNativeGame::TopScreenExtendedInputFrame sampledTopScreenInput = {
      .ZrHeld =
          zrHeld ||
          topScreenDpadActions.IsHeld(
              Oot3dNativeGame::TopScreenDpadAction::ItemZr),
      .ZlHeld =
          zlHeld ||
          topScreenDpadActions.IsHeld(
              Oot3dNativeGame::TopScreenDpadAction::ItemZl),
      .DpadLeftHeld =
          (inputFrame.Hid.Buttons &
           Oot3dNativeGame::NativeA32HidButtonMask(
               Oot3dNativeGame::NativeA32HidButton::DpadLeft)) != 0U,
      .DpadRightHeld =
          (inputFrame.Hid.Buttons &
           Oot3dNativeGame::NativeA32HidButtonMask(
               Oot3dNativeGame::NativeA32HidButton::DpadRight)) != 0U};
  sampledTopScreenInput.DpadUpHeld =
      (inputFrame.Hid.Buttons & topScreenButton(
          Oot3dNativeGame::NativeA32HidButton::DpadUp)) != 0U;
  if (ocarinaOwnsDpad) {
    inputFrame.Hid.Buttons &= ~(topScreenButton(Oot3dNativeGame::NativeA32HidButton::DpadLeft) |
                               (ocarinaOwner.Page == 12 ? topScreenButton(
                                   Oot3dNativeGame::NativeA32HidButton::DpadUp) : 0U) |
                               topScreenButton(Oot3dNativeGame::NativeA32HidButton::DpadRight));
  }
  sampledTopScreenInput.XHeld =
      (topScreenButtons &
       topScreenButton(Oot3dNativeGame::NativeA32HidButton::X)) != 0U;
  sampledTopScreenInput.YHeld =
      (topScreenButtons &
       topScreenButton(Oot3dNativeGame::NativeA32HidButton::Y)) != 0U;
  sampledTopScreenInput.GameplayDpadActionsOwned = true;
  sampledTopScreenInput.RestorationLayout =
      activeTopScreenConfig.HudLayout ==
      Oot3dNativeGame::TopScreenHudLayout::Restoration;
  nativeCandidateDispatch.TopScreenInputClock.ObserveGuest(sampledTopScreenInput);
  if (nativeCandidateDispatch.TopScreenUiProfile &&
      activeTopScreenConfig.FreeCameraEnabled &&
      (nativeControlPollingState.GameplayMouseOwned ||
       nativeControlPollingState.GameplayTouchLookOwned)) {
    nativeCandidateDispatch.TopScreenCameraInput.Observe(
        inputFrame.CStick);
  } else if (inputFrame.CStick.Kind ==
             Oot3dNativeGame::NativeFreeCameraInputKind::Absolute) {
    nativeCandidateDispatch.TopScreenCameraInput.Observe(
        inputFrame.CStick);
  } else {
    nativeCandidateDispatch.TopScreenCameraInput.Reset();
  }
  if (nativeCandidateDispatch.TopScreenUiProfile) {
    const uint32_t buttons = inputFrame.Hid.Buttons;
    const uint32_t pressed =
        buttons & ~nativeCandidateDispatch.PreviousTopScreenButtons;
    const auto button = [](Oot3dNativeGame::NativeA32HidButton value) {
      return Oot3dNativeGame::NativeA32HidButtonMask(value);
    };
    const bool gameplayViewPressed = topScreenDpadActions.WasPressed(
        Oot3dNativeGame::TopScreenDpadAction::View);
    const bool gameplayOcarinaPressed =
        topScreenDpadActions.WasPressed(
            Oot3dNativeGame::TopScreenDpadAction::Ocarina);
    const bool leftShoulderHeld =
        (buttons &
         button(Oot3dNativeGame::NativeA32HidButton::L)) != 0U;
    const bool rightShoulderHeld =
        (buttons &
         button(Oot3dNativeGame::NativeA32HidButton::R)) != 0U;
    bool selectPressed =
        (pressed &
         button(Oot3dNativeGame::NativeA32HidButton::Select)) != 0U;
    // R6 (2.1.1 0x005D5730..5BC0): on an open Items/Gear page SELECT toggles
    // the item description; it reaches the gameplay routes (minimap, Save)
    // only while the pause controller is in its gameplay state.
    if (Oot3dNativeGame::TopScreenItemDescriptionInputs description;
        Oot3dNativeGame::ReadTopScreenItemDescriptionInputs(process.Memory(), &description)) {
      auto &descriptionRuntime = *nativeCandidateDispatch.ItemDescription;
      if (Oot3dNativeGame::UpdateTopScreenItemDescription(
              description, selectPressed, descriptionRuntime.VisibleState())) {
        descriptionRuntime.CountToggle();
        std::string soundError;
        if (!Oot3dNativeGame::PlayTopScreenUiSound(process, 0x01000498U,
                                                   kTopScreenDirectCallReturn, &soundError))
          throw std::runtime_error("TopScreen description sound failed: " + soundError);
      }
      if (selectPressed && Oot3dNativeGame::TopScreenItemDescriptionOwnsSelect(description)) {
        selectPressed = false;
        inputFrame.Hid.Buttons &= ~button(Oot3dNativeGame::NativeA32HidButton::Select);
      }
    }
    if (topScreenDpadActions.WasPressed(
            Oot3dNativeGame::TopScreenDpadAction::MinimapToggle) ||
        (selectPressed &&
         activeTopScreenConfig.SelectAction ==
             Oot3dNativeGame::TopScreenSelectAction::MinimapToggle)) {
      SetTopScreenSessionMinimapVisible(
          !activeTopScreenConfig.MinimapVisible);
    }
    if (selectPressed &&
        activeTopScreenConfig.SelectAction ==
            Oot3dNativeGame::TopScreenSelectAction::MinimapToggle) {
      inputFrame.Hid.Buttons &=
          ~button(Oot3dNativeGame::NativeA32HidButton::Select);
    }
    // 2.1.1 0x005D5BC0..0x005D5C70 (issue 80): the source port disables the
    // native Save route at 0x0042EC2C, so SELECT opens Save/Quit through the
    // pause transaction, delivered at the native UI input boundary.
    if (selectPressed &&
        activeTopScreenConfig.SelectAction ==
            Oot3dNativeGame::TopScreenSelectAction::SaveScreen) {
      nativeCandidateDispatch.PauseTransaction->RequestSelectSave();
      nativeCandidateDispatch.ItemDescription->Hide();
      inputFrame.Hid.Buttons &=
          ~button(Oot3dNativeGame::NativeA32HidButton::Select);
    }

    if (gameplayViewPressed || gameplayOcarinaPressed) {
      ++nativeCandidateDispatch.TopScreenGameplayDpadAttempts;
      Oot3dNativeGame::TopScreenGameplayDpadResult dpadResult;
      std::string dpadError;
      if (!Oot3dNativeGame::PrepareTopScreenGameplayDpadGuest(
              process.Memory(),
              {.ViewPressed = gameplayViewPressed,
               .OcarinaPressed = gameplayOcarinaPressed,
               .LeftShoulderHeld = leftShoulderHeld,
               .RightShoulderHeld = rightShoulderHeld},
              &dpadResult, &dpadError)) {
        throw std::runtime_error(
            "TopScreen gameplay D-pad prepare failed: " + dpadError);
      }
      nativeCandidateDispatch.TopScreenNaviViewActivations +=
          dpadResult.NaviViewActivated ? 1U : 0U;
      if (dpadResult.OcarinaQueryRequired) {
        ++nativeCandidateDispatch.TopScreenOcarinaQueries;
        uint32_t nativeEligibility = 0U;
        constexpr std::array<std::uint32_t, 0> kNoArguments{};
        if (!process.InvokeFunctionWithResult(
                kTopScreenOcarinaEligibility, kNoArguments,
                kTopScreenDirectCallReturn, &nativeEligibility,
                &dpadError) ||
            !Oot3dNativeGame::CommitTopScreenGameplayOcarinaGuest(
                process.Memory(), nativeEligibility, &dpadResult,
                &dpadError)) {
          throw std::runtime_error(
              "TopScreen ocarina D-pad route failed: " + dpadError);
        }
        nativeCandidateDispatch.TopScreenOcarinaActivations +=
            dpadResult.OcarinaActivated ? 1U : 0U;
      }
    }
    std::string gameplayActionError;
    if (const auto sound = uiLifecycleBridge.TakeOcarinaGuideSound(); sound != 0U) {
      if (!Oot3dNativeGame::PlayTopScreenUiSound(
              process, sound, kTopScreenDirectCallReturn, &gameplayActionError)) {
        throw std::runtime_error("TopScreen ocarina guide sound failed: " + gameplayActionError);
      }
    }
    if (!Oot3dNativeGame::ConsumeTopScreenGameplayActions(
            process, topScreenDpadActions,
            nativeCandidateDispatch.TopScreenInput.ZrPressed ||
                nativeCandidateDispatch.TopScreenInput.ZlPressed,
            kTopScreenDirectCallReturn,
            &nativeCandidateDispatch.TopScreenGameplayActionRuntime,
            &nativeCandidateDispatch.TopScreenGameplayActions,
            &gameplayActionError)) {
      throw std::runtime_error(
          "TopScreen gameplay action failed: " +
          gameplayActionError);
    }
    nativeCandidateDispatch.PreviousTopScreenButtons = buttons;
    nativeCandidateDispatch.TopScreenItems.DirectItemId =
        nativeCandidateDispatch.TopScreenGameplayActionRuntime.DirectItem.ActiveItemId;
    nativeCandidateDispatch.PauseTransaction->AgeUndelivered();
    Oot3dNativeGame::TopScreenPauseDrawInputs pauseInputs;
    if (!Oot3dNativeGame::ReadTopScreenPauseDrawInputs(process.Memory(),
                                                       &pauseInputs)) {
      nativeCandidateDispatch.TopScreenPauseAotBarrier = true;
    } else {
      // ChildStates: [0] Gear 0x00504484, [1] Items 0x0050672C,
      // [2] Dungeon/World Map 0x00506CE8.
      Oot3dNativeGame::ObserveTopScreenStartRoutingPage(
          pauseInputs.ChildStates[1] != 0U, pauseInputs.ChildStates[0] != 0U,
          pauseInputs.ChildStates[2] != 0U,
          nativeCandidateDispatch.TopScreenStartRouting);
      const auto closePlan =
          Oot3dNativeGame::ResolveTopScreenPauseStartClose(
              pauseInputs,
              (pressed &
               button(Oot3dNativeGame::NativeA32HidButton::Start)) != 0U);
      // The transactions run inside this refresh's native UI update
      // (oot3d_top_screen_pause_transaction.h), not here: the guest may be
      // suspended inside a routine whose tail would undo them.
      if (closePlan.Page !=
          Oot3dNativeGame::TopScreenPauseClosePage::None) {
        nativeCandidateDispatch.PauseTransaction->RequestStartClose();
        Oot3dNativeGame::MarkTopScreenStartCloseGestureConsumed(
            nativeCandidateDispatch.TopScreenStartRouting);
        inputFrame.Hid.Buttons &=
            ~button(Oot3dNativeGame::NativeA32HidButton::Start);
        // START wins: a pending Save/Quit of the same page is dropped.
        nativeCandidateDispatch.TopScreenPauseSystemOpen = {};
      } else if (nativeCandidateDispatch.TopScreenStartRouting.OpenRequested) {
        nativeCandidateDispatch.PauseTransaction->RequestOpenLastPage(
            nativeCandidateDispatch.TopScreenStartRouting.LastPage);
      } else if (activeTopScreenConfig.ExitItemsToSaveScreen) {
        const auto systemOpenPlan =
            Oot3dNativeGame::ResolveTopScreenPauseBSystemOpen(
                pauseInputs,
                (pressed &
                 button(Oot3dNativeGame::NativeA32HidButton::B)) != 0U,
                nativeCandidateDispatch.TopScreenPauseSystemOpen);
        if (systemOpenPlan.Page !=
            Oot3dNativeGame::TopScreenPauseClosePage::None) {
          nativeCandidateDispatch.PauseTransaction->RequestSystemOpen(
              systemOpenPlan);
          // 0x005D5478..5558: B-to-Save clears the description.
          nativeCandidateDispatch.ItemDescription->Hide();
        }
      }
      const bool sceneRuntimeRoute = pauseInputs.HasScene &&
                                     pauseInputs.SceneMode == 3U &&
                                     (pauseInputs.RuntimeMode == 1U ||
                                      pauseInputs.RuntimeMode == 2U);
      nativeCandidateDispatch.TopScreenPauseAotBarrier =
          sceneRuntimeRoute ||
          Oot3dNativeGame::ResolveTopScreenPauseRouteActive(
              pauseInputs,
              &nativeCandidateDispatch.TopScreenAotPauseRoute);
    }
  }
  nativeCandidateDispatch.TopScreenStartRouting.OpenRequested = false;
  if (scenarioBootstrap.has_value() && !scenarioBootstrap->Finished()) {
    std::string scenarioError;
    if (!scenarioBootstrap->Advance(
            process, sceneViewProbe.Stats().LastPlayStateAddress,
            frameCount, &scenarioError)) {
      std::cerr << "oot3d_native_game: structural scenario failed: "
                << scenarioError << '\n';
      if (launch.ScenarioStrict) {
        window.Close();
        return false;
      }
    }
    if (launch.ScenarioAutoExit && scenarioBootstrap->Complete()) {
      window.Close();
      return false;
    }
  }
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
  // F1 > Dev Tools warps run at the same guest-frame boundary as the
  // structural scenarios, through the same native transition request.
  if (devWarp != nullptr) {
    if (devWarpGuest == nullptr) devWarpGuest = Oot3dNativeGame::MakeDevWarpProcessGuest(process);
    devWarp->Advance(*devWarpGuest, sceneViewProbe.Stats().LastPlayStateAddress, frameCount);
    UpdateDevFreeCameraTour(frameCount);
    if (devLab) UpdateDevLab(frameCount);
  }
  // TRIAEVUM_SURFACE_TRACE=PATH,HOST_FRAME,FRAMES: the surface-lighting
  // candidates of FRAMES frames from that host frame on (any title).
  if (devSurfaceTraceFrame != 0U && widescreenProjection.CurrentHostFrame >= devSurfaceTraceFrame) {
    Fast::Renderer3ds::PicaSurfaceDebug::Instance().RequestTrace(devSurfaceTracePath, devSurfaceTraceFrames);
    std::fprintf(stderr, "TRIAEVUM_SURFACE_TRACE requested host_frame=%u frames=%u\n",
                 widescreenProjection.CurrentHostFrame, devSurfaceTraceFrames);
    devSurfaceTraceFrame = 0U;
  }
#endif
  // Rumble facts belong to the title; Input owns strength and playback.
  // Keep the existing OoT reader/sequence unchanged. Optional producers reset
  // without guest reads while Off, disconnected, unfocused or in the host menu.
  if (titleSession) {
    const auto& admission = nativeControlPollingState.RumbleAdmission;
    if (titleRumbleContextRevision != admission.Revision) {
      (void)titleSession->RumblePulses(process.Memory(), false);
      titleRumbleContextRevision = admission.Revision;
    }
    const bool enabled = admission.Allowed && SDL_GetKeyboardFocus() != nullptr &&
                         (!inGameMenuStorage || !inGameMenuStorage->IsOpen());
    for (const auto& pulse : titleSession->RumblePulses(process.Memory(), enabled))
      nativeControlPollingState.Rumble.Request(pulse);
  }
  if (titleAdapter == Oot3dNativeGame::TitleAdapter::Oot3dEur &&
      nativeControlPollingState.RumbleStrength != ThreeDsRecomp::Input::RumbleStrength::Off) {
    Oot3dNativeGame::Oot3dRumbleSample rumbleSample;
    (void)Oot3dNativeGame::ReadOot3dRumbleSample(process.Memory(), sceneViewProbe.Stats().LastPlayStateAddress,
                                                 &rumbleSample);
    for (const auto &event : oot3dRumbleEvents.Observe(rumbleSample))
      nativeControlPollingState.Rumble.Request(Oot3dNativeGame::Oot3dRumblePulse(event));
  } else {
    oot3dRumbleEvents.Reset();
  }
  refreshTickRemainder += kCtrArm11TicksPerSecond;
  nextVblankTick += refreshTickRemainder / kGuestDisplayRefreshRate;
  refreshTickRemainder %= kGuestDisplayRefreshRate;
  const auto clockStart = std::chrono::steady_clock::now();
  // Profile runs: the dispatch inside the clock advance is counted apart.
  process.BeginClockPhase();
  const auto clockResolution = AdvanceGuestClockTo(
      process, hostServices, processResult, nextVblankTick,
      launch.WholeAotBlockBudget);
  process.EndClockPhase();
  const double clockSeconds = SecondsSince(clockStart);
  phaseTiming.GuestClockSeconds += clockSeconds;
  phaseTiming.GuestSeconds += clockSeconds;
  Fast::Vr::NoteGuestSeconds(clockSeconds);
  if (clockResolution.OvershootTicks != 0U) {
    ++lateVblankDeadlineCount;
    maximumVblankDeadlineOvershootTicks =
        std::max(maximumVblankDeadlineOvershootTicks,
                 clockResolution.OvershootTicks);
  }
  const auto hidUpdate = hostServices.AdvanceHidToCurrentTick(
      process.Memory(), inputFrame.Hid);
  if (hidUpdate.Status ==
      Oot3dNativeGame::NativeA32CtrHidUpdateStatus::Failed) {
    throw std::runtime_error(
        "native HID sample could not be written to shared memory");
  }
  // The Circle Pad Pro / New 3DS channel (ir:USER): ZL, ZR and an absolute
  // C-stick; a relative (mouse) camera sample is not a stick position.
  auto extraHid = ThreeDsRecomp::Input::ProjectExtraHid(
      inputFrame, ThreeDsRecomp::Input::HardwareProfile::New3ds);
  if (inputFrame.CStick.Kind !=
      Oot3dNativeGame::NativeFreeCameraInputKind::Absolute) {
    extraHid.CStickX = 0;
    extraHid.CStickY = 0;
  }
  const bool irSignaled =
      hostServices.AdvanceIrToCurrentTick(process.Memory(), extraHid);
  if ((hidUpdate.EventsSignaled || irSignaled) &&
      processResult.Kind !=
          Oot3dNativeGame::NativeA32ProcessRunKind::Terminated) {
    phaseStart = std::chrono::steady_clock::now();
    processResult =
        RunUntilGuestWait(process, launch.WholeAotBlockBudget);
    { const double guestRun = SecondsSince(phaseStart); phaseTiming.GuestSeconds += guestRun; Fast::Vr::NoteGuestSeconds(guestRun); }
    RequireRunnableGuest(processResult);
  }
  MixGuestAudioFrames();
  if (!hostServices.SignalVBlank(process.Memory())) {
    throw std::runtime_error(
        "native VBlank could not enter the GSP relay queue");
  }
  ++vblankCount;
  return true;
}

// The DSP's frames the guest clock reached: each mixed, the game's sound threads run between them (they answer
// each frame's interrupt), and the sound played. Once a guest refresh, and while the host's menus hold the game's frames
// (RunHeldGameSound)
void NativeA32WindowSession::MixGuestAudioFrames() {
  auto &hostServices = *hostServicesStorage;
  auto &process = *processStorage;
  auto &dspHle = *dspHleStorage;
  std::string error;
  const uint32_t dspAudioFrames =
      hostServices.TakePendingDspAudioFrames();
  std::vector<int16_t> audioSamples;
  audioSamples.reserve(static_cast<size_t>(dspAudioFrames) * 320U);
  for (uint32_t audioFrame = 0; audioFrame < dspAudioFrames;
       ++audioFrame) {
    const size_t frameSampleOffset = audioSamples.size();
    const auto dspMixStart = std::chrono::steady_clock::now();
    CpuProbe::Scope cpuDsp(CpuProbe::Phase::Dsp);
    // Directional sound in VR: the positioned sources' dry sound handed over (nullptr: all mixed, as ever)
    auto *spatialVoices = launch.DisableAudio ? nullptr : VrAudio3dBeginDspFrame(process.Memory());
    // The player's own music files: the game's music they stand in for left out of the mix
    const bool musicFiles = Fast::Vr::Requested() && !launch.DisableAudio;
    auto *mixVoices = musicFiles ? VrMusicBeginDspFrame(process.Memory(), spatialVoices) : spatialVoices;
    if (!dspHle.ProcessFrame(process.Memory(), audioSamples, &error, mixVoices)) {
      throw std::runtime_error("native DSP HLE mix failed: " + error);
    }
    if (musicFiles) VrMusicEndDspFrame(std::span<int16_t>(audioSamples).subspan(frameSampleOffset));
    if (spatialVoices != nullptr)
      VrAudio3dEndDspFrame(std::span<const int16_t>(audioSamples).subspan(frameSampleOffset));
    phaseTiming.DspMixSeconds += SecondsSince(dspMixStart);
    cpuDsp.Stop();
    pcmContinuityDiagnostics.ObserveFrame(
        dspStats.FramesMixed, std::span<const int16_t>(audioSamples)
                            .subspan(frameSampleOffset));
    ++dspStats.FramesMixed;
    dspStats.FramesSuppressed += launch.DisableAudio ? 1U : 0U;
    if (!hostServices.SignalDspAudioFrame()) {
      break;
    }
    phaseStart = std::chrono::steady_clock::now();
    processResult =
        RunUntilGuestWait(process, launch.WholeAotBlockBudget);
    { const double guestRun = SecondsSince(phaseStart); phaseTiming.GuestSeconds += guestRun; Fast::Vr::NoteGuestSeconds(guestRun); }
    RequireRunnableGuest(processResult);
  }
  for (const int16_t sample : audioSamples) {
    const int32_t magnitude = std::abs(static_cast<int32_t>(sample));
    dspStats.PeakMagnitude = std::max(dspStats.PeakMagnitude, magnitude);
    dspStats.NonzeroSamples += sample != 0 ? 1U : 0U;
    const uint16_t bits = static_cast<uint16_t>(sample);
    dspStats.PcmFnv1a64 ^= static_cast<uint8_t>(bits);
    dspStats.PcmFnv1a64 *= 1099511628211ULL;
    dspStats.PcmFnv1a64 ^= static_cast<uint8_t>(bits >> 8U);
    dspStats.PcmFnv1a64 *= 1099511628211ULL;
  }
  dspStats.SamplesMixed += audioSamples.size() / 2U;
  if (!launch.AudioPcmDumpPath.empty()) {
    pcmDumpSamples.insert(pcmDumpSamples.end(), audioSamples.begin(),
                          audioSamples.end());
  }
  // VR: a save's frames run under the panel (vrVisualHold) are not heard (with the game's sound running on under
  // the host's menus they are: their effects muted by UpdateVrSound, the music and ambience as ever); otherwise faded in
  // after a hold
  if (Fast::Vr::Active() && audioPlayer != nullptr && !audioSamples.empty())
    FadeVrFileMusic(audioSamples, audioPlayer->GetSampleRate());
  if (Fast::Vr::Active() && Fast::Vr::SmoothTransitions() && !audioSamples.empty()) {
    if (vrVisualHold && !HeldGameSoundEnabled()) audioSamples.clear();
    else if (audioPlayer != nullptr && audioPlayer->IsInitialized()) NoteVrGameAudio(audioSamples, audioPlayer->GetSampleRate());
  }
  // The host's sounds over the game's while its menus are up (the panel's, the preview tone)
  if (!launch.DisableAudio) MixVrHostVoices(audioSamples);
  // Directional sound's output thread plays the game's sound while it owns the player (this refresh's frames,
  // as the game thread leaves them, handed to it here)
  if (VrAudio3dOwnsOutput()) VrAudio3dSubmit(audioSamples);
  if (!launch.DisableAudio && audioPlayer != nullptr && audioPlayer->IsInitialized() && !audioSamples.empty() &&
      !VrAudio3dOwnsOutput()) {
    VrAudio3dTap(audioSamples.data(), audioSamples.size() / 2U);
    const auto audioOutputStart = std::chrono::steady_clock::now();
    CpuProbe::Scope cpuAudio(CpuProbe::Phase::AudioOutput);
    const int32_t bufferedBefore = audioPlayer->Buffered();
    audioPlayer->Play(
        reinterpret_cast<const uint8_t *>(audioSamples.data()),
        audioSamples.size() * sizeof(int16_t));
    audioOutputDiagnostics.Observe(
        frameCount, bufferedBefore, audioPlayer->Buffered(),
        audioSamples.size() / 2U, audioPlayer->GetDesiredBuffered());
    phaseTiming.AudioOutputSeconds += SecondsSince(audioOutputStart);
  }
}

// The host's menus over a held game (vrHeldGameSound): the guest clock advanced by the host frame's time in the game's
// refreshes, the game's primary thread parked meanwhile - its frame does not run (no VBlank is given, no input is
// sampled; a wake it already had waits for it) - and the DSP's frames of that time mixed and played. The other
// guest threads run as ever: the sound threads go on with what is playing. When the hold ends the game's next
// refresh follows on the same clock.
void NativeA32WindowSession::RunHeldGameSound(double seconds) {
  auto &hostServices = *hostServicesStorage;
  auto &process = *processStorage;
  static double owed = 0.0;
  static uint64_t refreshes = 0U;
  static auto traceAt = std::chrono::steady_clock::now();
  constexpr double kRefresh = 1.0 / static_cast<double>(kGuestDisplayRefreshRate);
  owed = std::min(owed + std::max(seconds, 0.0), 0.25);   // A long stall is not caught up in a burst
  while (owed >= kRefresh && processResult.Kind != Oot3dNativeGame::NativeA32ProcessRunKind::Terminated) {
    owed -= kRefresh;
    refreshTickRemainder += kCtrArm11TicksPerSecond;
    nextVblankTick += refreshTickRemainder / kGuestDisplayRefreshRate;
    refreshTickRemainder %= kGuestDisplayRefreshRate;
    process.SetPrimaryThreadParked(true);
    (void)AdvanceGuestClockTo(process, hostServices, processResult, nextVblankTick, launch.WholeAotBlockBudget);
    MixGuestAudioFrames();
    process.SetPrimaryThreadParked(false);
    ++refreshes;
  }
  if (HeldGameSoundTrace() && std::chrono::steady_clock::now() - traceAt >= std::chrono::seconds(1)) {
    traceAt = std::chrono::steady_clock::now();
    auto &memory = process.Memory();
    uint16_t dayTime = 0U;
    uint32_t play = 0U;
    (void)memory.Read16(0x00587964U, &dayTime);
    (void)memory.Read32(0x005043E0U, &play);
    // The play state's bytes, to show the game's frame has not moved (the sound threads do not write there)
    uint64_t hash = 14695981039346656037ULL;
    if (play != 0U) {
      std::vector<uint8_t> bytes(0x5C80U);
      if (memory.ReadBytes(play, bytes)) hash = HashDiagnosticBytes(bytes);
    }
    std::fprintf(stderr, "TRIAEVUM_PAUSE_SOUND running: %llu held refreshes, game frame %llu, primary thread %u, "
                 "day time %04X, play %08X state hash %016llX, output queued %d\n",
                 static_cast<unsigned long long>(refreshes), static_cast<unsigned long long>(frameCount),
                 static_cast<unsigned>(process.PrimaryThreadStatus()), dayTime, play,
                 static_cast<unsigned long long>(hash),
                 audioPlayer != nullptr && audioPlayer->IsInitialized() ? VrAudio3dBuffered(*audioPlayer) : -1);
  }
}

// Runs the guest until it waits and drains the PICA work it submitted during the refresh.
void NativeA32WindowSession::RunGuestRefresh() {
  if (titleSession && controlConfigRuntime)
    titleSession->ConfigureButtonOverlay(controlConfigRuntime->Snapshot().Config, controlConfigRuntime->ActivePromptSet());
  auto &hostServices = *hostServicesStorage;
  auto &process = *processStorage;
  auto &uiLifecycleBridge = *uiLifecycleBridgeStorage;
  const auto &picaMemoryView = *picaMemoryViewStorage;
  auto &submissionQueue = *submissionQueueStorage;
  auto &picaSemanticTrace = *picaSemanticTraceStorage;
  // PPF unblocks the current guest refresh, not the next presentation.
  // The dependency capture keeps its plans for the complete visual frame.
  (void)FlushNativeDependencies();
  sceneViewProbe.BeginGuestRefresh();
  phaseStart = std::chrono::steady_clock::now();
  processResult =
      RunUntilGuestWait(process, launch.WholeAotBlockBudget);
  { const double guestRun = SecondsSince(phaseStart); phaseTiming.GuestSeconds += guestRun; Fast::Vr::NoteGuestSeconds(guestRun); }
  RequireRunnableGuest(processResult);
  // The game's frame carried on through its uploads' short sleeps (RunGuestThroughShortSleeps), so that the host's
  // calls into the game do not find its thread in the middle of one: here and after each resumption below, within
  // the time left before the next VBlank
  const uint64_t guestSleepDeadline = nextVblankTick + kCtrArm11TicksPerSecond / kGuestDisplayRefreshRate;
  GuestSleepSettle guestSleeps;
  const auto settleGuestSleeps = [&](uint64_t deadlineTick) {
    const auto settleStart = std::chrono::steady_clock::now();
    const auto settled = RunGuestThroughShortSleeps(process, hostServices, processResult, deadlineTick,
                                                    launch.WholeAotBlockBudget);
    if (settled.Sleeps != 0U) {
      const double guestRun = SecondsSince(settleStart);
      phaseTiming.GuestSeconds += guestRun;
      Fast::Vr::NoteGuestSeconds(guestRun);
    }
    guestSleeps.Sleeps += settled.Sleeps;
    guestSleeps.Ticks += settled.Ticks;
    guestSleeps.StillAsleep = settled.StillAsleep;
  };
  settleGuestSleeps(guestSleepDeadline);

  phaseStart = std::chrono::steady_clock::now();
  const auto picaSubmitStart = phaseStart;
  CpuProbe::Scope cpuQueue(CpuProbe::Phase::PicaQueue);
  size_t drainPassesThisRefresh = 0;
  bool refreshHadNativeDraws = false;
  while (drainPassesThisRefresh < kMaximumPicaDrainPassesPerRefresh) {
    PublishNativeSceneView();
    submissionQueue.TakePendingDraws(drainedDraws);
    auto &draws = drainedDraws;
    auto completions = submissionQueue.TakePendingCompletions();
    auto displayTransfers = submissionQueue.TakePendingDisplayTransfers();
    auto memoryFills = submissionQueue.TakePendingMemoryFills();
    if (draws.empty() && completions.empty() &&
        displayTransfers.empty() && memoryFills.empty()) {
      break;
    }
    ++drainPassesThisRefresh;
    ++picaStats.PicaDrainPassCount;
    refreshHadNativeDraws = refreshHadNativeDraws || !draws.empty();
    const bool suppressTopScreenFrontendBackdrop =
        Oot3dNativeGame::ShouldSuppressTopScreenFrontendBackdrop(
            launch.UiProfile,
            uiLifecycleBridge.NativeFrontendPresentationActive());
    // The native menu backdrops TopScreen removes: the shared
    // CommonBackground00 of File Select and Name Entry, and the version
    // choice's own background.
    std::array<std::optional<uint32_t>, 2> frontendBackdropPhysicalAddresses{};
    if (suppressTopScreenFrontendBackdrop) {
      const std::array<std::optional<uint32_t>, 2> frontendBackdropGuestAddresses{
          uiLifecycleBridge.NativePauseSharedTextureGuestAddress(
              oot3d::ui::UiPauseSharedTextureSlot::CommonBackground00),
          uiLifecycleBridge.NativeVersionChoiceBackdropGuestAddress()};
      for (size_t index = 0; index < frontendBackdropGuestAddresses.size();
           ++index) {
        if (frontendBackdropGuestAddresses[index].has_value()) {
          frontendBackdropPhysicalAddresses[index] =
              picaMemoryView.TranslateGuest(
                  *frontendBackdropGuestAddresses[index], 1U);
        }
      }
    }
    const auto usesFrontendBackdrop =
        [&](const Oot3dNativeGame::Oot3dPicaDecodedDrawState& state) {
          return std::any_of(
              state.Textures.begin(), state.Textures.end(),
              [&](const auto &texture) {
                return texture.Enabled &&
                       std::any_of(frontendBackdropPhysicalAddresses.begin(),
                                   frontendBackdropPhysicalAddresses.end(),
                                   [&](const auto &address) {
                                     return address.has_value() &&
                                            texture.PhysicalAddress == *address;
                                   });
              });
        };
    std::vector<Oot3dNativeGame::TopScreenFrontendCanvas>
        frontendBackdropCanvases;
    const auto rememberFrontendBackdropCanvas =
        [&](const Oot3dNativeGame::Oot3dPicaDecodedDrawState& state) {
          if (state.Framebuffer.ColorPhysicalAddress != 0U &&
              std::none_of(frontendBackdropCanvases.begin(),
                           frontendBackdropCanvases.end(),
                           [&](const auto& canvas) {
                             return canvas.Matches(state);
                           })) {
            frontendBackdropCanvases.push_back(
                {state.Framebuffer.ColorPhysicalAddress, state.Viewport});
          }
        };
    if (suppressTopScreenFrontendBackdrop) {
      for (const auto &draw : draws) {
        if (usesFrontendBackdrop(draw.State)) {
          rememberFrontendBackdropCanvas(draw.State);
        }
      }
    }
    bool signaledPicaCompletion = false;
    size_t completionIndex = 0;
    size_t memoryFillIndex = 0;
    size_t displayTransferIndex = 0;
    const auto submitMemoryFill =
        [&](const Oot3dNativeGame::Oot3dPicaMemoryFillSubmission &fill) {
          picaSemanticTrace.RecordMemoryFill(
              presentationFrameCount, frameCount, fill);
          picaPresentationScheduler.Capture(fill);
          if (fill.CompletionId != 0U) {
            if (!fill.Interrupt.has_value() ||
                !hostServices.SignalPicaInterrupt(process.Memory(),
                                                  *fill.Interrupt)) {
              throw std::runtime_error(
                  "native PICA memory fill completion "
                  "could not enter the GSP relay queue");
            }
            if (*fill.Interrupt ==
                Oot3dNativeGame::Oot3dPicaInterruptId::P3d) {
              ++picaStats.CompletedP3dCount;
            } else if (*fill.Interrupt ==
                       Oot3dNativeGame::Oot3dPicaInterruptId::Ppf) {
              ++picaStats.CompletedPpfCount;
            }
            ++picaStats.RecordedCompletionCount;
            signaledPicaCompletion = true;
          }
        };
    const auto submitDisplayTransfer =
        [&](const Oot3dNativeGame::Oot3dPicaDisplayTransferSubmission
                &transfer) {
          const auto topFramebuffer = hostServices.TopFramebuffer();
          const bool selectedForTop = topFramebuffer.has_value() &&
                                      (transfer.Transfer.OutputAddress ==
                                           topFramebuffer->AddressLeft ||
                                       transfer.Transfer.OutputAddress ==
                                           topFramebuffer->AddressRight);
          picaSemanticTrace.RecordDisplayTransfer(
              presentationFrameCount, frameCount, transfer,
              selectedForTop, suppressTopScreenFrontendBackdrop);
          if (transfer.RenderTargetCapture) {
            // Ordered GPU work only: no guest operation, completion or
            // display output exists for a colour-target capture.
            picaPresentationScheduler.Capture(transfer);
            return;
          }
          if (launch.ExtendedDiagnostics) {
            if (displayTransferEvents.size() == 64U) {
              displayTransferEvents.erase(displayTransferEvents.begin());
            }
            displayTransferEvents.push_back({
                {"input_address", transfer.Transfer.InputAddress},
                {"output_address", transfer.Transfer.OutputAddress},
                {"input_physical_address", transfer.InputPhysicalAddress},
                {"output_physical_address",
                 transfer.OutputPhysicalAddress},
                {"input_size", transfer.Transfer.InputSize},
                {"output_size", transfer.Transfer.OutputSize},
                {"flags", transfer.Transfer.Flags},
                {"texture_copy_bytes", transfer.Transfer.TextureCopyBytes},
                {"after_draw_submission_id",
                 transfer.AfterDrawSubmissionId},
                {"signals_guest_interrupt", transfer.SignalInterrupt},
                {"selected_for_top_at_submission", selectedForTop},
                {"topscreen_frontend_backdrop_suppression_active",
                 suppressTopScreenFrontendBackdrop},
            });
            if (transfer.Transfer.TextureCopyBytes != 0U) {
              // Same span the backend writes: byte count plus the per-row
              // gap, so every byte the copy materializes is inside the
              // watch. For a raw copy OutputSize carries the native
              // width/height pair in 16-byte units (see the bridge).
              const uint32_t copySize =
                  transfer.Transfer.TextureCopyBytes & ~15U;
              const uint32_t copyGap =
                  (transfer.Transfer.OutputSize >> 16U) * 16U;
              const uint32_t copyWidth =
                  copyGap == 0U
                      ? copySize
                      : (transfer.Transfer.OutputSize & 0xFFFFU) * 16U;
              if (copySize != 0U && copyWidth != 0U) {
                const uint64_t copyEnd =
                    uint64_t{transfer.OutputPhysicalAddress} + copySize +
                    uint64_t{(copySize - 1U) / copyWidth} * copyGap;
                const auto copySpan = static_cast<size_t>(
                    std::min<uint64_t>(copyEnd, uint64_t{1} << 32) -
                    transfer.OutputPhysicalAddress);
                // The memory object is indexed by guest addresses: the
                // transfer names a physical destination, so it has to be
                // translated before anything can be trapped. A span that
                // does not translate is skipped rather than watched at the
                // wrong address.
                const auto watchGuest = picaMemoryView.Translate(
                    transfer.OutputPhysicalAddress, copySpan);
                if (watchGuest.has_value()) {
                  const std::pair<uint32_t, uint32_t> watched{
                      *watchGuest,
                      *watchGuest + static_cast<uint32_t>(copySpan)};
                  if (std::find(rawCopyWatchRanges.begin(),
                                rawCopyWatchRanges.end(),
                                watched) == rawCopyWatchRanges.end()) {
                    rawCopyWatchRanges.push_back(watched);
                    process.Memory().SetRangeWatch(rawCopyWatchRanges);
                  } else if (!process.Memory().RangeWatchActive()) {
                    process.Memory().SetRangeWatch(rawCopyWatchRanges);
                  }
                }
              }
            }
          }
          picaPresentationScheduler.Capture(transfer);
          if (transfer.SignalInterrupt && transfer.Transfer.TextureCopyBytes == 0U) {
            if (!hostServices.SignalPicaInterrupt(
                    process.Memory(),
                    Oot3dNativeGame::Oot3dPicaInterruptId::Ppf)) {
              throw std::runtime_error(
                  "native PICA display transfer completion could not "
                  "enter the GSP relay queue");
            }
            ++picaStats.CompletedPpfCount;
            ++picaStats.RecordedCompletionCount;
            signaledPicaCompletion = true;
          }
          displayTransfersByOutput[transfer.Transfer.OutputAddress] =
              transfer;
          ++picaStats.DisplayTransferCount;
        };
    while (displayTransferIndex < displayTransfers.size() &&
           displayTransfers[displayTransferIndex].AfterDrawSubmissionId <=
               lastSubmittedDrawId) {
      submitDisplayTransfer(displayTransfers[displayTransferIndex++]);
    }
    for (auto &draw : draws) {
      while (memoryFillIndex < memoryFills.size() &&
             memoryFills[memoryFillIndex].BeforeDrawSubmissionId <=
                 draw.Id) {
        submitMemoryFill(memoryFills[memoryFillIndex++]);
      }
      const bool usesCommonBackground =
          suppressTopScreenFrontendBackdrop && usesFrontendBackdrop(draw.State);
      const bool targetsFrontendBackdrop =
          std::any_of(frontendBackdropCanvases.begin(),
                      frontendBackdropCanvases.end(),
                      [&](const auto& canvas) {
                        return canvas.Matches(draw.State);
                      });
      const bool isOpaqueTargetInitialization =
          IsNativeFrontendOpaqueTargetInitializationDraw(draw);
      const bool suppressNativeFrontendBackdropDraw =
          suppressTopScreenFrontendBackdrop &&
          targetsFrontendBackdrop &&
          (usesCommonBackground || isOpaqueTargetInitialization);
      Oot3dNativeGame::Oot3dPicaVulkanDrawPlan plan;
      auto drawPhaseStart = std::chrono::steady_clock::now();
      if (!Oot3dNativeGame::
              BuildOot3dPicaVulkanDrawPlanAndConsumeResources(
                  draw, plan, &error, &shaderSourceCache)) {
        throw std::runtime_error("native PICA Vulkan plan failed: " +
                                 error);
      }
      phaseTiming.PicaPlanSeconds += SecondsSince(drawPhaseStart);
      if (titleSession) {
        // A title that lays its interface out itself keeps its frame.
        if (const auto extension = titleSession->UiFrameExtensionY(plan.State.Viewport))
          plan.UiFrameExtensionY = *extension;
      }
      if (picaRawDrawRecorder.Enabled() &&
          !picaRawDrawRecorder.Seen(plan.CanonicalIdentity.PipelineId)) {
        const auto &vertex = plan.VertexShader.SourceIdentity;
        const auto &fragment = plan.FragmentShader.SourceIdentity;
        picaRawDrawRecorder.Observe(
            plan.CanonicalIdentity.PipelineId, draw.Packet,
            {plan.VertexShader.StateKey, plan.FragmentShader.StateKey, vertex.Id,
             vertex.SecondaryHash, vertex.Size, fragment.Id, fragment.SecondaryHash,
             fragment.Size});
      }
      picaSemanticTrace.RecordDraw(
          presentationFrameCount, frameCount, draw, plan,
          suppressNativeFrontendBackdropDraw, usesCommonBackground,
          isOpaqueTargetInitialization);
      if (suppressNativeFrontendBackdropDraw) {
        picaStats.NativeMenuBackdropDrawOmissionCount +=
            usesCommonBackground ? 1U : 0U;
        picaStats.NativeMenuClearDrawOmissionCount +=
            isOpaqueTargetInitialization ? 1U : 0U;
      }
      if (launch.ExtendedDiagnostics) {
        drawPhaseStart = std::chrono::steady_clock::now();
        if (drawEvents.size() == 128U) {
          drawEvents.erase(drawEvents.begin());
        }
        nlohmann::json textures = nlohmann::json::array();
        for (size_t slot = 0; slot < draw.State.Textures.size();
             ++slot) {
          const auto &texture = draw.State.Textures[slot];
          if (!texture.Enabled) {
            continue;
          }
          const auto planTexture = std::find_if(
              plan.Textures.begin(), plan.Textures.end(),
              [slot](const auto &candidate) {
                return candidate.Slot == slot;
              });
          const std::span<const uint8_t> nativeBytes =
              planTexture != plan.Textures.end()
                  ? std::span<const uint8_t>(planTexture->NativeBytes)
                  : std::span<const uint8_t>();
          textures.push_back({
              {"slot", slot},
              {"width", texture.Width},
              {"height", texture.Height},
              {"physical_address", texture.PhysicalAddress},
              {"format", texture.Format},
              {"type", texture.Type},
              {"native_byte_count", nativeBytes.size()},
              {"native_byte_hash", HashDiagnosticBytes(nativeBytes)},
              {"native_nonzero_bytes",
               std::count_if(nativeBytes.begin(), nativeBytes.end(),
                             [](const uint8_t byte) {
                               return byte != 0U;
                             })},
          });
        }
        nlohmann::json vertexBindings = nlohmann::json::array();
        for (const auto &binding : plan.VertexBindings) {
          constexpr size_t kDiagnosticByteLimit = 256U;
          const auto bindingBytes = binding.ResolvedBytes();
          const size_t byteCount =
              std::min(bindingBytes.size(), kDiagnosticByteLimit);
          vertexBindings.push_back({
              {"binding", binding.Binding},
              {"byte_stride", binding.ByteStride},
              {"per_instance",
               binding.InputRate ==
                   Oot3dNativeGame::Oot3dPicaVertexInputRate::
                       PerInstance},
              {"byte_count", bindingBytes.size()},
              {"prefix_bytes",
               std::vector<uint8_t>(bindingBytes.begin(),
                                    bindingBytes.begin() + byteCount)},
          });
        }
        nlohmann::json defaultAttributes = nlohmann::json::array();
        for (size_t attributeIndex = 0;
             attributeIndex < draw.State.VertexInput.AttributeCount;
             ++attributeIndex) {
          if (!draw.State.VertexInput.Attributes[attributeIndex]
                   .Default) {
            continue;
          }
          defaultAttributes.push_back({
              {"attribute", attributeIndex},
              {"input_register",
               draw.State.ShaderInterface
                   .InputRegisterByAttribute[attributeIndex]},
              {"value", draw.Packet.DefaultAttributes[attributeIndex]},
          });
        }
        constexpr std::array<uint16_t, 6> kTevStageRegisters{
            0x0C0U, 0x0C8U, 0x0D0U, 0x0D8U, 0x0F0U, 0x0F8U};
        nlohmann::json tevStages = nlohmann::json::array();
        for (const uint16_t base : kTevStageRegisters) {
          tevStages.push_back({
              {"base_register", base},
              {"sources", draw.Packet.Registers[base]},
              {"modifiers", draw.Packet.Registers[base + 1U]},
              {"operations", draw.Packet.Registers[base + 2U]},
              {"constant", draw.Packet.Registers[base + 3U]},
              {"scales", draw.Packet.Registers[base + 4U]},
          });
        }
        drawEvents.push_back({
            {"frame", frameCount},
            {"submission_id", draw.Id},
            {"command_list_address", draw.Packet.CommandListAddress},
            {"command_list_offset_words",
             draw.Packet.CommandListOffsetWords},
            {"topscreen_frontend_backdrop_suppressed",
             suppressNativeFrontendBackdropDraw},
            {"native_frontend_background_texture", usesCommonBackground},
            {"native_frontend_target_initialization",
             isOpaqueTargetInitialization},
            {"vertex_count", draw.State.VertexInput.VertexCount},
            {"vertex_offset", draw.State.VertexInput.VertexOffset},
            {"minimum_vertex_index", draw.MinimumVertexIndex},
            {"maximum_vertex_index", draw.MaximumVertexIndex},
            {"indexed", draw.State.VertexInput.Indexed},
            {"indices_are_16_bit",
             draw.State.VertexInput.IndicesAre16Bit},
            {"attribute_count", draw.State.VertexInput.AttributeCount},
            {"vulkan_base_vertex", plan.BaseVertex},
            {"vulkan_vertex_bindings", plan.VertexBindings.size()},
            {"vertex_shader_key", plan.VertexShader.StateKey},
            {"fragment_shader_key", plan.FragmentShader.StateKey},
            {"vertex_shader_source",
             std::string(plan.ResolvedVertexShaderSource())},
            {"fragment_shader_source",
             std::string(plan.ResolvedFragmentShaderSource())},
            {"vertex_uniform_floats", plan.VertexShader.Uniforms.Floats},
            {"shader_output_mask", draw.State.ShaderInterface.OutputMask},
            {"shader_output_total",
             draw.Packet.Registers[0x04FU] & 7U},
            {"geometry_shader_enabled",
             draw.State.ShaderInterface.GeometryShaderEnabled},
            {"geometry_shader_mode",
             draw.Packet.Registers[0x229U] & 3U},
            {"shader_output_maps",
             {draw.Packet.Registers[0x050U],
              draw.Packet.Registers[0x051U],
              draw.Packet.Registers[0x052U],
              draw.Packet.Registers[0x053U],
              draw.Packet.Registers[0x054U],
              draw.Packet.Registers[0x055U],
              draw.Packet.Registers[0x056U]}},
            {"framebuffer",
             {{"color_address",
               draw.State.Framebuffer.ColorPhysicalAddress},
              {"depth_address",
               draw.State.Framebuffer.DepthPhysicalAddress},
              {"width", draw.State.Framebuffer.Width},
              {"height", draw.State.Framebuffer.Height},
              {"color_format", draw.State.Framebuffer.ColorFormat},
              {"depth_format", draw.State.Framebuffer.DepthFormat},
              {"flipped", draw.State.Framebuffer.Flipped}}},
            {"viewport",
             {{"half_width", draw.State.Viewport.HalfWidth},
              {"half_height", draw.State.Viewport.HalfHeight},
              {"depth_range", draw.State.Viewport.DepthRange},
              {"near_plane", draw.State.Viewport.NearPlane},
              {"z_buffering", draw.State.Viewport.ZBuffering},
              {"corner_x", draw.State.Viewport.CornerX},
              {"corner_y", draw.State.Viewport.CornerY}}},
            {"scissor",
             {{"mode", static_cast<uint32_t>(draw.State.Scissor.Mode)},
              {"x1", draw.State.Scissor.X1},
              {"y1", draw.State.Scissor.Y1},
              {"x2", draw.State.Scissor.X2},
              {"y2", draw.State.Scissor.Y2}}},
            {"topology", static_cast<uint32_t>(draw.State.Topology)},
            {"cull_mode", static_cast<uint32_t>(draw.State.CullMode)},
            {"output_merger",
             {{"fragment_operation_mode",
               plan.State.OutputMerger.FragmentOperationMode},
              {"color_write_mask",
               plan.State.OutputMerger.ColorWriteMask},
              {"logic_operation",
               static_cast<uint32_t>(
                   plan.State.OutputMerger.LogicOperation)},
              {"blend_enabled", plan.State.OutputMerger.Blend.Enabled},
              {"blend_color_equation",
               static_cast<uint32_t>(
                   plan.State.OutputMerger.Blend.ColorEquation)},
              {"blend_source_color",
               static_cast<uint32_t>(
                   plan.State.OutputMerger.Blend.SourceColor)},
              {"blend_destination_color",
               static_cast<uint32_t>(
                   plan.State.OutputMerger.Blend.DestinationColor)},
              {"depth_test_enabled",
               plan.State.OutputMerger.Depth.TestEnabled},
              {"depth_write_enabled",
               plan.State.OutputMerger.Depth.WriteEnabled},
              {"depth_compare",
               static_cast<uint32_t>(
                   plan.State.OutputMerger.Depth.Compare)}}},
            {"textures", std::move(textures)},
            {"vertex_bindings", std::move(vertexBindings)},
            {"default_attributes", std::move(defaultAttributes)},
            {"tev_stages", std::move(tevStages)},
            {"combiner_buffer_color", draw.Packet.Registers[0x0FDU]},
        });
        phaseTiming.PicaDiagnosticsSeconds +=
            SecondsSince(drawPhaseStart);
      }
      if (!suppressNativeFrontendBackdropDraw && !(Fast::Vr::Active() && VrTownTestHidden(plan))) {
        // VR first person: the town's missing walls on their wall draws, its backdrops after them
        std::vector<Oot3dNativeGame::Oot3dPicaVulkanDrawPlan> townDraws;
        if (Fast::Vr::Active()) VrTownMeshes(plan, process.Memory(), townDraws);
        // The trials cave's landing room drawn as its changed collision (oot3d_vr_trials.h)
        VrTrialsMeshes(plan, process.Memory());
        // Late hands: the draws of first person's hands carry their frame's record of them
        // Tests: TRIAEVUM_VR_TEST_LINK_DRAWS=1 lists each new model instance among Link's own draws, with
        // where his actor keeps it - its handle's +0x14 or itself
        static const bool linkDraws = std::getenv("TRIAEVUM_VR_TEST_LINK_DRAWS") != nullptr;
        if (linkDraws && Fast::Vr::Active()) {
          static std::vector<uint64_t> known;
          const uint64_t identity = plan.Composition.NativeActorIdentity;
          const uint64_t instance = plan.Composition.TemporalIdentity.Instance;
          if (identity != 0U && (identity >> 32U) == 0U && instance != 0U &&
              std::find(known.begin(), known.end(), instance) == known.end()) {
            known.push_back(instance);
            std::string where;
            const auto player = static_cast<uint32_t>(identity);
            for (uint32_t offset = 0U; offset < 0x3000U; offset += 4U) {
              uint32_t word = 0U, inner = 0U;
              if (!process.Memory().Read32(player + offset, &word) || word == 0U) continue;
              char text[48];
              if (word == instance) {
                std::snprintf(text, sizeof(text), " +0x%X itself", offset);
                where += text;
              } else if ((word & 3U) == 0U && word > 0x100000U && process.Memory().Read32(word + 0x14U, &inner) &&
                         inner == instance) {
                std::snprintf(text, sizeof(text), " +0x%X handle", offset);
                where += text;
              }
            }
            std::fprintf(stderr, "TRIAEVUM_VR test link draws: new instance %08llX (%zu known) at %.2f s:%s\n",
                         static_cast<unsigned long long>(instance), known.size(),
                         std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(),
                         where.empty() ? " not in his actor" : where.c_str());
          }
        }
        if (Fast::Vr::Active()) {
          const uint64_t hands = Fast::Vr::PlayerHandsRenderer();
          const uint64_t identity = plan.Composition.NativeActorIdentity;
          if (hands != 0U && identity != 0U && (identity >> 32U) == 0U &&
              plan.Composition.TemporalIdentity.Instance == hands) {
            plan.VrHands = VrDrawnHandsNow();
            // His arms without his body: his tunic a second time, for the other sleeve (oot3d_vr_arms.h)
            if (Oot3dVrArms::gShown.load(std::memory_order_relaxed) == Oot3dVrArms::Shown::Alone && !plan.Textures.empty() &&
                Oot3dVrArms::TunicDraw(plan.VertexCount, plan.Textures.front().NativeContentHash)) {
              townDraws.push_back(plan);
              ++townDraws.back().SubmissionId;
              townDraws.back().Composition.TemporalIdentity.Part |= Oot3dVrArms::kSecondSleeve;
            }
          }
        }
        picaPresentationScheduler.Capture(std::move(plan));
        for (auto &townDraw : townDraws) picaPresentationScheduler.Capture(std::move(townDraw));
      }
      while (completionIndex < completions.size() &&
             completions[completionIndex].AfterDrawSubmissionId ==
                 draw.Id) {
        const auto &completion = completions[completionIndex++];
        if (!hostServices.SignalPicaInterrupt(process.Memory(),
                                              completion.Interrupt)) {
          throw std::runtime_error(
              "native PICA draw completion could not "
              "enter the GSP relay queue");
        }
        if (completion.Interrupt ==
            Oot3dNativeGame::Oot3dPicaInterruptId::P3d) {
          ++picaStats.CompletedP3dCount;
        } else if (completion.Interrupt ==
                   Oot3dNativeGame::Oot3dPicaInterruptId::Ppf) {
          ++picaStats.CompletedPpfCount;
        }
        ++picaStats.RecordedCompletionCount;
        signaledPicaCompletion = true;
      }
      lastSubmittedDrawId = draw.Id;
      while (
          displayTransferIndex < displayTransfers.size() &&
          displayTransfers[displayTransferIndex].AfterDrawSubmissionId ==
              draw.Id) {
        submitDisplayTransfer(displayTransfers[displayTransferIndex++]);
      }
      ++picaStats.DrawCount;
    }
    if (completionIndex != completions.size()) {
      throw std::runtime_error(
          "native PICA completion did not match a submitted draw");
    }
    while (memoryFillIndex < memoryFills.size()) {
      submitMemoryFill(memoryFills[memoryFillIndex++]);
    }
    if (displayTransferIndex != displayTransfers.size()) {
      throw std::runtime_error("native PICA display transfer did not "
                               "match a submitted draw");
    }
    signaledPicaCompletion =
        FlushNativeDependencies(true) || signaledPicaCompletion;
    if (!signaledPicaCompletion) {
      break;
    }
    phaseStart = std::chrono::steady_clock::now();
    processResult =
        RunUntilGuestWait(process, launch.WholeAotBlockBudget);
    const double resumedGuestSeconds = SecondsSince(phaseStart);
    phaseTiming.GuestSeconds += resumedGuestSeconds;
    phaseTiming.GuestInsidePicaSubmitSeconds += resumedGuestSeconds;
    RequireRunnableGuest(processResult);
    settleGuestSleeps(guestSleepDeadline);
  }
  if (drainPassesThisRefresh == kMaximumPicaDrainPassesPerRefresh &&
      (!submissionQueue.PendingDraws().empty() ||
       !submissionQueue.PendingCompletions().empty() ||
       !submissionQueue.PendingDisplayTransfers().empty() ||
       !submissionQueue.PendingMemoryFills().empty())) {
    throw std::runtime_error("native PICA completion chain exceeded "
                             "the per-refresh drain limit");
  }
  // Still asleep with this refresh's time used up: the game's long runs of short sleeps (while it starts and
  // loads, a thousand in a row, uploads among them). They are not hurried along - the game's clock is never put
  // ahead of its VBlanks - and a host call that meets the thread there has the game's GL buffer bindings kept for
  // it (HostCallGlBindingsScope).
  {
    // TRIAEVUM_GUEST_SLEEP_SETTLE_TRACE=1: what was carried through, every 10 s
    static const bool trace = std::getenv("TRIAEVUM_GUEST_SLEEP_SETTLE_TRACE") != nullptr;
    static uint64_t refreshes = 0U, withSleeps = 0U, sleeps = 0U, ticks = 0U, leftAsleep = 0U, mostSleeps = 0U;
    static auto traceAt = std::chrono::steady_clock::now();
    ++refreshes;
    withSleeps += guestSleeps.Sleeps != 0U ? 1U : 0U;
    sleeps += guestSleeps.Sleeps;
    ticks += guestSleeps.Ticks;
    mostSleeps = std::max<uint64_t>(mostSleeps, guestSleeps.Sleeps);
    leftAsleep += guestSleeps.StillAsleep ? 1U : 0U;
    if (trace && std::chrono::steady_clock::now() - traceAt >= std::chrono::seconds(10)) {
      traceAt = std::chrono::steady_clock::now();
      std::fprintf(stderr, "TRIAEVUM guest sleeps carried through (10 s): %llu of %llu refreshes, %llu sleeps "
                           "(%.2f ms of the game's time), at most %llu in a refresh, still asleep at the end of %llu\n",
                   static_cast<unsigned long long>(withSleeps), static_cast<unsigned long long>(refreshes),
                   static_cast<unsigned long long>(sleeps),
                   static_cast<double>(ticks) * 1000.0 / kCtrArm11TicksPerSecond,
                   static_cast<unsigned long long>(mostSleeps), static_cast<unsigned long long>(leftAsleep));
      refreshes = withSleeps = sleeps = ticks = mostSleeps = leftAsleep = 0U;
    }
  }
  picaStats.MaximumPicaDrainPassesPerRefresh = std::max<uint64_t>(
      picaStats.MaximumPicaDrainPassesPerRefresh, drainPassesThisRefresh);
  picaStats.RefreshesWithNativeDraws += refreshHadNativeDraws ? 1U : 0U;
  // The native letters of this update (the state its draws are built from),
  // kept for the frame that presents them.
  if (refreshHadNativeDraws) {
    RecordNativeButtonLabels();
  }
  phaseTiming.PicaSubmitSeconds += SecondsSince(picaSubmitStart);
}

void NativeA32WindowSession::RecordNativeButtonLabels() {
  // Off (Original 3DS), with touch or without TopScreen: nothing is read.
  // VR: the Ocarina staff's notes alone, for the Quest controller's glyphs - VrOcarinaGlyphs
  if (launch.UiProfile == Oot3dNativeGame::Oot3dUiProfile::TopScreen && Fast::Vr::Running() &&
      !(controlConfigRuntime && Oot3dNativeGame::TopScreenHudButtonGlyphsActive(
                                    activeTopScreenConfig.HudButtonLabels, controlConfigRuntime->ActivePromptSet()))) {
    Oot3dNativeGame::TopScreenNativeLabelRecord record;
    record.ThroughDraw = lastSubmittedDrawId;
    if (!Oot3dNativeGame::ReadTopScreenOcarinaStaffNotes(processStorage->Memory(), &record.StaffNotes))
      record.StaffNotes.clear();
    RecordVrDialogue(processStorage->Memory(), &record);
    nativeLabelFrames.Record(std::move(record));
    return;
  }
  if (launch.UiProfile != Oot3dNativeGame::Oot3dUiProfile::TopScreen || !controlConfigRuntime ||
      !Oot3dNativeGame::TopScreenHudButtonGlyphsActive(activeTopScreenConfig.HudButtonLabels,
                                                       controlConfigRuntime->ActivePromptSet())) {
    nativeLabelFrames.Reset();
    nativeLabelActionLetters.Reset();
    if (uiLifecycleBridgeStorage) (void)uiLifecycleBridgeStorage->TakeTopScreenActionLetters();
    if (wideItemsStorage) wideItemsStorage->SetHiddenItemsLabels({});
    return;
  }
  // The Items labels a glyph replaces are hidden in the native draw (the
  // ones without a binding keep their letter).
  if (wideItemsStorage) {
    const auto glyphs = Oot3dNativeGame::ResolveTopScreenHudButtonGlyphs(controlConfigRuntime->ActivePromptSet(),
                                                                        controlConfigRuntime->Snapshot().Config);
    const auto has = [&](Oot3dNativeGame::TopScreenHudButton button) {
      return glyphs[static_cast<std::size_t>(button)].has_value();
    };
    wideItemsStorage->SetHiddenItemsLabels({has(Oot3dNativeGame::TopScreenHudButton::X),
                                            has(Oot3dNativeGame::TopScreenHudButton::Y),
                                            has(Oot3dNativeGame::TopScreenHudButton::Zr),
                                            has(Oot3dNativeGame::TopScreenHudButton::Zl)});
  }
  auto &process = *processStorage;
  auto &uiLifecycleBridge = *uiLifecycleBridgeStorage;
  Oot3dNativeGame::TopScreenNativeLabelRecord record;
  record.ThroughDraw = lastSubmittedDrawId;
  if (!Oot3dNativeGame::ReadTopScreenOcarinaStaffNotes(process.Memory(), &record.StaffNotes))
    record.StaffNotes.clear();
  if (Fast::Vr::Running()) RecordVrDialogue(process.Memory(), &record);
  // The Items labels while the page is redrawn on the upper screen.
  if (widescreenProjection.TopScreenPausePageRedrawActive &&
      !Oot3dNativeGame::ReadTopScreenItemsPageButtonLabels(process.Memory(), &record.ItemsLabels))
    record.ItemsLabels.clear();
  // The A ring's letter only from a Quest materialization that ran (a letter
  // read for an earlier frame is not this frame's), paired with the records
  // in order: an update split across two refreshes leaves one record without
  // its materialization and the neighbouring one with two.
  auto actionLetters = nativeLabelActionLetters.Next(uiLifecycleBridge.TakeTopScreenActionLetters());
  if (actionLetters.FillsPrevious) nativeLabelFrames.SetLatestActionLetter(std::move(actionLetters.Previous));
  record.ActionLetter = std::move(actionLetters.Current);
  nativeLabelFrames.Record(std::move(record));
}

// Presents the host frame: selects the top-screen transfer and replays the visual frame or its samples.
void NativeA32WindowSession::PresentVisualFrame(
    const double &presentationElapsedSeconds,
    const float &visualInterpolationAlpha) {
  auto &hostServices = *hostServicesStorage;
  auto &process = *processStorage;
  auto &uiLifecycleBridge = *uiLifecycleBridgeStorage;
  auto &api = *apiPointer;
  auto &picaSemanticTrace = *picaSemanticTraceStorage;
  CpuProbe::Scope cpuVisual(CpuProbe::Phase::VisualPresentation);
  const auto visualPresentationStart = std::chrono::steady_clock::now();
  constexpr auto presentationRenderTargetNamespace =
      kVisualInterpolationRenderTargetNamespace;
  const bool lcdForceBlack = hostServices.LcdForceBlack();
  const auto topFramebuffer = hostServices.TopFramebuffer();
  const Oot3dNativeGame::Oot3dPicaDisplayTransferSubmission
      *traceSelectedTopTransfer = nullptr;
  if (topFramebuffer.has_value()) {
    auto traceSelected =
        displayTransfersByOutput.find(topFramebuffer->AddressLeft);
    if (traceSelected == displayTransfersByOutput.end() &&
        topFramebuffer->AddressRight != topFramebuffer->AddressLeft) {
      traceSelected =
          displayTransfersByOutput.find(topFramebuffer->AddressRight);
    }
    if (traceSelected != displayTransfersByOutput.end()) {
      traceSelectedTopTransfer = &traceSelected->second;
    }
  }
  picaSemanticTrace.RecordPresentationSelection(
      presentationFrameCount, frameCount, lcdForceBlack,
      topFramebuffer.has_value()
          ? std::optional<uint32_t>(topFramebuffer->AddressLeft)
          : std::nullopt,
      topFramebuffer.has_value()
          ? std::optional<uint32_t>(topFramebuffer->AddressRight)
          : std::nullopt,
      traceSelectedTopTransfer);
  if (!lcdForceBlack) {
    if (topFramebuffer.has_value()) {
      auto selected =
          displayTransfersByOutput.find(topFramebuffer->AddressLeft);
      if (selected == displayTransfersByOutput.end() &&
          topFramebuffer->AddressRight != topFramebuffer->AddressLeft) {
        selected =
            displayTransfersByOutput.find(topFramebuffer->AddressRight);
      }
      if (selected != displayTransfersByOutput.end()) {
        // Guest side: transfer selection, frame completion and the
        // guest-memory reads the renderer needs. The rest runs as one
        // render command, in renderer order.
        const auto topSelection = selected->second;
        std::shared_ptr<Oot3dNativeGame::Oot3dPicaVisualFrame>
            completedFrame;
        // Guest frames completed before the selected one while the host
        // fell behind: canonical work and interpolation history only.
        std::shared_ptr<std::vector<Oot3dNativeGame::Oot3dPicaVisualFrame>>
            supersededFrames;
        std::vector<Fast::Extension::GrassInteractor> frameActors;
        bool suppressTopScreenBackdrop = false;
        if (topSelection.CompletionId !=
            lastSelectedTopTransferCompletionId) {
          lastSelectedTopTransferCompletionId =
              topSelection.CompletionId;
          ++picaStats.SelectedTopTransferCount;
          // TopScreen draws the relocated lower menu onto the upper target
          // after the upper snapshot: that work completes the same frame.
          // Reframed's file selection draws inside the upper pass instead.
          const bool relocatedFrontend =
              Oot3dNativeGame::ShouldSuppressTopScreenFrontendBackdrop(
                  launch.UiProfile,
                  uiLifecycleBridge.NativeFrontendPresentationActive()) &&
              !Oot3dNativeGame::TopScreenReframedFileSelect::Active(process.Memory());
          const auto frontendMenuCanvases =
              Oot3dNativeGame::TopScreenFrontendMenuCanvases();
          auto finishedFrames = picaPresentationScheduler.FinishFrames(
              topSelection, topDisplayOutputs,
              relocatedFrontend
                  ? std::span<const Oot3dNativeGame::Oot3dPicaViewportState>(
                        frontendMenuCanvases)
                  : std::span<const Oot3dNativeGame::Oot3dPicaViewportState>());
          if (std::find(topDisplayOutputs.begin(), topDisplayOutputs.end(),
                        topSelection.OutputPhysicalAddress) == topDisplayOutputs.end()) {
            if (topDisplayOutputs.size() == 4U)
              topDisplayOutputs.erase(topDisplayOutputs.begin());
            topDisplayOutputs.push_back(topSelection.OutputPhysicalAddress);
          }
          // VR: a save's frames under the panel are not shown - the eyes keep drawing the held frame (vrVisualHold)
          if (vrVisualHold && Fast::Vr::Active()) finishedFrames.clear();
          std::optional<Oot3dNativeGame::Oot3dPicaVisualFrame> finished;
          if (!finishedFrames.empty()) {
            finished = std::move(finishedFrames.back());
            finishedFrames.pop_back();
            if (!finishedFrames.empty())
              supersededFrames = std::make_shared<
                  std::vector<Oot3dNativeGame::Oot3dPicaVisualFrame>>(
                  std::move(finishedFrames));
          }
          if (finished.has_value()) {
            // The native letters of the frame now presented (button labels).
            presentedNativeLabels.reset();
            if (nativeLabelFrames.Size() != 0U && !finished->Draws.empty()) {
              const auto lastDraw = finished->Draws.back().SubmissionId;
              if (const auto *labels = nativeLabelFrames.ForFrame(lastDraw)) {
                presentedNativeLabels = *labels;
                // The Items page leaves its rest (slides) in the update that
                // submits this frame: no glyph on a moving page.
                const auto *decoding = nativeLabelFrames.Decoding(lastDraw);
                if (decoding != nullptr && decoding->ItemsLabels.empty())
                  presentedNativeLabels->ItemsLabels.clear();
              }
            }
            if (titleSession && titleSession->HasButtonOverlay()) {
              std::vector<uint64_t> overlayDraws;
              overlayDraws.reserve(finished->Draws.size());
              for(const auto& draw:finished->Draws)overlayDraws.push_back(draw.SubmissionId);
              titleSession->SelectButtonOverlay(overlayDraws);
            }
            frameActors = titleSession
                ? titleSession->ActorInteractions(process.Memory(), finished->Sequence)
                : Oot3dNativeGame::CollectNativeActorInteractions(
                      process.Memory(), sceneViewProbe.Stats().LastPlayStateAddress,
                      finished->Sequence);
            ++visualStats.SnapshotCount;
            suppressTopScreenBackdrop = relocatedFrontend;
            completedFrame =
                std::make_shared<Oot3dNativeGame::Oot3dPicaVisualFrame>(
                    std::move(*finished));
          }
        }
        renderStream.Submit([&, topSelection, completedFrame, supersededFrames,
                             frameActors, suppressTopScreenBackdrop,
                             presentationElapsedSeconds,
                             visualInterpolationAlpha, frameCount = frameCount,
                             vrPosition = vrSamplePosition, vrRefresh = vrFrameRefresh,
                             vrDialogue = Fast::Vr::Active() ? VrShownDialogue(presentedNativeLabels) : Fast::Vr::DialoguePage{},
                             guestReferences =
                                 CollectGuestCopyReferences()] {
        if (rendererFrameSkipped) return;
        const auto vrPictureStarted = std::chrono::steady_clock::now();
        if (Fast::Vr::Active()) Fast::Vr::SetRenderDialogue(vrDialogue);   // The panel's scan-out below lays its page out
        guestCopyReferences = guestReferences;
        bool presentedVisualSample = false;
        bool selectedNewVisualFrame = false;
        // VR: where between the previous and the latest game frame this picture samples, on the game's refresh
        // timeline (VrSampleClock), instead of the scheduler's 30 Hz sample phase, which is not tied to when a
        // game frame arrives: with it the in-between pictures are not evenly spaced in game time
        const bool vrSamples = Fast::Vr::Active() && VrSampleClockEnabled() &&
                               visualSampleCadence.FixedSampleMultiplier() == 0U;
        const auto vrSampleAlpha = [&](float schedulerAlpha) {
          return vrSamples && vrSampleClock.Ready() ? vrSampleClock.Alpha(vrPosition) : schedulerAlpha;
        };
        // The picture's sample for the pacing record: 0 the newest frame alone, 1 a new frame's first picture,
        // 2 a picture between the same two frames again; -1 none (the last picture shown again)
        int vrPictureKind = -1;
        float vrPictureAlpha = 1.0F;
        // VR: a picture drawn once per eye (the right eye in a namespace of its own, its targets
        // and display), each eye from where the head is now (fast/vr/vr_head.h); with the HUD
        // panel the eyes leave out the top screen's UI draws, which a third replay (eye 2) draws
        // alone for the panel. False outside VR: the caller draws the picture as usual.
        const auto executeVrSample =
            [&](const Oot3dNativeGame::Oot3dPicaVisualFrameViewSample &sample,
                Oot3dNativeGame::Oot3dPicaPresentationExecutionKind kind,
                const Fast::Extension::NativeFrameTemporalSample &temporalSample,
                const Fast::Vr::AppliedView &drawn) {
          if (!Fast::Vr::Active()) return false;
          Fast::Vr::NotePictureKind(static_cast<int>(kind));
          const auto started = std::chrono::steady_clock::now();
          if (Fast::Vr::RenderCinema() && !Fast::Vr::CinemaStereo()) {
            // The flat cinema: one picture, the game's own view, its UI in it. (In 3D the eyes are
            // drawn as below, each from its cinema camera, the UI on the HUD panel the headset
            // lays on the screen.)
            Fast::Vr::BeginPresentedView(drawn);
            Fast::Vr::SetRenderEye(-1);
            ExecuteVisualSample(sample, kind, true, temporalSample);
            Fast::Vr::NoteEyesDrawn(SecondsSince(started),
                                    kind != Oot3dNativeGame::Oot3dPicaPresentationExecutionKind::CurrentFrame);
            return true;
          }
          const bool vrStereo = Fast::Vr::StereoActive();
          uint32_t vrHudWidth = 0U, vrHudHeight = 0U;
          const bool vrHudSplit = Fast::Vr::HudExtent(&vrHudWidth, &vrHudHeight) &&
                                  picaPresentationScheduler.VrUiSplitUseful(sample);
          // The HUD panel hidden (vr.cfg hud_layer, the default): the eyes still leave the top
          // screen's UI out, and its replay for the panel is not drawn at all
          const bool vrHudUi = vrHudSplit && Fast::Vr::HudLayerVisible();
          using VrUiSplit = Oot3dNativeGame::Oot3dPicaPresentationScheduler::VrUiSplit;
          if (vrHudSplit) picaPresentationScheduler.SetVrUiSplit(VrUiSplit::OmitTopUi);
          Fast::Vr::BeginPresentedView(drawn);
          // Single-pass stereo (vr.cfg single_pass): both eyes in one pass, side by side on the
          // stereo atlas, each draw prepared once and recorded for each eye - not with an effect
          // that keeps per-eye state (the grass, ambient occlusion, reflections, per-pixel lighting,
          // shadows), nor when the frame copies its picture (an effect sampling the copy would
          // see both eyes): those keep the two passes
          const auto &vrSettings = Fast::Vr::CurrentSettings();
          bool singlePass = vrStereo && vrSettings.SinglePass && !Fast::Vr::RenderCinema() && !vrSettings.Grass &&
                            !vrSettings.AmbientOcclusion && !vrSettings.Reflections && !vrSettings.EnhancedLighting &&
                            !vrSettings.Shadows;
          for (const auto &transfer : sample.DisplayTransfers)
            if (transfer.InputPhysicalAddress == sample.TopTransfer.InputPhysicalAddress &&
                transfer.OutputPhysicalAddress != sample.TopTransfer.OutputPhysicalAddress)
              singlePass = false;
          auto passStarted = std::chrono::steady_clock::now();
          if (singlePass) {
            Fast::Vr::SetRenderEye(Fast::Vr::kRenderBothEyes);
            ExecuteVisualSample(sample, kind, true, temporalSample, Fast::Vr::kStereoAtlasRenderTargetNamespace);
            Fast::Vr::NotePassDrawn(0, SecondsSince(passStarted));
          } else {
            if (vrStereo || vrHudSplit) Fast::Vr::SetRenderEye(0);
            ExecuteVisualSample(sample, kind, true, temporalSample);
            Fast::Vr::NotePassDrawn(0, SecondsSince(passStarted));
          }
          if (vrStereo && !singlePass) {
            Fast::Vr::SetRenderEye(1);
            passStarted = std::chrono::steady_clock::now();
            ExecuteVisualSample(sample, kind, true, temporalSample, kVrRightEyeRenderTargetNamespace);
            Fast::Vr::NotePassDrawn(1, SecondsSince(passStarted));
          }
          if (vrHudUi) {
            picaPresentationScheduler.SetVrUiSplit(VrUiSplit::TopUiOnly);
            Fast::Vr::SetRenderEye(2);
            // The game frame this replay draws from: the panel's image is drawn once a game frame - the
            // UI's draws are the current frame's in every picture between two game frames
            Fast::Vr::NoteHudGameFrame(sample.Draws.empty() || sample.Draws.back().BasePlan == nullptr
                                           ? 0U
                                           : sample.Draws.back().BasePlan->SubmissionId);
            passStarted = std::chrono::steady_clock::now();
            vrHudNamespace = vrDialogue.Fine ? kVrDialogueRenderTargetNamespace : kVrHudRenderTargetNamespace;
            ExecuteVisualSample(sample, kind, true, temporalSample, vrHudNamespace);
            Fast::Vr::NotePassDrawn(2, SecondsSince(passStarted));
            picaPresentationScheduler.SetVrUiSplit(VrUiSplit::None);
          } else if (vrHudSplit) {
            picaPresentationScheduler.SetVrUiSplit(VrUiSplit::None);
          }
          Fast::Vr::SetRenderEye(-1);
          Fast::Vr::NoteEyesDrawn(SecondsSince(started),
                                  kind != Oot3dNativeGame::Oot3dPicaPresentationExecutionKind::CurrentFrame);
          return true;
        };
        {
          // VR: the new frames on the refresh timeline, those the host fell behind on just before the latest
          if (completedFrame != nullptr) {
            const uint64_t superseded = supersededFrames != nullptr ? supersededFrames->size() : 0U;
            for (uint64_t index = 0U; index < superseded; ++index)
              vrSampleClock.NoteFrame(vrRefresh > superseded - index ? vrRefresh - (superseded - index) : 0U);
            vrSampleClock.NoteFrame(vrRefresh);
          }
          if (completedFrame != nullptr && supersededFrames != nullptr) {
            for (auto &superseded : *supersededFrames) {
              auto &sample = visualFrameSampleScratch;
              (void)Oot3dNativeGame::ViewOot3dPicaVisualFrame(
                  superseded, sample, true);
              const auto nativeTemporalSample =
                  Fast::Extension::BuildNativeFrameTemporalSample(
                      frameCompositionPolicy,
                      Fast::Extension::NativeFrameTemporalSampleKind::
                          Authoritative,
                      superseded.Sequence, superseded.Sequence,
                      visualContinuityEpoch, 1.0F,
                      static_cast<float>(presentationElapsedSeconds));
              const auto nativeStarted = std::chrono::steady_clock::now();
              if (VrCanonicalPassLazy(sample)) {
                // Left to when its image is wanted: CatchUpCanonicalFrames
                vrCanonicalStale = true;
                vrCanonicalElapsedSeconds = presentationElapsedSeconds;
                ++vrCanonicalPassesLeftOut;
              } else {
                CatchUpCanonicalFrames();
                (void)Oot3dNativeGame::ViewOot3dPicaVisualFrame(superseded, sample, true);
                ExecuteVisualSample(
                    sample,
                    Oot3dNativeGame::Oot3dPicaPresentationExecutionKind::
                        NativeFrame,
                    false, nativeTemporalSample,
                    kNativeDependencyRenderTargetNamespace);
                vrCanonicalThrough = superseded.Sequence;
                if (Fast::Vr::Active()) Fast::Vr::NotePassDrawn(3, SecondsSince(nativeStarted));
              }
              if (visualInterpolationEnabled) {
                Oot3dNativeGame::ComposeTopScreenFrontendFrame(
                    superseded, suppressTopScreenBackdrop);
                preparedVisualTransition.Reset();
                if (latestVisualFrame.has_value())
                  previousVisualFrame = std::move(latestVisualFrame);
                latestVisualFrame = std::move(superseded);
              }
            }
          }
          if (completedFrame != nullptr) {
            std::optional<Oot3dNativeGame::Oot3dPicaVisualFrame>
                currentVisualFrame(std::move(*completedFrame));
            Fast::Extension::GrassInteractionBridge::Instance().PublishFrame(
                currentVisualFrame->Sequence, frameActors);
            selectedNewVisualFrame = true;
            auto &sample = visualFrameSampleScratch;
            // Keep the canonical target complete independently of the
            // delayed visual target. Raw-copy prefixes have already
            // executed; only the native suffix remains here.
            (void)Oot3dNativeGame::ViewOot3dPicaVisualFrame(
                *currentVisualFrame, sample, true);
            const auto nativeTemporalSample =
                Fast::Extension::BuildNativeFrameTemporalSample(
                    frameCompositionPolicy,
                    Fast::Extension::NativeFrameTemporalSampleKind::
                        Authoritative,
                    currentVisualFrame->Sequence,
                    currentVisualFrame->Sequence, visualContinuityEpoch,
                    1.0F, static_cast<float>(presentationElapsedSeconds));
            const auto nativeStarted = std::chrono::steady_clock::now();
            // TRIAEVUM_VR_NATIVE_PASS=test: the left-out frames made every 150th game frame, as a read
            // of the framebuffer would - the late path run without waiting for the game to want it
            if (static const bool test = [] {
                  const char *value = std::getenv("TRIAEVUM_VR_NATIVE_PASS");
                  return value != nullptr && std::string_view(value) == "test";
                }(); test) {
              static uint32_t frames = 0U;
              if (++frames % 150U == 0U) {
                CatchUpCanonicalFrames();
                (void)Oot3dNativeGame::ViewOot3dPicaVisualFrame(*currentVisualFrame, sample, true);
              }
            }
            if (VrCanonicalPassLazy(sample)) {
              // VR: nothing reads the game's own framebuffer in play (no dependency flush in whole
              // sessions), yet this pass costs the render thread as much as an eyes' picture, thirty
              // times a second (on the Quest about 4.6 ms a frame against the eyes' 4.5 ms). Left out
              // until its image is wanted: CatchUpCanonicalFrames.
              vrCanonicalStale = true;
              vrCanonicalElapsedSeconds = presentationElapsedSeconds;
              ++vrCanonicalPassesLeftOut;
            } else {
              CatchUpCanonicalFrames();
              (void)Oot3dNativeGame::ViewOot3dPicaVisualFrame(*currentVisualFrame, sample, true);
              ExecuteVisualSample(
                  sample,
                  Oot3dNativeGame::Oot3dPicaPresentationExecutionKind::
                      NativeFrame,
                  false, nativeTemporalSample,
                  kNativeDependencyRenderTargetNamespace);
              vrCanonicalThrough = currentVisualFrame->Sequence;
              if (Fast::Vr::Active()) Fast::Vr::NotePassDrawn(3, SecondsSince(nativeStarted));
            }
            Oot3dNativeGame::ComposeTopScreenFrontendFrame(
                *currentVisualFrame, suppressTopScreenBackdrop);
            if (!visualInterpolationEnabled) {
              if (Oot3dNativeGame::ViewOot3dPicaVisualFrame(
                      *currentVisualFrame, sample)) {
                const auto temporalSample =
                    Fast::Extension::BuildNativeFrameTemporalSample(
                        frameCompositionPolicy,
                        Fast::Extension::NativeFrameTemporalSampleKind::
                            Authoritative,
                        currentVisualFrame->Sequence,
                        currentVisualFrame->Sequence,
                        visualContinuityEpoch, 1.0F,
                        static_cast<float>(
                            presentationElapsedSeconds));
                if (!executeVrSample(sample, Oot3dNativeGame::Oot3dPicaPresentationExecutionKind::CurrentFrame,
                                     temporalSample, currentVisualFrame->VrView))
                  ExecuteVisualSample(
                      sample,
                      Oot3dNativeGame::
                          Oot3dPicaPresentationExecutionKind::CurrentFrame,
                      true, temporalSample);
                ++visualStats.DirectFramesPresented;
                ++visualStats.SamplesPresented;
                visualStats.SampleDrawCount += sample.Draws.size();
                presentedVisualSample = true;
                vrPictureKind = 0, vrPictureAlpha = 1.0F;
              }
              // Direct gameplay modes retain no cross-frame matching
              // history. The scheduler keeps only the executed scanout
              // snapshot needed if presentation temporarily outruns
              // simulation.
              preparedVisualTransition.Reset();
              previousVisualFrame.reset();
              latestVisualFrame.reset();
              latestVisualTransitionContinuous = false;
            } else {
              bool resynchronizeVisualNamespace =
                  !latestVisualFrame.has_value();
              if (latestVisualFrame.has_value()) {
                const bool transitionPrepared =
                    preparedVisualTransition.Prepare(
                        *latestVisualFrame, *currentVisualFrame,
                        &visualInterpolationTiming);
                const auto &transition =
                    preparedVisualTransition.Stats();
                const float sampleAlpha =
                    TestSampleAlpha(vrSampleAlpha(visualSampleCadence.Resolve(
                        true, visualInterpolationAlpha)));
                const bool visualSampleReady =
                    transitionPrepared &&
                    preparedVisualTransition.Sample(
                        *latestVisualFrame, *currentVisualFrame,
                        sampleAlpha, sample,
                        &visualInterpolationTiming);
                ++visualStats.TransitionCount;
                visualStats.MatchedDrawCount += transition.MatchedDraws;
                visualStats.StrictUniqueMatchedDrawCount +=
                    transition.StrictUniqueMatchedDraws;
                visualStats.StrictOrdinalMatchedDrawCount +=
                    transition.StrictOrdinalMatchedDraws;
                visualStats.StructuralOrdinalMatchedDrawCount +=
                    transition.StructuralOrdinalMatchedDraws;
                visualStats.PipelineOrdinalMatchedDrawCount +=
                    transition.PipelineOrdinalMatchedDraws;
                visualStats.ChangedContinuousDrawCount +=
                    transition.ChangedContinuousDraws;
                visualStats.ChangedPerInstanceVertexDrawCount +=
                    transition.ChangedPerInstanceVertexDraws;
                visualStats.ChangedPerVertexDrawCount +=
                    transition.ChangedPerVertexDraws;
                visualStats.AmbiguousPreviousDrawCount +=
                    transition.AmbiguousPreviousDraws;
                visualStats.AmbiguousCurrentDrawCount +=
                    transition.AmbiguousCurrentDraws;
                visualStats.UnmatchedPreviousDrawCount +=
                    transition.UnmatchedPreviousDraws;
                visualStats.UnmatchedCurrentDrawCount +=
                    transition.UnmatchedCurrentDraws;
                const double continuityThreshold =
                    visualContinuityTracker.CurrentThreshold();
                const bool continuousTransition =
                    transitionPrepared &&
                    visualContinuityTracker.Accept(transition);
                latestVisualTransitionContinuous = continuousTransition;
                visualStats.DiscontinuityCount +=
                    continuousTransition ? 0U : 1U;
                if (launch.ExtendedDiagnostics) {
                  if (visualTransitionEvents.size() == 1024U) {
                    visualTransitionEvents.erase(
                        visualTransitionEvents.begin());
                  }
                  visualTransitionEvents.push_back({
                      {"host_frame", frameCount},
                      {"previous_sequence",
                       latestVisualFrame->Sequence},
                      {"current_sequence",
                       currentVisualFrame->Sequence},
                      {"matched_draws", transition.MatchedDraws},
                      {"strict_unique_matched_draws",
                       transition.StrictUniqueMatchedDraws},
                      {"strict_ordinal_matched_draws",
                       transition.StrictOrdinalMatchedDraws},
                      {"structural_ordinal_matched_draws",
                       transition.StructuralOrdinalMatchedDraws},
                      {"pipeline_ordinal_matched_draws",
                       transition.PipelineOrdinalMatchedDraws},
                      {"changed_per_instance_vertex_draws",
                       transition.ChangedPerInstanceVertexDraws},
                      {"changed_per_vertex_draws",
                       transition.ChangedPerVertexDraws},
                      {"unmatched_previous_draws",
                       transition.UnmatchedPreviousDraws},
                      {"unmatched_current_draws",
                       transition.UnmatchedCurrentDraws},
                      {"top_target_matched_draws",
                       transition.TopTargetMatchedDraws},
                      {"matched_draw_coverage",
                       transition.MatchedDrawCoverage},
                      {"median_normalized_continuous_delta",
                       transition.MedianNormalizedContinuousDelta},
                      {"p90_normalized_continuous_delta",
                       transition.P90NormalizedContinuousDelta},
                      {"continuity_threshold", continuityThreshold},
                      {"continuous", continuousTransition},
                  });
                }
                if (continuousTransition && visualSampleReady) {
                  const auto temporalSample =
                      Fast::Extension::BuildNativeFrameTemporalSample(
                          frameCompositionPolicy,
                          Fast::Extension::NativeFrameTemporalSampleKind::
                              Transition,
                          latestVisualFrame->Sequence,
                          currentVisualFrame->Sequence,
                          visualContinuityEpoch, sampleAlpha,
                          static_cast<float>(
                              presentationElapsedSeconds));
                  if (!executeVrSample(sample,
                                       Oot3dNativeGame::Oot3dPicaPresentationExecutionKind::InterpolatedFrame,
                                       temporalSample,
                                       Fast::Vr::InterpolateView(latestVisualFrame->VrView,
                                                                 currentVisualFrame->VrView, sampleAlpha)))
                    ExecuteVisualSample(
                        sample,
                        Oot3dNativeGame::
                            Oot3dPicaPresentationExecutionKind::
                                InterpolatedFrame,
                        true, temporalSample);
                  ++visualStats.SamplesPresented;
                  visualStats.SampleDrawCount += sample.Draws.size();
                  visualStats.InterpolatedDrawCount +=
                      sample.InterpolatedDraws;
                  visualStats.InterpolatedPerInstanceVertexDrawCount +=
                      sample.InterpolatedPerInstanceVertexDraws;
                  visualStats.InterpolatedPerVertexDrawCount +=
                      sample.InterpolatedPerVertexDraws;
                  presentedVisualSample = true;
                  vrPictureKind = 1, vrPictureAlpha = sampleAlpha;
                } else {
                  resynchronizeVisualNamespace = true;
                }
              }
              if (resynchronizeVisualNamespace &&
                  Oot3dNativeGame::ViewOot3dPicaVisualFrame(
                      *currentVisualFrame, sample)) {
                preparedVisualTransition.Reset();
                ++visualContinuityEpoch;
                const auto temporalSample =
                    Fast::Extension::BuildNativeFrameTemporalSample(
                        frameCompositionPolicy,
                        Fast::Extension::NativeFrameTemporalSampleKind::
                            Resynchronized,
                        currentVisualFrame->Sequence,
                        currentVisualFrame->Sequence,
                        visualContinuityEpoch, 1.0F,
                        static_cast<float>(
                            presentationElapsedSeconds));
                if (!executeVrSample(sample, Oot3dNativeGame::Oot3dPicaPresentationExecutionKind::CurrentFrame,
                                     temporalSample, currentVisualFrame->VrView))
                  ExecuteVisualSample(
                      sample,
                      Oot3dNativeGame::
                          Oot3dPicaPresentationExecutionKind::CurrentFrame,
                      true, temporalSample);
                ++visualStats.NamespaceResyncCount;
                ++visualStats.SamplesPresented;
                visualStats.SampleDrawCount += sample.Draws.size();
                presentedVisualSample = true;
                vrPictureKind = 0, vrPictureAlpha = 1.0F;
              }
              if (latestVisualFrame.has_value()) {
                previousVisualFrame = std::move(latestVisualFrame);
              } else {
                latestVisualTransitionContinuous = false;
              }
              latestVisualFrame = std::move(currentVisualFrame);
            }
          }
        }
        if (!selectedNewVisualFrame && !presentedVisualSample &&
            visualInterpolationEnabled &&
            latestVisualTransitionContinuous &&
            previousVisualFrame.has_value() &&
            latestVisualFrame.has_value() &&
            preparedVisualTransition.Ready()) {
          auto &sample = visualFrameSampleScratch;
          const float sampleAlpha =
              TestSampleAlpha(vrSampleAlpha(visualSampleCadence.Resolve(
                  false, visualInterpolationAlpha)));
          if (preparedVisualTransition.Sample(
                  *previousVisualFrame, *latestVisualFrame, sampleAlpha,
                  sample, &visualInterpolationTiming)) {
            const auto temporalSample =
                Fast::Extension::BuildNativeFrameTemporalSample(
                    frameCompositionPolicy,
                    Fast::Extension::NativeFrameTemporalSampleKind::
                        Transition,
                    previousVisualFrame->Sequence,
                    latestVisualFrame->Sequence,
                    visualContinuityEpoch, sampleAlpha,
                    static_cast<float>(presentationElapsedSeconds));
            if (!executeVrSample(sample, Oot3dNativeGame::Oot3dPicaPresentationExecutionKind::RepeatedFrame,
                                 temporalSample,
                                 Fast::Vr::InterpolateView(previousVisualFrame->VrView,
                                                           latestVisualFrame->VrView, sampleAlpha)))
              ExecuteVisualSample(
                  sample,
                  Oot3dNativeGame::
                      Oot3dPicaPresentationExecutionKind::RepeatedFrame,
                  true, temporalSample);
            ++visualStats.SamplesPresented;
            visualStats.SampleDrawCount += sample.Draws.size();
            visualStats.InterpolatedDrawCount += sample.InterpolatedDraws;
            visualStats.InterpolatedPerInstanceVertexDrawCount +=
                sample.InterpolatedPerInstanceVertexDraws;
            visualStats.InterpolatedPerVertexDrawCount +=
                sample.InterpolatedPerVertexDraws;
            presentedVisualSample = true;
            vrPictureKind = 2, vrPictureAlpha = sampleAlpha;
          }
        }
        if (!presentedVisualSample &&
            picaPresentationScheduler.HasSnapshot(
                topSelection,
                presentationRenderTargetNamespace)) {
          const auto started = std::chrono::steady_clock::now();
          const bool vrStereo = Fast::Vr::StereoActive();
          if (vrStereo) Fast::Vr::SetRenderEye(0);
          if (!picaPresentationScheduler.PresentExisting(
                  api, topSelection,
                  presentationRenderTargetNamespace, &renderError)) {
            throw std::runtime_error(
                "native top-screen scheduled scanout failed: " +
                renderError);
          }
          // VR stereo: the right eye's snapshot into the canvas's right half
          if (vrStereo && picaPresentationScheduler.HasSnapshot(
                              topSelection, kVrRightEyeRenderTargetNamespace)) {
            Fast::Vr::SetRenderEye(1);
            if (!picaPresentationScheduler.PresentExisting(
                    api, topSelection, kVrRightEyeRenderTargetNamespace,
                    &renderError)) {
              throw std::runtime_error(
                  "native top-screen right-eye scanout failed: " +
                  renderError);
            }
          }
          // VR's HUD panel: the UI replay's snapshot (the panel starts each frame clear)
          uint32_t vrHudWidth = 0U, vrHudHeight = 0U;
          if (Fast::Vr::HudExtent(&vrHudWidth, &vrHudHeight) && picaPresentationScheduler.VrHudDrawn() &&
              picaPresentationScheduler.HasSnapshot(topSelection, vrHudNamespace)) {
            Fast::Vr::SetRenderEye(2);
            if (!picaPresentationScheduler.PresentExisting(
                    api, topSelection, vrHudNamespace, &renderError)) {
              throw std::runtime_error(
                  "native top-screen HUD scanout failed: " + renderError);
            }
          }
          Fast::Vr::SetRenderEye(-1);
          rendererTiming->VisualReplaySeconds += SecondsSince(started);
          ++visualStats.ReusedSnapshotPresentations;
        }
        // VR pacing: this picture's sample, completed with its render-thread stages at the frame's end
        if (Fast::Vr::Active()) {
          vrRenderPictureSeconds = SecondsSince(vrPictureStarted);
          Oot3dNativeGame::VrPacingMonitor::Picture picture;
          picture.Serial = ++vrPictureSerial;
          picture.Kind = vrPictureKind;
          picture.Previous = vrSampleClock.Previous();
          picture.Latest = vrSampleClock.Latest();
          picture.Alpha = vrPictureAlpha;
          picture.Position = vrPosition;
          // Shown again (no sample): the game time of the picture before
          picture.SampleTime = vrPictureKind < 0 ? -1.0 : vrSampleClock.SampleTime(vrPictureAlpha);
          picture.ClockElapsed = presentationElapsedSeconds;
          const uint32_t rate = Fast::Vr::PresentationRateHz();
          picture.Period = rate != 0U ? 1.0 / static_cast<double>(rate) : 0.0;
          picture.MissedSlots = Fast::Vr::MissedPictureSlots();
          picture.PacedByHeadset = Fast::Vr::PacedByHeadsetFrames();
          picture.HeadsetFrame = Fast::Vr::HeadsetFrameCount();
          picture.DisplayTimeNs = Fast::Vr::HeadsetDisplayTimeNs();
          vrPacing.SetModes(VrPictureClockEnabled(), vrSamples);
          vrPacing.BeginPicture(picture);
        }
        });
      }
    }

    const bool presentNativeBottomFrontend =
        Oot3dNativeGame::ShouldPresentNativeBottomFrontend(
            launch.UiProfile,
            uiLifecycleBridge.NativeFrontendPresentationActive());
    const auto bottomFramebuffer = hostServices.BottomFramebuffer();
    // VR mode: the lower screen's newest display transfer is the wrist panel's picture, whether
    // or not the UI profile shows the lower screen in the window (fast/vr/vr_head.h).
    if (Fast::Vr::Active() && bottomFramebuffer.has_value()) {
      auto vrLower = displayTransfersByOutput.find(bottomFramebuffer->AddressLeft);
      if (vrLower == displayTransfersByOutput.end() && bottomFramebuffer->AddressRight != 0U)
        vrLower = displayTransfersByOutput.find(bottomFramebuffer->AddressRight);
      if (vrLower != displayTransfersByOutput.end())
        Fast::Vr::NoteLowerScreen(presentationRenderTargetNamespace,
                                  vrLower->second.OutputPhysicalAddress);
    }
    if (presentNativeBottomFrontend &&
        bottomFramebuffer.has_value()) {
      ++picaStats.NativeFrontendPresentationActiveCount;
      auto selectedBottom =
          displayTransfersByOutput.find(bottomFramebuffer->AddressLeft);
      if (selectedBottom == displayTransfersByOutput.end() &&
          bottomFramebuffer->AddressRight != 0U &&
          bottomFramebuffer->AddressRight !=
              bottomFramebuffer->AddressLeft) {
        selectedBottom = displayTransfersByOutput.find(
            bottomFramebuffer->AddressRight);
      }
      picaStats.NativeFrontendBottomTransferHitCount +=
          selectedBottom != displayTransfersByOutput.end() ? 1U : 0U;
      if (selectedBottom != displayTransfersByOutput.end()) {
        renderStream.Submit(
            [&, bottomSelection = selectedBottom->second] {
              if (rendererFrameSkipped ||
                  !picaPresentationScheduler.HasSnapshot(
                      bottomSelection,
                      presentationRenderTargetNamespace)) {
                return;
              }
              if (!picaPresentationScheduler.PresentExisting(
                      api, bottomSelection,
                      presentationRenderTargetNamespace, &renderError)) {
                throw std::runtime_error(
                    "native bottom-screen frontend presentation "
                    "failed: " + renderError);
              }
              ++picaStats.NativeBottomFrontendPresentationCount;
            });
      }
    }
  }
  phaseTiming.VisualPresentationSeconds +=
      SecondsSince(visualPresentationStart);
}

#if defined(TRIAEVUM_DEVELOPER_TOOLS)
void NativeA32WindowSession::UpdateDevFreeCameraTour(uint64_t guestFrame) {
  if (devTourPoses.empty() || devTourIndex >= static_cast<int>(devTourPoses.size()) || devWarp == nullptr) return;
  constexpr uint32_t kStartFrames = 90U;  // the scene's title card fades
  // Held for 45 frames in which the game took the free view (an intro or
  // other cutscene camera does not count), at most 900 frames.
  constexpr uint32_t kHoldFrames = 45U;
  constexpr uint32_t kGiveUpFrames = 900U;
  constexpr float kRadians = 3.14159265F / 180.0F;
  const auto status = devWarp->Status();
  const auto pose = [&](int index) {
    const auto &p = devTourPoses[static_cast<size_t>(index)];
    const float yaw = devTourAnchorYaw * kRadians;
    const std::array<float, 3> forward{std::sin(yaw), 0.0F, std::cos(yaw)};
    const std::array<float, 3> right{std::cos(yaw), 0.0F, -std::sin(yaw)};
    std::array<float, 3> eye{p.Forward, p.Right, p.Up};
    if (!p.Absolute)
      for (size_t axis = 0; axis < 3; ++axis)
        eye[axis] = devTourAnchor[axis] + forward[axis] * p.Forward + right[axis] * p.Right + (axis == 1 ? p.Up : 0.0F);
    const float viewYaw = p.Absolute ? p.Yaw : devTourAnchorYaw + p.Yaw;
    nativeCandidateDispatch.DevFreeCamera->SetPose(eye, viewYaw, p.Pitch);
    devTourAppliedAtPose = nativeCandidateDispatch.DevFreeCamera->AppliedCount();
    std::fprintf(stderr, "TRIAEVUM_DEV_FREECAM_TOUR pose=%d eye=%.1f,%.1f,%.1f yaw=%.1f pitch=%.1f frame=%llu\n", index,
                 eye[0], eye[1], eye[2], viewYaw, p.Pitch, static_cast<unsigned long long>(guestFrame));
  };
  if (devTourIndex < 0) {
    // A boot warp point is requested once gameplay starts: wait for it too.
    if (status.Phase != Oot3dNativeGame::DevWarpPhase::Idle) devTourAfterWarp = true;
    const bool ready = devTourAfterWarp ? status.Phase == Oot3dNativeGame::DevWarpPhase::Arrived
                                        : status.Observation.Gameplay && status.Observation.Player;
    if (!ready) {
      devTourFrames = 0;
      return;
    }
    if (++devTourFrames < kStartFrames) return;
    devTourAnchor = {status.Observation.Position[0], status.Observation.Position[1], status.Observation.Position[2]};
    devTourAnchorYaw = static_cast<float>(status.Observation.RotY) * (180.0F / 32768.0F);
    devTourIndex = 0;
    devTourFrames = 0;
    pose(0);
    return;
  }
  ++devTourFrames;
  // Only frames drawn from the main camera count: PlayState +0xA64 is the
  // active camera's index (cameras at +0xA54), 0 the main camera.
  int16_t activeCamera = -1;
  const uint32_t playState = sceneViewProbe.Stats().LastPlayStateAddress;
  if (playState != 0U) (void)processStorage->Memory().Read16(playState + 0xA64U, reinterpret_cast<uint16_t *>(&activeCamera));
  const uint64_t appliedNow = nativeCandidateDispatch.DevFreeCamera->AppliedCount();
  if (activeCamera != 0) devTourAppliedAtPose = appliedNow;
  const uint64_t applied = appliedNow - devTourAppliedAtPose;
  if (applied < kHoldFrames && devTourFrames < kGiveUpFrames) return;
  char name[32];
  std::snprintf(name, sizeof(name), "tour-%02d.bmp", devTourIndex);
  pendingForcedScreenshot = devTourDirectory / name;
  std::fprintf(stderr, "TRIAEVUM_DEV_FREECAM_TOUR capture=%s applied=%llu%s\n",
               pendingForcedScreenshot.string().c_str(), static_cast<unsigned long long>(applied),
               applied < kHoldFrames ? " not-applied" : "");
  devTourFrames = 0;
  if (++devTourIndex < static_cast<int>(devTourPoses.size()))
    pose(devTourIndex);
  else
    std::fprintf(stderr, "TRIAEVUM_DEV_FREECAM_TOUR done\n");
}

void NativeA32WindowSession::UpdateDevLab(uint64_t guestFrame) {
  using Json = nlohmann::json;
  auto &camera = *nativeCandidateDispatch.DevFreeCamera;
  const auto status = devWarp->Status();
  const auto &seen = status.Observation;
  const auto place = [&] {
    return Json{{"frame", guestFrame},
                {"scene", seen.Scene},
                {"room", seen.Room},
                {"position", {seen.Position[0], seen.Position[1], seen.Position[2]}},
                {"yaw", static_cast<float>(seen.RotY) * (180.0F / 32768.0F)},
                {"gameplay", seen.Gameplay}};
  };
  const auto finish = [&](std::string_view result, Json detail) {
    devLab->Answer(*devLabCommand, result, detail);
    devLabCommand.reset();
  };
  const auto vector3 = [](const Json &value) {
    return std::array<float, 3>{value.at(0).get<float>(), value.at(1).get<float>(), value.at(2).get<float>()};
  };
  // The in-game menu as the agent sees it: open, tab, focused row and value,
  // pane, status line and modal title.
  const auto menuState = [&] {
    const auto &model = inGameMenuStorage->Model();
    Json state{{"frame", guestFrame},
               {"open", model.IsOpen()},
               {"cardOnly", model.CardOnly()},
               {"hostFrame", presentationFrameCount},
               {"tabIndex", model.TabIndex()},
               {"rowIndex", model.RowIndex()},
               {"statusLine", model.Status()},
               {"statusError", model.StatusIsError()}};
    if (model.TabIndex() < model.Doc().Tabs.size()) state["tab"] = model.Doc().Tabs[model.TabIndex()].Title;
    if (const auto *row = model.FocusedRow(); row != nullptr) {
      state["row"] = row->Key;
      state["value"] = row->ValueText();
      state["enabled"] = row->Enabled;
      state["modified"] = row->IsModified;
    }
    switch (model.FocusPane()) {
      case Oot3dNativeGame::Menu::Pane::Rows: state["pane"] = "rows"; break;
      case Oot3dNativeGame::Menu::Pane::Choices: state["pane"] = "choices"; break;
      case Oot3dNativeGame::Menu::Pane::Modal: state["pane"] = "modal"; break;
    }
    if (model.CurrentModal()) state["modal"] = model.CurrentModal()->Title;
    // The pointer's targets as last drawn, in canvas units, when asked for.
    if (devLabCommand && devLabCommand->value("regions", false)) {
      Json regions = Json::array();
      for (const auto &region : model.CurrentLayout().Regions) {
        regions.push_back({{"kind", Oot3dNativeGame::Menu::MenuHitKindName(region.Kind)},
                           {"index", region.Index},
                           {"x", region.Area.X},
                           {"y", region.Area.Y},
                           {"width", region.Area.Width},
                           {"height", region.Area.Height}});
      }
      state["regions"] = std::move(regions);
    }
    return state;
  };
  if (!devLabCommand) {
    devLabCommand = devLab->Next();
    if (!devLabCommand) return;
    devLabFrames = 0;
    devLabSawArrival = false;
    const auto &command = *devLabCommand;
    const std::string op = command["op"].get<std::string>();
    // Another title's guest (MM3D): the ops below read OoT3D's actors,
    // cameras and tables, so only the title-neutral ones are offered
    // ("graphics" applies a partial Graphics block through the shared settings
    // runtime, as the corpus sweep needs for each title's profiles).
    static constexpr std::array<std::string_view, 7> kTitleOps{"script", "capture", "panel", "status",
                                                              "wait",   "quit",    "graphics"};
    if (devToolsTitle && std::find(kTitleOps.begin(), kTitleOps.end(), op) == kTitleOps.end()) {
      finish("rejected", {{"reason", "op unavailable for this title"}});
      return;
    }
    try {
      if (op == "script") {
        // The title's TRIAEVUM_DEV_WARP script (MM3D: mm3d:<entrance>|zone=<id>
        // with arrival options): the same requests as F1 > Dev Tools' Warp
        // buttons; settled like "warp".
        if (!devToolsTitle || !titleSession) throw std::invalid_argument("no title warp script");
        titleSession->RunDevWarpScript(command.at("script").get<std::string>(), *devWarp);
      } else if (op == "panel") {
        // F1 shown or hidden, on a top-level tab ("Dev Tools"), for captures.
        if (fast3dGui == nullptr) throw std::invalid_argument("no settings window");
        if (command.contains("tab")) Fast::Extension::RequestGraphicsSettingsTab(command["tab"].get<std::string>());
        fast3dGui->SetOot3dGraphicsWindowVisible(command.value("open", true));
        finish("ok", {{"frame", guestFrame}});
      } else if (op == "warp" && command.contains("better")) {
        // An entrance of the Debug Warp Screen's Better list ([scene, entrance]
        // indices), with age ("child"/"adult") and time ("day"/"night").
        const auto scenes = Oot3dNativeGame::DevWarpBetterScenes();
        const auto scene = command["better"].at(0).get<size_t>();
        const auto entrance = command["better"].at(1).get<size_t>();
        if (scene >= scenes.size() || entrance >= scenes[scene].Count)
          throw std::out_of_range("no such Better scene/entrance");
        devWarp->WarpTo(Oot3dNativeGame::DevWarpBetterEntrances()[scenes[scene].First + entrance],
                        command.value("age", std::string("child")) == "adult" ? Oot3dNativeGame::DevWarpAge::Adult
                                                                               : Oot3dNativeGame::DevWarpAge::Child,
                        command.value("time", std::string("day")) == "night");
      } else if (op == "warp") {
        // Link respawns at the position in the room (SoH's warp point), facing yaw.
        Oot3dNativeGame::DevWarpPoint point;
        point.EntranceId = command.value("entrance", 0);
        point.RoomNum = static_cast<int8_t>(command.value("room", 0));
        const auto position = vector3(command.at("position"));
        std::copy(position.begin(), position.end(), point.Position);
        point.RotY = static_cast<int16_t>(std::lround(command.value("yaw", 0.0) * 32768.0 / 180.0));
        devWarp->WarpToPlace("lab " + command.value("id", Json()).dump(), point);
      } else if (op == "camera") {
        camera.SetPose(vector3(command.at("eye")), command.value("yaw", 0.0F), command.value("pitch", 0.0F));
        devLabAppliedAt = camera.AppliedCount();
      } else if (op == "camera_off") {
        camera.SetActive(false);
        finish("ok", place());
      } else if (op == "capture") {
        // Written by the render stream with this frame; the file appears shortly after.
        pendingForcedScreenshot = command.at("path").get<std::string>();
        finish("ok", {{"frame", guestFrame}, {"path", pendingForcedScreenshot.string()}});
      } else if (op == "status") {
        const auto environment = sceneEnvironment->Snapshot();
        auto detail = place();
        detail["playState"] = sceneViewProbe.Stats().LastPlayStateAddress;
        detail["warp"] = status.Message;
        detail["profile"] = {{"file", environment.FileExists ? environment.Path.string() : std::string()},
                             {"enabled", environment.Profile.Enabled},
                             {"revision", environment.Revision},
                             {"error", environment.Error}};
        finish("ok", detail);
      } else if (op == "graphics") {
        // A partial "Graphics" block, applied like an F1 commit (not saved),
        // as the qualification schedule does.
        auto &graphicsSettings = Fast::Extension::GraphicsSettingsRuntime::Instance();
        const auto current = graphicsSettings.Snapshot();
        const auto decoded = Fast::Extension::DeserializeGraphicsSettings(
            Oot3dNativeGame::MergeScheduledGraphics(Fast::Extension::SerializeGraphicsSettings(current),
                                                    command.at("graphics")),
            current);
        const auto applied = graphicsSettings.Apply(decoded.Value, false);
        const auto issueDetails = [](const auto& issues, const char* phase) {
          auto details = Json::array();
          for (const auto& issue : issues) {
            details.push_back({{"field", issue.Field}, {"message", issue.Message}, {"corrected", issue.Corrected}});
            std::fprintf(stderr, "TRIAEVUM_DEV_LAB_GRAPHICS_ISSUE phase=%s field=\"%s\" corrected=%d message=\"%s\"\n",
                         phase, issue.Field.c_str(), issue.Corrected, issue.Message.c_str());
          }
          return details;
        };
        const auto effective = graphicsSettings.SnapshotForRendering();
        const auto effectiveJson = Fast::Extension::SerializeGraphicsSettings(effective.Value);
        finish(applied.Accepted() && !decoded.UnsupportedFutureVersion ? "ok" : "failed",
               {{"frame", guestFrame}, {"decodeIssues", decoded.Issues.size()},
                {"applyIssues", applied.Issues.size()},
                {"decodeIssueDetails", issueDetails(decoded.Issues, "decode")},
                {"applyIssueDetails", issueDetails(applied.Issues, "apply")},
                {"effectiveSurfaceLighting", effectiveJson["Effects"]["SurfaceLighting"]},
                {"effectiveDirectionalShadows", effectiveJson["Effects"]["DirectionalShadows"]["Mode"]},
                {"effectiveCasterFaces", static_cast<unsigned>(effective.Environment.CasterFaces)}});
      } else if (op == "surface_trace") {
        // The surface-lighting candidates of the next frames, one JSON line each.
        Fast::Renderer3ds::PicaSurfaceDebug::Instance().RequestTrace(command.at("path").get<std::string>(),
                                                                     command.value("frames", 1U),
                                                                     command.value("census", false));
        finish("ok", {{"frame", guestFrame}});
      } else if (op == "surface_exempt") {
        // Candidates first..last keep their native appearance ({} clears).
        Fast::Renderer3ds::PicaSurfaceDebug::Instance().SetExemptRange(command.value("first", 1U),
                                                                       command.value("last", 0U));
        finish("ok", {{"frame", guestFrame}});
      } else if (op == "peek") {
        // Guest memory as hex (at most 4 KiB): finding actor fields.
        const uint32_t address = command.at("address").get<uint32_t>();
        const uint32_t size = std::min(command.value("size", 256U), 4096U);
        std::string hex;
        hex.reserve(size * 2U);
        static constexpr char kDigits[] = "0123456789abcdef";
        bool readable = true;
        for (uint32_t i = 0; i < size && readable; ++i) {
          uint8_t byte = 0;
          readable = processStorage->Memory().Read8(address + i, &byte);
          hex += kDigits[byte >> 4U];
          hex += kDigits[byte & 15U];
        }
        finish(readable ? "ok" : "failed", {{"frame", guestFrame}, {"address", address}, {"hex", hex}});
      } else if (op == "poke16") {
        // One halfword written into guest memory (developer experiments only).
        const uint32_t address = command.at("address").get<uint32_t>();
        const uint16_t value = static_cast<uint16_t>(command.at("value").get<int>());
        const bool written = processStorage->Memory().Write16(address, value);
        finish(written ? "ok" : "failed", {{"frame", guestFrame}, {"address", address}});
      } else if (op == "water") {
        // The scene's water boxes as the renderer receives them.
        const auto water = Oot3dNativeGame::CaptureNativeWaterBodies(sceneViewProbe.Stats().LastPlayStateAddress, processStorage->Memory());
        Json bodies = Json::array();
        for (uint32_t i = 0; i < water.Count; ++i) {
          const auto &body = water.Bodies[i];
          bodies.push_back({{"min", {body.MinimumXZ[0], body.MinimumXZ[1]}},
                            {"max", {body.MaximumXZ[0], body.MaximumXZ[1]}},
                            {"y", body.SurfaceY},
                            {"properties", body.Properties}});
        }
        auto detail = place();
        detail["water"] = std::move(bodies);
        finish("ok", detail);
      } else if (op == "actors") {
        // The live actors (optionally only some ids): id, params, instance,
        // room, world position and scale.
        Json actors = Json::array();
        std::vector<uint16_t> only;
        if (command.contains("ids"))
          for (const auto &id : command["ids"]) only.push_back(id.get<uint16_t>());
        for (const auto &a : Oot3dNativeGame::CaptureNativeActors(sceneViewProbe.Stats().LastPlayStateAddress,
                                                                  processStorage->Memory())) {
          if (!only.empty() && std::find(only.begin(), only.end(), a.Id) == only.end()) continue;
          actors.push_back({{"id", a.Id},
                            {"params", a.Params},
                            {"category", a.Category},
                            {"room", a.Room},
                            {"address", a.Address},
                            {"position", {a.Position[0], a.Position[1], a.Position[2]}},
                            {"scale", {a.Scale[0], a.Scale[1], a.Scale[2]}}});
        }
        auto detail = place();
        detail["actors"] = std::move(actors);
        finish("ok", detail);
      } else if (op == "emitters") {
        // The native lights linked now (LightContext), with their owners.
        Json lights = Json::array();
        const uint32_t playState = sceneViewProbe.Stats().LastPlayStateAddress;
        for (const auto &e : Oot3dNativeGame::CaptureNativeEmitters(playState, processStorage->Memory())) {
          Json light = {{"type", e.Type},
                        {"position", {e.Position[0], e.Position[1], e.Position[2]}},
                        {"direction", {e.Direction[0], e.Direction[1], e.Direction[2]}},
                        {"color", {e.Color[0], e.Color[1], e.Color[2]}},
                        {"radius", e.Radius}};
          if (e.Owner && e.Owner->Kind == "actor")
            light["owner"] = {{"kind", "actor"},
                              {"actorId", e.Owner->ActorId},
                              {"actor", e.Owner->ActorAddress},
                              {"params", e.Owner->Params},
                              {"offset", e.Owner->Offset}};
          else if (e.Owner)
            light["owner"] = {{"kind", e.Owner->Kind}, {"offset", e.Owner->Offset}};
          lights.push_back(std::move(light));
        }
        auto detail = place();
        detail["lights"] = std::move(lights);
        finish("ok", detail);
      } else if (op == "gizmos") {
        sceneEnvironment->ShowLightGizmos(command.value("shown", true));
        finish("ok", {{"frame", guestFrame}});
      } else if (op == "menu") {
        // The in-game menu driven by synthetic presses ("steps": toggle, up,
        // down, left, right, confirm, back, tab_prev, tab_next), each held
        // one guest frame at the start of a "stepFrames" period (default 4);
        // answered with the menu's state once the last press was released.
        // Pointer steps: "move:<kind>[:<index>]" places the mouse on that
        // region's centre, "click:..." presses it one frame, "press:..."
        // holds it for the period, "wheel:<notches>", "pointer_out".
        static constexpr std::array<std::string_view, 9> kMenuSteps{
            "toggle", "up", "down", "left", "right", "confirm", "back", "tab_prev", "tab_next"};
        static constexpr std::array<std::string_view, 5> kMenuPointerSteps{"move", "click", "press", "wheel",
                                                                           "pointer_out"};
        devLabMenuSteps.clear();
        for (const auto &step : command.value("steps", Json::array())) {
          const auto name = step.get<std::string>();
          const std::string verb = name.substr(0, name.find(':'));
          if (std::find(kMenuSteps.begin(), kMenuSteps.end(), name) == kMenuSteps.end() &&
              std::find(kMenuPointerSteps.begin(), kMenuPointerSteps.end(), verb) == kMenuPointerSteps.end())
            throw std::invalid_argument("unknown menu step " + name);
          devLabMenuSteps.push_back(name);
        }
        // The pointer keeps its place from the previous command; only the
        // presses start clear.
        Oot3dNativeGame::InGameMenuHostInput pointerOnly;
        pointerOnly.PointerPresent = devLabMenuInput.PointerPresent;
        pointerOnly.PointerX = devLabMenuInput.PointerX;
        pointerOnly.PointerY = devLabMenuInput.PointerY;
        pointerOnly.PictureX = devLabMenuInput.PictureX;
        pointerOnly.PictureY = devLabMenuInput.PictureY;
        pointerOnly.PictureWidth = devLabMenuInput.PictureWidth;
        pointerOnly.PictureHeight = devLabMenuInput.PictureHeight;
        pointerOnly.PictureHeightMillimetres = devLabMenuInput.PictureHeightMillimetres;
        devLabMenuInput = pointerOnly;
        devLabMenuMissingTarget.clear();
        devLabMenuDriving = true;
      } else if (op == "quit") {
        finish("ok", place());
        devLabQuit = true;
      } else if (op != "wait") {
        finish("rejected", {{"reason", "unknown op"}});
      }
    } catch (const std::exception &error) {
      finish("rejected", {{"reason", error.what()}});
    }
    return;
  }
  ++devLabFrames;
  const auto &command = *devLabCommand;
  const std::string op = command["op"].get<std::string>();
  if (op == "warp" || op == "script") {
    // Settled: the given frames after arriving (title cards and fades). A
    // title's warp also reports its arrival state (day, time, form, health).
    const auto titlePlace = [&] {
      auto detail = place();
      if (devToolsTitle) {
        detail["entrance"] = seen.Entrance;
        detail["state"] = devWarp->Describe(seen);
      }
      return detail;
    };
    if (status.Phase == Oot3dNativeGame::DevWarpPhase::Failed) {
      auto detail = titlePlace();
      detail["reason"] = status.Message;
      finish("failed", detail);
    } else if (status.Phase == Oot3dNativeGame::DevWarpPhase::Arrived && status.InCutscene) {
      // Arrived, but the entrance cutscene outlasted the runtime's wait:
      // distinct from settled, as the arrival options were not checked.
      auto detail = titlePlace();
      detail["reason"] = status.Message;
      finish("arrived-in-cutscene", detail);
    } else if (status.Phase == Oot3dNativeGame::DevWarpPhase::Arrived) {
      if (!devLabSawArrival) {
        devLabSawArrival = true;
        devLabFrames = 0;
      } else if (devLabFrames >= command.value("settleFrames", 60U)) {
        finish("ok", titlePlace());
      }
    } else if (!status.InCutscene && devLabFrames >= command.value("timeoutFrames", 3600U)) {
      // While an arrived warp waits out its entrance cutscene the runtime
      // bounds the wait itself (and then reports arrived in a cutscene).
      auto detail = titlePlace();
      detail["reason"] = status.Message;
      finish("timeout", detail);
    }
  } else if (op == "camera") {
    // Held until the game took the free view for the given frames from the
    // main camera (PlayState +0xA64, 0): a cutscene camera does not count.
    int16_t activeCamera = -1;
    const uint32_t playState = sceneViewProbe.Stats().LastPlayStateAddress;
    if (playState != 0U)
      (void)processStorage->Memory().Read16(playState + 0xA64U, reinterpret_cast<uint16_t *>(&activeCamera));
    if (activeCamera != 0) devLabAppliedAt = camera.AppliedCount();
    const uint64_t applied = camera.AppliedCount() - devLabAppliedAt;
    if (applied >= command.value("holdFrames", 45U))
      finish("ok", {{"frame", guestFrame}, {"applied", applied}});
    else if (devLabFrames >= command.value("timeoutFrames", 900U))
      finish("timeout", {{"frame", guestFrame}, {"applied", applied}, {"activeCamera", activeCamera}});
  } else if (op == "wait") {
    if (devLabFrames >= command.value("frames", 30U)) finish("ok", place());
  } else if (op == "menu") {
    const uint32_t period = std::max(command.value("stepFrames", 4U), 2U);
    const uint32_t elapsed = devLabFrames - 1U;
    const size_t step = elapsed / period;
    Oot3dNativeGame::InGameMenuHostInput input;
    // The pointer keeps its place between steps (a "move" or "click" sets it
    // on a region's centre, as the menu last laid it out); the other steps
    // are one-frame presses.
    input.PointerPresent = devLabMenuInput.PointerPresent;
    input.PointerX = devLabMenuInput.PointerX;
    input.PointerY = devLabMenuInput.PointerY;
    input.PictureX = devLabMenuInput.PictureX;
    input.PictureY = devLabMenuInput.PictureY;
    input.PictureWidth = devLabMenuInput.PictureWidth;
    input.PictureHeight = devLabMenuInput.PictureHeight;
    if (input.PictureWidth == 0U || input.PictureHeight == 0U) {
      // The menu's canvas follows the picture the host poll reported.
      const auto &hostMenu = nativeControlPollingState.Menu;
      input.PictureX = hostMenu.PictureX;
      input.PictureY = hostMenu.PictureY;
      input.PictureWidth = hostMenu.PictureWidth;
      input.PictureHeight = hostMenu.PictureHeight;
    }
    input.PictureHeightMillimetres = nativeControlPollingState.Menu.PictureHeightMillimetres;
    if (step < devLabMenuSteps.size()) {
      if (elapsed % period == 0U) {
        const std::string &name = devLabMenuSteps[step];
        input.Toggle = name == "toggle";
        input.Up = name == "up";
        input.Down = name == "down";
        input.Left = name == "left";
        input.Right = name == "right";
        input.Confirm = name == "confirm";
        input.Back = name == "back";
        input.TabPrevious = name == "tab_prev";
        input.TabNext = name == "tab_next";
        // "move:<kind>[:<index>]", "click:<kind>[:<index>]", "press:<kind>[:<index>]"
        // (held for the whole period), "wheel:<notches>", "pointer_out".
        const auto colon = name.find(':');
        const std::string verb = name.substr(0, colon);
        const std::string target = colon == std::string::npos ? "" : name.substr(colon + 1);
        if (verb == "move" || verb == "click" || verb == "press") {
          const auto second = target.find(':');
          const std::string kind = target.substr(0, second);
          const size_t index = second == std::string::npos ? 0U : std::stoul(target.substr(second + 1));
          bool found = false;
          for (const auto &region : inGameMenuStorage->Model().CurrentLayout().Regions) {
            if (Oot3dNativeGame::Menu::MenuHitKindName(region.Kind) != kind || region.Index != index) continue;
            // Canvas units to window pixels through the same fit the menu
            // uses, in the presentation picture the host poll last reported.
            const auto &hostMenu = nativeControlPollingState.Menu;
            const float canvasWidth = inGameMenuStorage->CanvasWidth();
            const float canvasHeight = Oot3dNativeGame::InGameMenu::kCanvasHeight;
            const auto fit = Oot3d::Renderer::FitUiPresentation(hostMenu.PictureWidth, hostMenu.PictureHeight,
                                                                canvasWidth, canvasHeight);
            input.PointerPresent = true;
            input.PictureX = hostMenu.PictureX;
            input.PictureY = hostMenu.PictureY;
            input.PictureWidth = hostMenu.PictureWidth;
            input.PictureHeight = hostMenu.PictureHeight;
            input.PointerX = static_cast<float>(hostMenu.PictureX) + fit.X +
                             (region.Area.X + region.Area.Width * 0.5F) * fit.Width / canvasWidth;
            input.PointerY = static_cast<float>(hostMenu.PictureY) + fit.Y +
                             (region.Area.Y + region.Area.Height * 0.5F) * fit.Height / canvasHeight;
            found = true;
            break;
          }
          if (!found) devLabMenuMissingTarget = name;
          input.PointerPressed = found && verb != "move";
        } else if (verb == "wheel") {
          input.PointerWheel = std::stof(target);
        } else if (verb == "pointer_out") {
          input.PointerPresent = false;
        }
      } else if (devLabMenuSteps[step].rfind("press:", 0) == 0) {
        input.PointerPressed = devLabMenuInput.PointerPressed;
      }
      devLabMenuInput = input;
    } else {
      devLabMenuInput = input;
      // One more period after the last release: the menu's refresh and the
      // presentation of the final state are then behind the answer.
      if (elapsed >= (devLabMenuSteps.size() + 1U) * period) {
        // The lab keeps driving the menu between commands (its pointer stays
        // where the last step put it, no press held), so the host's real
        // mouse over the window cannot refocus a row behind the lab's back.
        auto state = menuState();
        if (!devLabMenuMissingTarget.empty()) state["missingTarget"] = devLabMenuMissingTarget;
        finish(devLabMenuMissingTarget.empty() ? "ok" : "missing_target", std::move(state));
      }
    }
  }
}
#endif

void NativeA32WindowSession::QueueScriptedMenuPresses(const Oot3dNativeGame::NativeA32InputFrame &inputFrame) {
  if (!inputFrame.Scripted || inputFrame.ScriptSegmentIndex == nativeControlPollingState.ScriptedMenu.Segment) return;
  nativeControlPollingState.ScriptedMenu.Segment = inputFrame.ScriptSegmentIndex;
  for (uint32_t index = 0; index < inputFrame.MenuPressCount; ++index) {
    nativeControlPollingState.ScriptedMenu.Steps.push_back(Oot3dNativeGame::NativeA32MenuPressAt(inputFrame.MenuPresses, index));
    ++nativeControlPollingState.ScriptedMenu.PressesQueued;
  }
}

void NativeA32WindowSession::ApplyScriptedMenuStep(Oot3dNativeGame::InGameMenuHostInput &input) {
  if (nativeControlPollingState.ScriptedMenu.Steps.empty()) {
    nativeControlPollingState.ScriptedMenu.Tick = 0U;
    return;
  }
  // One presented frame pressed, three released: every press is an edge.
  const uint32_t phase = nativeControlPollingState.ScriptedMenu.Tick++ % 4U;
  if (phase == 0U) {
    using namespace Oot3dNativeGame;
    switch (nativeControlPollingState.ScriptedMenu.Steps.front()) {
      case kNativeMenuPressToggle: input.Toggle = true; break;
      case kNativeMenuPressUp: input.Up = true; break;
      case kNativeMenuPressDown: input.Down = true; break;
      case kNativeMenuPressLeft: input.Left = true; break;
      case kNativeMenuPressRight: input.Right = true; break;
      case kNativeMenuPressConfirm: input.Confirm = true; break;
      case kNativeMenuPressBack: input.Back = true; break;
      case kNativeMenuPressTabPrevious: input.TabPrevious = true; break;
      case kNativeMenuPressTabNext: input.TabNext = true; break;
      default: break;
    }
    ++nativeControlPollingState.ScriptedMenu.PressesApplied;
  } else if (phase == 3U) {
    nativeControlPollingState.ScriptedMenu.Steps.pop_front();
  }
}

void NativeA32WindowSession::UpdateDevFreeCamera(Oot3dNativeGame::NativeA32InputFrame &inputFrame) {
  auto &freeCamera = *nativeCandidateDispatch.DevFreeCamera;
  // VR only: no key is read (Fast::Vr::DesktopInputIgnored)
  static const Uint8 kNoKeys[SDL_NUM_SCANCODES] = {};
  const Uint8 *keys =
      Fast::Vr::DesktopInputIgnored.load(std::memory_order_relaxed) ? kNoKeys : SDL_GetKeyboardState(nullptr);
  const auto &io = ImGui::GetIO();
  const bool keyboard = keys != nullptr && !io.WantCaptureKeyboard;
  // A scripted run holds the same host keys through its timeline's
  // "host_keys" (oot3d_native_a32_input.h), so acceptance does not depend on
  // window focus; they reach only these host features, never the guest.
  const uint32_t hostKeys = inputFrame.HostKeys;
  const bool toggle = (keyboard && keys[SDL_SCANCODE_F6] != 0U) ||
      (hostKeys & Oot3dNativeGame::kNativeHostKeyPhotoCamera) != 0U;
  const bool hideHud = (hostKeys & Oot3dNativeGame::kNativeHostKeyHideHud) != 0U;
  if (hideHud && !scriptedHideHudHeld && photoMode)
    photoMode->HideHud.store(!photoMode->HideHud.load(std::memory_order_relaxed), std::memory_order_relaxed);
  scriptedHideHudHeld = hideHud;
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
  const bool cameraAvailable = !devToolsTitle || devToolsTitle->CameraAvailable();
#else
  const bool cameraAvailable = true;
#endif
  if (toggle && !devFreeCameraToggleHeld && cameraAvailable) freeCamera.SetActive(!freeCamera.Active());
  devFreeCameraToggleHeld = toggle;
  const auto now = std::chrono::steady_clock::now();
  const float seconds = devFreeCameraLastRefresh.time_since_epoch().count() == 0
      ? 0.0F
      : std::min(std::chrono::duration<float>(now - devFreeCameraLastRefresh).count(), 0.1F);
  devFreeCameraLastRefresh = now;
  // Physical sources, not the game's bindings (its R is the right mouse
  // button): the mouse motion since the last refresh, the pad as it is.
  auto &sources = nativeControlPollingState;
  const float mouseX = static_cast<float>(sources.DevMouseDeltaX);
  const float mouseY = static_cast<float>(sources.DevMouseDeltaY);
  sources.DevMouseDeltaX = sources.DevMouseDeltaY = 0;
  if (!freeCamera.Active()) return;
  const auto productOwns = titleSession
      ? titleSession->PhotoCameraOwnsInput(processStorage->Memory()) : std::nullopt;
  if (productOwns) {
    const bool owns = *productOwns;
    if (!owns && devFreeCameraOwnedInput) freeCamera.ResetToGame();
    devFreeCameraOwnedInput = owns;
    if (!owns) return;
  }
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
  if (!productOwns && devToolsTitle) {
    if (!devWarpGuest) devWarpGuest = Oot3dNativeGame::MakeDevWarpProcessGuest(*processStorage);
    const bool owns = devToolsTitle->CameraOwnsInput(*devWarpGuest);
    if (!owns && devFreeCameraOwnedInput) freeCamera.ResetToGame();
    devFreeCameraOwnedInput = owns;
    if (!owns) return;
  }
#endif
  // Pad: left stick moves, right stick looks (120 degrees per second), L/R
  // shoulders down/up.
  float forward = sources.DevPadLeftStick[1];
  float right = sources.DevPadLeftStick[0];
  float up = (sources.DevPadRightShoulder ? 1.0F : 0.0F) - (sources.DevPadLeftShoulder ? 1.0F : 0.0F);
  float yaw = sources.DevPadRightStick[0] * 120.0F * seconds;
  float pitch = sources.DevPadRightStick[1] * 120.0F * seconds;
  float multiplier = 1.0F;
  if (keyboard) {
    // WASD moves, Q/E down/up, Shift faster, Ctrl slower.
    forward += (keys[SDL_SCANCODE_W] ? 1.0F : 0.0F) - (keys[SDL_SCANCODE_S] ? 1.0F : 0.0F);
    right += (keys[SDL_SCANCODE_D] ? 1.0F : 0.0F) - (keys[SDL_SCANCODE_A] ? 1.0F : 0.0F);
    up += (keys[SDL_SCANCODE_E] ? 1.0F : 0.0F) - (keys[SDL_SCANCODE_Q] ? 1.0F : 0.0F);
    if (keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]) multiplier = 4.0F;
    if (keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_RCTRL]) multiplier = 0.25F;
  }
  {
    using namespace Oot3dNativeGame;
    const auto held = [&](uint32_t key) { return (hostKeys & key) != 0U ? 1.0F : 0.0F; };
    forward += held(kNativeHostKeyCameraForward) - held(kNativeHostKeyCameraBack);
    right += held(kNativeHostKeyCameraRight) - held(kNativeHostKeyCameraLeft);
    up += held(kNativeHostKeyCameraUp) - held(kNativeHostKeyCameraDown);
  }
  // Left or right mouse button held: drag to look (0.15 degrees per pixel).
  // Not io.WantCaptureMouse: the full-window "Main Game" ImGui surface always
  // sets it, so looking never worked; only an open host menu or window
  // (DevMouseLookHeld is false then) owns the mouse.
  if (sources.DevMouseLookHeld) {
    yaw += mouseX * 0.15F;
    pitch -= mouseY * 0.15F;
  }
  const auto clampAxis = [](float value) { return std::clamp(value, -1.0F, 1.0F); };
  freeCamera.Move(clampAxis(forward), clampAxis(right), clampAxis(up), yaw, pitch, seconds, multiplier);
  // Link stays still: the game sees no pad, sticks or touch.
  inputFrame.Hid.Buttons = 0U;
  inputFrame.Hid.CirclePadX = inputFrame.Hid.CirclePadY = 0;
  inputFrame.Hid.TouchPressed = false;
  inputFrame.CStick = {};
}

void NativeA32WindowSession::PublishNativeSceneView() {
  auto &process = *processStorage;
  // Guest memory is read here; the scene environment, the duplicate check
  // and the publish belong to the renderer and run in its order.
  auto snapshot = sceneViewProbe.Capture(process.Memory());
  if (titleSession && snapshot && snapshot->Environment &&
      !titleSession->SceneEnvironmentStillCurrent(process.Memory(), *snapshot->Environment)) {
    sceneViewProbe.ObserveExternalSceneEnvironment(std::nullopt);
    snapshot = sceneViewProbe.Capture(process.Memory());
  }
  // OoT3D's PlayState, SaveContext and actor layout: another title's memory
  // there is something else, so its time and player come from its adapter.
  auto environmentTime = snapshot && Oot3dNativeGame::TitleReadsOot3dSceneTime(titleAdapter) &&
                                 !snapshot->FileSelect
      ? Oot3dNativeGame::CaptureSceneEnvironmentTime(snapshot->PlayStateAddress, process.Memory())
      : std::nullopt;
  if (environmentTime)
    environmentTime->Group = Oot3dNativeGame::CaptureNativeEnvironmentGroup(
        snapshot->PlayStateAddress, process.Memory(), &environmentTime->AuthoredScene);
  // The file select's title scene is not read for time or headers (the title
  // demo's PlayState may still be updating behind the cards, or the block may
  // read scene 0): fixed time, no group, one profile (scene-00FF).
  if (snapshot && snapshot->FileSelect)
    environmentTime = Oot3dNativeGame::SceneEnvironmentTime{
        .TimeDriven = false, .Clock = 0x8000, .Night = false, .Owner = snapshot->PlayStateAddress};
  {
    // TRIAEVUM_SCENE_VIEW_TRACE=1: per presentation frame, what the probes
    // hold when the scene view is captured (the PlayState and player the
    // Player_Update entry supplied, the snapshot's scene, camera and time).
    static const bool sceneViewTrace = std::getenv("TRIAEVUM_SCENE_VIEW_TRACE") != nullptr;
    static unsigned long sceneViewTraceFrames = 0;
    if (sceneViewTrace) {
      std::fprintf(stderr,
                   "TRIAEVUM_SCENE_VIEW frame=%lu playState=%08x timingPlayState=%08x player=%08x snapshot=%d sceneId=%d camera=%d eye=%.1f,%.1f,%.1f time=%d night=%d clock=%u driven=%d\n",
                   ++sceneViewTraceFrames, sceneViewProbe.Stats().LastPlayStateAddress,
                   playerTimingProbe.Stats().LastPlayStateAddress, playerTimingProbe.Stats().LastPlayerAddress,
                   snapshot ? 1 : 0, snapshot && snapshot->SceneId ? static_cast<int>(*snapshot->SceneId) : -1,
                   snapshot && snapshot->CameraAvailable ? 1 : 0, snapshot ? snapshot->Eye[0] : 0.0F,
                   snapshot ? snapshot->Eye[1] : 0.0F, snapshot ? snapshot->Eye[2] : 0.0F,
                   environmentTime ? 1 : 0, environmentTime && environmentTime->Night ? 1 : 0,
                   environmentTime ? static_cast<unsigned>(environmentTime->Clock) : 0U,
                   environmentTime && environmentTime->TimeDriven ? 1 : 0);
    }
  }
  // Where Link is (world position +0x28, shape yaw +0xBE: 0 faces +Z,
  // 0x4000 +X), for lights placed from F1.
  std::optional<Oot3dNativeGame::ScenePlayerPlacement> player;
  if (const uint32_t actor = Oot3dNativeGame::TitleReadsOot3dPlayerActor(titleAdapter)
                                 ? playerTimingProbe.Stats().LastPlayerAddress
                                 : 0U;
      actor != 0U) {
    Oot3dNativeGame::ScenePlayerPlacement placement;
    uint32_t bits[3]{};
    uint16_t yaw = 0;
    if (process.Memory().Read32(actor + 0x28U, &bits[0]) &&
        process.Memory().Read32(actor + 0x2CU, &bits[1]) &&
        process.Memory().Read32(actor + 0x30U, &bits[2]) &&
        process.Memory().Read16(actor + 0xBEU, &yaw)) {
      for (size_t axis = 0; axis < 3; ++axis)
        placement.Position[axis] = std::bit_cast<float>(bits[axis]);
      placement.Yaw = static_cast<float>(static_cast<int16_t>(yaw)) * (180.0F / 32768.0F);
      if (std::isfinite(placement.Position[0]) && std::isfinite(placement.Position[1]) &&
          std::isfinite(placement.Position[2]))
        player = placement;
    }
    // With TRIAEVUM_SCENE_VIEW_TRACE, also the raw placement words (oracle
    // fixtures put Link at the same spot).
    static const bool placementTrace = std::getenv("TRIAEVUM_SCENE_VIEW_TRACE") != nullptr;
    if (placementTrace) {
      uint32_t rotation[2]{};
      process.Memory().Read32(actor + 0x34U, &rotation[0]);
      process.Memory().Read32(actor + 0x38U, &rotation[1]);
      std::fprintf(stderr, "TRIAEVUM_SCENE_VIEW_PLAYER actor=%08x pos=%08x,%08x,%08x rot34=%08x,%08x yaw=%04x\n",
                   actor, bits[0], bits[1], bits[2], rotation[0], rotation[1], yaw);
    }
  }
  // A title session's environment supplies the time and the player.
  if (titleSession && snapshot)
    titleSession->SceneEnvironmentInputs(*snapshot, environmentTime, player);
  // Light gizmos also show while the developer free camera looks around.
  bool freeCamera = false;
#if defined(TRIAEVUM_DEVELOPER_TOOLS)
  freeCamera = nativeCandidateDispatch.DevFreeCamera->Active();
  if (devEmitterLog && snapshot)
    devEmitterLog->Observe(++devEmitterFrames, snapshot->PlayStateAddress, snapshot->SceneId, process.Memory());
#endif
  renderStream.Submit([&, snapshot, environmentTime, player, freeCamera] {
  Fast::Vr::NotePacingScene(snapshot && snapshot->SceneId ? static_cast<int>(*snapshot->SceneId) : -1);
  sceneEnvironment->ObserveScene(snapshot ? snapshot->SceneId : std::nullopt,
      environmentTime.value_or(Oot3dNativeGame::SceneEnvironmentTime{}), player);
  sceneEnvironment->PollProfileFiles();
  const auto shadowSettings = Fast::Extension::GraphicsSettingsRuntime::Instance().SnapshotForRendering();
  picaCompositionTracker.SetRoomShadowShellsEnabled(
      shadowSettings.Environment.CasterFaces == Fast::Renderer3ds::ShadowCasterFaces::InteriorShells &&
      shadowSettings.Value.Effects.DirectionalShadows.Mode == Fast::Extension::DirectionalShadowMode::VirtualShadowMaps);
  sceneEnvironment->PublishLightGizmo(
      snapshot && snapshot->CameraAvailable ? std::optional(snapshot->Eye) : std::nullopt, freeCamera);
  if (!snapshot.has_value() ||
      snapshot->Serial == lastPublishedSceneViewSerial) {
    return;
  }
  const Fast::Extension::TitleSceneViewSubmission view{
      snapshot->GuestFunction,
      snapshot->GuestReturnAddress,
      snapshot->Left,
      snapshot->Right,
      snapshot->Bottom,
      snapshot->Top,
      snapshot->NearPlane,
      snapshot->FarPlane,
      snapshot->Eye,
      snapshot->At,
      snapshot->CameraAvailable,
      // Rooms share their scene's coordinates; another scene is another world.
      snapshot->WorldIdentity != 0U ? snapshot->WorldIdentity :
          snapshot->SceneId.has_value() ? uint64_t{*snapshot->SceneId} + 1U : 0U,
  };
  if (titleRenderBackend != nullptr &&
      titleRenderBackend->PublishSceneView(view)) {
    lastPublishedSceneViewSerial = snapshot->Serial;
    ++publishedSceneViewCount;
  }
  });
}

// Guest memory and guest interrupts belong to the guest. The renderer
// reaches them only from a command the guest waits for (inline or Run);
// anything else would race the running guest, so it fails instead.
void NativeA32WindowSession::RequireStoppedGuest(const char *access) {
  if (renderStream.InCommand() && !renderStream.InSynchronousCommand()) {
    throw std::runtime_error(
        std::string("renderer reached guest state while the guest was running (") + access + ")");
  }
}

std::vector<Fast::Renderer3ds::PicaTextureCopyReference> NativeA32WindowSession::CollectGuestCopyReferences() {
  auto &submissionQueue = *submissionQueueStorage;
  std::vector<Fast::Renderer3ds::PicaTextureCopyReference> references;
  submissionQueue.CollectLiveCopyReferences(references);
  for (const auto& draw : submissionQueue.PendingDraws()) {
    for (const auto& resource : draw.Resources) {
      references.insert(references.end(), resource.CopyReferences.begin(),
                        resource.CopyReferences.end());
    }
  }
  for (const auto& plan : picaPresentationScheduler.PendingDraws()) {
    Oot3dNativeGame::CollectOot3dPicaPlanCopyReferences(plan, references);
  }
  return references;
}

void NativeA32WindowSession::PinGpuCopyResources(const Oot3dNativeGame::Oot3dPicaVisualFrameViewSample& sample) {
  auto &api = *apiPointer;
  pinnedCopyReferences = guestCopyReferences;
  if (previousVisualFrame) {
    Oot3dNativeGame::CollectOot3dPicaFrameCopyReferences(
        *previousVisualFrame, pinnedCopyReferences);
  }
  if (latestVisualFrame) {
    Oot3dNativeGame::CollectOot3dPicaFrameCopyReferences(
        *latestVisualFrame, pinnedCopyReferences);
  }
  // The active sample may already have left the accumulator, or may be
  // the new frame before it replaces latestVisualFrame.
  for (const auto& draw : sample.Draws) {
    if (draw.BasePlan != nullptr) {
      Oot3dNativeGame::CollectOot3dPicaPlanCopyReferences(
          *draw.BasePlan, pinnedCopyReferences);
    }
  }
  // Copy versions a superseded visual frame produced only natively are
  // imported from the native dependency namespace, never the reverse.
  api.SetCanonicalPicaRenderTargetNamespace(kNativeDependencyRenderTargetNamespace);
  if (!api.SetPinnedPicaTextureCopies(pinnedCopyReferences, &renderError)) {
    throw std::runtime_error("native PICA copy retention failed: " + renderError);
  }
}

NativeA32FrameWaits NativeA32WindowSession::FrameWaitValues() const {
  const auto stream = renderStream.Waits();
  constexpr double ns = 1.0e-9;
  // The order of kNativeA32FrameWaitNames.
  return {framesInFlightWaitSeconds,
          frameStartDrainSeconds,
          static_cast<double>(rendererStartFrameNanoseconds.load(std::memory_order_relaxed)) * ns,
          dependencyFlushDrainSeconds[0],
          dependencyFlushExecuteSeconds[0],
          dependencyFlushDrainSeconds[1],
          dependencyFlushExecuteSeconds[1],
          static_cast<double>(stream.FrameEndBackPressureNanoseconds) * ns,
          static_cast<double>(stream.DrainNanoseconds) * ns,
          static_cast<double>(stream.RunCommandNanoseconds) * ns,
          static_cast<double>(stream.FramesInFlightWaits),
          static_cast<double>(synchronousFrameStarts),
          static_cast<double>(rendererStartFrames.load(std::memory_order_relaxed)),
          static_cast<double>(dependencyFlushes[0]),
          static_cast<double>(dependencyFlushes[1]),
          static_cast<double>(stream.FrameEndSubmits),
          static_cast<double>(stream.Drains)};
}

bool NativeA32WindowSession::FlushNativeDependencies(bool duringSubmit) {
  auto &api = *apiPointer;
  // The accumulator is guest-owned, so whether there is dependency work is
  // known here; only real work waits for the renderer.
  if (!picaPresentationScheduler.ViewDependencyWork(dependencySampleScratch))
    return false;
  // PERF profile: the wait for the worker and the flush itself, per call site.
  const auto flushStart = std::chrono::steady_clock::now();
  const uint64_t drainBefore = renderStream.Waits().DrainNanoseconds;
  struct FlushTiming {
    NativeA32WindowSession& Session;
    std::chrono::steady_clock::time_point Start;
    uint64_t DrainBefore;
    size_t Site;
    ~FlushTiming() {
      const double drain =
          static_cast<double>(Session.renderStream.Waits().DrainNanoseconds - DrainBefore) * 1.0e-9;
      const double total = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
      Session.dependencyFlushDrainSeconds[Site] += drain;
      Session.dependencyFlushExecuteSeconds[Site] += total > drain ? total - drain : 0.0;
      ++Session.dependencyFlushes[Site];
    }
  } flushTiming{*this, flushStart, drainBefore, duringSubmit ? size_t{1} : size_t{0}};
  // Synchronous: raw copies read and write guest memory and signal PPF
  // while the guest waits.
  bool flushed = false;
  renderStream.Run([&] {
    // Without an acquired image the flush waits; PPF arrives later, as it
    // may on hardware.
    if (rendererFrameSkipped) return;
    // VR: the game reads its framebuffer - the frames whose canonical pass was left out are made first
    CatchUpCanonicalFrames();
    guestCopyReferences = CollectGuestCopyReferences();
    PinGpuCopyResources(dependencySampleScratch);
    if (!picaPresentationScheduler.Execute(
            api, dependencySampleScratch, kNativeDependencyRenderTargetNamespace,
            Oot3dNativeGame::Oot3dPicaPresentationExecutionKind::DependencyFlush,
            false, &renderError)) {
      throw std::runtime_error("native PICA dependency flush failed: " + renderError);
    }
    flushed = true;
  });
  return flushed;
}

// VR: whether this game frame's canonical pass may be left out for now. Only in the plain profile that
// single-pass stereo also needs (no VR grass, ambient occlusion, reflections, enhanced lighting or
// shadows), in the headset's own view (not the cinema), with the frames kept for the in-between
// pictures (so the last two can still be made later), and not for a frame that copies its own picture
// elsewhere (an effect samples it). TRIAEVUM_VR_NATIVE_PASS=1: the pass runs every game frame.
bool NativeA32WindowSession::VrCanonicalPassLazy(const Oot3dNativeGame::Oot3dPicaVisualFrameViewSample &sample) const {
  static const bool always = [] {
    const char *value = std::getenv("TRIAEVUM_VR_NATIVE_PASS");
    return value != nullptr && value[0] == '1';
  }();
  if (always || !Fast::Vr::Active() || !Fast::Vr::StereoActive() || Fast::Vr::RenderCinema() || !visualInterpolationEnabled)
    return false;
  const auto &settings = Fast::Vr::CurrentSettings();
  if (!settings.SinglePass || settings.Grass || settings.AmbientOcclusion || settings.Reflections || settings.EnhancedLighting ||
      settings.Shadows)
    return false;
  for (const auto &transfer : sample.DisplayTransfers)
    if (transfer.InputPhysicalAddress == sample.TopTransfer.InputPhysicalAddress &&
        transfer.OutputPhysicalAddress != sample.TopTransfer.OutputPhysicalAddress)
      return false;
  return true;
}

// The canonical pass of the frames it was left out for, made now (render thread): the last two game
// frames - an effect may sample the picture before last, the display buffers alternate - in order, as
// far as they are newer than the last one made. Called before anything reads the canonical targets.
void NativeA32WindowSession::CatchUpCanonicalFrames() {
  if (!vrCanonicalStale) return;
  vrCanonicalStale = false;
  // Behind the curtain, closed or closing, the cinema's first flat picture wanting the game's own (play ended to the
  // title or a menu): the frames left out are play's last, black under its fade: not made - their scene's flat pipelines
  // would be a stall of seconds there, and nothing of them is seen
  if (Fast::Vr::Active() && Fast::Vr::SmoothTransitions() && Fast::Vr::CurtainClosed() && Fast::Vr::RenderCinema()) {
    for (const auto *frame : {&previousVisualFrame, &latestVisualFrame})
      if (frame->has_value() && (*frame)->Sequence > vrCanonicalThrough) vrCanonicalThrough = (*frame)->Sequence;
    std::fprintf(stderr, "TRIAEVUM_VR the game's own framebuffer is wanted behind the curtain: play's last frames not made\n");
    return;
  }
  ++vrCanonicalCatchUps;
  uint32_t made = 0U;
  for (auto *frame : {&previousVisualFrame, &latestVisualFrame}) {
    if (!frame->has_value() || (*frame)->Sequence <= vrCanonicalThrough) continue;
    auto &sample = visualFrameSampleScratch;
    (void)Oot3dNativeGame::ViewOot3dPicaVisualFrame(**frame, sample, true);
    const auto temporalSample = Fast::Extension::BuildNativeFrameTemporalSample(
        frameCompositionPolicy, Fast::Extension::NativeFrameTemporalSampleKind::Authoritative, (*frame)->Sequence,
        (*frame)->Sequence, visualContinuityEpoch, 1.0F, static_cast<float>(vrCanonicalElapsedSeconds));
    const auto started = std::chrono::steady_clock::now();
    ExecuteVisualSample(sample, Oot3dNativeGame::Oot3dPicaPresentationExecutionKind::NativeFrame, false, temporalSample,
                        kNativeDependencyRenderTargetNamespace);
    vrCanonicalThrough = (*frame)->Sequence;
    ++made;
    if (Fast::Vr::Active()) Fast::Vr::NotePassDrawn(3, SecondsSince(started));
  }
  if (vrCanonicalCatchUps <= 12U || vrCanonicalCatchUps % 200U == 0U)
    std::fprintf(stderr,
                 "TRIAEVUM_VR the game's own framebuffer is wanted: %u frames' canonical pass made now (the %llu%s time; %llu passes "
                 "left out so far)\n",
                 made, static_cast<unsigned long long>(vrCanonicalCatchUps),
                 vrCanonicalCatchUps == 1U ? "st" : vrCanonicalCatchUps == 2U ? "nd" : vrCanonicalCatchUps == 3U ? "rd" : "th",
                 static_cast<unsigned long long>(vrCanonicalPassesLeftOut));
}

void NativeA32WindowSession::ExecuteVisualSample(const Oot3dNativeGame::Oot3dPicaVisualFrameViewSample &sample, Oot3dNativeGame::Oot3dPicaPresentationExecutionKind kind, bool present, const Fast::Extension::NativeFrameTemporalSample& temporalSample, uint64_t renderTargetNamespace) {
  auto &api = *apiPointer;
  const auto started = std::chrono::steady_clock::now();
  (void)api.PublishPicaFrameTemporalSample(temporalSample);
  // Only displayed samples advance the grass colliders: the authoritative
  // replay of a new frame is not shown, and taking it as the previous position
  // gave the next displayed sample a backward sweep.
  if (present) Fast::Extension::GrassInteractionBridge::Instance().SelectSample(temporalSample);
  PinGpuCopyResources(sample);
  if (!picaPresentationScheduler.Execute(
          api, sample, renderTargetNamespace, kind,
          present, &renderError)) {
    throw std::runtime_error(
        "native PICA scheduled presentation failed: " + renderError);
  }
  const double elapsed = SecondsSince(started);
  if (present) {
    capturedTemporalSample = temporalSample;
  }
  rendererTiming->PicaBackendSeconds += elapsed;
  rendererTiming->VisualReplaySeconds += elapsed;
}

} // namespace Oot3dA32Window
