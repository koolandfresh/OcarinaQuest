// Vulkan backend: presentation settings and the frame (StartFrame, EndFrame, FinishRender).
#ifdef ENABLE_OOT3D_VULKAN
#include "gfx_vulkan_internal.h"
#include "fast/backends/gfx_vulkan_device_wait.h"
#include "fast/extension/grass_stage_profile.h"
#include "fast/renderer3ds/pica_fragment_balance.h"
#include "fast/renderer3ds/pica_surface_debug.h"
#include "fast/renderer3ds/pica_surface_emission.h"
#include "fast/backends/startup_checkpoints.h"
#include "fast/backends/gfx_vulkan_openxr.h"
#include "fast/vr/vr_head.h"
#include "fast/vr/vr_pass_map.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace Fast {

bool GfxRenderingAPIVulkan::ApplyPresentationSettings(const Extension::TitlePresentationSettingsView& requestedSettings,
                                                      std::string* error) {
    auto settings = requestedSettings;
#ifdef __ANDROID__
    // Android presents to the Activity surface only: fullscreen at its size.
    settings.WindowMode = 1;
    int32_t outputX = 0, outputY = 0;
    mWindowBackend->GetDimensions(&settings.Width, &settings.Height, &outputX, &outputY);
#else
    // At startup a windowed request opens inside the display's work area, as
    // the window host created it; a later choice in F1 is applied as asked.
    // The product's default request (nobody chose a size, or "Reset display
    // settings") opens at the default fit of the screen when the host enabled
    // that policy.
    // VR mode: a windowed output keeps the headset eye's shape the window opened with (the
    // picture the headset gets is the window's); the stored size is not applied.
    uint32_t vrWidth = 0U, vrHeight = 0U;
    if (settings.WindowMode == 0U && Vr::Requested() && Vr::SuggestedWindowSize(&vrWidth, &vrHeight)) {
        settings.Width = vrWidth;
        settings.Height = vrHeight;
    } else if (settings.WindowMode == 0U) {
        const WindowExtent resolved = mWindowBackend->ResolveWindowedExtent(
            { settings.Width, settings.Height }, settings.DefaultExtent,
            settings.TransactionKind == static_cast<uint8_t>(Extension::RendererPresentationRequestKind::Initial));
        settings.Width = resolved.Width;
        settings.Height = resolved.Height;
    }
#endif
    if (!mInitialized || mFrameActive || settings.WindowMode > 2U ||
        settings.Width < 320U || settings.Height < 240U) {
        if (error != nullptr) {
            *error =
                "invalid or unsafe OOT3D presentation-settings transaction";
        }
        mDiagnostics.RecordPresentationTransaction(
            settings.TransactionKind, false, true);
        return false;
    }
    // The host may already have created the requested window. Adopt that state
    // instead of destroying a usable swapchain on the first gameplay frame.
    if (!mPresentationSettingsApplied && !mSwapchainDirty &&
        mSwapchainImages.size() >= 2U && mVsyncEnabled == settings.VSync) {
        uint32_t width = 0, height = 0;
        int32_t x = 0, y = 0;
        mWindowBackend->GetDimensions(&width, &height, &x, &y);
        const uint8_t mode = !mWindowBackend->IsFullscreen() ? 0U
            : mWindowBackend->IsWindowedFullscreen() ? 1U : 2U;
        if (mode == settings.WindowMode && width == settings.Width &&
            height == settings.Height) {
            mAppliedWindowMode = mode;
            mAppliedOutputWidth = width;
            mAppliedOutputHeight = height;
            mAppliedVsync = settings.VSync;
            mPresentationSettingsApplied = true;
        }
    }
    if (mPresentationSettingsApplied &&
        mAppliedWindowMode == settings.WindowMode &&
        mAppliedOutputWidth == settings.Width &&
        mAppliedOutputHeight == settings.Height &&
        mAppliedVsync == settings.VSync) {
        mDiagnostics.SetPresentationState({
            true,
            mAppliedWindowMode,
            mAppliedOutputWidth,
            mAppliedOutputHeight,
            mSwapchainExtent.width,
            mSwapchainExtent.height,
            mAppliedVsync,
        });
        mDiagnostics.RecordPresentationTransaction(
            settings.TransactionKind, true, false);
        return true;
    }

    Extension::TitlePresentationSettingsView previous;
    if (mPresentationSettingsApplied) {
        previous = {
            mAppliedWindowMode,
            mAppliedOutputWidth,
            mAppliedOutputHeight,
            mAppliedVsync,
        };
    } else {
        int32_t x = 0;
        int32_t y = 0;
        mWindowBackend->GetDimensions(
            &previous.Width, &previous.Height, &x, &y);
        const bool borderless =
            mWindowBackend->IsWindowedFullscreen();
        previous.WindowMode = !mWindowBackend->IsFullscreen()
            ? 0U
            : borderless ? 1U : 2U;
        previous.VSync = mVsyncEnabled;
    }

    const auto apply = [&](const Extension::TitlePresentationSettingsView& value,
                           bool allowInjectedFailure) {
        const bool fullscreen = value.WindowMode != 0U;
        const bool borderless = value.WindowMode == 1U;
        const bool currentlyBorderless =
            mWindowBackend->IsWindowedFullscreen();
        const uint8_t currentMode = !mWindowBackend->IsFullscreen()
            ? 0U
            : currentlyBorderless ? 1U : 2U;
        const bool fullscreenFlavorChanged =
            fullscreen && currentMode != 0U &&
            currentMode != value.WindowMode;
        const bool exclusiveModeChanged =
            currentMode == 2U && value.WindowMode == 2U;
        const bool leavingFullscreen =
            !fullscreen && currentMode != 0U;
        if (fullscreenFlavorChanged || exclusiveModeChanged ||
            leavingFullscreen) {
            mWindowBackend->SetFullscreen(false);
        }

        int32_t x = 0;
        int32_t y = 0;
        uint32_t oldWidth = 0;
        uint32_t oldHeight = 0;
        mWindowBackend->GetDimensions(
            &oldWidth, &oldHeight, &x, &y);
        mWindowBackend->SetWindowedFullscreen(borderless);
        if (!fullscreen || !borderless) {
            mWindowBackend->SetDimensions(
                value.Width, value.Height, x, y);
        }
        if (value.WindowMode == 2U &&
            !mWindowBackend->SetExclusiveFullscreenDisplayMode(
                value.Width, value.Height)) {
            throw std::runtime_error(
                "SDL rejected the requested exclusive display mode");
        }
        if (mWindowBackend->IsFullscreen() != fullscreen) {
            mWindowBackend->SetFullscreen(fullscreen);
        } else if (fullscreenFlavorChanged || exclusiveModeChanged) {
            mWindowBackend->SetFullscreen(true);
        }
        if (mWindowBackend->IsFullscreen() != fullscreen) {
            throw std::runtime_error(
                "SDL rejected the requested fullscreen mode");
        }
        if (fullscreen &&
            mWindowBackend->IsWindowedFullscreen() != borderless) {
            throw std::runtime_error(
                "SDL rejected the requested fullscreen flavor");
        }
        mVsyncEnabled = value.VSync;
        mSwapchainDirty = true;
        RecreateSwapchain();
        if (mSwapchainDirty || mSwapchainImages.size() < 2U) {
            throw std::runtime_error(
                "swapchain recreation did not produce usable images");
        }
        if (allowInjectedFailure) {
            const char* inject = std::getenv(
                "OOT3D_GRAPHICS_TEST_FAIL_PRESENTATION_APPLY");
            if (inject != nullptr &&
                std::string_view(inject) == "1") {
                throw std::runtime_error(
                    "injected presentation transaction failure");
            }
        }
    };

    WaitForAllPresents();
    CheckVk(::Fast::VrVulkan::DeviceWaitIdle(mDevice),
            "vkDeviceWaitIdle(OOT3D presentation settings)");
    try {
        apply(settings, mPresentationSettingsApplied);
    } catch (const std::exception& applyException) {
        try {
            apply(previous, false);
        } catch (const std::exception& rollbackException) {
            throw std::runtime_error(
                std::string("OOT3D presentation apply failed: ") +
                applyException.what() +
                "; rollback failed: " + rollbackException.what());
        }
        mAppliedWindowMode = previous.WindowMode;
        mAppliedOutputWidth = previous.Width;
        mAppliedOutputHeight = previous.Height;
        mAppliedVsync = previous.VSync;
        mPresentationSettingsApplied = true;
        mDiagnostics.SetPresentationState({
            true,
            mAppliedWindowMode,
            mAppliedOutputWidth,
            mAppliedOutputHeight,
            mSwapchainExtent.width,
            mSwapchainExtent.height,
            mAppliedVsync,
        });
        mDiagnostics.RecordPresentationTransaction(
            settings.TransactionKind, false, true);
        if (error != nullptr) {
            *error = std::string(applyException.what()) +
                "; previous presentation settings restored";
        }
        return false;
    }

    mAppliedWindowMode = settings.WindowMode;
    mAppliedOutputWidth = settings.Width;
    mAppliedOutputHeight = settings.Height;
    mAppliedVsync = settings.VSync;
    mPresentationSettingsApplied = true;
    mDiagnostics.SetPresentationState({
        true,
        mAppliedWindowMode,
        mAppliedOutputWidth,
        mAppliedOutputHeight,
        mSwapchainExtent.width,
        mSwapchainExtent.height,
        mAppliedVsync,
    });
    mDiagnostics.RecordPresentationTransaction(
        settings.TransactionKind, true, false);
    return true;
}

void GfxRenderingAPIVulkan::StartFrame() {
    Renderer3ds::SlowStepScope slowStep("start_frame");
    const char* traceEnvironment = std::getenv("TRIAEVUM_FRAME_START_TIMING");
    const bool traceStart = traceEnvironment != nullptr && std::string_view(traceEnvironment) == "1";
    auto startMark = traceStart ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    std::array<double, 7> startTimes{};
    const auto markStart = [&](size_t index) {
        if (!traceStart) return;
        const auto now = std::chrono::steady_clock::now();
        startTimes[index] = std::chrono::duration<double, std::milli>(now - startMark).count();
        startMark = now;
    };
    if (!mInitialized || mFrameActive || mFrameSubmitted) {
        return;
    }
    // Guest completion survives presentations. A visual replay, however, must
    // capture this sample's source image again instead of reusing alpha zero.
    std::erase_if(mHandledNativePicaTextureCopies,
                  [](const auto& entry) { return !entry.second.second; });
    auto& settingsRuntime = Extension::GraphicsSettingsRuntime::Instance();
    Extension::TickAmbientOcclusionDiagnostics(settingsRuntime, mFrameCounter);
    Extension::TickDisplayDiagnostics(settingsRuntime, mFrameCounter);
    if (!mPresentationSettingsHeld) settingsRuntime.TickPresentation();
    const auto initialGraphicsSettings = settingsRuntime.Snapshot();
    const auto presentationRequest =
        Extension::ResolveRendererPresentationRequest(
            initialGraphicsSettings,
            settingsRuntime.PresentationStatus(),
            mPresentationSettingsApplied);
    // VR: the first display settings, the window's size and mode, wait while it is minimised. Once it is restored
    // they need a frame begun on the window's thread, as the one after a skipped frame is.
    const bool settingsWait = presentationRequest.has_value() && !mPresentationSettingsApplied && VrWindowMinimised();
    if (settingsWait) mVrFirstSettingsWait = true;
    else if (mVrFirstSettingsWait && mPresentationSettingsHeld) return;
    if (presentationRequest.has_value() && !mPresentationSettingsHeld && !settingsWait) {
        mVrFirstSettingsWait = false;
        const auto& value = presentationRequest->Value;
        const Extension::TitlePresentationSettingsView view{
            static_cast<uint8_t>(value.Window),
            value.Width,
            value.Height,
            value.VSync,
            static_cast<uint8_t>(presentationRequest->Kind),
            value.Provenance == WindowExtentProvenance::Default,
        };
        std::string presentationError;
        if (ApplyPresentationSettings(view, &presentationError)) {
            if (presentationRequest->RequiresAcknowledgement() &&
                !settingsRuntime.AcknowledgePresentationApplied(
                    initialGraphicsSettings)) {
                SPDLOG_ERROR(
                    "OOT3D renderer applied display settings but the "
                    "transaction could not be acknowledged");
            }
        } else {
            if (presentationRequest->Kind ==
                Extension::RendererPresentationRequestKind::Candidate) {
                settingsRuntime.RejectPresentationApply(
                    initialGraphicsSettings, presentationError);
            }
            SPDLOG_ERROR("OOT3D display settings were not applied: {}",
                         presentationError);
        }
    }
    mSceneDistanceFieldUpdatedThisFrame = false;
    mGrassExecutedThisFrame = false;
    Renderer3ds::PicaSurfaceEmissionRegistry::Instance().BeginFrame();
    ResetSceneEffectState();
    mVrEffectEye = -2;
    mGrassRenderedTargetsThisFrame.clear();
    mGrassInsertionAttemptedTargetsThisFrame.clear();
    mGrassWorldTargetsThisFrame.clear();
    mDirectionalShadowInsertionAttemptedTargetsThisFrame.clear();
    mPointShadowInsertionAttemptedTargetsThisFrame.clear();
    mGrassSurfaceOccurrencesThisFrame.clear();
    mNativePicaDepthWritingDrawsThisFrame = 0;
    mCustomTextureUploadBytesThisFrame = 0;
    if (mFrameCounter > 3U) {
        Extension::GrassSceneBridge::Instance().PruneBeforeFrame(mFrameCounter - 2U);
    }
    settingsRuntime.SetCapability(
        Extension::GraphicsCapability::ValidViewMetadata,
        Extension::SceneViewRuntime::Instance().LatestPerspective().has_value(),
        "No valid perspective frustum has been published by the game runtime");
    if (const char* grassSmoke = std::getenv("OOT3D_GRAPHICS_GRASS_AUTO");
        grassSmoke != nullptr && std::string_view(grassSmoke) == "1") {
        auto candidate = settingsRuntime.Snapshot();
        if (candidate.Grass.Rules.empty()) {
            const auto selectors =
                Extension::GrassSceneBridge::Instance().AvailableTextures();
            static bool grassSmokeSourceReported = false;
            if (!selectors.empty() && !grassSmokeSourceReported) {
                std::fprintf(stderr,
                    "OOT3D grass smoke: %zu source meshes, %zu texture selectors\n",
                    Extension::GrassSceneBridge::Instance().Size(), selectors.size());
                grassSmokeSourceReported = true;
            }
            uint64_t requestedHash = 0U;
            if (const char* hash = std::getenv("OOT3D_GRAPHICS_GRASS_HASH");
                hash != nullptr) {
                char* end = nullptr;
                requestedHash = std::strtoull(hash, &end, 16);
                if (end == hash || *end != '\0') requestedHash = 0U;
            }
            size_t addedRules = 0U;
            for (size_t index = 0;
                 index < selectors.size() && addedRules < 128U; ++index) {
                if (requestedHash != 0U &&
                    selectors[index].Rgba8Hash != requestedHash) continue;
                Extension::GrassPlacementRule rule;
                rule.RuleId = static_cast<uint32_t>(addedRules + 1U);
                rule.Target = selectors[index];
                rule.InputBlack = 0.0F;
                candidate.Grass.Rules.push_back(rule);
                ++addedRules;
            }
            if (!candidate.Grass.Rules.empty()) {
                candidate.Preset = Extension::GraphicsPreset::Custom;
                candidate.Grass.Quality = Extension::GrassQuality::Medium;
                candidate.Grass.Generation.InstancesPerSquareMeter =
                    3.0F;
                candidate.Grass.MaxInstancesPerRoom = 30000U;
                candidate.Grass.DrawDistance = 1200.0F;
                candidate.Grass.WindDirectionDegrees = 35.0F;
                candidate.Grass.WindStrength = 0.5F;
                candidate.Grass.WindSpeed = 1.2F;
                settingsRuntime.Apply(std::move(candidate));
            }
        }
    }
    auto graphicsSnapshot = settingsRuntime.SnapshotForRendering();
    // Water reflections with Reflections Off (EffectsSettings::WaterReflections):
    // the frame traces Hi-Z, and only water writes a reflection material.
    {
        auto& effects = graphicsSnapshot.Value.Effects;
        const auto capabilities = settingsRuntime.Capabilities();
        mWaterOnlyReflections = effects.Reflections == Extension::ReflectionMode::Off && effects.WaterReflections &&
            Extension::UsesFullSceneLighting(effects.SurfaceLighting) &&
            capabilities.Has(Extension::GraphicsCapability::NriInterop) &&
            capabilities.Has(Extension::GraphicsCapability::ValidViewMetadata);
        if (mWaterOnlyReflections) {
            effects.Reflections = Extension::ReflectionMode::HiZ;
            effects.ReflectionMaterials.clear();
            // The water's reflectance weighs the trace; open water reaches far.
            effects.ReflectionStrength = 1.0F;
            effects.ReflectionMaxDistance = std::max(effects.ReflectionMaxDistance, 3000.0F);
        }
        // Optional image-quality experiments, disabled by default (no preset
        // change): TRIAEVUM_MXAO_DEPTH_NORMALS=1 selects MXAO's own normals
        // from depth (no reader of the face normal: the geometry guide is
        // neither requested nor written); TRIAEVUM_MXAO_SHADING_RATE=0|1|2
        // overrides the shading rate. TRIAEVUM_MXAO_CAMERA_REPROJECTION=1 is
        // read where the motion vectors are requested (below).
        static const char* const depthNormals = std::getenv("TRIAEVUM_MXAO_DEPTH_NORMALS");
        static const char* const shadingRate = std::getenv("TRIAEVUM_MXAO_SHADING_RATE");
        if (depthNormals != nullptr && depthNormals[0] == '1')
            effects.MxaoNormals = Extension::MxaoNormalSource::Depth;
        if (shadingRate != nullptr && shadingRate[0] >= '0' && shadingRate[0] <= '2')
            effects.MxaoShadingRate = static_cast<uint8_t>(shadingRate[0] - '0');
        // VR stereo: each frame is drawn twice (once per eye) and the passes keep one history,
        // which would blend the eyes: anti-aliasing is spatial (SMAA, or NIS, the spatial
        // upscaler), MXAO does not accumulate.
        if (Vr::StereoActive()) {
            effects.MxaoTemporal = false;
            auto& antiAliasing = graphicsSnapshot.Value.AntiAliasing;
            const bool spatialUpscaler = antiAliasing == Extension::AntiAliasingMode::Upscaler &&
                graphicsSnapshot.Value.Upscaler == Extension::UpscalerProvider::Nis;
            if (antiAliasing == Extension::AntiAliasingMode::Taa ||
                (antiAliasing == Extension::AntiAliasingMode::Upscaler && !spatialUpscaler))
                antiAliasing = Extension::AntiAliasingMode::Smaa1x;
        }
    }
#if defined(TRIAEVUM_RENDERER_DEVELOPER_TOOLS)
    Renderer3ds::PicaSurfaceDebug::Instance().BeginFrame();
#endif
    const auto& nextGraphicsSettings = graphicsSnapshot.Value;
    // A title lit by native fragment lights applies only the profile shape
    // its draws support; any other shape leaves the whole frame native.
    const auto nextEnvironment = Renderer3ds::PicaFragmentLitFrameEnvironment(
        graphicsSnapshot.Environment, NativePicaFragmentLightingOperand());
    if (mFrameEnvironment != nextEnvironment) {
      if (!Renderer3ds::ContinuousPicaEnvironmentChange(mFrameEnvironment, nextEnvironment)) {
        mTemporalAaPass.ResetHistory();
        mTaaOutputValid = false;
        // Never use a previous scene/sun's depth map for a new lighting direction.
        if (mFrameEnvironment.ContinuityEpoch != nextEnvironment.ContinuityEpoch ||
            mFrameEnvironment.ScopeIdentity != nextEnvironment.ScopeIdentity ||
            mFrameEnvironment.Enabled != nextEnvironment.Enabled ||
            mFrameEnvironment.KeyDirection != nextEnvironment.KeyDirection ||
            mFrameEnvironment.KeyAzimuthOffset != nextEnvironment.KeyAzimuthOffset ||
            mFrameEnvironment.KeyElevationOffset != nextEnvironment.KeyElevationOffset ||
            mFrameEnvironment.CasterFaces != nextEnvironment.CasterFaces ||
            mFrameEnvironment.Lights[0].DirectionTowardSource !=
                nextEnvironment.Lights[0].DirectionTowardSource)
            mNriDirectionalShadowPass.InvalidateHistory();
      }
        // Continuous profile motion uses VirtualShadowKeyframes' existing
        // page budget/dissolve, just like the moving native sun. Do not reset
        // its construction (or TAA history) for every interpolated sample.
        mFrameEnvironment = nextEnvironment;
    }
    if (mFrameGraphicsSettings.Effects.DirectionalShadows.Mode != nextGraphicsSettings.Effects.DirectionalShadows.Mode ||
        mFrameGraphicsSettings.Effects.PointShadows.Mode != nextGraphicsSettings.Effects.PointShadows.Mode ||
        mFrameGraphicsSettings.Effects.SurfaceLighting != nextGraphicsSettings.Effects.SurfaceLighting)
        mNriDirectionalShadowPass.InvalidateHistory();
    if (mFrameGraphicsSettingsRevision != 0 &&
        (mFrameGraphicsSettings.Grass.Quality != nextGraphicsSettings.Grass.Quality ||
         mFrameGraphicsSettings.Effects.Toon != nextGraphicsSettings.Effects.Toon ||
         mFrameGraphicsSettings.Effects.SurfaceLighting != nextGraphicsSettings.Effects.SurfaceLighting ||
         mFrameGraphicsSettings.Effects.ToonStyle.OutlineEnabled != nextGraphicsSettings.Effects.ToonStyle.OutlineEnabled ||
         mFrameGraphicsSettings.Effects.AmbientOcclusion != nextGraphicsSettings.Effects.AmbientOcclusion ||
         mFrameGraphicsSettings.Effects.Reflections != nextGraphicsSettings.Effects.Reflections)) {
        // Never blend the old enhanced/native presentation into the newly selected one.
        mTemporalAaPass.ResetHistory();
        mTaaOutputValid = false;
    }
    mFrameGraphicsSettings = std::move(graphicsSnapshot.Value);
    mFrameGraphicsSettingsRevision = graphicsSnapshot.Revision;
    const auto& graphicsSettings = mFrameGraphicsSettings;
    if (const float anisotropy = std::min(static_cast<float>(std::max<uint8_t>(graphicsSettings.Anisotropy, 1U)),
                                          mMaxSamplerAnisotropy);
        anisotropy != mTextureAnisotropy) {
        // Every texture sampler takes the new filtering; the replaced
        // samplers retire after the frames that may still use them.
        mTextureAnisotropy = anisotropy;
        for (auto& [key, texture] : mNativePicaTextures) {
            if (texture.Sampler != VK_NULL_HANDLE) RecreateSampler(texture);
        }
    }
    mPicaShaderPipelineCache.BeginFrame(
        mFrameGraphicsSettingsRevision);
    auto& azaharTexturePacks =
        ::Oot3d::Renderer::AzaharTexturePackRuntime::Instance();
    if (mAzaharConfiguredSettingsRevision !=
        mFrameGraphicsSettingsRevision) {
        azaharTexturePacks.Configure({
            .DumpTextures =
                graphicsSettings.TexturePacks.Azahar.DumpTextures,
            .LoadCustomTextures =
                graphicsSettings.TexturePacks.Azahar
                    .LoadCustomTextures,
            .LoadDirectory =
                graphicsSettings.TexturePacks.Azahar.LoadDirectory,
            .DumpDirectory =
                graphicsSettings.TexturePacks.Azahar.DumpDirectory,
        });
        mAzaharConfiguredSettingsRevision =
            mFrameGraphicsSettingsRevision;
    }
    mFrameAzaharTextureGeneration =
        azaharTexturePacks.Generation();
    // The pictures uploaded in earlier frames are on the GPU now: the pack
    // lets go of the decoded ones over its budget.
    azaharTexturePacks.TrimDecodedPictures();
    const auto materialRevision = azaharTexturePacks.MaterialRevision();
    if (mFrameMaterialRevision != materialRevision &&
        Extension::UsesPbrMaterials(graphicsSettings.Effects.SurfaceLighting)) {
        mTemporalAaPass.ResetHistory();
        mTaaOutputValid = false;
    }
    mFrameMaterialRevision = materialRevision;
    const char* taaEnvironment = std::getenv("OOT3D_GRAPHICS_TAA");
    const char* motionEnvironment = std::getenv("OOT3D_GRAPHICS_MOTION");
    const Extension::AntiAliasingFrameCapabilities aaCapabilities{
        mNativePicaDepthResolveMode != VK_RESOLVE_MODE_NONE,
        (mNativePicaSupportedSampleCounts & VK_SAMPLE_COUNT_2_BIT) != 0U,
        (mNativePicaSupportedSampleCounts & VK_SAMPLE_COUNT_4_BIT) != 0U,
        (mNativePicaSupportedSampleCounts & VK_SAMPLE_COUNT_8_BIT) != 0U,
        UpscalerProviderAvailable(graphicsSettings.Upscaler)};
    const auto aaPolicy = Extension::ResolveAntiAliasingFramePolicy(
        graphicsSettings, aaCapabilities,
        taaEnvironment != nullptr &&
            std::string_view(taaEnvironment) == "1",
        motionEnvironment != nullptr &&
            std::string_view(motionEnvironment) == "1");
    mNativeFidelityProfile =
        graphicsSettings.Preset == Extension::GraphicsPreset::Authentic;
    mTemporalJitterEnabled =
        !mNativeFidelityProfile && aaPolicy.TemporalJitter;
    mPresentationWorldSurface =
        !mNativeFidelityProfile && aaPolicy.PresentationWorldSurface;
    mSceneAntiAliasing = !mNativeFidelityProfile && aaPolicy.SceneAntiAliasing;
    mPresentationUpscaler = !mNativeFidelityProfile && aaPolicy.PresentationUpscaler &&
                            mNativeUiOverlayPass.Available();
    // The rendering snapshot already disables GI outside per-pixel lighting
    // and under native presentation.
    const bool globalIlluminationRequested =
        graphicsSettings.Effects.GlobalIllumination.Mode != Extension::GlobalIlluminationMode::Off &&
        !mNativeFidelityProfile;
    const bool screenSpaceGlobalIlluminationRequested =
        globalIlluminationRequested &&
        graphicsSettings.Effects.GlobalIllumination.Mode == Extension::GlobalIlluminationMode::ScreenSpace;
    // GI and temporal MXAO reproject their history with the scene's motion
    // vectors.
    const bool temporalAmbientOcclusionRequested =
        graphicsSettings.Effects.AmbientOcclusion == Extension::AmbientOcclusionMode::Mxao &&
        graphicsSettings.Effects.MxaoTemporal && !Extension::MxaoCameraReprojectionRequested();
    mTemporalMotionEnabled =
        !mNativeFidelityProfile &&
        (aaPolicy.TemporalMotion || globalIlluminationRequested || temporalAmbientOcclusionRequested);
    const Extension::PicaAttachmentFeatureRequests extensionRequests{
        graphicsSettings.Effects.DirectionalShadows.Mode ==
            Extension::DirectionalShadowMode::VirtualShadowMaps,
        graphicsSettings.Effects.AmbientOcclusion != Extension::AmbientOcclusionMode::Off,
        graphicsSettings.Effects.Toon != Extension::ToonMode::Off &&
            graphicsSettings.Effects.ToonStyle.OutlineEnabled,
        graphicsSettings.Effects.Reflections !=
            Extension::ReflectionMode::Off,
        mTemporalMotionEnabled,
        graphicsSettings.Grass.Quality != Extension::GrassQuality::Off,
        globalIlluminationRequested,
        graphicsSettings.Effects.PointShadows.Mode == Extension::PointShadowMode::CubeMaps,
        Extension::EffectsReadFaceNormal(graphicsSettings.Effects) ||
            (screenSpaceGlobalIlluminationRequested &&
             Extension::GlobalIlluminationReadsFaceNormal(graphicsSettings.Effects.GlobalIllumination)),
        screenSpaceGlobalIlluminationRequested,
        graphicsSettings.Effects.DirectionalShadows.Mode == Extension::DirectionalShadowMode::VirtualShadowMaps &&
            graphicsSettings.Effects.DirectionalShadows.ContactShadows.Enabled,
        mWaterOnlyReflections,
    };
    if (!mPicaExtensionRequests.has_value() ||
        *mPicaExtensionRequests != extensionRequests) {
        auto graph = Extension::BuildPicaExtensionGraph(extensionRequests);
        if (!graph.Valid()) {
            throw std::runtime_error(
                "PICA extension graph is invalid: " + graph.Error);
        }
        auto directionalShadowMapBarriers =
            Extension::BuildEffectPassBarrierPlan(
                graph,
                Extension::PicaExtensionPassName(
                    Extension::PicaExtensionPass::DirectionalShadowMap));
        auto directionalShadowSchedule =
            Extension::BuildPicaEffectPassSchedulePlan(
                graph,
                Extension::PicaExtensionPassName(
                    Extension::PicaExtensionPass::DirectionalShadowMap),
                Extension::EffectContractKind::AuxiliaryOutput);
        auto pointShadowMapBarriers = Extension::BuildEffectPassBarrierPlan(
            graph, Extension::PicaExtensionPassName(Extension::PicaExtensionPass::PointShadowMap));
        auto pointShadowSchedule = Extension::BuildPicaEffectPassSchedulePlan(
            graph, Extension::PicaExtensionPassName(Extension::PicaExtensionPass::PointShadowMap),
            Extension::EffectContractKind::AuxiliaryOutput);
        if (extensionRequests.PointShadows &&
            (!pointShadowMapBarriers.Valid() || !pointShadowSchedule.Valid() ||
             !Extension::PicaExtensionPassEnabled(graph, Extension::PicaExtensionPass::PointShadowLighting))) {
            throw std::runtime_error("PICA extension graph did not compile point shadow contracts");
        }
        auto interactiveGrassProvider =
            Extension::BuildEffectGeometryProviderPlan(
                graph,
                Extension::PicaExtensionPassName(
                    Extension::PicaExtensionPass::InteractiveGrass));
        if (extensionRequests.DirectionalShadows &&
            (!directionalShadowMapBarriers.Valid() ||
             !directionalShadowSchedule.Valid() ||
             !Extension::PicaExtensionPassEnabled(
                 graph,
                 Extension::PicaExtensionPass::DirectionalShadowLighting))) {
            throw std::runtime_error(
                "PICA extension graph did not compile directional shadow contracts");
        }
        if (extensionRequests.InteractiveGrass &&
            !interactiveGrassProvider.Valid()) {
            throw std::runtime_error(
                "PICA extension graph did not compile the interactive grass geometry-provider contract");
        }
        // Disabling the field (GI off) releases its world: re-enabling it
        // later must not trace geometry of a world seen before.
        if (Extension::PicaExtensionPassEnabled(mPicaExtensionGraph, Extension::PicaExtensionPass::SceneDistanceField) &&
            !Extension::PicaExtensionPassEnabled(graph, Extension::PicaExtensionPass::SceneDistanceField)) {
            mBrixelizerGiPass.ResetHistory();
            mBrixelizerScene.Reset();
        }
        mPicaExtensionRequests = extensionRequests;
        mPicaExtensionGraph = std::move(graph);
        mInteractiveGrassProviderPlan =
            std::move(interactiveGrassProvider);
        mDirectionalShadowMapBarrierPlan =
            std::move(directionalShadowMapBarriers);
        mDirectionalShadowSchedulePlan =
            std::move(directionalShadowSchedule);
        mPointShadowMapBarrierPlan = std::move(pointShadowMapBarriers);
        mPointShadowSchedulePlan = std::move(pointShadowSchedule);
    }
    mInteractiveGrassProviderExecution.Reset(
        mInteractiveGrassProviderPlan);
    auto frameAttachments = mPicaExtensionGraph.Attachments;
    // Dynamic rendering leaves the guides no effect requires unbound; the
    // instrumented render pass binds every base guide.
    if (!mPicaDynamicRenderingScope.Available() && !frameAttachments.NativeColorOnly())
        frameAttachments.AuxiliaryOutputs |= Extension::kAllPicaAuxiliaryOutputs;
    if (mFramePicaAttachmentRequirements != frameAttachments) {
        // Effect activation is not a native framebuffer invalidation. Retain
        // color/depth, transfer snapshots and cached framebuffer variants.
        for (auto& [key, target] : mNativePicaRenderTargets) {
            target.AuxiliaryNeedsClear = true;
        }
    }
    mFramePicaAttachmentRequirements = frameAttachments;
    if (mNativeFidelityProfile &&
        !mFramePicaAttachmentRequirements.NativeColorOnly()) {
        throw std::runtime_error(
            "Native Fidelity requested auxiliary PICA attachments");
    }
    mTemporalJitterPixels = mTemporalJitterEnabled
        ? Extension::TemporalJitterForFrame(
              mTemporalJitterSequence,
              aaPolicy.TemporalJitterPhases).PixelOffset
        : std::array<float, 2>{};
    if (!mTemporalMotionEnabled) {
        mPicaTemporalHistory.Reset();
    }
    if (!mTemporalJitterEnabled) {
        mTaaOutputValid = false;
        mTemporalAaPass.ResetHistory();
    }
    if (graphicsSettings.Effects.AmbientOcclusion == Extension::AmbientOcclusionMode::Off) {
        // The image may remain allocated for cheap re-enabling, but it must no
        // longer be eligible for scanout composition as soon as AO is Off.
        mAmbientOcclusionOutputValid = false;
    }
    const float requestedInternalResolutionScale =
        Extension::ResolveInternalResolutionScale(
            graphicsSettings, UpscalerProviderAvailable(graphicsSettings.Upscaler));
    mSpatialAaMode = aaPolicy.SpatialAaMode;
    if (mVsyncEnabled != graphicsSettings.VSync) {
        mVsyncEnabled = graphicsSettings.VSync;
        mSwapchainDirty = true;
    }
    markStart(0);
    WaitForFramePresent(mCurrentFrame);
    markStart(1);
    const VkSampleCountFlagBits requestedSampleCount =
        aaPolicy.MsaaSamples >= 8U ? VK_SAMPLE_COUNT_8_BIT
        : aaPolicy.MsaaSamples >= 4U ? VK_SAMPLE_COUNT_4_BIT
        : aaPolicy.MsaaSamples >= 2U ? VK_SAMPLE_COUNT_2_BIT
                                    : VK_SAMPLE_COUNT_1_BIT;
    if (requestedSampleCount != mNativePicaSampleCount) {
        ApplyNativePicaSampleCount(requestedSampleCount);
    }
#if defined(__ANDROID__)
    // A lost or absent Android surface (the Activity in the background) is a
    // pause: no frame until the surface and swapchain are rebuilt. Before the
    // suboptimal check below, which would query the surface.
    if (!EnsureAndroidSurface()) {
        return;
    }
#endif
    if (mPresentSwapchainDirty.exchange(false)) {
        mSwapchainDirty = true;
    }
    if (mSwapchainSuboptimal.exchange(false) && !mSwapchainDirty) {
        mSwapchainDirty = SwapchainSurfaceChanged();
    }
    const auto presentError = static_cast<VkResult>(mPresentError.exchange(VK_SUCCESS));
    if (presentError != VK_SUCCESS) {
#if defined(__ANDROID__)
        if (presentError == VK_ERROR_SURFACE_LOST_KHR) {
            NoteAndroidSurfaceLost("present");
            return;
        }
#endif
        CheckVk(presentError, "asynchronous vkQueuePresentKHR");
    }
    if (std::abs(requestedInternalResolutionScale -
                 mInternalResolutionScale) > 0.0005F) {
        ApplyInternalResolutionScale(requestedInternalResolutionScale);
    }
    // VR: the headset made (or took back) the images the canvas can be drawn straight into
    if (mVrCanvas && VrVulkan::DirectGeneration() != mVrDirectGeneration) mSwapchainDirty = true;
    // VR: the window is restored, and the canvas is made again with its mirror
    if (mVrMirrorWaits && !VrWindowMinimised()) mSwapchainDirty = true;
    if (mSwapchainDirty) {
        RecreateSwapchain();
        if (mSwapchainDirty) {
            return;
        }
    }
    PrewarmNativePicaPipelines();
    StartPicaPipelineWarm();
    markStart(2);

    CheckVk(vkWaitForFences(mDevice, 1, &mInFlightFences[mCurrentFrame], VK_TRUE,
                            std::numeric_limits<uint64_t>::max()),
            "vkWaitForFences");
    markStart(3);
    // A fence handle is reused for another submission below. Retire all image
    // references to its completed submission before resetting it; otherwise a
    // later acquisition can wait for unrelated work using the same handle.
    std::replace(mImagesInFlight.begin(), mImagesInFlight.end(),
                 mInFlightFences[mCurrentFrame], VkFence{VK_NULL_HANDLE});
    // Owned textures retired kRetireFrames frames ago are free of the GPU now
    mNriInterop.AdvanceFrame(mFrameCounter);
    mScanoutProbe.Consume(mCurrentFrame);
    ReleaseRetiredNativePicaGeometryBuffers(mCurrentFrame);
    ReleaseRetiredNativePicaDisplayImages(mCurrentFrame);
    RetireGpuTextureCopyProducers(mGpuCopySubmittedFrames[mCurrentFrame]);
    auto& frame = mFrameResources[mCurrentFrame];
    for (auto& image : frame.RetiredTextures) DestroyTexture(image);
    frame.RetiredTextures.clear();
    for (auto& buffer : frame.RetiredUniformBuffers) DestroyBuffer(buffer);
    frame.RetiredUniformBuffers.clear();
    for (auto& buffer : frame.RetiredVertexBuffers) DestroyBuffer(buffer);
    frame.RetiredVertexBuffers.clear();
    for (auto material = mNativePicaMaterials.begin(); material != mNativePicaMaterials.end();) {
        if (mFrameCounter <= material->second.LastUsedFrame + 240U) {
            ++material;
            continue;
        }
        RetireNativePicaMaterial(material->second.Active);
        RetireNativePicaMaterial(material->second.Pending);
        material = mNativePicaMaterials.erase(material);
    }
    // Retired into this slot, after its completed work was released: the
    // images are destroyed only once this frame's own submission completed.
    if (mNativePicaTexturesGeneration != mFrameAzaharTextureGeneration)
        RetireNativePicaTexturesOfOtherGenerations(mFrameAzaharTextureGeneration);
    ReleaseIdleNativePicaTextures();
    mCompletedNativePicaIds.insert(mCompletedNativePicaIds.end(),
                                   frame.NativePicaCompletionIds.begin(),
                                   frame.NativePicaCompletionIds.end());
    frame.NativePicaCompletionIds.clear();
    markStart(4);
    bool nriAcquire = false;
    VkResult acquire = VK_NOT_READY;
    if (mBenchmarkNoPresent || mVrCanvas) {
        // Private targets, one per frame in flight, guarded by the frame fence
        // (VR: the eye canvas; the window mirror acquires its own image).
        mCurrentImage = mCurrentFrame;
        acquire = VK_SUCCESS;
        if (mVrDirect) {
            // The headset image this frame's canvas is. None to be had (its session stopped, a slot
            // failed): back to the renderer's own canvas and the copies, from the next frame
            const int image = VrVulkan::DirectBegin();
            if (image < 0 || static_cast<size_t>(image) >= mSwapchainImages.size()) {
                mSwapchainDirty = true;
                return;
            }
            mCurrentImage = static_cast<uint32_t>(image);
        }
    }
    for (; !mBenchmarkNoPresent && !mVrCanvas;) {
        if (mNriSwapchain.Active()) {
            const auto result =
                mNriSwapchain.Acquire(mCurrentFrame, mCurrentImage);
            if (result ==
                Extension::NriSwapchainOperationResult::OutOfDate) {
                mSwapchainDirty = true;
                // Let the host pump window events before retrying acquisition.
                return;
            }
            if (result !=
                Extension::NriSwapchainOperationResult::Success) {
                if (result == Extension::NriSwapchainOperationResult::DeviceLost)
                    ReportDeviceLoss(VK_ERROR_DEVICE_LOST, "NRI AcquireNextTexture");
                throw std::runtime_error(
                    "NRI AcquireNextTexture failed: " +
                    mNriSwapchain.UnavailableReason());
            }
            nriAcquire = true;
            acquire = VK_SUCCESS;
            break;
        }
        {
            std::lock_guard swapchainLock(mSwapchainCallMutex);
            acquire = vkAcquireNextImageKHR(
                mDevice, mSwapchain, std::numeric_limits<uint64_t>::max(),
                mImageAvailableSemaphores[mCurrentFrame], VK_NULL_HANDLE,
                &mCurrentImage);
        }
        if (acquire == VK_NOT_READY || acquire == VK_TIMEOUT) {
            return;
        }
        if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
            mSwapchainDirty = true;
            return;
        }
#if defined(__ANDROID__)
        if (acquire == VK_ERROR_SURFACE_LOST_KHR) {
            NoteAndroidSurfaceLost("acquire");
            return;
        }
#endif
        break;
    }
    if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) {
        CheckVk(acquire, "vkAcquireNextImageKHR");
    }
    if (acquire == VK_SUBOPTIMAL_KHR) {
        mSwapchainSuboptimal.store(true);
    }

    markStart(5);
    // The presentation picture: the chosen aspect ratio's letterbox inside the
    // successfully acquired swapchain (the whole swapchain for Free). Native
    // PICA targets follow the picture, never the swapchain, so a change of
    // ratio rebuilds them like a resize does.
    // VR mode: the picture fills the (eye-shaped) window or canvas; the headset gets all of it.
    // With stereo the canvas holds both eyes side by side and the picture is one eye (the left
    // half; the right eye's scanout moves into the right half). The cinema (Vr::RenderCinema): a
    // 16:9 picture in the left eye's part, the cinema screen's.
    mPresentationPicture = Extension::ResolvePresentationPicture(
        mVrCanvas && Vr::StereoActive() ? mSwapchainExtent.width / 2U : mSwapchainExtent.width,
        mSwapchainExtent.height,
        Vr::Active() ? (Vr::RenderCinema() ? Extension::AspectRatioMode::Wide16x9 : Extension::AspectRatioMode::Free)
                     : graphicsSnapshot.Value.Aspect);
    // Diagnostics (TRIAEVUM_VR_BLACK_WATCH=1): a VR frame whose picture is not the whole eye
    if (static const bool watch = std::getenv("TRIAEVUM_VR_BLACK_WATCH") != nullptr; watch && mVrCanvas) {
        static uint32_t logged = 0U;
        const uint32_t eyeWidth = Vr::StereoActive() ? mSwapchainExtent.width / 2U : mSwapchainExtent.width;
        if ((mPresentationPicture.Width != eyeWidth || mPresentationPicture.Height != mSwapchainExtent.height) &&
            !Vr::GameCinema() && logged < 30U) {
            ++logged;
            std::fprintf(stderr,
                         "TRIAEVUM_VR black watch: frame %llu's picture %ux%u at %u,%u in the canvas %ux%u (active %d, "
                         "render cinema %d, game cinema %d, stereo %d)\n",
                         static_cast<unsigned long long>(mFrameCounter), mPresentationPicture.Width,
                         mPresentationPicture.Height, mPresentationPicture.X, mPresentationPicture.Y,
                         mSwapchainExtent.width, mSwapchainExtent.height, Vr::Active() ? 1 : 0,
                         Vr::RenderCinema() ? 1 : 0, Vr::GameCinema() ? 1 : 0, Vr::StereoActive() ? 1 : 0);
        }
    }
    // Validate targets against the picture of the successfully acquired
    // swapchain, not the requested window size or the previous swapchain.
    // Mode/present-only changes retain targets; saved display pixels bridge
    // presentation-only frames.
    const auto pictureExtent = NativePicaOutputExtent();
    const bool staleTargetExtent = std::any_of(
        mNativePicaRenderTargets.begin(), mNativePicaRenderTargets.end(),
        [&](const auto& entry) {
            const auto& [key, target] = entry;
            const auto expected = NativePicaTargetExtent(key);
            // Single-pass stereo's atlas: both eyes, twice the lines
            const uint32_t expectedHeight = expected.Height * (NativePicaStereoAtlasKey(key) ? 2U : 1U);
            return target.Width != expected.Width || target.Height != expectedHeight;
        });
    if (staleTargetExtent) {
        ResetNativePicaRenderTargets(true);
    }
    settingsRuntime.PublishDisplayMetrics({
        mSwapchainExtent.width, mSwapchainExtent.height, 0, 0,
        mInternalResolutionScale,
        !mWindowBackend->IsFullscreen() ? Extension::WindowMode::Windowed :
        mWindowBackend->IsWindowedFullscreen() ? Extension::WindowMode::Borderless :
                                               Extension::WindowMode::ExclusiveFullscreen,
        pictureExtent.Width, pictureExtent.Height});

    if (mImagesInFlight[mCurrentImage] != VK_NULL_HANDLE) {
        CheckVk(vkWaitForFences(mDevice, 1, &mImagesInFlight[mCurrentImage], VK_TRUE,
                                std::numeric_limits<uint64_t>::max()),
                "vkWaitForFences(image)");
    }
    mImagesInFlight[mCurrentImage] = mInFlightFences[mCurrentFrame];
    if (frame.VertexBytesUsed > mPeakFrameVertexBytes) mPeakFrameVertexBytes = frame.VertexBytesUsed;
    frame.VertexBytesUsed = 0;
    frame.UniformBytesUsed = 0;
    frame.SurfaceLightingUniformOffset.reset();
    frame.BalancedSurfaceUniforms.Reset();
    CheckVk(vkResetDescriptorPool(mDevice, frame.DescriptorPool, 0), "vkResetDescriptorPool");
    frame.TextureDescriptorSets.clear();
    CheckVk(vkResetFences(mDevice, 1, &mInFlightFences[mCurrentFrame]), "vkResetFences");
    CheckVk(vkResetCommandBuffer(mCommandBuffers[mCurrentFrame], 0), "vkResetCommandBuffer");

    mFrameAcquirePending = !mBenchmarkNoPresent && !mVrCanvas;
    mFrameExternalComputeSplit = false;
    mFrameExternalWaitSemaphore = VK_NULL_HANDLE;
    mFrameExternalWaitValue = 0U;

    VkCommandBufferBeginInfo beginInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    CheckVk(vkBeginCommandBuffer(mCommandBuffers[mCurrentFrame], &beginInfo), "vkBeginCommandBuffer");
    if (mNriInterop.Available() &&
        !mNriInterop.WrapFrameCommandBuffer(mCurrentFrame, mCommandBuffers[mCurrentFrame])) {
        SPDLOG_WARN("OOT3D Vulkan NRI could not wrap frame command buffer {}", mCurrentFrame);
    }
    mFrameActive = true;
    mVrHudPassActive = false;
    mVrCanvasClearPending = false;
    // VR: the HUD panel starts each frame transparent - each frame it is drawn in (VrHudWatch)
    if (mVrCanvas) VrHudBeginFrame();
    // A headset image as the canvas comes as a colour attachment: the renderer's passes take the canvas
    // from PRESENT_SRC and leave it there (its contents are this frame's to write)
    if (mVrDirect) {
        VkImageMemoryBarrier toCanvas{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        // An image whose last picture the eyes' scan-out may build on keeps its contents: it comes back in
        // the layout its last frame left it in
        const bool kept = mCurrentImage < mVrCanvasGrounds.size() && mVrCanvasGrounds[mCurrentImage].Valid;
        toCanvas.oldLayout = kept ? VrVulkan::DirectRestLayout() : VK_IMAGE_LAYOUT_UNDEFINED;
        toCanvas.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        toCanvas.srcQueueFamilyIndex = toCanvas.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toCanvas.image = mSwapchainImages[mCurrentImage];
        toCanvas.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        toCanvas.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                 VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(mCommandBuffers[mCurrentFrame], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &toCanvas);
    }
    PrepareRecordedDlssFeature();
    ++mFrameCounter;
    PassMap::BeginFrame(mFrameCounter);
    // Diagnostic (TRIAEVUM_GPU_MEMORY_TRACE=1, default off): the per-frame
    // resource populations that can hold device memory, every 5 frames.
    static const bool memoryTrace = [] {
        const char* value = std::getenv("TRIAEVUM_GPU_MEMORY_TRACE");
        return value != nullptr && value[0] == '1';
    }();
    if (memoryTrace && mFrameCounter % 5U == 0U) {
        size_t poolEntries = 0;
        uint64_t poolBytes = 0;
        {
            std::lock_guard lock(mGpuCopyImagePoolMutex);
            poolEntries = mGpuCopyImagePool.Entries();
            poolBytes = mGpuCopyImagePool.Bytes();
        }
        uint64_t surfaceBytes = 0;
        for (const auto& [identity, surface] : mGpuTextureCopySurfaces) surfaceBytes += surface.DestinationBytes;
        std::fprintf(stderr,
                     "TRIAEVUM_GPU_MEMORY_TRACE frame=%llu copy_surfaces=%zu copy_surface_bytes=%llu "
                     "handled_copies=%zu native_textures=%zu pool_entries=%zu pool_bytes=%llu\n",
                     static_cast<unsigned long long>(mFrameCounter), mGpuTextureCopySurfaces.size(),
                     static_cast<unsigned long long>(surfaceBytes), mHandledNativePicaTextureCopies.size(),
                     mNativePicaTextures.size(), poolEntries, static_cast<unsigned long long>(poolBytes));
    }
    mBreadcrumbs.SetFrame(mFrameCounter);
    mBreadcrumbs.Record(mCommandBuffers[mCurrentFrame], "frame_begin");
    Extension::BeginGrassStageFrame(mFrameCounter);
    mSurfaceCalibrationTrace.BeginFrame(mFrameCounter);
    mDrawCallCountThisFrame = 0;
    mRenderPassActive = false;
    mOverlayRenderPassActive = false;
    mNativePicaRenderPassActive = false;
    mActiveNativePicaRenderTarget = nullptr;
    mNativePicaPresentedThisFrame = false;
    mPicaSceneFrame.BeginFrame(mCurrentFrame, mFrameCounter);
    mPreparedShadowCasterFrame.BeginFrame(mCurrentFrame, mFrameCounter);
    mPreparedShadowCasters.clear();
    mPicaScenePublications.Reset();
    mDiagnostics.BeginFrame(mFrameCounter);
    mDiagnostics.RecordPicaShaderProfile(mNativeFidelityProfile);
    mDiagnostics.RecordPicaAttachmentContract(
        mFramePicaAttachmentRequirements.ColorAttachmentCount(),
        mFramePicaAttachmentRequirements.Key());
    const auto diagnosticCount = [](uint64_t value) {
        return static_cast<uint32_t>(std::min<uint64_t>(
            value, std::numeric_limits<uint32_t>::max()));
    };
    mDiagnostics.RecordPicaPipelinePrewarm(
        diagnosticCount(mNativePicaPipelines.size()),
        diagnosticCount(mPicaPipelineManifest.Entries().size()),
        mPicaPipelinePrewarmEnabled,
        diagnosticCount(mPicaPipelinePrewarmCreated),
        diagnosticCount(mPicaPipelinePrewarmReused),
        diagnosticCount(mPicaPipelinePrewarmSkipped));
    mDiagnostics.RecordEffectGraph(
        static_cast<uint32_t>(mPicaExtensionGraph.Passes.size()),
        static_cast<uint32_t>(
            mPicaExtensionGraph.ResourceLifetimes.size()),
        static_cast<uint32_t>(std::min<size_t>(
            mPicaExtensionGraph.DeclaredBindingCount(),
            std::numeric_limits<uint32_t>::max())),
        static_cast<uint32_t>(mPicaExtensionGraph.Barriers.size()));
    mDiagnostics.RecordRendererValidation(
        mValidationTelemetry.Snapshot());
    mDiagnostics.RecordNriSwapchainAcquire(
        nriAcquire,
        static_cast<uint32_t>(mSwapchainImages.size()),
        nriAcquire,
        nriAcquire);
    if (const auto timings = mGpuProfiler.BeginFrame(mCurrentFrame, mFrameCounter, mCommandBuffers[mCurrentFrame]);
        mFrameCounter > kFramesInFlight) {
        if (timings)
            mDiagnostics.SetGpuTimings(mFrameCounter - kFramesInFlight, *timings);
        if (Extension::GrassStageProfileEnabled()) {
            const auto measured = timings.value_or(Oot3dVulkanGpuTimings{});
            Extension::ReportGrassStageFrame(
                mFrameCounter - kFramesInFlight, measured.GrassMilliseconds.value_or(-1),
                measured.GrassCompactionMilliseconds.value_or(-1), measured.GrassBladesMilliseconds.value_or(-1),
                measured.GrassShadowsMilliseconds.value_or(-1), measured.GrassLightingMilliseconds.value_or(-1),
                measured.GrassCardsMilliseconds.value_or(-1));
        }
    }
    mViewport = { 0.0f, 0.0f, static_cast<float>(mSwapchainExtent.width),
                  static_cast<float>(mSwapchainExtent.height), 0.0f, 1.0f };
    mScissor = { { 0, 0 }, mSwapchainExtent };
    mViewportSet = true;
    mScissorSet = true;
    markStart(6);
    if (traceStart) {
        double total = 0;
        for (double ms : startTimes) total += ms;
        if (total >= 10.0) {
            std::fprintf(stderr, "TRIAEVUM_SLOW_FRAME_START frame=%llu settings_ms=%.3f present_wait_ms=%.3f transitions_ms=%.3f fence_ms=%.3f retire_ms=%.3f acquire_ms=%.3f finish_ms=%.3f\n",
                static_cast<unsigned long long>(mFrameCounter), startTimes[0], startTimes[1],
                startTimes[2], startTimes[3], startTimes[4], startTimes[5], startTimes[6]);
        }
    }
}

// VR's HUD panel, drawn only when its inputs change (VrHudWatch, gfx_vulkan.h).
namespace {
// Eight bytes at a time: ImGui's lists run to some hundred kilobytes with a menu open
uint64_t VrHudDigest(uint64_t digest, const void* data, size_t bytes) noexcept {
    const auto* at = static_cast<const uint8_t*>(data);
    while (bytes >= 8U) {
        uint64_t word = 0U;
        std::memcpy(&word, at, 8U);
        digest = (digest ^ word) * 0x9E3779B97F4A7C15ULL;
        digest ^= digest >> 29U;
        at += 8U, bytes -= 8U;
    }
    uint64_t tail = 0U;
    if (bytes != 0U) std::memcpy(&tail, at, bytes);
    digest = (digest ^ tail ^ (static_cast<uint64_t>(bytes) << 56U)) * 0x9E3779B97F4A7C15ULL;
    return digest ^ (digest >> 32U);
}
} // namespace

uint64_t GfxRenderingAPIVulkan::VrHudUploadDigest(const uint8_t* rgba, size_t bytes) noexcept {
    return VrHudDigest(0x243F6A8885A308D3ULL, rgba, bytes);
}

// ImGui's lists for the panel (the settings window, the menu): vertices, indices and each command's
// clip, texture and extent
void GfxRenderingAPIVulkan::VrHudReadImGui(const ImDrawData* drawData) noexcept {
    if (mVrHud.Mode == 0U || drawData == nullptr) return;
    const uint8_t source = VrHudWatch::ImGui;
    const float display[] = {drawData->DisplayPos.x, drawData->DisplayPos.y, drawData->DisplaySize.x, drawData->DisplaySize.y};
    VrHudRead(source, display, sizeof(display));
    for (int list = 0; list < drawData->CmdListsCount; ++list) {
        const ImDrawList* commands = drawData->CmdLists[list];
        VrHudRead(source, commands->VtxBuffer.Data, static_cast<size_t>(commands->VtxBuffer.Size) * sizeof(ImDrawVert));
        VrHudRead(source, commands->IdxBuffer.Data, static_cast<size_t>(commands->IdxBuffer.Size) * sizeof(ImDrawIdx));
        for (int index = 0; index < commands->CmdBuffer.Size; ++index) {
            const ImDrawCmd& command = commands->CmdBuffer[index];
            const float clip[] = {command.ClipRect.x, command.ClipRect.y, command.ClipRect.z, command.ClipRect.w};
            VrHudRead(source, clip, sizeof(clip));
            const uint64_t extent[] = {static_cast<uint64_t>(reinterpret_cast<uintptr_t>(command.GetTexID())),
                                       command.ElemCount,
                                       (static_cast<uint64_t>(command.VtxOffset) << 32U) | command.IdxOffset};
            VrHudRead(source, extent, sizeof(extent));
        }
    }
}

void GfxRenderingAPIVulkan::VrHudRead(uint8_t source, const void* data, size_t bytes) noexcept {
    auto& hud = mVrHud;
    if (hud.Mode == 0U || data == nullptr) return;
    hud.Parts[source] = VrHudDigest(hud.Parts[source], data, bytes);
}

bool GfxRenderingAPIVulkan::VrHudSkipsEye2() const noexcept {
    return mVrCanvas && mVrHud.Skip && Vr::RenderEye() == 2;
}

void GfxRenderingAPIVulkan::VrHudBeginFrame() {
    auto& hud = mVrHud;
    if (hud.Mode == 0xFFU) {
        const char* value = std::getenv("TRIAEVUM_VR_HUD_UNCHANGED");
        const std::string_view text(value != nullptr ? value : "");
        hud.Mode = text == "0" ? 0U : text == "watch" ? 2U : 1U;
    }
    hud.Virtual = false;
    hud.Parts = {};
    hud.Key = 0U;
    hud.KeyRead = false;
    hud.Dropped = 0U;
    const auto now = std::chrono::steady_clock::now();
    // Whether the panel is shown at all, and by what (the cinema has it only for its 3D picture or an
    // open menu), is an input too
    {
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        VkExtent2D extent{};
        const uint32_t shown = (VrVulkan::HudFramebuffer(&framebuffer, &extent, false) ? 1U : 0U) |
                               (VrVulkan::HudFramebuffer(&framebuffer, &extent, true) ? 2U : 0U) |
                               (Vr::RenderCinema() ? 4U : 0U);
        VrHudReadValue(VrHudWatch::Host, shown);
        VrHudReadValue(VrHudWatch::Host, extent);
    }
    // Left as it is when: the last picture's inputs are what the image was drawn from; the host's panels
    // and ImGui are not being worked (their inputs changed in the last picture with no new game frame: a
    // pointer over the pause panel, the item wheel turning - the next change is expected with the next
    // picture, and every one is drawn); and the image was drawn within the second.
    // A new game frame's UI is still drawn in its own picture: VrHudWakeForGameFrame.
    const bool worked = hud.LastOther != hud.BeforeLastOther && hud.LastKey == hud.BeforeLastKey;
    hud.Skip = hud.Mode == 1U && hud.DrawnValid && !hud.ForceNext && hud.LastOther == hud.DrawnOther &&
               hud.LastParts[VrHudWatch::Game] == hud.DrawnGame && !worked && now - hud.DrawnAt < std::chrono::seconds(1);
    hud.ForceNext = false;
    if (!hud.Skip) VrVulkan::HudBeginFrame(mCommandBuffers[mCurrentFrame]);
}

// The game's UI replay begins (the first call for eye 2 of the frame). The game changes its UI with its
// own frames - the heart in use beats, every frame of play - so a picture that replays a new game frame
// draws the panel, in that picture: the panel is cleared here, late, instead of at the frame's start.
// Nothing bound for the panel may have been left out before: then it is drawn in the next picture.
void GfxRenderingAPIVulkan::VrHudWakeForGameFrame() {
    auto& hud = mVrHud;
    if (hud.KeyRead || hud.Mode == 0U) return;
    hud.KeyRead = true;
    hud.Key = Vr::HudGameFrame();
    if (!hud.Skip || hud.Key == hud.DrawnKey) return;
    if (hud.Dropped != 0U) {
        hud.ForceNext = true;
        return;
    }
    EndNativePicaRenderPass();
    if (mRenderPassActive) {
        vkCmdEndRenderPass(mCommandBuffers[mCurrentFrame]);
        mRenderPassActive = false;
        mOverlayRenderPassActive = false;
        mVrHudPassActive = false;
    }
    VrVulkan::HudBeginFrame(mCommandBuffers[mCurrentFrame]);
    hud.Skip = false;
    hud.Virtual = false;
}

bool GfxRenderingAPIVulkan::VrHudSkipEye2() {
    if (!mVrCanvas || Vr::RenderEye() != 2) return false;
    VrHudWakeForGameFrame();
    return mVrHud.Skip;
}

void GfxRenderingAPIVulkan::VrHudEndFrame(bool copy) {
    auto& hud = mVrHud;
    const auto now = std::chrono::steady_clock::now();
    const uint64_t game = hud.Parts[VrHudWatch::Game];
    const uint64_t other = VrHudDigest(hud.Parts[VrHudWatch::Host], &hud.Parts[VrHudWatch::ImGui], sizeof(uint64_t));
    ++hud.Frames;
    for (size_t source = 0; source < hud.Parts.size(); ++source)
        if (hud.Parts[source] != hud.LastParts[source]) ++hud.Changed[source];
    if (hud.Skip) {
        ++hud.Left;
        if (other != hud.DrawnOther || game != hud.DrawnGame) ++hud.Late;   // Seen now, drawn in the next picture
    } else {
        if (hud.DrawnValid && other == hud.DrawnOther && game == hud.DrawnGame) ++hud.Refreshed;
        if (copy) (void)VrVulkan::RecordHudCopy(mCommandBuffers[mCurrentFrame]);
        hud.DrawnGame = game;
        hud.DrawnOther = other;
        hud.DrawnKey = hud.Key;
        hud.DrawnValid = true;
        hud.DrawnAt = now;
    }
    hud.LastParts = hud.Parts;
    hud.BeforeLastOther = hud.LastOther;
    hud.LastOther = other;
    hud.BeforeLastKey = hud.LastKey;
    hud.LastKey = hud.Key;
    hud.Virtual = false;
    if (hud.Mode != 0U && now - hud.ToldAt >= std::chrono::seconds(10)) {
        if (hud.ToldAt != std::chrono::steady_clock::time_point{} && hud.Frames != 0U)
            std::fprintf(stderr,
                         "TRIAEVUM_VR HUD panel: %u pictures in 10 s - drawn in %u (%u of them with nothing new), left as "
                         "it was in %u; its inputs changed in %u (the game's UI), %u (the host's panels), %u (ImGui); %u "
                         "changes drawn a picture late%s\n",
                         hud.Frames, hud.Frames - hud.Left, hud.Refreshed, hud.Left, hud.Changed[VrHudWatch::Game],
                         hud.Changed[VrHudWatch::Host], hud.Changed[VrHudWatch::ImGui], hud.Late,
                         hud.Mode == 2U ? " (watching only: every picture drawn)" : "");
        hud.ToldAt = now;
        hud.Frames = hud.Left = hud.Refreshed = hud.Late = 0U;
        hud.Changed = {};
    }
}

// A draw of the game's UI replay (eye 2): what decides its pixels - the program and state it is drawn
// with, its uniforms, vertices and indices, and its textures by their content.
bool GfxRenderingAPIVulkan::VrHudReadPicaDraw(const GfxNativePicaDrawView& draw) noexcept {
    auto& hud = mVrHud;
    if (hud.Mode == 0U) return false;
    const uint8_t source = VrHudWatch::Game;
    // TRIAEVUM_VR_HUD_TRACE=<frame>: each draw's inputs by kind, for four frames from it and four 90 later - which
    // of them differs between frames that look the same
    static const uint64_t traceAt = [] { const char* value = std::getenv("TRIAEVUM_VR_HUD_TRACE"); return value != nullptr ? std::strtoull(value, nullptr, 10) : 0ULL; }();
    const bool trace = traceAt != 0U;
    if (trace && ((mFrameCounter >= traceAt && mFrameCounter < traceAt + 4U) || (mFrameCounter >= traceAt + 90U && mFrameCounter < traceAt + 94U))) {
        const auto digest = [](const void* data, size_t bytes) { return VrHudDigest(1U, data, bytes); };
        uint64_t vertices = 1U, textures = 1U;
        for (const auto& binding : draw.VertexBindings) vertices = VrHudDigest(vertices, binding.Bytes.data(), binding.Bytes.size());
        for (const auto& texture : draw.Textures) {
            textures = VrHudDigest(textures, &texture.NativeContentHash, sizeof(uint64_t));
            const uint32_t shape[] = {texture.Width, texture.Height, texture.NativeFormat, texture.PhysicalAddress,
                                      texture.NativeContentHashAvailable ? 1U : 0U,
                                      static_cast<uint32_t>(texture.CopyReferences.size())};
            textures = VrHudDigest(textures, shape, sizeof(shape));
        }
        std::fprintf(stderr,
                     "TRIAEVUM_VR_HUD_TRACE frame %llu game pc=%08X pipeline=%016llx dyn=%016llx reg=%016llx vu=%016llx(%zu) "
                     "fu=%016llx(%zu) vtx=%016llx idx=%016llx tex=%016llx vp=%.2f,%.2f,%.2f,%.2f n=%u\n",
                     static_cast<unsigned long long>(mFrameCounter), draw.Composition.SourcePc,
                     static_cast<unsigned long long>(draw.CanonicalPipelineId),
                     static_cast<unsigned long long>(draw.CanonicalDynamicStateId),
                     static_cast<unsigned long long>(draw.CanonicalFullRegisterStateId),
                     static_cast<unsigned long long>(digest(draw.VertexUniformBytes.data(), draw.VertexUniformBytes.size())),
                     draw.VertexUniformBytes.size(),
                     static_cast<unsigned long long>(digest(draw.FragmentUniformBytes.data(), draw.FragmentUniformBytes.size())),
                     draw.FragmentUniformBytes.size(), static_cast<unsigned long long>(vertices),
                     static_cast<unsigned long long>(digest(draw.IndexBytes.data(), draw.IndexBytes.size())),
                     static_cast<unsigned long long>(textures), draw.ViewportX, draw.ViewportY, draw.ViewportWidth,
                     draw.ViewportHeight, draw.VertexCount);
    }
    const uint64_t ids[] = {draw.CanonicalPipelineId, draw.CanonicalDynamicStateId, draw.CanonicalFullRegisterStateId,
                            draw.VertexShaderKey, draw.FragmentShaderKey};
    VrHudRead(source, ids, sizeof(ids));
    VrHudRead(source, draw.VertexUniformBytes.data(), draw.VertexUniformBytes.size());
    VrHudRead(source, draw.FragmentUniformBytes.data(), draw.FragmentUniformBytes.size());
    for (const auto& binding : draw.VertexBindings) VrHudRead(source, binding.Bytes.data(), binding.Bytes.size());
    VrHudRead(source, draw.IndexBytes.data(), draw.IndexBytes.size());
    const float floats[] = {draw.ViewportX, draw.ViewportY, draw.ViewportWidth, draw.ViewportHeight, draw.UiFrameExtensionY,
                            draw.DepthRange, draw.NearPlane, draw.Blend.ConstantColor[0], draw.Blend.ConstantColor[1],
                            draw.Blend.ConstantColor[2], draw.Blend.ConstantColor[3]};
    VrHudRead(source, floats, sizeof(floats));
    const uint32_t words[] = {draw.VertexCount, static_cast<uint32_t>(draw.BaseVertex), draw.FramebufferWidth,
                              draw.FramebufferHeight, draw.ScissorX1, draw.ScissorY1, draw.ScissorX2, draw.ScissorY2,
                              draw.ScissorMode, draw.ColorWriteMask, draw.AlphaReference,
                              static_cast<uint32_t>(draw.AlphaCompare), static_cast<uint32_t>(draw.DepthCompare),
                              static_cast<uint32_t>(draw.Topology), static_cast<uint32_t>(draw.CullMode),
                              static_cast<uint32_t>(draw.LogicOperation), static_cast<uint32_t>(draw.Blend.EquationRgb),
                              static_cast<uint32_t>(draw.Blend.EquationAlpha), static_cast<uint32_t>(draw.Blend.SourceRgb),
                              static_cast<uint32_t>(draw.Blend.DestRgb), static_cast<uint32_t>(draw.Blend.SourceAlpha),
                              static_cast<uint32_t>(draw.Blend.DestAlpha),
                              (draw.Indexed ? 1U : 0U) | (draw.IndicesAre16Bit ? 2U : 0U) | (draw.AlphaTestEnabled ? 4U : 0U) |
                                  (draw.DepthTestEnabled ? 8U : 0U) | (draw.DepthWriteEnabled ? 16U : 0U) |
                                  (draw.Blend.Enabled ? 32U : 0U) | (draw.FramebufferFlipped ? 64U : 0U) |
                                  (draw.WBuffering ? 128U : 0U) | (draw.Stencil.Enabled ? 256U : 0U)};
    VrHudRead(source, words, sizeof(words));
    for (const auto& texture : draw.Textures) {
        const uint32_t shape[] = {texture.Slot, texture.Width, texture.Height, texture.NativeFormat, texture.NativeType,
                                  texture.NativeWrapS, texture.NativeWrapT, static_cast<uint32_t>(texture.LodBiasRaw),
                                  (texture.MinLinear ? 1U : 0U) | (texture.MagLinear ? 2U : 0U) | (texture.MipLinear ? 4U : 0U),
                                  texture.MinMipLevel, texture.MaxMipLevel};
        VrHudRead(source, shape, sizeof(shape));
        if (texture.NativeContentHashAvailable) VrHudReadValue(source, texture.NativeContentHash);
        else VrHudRead(source, texture.NativeBytes.data(), texture.NativeBytes.size());
        // A GPU copy sampled: its producer - a new copy is new content
        for (const auto& reference : texture.CopyReferences) {
            const uint64_t producer[] = {reference.CompletionId, reference.AfterDrawSubmissionId,
                                         (static_cast<uint64_t>(reference.PhysicalAddress) << 32U) | reference.ByteCount};
            VrHudRead(source, producer, sizeof(producer));
        }
    }
    return hud.Skip;
}

// The host UI's triangles (the wrist panel, the item wheel, the pause panel: the Fast3D draws of the
// overlay's pass while it is the panel's): the program, the state the draw is recorded with, the
// vertices and the textures by what was uploaded to them.
bool GfxRenderingAPIVulkan::VrHudReadHostDraw(const float* vertices, size_t floats, size_t triangles) noexcept {
    auto& hud = mVrHud;
    if (hud.Mode == 0U || !mVrCanvas) return false;
    const bool onPanel = hud.Skip ? hud.Virtual : (mVrHudPassActive && mOverlayRenderPassActive && mRenderPassActive);
    if (!onPanel) return false;
    const uint8_t source = VrHudWatch::Host;
    static const uint64_t traceAt = [] { const char* value = std::getenv("TRIAEVUM_VR_HUD_TRACE"); return value != nullptr ? std::strtoull(value, nullptr, 10) : 0ULL; }();
    const bool trace = traceAt != 0U;
    if (trace && ((mFrameCounter >= traceAt && mFrameCounter < traceAt + 4U) || (mFrameCounter >= traceAt + 90U && mFrameCounter < traceAt + 94U))) {
        uint64_t textures = 1U;
        for (size_t unit = 0; unit < 3U; ++unit) {
            const auto found = mTextures.find(mSelectedTextures[unit]);
            const uint64_t texture = found != mTextures.end() ? found->second.UploadDigest : 0U;
            textures = VrHudDigest(textures, &texture, sizeof(texture));
        }
        std::fprintf(stderr,
                     "TRIAEVUM_VR_HUD_TRACE frame %llu host shader=%016llx/%016llx vtx=%016llx(%zu floats, %zu tris) "
                     "mvp=%016llx tex=%016llx vp=%.1f,%.1f,%.1f,%.1f sc=%d,%d,%u,%u first=%.2f,%.2f,%.2f,%.2f\n",
                     static_cast<unsigned long long>(mFrameCounter),
                     static_cast<unsigned long long>(mCurrentShader != nullptr ? mCurrentShader->ShaderId0 : 0U),
                     static_cast<unsigned long long>(mCurrentShader != nullptr ? mCurrentShader->ShaderId1 : 0U),
                     static_cast<unsigned long long>(VrHudDigest(1U, vertices, floats * sizeof(float))), floats, triangles,
                     static_cast<unsigned long long>(VrHudDigest(1U, mTransformPushConstants.ModelViewProjection.data(),
                                                                 16U * sizeof(float))),
                     static_cast<unsigned long long>(textures), mViewport.x, mViewport.y, mViewport.width, mViewport.height,
                     mScissor.offset.x, mScissor.offset.y, mScissor.extent.width, mScissor.extent.height,
                     floats > 0 ? vertices[0] : 0.0F, floats > 1 ? vertices[1] : 0.0F, floats > 2 ? vertices[2] : 0.0F,
                     floats > 3 ? vertices[3] : 0.0F);
    }
    if (mCurrentShader != nullptr) {
        const uint64_t program[] = {mCurrentShader->ShaderId0, mCurrentShader->ShaderId1};
        VrHudRead(source, program, sizeof(program));
        for (size_t unit = 0; unit < 3U; ++unit) {
            const bool used = unit < 2U ? mCurrentShader->UsedTextures[unit] : mCurrentShader->UsesTexture2;
            const auto found = used ? mTextures.find(mSelectedTextures[unit]) : mTextures.end();
            const uint64_t texture[] = {found != mTextures.end() ? found->second.UploadDigest : 0U,
                                        found != mTextures.end()
                                            ? (static_cast<uint64_t>(found->second.Width) << 32U) | found->second.Height
                                            : 0U};
            VrHudRead(source, texture, sizeof(texture));
        }
    }
    VrHudRead(source, vertices, floats * sizeof(float));
    VrHudReadValue(source, static_cast<uint64_t>(triangles));
    VrHudRead(source, mTransformPushConstants.ModelViewProjection.data(),
              mTransformPushConstants.ModelViewProjection.size() * sizeof(float));
    const float floatState[] = {mViewport.x, mViewport.y, mViewport.width, mViewport.height, mBlendState.ConstantColor[0],
                                mBlendState.ConstantColor[1], mBlendState.ConstantColor[2], mBlendState.ConstantColor[3],
                                mDrawUniforms.PrimDepth};
    VrHudRead(source, floatState, sizeof(floatState));
    const int32_t state[] = {mScissor.offset.x, mScissor.offset.y, static_cast<int32_t>(mScissor.extent.width),
                             static_cast<int32_t>(mScissor.extent.height), mBlendState.Enabled ? 1 : 0,
                             static_cast<int32_t>(mBlendState.EquationRgb), static_cast<int32_t>(mBlendState.EquationAlpha),
                             static_cast<int32_t>(mBlendState.SourceRgb), static_cast<int32_t>(mBlendState.DestRgb),
                             static_cast<int32_t>(mBlendState.SourceAlpha), static_cast<int32_t>(mBlendState.DestAlpha),
                             static_cast<int32_t>(mCullMode), mDrawUniforms.AlphaTestEnabled, mDrawUniforms.AlphaTestFunction,
                             mDrawUniforms.AlphaTestReference, mDrawUniforms.FogFlip};
    VrHudRead(source, state, sizeof(state));
    if (hud.Skip) ++hud.Dropped;
    return hud.Skip;
}

void GfxRenderingAPIVulkan::EndFrame() {
    Renderer3ds::SlowStepScope slowStep("end_frame");
    if (!mFrameActive) {
        return;
    }
    StoreDlssFeatureRecord();
    if (mOot3dShadow2dPassActive) {
        EndOot3dShadow2dDepthEncodePass();
    }
    EndNativePicaRenderPass();
    if (!mNativePicaPresentedThisFrame &&
        mLastPresentedNativePicaDisplayTransfer.has_value()) {
        std::string error;
        GfxNativePicaDisplayTransferView transfer =
            *mLastPresentedNativePicaDisplayTransfer;
        transfer.Present = true;
        // VR, single-pass stereo: the last display is the atlas's - both eyes side by side - and is
        // scanned out over both halves of the canvas, as the eyes' pass did. Outside the pass, with
        // no eye set, it would be fitted into the left eye's half as one picture: both eyes in a small
        // 16:9 box, the right eye black.
        const int eye = Vr::RenderEye();
        const bool atlas = mVrCanvas && Vr::StereoActive() &&
                           transfer.RenderTargetNamespace == Vr::kStereoAtlasRenderTargetNamespace;
        if (atlas) Vr::SetRenderEye(Vr::kRenderBothEyes);
        const bool presented = SubmitPicaDisplayTransfer(transfer, &error);
        if (atlas) Vr::SetRenderEye(eye);
        if (!presented) {
            throw std::runtime_error(
                "persistent native PICA scanout failed: " + error);
        }
    }
    // VR: a frame that nothing cleared or scanned out into the canvas clears it now
    VrCanvasClearIfPending();
    if (!mNativePicaPresentedThisFrame) {
        BeginRenderPassIfNeeded();
    }
    if (mRenderPassActive) {
        vkCmdEndRenderPass(mCommandBuffers[mCurrentFrame]);
        mRenderPassActive = false;
        mOverlayRenderPassActive = false;
    }
    const auto sceneFrameStats = mPicaSceneFrame.Stats();
    if (sceneFrameStats.DrawCount != 0U) ++mTemporalJitterSequence;
    mScanoutProbe.Record(mCommandBuffers[mCurrentFrame], mSwapchainImages[mCurrentImage],
                         mSwapchainFormat, mSwapchainExtent, mCurrentFrame, mCurrentImage,
                         mFrameCounter, mNativePicaPresentedThisFrame);
    mDiagnostics.RecordPicaSceneFrame(sceneFrameStats);
    // VR mode: the presented picture goes to the headset too (its submission signals the copy),
    // and the 3DS lower screen's latest display image to the wrist panel.
    VrVulkan::DebugDump();
    RestoreVrAliasedAtlas();   // The eyes' atlas back for the next picture's drawing
    mGpuProfiler.Mark(mCurrentFrame, "frame_end_passes_done", mCommandBuffers[mCurrentFrame]);
    {
        uint64_t lowerNamespace = 0U;
        uint32_t lowerAddress = 0U;
        if (Vr::Active() && Vr::LowerScreen(&lowerNamespace, &lowerAddress)) {
            const NativePicaDisplayImage* lower = nullptr;
            for (const auto& [key, image] : mNativePicaDisplayImages) {
                if (key.second != lowerAddress || !image.Initialized || image.Image == VK_NULL_HANDLE) continue;
                lower = &image;
                if (key.first == lowerNamespace) break;
            }
            if (lower != nullptr)
                VrVulkan::RecordLowerScreenCopy(mCommandBuffers[mCurrentFrame], lower->Image, VK_FORMAT_R8G8B8A8_UNORM,
                                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, {lower->Width, lower->Height});
        }
    }
    if (mVrCanvas) {
        mGpuProfiler.Mark(mCurrentFrame, "headset_copy", mCommandBuffers[mCurrentFrame]);
        // The whole eye canvas (both eyes when stereo); the cinema's picture is its 16:9 part
        const VkRect2D cinemaPicture{
            {static_cast<int32_t>(mPresentationPicture.X), static_cast<int32_t>(mPresentationPicture.Y)},
            {mPresentationPicture.Width, mPresentationPicture.Height}};
        // SpaceWarp's motion vectors and depth for the picture (gfx_vulkan_vr_motion.cpp), handed over with it
        VkImage motionColor = VK_NULL_HANDLE, motionDepth = VK_NULL_HANDLE;
        VrEyeCullFrameEnd(mCommandBuffers[mCurrentFrame]);   // (TRIAEVUM_VR_EYE_CULL's counts and check queries)
        const bool motion = VrMotionDraw(mCommandBuffers[mCurrentFrame], &motionColor, &motionDepth);
        // Drawn straight into a headset image: nothing to copy - the image is left as the headset takes it
        if (mVrDirect) {
            VrVulkan::DirectRecordEnd(mCommandBuffers[mCurrentFrame], mSwapchainImages[mCurrentImage], mSwapchainFormat,
                                      mSwapchainExtent,
                                      Vr::RenderCinema() && mPresentationPicture.Valid() ? &cinemaPicture : nullptr);
            if (motion && !Vr::RenderCinema()) VrVulkan::NoteMotion(mCommandBuffers[mCurrentFrame], motionColor, motionDepth);
        }
        else
            VrVulkan::RecordFrameCopy(mCommandBuffers[mCurrentFrame], mSwapchainImages[mCurrentImage], mSwapchainFormat,
                                      VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, {0, 0}, mSwapchainExtent,
                                      Vr::RenderCinema() && mPresentationPicture.Valid() ? &cinemaPicture : nullptr);
        // and the HUD panel (when it was drawn: VrHudWatch)
        mGpuProfiler.Mark(mCurrentFrame, "hud_copy", mCommandBuffers[mCurrentFrame]);
        VrHudEndFrame(true);
    } else if (!mBenchmarkNoPresent && mPresentationPicture.Valid() &&
        mPresentationPicture.X + mPresentationPicture.Width <= mSwapchainExtent.width &&
        mPresentationPicture.Y + mPresentationPicture.Height <= mSwapchainExtent.height) {
        VrVulkan::RecordFrameCopy(
            mCommandBuffers[mCurrentFrame], mSwapchainImages[mCurrentImage], mSwapchainFormat,
            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            {static_cast<int32_t>(mPresentationPicture.X), static_cast<int32_t>(mPresentationPicture.Y)},
            {mPresentationPicture.Width, mPresentationPicture.Height});
    }
    mGpuProfiler.EndFrame(mCurrentFrame, mCommandBuffers[mCurrentFrame]);
    mBreadcrumbs.Record(mCommandBuffers[mCurrentFrame], "frame_end");
    CheckVk(vkEndCommandBuffer(mCommandBuffers[mCurrentFrame]), "vkEndCommandBuffer");

    SubmitFrameCommandBuffer(mCommandBuffers[mCurrentFrame],
                             mInFlightFences[mCurrentFrame],
                             mRenderFinishedSemaphores[mCurrentImage]);
    mGpuCopySubmittedFrames[mCurrentFrame] = mFrameCounter;
        {
            // The renderer's own pipeline cache kept on the disk while playing: eight seconds after the
            // last pipeline the driver had to compile (StoreNativePipelineCache; one served from the cache
            // adds nothing to it), on a thread of its own
            static uint64_t made = 0U, stored = 0U;
            static auto changed = std::chrono::steady_clock::now();
            const auto nowTime = std::chrono::steady_clock::now();
            // (SpaceWarp's motion pipelines too: made on a thread of their own, gfx_vulkan_vr_motion.cpp)
            const uint64_t compiles = mNativePicaVulkanPipelineCompiles + mVrMotionCompiled.load();
            if (compiles != made) made = compiles, changed = nowTime;
            // With it the recipes learned since: what play made that no list had - a headset's game is killed,
            // not quit, so they too are written while playing
            static uint64_t learned = 0U, learnedStored = 0U;
            if (mPicaLearnedRecipesNew != learned) learned = mPicaLearnedRecipesNew, changed = nowTime;
            const bool cacheDue = made != stored, learnedDue = mPicaLearnRecipes && learned != learnedStored;
            if ((cacheDue || learnedDue) && nowTime - changed > std::chrono::seconds(8) &&
                StoreNativePipelineCacheInBackground(
                    cacheDue, learnedDue ? TakePicaLearnedRecipesToStore()
                                         : std::vector<Extension::PicaGraphicsPipelineManifestEntry>{})) {
                if (cacheDue)
                    SPDLOG_WARN("OOT3D Vulkan pipeline cache written while playing ({} pipelines compiled, {} made so far)",
                                made, mNativePicaVulkanPipelineCreations);
                if (learnedDue)
                    SPDLOG_WARN("Pipeline recipes learned: {} kept for the next start ({} of this session's {} kinds of "
                                "pipeline were in no recipe)", mPicaLearnedRecipes.size(), mPicaPipelinesNotListed,
                                mPicaPipelinesListed + mPicaPipelinesNotListed);
                stored = made, learnedStored = learned;
            }
            // What the compiled shaders' disk cache did, when it changes: slow shaders compiled anew or read back
            static uint64_t requestsTold = 0U;
            static auto told = nowTime;
            const auto& cache = mCompiledShaderCache.Stats();
            if (cache.Requests != requestsTold && nowTime - told > std::chrono::seconds(30)) {
                requestsTold = cache.Requests, told = nowTime;
                SPDLOG_WARN("Compiled shader cache: {} asked, {} read from the disk, {} compiled, {} rejected, {} written, {} not "
                            "written; on: {}", cache.Requests, cache.Hits, cache.Compilations, cache.Rejected, cache.Writes,
                            cache.WriteFailures, mCompiledShaderCache.Enabled() ? "yes" : "no");
            }
        }
        {
            // What a hitch in play is made of: a frame whose new pipelines took long says so
            static uint64_t createdBefore = 0U, nanosecondsBefore = 0U, compiled = 0U;
            const auto statistics = mNriPicaPipelineBridge.PipelineStatistics();
            const uint64_t made = statistics.Created - createdBefore;
            const uint64_t nanoseconds = statistics.CreationNanoseconds - nanosecondsBefore;
            // Not those the thread that makes pipelines ahead of play made meanwhile: nothing waited for them
            if (nanoseconds > 15000000ULL && !mPicaPipelineWarmRunning.load())
                SPDLOG_WARN("Slow pipelines (NRI): {} made in {:.0f} ms this frame", made, static_cast<double>(nanoseconds) / 1.0e6);
            createdBefore = statistics.Created, nanosecondsBefore = statistics.CreationNanoseconds;
            // The NRI pipelines' cache is flushed for those the driver had to compile only (over 4 ms each on
            // this frame's average): otherwise the whole file - 53 MB on the Quest - is written again after nearly
            // every new pipeline, most of them served from the cache itself
            if (made != 0U && nanoseconds > made * 4000000ULL) compiled += made;
            if (mNriPipelineCacheFlusher.Running()) mNriPipelineCacheFlusher.Notice(compiled);
        }
    mFrameActive = false;
    mFrameSubmitted = true;
}

void GfxRenderingAPIVulkan::FinishRender() {
    Renderer3ds::SlowStepScope slowStep("finish_render");
    if (!mFrameSubmitted) {
        return;
    }
    bool nriPresented = false;
    if (mBenchmarkNoPresent) {
        // Throughput benchmark: the frame is complete once submitted.
    } else if (mVrCanvas) {
        // VR: the window shows the left eye of the canvas
        const VkExtent2D eye{Vr::StereoActive() ? mSwapchainExtent.width / 2U : mSwapchainExtent.width,
                             mSwapchainExtent.height};
        if (!VrVulkan::MirrorPresent(mSwapchainImages[mCurrentImage], eye, mGraphicsQueue, mPresentQueue,
                                     mVrDirect ? VrVulkan::DirectRestLayout() : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR))
            mSwapchainDirty = true;
        // A headset image as the canvas: the headset's from here, once the window has read it
        if (mVrDirect) VrVulkan::DirectSubmitted();
    } else if (mNriSwapchain.Active()) {
        const auto result = mNriSwapchain.Present(mCurrentImage);
        if (result == Extension::NriSwapchainOperationResult::OutOfDate) {
            mSwapchainDirty = true;
        } else if (result !=
                   Extension::NriSwapchainOperationResult::Success) {
            if (result == Extension::NriSwapchainOperationResult::DeviceLost)
                ReportDeviceLoss(VK_ERROR_DEVICE_LOST, "NRI QueuePresent");
            throw std::runtime_error(
                "NRI QueuePresent failed: " +
                mNriSwapchain.UnavailableReason());
        } else {
            nriPresented = true;
        }
    } else if (mAsyncPresentSupported) {
        PresentRequest request;
        request.Swapchain = mSwapchain;
        request.WaitSemaphore = mRenderFinishedSemaphores[mCurrentImage];
        request.ImageIndex = mCurrentImage;
        request.FrameIndex = mCurrentFrame;
        {
            std::lock_guard lock(mPresentMutex);
            request.Serial = mNextPresentSerial++;
            mFramePresentSerials[mCurrentFrame] = request.Serial;
            mPresentRequests.push_back(request);
        }
        mPresentRequestCondition.notify_one();
    } else {
        VkPresentInfoKHR presentInfo{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
        presentInfo.waitSemaphoreCount = 1;
        presentInfo.pWaitSemaphores = &mRenderFinishedSemaphores[mCurrentImage];
        presentInfo.swapchainCount = 1;
        presentInfo.pSwapchains = &mSwapchain;
        presentInfo.pImageIndices = &mCurrentImage;
        VkResult present;
        {
            std::lock_guard swapchainLock(mSwapchainCallMutex);
            present = vkQueuePresentKHR(mPresentQueue, &presentInfo);
        }
        if (present == VK_ERROR_OUT_OF_DATE_KHR) {
            mSwapchainDirty = true;
        } else if (present == VK_SUBOPTIMAL_KHR) {
            mSwapchainSuboptimal.store(true);
#if defined(__ANDROID__)
        } else if (present == VK_ERROR_SURFACE_LOST_KHR) {
            NoteAndroidSurfaceLost("present");
#endif
        } else if (present != VK_SUCCESS) {
            CheckVk(present, "vkQueuePresentKHR");
        }
    }
    {
        // The startup report's last renderer step: the first frame was queued.
        static std::atomic<bool> firstPresentReported{false};
        if (!firstPresentReported.exchange(true, std::memory_order_relaxed))
            StartupCheckpointf("first_frame_presented %ux%u", mSwapchainExtent.width, mSwapchainExtent.height);
    }
    mDiagnostics.RecordNriSwapchainPresent(nriPresented);
    mDiagnostics.RecordEffectGeometryProvider(
        mInteractiveGrassProviderExecution.Summary());
    mDiagnostics.RecordRendererValidation(
        mValidationTelemetry.Snapshot());
    mDiagnostics.EndFrame();
    FinishSurfaceCalibrationTrace();
    mFrameSubmitted = false;
    mCurrentFrame = (mCurrentFrame + 1) % kFramesInFlight;
}

// The once-per-frame state of the scene effects: which ran this frame and what they produced.
void GfxRenderingAPIVulkan::ResetSceneEffectState() {
    mAmbientOcclusionExecutedThisFrame = false;
    mHiZExecutedThisFrame = false;
    mReflectionExecutedThisFrame = false;
    mReflectionProviderThisFrame =
        Extension::ReflectionProvider::Off;
    mReflectionOutputEncodingThisFrame =
        Extension::SceneColorEncoding::Unknown;
    mLinearColorExecutedThisFrame = false;
    mUpscalerExecutedThisFrame = false;
    mNativeUiOverlayExecutedThisFrame = false;
    mUpscalerUsedD3d12ThisFrame = false;
    mUpscalerOutputEncodingThisFrame =
        Extension::SceneColorEncoding::Unknown;
    mUpscalerEffectsCompositedThisFrame = false;
    mCompositeExecutedThisFrame = false;
    mCompositeOutputEncodingThisFrame =
        Extension::SceneColorEncoding::Unknown;
    mTaaExecutedThisFrame = false;
    mTaaOutputEncodingThisFrame =
        Extension::SceneColorEncoding::Unknown;
    mTaaEffectsCompositedThisFrame = false;
    mSmaaExecutedThisFrame = false;
    mSmaaEffectsCompositedThisFrame = false;
    mSmaaOutputEncodingThisFrame =
        Extension::SceneColorEncoding::Unknown;
    mSmaaRenderTargetNamespace = 0;
    mSmaaDisplayPhysicalAddress = 0;
    mSmaaWidth = 0;
    mSmaaHeight = 0;
}

// VR stereo (fast/vr/vr_head.h): the right eye's presentation follows the left eye's in the same
// frame on targets of its own, so it runs the scene effects again rather than taking the left
// eye's outputs as this frame's. Only the start of an eye changes anything: the work after the
// right eye (eye -1, the HUD's eye 2) keeps the state as a mono frame would.
void GfxRenderingAPIVulkan::SyncVrEyeEffectState() {
    const int eye = Vr::RenderEye();
    if (eye == mVrEffectEye) return;
    mVrEffectEye = eye;
    // The left eye starts afresh too when work before it in the frame (a native boundary of the
    // game's own replay, on targets of another namespace) already ran effects: their "this
    // frame" marks would keep the eye from running its own.
    const bool effectsRan = mAmbientOcclusionExecutedThisFrame || mHiZExecutedThisFrame ||
        mReflectionExecutedThisFrame || mLinearColorExecutedThisFrame || mUpscalerExecutedThisFrame ||
        mCompositeExecutedThisFrame || mTaaExecutedThisFrame || mSmaaExecutedThisFrame ||
        mNativeUiOverlayExecutedThisFrame;
    if (!(eye == 1 || ((eye == 0 || eye == Vr::kRenderBothEyes) && effectsRan))) return;
    // With effects that keep one set of surfaces, buffers and descriptor sets per frame in flight
    // (ambient occlusion, reflections, global illumination, the temporal and upscaling
    // anti-aliasing), the commands recorded so far are submitted and complete before the eye
    // records: its effects reuse, resize, rewrite and replace what those commands read. That
    // wait keeps the GPU and the render thread from overlapping, so without such effects (the
    // VR default) the eyes follow each other in one submission. (The grass keeps resources per
    // eye: InteractiveGrassPass gets the right eye's own frame slots.)
    // TRIAEVUM_VR_EYE_FLUSH=1 always waits, =0 never.
    static const int flushOverride = [] {
        const char* value = std::getenv("TRIAEVUM_VR_EYE_FLUSH");
        return value == nullptr || value[0] == '\0' ? -1 : (value[0] != '0' ? 1 : 0);
    }();
    const auto& settings = mFrameGraphicsSettings;
    const auto& effects = settings.Effects;
    const bool sharedSurfaces =
        effects.AmbientOcclusion != Extension::AmbientOcclusionMode::Off ||
        effects.Reflections != Extension::ReflectionMode::Off || effects.WaterReflections ||
        effects.GlobalIllumination.Mode != Extension::GlobalIlluminationMode::Off ||
        (settings.AntiAliasing != Extension::AntiAliasingMode::Off &&
         settings.AntiAliasing != Extension::AntiAliasingMode::Fxaa);
    // The cinema's 3D puts the eyes' cameras far apart (tens of game units on wide shots), and
    // with the grass on, the eyes overlapping on the GPU then fault (a grass resource the eyes
    // still share: their selections differ much more than the headset's eyes' do). The cinema's
    // screen is fixed in the room, so its picture rate matters less: the eyes wait there.
    const bool cinemaGrass = Vr::RenderCinema() && settings.Grass.Quality != Extension::GrassQuality::Off;
    const bool flush = flushOverride >= 0 ? flushOverride != 0 : sharedSurfaces || cinemaGrass;
    static int reported = -1;
    const int state = flush ? (sharedSurfaces ? 1 : 2) : 0;
    if (reported != state) {
        reported = state;
        SPDLOG_WARN("VR: the eyes are drawn {}",
                    state == 1 ? "one after the other, waiting for the GPU between them (an effect with shared "
                                 "per-frame surfaces is on)"
                    : state == 2 ? "one after the other, waiting for the GPU between them (the cinema in 3D with "
                                   "the grass)"
                                 : "in one submission (no effect needs a wait between them)");
    }
    if (flush && mFrameActive) FlushGpuTextureCopyPrefix();
    ResetSceneEffectState();
}

} // namespace Fast

#endif
