#include "oot3d_native_pica_presentation_scheduler.h"

#include "oot3d_native_pica_composition.h"
#include "oot3d_native_pica_vulkan_bridge.h"
#include "oot3d_static_shadow_actor_catalog.h"

#include "fast/vr/vr_dialogue.h"
#include "fast/vr/vr_head.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Oot3dNativeGame {
namespace {

void SetError(std::string *error, std::string_view message) {
  if (error != nullptr) {
    *error = message;
  }
}

bool SameTransfer(const Oot3dPicaDisplayTransferSubmission &left,
                  const Oot3dPicaDisplayTransferSubmission &right) {
  return left.CompletionId == right.CompletionId &&
         left.InputPhysicalAddress == right.InputPhysicalAddress &&
         left.OutputPhysicalAddress == right.OutputPhysicalAddress;
}

class OptionalTimer final {
public:
  OptionalTimer(bool enabled, double &destination)
      : mEnabled(enabled), mDestination(destination),
        mStarted(enabled ? std::chrono::steady_clock::now()
                         : std::chrono::steady_clock::time_point{}) {
  }

  ~OptionalTimer() {
    if (mEnabled) {
      mDestination +=
          std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                        mStarted)
              .count();
    }
  }

private:
  bool mEnabled = false;
  double &mDestination;
  std::chrono::steady_clock::time_point mStarted;
};

} // namespace

void Oot3dPicaPresentationScheduler::Capture(Oot3dPicaVulkanDrawPlan&& plan) {
  ++mStats.ProducedGuestDraws;
  mAccumulator.Append(std::move(plan));
}

void Oot3dPicaPresentationScheduler::Capture(
    Oot3dPicaMemoryFillSubmission fill) {
  ++mStats.CapturedMemoryFills;
  mAccumulator.Append(std::move(fill));
}

void Oot3dPicaPresentationScheduler::Capture(
    Oot3dPicaDisplayTransferSubmission transfer) {
  ++mStats.CapturedDisplayTransfers;
  mAccumulator.Append(std::move(transfer));
}

std::optional<Oot3dPicaVisualFrame> Oot3dPicaPresentationScheduler::FinishFrame(
    const Oot3dPicaDisplayTransferSubmission &topTransfer) {
  auto frame = mAccumulator.Finish(topTransfer);
  mStats.CompletedVisualFrames += frame.has_value() ? 1U : 0U;
  return frame;
}

std::vector<Oot3dPicaVisualFrame> Oot3dPicaPresentationScheduler::FinishFrames(
    const Oot3dPicaDisplayTransferSubmission &topTransfer,
    std::span<const uint32_t> displayOutputs,
    std::span<const Oot3dPicaViewportState> continuationViewports) {
  auto frames = mAccumulator.FinishFrames(topTransfer, displayOutputs,
                                          continuationViewports);
  mStats.CompletedVisualFrames += frames.size();
  mStats.SupersededVisualFrames += frames.empty() ? 0U : frames.size() - 1U;
  return frames;
}

void Oot3dPicaPresentationScheduler::BeginPresentation(
    uint64_t presentationSerial) {
  if (mPresentationSerial == presentationSerial) {
    return;
  }
  mPresentationSerial = presentationSerial;
  for (auto& [targetNamespace, draws] : mExecutedDrawsThisPresentation) {
    draws.clear();
  }
}

bool Oot3dPicaPresentationScheduler::ViewDependencyWork(
    Oot3dPicaVisualFrameViewSample& output) {
  return mAccumulator.ViewDependencyWork(output);
}

Oot3dPicaPresentationSchedulerState
Oot3dPicaPresentationScheduler::CaptureState() const {
  return {mAccumulator.CaptureState(), mSnapshotCompletions};
}

bool Oot3dPicaPresentationScheduler::RestoreState(
    Oot3dPicaPresentationSchedulerState state) {
  if (!mAccumulator.RestoreState(std::move(state.Accumulator))) {
    return false;
  }
  mSnapshotCompletions = std::move(state.SnapshotCompletions);
  mPresentationSerial.reset();
  mExecutedDrawsThisPresentation.clear();
  return true;
}

bool Oot3dPicaPresentationScheduler::Execute(
    Oot3d::Renderer::PicaRenderBackend &backend,
    const Oot3dPicaVisualFrameViewSample &sample,
    uint64_t renderTargetNamespace, Oot3dPicaPresentationExecutionKind kind,
    bool present, std::string *error) {
  OptionalTimer executeTimer(mTimings.Enabled, mTimings.ExecuteSeconds);
  if (!mPresentationSerial.has_value()) {
    SetError(error, "PICA presentation execution began without a host frame");
    return false;
  }
  if (sample.Draws.empty() && sample.DisplayTransfers.empty() &&
      kind == Oot3dPicaPresentationExecutionKind::DependencyFlush) {
    SetError(error, "PICA presentation sample is incomplete");
    return false;
  }

  {
    OptionalTimer validationTimer(mTimings.Enabled,
                                  mTimings.ValidationSeconds);
    std::unordered_set<uint64_t> sampleDraws;
    sampleDraws.reserve(sample.Draws.size());
    auto& executedDraws =
        mExecutedDrawsThisPresentation[renderTargetNamespace];
    for (const auto &draw : sample.Draws) {
      if (draw.BasePlan == nullptr ||
          !sampleDraws.insert(draw.BasePlan->SubmissionId).second ||
          executedDraws.contains(draw.BasePlan->SubmissionId)) {
        ++mStats.DuplicateDrawAttempts;
        SetError(error,
                 "PICA draw would execute more than once in one presentation");
        return false;
      }
    }
    executedDraws.insert(sampleDraws.begin(), sampleDraws.end());
  }
  mStats.SelectedDraws += sample.Draws.size();
  const bool presentation =
      kind != Oot3dPicaPresentationExecutionKind::DependencyFlush &&
      kind != Oot3dPicaPresentationExecutionKind::NativeFrame;

  // A left-out draw is neither published nor submitted, so the backend's
  // composition schedule matches what it executes.
  mCompositionDrawScratch.clear();
  mCompositionDrawScratch.reserve(sample.Draws.size());
  mOmittedDrawScratch.assign(sample.Draws.size(), false);
  // Single-pass stereo's per-eye recording (TRIAEVUM_VR_EYE_CULL): each draw's eye rectangles, from the view cull
  // In a mirrored world (Master Quest) every eye draw is kept, unless the cull mode is 2.
  const int cullMode = Fast::Vr::EyeCullMode();
  const bool eyeCull = cullMode != 0 && Fast::Vr::RenderEye() == Fast::Vr::kRenderBothEyes &&
                       (cullMode == 2 || !Fast::Vr::WorldMirrored());
  if (eyeCull) mVrEyeBoundsScratch.assign(sample.Draws.size(), Fast::Vr::DrawEyeBounds{});
  const VrUiSplit vrSplit = presentation ? mVrUiSplit : VrUiSplit::None;
  uint32_t dialogueBackground = 0U;
  bool dialogueText = false;
  bool dialogueOnly = vrSplit == VrUiSplit::TopUiOnly && present && !Fast::Vr::RenderCinema();
  const uint32_t topColor = sample.TopTransfer.InputPhysicalAddress;
  if (vrSplit == VrUiSplit::TopUiOnly && topColor != 0U &&
      !backend.ClearPicaRenderTarget(renderTargetNamespace, topColor, error)) {
    return false;
  }
  // VR's HUD replay (TopUiOnly, its own render-target namespace) has no scene: the copies of the
  // top screen's framebuffer this sample makes (OoT3D's full-screen effects sample them) are never
  // made there, so a UI draw that samples one reads an unwritten image - zeros, transparent, on a
  // PC, semi-transparent junk on the Quest's GPU. Such a draw belongs to the
  // scene, which the eyes draw: it is left out of the HUD.
  // Every address the top screen's framebuffer has been copied to, kept across frames: the
  // display buffers alternate, so an effect that samples last frame's picture reads the one this
  // frame's copy did not write.
  static std::vector<uint32_t> topCopyOutputs;
  std::vector<uint64_t> topCopyCompletions;
  if (vrSplit == VrUiSplit::TopUiOnly) {
    static uint32_t hudReplays = 0U;
    // TRIAEVUM_VR_HUD_DRAW_TRACE=<n>: one replay in n, 300 when not a number above 0
    static const uint32_t tracePeriod = [] {
      const char *text = std::getenv("TRIAEVUM_VR_HUD_DRAW_TRACE");
      const unsigned long value = text != nullptr ? std::strtoul(text, nullptr, 10) : 0UL;
      return value > 0UL ? static_cast<uint32_t>(value) : 300U;
    }();
    mVrHudTraceReplay = (hudReplays++ % tracePeriod) == 0U;
    if (mVrHudTraceReplay && std::getenv("TRIAEVUM_VR_HUD_DRAW_TRACE") != nullptr)
      std::fprintf(stderr, "TRIAEVUM_VR_HUD_DRAWS replay %u, top screen 0x%08X, %zu draws in the sample\n",
                   hudReplays, topColor, sample.Draws.size());
  }
  if (topColor != 0U) {
    const auto remember = [](uint32_t address) {
      if (address != 0U && topCopyOutputs.size() < 32U &&
          std::find(topCopyOutputs.begin(), topCopyOutputs.end(), address) == topCopyOutputs.end())
        topCopyOutputs.push_back(address);
    };
    if (sample.TopTransfer.InputPhysicalAddress == topColor)
      remember(sample.TopTransfer.OutputPhysicalAddress);
    for (const auto &transfer : sample.DisplayTransfers) {
      if (transfer.InputPhysicalAddress != topColor) continue;
      remember(transfer.OutputPhysicalAddress);
      topCopyCompletions.push_back(transfer.CompletionId);
    }
  }
  // Diagnostics (developer environment): TRIAEVUM_VR_DRAW_COUNT_TRACE=1 counts one presentation's
  // draws in 600 by colour target (the top screen's, others) and domain
  static const bool drawCountTrace = std::getenv("TRIAEVUM_VR_DRAW_COUNT_TRACE") != nullptr;
  if (drawCountTrace && presentation) {
    static uint32_t executions = 0U;
    if (executions++ % 600U == 0U) {
      uint32_t top = 0U, other = 0U, ui = 0U, otherTargets[4] = {}, otherCounts[4] = {};
      for (const auto &entry : sample.Draws) {
        const auto &draw = *entry.BasePlan;
        if (draw.State.Framebuffer.ColorPhysicalAddress == topColor) {
          ++top;
          ui += static_cast<uint8_t>(draw.CompositionDomain) == 2U ? 1U : 0U;
          continue;
        }
        ++other;
        for (int slot = 0; slot < 4; ++slot)
          if (otherTargets[slot] == 0U || otherTargets[slot] == draw.State.Framebuffer.ColorPhysicalAddress) {
            otherTargets[slot] = draw.State.Framebuffer.ColorPhysicalAddress;
            ++otherCounts[slot];
            break;
          }
      }
      std::fprintf(stderr,
                   "TRIAEVUM_VR_DRAW_COUNT ns=%llu kind=%u split=%u: %zu draws, top screen 0x%08X %u (%u UI), "
                   "others %u [0x%08X %u, 0x%08X %u, 0x%08X %u, 0x%08X %u], transfers %zu\n",
                   static_cast<unsigned long long>(renderTargetNamespace), static_cast<unsigned>(kind),
                   static_cast<unsigned>(vrSplit), sample.Draws.size(), topColor, top, ui, other, otherTargets[0],
                   otherCounts[0], otherTargets[1], otherCounts[1], otherTargets[2], otherCounts[2], otherTargets[3],
                   otherCounts[3], sample.DisplayTransfers.size());
    }
  }
  // VR's eyes (the scene's draws to the top screen in an eye pass, not its UI): a draw that draws nothing
  // (VrNothingDrawn: all of it folded away by the town's edit) and a draw wholly outside the eyes' view this picture
  // are left out, as the HUD's are - neither published nor submitted, the SpaceWarp motion pass not given them
  // either. Not the draw a memory fill comes before: the fill's target reset is anchored on it. TRIAEVUM_VR_FOLDED_DRAWS=0 keeps the
  // folded draws; TRIAEVUM_VR_VIEW_CULL=0 culls none, =<margin> another margin than 0.1 (a tenth of the view's
  // half-width beyond each side).
  static const bool leaveFolded = [] {
    const char *value = std::getenv("TRIAEVUM_VR_FOLDED_DRAWS");
    return value == nullptr || value[0] != '0';
  }();
  static const float viewCullMargin = [] {
    const char *value = std::getenv("TRIAEVUM_VR_VIEW_CULL");
    if (value == nullptr || value[0] == '\0' || std::string_view(value) == "1") return 0.1F;
    if (std::string_view(value) == "0") return -1.0F;
    const float margin = std::strtof(value, nullptr);
    return margin > 0.0F ? margin : 0.1F;
  }();
  const int vrEye = Fast::Vr::Active() ? Fast::Vr::RenderEye() : -1;
  const bool vrEyes = presentation && vrSplit != VrUiSplit::TopUiOnly && topColor != 0U &&
                      (vrEye == 0 || vrEye == 1 || vrEye == Fast::Vr::kRenderBothEyes);
  // The 10 s record (TRIAEVUM_VR eye draws line): the left eye's passes only (single pass: both eyes at once)
  struct EyeDrawRecord {
    uint64_t Pictures = 0U, Draws = 0U, Indices = 0U, Folded = 0U, FoldedIndices = 0U, Culled = 0U, CulledIndices = 0U,
             Bounded = 0U, Town = 0U, TownCulled = 0U, Actors = 0U, ActorIndices = 0U, ActorsCulled = 0U, Checked = 0U,
             CheckFailed = 0U, Behind = 0U, BehindIndices = 0U;
    double SubmitSeconds = 0.0;
    // Tests (TRIAEVUM_VR_EYE_DRAWS): in the listed pictures, the share of the first eye's view the drawn draws cover,
    // added up (1 = the whole view once), by kind: opaque, blended (other than one and zero), with a discard (alpha
    // test) in their fragment program; and those not known
    double CoverOpaque = 0.0, CoverBlended = 0.0, CoverDiscard = 0.0;
    uint64_t CoverUnknown = 0U, Listed = 0U;
    std::chrono::steady_clock::time_point Since = std::chrono::steady_clock::now();
  };
  static EyeDrawRecord eyeRecord;
  const bool recordEyes = vrEyes && vrEye != 1;
  if (recordEyes) ++eyeRecord.Pictures;
  // The resolution test's count: the draws given to the eyes this picture
  const uint64_t eyeDrawsBefore = eyeRecord.Draws - (leaveFolded ? eyeRecord.Folded : 0U) - eyeRecord.Culled;
  // Tests: TRIAEVUM_VR_EYE_DRAWS=<n> - every draw to the eyes listed in one left-eye picture of n (600 when not a
  // number above 0): left out or drawn, its first texture, blending, depth, a discard in its fragment program, the
  // share of the first eye's view its triangles cover (1 = the whole view once; -1 not known); and the covers added
  // up in the eye draws line
  static const uint32_t listPeriod = [] {
    const char *text = std::getenv("TRIAEVUM_VR_EYE_DRAWS");
    if (text == nullptr) return 0U;
    const unsigned long value = std::strtoul(text, nullptr, 10);
    return value > 0UL ? static_cast<uint32_t>(value) : 600U;
  }();
  static uint64_t listedPictures = 0U;
  const bool listing = recordEyes && listPeriod != 0U && (listedPictures++ % listPeriod) == listPeriod - 1U;
  std::string listText;
  const auto listStarted = std::chrono::steady_clock::now();
  // Tests: TRIAEVUM_VR_TEST_NEAREST_ACTOR=<id hex> - in each left-eye picture, how near that kind of actor's model comes
  // to the eyes: its draws' nearest vertex, each placed as its program places it (by its bones), from the middle of
  // the eyes as this picture sees them (head motion included); printed picture by picture, in metres
  static const int nearestActor = [] {
    const char *text = std::getenv("TRIAEVUM_VR_TEST_NEAREST_ACTOR");
    return text != nullptr ? static_cast<int>(std::strtol(text, nullptr, 16)) : -1;
  }();
  float pictureNearest = std::numeric_limits<float>::infinity();
  uint32_t pictureNearestUnknown = 0U;
  constexpr float kFar = 1.0e30F;
  float pictureBounds[6] = {kFar, kFar, kFar, -kFar, -kFar, -kFar};
  if (listing) {
    ++eyeRecord.Listed;
    char line[128];
    std::snprintf(line, sizeof(line), "TRIAEVUM_VR eye draws listed: picture %llu, %zu draws in the sample\n",
                  static_cast<unsigned long long>(listedPictures), sample.Draws.size());
    listText += line;
  }
  // A picture that took the GPU longer than pictures are apart: what the next one lays over the view, by kind (the
  // actor, or the code that draws it; the first texture; the blending) - the share of the first eye's view its
  // triangles cover, 1 the whole view once. Large meshes that blend with nothing are only counted.
  float heavyMs = 0.0F;
  const bool heavy = recordEyes && Fast::Vr::TakeHeavyPicture(&heavyMs);
  struct HeavyKind {
    int Actor = -1;
    uint32_t Pc = 0U;
    uint64_t Texture = 0U, Fragment = 0U;
    int Blend = -1;   // source * 100 + destination, -1: none
    uint32_t Draws = 0U, Indices = 0U, Unknown = 0U;
    double Cover = 0.0;
  };
  std::vector<HeavyKind> heavyKinds;
  const auto blends = [](const Oot3dPicaVulkanDrawPlan &draw) {
    const auto &blend = draw.State.OutputMerger.Blend;
    return blend.Enabled &&
           !(blend.SourceColor == Oot3dPicaBlendFactor::One && blend.DestinationColor == Oot3dPicaBlendFactor::Zero);
  };
  const auto heavyMeasures = [&](const Oot3dPicaVulkanDrawPlan &draw) {
    return heavy && draw.VertexCount <= (blends(draw) ? 6000U : 600U);
  };
  const auto noteHeavy = [&](const Oot3dPicaVulkanDrawPlan &draw, float cover) {
    HeavyKind kind;
    if (draw.Composition.NativeActorGeometry)
      kind.Actor = static_cast<int>(draw.Composition.NativeActorIdentity >> 32U);
    kind.Pc = draw.Composition.SourcePc;
    kind.Fragment = draw.FragmentShader.StateKey;
    for (const auto &texture : draw.Textures)
      if (texture.State.Enabled) {
        kind.Texture = texture.NativeContentHash;
        break;
      }
    const auto &blend = draw.State.OutputMerger.Blend;
    if (blends(draw))
      kind.Blend = static_cast<int>(blend.SourceColor) * 100 + static_cast<int>(blend.DestinationColor);
    auto found = std::find_if(heavyKinds.begin(), heavyKinds.end(), [&](const HeavyKind &other) {
      return other.Actor == kind.Actor && other.Pc == kind.Pc && other.Texture == kind.Texture &&
             other.Fragment == kind.Fragment && other.Blend == kind.Blend;
    });
    if (found == heavyKinds.end()) found = heavyKinds.insert(heavyKinds.end(), kind);
    ++found->Draws;
    found->Indices += draw.VertexCount;
    if (cover < 0.0F) ++found->Unknown;
    else found->Cover += cover;
  };
  const auto listDraw = [&](size_t index, const char *what, float cover) {
    const auto &draw = *sample.Draws[index].BasePlan;
    const Oot3dPicaVulkanTextureBinding *first = nullptr;
    for (const auto &texture : draw.Textures)
      if (texture.State.Enabled && first == nullptr) first = &texture;
    const auto &merger = draw.State.OutputMerger;
    const bool discard = draw.ResolvedFragmentShaderSource().find("discard") != std::string_view::npos;
    char line[512];
    std::snprintf(line, sizeof(line),
                 "TRIAEVUM_VR eye draw %zu: %s cover %.3f indices %u actor %d town %d pc 0x%08X texture 0x%016llX %ux%u "
                 "format %u mips %u, blend %d (%u %u), depth test %d write %d, cull %u, discard %d, fragment 0x%016llX, "
                 "fog %d, lighting %d\n",
                 index, what, cover, draw.VertexCount, draw.Composition.NativeActorGeometry ? 1 : 0,
                 draw.VrBoundsAvailable ? 1 : 0, draw.Composition.SourcePc,
                 static_cast<unsigned long long>(first != nullptr ? first->NativeContentHash : 0ULL),
                 first != nullptr ? static_cast<unsigned>(first->State.Width) : 0U,
                 first != nullptr ? static_cast<unsigned>(first->State.Height) : 0U,
                 first != nullptr ? static_cast<unsigned>(first->State.Format) : 0U,
                 first != nullptr ? static_cast<unsigned>(Oot3dPicaTextureMipLevelCount(first->State)) : 0U,
                 merger.Blend.Enabled ? 1 : 0, static_cast<unsigned>(merger.Blend.SourceColor),
                 static_cast<unsigned>(merger.Blend.DestinationColor), merger.Depth.TestEnabled ? 1 : 0,
                 merger.Depth.WriteEnabled ? 1 : 0, static_cast<unsigned>(draw.State.CullMode), discard ? 1 : 0,
                 static_cast<unsigned long long>(draw.FragmentShader.StateKey), draw.FragmentFeatures.FogEnabled ? 1 : 0,
                 draw.FragmentFeatures.FragmentLightingEnabled ? 1 : 0);
    listText += line;
  };
  // The Temple courtyard's walls (oot3d_vr_court_wall.h): the world placed as this picture's first town piece places it
  Oot3dPicaVulkanClearVrWorldReference();
  if (vrEyes && viewCullMargin >= 0.0F)
    for (size_t index = 0; index < sample.Draws.size(); ++index) {
      const auto &draw = *sample.Draws[index].BasePlan;
      if (draw.VrCourtWalls == 0U || !draw.VrBoundsAvailable) continue;
      const auto overrides = sample.Draws[index].Overrides();
      if (Oot3dPicaVulkanSetVrWorldReference(draw, &overrides)) break;
    }
  for (size_t index = 0; index < sample.Draws.size(); ++index) {
    const auto &draw = *sample.Draws[index].BasePlan;
    const auto domain = static_cast<Oot3d::Renderer::PicaCompositionDomain>(
        static_cast<uint8_t>(draw.CompositionDomain));
    if (vrEyes && domain != Oot3d::Renderer::PicaCompositionDomain::Ui &&
        draw.State.Framebuffer.ColorPhysicalAddress == topColor &&
        std::none_of(sample.MemoryFills.begin(), sample.MemoryFills.end(),
                     [&](const auto &fill) { return fill.BeforeDrawSubmissionId == draw.SubmissionId; })) {
      if (recordEyes) {
        ++eyeRecord.Draws;
        eyeRecord.Indices += draw.VertexCount;
        eyeRecord.Town += draw.VrBoundsAvailable ? 1U : 0U;
        if (draw.Composition.NativeActorGeometry) ++eyeRecord.Actors, eyeRecord.ActorIndices += draw.VertexCount;
      }
      if (draw.VrNothingDrawn) {
        if (recordEyes) ++eyeRecord.Folded, eyeRecord.FoldedIndices += draw.VertexCount;
        if (leaveFolded) {
          if (listing) listDraw(index, "folded", -1.0F);
          mOmittedDrawScratch[index] = true;
          continue;
        }
      }
      // Tests: TRIAEVUM_VR_TEST_OMIT="<word>,..." leaves out of the eyes the draws named - town (the edit's pieces),
      // actors, room (the rest), or a first texture's content hash in hex - to find what the GPU spends its time on
      static const std::vector<std::string> omitWords = [] {
        std::vector<std::string> words;
        if (const char *text = std::getenv("TRIAEVUM_VR_TEST_OMIT")) {
          std::string all = text;
          for (size_t at = 0; at <= all.size();) {
            const size_t end = std::min(all.find(',', at), all.size());
            if (end > at) words.push_back(all.substr(at, end - at));
            at = end + 1U;
          }
        }
        return words;
      }();
      if (!omitWords.empty()) {
        const bool town = draw.VrBoundsAvailable, actor = draw.Composition.NativeActorGeometry;
        uint64_t hash = 0U;
        for (const auto &texture : draw.Textures)
          if (texture.State.Enabled) {
            hash = texture.NativeContentHash;
            break;
          }
        bool omit = false;
        for (const auto &word : omitWords)
          omit = omit || (word == "town" && town) || (word == "actors" && actor) || (word == "room" && !town && !actor) ||
                 (hash != 0U && std::strtoull(word.c_str(), nullptr, 16) == hash);
        if (omit) {
          mOmittedDrawScratch[index] = true;
          continue;
        }
      }
      if (nearestActor >= 0 && recordEyes && draw.Composition.NativeActorGeometry &&
          static_cast<int>(draw.Composition.NativeActorIdentity >> 32U) == nearestActor) {
        const auto overrides = sample.Draws[index].Overrides();
        float units = 0.0F;
        (void)Oot3dPicaVulkanDrawOutsideVrView(draw, &overrides, 1.0e6F, nullptr, nullptr, nullptr, nullptr, &units,
                                               pictureBounds);
        if (std::isfinite(units)) pictureNearest = std::min(pictureNearest, units);
        else ++pictureNearestUnknown;
      }
      float cover = -1.0F;
      if (viewCullMargin >= 0.0F) {
        const auto overrides = sample.Draws[index].Overrides();
        bool bounded = false;
        // Tests: TRIAEVUM_VR_VIEW_CULL_CHECK=1 - each draw left out is checked vertex by vertex (none may be seen)
        static const bool check = std::getenv("TRIAEVUM_VR_VIEW_CULL_CHECK") != nullptr;
        uint32_t seen = 0U;
        bool behind = false;   // (wholly behind one of the Temple courtyard's walls: oot3d_vr_court_wall.h)
        const bool outside = Oot3dPicaVulkanDrawOutsideVrView(draw, &overrides, viewCullMargin, &bounded,
                                                              check ? &seen : nullptr,
                                                              listing || heavyMeasures(draw) ? &cover : nullptr, &behind, nullptr, nullptr,
                                                              eyeCull ? &mVrEyeBoundsScratch[index] : nullptr);
        if (recordEyes && behind) ++eyeRecord.Behind, eyeRecord.BehindIndices += draw.VertexCount;
        if (check && outside && !behind) {
          ++eyeRecord.Checked;
          if (seen != 0U) {
            ++eyeRecord.CheckFailed;
            static uint32_t told = 0U;
            if (++told <= 20U)
              std::fprintf(stderr, "TRIAEVUM_VR view cull check: a draw left out has %u vertices in the view (actor %d, "
                                   "texture 0x%016llX, %u indices)\n", seen, draw.Composition.NativeActorGeometry ? 1 : 0,
                           static_cast<unsigned long long>(draw.Textures.empty() ? 0ULL : draw.Textures.front().NativeContentHash),
                           draw.VertexCount);
          }
        }
        if (recordEyes) eyeRecord.Bounded += bounded ? 1U : 0U;
        if (outside) {
          if (recordEyes) {
            ++eyeRecord.Culled, eyeRecord.CulledIndices += draw.VertexCount;
            eyeRecord.TownCulled += draw.VrBoundsAvailable ? 1U : 0U;
            eyeRecord.ActorsCulled += draw.Composition.NativeActorGeometry ? 1U : 0U;
          }
          if (listing) listDraw(index, behind ? "behind-wall" : "outside", cover);
          mOmittedDrawScratch[index] = true;
          continue;
        }
      } else if (listing) {
        const auto overrides = sample.Draws[index].Overrides();
        (void)Oot3dPicaVulkanDrawOutsideVrView(draw, &overrides, 1.0e6F, nullptr, nullptr, &cover);
      }
      if (listing) listDraw(index, "drawn", cover);
      if (heavy) noteHeavy(draw, cover);
      if (listing) {
        const auto &blend = draw.State.OutputMerger.Blend;
        if (cover < 0.0F) ++eyeRecord.CoverUnknown;
        else if (blend.Enabled && !(blend.SourceColor == Oot3dPicaBlendFactor::One &&
                                    blend.DestinationColor == Oot3dPicaBlendFactor::Zero))
          eyeRecord.CoverBlended += cover;
        else if (draw.ResolvedFragmentShaderSource().find("discard") != std::string_view::npos) eyeRecord.CoverDiscard += cover;
        else eyeRecord.CoverOpaque += cover;
      }
    }
    // Diagnostics (TRIAEVUM_VR_FILL_TRACE=1): the top screen's UI draws without a texture (fills:
    // fades, washes), once per source pc and value
    if (static const bool fillTrace = std::getenv("TRIAEVUM_VR_FILL_TRACE") != nullptr;
        fillTrace && presentation && domain == Oot3d::Renderer::PicaCompositionDomain::Ui &&
        draw.State.Framebuffer.ColorPhysicalAddress == topColor) {
      bool textured = false;
      for (const auto &texture : draw.Textures) textured = textured || texture.State.Enabled;
      static std::vector<std::pair<uint32_t, uint32_t>> seen;
      const std::pair<uint32_t, uint32_t> key{draw.Composition.SourcePc, draw.Composition.NativeValue};
      if (!textured && seen.size() < 64U && std::find(seen.begin(), seen.end(), key) == seen.end()) {
        seen.push_back(key);
        std::fprintf(stderr, "TRIAEVUM_VR fill: pc=0x%08X value=0x%08X layer=%u provenance=%u fb %ux%u split %u\n",
                     draw.Composition.SourcePc, draw.Composition.NativeValue,
                     static_cast<unsigned>(draw.Composition.Layer), static_cast<unsigned>(draw.Composition.Provenance),
                     static_cast<unsigned>(draw.State.Framebuffer.Width),
                     static_cast<unsigned>(draw.State.Framebuffer.Height), static_cast<unsigned>(vrSplit));
      }
    }
    if (vrSplit != VrUiSplit::None) {
      const bool topUi = domain == Oot3d::Renderer::PicaCompositionDomain::Ui &&
                         draw.State.Framebuffer.ColorPhysicalAddress == topColor;
      // A wash of the whole top screen (an area transition's fade to black or white, a flash) is
      // drawn in the eyes, where it covers the whole view (the renderer stretches a wash over the
      // whole picture), not on the HUD panel, where it would be a 16:9 box in front of the world. (On
      // the cinema screen the HUD replay covers the screen with it already.)
      bool wash = false;
      if (topUi && !Fast::Vr::RenderCinema()) {
        const auto overrides = sample.Draws[index].Overrides();
        wash = Oot3dPicaVulkanDrawWashesTarget(draw, renderTargetNamespace, &overrides);
        // The screen-space overlay queue's (0x004228E4, queue 4: where the fades are drawn) textured
        // covers too: a transition's iris (a 128 x 128 IA8 circle mask stretched over the whole screen,
        // the white or grey circle of the cutscenes and grottos). In the eyes the renderer lays it over
        // the whole picture at its own proportions (an overlay with its own alpha), the hole straight
        // ahead; on the HUD panel it would be a grey 5:3 board with a hole in it, floating in the world.
        // The queue's placed elements - the hint header - cover only part of the screen.
        constexpr uint32_t kOverlayQueueDraw = 0x004228E4U;
        if (!wash && draw.Composition.SourcePc == kOverlayQueueDraw)
          wash = Oot3dPicaVulkanDrawCoversTarget(draw, renderTargetNamespace, &overrides);
        static const bool washTrace = std::getenv("TRIAEVUM_VR_FILL_TRACE") != nullptr;
        static uint32_t washesLogged = 0U, irisesLogged = 0U;
        static const auto traceStart = std::chrono::steady_clock::now();
        const bool textured = std::any_of(draw.Textures.begin(), draw.Textures.end(),
                                          [](const auto &texture) { return texture.State.Enabled; });
        if (wash && washTrace && vrSplit == VrUiSplit::OmitTopUi &&
            (textured ? irisesLogged++ < 40U : washesLogged++ < 40U)) {
          std::fprintf(stderr, "TRIAEVUM_VR %s in the eyes at %.2f s: pc=0x%08X value=0x%08X\n",
                       textured ? "textured cover (an iris)" : "wash",
                       std::chrono::duration<double>(std::chrono::steady_clock::now() - traceStart).count(),
                       draw.Composition.SourcePc, draw.Composition.NativeValue);
        }
        // And the textured draws that cover the whole top screen, once per source pc and value: overlays
        // such as a transition's iris
        if (!wash && washTrace && vrSplit == VrUiSplit::OmitTopUi &&
            Oot3dPicaVulkanDrawCoversTarget(draw, renderTargetNamespace, &overrides)) {
          static std::vector<std::pair<uint32_t, uint32_t>> covers;
          const std::pair<uint32_t, uint32_t> key{draw.Composition.SourcePc, draw.Composition.NativeValue};
          if (covers.size() < 64U && std::find(covers.begin(), covers.end(), key) == covers.end()) {
            covers.push_back(key);
            std::string textures;
            for (const auto &texture : draw.Textures) {
              if (!texture.State.Enabled) continue;
              char text[96];
              std::snprintf(text, sizeof(text), " [%u: 0x%08X %ux%u format %u wrap %u/%u]",
                            static_cast<unsigned>(texture.Slot), texture.State.PhysicalAddress,
                            static_cast<unsigned>(texture.State.Width), static_cast<unsigned>(texture.State.Height),
                            static_cast<unsigned>(texture.State.Format), static_cast<unsigned>(texture.State.WrapS),
                            static_cast<unsigned>(texture.State.WrapT));
              textures += text;
            }
            std::fprintf(stderr, "TRIAEVUM_VR textured cover: pc=0x%08X value=0x%08X layer=%u%s\n",
                         draw.Composition.SourcePc, draw.Composition.NativeValue,
                         static_cast<unsigned>(draw.Composition.Layer), textures.c_str());
          }
        }
      }
      const bool hudDraw = topUi && !wash;
      if (hudDraw == (vrSplit == VrUiSplit::OmitTopUi)) {
        mOmittedDrawScratch[index] = true;
        ++mStats.OmittedHudDraws;
        continue;
      }
    }
    if (vrSplit == VrUiSplit::TopUiOnly) {
      uint32_t sceneCopy = 0U, copied = 0U;
      for (const auto &texture : draw.Textures) {
        if (!texture.State.Enabled) continue;
        const bool output = std::find(topCopyOutputs.begin(), topCopyOutputs.end(),
                                      texture.State.PhysicalAddress) != topCopyOutputs.end();
        const bool produced = std::any_of(
            texture.CopyReferences.begin(), texture.CopyReferences.end(), [&](const auto &reference) {
              return std::find(topCopyCompletions.begin(), topCopyCompletions.end(),
                               reference.CompletionId) != topCopyCompletions.end();
            });
        if (output || produced) {
          sceneCopy = texture.State.PhysicalAddress;
          break;
        }
        if (!texture.CopyReferences.empty()) copied = texture.State.PhysicalAddress;
      }
      static uint32_t omittedLogged = 0U, copiedLogged = 0U;
      if (sceneCopy != 0U) {
        if (omittedLogged < 12U) {
          ++omittedLogged;
          std::fprintf(stderr,
                       "TRIAEVUM_VR_HUD_SCENE_COPY_DRAW left out of the HUD: pc=0x%08X texture=0x%08X "
                       "(a copy of the top screen 0x%08X)\n",
                       draw.Composition.SourcePc, sceneCopy, topColor);
        }
        mOmittedDrawScratch[index] = true;
        ++mStats.OmittedHudDraws;
        continue;
      }
      if (copied != 0U && copiedLogged < 12U) {
        ++copiedLogged;
        std::fprintf(stderr,
                     "TRIAEVUM_VR_HUD_COPIED_TEXTURE kept on the HUD: pc=0x%08X texture=0x%08X "
                     "(a GPU copy not of the top screen)\n",
                     draw.Composition.SourcePc, copied);
      }
      // Diagnostics (developer environment): TRIAEVUM_VR_HUD_SKIP_PC="0x...,0x..." leaves those
      // source PCs out of the HUD replay; TRIAEVUM_VR_HUD_DRAW_TRACE=1 lists the draws it keeps (one
      // replay in 300)
      static const std::vector<uint32_t> skipPcs = [] {
        std::vector<uint32_t> pcs;
        if (const char *text = std::getenv("TRIAEVUM_VR_HUD_SKIP_PC")) {
          for (const char *at = text; *at != '\0';) {
            char *end = nullptr;
            const unsigned long value = std::strtoul(at, &end, 16);
            if (end == at) break;
            pcs.push_back(static_cast<uint32_t>(value));
            at = *end == ',' ? end + 1 : end;
          }
        }
        return pcs;
      }();
      if (std::find(skipPcs.begin(), skipPcs.end(), draw.Composition.SourcePc) != skipPcs.end()) {
        mOmittedDrawScratch[index] = true;
        ++mStats.OmittedHudDraws;
        continue;
      }
      // Only the message panel, its font and its advance/choice icons. This draw queue also
      // serves other screens, so never retain a mixed HUD or a draw with unknown textures.
      if (dialogueOnly) {
        dialogueOnly = draw.Composition.SourcePc == 0x0042CBCCU;
        bool textured = false;
        for (const auto &binding : draw.Textures) {
          const auto &t = binding.State;
          if (!t.Enabled) continue;
          textured = true;
          const auto format = static_cast<unsigned>(t.Format);
          if (t.Width == 256 && t.Height == 256 && format == 0U)
            dialogueBackground = t.PhysicalAddress;
          else if (t.Width == 1024 && t.Height == 1024 && format == 11U)
            dialogueText = true;
          else if (!(t.Width == 256 && t.Height == 128 && format == 4U))
            dialogueOnly = false;
        }
        dialogueOnly = dialogueOnly && textured;
      }
      static const bool drawTrace = std::getenv("TRIAEVUM_VR_HUD_DRAW_TRACE") != nullptr;
      if (drawTrace && mVrHudTraceReplay) {
        std::fprintf(stderr, "TRIAEVUM_VR_HUD_DRAW pc=0x%08X value=0x%08X layer=%u provenance=%u fb=%ux%u fmt=%u",
                     draw.Composition.SourcePc, draw.Composition.NativeValue,
                     static_cast<unsigned>(draw.Composition.Layer), static_cast<unsigned>(draw.Composition.Provenance),
                     static_cast<unsigned>(draw.State.Framebuffer.Width),
                     static_cast<unsigned>(draw.State.Framebuffer.Height),
                     static_cast<unsigned>(draw.State.Framebuffer.ColorFormat));
        for (const auto &texture : draw.Textures) {
          if (!texture.State.Enabled) continue;
          std::fprintf(stderr, " tex%u=0x%08X %ux%u f%u", static_cast<unsigned>(texture.Slot),
                       texture.State.PhysicalAddress, static_cast<unsigned>(texture.State.Width),
                       static_cast<unsigned>(texture.State.Height), static_cast<unsigned>(texture.State.Format));
        }
        std::fprintf(stderr, "\n");
      }
    }
    if (presentation && !mNativeGameplayHudVisible &&
        domain == Oot3d::Renderer::PicaCompositionDomain::Ui &&
        (mGameplayHudClassifier
             ? mGameplayHudClassifier(draw.Composition.SourcePc, draw.Composition.NativeValue)
             : draw.Composition.SourcePc == kOot3dGameplayHudDrawEntry)) {
      mOmittedDrawScratch[index] = true;
      ++mStats.OmittedHudDraws;
      continue;
    }
    const auto &framebuffer = draw.State.Framebuffer;
    mCompositionDrawScratch.push_back({
        .SubmissionId = draw.SubmissionId,
        .Target = {
            .RenderTargetNamespace = renderTargetNamespace,
            .ColorPhysicalAddress = framebuffer.ColorPhysicalAddress,
            .DepthPhysicalAddress = framebuffer.DepthPhysicalAddress,
            .FramebufferWidth = framebuffer.Width,
            .FramebufferHeight = framebuffer.Height,
            .ColorFormat = framebuffer.ColorFormat,
            .DepthFormat = framebuffer.DepthFormat,
        },
        .Domain = domain,
        .Composition = {
            .Layer = static_cast<Oot3d::Renderer::PicaCompositionLayer>(
                static_cast<uint8_t>(draw.Composition.Layer)),
            .Provenance =
                static_cast<Oot3d::Renderer::PicaCompositionProvenance>(
                    static_cast<uint8_t>(draw.Composition.Provenance)),
            .SourcePc = draw.Composition.SourcePc,
            .NativeValue = draw.Composition.NativeValue,
            .NativeProjectedShadow = draw.Composition.NativeProjectedShadow,
            .NativeActorGeometry = draw.Composition.NativeActorGeometry,
            .NativeActorIdentity = draw.Composition.NativeActorIdentity,
            .IsolatedLighting = draw.Composition.IsolatedLighting,
            .TemporalIdentity = draw.Composition.TemporalIdentity,
            .StaticShadowCacheEligible =
                Oot3dNativeGame::StaticShadowCacheEligibleActor(
                    mStaticShadowActors,
                    draw.Composition.NativeActorGeometry,
                    draw.Composition.NativeActorIdentity),
            .ExcludeFromPresentationFxaa = draw.Composition.ExcludeFromPresentationFxaa,
            .PreserveNativeUiSampling = draw.Composition.PreserveNativeUiSampling,
            .GrowsNoGrass = draw.Composition.GrowsNoGrass,
        },
    });
  }
  if (nearestActor >= 0 && recordEyes && (std::isfinite(pictureNearest) || pictureNearestUnknown != 0U)) {
    static uint64_t nearestPictures = 0U;
    static float least = std::numeric_limits<float>::infinity();
    const float metres = pictureNearest / std::max(1.0F, Fast::Vr::UnitsPerMetre());
    least = std::min(least, metres);
    std::fprintf(stderr, "TRIAEVUM_VR nearest actor 0x%X: picture %llu, %.3f m from the eyes (least so far %.3f m)%s\n",
                 static_cast<unsigned>(nearestActor), static_cast<unsigned long long>(++nearestPictures), metres, least,
                 pictureNearestUnknown != 0U ? " (some draws not placed)" : "");
    if ((nearestPictures % 30U) == 1U && pictureBounds[0] < pictureBounds[3])
      std::fprintf(stderr, "TRIAEVUM_VR nearest actor 0x%X: its vertices from the eyes (x right, y up, z back) %.1f..%.1f, %.1f..%.1f, %.1f..%.1f units\n",
                   static_cast<unsigned>(nearestActor), pictureBounds[0], pictureBounds[3], pictureBounds[1], pictureBounds[4],
                   pictureBounds[2], pictureBounds[5]);
  }
  if (heavy) {
    std::sort(heavyKinds.begin(), heavyKinds.end(),
              [](const HeavyKind &a, const HeavyKind &b) { return a.Cover > b.Cover; });
    double opaque = 0.0, blended = 0.0;
    uint32_t draws = 0U, unknown = 0U;
    for (const auto &kind : heavyKinds) {
      (kind.Blend >= 0 ? blended : opaque) += kind.Cover;
      draws += kind.Draws, unknown += kind.Unknown;
    }
    char text[256];
    std::snprintf(text, sizeof(text),
                  "TRIAEVUM_VR heavy picture: the GPU %.1f ms on one just before; %u draws, the view covered %.2f times "
                  "without blending and %.2f with it (%u draws not measured; planned in %.1f ms); the most:",
                  heavyMs, draws, opaque, blended, unknown,
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - listStarted).count());
    std::string line = text;
    for (size_t index = 0; index < heavyKinds.size() && index < 12U; ++index) {
      const auto &kind = heavyKinds[index];
      std::snprintf(text, sizeof(text), "%s actor %d pc %08X texture %016llX fragment %016llX blend %d: %u draws, %u indices, %.2f",
                    index != 0U ? ";" : "", kind.Actor, kind.Pc, static_cast<unsigned long long>(kind.Texture),
                    static_cast<unsigned long long>(kind.Fragment), kind.Blend, kind.Draws, kind.Indices, kind.Cover);
      line += text;
    }
    std::fprintf(stderr, "%s\n", line.c_str());
  }
  // The list goes to eye_draws.txt in the working folder (TRIAEVUM_VR_EYE_DRAWS_FILE another file): line by line on
  // stderr it would hold the render thread for seconds
  if (listing) {
    static const char *const listFile = [] {
      const char *text = std::getenv("TRIAEVUM_VR_EYE_DRAWS_FILE");
      return text != nullptr && text[0] != '\0' ? text : "eye_draws.txt";
    }();
    if (std::FILE *file = std::fopen(listFile, "ab")) {
      std::fprintf(file, "%sTRIAEVUM_VR eye draws listed in %.1f ms\n", listText.c_str(),
                   std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - listStarted).count());
      std::fclose(file);
    }
  }
  if (vrSplit == VrUiSplit::TopUiOnly) {
    // A page advance can draw just the dark background for several pictures. Keep the last
    // readable HUD snapshot across that gap only. Never hold the eyes, a first opening, a
    // closed box, or a new page with even its first glyph. The game continues to process input.
    // The gap lasts up to four game frames here. Allow for slow frames but cap stale pages.
    const bool heldPage = dialogueOnly && dialogueBackground != 0U && !dialogueText && mVrDialoguePage &&
                          mVrDialoguePage->Background == dialogueBackground &&
                          std::chrono::steady_clock::now() - mVrDialoguePage->DrawnAt < std::chrono::milliseconds(250) &&
                          HasSnapshot(mVrDialoguePage->Transfer, renderTargetNamespace);
    Fast::Vr::HoldRenderDialogue(heldPage ? &mVrDialoguePage->Page : nullptr);
    if (static const bool trace = std::getenv("TRIAEVUM_VR_DIALOGUE_TRACE") != nullptr; trace) {
      static uint32_t picture = 0U;
      static std::string last;
      const auto page = Fast::Vr::RenderDialogue();
      char line[200];
      std::snprintf(line, sizeof(line), "letters %s, page %d box %d image %.0f %.0f %.0f %.0f",
                    dialogueText ? "drawn" : heldPage ? "held" : "none", int(page.Shown), int(page.OnPanel), page.Image[0], page.Image[1],
                    page.Image[2], page.Image[3]);
      ++picture;
      if (std::exchange(last, std::string(line)) != line) std::fprintf(stderr, "TRIAEVUM_VR dialogue picture %u: %s\n", picture, line);
    }
    if (heldPage) {
      if (mVrHudTraceReplay && std::getenv("TRIAEVUM_VR_HUD_DRAW_TRACE") != nullptr)
        std::fprintf(stderr, "TRIAEVUM_VR HUD: holding dialogue over a background-only replay\n");
      return PresentExisting(backend, mVrDialoguePage->Transfer, renderTargetNamespace, error);
    }
    mVrDialoguePage.reset();
    mVrHudDrawn = !mCompositionDrawScratch.empty();
    if (!mVrHudDrawn) return true;   // no UI on the top screen this frame
  }
  // A memory fill over a draw target's whole color buffer clears it: the
  // target's composition starts again at the draw after the fill.
  mCompositionResetScratch.clear();
  for (const auto &fill : sample.MemoryFills) {
    for (const auto &draw : mCompositionDrawScratch) {
      const auto &target = draw.Target;
      const uint32_t bytesPerPixel = target.ColorFormat == 0U ? 4U
                                     : target.ColorFormat == 1U ? 3U
                                                                : 2U;
      const uint64_t colorBytes = uint64_t{target.FramebufferWidth} *
                                  target.FramebufferHeight * bytesPerPixel;
      if (fill.StartPhysicalAddress != target.ColorPhysicalAddress ||
          uint64_t{fill.EndPhysicalAddress} - fill.StartPhysicalAddress < colorBytes)
        continue;
      const bool known = std::any_of(
          mCompositionResetScratch.begin(), mCompositionResetScratch.end(),
          [&](const auto &reset) {
            return reset.Target == target &&
                   reset.BeforeSubmissionId == fill.BeforeDrawSubmissionId;
          });
      if (!known)
        mCompositionResetScratch.push_back({target, fill.BeforeDrawSubmissionId});
    }
  }
  uint64_t compositionSequenceId = mNextCompositionSequenceId++;
  if (mNextCompositionSequenceId == 0U) {
    mNextCompositionSequenceId = 1U;
  }
  {
    OptionalTimer timer(mTimings.Enabled,
                        mTimings.CompositionPublicationSeconds);
    if (!backend.PublishPicaCompositionSequence(
            {
                .SchemaVersion = Oot3d::Renderer::
                    kPicaCompositionSequenceSchemaVersion,
                .SequenceId = compositionSequenceId,
                .Draws = mCompositionDrawScratch,
                .Purpose =
                    presentation
                        ? Oot3d::Renderer::PicaCompositionPurpose::Presentation
                        : Oot3d::Renderer::PicaCompositionPurpose::NativeMemory,
                .TargetResets = mCompositionResetScratch,
            },
            error)) {
      ++mStats.CompositionPublicationFailures;
      return false;
    }
  }
  ++mStats.CompositionSequencesPublished;
  mStats.CompositionDrawReferencesPublished +=
      mCompositionDrawScratch.size();

  // Presentation work the backend needs ahead of native order (this sample's
  // shadow casters before their receivers) receives the draws it selects
  // first; every draw is still submitted below, in native order, exactly once.
  // Native-memory execution keeps its canonical sequence untouched.
  if (presentation) {
    OptionalTimer timer(mTimings.Enabled, mTimings.DrawPreparationSeconds);
    size_t published = 0;
    for (size_t index = 0; index < sample.Draws.size(); ++index) {
      if (mOmittedDrawScratch[index] ||
          !backend.WantsPicaSequenceDrawPreparation(
              mCompositionDrawScratch[published++])) {
        continue;
      }
      const auto &drawView = sample.Draws[index];
      auto overrides = drawView.Overrides();
      overrides.StaticShadowActors = &mStaticShadowActors;
      if (!PrepareOot3dPicaVulkanSequenceDraw(backend, *drawView.BasePlan,
                                              error, renderTargetNamespace,
                                              &overrides)) {
        return false;
      }
      ++mStats.PreparedDraws;
    }
  }

  ++mStats.ExecutionLists;
  switch (kind) {
  case Oot3dPicaPresentationExecutionKind::CurrentFrame:
    ++mStats.CurrentFrameLists;
    break;
  case Oot3dPicaPresentationExecutionKind::InterpolatedFrame:
    ++mStats.InterpolatedFrameLists;
    break;
  case Oot3dPicaPresentationExecutionKind::RepeatedFrame:
    ++mStats.RepeatedFrameLists;
    break;
  case Oot3dPicaPresentationExecutionKind::NativeFrame:
    ++mStats.NativeFrameLists;
    break;
  case Oot3dPicaPresentationExecutionKind::DependencyFlush:
    ++mStats.DependencyFlushes;
    break;
  }
  mStats.InterpolatedDraws += sample.InterpolatedDraws;

  size_t fillIndex = 0;
  size_t transferIndex = 0;
  bool topSnapshotExecuted = false;
  const auto fills = sample.MemoryFills;
  const auto transfers = sample.DisplayTransfers;
  const auto submitFill = [&](const Oot3dPicaMemoryFillSubmission &fill) {
    // The HUD replay's target stays transparent (cleared above).
    if (vrSplit == VrUiSplit::TopUiOnly) return true;
    OptionalTimer timer(mTimings.Enabled, mTimings.MemoryFillSeconds);
    if (!SubmitOot3dPicaVulkanMemoryFill(backend, fill, error,
                                         renderTargetNamespace)) {
      return false;
    }
    ++mStats.MemoryFillsExecuted;
    return true;
  };
  const auto submitTransfer = [&](const Oot3dPicaDisplayTransferSubmission
                                      &transfer) {
    OptionalTimer timer(mTimings.Enabled, mTimings.SnapshotTransferSeconds);
    // Real execution publishes byte visibility and discharges PPF, including
    // guarded deferred RAM. Replayed/interpolated/restored transfers recreate
    // only the GPU version; they never publish a second guest write.
    const bool materializeGuest =
        kind == Oot3dPicaPresentationExecutionKind::DependencyFlush &&
        transfer.Transfer.TextureCopyBytes != 0U && transfer.SignalInterrupt;
    if (!SubmitOot3dPicaVulkanDisplayTransfer(backend, transfer, false, error,
                                              renderTargetNamespace,
                                              materializeGuest)) {
      return false;
    }
    mSnapshotCompletions[MakeSnapshotTarget(transfer, renderTargetNamespace)] =
        transfer.CompletionId;
    ++mStats.DisplaySnapshotsExecuted;
    topSnapshotExecuted =
        topSnapshotExecuted || SameTransfer(transfer, sample.TopTransfer);
    return true;
  };

  for (size_t drawIndex = 0; drawIndex < sample.Draws.size(); ++drawIndex) {
    const auto &drawView = sample.Draws[drawIndex];
    const auto &draw = *drawView.BasePlan;
    while (transferIndex < transfers.size() &&
           transfers[transferIndex].AfterDrawSubmissionId < draw.SubmissionId) {
      if (!submitTransfer(transfers[transferIndex++])) {
        return false;
      }
    }
    while (fillIndex < fills.size() &&
           fills[fillIndex].BeforeDrawSubmissionId <= draw.SubmissionId) {
      if (!submitFill(fills[fillIndex++])) {
        return false;
      }
    }
    auto overrides = drawView.Overrides();
    overrides.StaticShadowActors = &mStaticShadowActors;
    if (!mOmittedDrawScratch[drawIndex]) {
      OptionalTimer timer(mTimings.Enabled, mTimings.DrawSubmissionSeconds);
      Oot3dPicaVulkanDrawBridgeTiming bridgeTiming;
      const auto submitStarted = recordEyes ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
      if (eyeCull) Fast::Vr::PendingDrawEyeBounds() = mVrEyeBoundsScratch[drawIndex];
      const bool submitted = SubmitOot3dPicaVulkanDrawPlan(
          backend, draw, error, renderTargetNamespace, &overrides,
          mTimings.Enabled ? &bridgeTiming : nullptr);
      if (eyeCull) Fast::Vr::PendingDrawEyeBounds() = {};
      if (recordEyes)
        eyeRecord.SubmitSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - submitStarted).count();
      if (mTimings.Enabled) {
        mTimings.DrawUniformPackingSeconds +=
            bridgeTiming.UniformPackingSeconds;
        mTimings.DrawViewConstructionSeconds +=
            bridgeTiming.ViewConstructionSeconds;
        mTimings.DrawBackendSubmissionSeconds +=
            bridgeTiming.BackendSubmissionSeconds;
      }
      if (!submitted) {
        return false;
      }
      ++mStats.ExecutedDraws;
    }
    while (transferIndex < transfers.size() &&
           transfers[transferIndex].AfterDrawSubmissionId ==
               draw.SubmissionId) {
      if (!submitTransfer(transfers[transferIndex++])) {
        return false;
      }
    }
  }
  while (fillIndex < fills.size()) {
    if (!submitFill(fills[fillIndex++])) {
      return false;
    }
  }
  while (transferIndex < transfers.size()) {
    if (!submitTransfer(transfers[transferIndex++])) {
      return false;
    }
  }
  if (recordEyes)
    Fast::Vr::NoteResolutionTestDraws(static_cast<uint32_t>(
        eyeRecord.Draws - (leaveFolded ? eyeRecord.Folded : 0U) - eyeRecord.Culled - eyeDrawsBefore));
  // Every 10 s: what the eyes were given a picture, and what was left out
  if (recordEyes && std::chrono::steady_clock::now() - eyeRecord.Since >= std::chrono::seconds(10)) {
    const double pictures = static_cast<double>(std::max<uint64_t>(eyeRecord.Pictures, 1U));
    const uint64_t folded = leaveFolded ? eyeRecord.Folded : 0U, foldedIndices = leaveFolded ? eyeRecord.FoldedIndices : 0U;
    const uint64_t drawn = eyeRecord.Draws - folded - eyeRecord.Culled;
    std::fprintf(stderr,
                 "TRIAEVUM_VR eye draws (10 s): %llu pictures; a picture %.1f draws to the eyes (%.0f indices), %.1f "
                 "drawn (%.0f indices); %.1f drawing nothing (folded by the town's edit, %.0f indices) and "
                 "%.1f outside the view (%.0f indices; %.1f of them town pieces, %.1f actors'); boxes known for %.1f, "
                 "%.1f town pieces, %.1f actors' draws (%.0f indices); the draws' submission %.2f ms a picture on the "
                 "render thread (%.1f us a draw)%s%s\n",
                 static_cast<unsigned long long>(eyeRecord.Pictures), eyeRecord.Draws / pictures,
                 eyeRecord.Indices / pictures, drawn / pictures,
                 (eyeRecord.Indices - foldedIndices - eyeRecord.CulledIndices) / pictures,
                 eyeRecord.Folded / pictures, eyeRecord.FoldedIndices / pictures, eyeRecord.Culled / pictures,
                 eyeRecord.CulledIndices / pictures, eyeRecord.TownCulled / pictures, eyeRecord.ActorsCulled / pictures,
                 eyeRecord.Bounded / pictures, eyeRecord.Town / pictures, eyeRecord.Actors / pictures,
                 eyeRecord.ActorIndices / pictures, eyeRecord.SubmitSeconds * 1000.0 / pictures,
                 drawn != 0U ? eyeRecord.SubmitSeconds * 1.0e6 / static_cast<double>(drawn) : 0.0,
                 leaveFolded ? "" : " (folded draws kept: TRIAEVUM_VR_FOLDED_DRAWS=0)",
                 viewCullMargin >= 0.0F ? "" : " (view cull off: TRIAEVUM_VR_VIEW_CULL=0)");
    if (eyeRecord.Behind != 0U)
      std::fprintf(stderr, "TRIAEVUM_VR eye draws behind the Temple courtyard's walls (10 s): %.1f a picture (%.0f indices), "
                           "counted in those outside the view\n",
                   eyeRecord.Behind / pictures, eyeRecord.BehindIndices / pictures);
    if (eyeRecord.Listed != 0U) {
      const double listed = static_cast<double>(eyeRecord.Listed);
      std::fprintf(stderr, "TRIAEVUM_VR eye cover (10 s, %llu pictures listed): the drawn draws cover the first eye's view "
                           "%.2f times a picture opaque, %.2f blended, %.2f with a discard; %.1f draws not known\n",
                   static_cast<unsigned long long>(eyeRecord.Listed), eyeRecord.CoverOpaque / listed,
                   eyeRecord.CoverBlended / listed, eyeRecord.CoverDiscard / listed, eyeRecord.CoverUnknown / listed);
    }
    if (eyeRecord.Checked != 0U)
      std::fprintf(stderr, "TRIAEVUM_VR view cull check (10 s): %llu draws left out checked vertex by vertex, %llu with a "
                           "vertex in the view\n",
                   static_cast<unsigned long long>(eyeRecord.Checked), static_cast<unsigned long long>(eyeRecord.CheckFailed));
    eyeRecord = EyeDrawRecord{};
  }

  if (kind == Oot3dPicaPresentationExecutionKind::DependencyFlush) {
    if (present) {
      SetError(error, "PICA dependency flush cannot present a scanout");
      return false;
    }
    mAccumulator.CompleteDependencyWork();
    return true;
  }
  if (!topSnapshotExecuted) {
    if (!submitTransfer(sample.TopTransfer)) {
      return false;
    }
  } else {
    ++mStats.RedundantTopSnapshotCopiesAvoided;
  }
  if (present) {
    {
      OptionalTimer timer(mTimings.Enabled, mTimings.PresentTransferSeconds);
      if (!SubmitOot3dPicaVulkanDisplayTransfer(
              backend, sample.TopTransfer, true, error,
              renderTargetNamespace)) {
        return false;
      }
    }
    ++mStats.PresentedTransfers;
    if (dialogueOnly && dialogueBackground != 0U && dialogueText)
      mVrDialoguePage = DialoguePage{sample.TopTransfer, dialogueBackground, std::chrono::steady_clock::now(), Fast::Vr::RenderDialogue()};
  }
  return true;
}

bool Oot3dPicaPresentationScheduler::VrUiSplitUseful(
    const Oot3dPicaVisualFrameViewSample &sample) noexcept {
  const uint32_t topColor = sample.TopTransfer.InputPhysicalAddress;
  bool topUi = false, other = false;
  for (const auto &view : sample.Draws) {
    if (view.BasePlan == nullptr) continue;
    const auto &draw = *view.BasePlan;
    const bool ui = static_cast<Oot3d::Renderer::PicaCompositionDomain>(
                        static_cast<uint8_t>(draw.CompositionDomain)) ==
                        Oot3d::Renderer::PicaCompositionDomain::Ui &&
                    draw.State.Framebuffer.ColorPhysicalAddress == topColor;
    (ui ? topUi : other) = true;
    if (topUi && other) return true;
  }
  mVrDialoguePage.reset();
  mVrHudDrawn = false;
  return false;
}

bool Oot3dPicaPresentationScheduler::PresentExisting(
    Oot3d::Renderer::PicaRenderBackend &backend,
    const Oot3dPicaDisplayTransferSubmission &transfer,
    uint64_t renderTargetNamespace, std::string *error) {
  OptionalTimer timer(mTimings.Enabled, mTimings.PresentExistingSeconds);
  if (!HasSnapshot(transfer, renderTargetNamespace)) {
    SetError(error, "PICA display snapshot has not been executed");
    return false;
  }
  if (!SubmitOot3dPicaVulkanDisplayTransfer(backend, transfer, true, error,
                                            renderTargetNamespace)) {
    return false;
  }
  ++mStats.PresentedTransfers;
  ++mStats.ReusedSnapshots;
  return true;
}

bool Oot3dPicaPresentationScheduler::HasSnapshot(
    const Oot3dPicaDisplayTransferSubmission &transfer,
    uint64_t renderTargetNamespace) const {
  const auto found = mSnapshotCompletions.find(
      MakeSnapshotTarget(transfer, renderTargetNamespace));
  return found != mSnapshotCompletions.end() &&
         found->second == transfer.CompletionId;
}

void Oot3dPicaPresentationScheduler::SetTimingEnabled(bool enabled) noexcept {
  if (mTimings.Enabled == enabled) {
    return;
  }
  mTimings = {};
  mTimings.Enabled = enabled;
}

void Oot3dPicaPresentationScheduler::Reset() {
  const bool timingEnabled = mTimings.Enabled;
  mAccumulator = {};
  mPresentationSerial.reset();
  mExecutedDrawsThisPresentation.clear();
  mCompositionDrawScratch.clear();
  mSnapshotCompletions.clear();
  mVrDialoguePage.reset();
  mTimings = {};
  mTimings.Enabled = timingEnabled;
  ++mStats.Resets;
}

size_t Oot3dPicaPresentationScheduler::PendingDrawCount() const {
  return mAccumulator.PendingDrawCount();
}

bool Oot3dPicaPresentationScheduler::HasPendingRawCopyCompletion() const {
  return mAccumulator.HasPendingRawCopyCompletion();
}

const Oot3dPicaPresentationSchedulerStats &
Oot3dPicaPresentationScheduler::Stats() const noexcept {
  return mStats;
}

const Oot3dPicaPresentationSchedulerTimings &
Oot3dPicaPresentationScheduler::Timings() const noexcept {
  return mTimings;
}

Oot3dPicaPresentationScheduler::SnapshotTarget
Oot3dPicaPresentationScheduler::MakeSnapshotTarget(
    const Oot3dPicaDisplayTransferSubmission &transfer,
    uint64_t renderTargetNamespace) {
  return {renderTargetNamespace, transfer.OutputPhysicalAddress};
}

} // namespace Oot3dNativeGame
