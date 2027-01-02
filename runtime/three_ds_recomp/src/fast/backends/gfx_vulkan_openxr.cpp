// VR mode: the OpenXR session of the Vulkan backend and the head pose the game's camera follows
// (gfx_vulkan_openxr.h, include/fast/vr/vr_head.h).
//
// The runtime is loaded without the OpenXR loader DLL: the registry's active runtime
// (HKLM\SOFTWARE\Khronos\OpenXR\1 ActiveRuntime, or XR_RUNTIME_JSON) names a JSON manifest whose
// library_path is the runtime's DLL; its xrNegotiateLoaderRuntimeInterface hands over
// xrGetInstanceProcAddr, as the loader itself does. API layers are not loaded.
#include "fast/vr/vr_head.h"
#include "fast/vr/vr_ammo.h"
#include "fast/vr/vr_cpu_boost.h"
#include "fast/vr/vr_dialogue.h"
#include "fast/vr/vr_hand_jump.h"
#include "fast/vr/vr_picture_latch.h"
#include "fast/vr/vr_even_pacing.h"
#include "fast/vr/vr_picture_scale.h"
#include "fast/extension/graphics_settings_runtime.h"
#include "fast/extension/pica_texture_decode.h"

#include <algorithm>
#include <atomic>
#include <limits>
#include <condition_variable>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zlib.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
#if defined(__ANDROID__)
#include <dlfcn.h>    // libandroid's thermal functions (the resolution test)
#include <sys/system_properties.h>   // ro.product.device (DetectedHeadset)
#include <unistd.h>   // gettid (RegisterPerformanceThread)
#endif

#include <spdlog/spdlog.h>

#ifdef ENABLE_OOT3D_VULKAN
#include "fast/backends/gfx_vulkan_openxr.h"
#include "fast/backends/gfx_vulkan_device_wait.h"
#define XR_USE_GRAPHICS_API_VULKAN
#if defined(__ANDROID__)
// Quest standalone, as Majora's Mask VR's Quest build: the Khronos loader packaged with the app
// (libopenxr_loader.so, loaded by TriAevumVrActivity), initialised with the app's Java VM and activity
#include <dlfcn.h>
#include <jni.h>
#define XR_USE_PLATFORM_ANDROID
#endif
#include "fast/backends/openxr/openxr.h"
#include "fast/backends/openxr/openxr_platform.h"
#include "fast/backends/openxr/openxr_loader_negotiation.h"
#if defined(__ANDROID__)
// The Android host (ports/android/runtime/android_host.cpp): the Java VM and a global reference to
// the game activity, from SDL
extern "C" bool TriAevumAndroidJavaContext(void** vm, void** activity);
#endif
#endif

namespace Fast::VrVulkan {
namespace {
bool DirectEnabled();   // Below: the pictures drawn straight into the headset's images, or copied there
} // namespace
void DumpAreaNameCard(const Fast::Vr::AreaNameCard& card);
} // namespace Fast::VrVulkan

namespace Fast::Vr {

static std::atomic<bool> gSpaceWarpSupported{true};
bool SpaceWarpSupported() { return gSpaceWarpSupported.load(std::memory_order_relaxed); }

Headset DetectedHeadset() {
    static const Headset headset = [] {
        std::string device;
        if (const char* forced = std::getenv("TRIAEVUM_VR_HEADSET"); forced != nullptr && *forced != 0) {
            device = forced;
        } else {
#if defined(__ANDROID__)
            char value[PROP_VALUE_MAX] = {};
            if (__system_property_get("ro.product.device", value) > 0) device = value;
#else
            device = "pc";
#endif
        }
        const Headset found = device == "eureka" || device == "quest3"    ? Headset::Quest3
                              : device == "panther" || device == "quest3s" ? Headset::Quest3S
                              : device == "hollywood" || device == "quest2" ? Headset::Quest2
                              : device == "seacliff" || device == "questpro" ? Headset::QuestPro
                              : device == "pc"                               ? Headset::Pc
#if defined(__ANDROID__)
                                                                             : Headset::OtherQuest;
#else
                                                                             : Headset::Pc;
#endif
        std::fprintf(stderr, "TRIAEVUM_VR headset: %s (device \"%s\")\n", HeadsetName(found), device.c_str());
        return found;
    }();
    return headset;
}

const char* HeadsetName(Headset headset) {
    switch (headset) {
    case Headset::Quest3: return "Quest 3";
    case Headset::Quest3S: return "Quest 3S";
    case Headset::Quest2: return "Quest 2";
    case Headset::QuestPro: return "Quest Pro";
    case Headset::OtherQuest: return "Quest";
    default: return "PC";
    }
}

// Measured on a Quest 3 (resolution test, GPU at 545 MHz, Edge detail Full); the GPU time of one eyes' picture
// does not depend on the rate: Lake Hylia takes 13.4 ms (mean) at an eye resolution of 1.00 and 11.0 at 0.80. The
// Market and Kakariko take 16 to 18 ms at 0.70: they are bound by their draw count, and a smaller size does not
// make them hold 120 Hz. So a Quest 3 starts at the headset's own size, and dynamic resolution takes it down to
// 0.75 of that where a picture nears its time. The Quest 2 takes the smallest size the menu offers, 0.75.
float RecommendedResolutionScale() {
    const Headset headset = DetectedHeadset();
    if (headset == Headset::Pc) return 0.0F;
    return Headset120(headset) ? 1.0F : 0.75F;
}

Settings DefaultSettings() {
    Settings d;
#if defined(_WIN32)
    d.Grass = false;
#endif
    const Headset headset = DetectedHeadset();
    if (headset == Headset::Pc) return d;
    const bool fast = Headset120(headset);
    d.FrameRateCap = fast ? 120U : 90U;
    d.SpaceWarpHz = fast ? 120U : 90U;
    d.DynamicResolution = true;
    d.ResolutionScale = RecommendedResolutionScale();
    if (fast) {
        d.DynamicResolutionMin = 0.75F;
        d.CpuLevel = d.GpuLevel = 3;   // the CPU's boost is asked for only while the game is short of time (CpuBoostControl)
    }
    return d;
}

namespace {
std::atomic<float> gFakeHandSequenceFrom{-1.0F};   // tests: FakeHandSequenceFrom (-1: not yet)
// While Start looks for the headset the last line logged is kept: the reason given to the player on a PC when
// none is found (StartFailure).
std::atomic<bool> gStartReasonKept{false};
std::mutex gStartReasonMutex;
std::string gStartReason;

void Log(const char* format, ...) {
    char text[1024];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    std::fprintf(stderr, "TRIAEVUM_VR %s\n", text);
    SPDLOG_WARN("VR: {}", text);
    if (gStartReasonKept.load(std::memory_order_relaxed)) {
        std::scoped_lock lock(gStartReasonMutex);
        gStartReason = text;
    }
}

constexpr float kPi = 3.14159265358979F;
constexpr float kRadians = kPi / 180.0F;

bool EnvironmentFlag(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0' && value[0] != '0';
}

struct State {
    std::string ConfigPath;                 // vr.cfg (ReadSettings)
    std::atomic<bool> LockOn{false};         // Settings::LockOn, changed while playing
    std::atomic<bool> HudLayer{true};        // Settings::HudLayer, changed while playing
    std::atomic<bool> VertexLighting{false};
    std::atomic<bool> EnhancedLighting{true}; // Settings::EnhancedLighting, changed while playing
    Settings Saved;                           // vr.cfg's values (SetSetting; some apply at the next start)
    Settings AtStart;                         // ... as this run read them (PendingRestartSettings)
    // Even pacing (Settings::AdaptiveRate, UpdateAdaptiveRate on the headset thread): headset
    // frames per picture beside the cap's, and the render thread's idle share of its time
    // between pictures (WaitForHeadsetFrame), which tells when the full rate would fit
    std::atomic<uint32_t> AdaptiveDivisor{1};
    // Application SpaceWarp in use (the headset thread: asked for, not given up or paused): exactly two
    // headset frames a picture, even pacing set aside (HeadsetFramesPerPicture)
    std::atomic<bool> SpaceWarpPacing{false};
    // Application SpaceWarp's refresh rate now (the headset thread), paused or not; 0 while it is off or
    // given up. Dynamic resolution aims at half of it all the while (DynamicResolutionRateHz), so a pause
    // does not draw the eyes whole again just before it is tried again
    std::atomic<uint32_t> SpaceWarpRateHz{0};
    std::atomic<bool> PerfLevelsChanged{false};   // cpu_level / gpu_level changed: asked for again
    // The performance readout's last second (LatestPerformance)
    std::atomic<float> ReadPictures{0.0F}, ReadEyeMs{0.0F}, ReadNewShare{0.0F}, ReadLatencyMs{0.0F}, ReadGuest{0.0F};
    std::atomic<float> RenderIdleShare{0.0F};
    std::atomic<bool> Requested{false};
    bool RequestedRead = false;
    bool Fake = false;
    bool SettingsRead = false;
    Settings Config;
    bool Started = false;
    bool Available = false;
    std::atomic<bool> Running{false};
    // A real headset's session: it has the input focus (FOCUSED), and the runtime ended it
    // (EXITING, LOSS_PENDING, the runtime going away): the game holds while it is not focused,
    // and a standalone headset's game quits when the runtime ends the session
    std::atomic<bool> SessionCreated{false};
    std::atomic<bool> Focused{false};
    std::atomic<bool> RuntimeEnded{false};
    uint32_t EyeWidth = 0, EyeHeight = 0;
    std::chrono::steady_clock::time_point FakeStart = std::chrono::steady_clock::now();

    std::mutex HeadMutex;
    HeadState Head;              // published by the headset thread (or computed for the fake)
    HeadState RenderHead;        // the same, predicted for the renderer's late look
    bool FovKnown = false;
    Fov EyeFov[2];

    std::mutex AppliedMutex;
    AppliedView Applied;
    AppliedView Presented;                        // under AppliedMutex (SetPresentedView)
    bool HasPresented = false;
    std::atomic<int64_t> CurrentDisplayTime{0};   // the headset frame being prepared
    std::atomic<uint32_t> DisplayRateHz{0};       // the headset's refresh rate, once known
    std::atomic<bool> MenuOpen{false};            // SetMenuOpen
    std::atomic<bool> MenuOnScreen{false};        // SetMenuOnScreen
    std::atomic<bool> PanelFixed{false};          // SetPanelFixed (a pause screen open)
    std::atomic<bool> PlayerModelHidden{false};   // SetPlayerModelHidden
    std::atomic<uint64_t> HandsRenderer{0};       // SetPlayerHands
    std::atomic<uint64_t> HoverGlow{0};           // SetPlayerHoverGlow
    std::atomic<uint64_t> GetItemModels[2]{};     // SetPlayerGetItemModels
    std::atomic<bool> HandsMirrored{false};
    std::atomic<bool> WorldMirrored{false};       // SetWorldMirrored (game thread: Master Quest)
    std::atomic<bool> GameCinema{false};          // SetCinema (game thread)
    std::atomic<bool> GameCinemaTitle{false};     // SetCinemaTitle (game thread)
    std::atomic<bool> RenderCinemaTitle{false};   // SetRenderCinemaTitle (render thread)
    std::atomic<bool> RenderCinema{false};        // SetRenderCinema (render thread)
    std::atomic<float> CinemaFocus{300.0F};       // NoteCinemaFocus, game units
    std::atomic<float> GameProjectionX{0.0F};     // NoteGameProjectionScales
    std::atomic<float> GameProjectionY{0.0F};
    std::mutex FrameTickMutex;                    // the headset frames begun (WaitForHeadsetFrame)
    std::condition_variable FrameTick;
    uint64_t FrameTicks = 0;
    std::chrono::steady_clock::time_point FrameTickAt{};   // when the latest began

    std::atomic<uint64_t> LowerNamespace{0};
    std::atomic<uint32_t> LowerAddress{0};        // 0: no lower-screen transfer seen yet

    float EyeX[2] = {-0.032F, 0.032F};            // under HeadMutex: the located eyes' head-space x
    bool EyeVertexLighting = false;
    int RenderEye = -1;                           // render thread
    float RenderMotion[12] = {};                  // render thread: the late head's view transform
    bool RenderMotionValid = false;
    float RenderShift[2] = {};                    // render thread: each eye's view-space x shift
    bool RenderShiftSet = false;
    float RenderHandMotion[3][12] = {};           // render thread: late hands, each hand bone's view transform, and
                                                  // the chain's (kChainMotion)
    uint64_t TracePicture = 0U;                   // render thread: pictures begun (HandSteadyTrace)
    bool RenderHandMotionValid[3] = {false, false, false};

    std::atomic<bool> RecenterRequested{false};
    std::atomic<uint64_t> Recentres{0};           // RequestRecenter calls (RecentreCount)
    // World scale: the headset's floor (its STAGE space's origin) in LOCAL, each headset frame; the
    // eye's height above it at the last recentre; the game thread's units a metre
    std::atomic<float> StageFloorY{0.0F};
    std::atomic<bool> StageFloorValid{false};
    std::atomic<float> FloorEye{0.0F};
    std::atomic<float> WorldUnits{0.0F};
    std::mutex RecenterMutex;
    float RecenterYaw = 0.0F;                     // under RecenterMutex: the game's forward heading
    float RecenterPosition[3] = {};               // and centre, in the runtime's LOCAL space

    std::mutex ControlMutex;
    ControllerState Controls;                     // under ControlMutex, from the headset thread
    bool ControlsValid = false;

    std::mutex HandMutex;                         // the hands' samples (PublishHand)
    HandSample HandRing[2][kHandHistory];
    size_t HandNext[2] = {}, HandCount[2] = {};
    Pose RenderHand[2];                           // under HandMutex: the grips for the renderer's late look
    bool RenderHandValid[2] = {false, false};
    HandJump HandJumps[2];                        // under HandMutex: every valid sample's grip
    std::mutex WheelMutex;                        // SetWheel
    bool WheelIsOpen = false;
    Pose WheelAnchor;
    bool ArrowPickerShown = false;                // SetArrowPicker, under WheelMutex
    int ArrowPickerHand = 0;
    std::mutex HapticMutex;                       // pulses for the headset thread to send
    float HapticStrength[2] = {}, HapticSeconds[2] = {};
};

// The sections whose defaults depend on the headset (DefaultSettings)
std::string CanvasSettingsText() {
    char scale[16];
    std::snprintf(scale, sizeof scale, "%.2f", static_cast<double>(DefaultSettings().ResolutionScale));
    return std::string("# Stereo: a picture per eye (0: one picture for both eyes)\n"
                       "stereo = 1\n"
                       "# The eye picture's size relative to the headset's recommended size, 0.5 .. 1.5\n"
                       "resolution_scale = ") + scale + "\n"
           "# Draw at the headset's eye size off-screen, the window shows a copy (0: the window is the picture)\n"
           "canvas = 1\n";
}

constexpr const char* kLowerScreenSettingsText =
    "# The 3DS lower screen (map, items, Ocarina): lower_screen = wrist (over the left controller's\n"
    "# wrist, facing you; hidden while the controller is not tracked), head (below your view,\n"
    "# following your heading) or off\n"
    "lower_screen = wrist\n"
    "# Its visible width in metres, and (wrist) where it sits in the left controller's aim space:\n"
    "# x right, y up, z back towards the elbow, metres\n"
    "lower_screen_width = 0.08\n"
    "lower_screen_offset = 0.0, 0.07, 0.17\n"
    "# Extra quarter turns of its picture (0..3) if it shows sideways\n"
    "lower_screen_rotation = 0\n"
    "# The wrist panel's opacity, 0.2 (faint) .. 1 (solid)\n"
    "wrist_opacity = 0.65\n";

constexpr const char* kRidingStaminaText =
    "# Epona's carrots low on the HUD panel (forward), or under the right wrist's A button (wrist)\n"
    "riding_stamina = forward\n";
constexpr const char* kWristMapSettingsText =
    "# The minimap on the wrist: wrist_map = below, above, left or right of the left wrist's panel (as you\n"
    "# see it), or right_wrist (under the right wrist's A button); its size, 0.5 .. 2 times its usual; its\n"
    "# opacity, 0 (not shown) .. 1 (solid). Also in the VR menu's HUD page\n"
    "wrist_map = below\n"
    "wrist_map_size = 1.0\n"
    "wrist_map_opacity = 1.0\n";

constexpr const char* kWristLiftSettingsText =
    "# Each wrist display's distance from its wrist: lifted off it (+) or brought closer (-), metres along the\n"
    "# controller's up, -0.10 .. 0.15. wrist_left_lift: the left wrist screen; wrist_right_lift: the right wrist's\n"
    "# A button, carrots and minimap. Also in the VR menu's HUD page\n"
    "wrist_left_lift = 0.0\n"
    "wrist_right_lift = -0.06\n";

constexpr const char* kHandSteadinessSettingsText =
    "# The hands' steadiness, milliseconds 0 .. 40: the drawn hands smoothed (lighter the faster they move)\n"
    "# and predicted less far ahead (not at all from 24) - steadier, a little later; 0: as the headset\n"
    "# predicts them. Also in the VR menu's Hands page\n"
    "hand_smoothing = 12\n";

constexpr const char* kSoundSettingsText =
    "# The VR menu's Sound page. The game's own sounds, percent 0 .. 100, on top of the master volume: its\n"
    "# music; its effects (Link, items, enemies, objects, the ocarina, cutscenes); voices (Link's, Navi's,\n"
    "# people's); nature (wind, water, birds); the menus' and messages' sounds. low_health_alarm = 0: no\n"
    "# beeping at low health. sound_3d = 0: the game's own stereo instead of its positioned sounds heard from\n"
    "# where they are around your head\n"
    "sound_music = 100\n"
    "sound_effects = 100\n"
    "sound_voices = 100\n"
    "sound_ambience = 100\n"
    "sound_interface = 100\n"
    "low_health_alarm = 1\n"
    "sound_3d = 1\n";

constexpr const char* kAreaNameSettingsText =
    "# An area's name as you enter it, on a panel of its own where the HUD panel is.\n"
    "# area_name_size: its size against the game's own, 0.5 .. 2;\n"
    "# area_name_scale: its picture enlarged 1, 2 or 4 times, its letters' edges kept sharp\n"
    "area_name_size = 1\n"
    "area_name_scale = 4\n";

constexpr const char* kLateHeadSettingsText =
    "# Head tracking: just before each picture is drawn, the eyes take where your head is then, as in\n"
    "# Majora's Mask VR (0: where it was when the game prepared the frame, which judders more)\n"
    "late_head = 1\n";

constexpr const char* kSmoothnessSettingsText =
    "# Smoothness: the game is interpolated to the headset's refresh rate, a new picture for every\n"
    "# headset frame where the PC keeps up (0: 30 pictures per second, the headset fills in)\n"
    "headset_rate = 1\n"
    "# Graphics in VR only (each eye is a whole picture; the flat game's settings are not changed).\n"
    "# Ambient occlusion is off by default: it makes the eyes wait for each other on the GPU, which\n"
    "# roughly halves the picture rate. Set it to 1 to have it anyway. Reflections are always off.\n"
    "# vr_grass = 0 turns the grass off (it costs a few milliseconds a picture). Lower\n"
    "# resolution_scale (above) for more speed.\n"
    "vr_ambient_occlusion = 0\n"
    "vr_reflections = 0\n"
#if defined(__ANDROID__) || defined(_WIN32)
    "vr_grass = 0\n";
#else
    "vr_grass = 1\n";
#endif

#if defined(_WIN32)
constexpr const char* kHdTexturesSettingsText =
    "# Your own texture pack: put an Azahar or Citra texture pack for the game in a folder named Textures\n"
    "# beside the game's program (the pack's own folder, or its whole archive unpacked), and the game is\n"
    "# drawn with the pack's textures. The folder is read as the game starts. 0: the game's own textures.\n"
    "hd_textures = 1\n";
constexpr const char* kMusicFilesSettingsText =
    "# Your own music: put the .bwav music files of the 2026 Ocarina of Time in a folder named Music beside the\n"
    "# game's program, and they play in place of the game's music. A track without a file keeps the game's own.\n"
    "# The folder is read as the game starts. 0: the game's own music.\n"
    "music_2026 = 1\n";
constexpr const char* kModels3dSettingsText =
    "# Fences, ladders, railings, bars, wire and vines as 3D models, made from the game's own flat ones.\n"
    "# 0: the game's flat ones.\n"
    "models_3d = 1\n";
#endif

constexpr const char* kLightingSettingsText =
    "# Graphics in VR only: the graphics settings' per-pixel lighting (vr_lighting) and its shadow maps\n"
    "# (vr_shadows; they need the lighting). 0: the game's own lighting, as on the 3DS, several times\n"
    "# cheaper for each eye. The lighting is also in the settings window (both stick clicks)\n"
#if defined(__ANDROID__)
    "# On a standalone headset both are off by default: with them the eyes cannot keep the headset's rate\n"
    "vr_lighting = 0\n"
    "vr_shadows = 0\n";
#else
    "vr_lighting = 0\n"
    "vr_shadows = 0\n";
#endif
#if defined(_WIN32)
constexpr const char* kLightingChosenText =
    "# Keep this line: without it vr_lighting and vr_shadows are turned off once, as older versions had them on\n"
    "vr_lighting_chosen = 1\n";
#endif

std::string DynamicResolutionSettingsText() {
    char floor[16];
    std::snprintf(floor, sizeof floor, "%.2f", static_cast<double>(DefaultSettings().DynamicResolutionMin));
    return std::string(
               "# Dynamic resolution: when the GPU needs the time, the eyes' picture is drawn a little smaller (down to\n"
               "# dynamic_resolution_min of each side) and shown over the same view, so the picture rate holds where it\n"
               "# would have dropped; the whole picture again when there is room. 0: always the whole picture\n"
               "dynamic_resolution = ") + (DefaultSettings().DynamicResolution ? "1" : "0") + "\n"
           "dynamic_resolution_min = " + floor + "\n";
}

constexpr const char* kAdaptiveRateSettingsText =
    "# Even pacing: while the game cannot keep the headset's refresh rate, it is drawn at half of it,\n"
    "# every picture shown twice (the headset turns it with your head in between) instead of an uneven\n"
    "# mix that judders; back to the full rate when there is room. 0: always the full rate\n"
#if defined(__ANDROID__)
    "adaptive_rate = 1\n";
#else
    "adaptive_rate = 0\n";
#endif

std::string QuestSettingsText() {
    const Settings d = DefaultSettings();
    const auto level = [](int value) { return value >= 3 ? "boost\n" : "sustained_high\n"; };
    return std::string(
               "# A standalone headset (Quest): its CPU and GPU clocks, power_savings, sustained_low, sustained_high\n"
               "# or boost (the most while it stays cool enough: hotter, the battery drains sooner; the CPU's is asked\n"
               "# for only while the game is short of time)\n"
               "cpu_level = ") + level(d.CpuLevel) +
           "gpu_level = " + level(d.GpuLevel) +
           "# Its compositor on the game's picture: sharpening and supersampling, 0 off, 1 normal, 2 quality\n"
           "compositor_sharpening = 0\n"
           "compositor_supersampling = 0\n";
}

constexpr const char* kFoveationSettingsText =
    "# Fixed foveation: the centre of each eye at full detail, its edges (which the lenses blur anyway)\n"
    "# shaded in blocks of 2x2 or 4x4 pixels, for speed. 0 off, 1 low, 2 medium, 3 high. Read at start.\n"
    "# Changing it makes the game rebuild its shaders at the next start, once: several minutes on a Quest\n"
    "foveation = 0\n";

std::string FrameCapSettingsText() {
    return "# The most pictures a second (0: as many as the headset's refresh rate). The headset is asked\n"
           "# to run at this rate where the runtime lets it; otherwise set it in Virtual Desktop (or your\n"
           "# headset's app) too, or the headset shows some pictures twice\n"
           "frame_rate_cap = " + std::to_string(DefaultSettings().FrameRateCap) + "\n";
}

constexpr const char* kHeadSettingsText =
    "# Head tracking as in Majora's Mask VR and Twilight Princess VR: the game's camera stays level\n"
    "# along its own heading and your head is applied to every picture as it is drawn (exact, no\n"
    "# shake). The game's culling is widened by cull_widening (frustum tangents) so turning your head\n"
    "# does not show missing objects. game_camera_head = 1: the old way (the game's camera follows\n"
    "# a predicted head pose)\n"
    "game_camera_head = 0\n"
    "cull_widening = 3.0\n";

constexpr const char* kMenuSettingsText =
    "# The settings window (both stick clicks): a panel fixed in the room this far ahead of where you\n"
    "# look when it opens, and this wide, metres (Majora's Mask VR's 1.8 and 1.6)\n"
    "menu_distance = 1.8\n"
    "menu_width = 1.6\n";

constexpr const char* kCinemaSettingsText =
    "# The cinema, as in Majora's Mask VR: the title, the file select and cutscenes are a flat 16:9\n"
    "# picture with the game's own camera, on a big screen fixed in the room ahead of where you look\n"
    "# when it begins (0: in the headset like the rest of the game). Its distance and width, metres\n"
    "cinema = 1\n"
    "cinema_distance = 3.0\n"
    "cinema_width = 3.6\n"
    "# Its 3D (cinema_3d, title_3d): off for now - the screen is flat whatever is set here\n"
    "cinema_3d = 0\n";

constexpr const char* kTitleSettingsText =
    "# The title, its intro and the file select in that 3D too (0, the default: flat on the screen;\n"
    "# cutscenes keep cinema_3d). Also in the settings window (both stick clicks)\n"
    "title_3d = 0\n"
    "# Cutscenes in the world (1), or on the cinema screen (0). In the world, the opening, Navi's and the\n"
    "# owl's flights, boss introductions, the Legend of Hyrule and the end credits are seen from the game's\n"
    "# camera; every other cutscene (warps, the Master Sword, game over) from Link's eyes. Magic (Din's Fire,\n"
    "# Farore's Wind, Nayru's Love) is always seen from his eyes\n"
    "first_person_cutscenes = 0\n"
    "# The town built up for first person (1, the default): walls, houses, the areas joined. 0: the\n"
    "# game's own town models, made for its fixed cameras (gaps and all); first person either way\n"
    "first_person_town = 1\n";

constexpr const char* kWorldScaleSettingsText =
    "# Your height fitted to Link's, as Majora's Mask VR's world-scale calibration: at each recentre\n"
    "# your eyes' height above the headset's floor becomes Link's eye height, so your real floor is his\n"
    "# (child or adult); the hands, their reach and room-scale's steps take the same scale (0: off,\n"
    "# units_per_metre as set). Without the headset's floor (its boundary off) standing_eye_height\n"
    "# (metres, floor to eyes) is taken instead - set it to yours, then recentre\n"
    "world_scale = 1\n"
    "standing_eye_height = 1.70\n";

constexpr const char* kDaySpeedSettingsText =
    "# How fast day and night pass, against the game's own pace: 0.25 (days and nights four times as\n"
    "# long) .. 2 (twice as fast); 1 as the game. The Sun's Song and sleeping still jump the clock.\n"
    "# Also in the settings window (both stick clicks)\n"
    "day_speed = 1\n";

constexpr const char* kClimbViewSettingsText =
    "# Climbing a ladder, a vine or a climbable wall the view is at Link's body, as Majora's Mask VR's\n"
    "# (your hands at the ladder), and this many metres further back from it (0: none). Also in the\n"
    "# settings window (both stick clicks)\n"
    "climb_back = 0.1\n";

constexpr const char* kHandsSettingsText =
    "# First person, as Majora's Mask VR: the right stick turns smoothly at smooth_turn_speed degrees a\n"
    "# second (snap_turn = 30: 30 degree snap turns instead). left_handed = 1: the sword, items and\n"
    "# the bow's string in the left hand, the shield in the right. haptics: vibration strength 0..1\n"
    "snap_turn = 0\n"
    "smooth_turn_speed = 200\n"
    "turn_dead_zone = 20\n"
    "left_handed = 0\n"
#if defined(_WIN32)
    "# The pause panel's button: sticks (both stick clicks together) or menu (the left controller's Menu button)\n"
    "pause_button = sticks\n"
#endif
    "haptics = 0.7\n";

constexpr const char* kHudShownSettingsText =
    "# The aim reticle, as Majora's Mask VR's: the game's hookshot reticle where the hookshot and the\n"
    "# bow would hit (0: none)\n"
    "aim_reticle = 1\n"
    "# Aiming the bow, the slingshot and the Hookshot: small hand movements steadied, 0 (off) .. 75 per cent\n"
    "aim_smoothing = 60\n"
    "# The hookshot's red dot where it would hit, and its red beam from the hand (0: none)\n"
    "hook_dot = 1\n"
    "hook_beam = 0\n"
    "# The size of Link's hands and of what they hold, against the game's own (0.5 .. 1.5): adult Link's,\n"
    "# then child Link's\n"
    "hand_scale = 0.75\n"
    "hand_scale_child = 0.75\n";

constexpr const char* kWheelSettingsText =
    "# The item wheel's background (its wedges and middle), 0.1 (faint) .. 1 (solid); its items stay solid\n"
    "wheel_opacity = 0.25\n";

constexpr const char* kWheelHoldSettingsText =
    "# How long the grip (the item wheel) or Y (the gear wheel) is held before its wheel opens, growing out\n"
    "# meanwhile: 0 (at once) .. 0.5 seconds. A tap of the grip puts away an item in hand\n"
    "wheel_hold = 0.5\n";

constexpr const char* kMarketCullText = "# Skip hidden daytime Market triangles after restart.\nmarket_culling = 0\n";
constexpr const char* kMotionReuseText = "# Reuse SpaceWarp uniform bindings after restart.\nmotion_reuse = 0\n";
constexpr const char* kVertexLightingText =
    "# Lighting on supported surfaces. 0 uses the game balance, 1 adds directional contrast in VR.\n"
    "vr_vertex_lighting = 0\n";
constexpr const char* kStalfosPoiseText = "# Two sword hits in three seconds slow the second hurt reaction. Four seconds to recover.\nstalfos_poise = 0\n";
constexpr const char* kContactHapticsText = "# One pulse on a hit, two taps against a guard. Uses your vibration strength.\ncontact_haptics = 0\n";
constexpr const char* kTrialShieldRecoilText = "# Push your shield into a Stalfos strike in the Trials to knock it back slightly.\ntrial_shield_recoil = 0\n";
constexpr const char* kGrabCueText = "# Mark reachable objects for a trigger grab.\ngrab_cue = 1\n";
constexpr const char* kBloodText = "# Ganondorf's defeat scene. 0 green, 1 red.\nred_ganondorf_blood = 0\n";
constexpr const char* kFieldAdditionsText =
    "# What VR adds to adult Link's Hyrule Field, 0 or 1: its enemies, and the Cave of Trials under a stone column\n"
    "field_enemies = 1\n"
    "cave_of_trials = 1\n";
constexpr const char* kKingZoraText =
    "# How fast King Zora shuffles aside for Ruto's letter, against the game's own pace: 1 .. 5\n"
    "king_zora_speed = 1\n";
constexpr const char* kDialogueText =
    "# What someone says, in a bubble: above (their head) or front (of them, at a comfortable height); head: in the\n"
    "# game's own box instead, ahead of you wherever you look\n"
    "dialogue_position = above\n";
constexpr const char* kDialogueLookText =
    "# Its dark background, from 0 (only the words) to 1 (solid), and the size of it all, 0.5 .. 2\n"
    "dialogue_opacity = 0.8\n"
    "dialogue_size = 1\n";
constexpr const char* kBottleTriggerText =
    "# Drink or pour out what a bottle holds with the trigger instead of a shake, 0 or 1. An empty one catches with a swing.\n"
    "bottle_trigger = 0\n";
constexpr const char* kShowBodyText =
    "# Looking down shows Link's body instead of only his boots, 0 or 1.\n"
    "show_body = 0\n";
constexpr const char* kShowArmsText =
    "# Shows Link's arms, from his shoulders to your hands, 0 or 1. With his body or without it.\n"
    "show_arms = 0\n";
constexpr const char* kReverseReelText = "# Wind the fishing reel in the other direction.\nfishing_reverse_reel = 0\n";
constexpr const char* kCombatSettingsText =
    "# Bombs, Deku Nuts and Bombchus thrown by hand: hold the trigger, throw, let go (0: the game's)\n"
    "hand_throw = 1\n"
    "# A tap of the right grip draws the sword too, with nothing in hand (0, the default: only from over\n"
    "# your shoulder; a tap of the grip puts away an item in hand, never the sword)\n"
    "sword_button = 0\n";

constexpr const char* kThrowSettingsText =
    "\n# What you throw by hand (bombs, pots, rocks) leaves the hand as you let go, at the hand's own speed\n"
    "# times throw_gain (0.5 .. 2). A bomb then falls as a real thing would at your scale times\n"
    "# throw_gravity (0.5 .. 2.5; 0: the game's own fall, two or three times as hard)\n"
    "throw_gain = 1.0\n"
    "throw_gravity = 1.0\n";

constexpr const char* kClimbSettingsText =
    "# Ladders, vines and ledges climbed by hand: hold a trigger and pull (0: the stick, as the game)\n"
    "hand_climb = 1\n"
    "# Follow targeted enemy with Z-targeting. 0 = Off (default), 1 = Gentle, 2 = Tight.\n"
    "# Gentle leaves room near the centre and stops following behind you. Tight turns faster\n"
    "# at a limited speed and keeps following when the enemy passes behind you.\n"
    "lock_on_orbit = 0\n";

constexpr const char* kRoomScaleSettingsText =
    "# Room-scale (first person): walking in your room walks Link; walls and drops stop him (0: off,\n"
    "# your steps only lean the view, as before)\n"
    "room_scale = 1\n";
constexpr const char* kLockOnSettingsText =
    "# Z-targeting (lock-on) in first person: 0, the default, off - nothing in first person ever\n"
    "# Z-targets; 1: a tap of B (the right controller) turns it on and another off. Also in the\n"
    "# settings window (both stick clicks)\n"
    "lock_on = 0\n";
constexpr const char* kHudLayerSettingsText =
    "# The HUD panel ahead of you (the game's UI: the file select, menus, the pause screens, text\n"
    "# boxes): 1, the default, shown; 0 hides it entirely (all of that UI with it; the wrist and the item\n"
    "# wheel stay). Also in the settings window (both stick clicks)\n"
    "hud_layer = 1\n";

constexpr const char* kHudSettingsText =
    "# The HUD (hearts, items, menus) on a panel of its own fixed in front of your eyes, as in\n"
    "# Majora's Mask VR (0: in the game's picture)\n"
    "hud_panel = 1\n"
    "# Its distance ahead and its width, metres\n"
    "hud_distance = 2.0\n"
    "hud_width = 3.0\n";

State& S() {
    static State state;
    return state;
}

std::string ExecutableDirectory() {
#ifdef _WIN32
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return ".";
    std::wstring wide(path, length);
    const size_t slash = wide.find_last_of(L"\\/");
    if (slash != std::wstring::npos) wide.resize(slash);
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string narrow(bytes > 0 ? bytes - 1 : 0, '\0');
    if (bytes > 1) WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, narrow.data(), bytes, nullptr, nullptr);
    return narrow;
#else
    return ".";
#endif
}

// One vr.cfg setting (key = value) into the settings, clamped to its range; false: not a key of
// the file. ReadSettings reads the file with it, SetSetting (the settings window's VR tab) a change.
bool ApplySetting(Settings& config, const std::string& key, const std::string& value) {
    const auto number = [&value](float low, float high) { return std::clamp(std::strtof(value.c_str(), nullptr), low, high); };
    const auto integer = [&value](long low, long high) { return std::clamp(std::strtol(value.c_str(), nullptr, 10), low, high); };
    const bool on = value != "0";
    if (key == "view") {
        // VR is first person: an older file's third-person view is read and ignored.
        config.View = ViewMode::FirstPerson;
        static bool told = false;
        if (!told && value != "first_person") {
            told = true;
            Log("vr.cfg view = %s is ignored: VR is first person", value.c_str());
        }
    }
    else if (key == "snap_turn") config.SnapTurnDegrees = number(0.0F, 90.0F);
    else if (key == "smooth_turn_speed") config.SmoothTurnDegreesPerSecond = number(10.0F, 720.0F);
    else if (key == "turn_dead_zone") config.TurnDeadZonePercent = number(5.0F, 50.0F);
    else if (key == "units_per_metre") config.UnitsPerMetre = number(0.0F, 1000.0F);
    else if (key == "fov_scale") config.FovScale = number(0.5F, 1.0F);
    else if (key == "positional") config.Positional = on;
    else if (key == "late_head") config.LateHead = on;
    else if (key == "headset_rate") config.HeadsetRate = on;
    // Reflections do not draw correctly in VR: in no menu, and a vr.cfg that has them on is read as off
    else if (key == "vr_reflections") config.Reflections = false;
#if defined(__ANDROID__)
    // Never on the Quest: grass and ambient occlusion are not in its menu, and a vr.cfg that has them on is
    // read as off.
    else if (key == "vr_ambient_occlusion") config.AmbientOcclusion = false;
    else if (key == "vr_grass") config.Grass = false;
#else
    else if (key == "vr_ambient_occlusion") config.AmbientOcclusion = on;
    else if (key == "vr_grass") config.Grass = on;
#endif
#if defined(__ANDROID__)
    // Never on the Quest: per-pixel lighting and shadow maps for each eye crash it; a vr.cfg that has them on
    // is read as off.
    else if (key == "vr_lighting") config.EnhancedLighting = false;
    else if (key == "vr_shadows") config.Shadows = false;
#else
    else if (key == "vr_lighting") config.EnhancedLighting = on;
    else if (key == "vr_shadows") config.Shadows = on;
#endif
    else if (key == "hd_textures") config.HdTextures = on;
    else if (key == "music_2026") config.Music2026 = on;
    else if (key == "models_3d") config.Models3d = on;
    else if (key == "foveation") config.Foveation = static_cast<int>(integer(0, 3));
    else if (key == "vr_msaa") {
        const int samples = static_cast<int>(integer(0, 4));
        config.Msaa = samples >= 4 ? 4 : samples >= 2 ? 2 : 0;
        config.Fxaa = false;
    }
    // The eyes' anti-aliasing, one choice: off, fxaa, msaa2, msaa4 - vr_msaa still read from older files
    else if (key == "vr_aa") {
        config.Fxaa = value == "fxaa";
        config.Msaa = value == "msaa4" ? 4 : value == "msaa2" ? 2 : 0;
    }
    else if (key == "adaptive_rate") config.AdaptiveRate = on;
    else if (key == "dynamic_resolution") config.DynamicResolution = on;
    else if (key == "dynamic_resolution_min") config.DynamicResolutionMin = number(0.6F, 1.0F);
    else if (key == "spacewarp") {
        // 0 or off: off; 1 or on: 90 Hz; else the headset's refresh rate with it, 72..120
        const long hz = value == "on" ? 1L : value == "off" ? 0L : integer(0L, 240L);
        config.SpaceWarpHz = hz == 0L ? 0U : hz == 1L ? 90U : static_cast<uint32_t>(std::clamp(hz, 72L, 120L));
    }
    // SpaceWarp always hands over the real motion vectors; the key from earlier files is read and left as it is.
    else if (key == "spacewarp_motion") config.SpaceWarpMotion = 1;
    else if (key == "single_pass") config.SinglePass = on;
    else if (key == "market_culling") config.MarketCulling = value == "1";
    else if (key == "motion_reuse") config.MotionReuse = value == "1";
    else if (key == "cpu_level" || key == "gpu_level") {
        const int level = value == "power_savings" ? 0 : value == "sustained_low" ? 1 : value == "sustained_high" ? 2
                        : value == "boost" ? 3 : static_cast<int>(integer(0, 3));
        (key == "cpu_level" ? config.CpuLevel : config.GpuLevel) = level;
    }
    else if (key == "compositor_sharpening") config.Sharpening = static_cast<int>(integer(0, 2));
    else if (key == "compositor_supersampling") config.Supersampling = static_cast<int>(integer(0, 2));
    else if (key == "show_performance") config.ShowPerformance = on;
    else if (key == "game_camera_head") config.GameCameraHead = on;
    else if (key == "cinema") config.Cinema = on;
    else if (key == "cinema_distance") config.CinemaDistance = number(1.0F, 20.0F);
    else if (key == "cinema_width") config.CinemaWidth = number(0.5F, 30.0F);
    else if (key == "left_handed") config.LeftHanded = on;
    else if (key == "haptics") config.Haptics = number(0.0F, 1.0F);
    // The cinema's 3D is off whatever vr.cfg says: it has no menu rows, and the file is left as it is.
    else if (key == "cinema_3d") config.CinemaDepth = 0.0F;
    else if (key == "title_3d") config.TitleStereo = false;
    else if (key == "first_person_cutscenes") config.FirstPersonCutscenes = on;
    else if (key == "hammer_trigger") config.HammerTrigger = on;
    else if (key == "bottle_trigger") config.BottleTrigger = on;
    else if (key == "show_body") config.ShowBody = on;
    else if (key == "show_arms") config.ShowArms = on;
    else if (key == "first_person_town") config.TownRebuild = on;
    else if (key == "fixed_camera_view") {
        // Retired: every town area is first person; an older file's line is read and ignored.
        static bool told = false;
        if (!told && value != "off" && value != "0") {
            told = true;
            Log("vr.cfg fixed_camera_view = %s is ignored: the town is first person everywhere", value.c_str());
        }
    } else if (key == "cull_widening") config.CullWidening = number(1.0F, 8.0F);
    else if (key == "menu_distance") config.MenuDistance = number(0.5F, 5.0F);
    else if (key == "menu_width") config.MenuWidth = number(0.4F, 5.0F);
    else if (key == "frame_rate_cap") {
        config.FrameRateCap = static_cast<uint32_t>(integer(0L, 240L));
        if (config.FrameRateCap != 0U && config.FrameRateCap < 30U) config.FrameRateCap = 30U;
    } else if (key == "stereo") config.Stereo = on;
    else if (key == "resolution_scale") config.ResolutionScale = number(0.5F, 1.5F);
    else if (key == "canvas") config.Canvas = on;
    else if (key == "lower_screen")
        config.LowerScreen = value == "off" ? LowerScreenAnchor::Off
                           : value == "head" ? LowerScreenAnchor::Head : LowerScreenAnchor::Wrist;
    else if (key == "lower_screen_width") config.LowerScreenWidth = number(0.05F, 1.0F);
    else if (key == "wrist_opacity") config.WristOpacity = number(0.2F, 1.0F);
    else if (key == "riding_stamina") config.RidingStaminaWrist = value == "wrist";
    else if (key == "wrist_map")
        config.WristMap = value == "above"         ? Settings::WristMapPlace::Above
                          : value == "left"        ? Settings::WristMapPlace::Left
                          : value == "right"       ? Settings::WristMapPlace::Right
                          : value == "right_wrist" ? Settings::WristMapPlace::RightWrist
                                                   : Settings::WristMapPlace::Below;
    else if (key == "wrist_map_size") config.WristMapSize = number(0.5F, 2.0F);
    else if (key == "wrist_map_opacity") config.WristMapOpacity = number(0.0F, 1.0F);
    else if (key == "wrist_a_x" || key == "wrist_a_y" || key == "wrist_a_z" || key == "wrist_a_size") {
        // The right wrist's A button's place and size are fixed (Settings::WristAOffset, WristASize): read and ignored
    }
    else if (key == "wrist_left_lift") config.WristLift[0] = number(-0.10F, 0.15F);
    else if (key == "wrist_right_lift") config.WristLift[1] = number(-0.10F, 0.15F);
    else if (key == "wheel_opacity") config.WheelOpacity = number(0.1F, 1.0F);
    else if (key == "wheel_hold") config.WheelHold = number(0.0F, 0.5F);
    else if (key == "lower_screen_offset") {
        float offset[3] = {};
        if (std::sscanf(value.c_str(), "%f , %f , %f", &offset[0], &offset[1], &offset[2]) == 3)
            for (int axis = 0; axis < 3; ++axis) config.LowerScreenOffset[axis] = std::clamp(offset[axis], -1.0F, 1.0F);
    } else if (key == "lower_screen_rotation") config.LowerScreenRotation = static_cast<int>(integer(0, 3));
    else if (key == "hud" || key == "area_name_panel") {}   // Removed: an older file may still list them
    else if (key == "aim_reticle") config.AimReticle = on;
    else if (key == "aim_smoothing") config.AimSmoothing = number(0.0F, 75.0F);
    // Its earlier name, counted the other way round (100: none)
    else if (key == "aim_sensitivity") config.AimSmoothing = 100.0F - number(25.0F, 100.0F);
    else if (key == "hook_dot") config.HookDot = on;
    else if (key == "sword_button") config.SwordButton = on;
    else if (key == "hook_beam") config.HookBeam = on;
    else if (key == "hand_scale") {
        config.HandScale = number(0.5F, 1.5F);
        if (!config.HandScaleChildGiven) config.HandScaleChild = config.HandScale;
    } else if (key == "hand_scale_child") {
        config.HandScaleChild = number(0.5F, 1.5F);
        config.HandScaleChildGiven = true;
    }
    else if (key == "vr_vertex_lighting") config.VertexLighting = value == "1";
    else if (key == "stalfos_poise") config.StalfosPoise = value == "1";
    else if (key == "slow_motion") {}   // Removed: an older file may still list it
#if defined(_WIN32)
    else if (key == "pause_button") config.PauseWithSticks = value != "menu";
#endif
    else if (key == "contact_haptics") config.ContactHaptics = value == "1";
    else if (key == "trial_shield_recoil") config.TrialShieldRecoil = value == "1";
    else if (key == "hand_throw") config.HandThrow = on;
    else if (key == "grab_cue") config.GrabCue = on;
    else if (key == "red_ganondorf_blood") config.RedGanondorfBlood = on;
    else if (key == "fishing_reverse_reel") config.FishingReverseReel = on;
    else if (key == "field_enemies") config.FieldEnemies = on;
    else if (key == "king_zora_speed") config.KingZoraSpeed = number(1.0F, 5.0F);
    else if (key == "dialogue_position") config.DialogueInFront = value == "front", config.DialogueOnPanel = value == "head";
    else if (key == "dialogue_opacity") config.DialogueOpacity = number(0.0F, 1.0F);
    else if (key == "dialogue_size") config.DialogueSize = number(0.5F, 2.0F);
    else if (key == "cave_of_trials") config.CaveOfTrials = on;
    else if (key == "throw_gain") config.ThrowGain = number(0.5F, 2.0F);
    else if (key == "hand_smoothing") config.HandSmoothing = number(0.0F, 40.0F);
    else if (key == "sound_music") config.SoundMusic = static_cast<int>(integer(0, 100));
    else if (key == "sound_effects") config.SoundEffects = static_cast<int>(integer(0, 100));
    else if (key == "sound_voices") config.SoundVoices = static_cast<int>(integer(0, 100));
    else if (key == "sound_ambience") config.SoundAmbience = static_cast<int>(integer(0, 100));
    else if (key == "sound_interface") config.SoundInterface = static_cast<int>(integer(0, 100));
    else if (key == "low_health_alarm") config.LowHealthAlarm = on;
    else if (key == "sound_3d") config.Sound3d = on;
    else if (key == "area_name_size") config.AreaNameSize = number(0.5F, 2.0F);
    else if (key == "area_name_scale") {
        const long scale = integer(1L, 4L);
        config.AreaNameScale = scale >= 3L ? 4 : scale == 2L ? 2 : 1;
    }
    else if (key == "throw_gravity") {
        config.ThrowGravity = number(0.0F, 2.5F);
        if (config.ThrowGravity > 0.0F && config.ThrowGravity < 0.5F) config.ThrowGravity = 0.5F;
    }
    else if (key == "hand_climb") config.HandClimb = on;
    else if (key == "climb_back") config.ClimbBack = number(0.0F, 1.5F);
    else if (key == "day_speed") config.DaySpeed = number(0.25F, 2.0F);
    else if (key == "world_scale") config.WorldScale = on;
    else if (key == "standing_eye_height") config.StandingEyeHeight = number(0.4F, 2.5F);
    else if (key == "fit_height") config.FitHeight = on;
    else if (key == "vr_pause") {}   // Retired: VR's own pause panel is always used
    else if (key == "player_height") config.PlayerHeight = number(1.0F, 2.4F);
    else if (key == "climb_view_back") {}   // Retired: an older file's line is read and ignored
    else if (key == "lock_on_orbit") {
        // Older files hold an on/off value here. Only an explicit value selects Tight.
        std::string mode = value;
        for (char& c : mode) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        config.LockOnOrbit = mode == "2" || mode == "tight" ? 2
                           : mode == "1" || mode == "gentle" || mode == "true" || mode == "on" || mode == "yes" ? 1
                           : 0;
    }
    else if (key == "room_scale") config.RoomScale = on;
    else if (key == "walk_direction") config.WalkByHand = value == "hand";
    else if (key == "lock_on") config.LockOn = on;
    // The Developer page's test switch: "off" is taken only while that page is in the menu, so a value left in a
    // settings file cannot hide dialogue where the menu has no way to bring it back.
    else if (key == "hud_layer")
        config.HudLayer = on || !(DeveloperSettingsShown.load(std::memory_order_relaxed) ||
                                  EnvironmentFlag("TRIAEVUM_VR_DEVELOPER_MENU"));
    else if (key == "hud_panel") config.HudPanel = on;
    else if (key == "hud_distance") config.HudDistance = number(0.5F, 10.0F);
    else if (key == "hud_width") config.HudWidth = number(0.2F, 10.0F);
    else return false;
    // Both VR menus offer Off and FXAA. Keep legacy MSAA profiles smoothed without rewriting them.
    if ((key == "vr_aa" || key == "vr_msaa") && config.Msaa != 0) {
        config.Msaa = 0;
        config.Fxaa = true;
    }
    return true;
}

void WriteConfigSwitch(const std::string& key, bool on);

// data/config/vr.cfg beside the executable (or TRIAEVUM_VR_CONFIG): key = value lines, # comments.
// Written with the defaults and their explanations the first time VR starts without one.
void ReadSettings() {
    auto& s = S();
    if (s.SettingsRead) return;
    s.SettingsRead = true;
    // A key vr.cfg does not list takes this headset's default
    s.Config = DefaultSettings();
    const char* overridePath = std::getenv("TRIAEVUM_VR_CONFIG");
    const std::string path = overridePath && *overridePath
        ? std::string(overridePath) : ExecutableDirectory() + "/data/config/vr.cfg";
    std::ifstream in(path);
    if (!in) {
        std::ofstream out(path);
        if (out) {
            out << "# OcarinaQuest VR settings (read at start; delete this file to restore the defaults)\n"
                   "# The view is first person, at Link's eyes, as Majora's Mask VR: the right stick turns\n"
                   "# (snap_turn degrees, 0: smooth at smooth_turn_speed degrees a second), the left stick\n"
                   "# walks where you look\n"
                   "view = first_person\n"
                   "# Game units per metre of the real world (eye distance, head movement); 40 as in Majora's Mask VR\n"
                   "units_per_metre = 40\n"
                   "positional = 1\n"
                   "# Drawn field of view relative to the headset's, 0.5 .. 1.0 (lower: a smaller window, black around it)\n"
                   "fov_scale = 1.0\n"
                << kMarketCullText << kMotionReuseText
                << kVertexLightingText
                << kStalfosPoiseText << kContactHapticsText << kTrialShieldRecoilText
                << kGrabCueText << kReverseReelText << kBloodText << kFieldAdditionsText << kKingZoraText
                << CanvasSettingsText() << kLowerScreenSettingsText << kRidingStaminaText << kWristMapSettingsText << kWristLiftSettingsText << kHandSteadinessSettingsText << kSoundSettingsText << kAreaNameSettingsText << kHudSettingsText << kLateHeadSettingsText << kSmoothnessSettingsText << FrameCapSettingsText() << kMenuSettingsText << kHeadSettingsText << kCinemaSettingsText << kTitleSettingsText << kDaySpeedSettingsText << kWorldScaleSettingsText << kClimbViewSettingsText << kHandsSettingsText << kHudShownSettingsText << kWheelSettingsText << kWheelHoldSettingsText << kCombatSettingsText << kClimbSettingsText << kRoomScaleSettingsText << kLockOnSettingsText << kHudLayerSettingsText << kLightingSettingsText << kFoveationSettingsText << kAdaptiveRateSettingsText << QuestSettingsText();
#if defined(_WIN32)
            out << kHdTexturesSettingsText << kMusicFilesSettingsText << kModels3dSettingsText << kLightingChosenText;
#endif
            Log("wrote the default settings to %s", path.c_str());
        }
        // The new file read back, so that its sections count as listed below (not added a second time)
        out.close();
        in.clear();
        in.open(path);
    }
    s.ConfigPath = path;
    std::vector<std::string> seen;
    std::string line;
    while (std::getline(in, line)) {
        const size_t hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        const size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        auto trim = [](std::string text) {
            const size_t first = text.find_first_not_of(" \t\r");
            const size_t last = text.find_last_not_of(" \t\r");
            return first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
        };
        const std::string key = trim(line.substr(0, equals));
        const std::string value = trim(line.substr(equals + 1));
        // The first line of a key counts and later ones are left alone, so a file holding a section more than once
        // keeps the values listed first. WriteConfigValue changes every copy.
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
        if (key == kLightingChosenKey || ApplySetting(s.Config, key, value)) seen.push_back(key);
    }
    in.close();
#if defined(_WIN32)
    const bool lightingChosenListed = std::find(seen.begin(), seen.end(), kLightingChosenKey) != seen.end();
    const bool lightingTurnedOff = !lightingChosenListed && (s.Config.EnhancedLighting || s.Config.Shadows);
    if (lightingTurnedOff) s.Config.EnhancedLighting = s.Config.Shadows = false;
#else
    const bool lightingChosenListed = true;   // The PC's alone
#endif
    s.Saved = s.Config;   // the file's values (the environment overrides below are this run's only)
    s.AtStart = s.Config;
    // Each section is known by one of its keys: an older file lacks it
    const auto listed = [&seen](const char* key) { return std::find(seen.begin(), seen.end(), key) != seen.end(); };
    const bool lowerScreenListed = listed("lower_screen"), canvasListed = listed("stereo"),
               hudListed = listed("hud_panel"), lateListed = listed("late_head"),
               smoothnessListed = listed("headset_rate"), capListed = listed("frame_rate_cap"),
               menuListed = listed("menu_distance"), headListed = listed("game_camera_head"),
               cinemaListed = listed("cinema"), handsListed = listed("left_handed"), hudShownListed = listed("aim_reticle"),
               vertexLightingListed = listed("vr_vertex_lighting"),
               stalfosPoiseListed = listed("stalfos_poise"),
               contactHapticsListed = listed("contact_haptics"),
               trialShieldRecoilListed = listed("trial_shield_recoil"),
               combatListed = listed("hand_throw") || listed("spin_turn"), climbListed = listed("hand_climb"),
               roomListed = listed("room_scale"), lockOnListed = listed("lock_on"),
               hudLayerListed = listed("hud_layer"), lightingListed = listed("vr_lighting") || listed("vr_shadows"),
               foveationListed = listed("foveation"), adaptiveListed = listed("adaptive_rate"),
               questListed = listed("cpu_level"), titleListed = listed("title_3d"),
               climbViewListed = listed("climb_back"), worldScaleListed = listed("world_scale"),
               daySpeedListed = listed("day_speed"),
               wheelListed = listed("wheel_opacity"), wheelHoldListed = listed("wheel_hold"),
               throwListed = listed("throw_gain"), dynamicListed = listed("dynamic_resolution"),
               wristMapListed = listed("wrist_map"), wristLiftListed = listed("wrist_left_lift"), steadinessListed = listed("hand_smoothing"),
               soundListed = listed("sound_music"), areaNameListed = listed("area_name_size");
#if defined(_WIN32)
    const bool hdTexturesListed = listed("hd_textures"), models3dListed = listed("models_3d");
    const bool musicFilesListed = listed("music_2026");
#else
    const bool hdTexturesListed = true, models3dListed = true;   // The PC's alone: no line in a standalone headset's file
#endif
    if (!hdTexturesListed || !models3dListed || !lightingChosenListed ||
        !lowerScreenListed || !canvasListed || !hudListed || !lateListed || !smoothnessListed || !capListed || !menuListed || !headListed ||
        !cinemaListed || !handsListed || !hudShownListed || !combatListed || !vertexLightingListed ||
        !listed("market_culling") || !listed("motion_reuse") || !listed("riding_stamina") ||
        !stalfosPoiseListed || !contactHapticsListed || !listed("grab_cue") || !listed("fishing_reverse_reel") ||
        !listed("red_ganondorf_blood") || !listed("field_enemies") || !listed("king_zora_speed") ||
        !listed("dialogue_position") || !listed("dialogue_size") || !listed("bottle_trigger") || !listed("show_body") || !listed("show_arms") ||
        !trialShieldRecoilListed || !climbListed || !roomListed ||
        !lockOnListed || !hudLayerListed || !lightingListed || !foveationListed || !adaptiveListed ||
        !questListed || !titleListed || !climbViewListed || !worldScaleListed || !daySpeedListed ||
        !wheelListed || !wheelHoldListed || !throwListed || !dynamicListed || !wristMapListed || !wristLiftListed || !steadinessListed || !soundListed || !areaNameListed) {   // an older file: add the sections it lacks
        std::ofstream out(path, std::ios::app);
        if (out && !canvasListed) out << CanvasSettingsText();
        if (out && !lowerScreenListed) out << kLowerScreenSettingsText;
        if (out && !hudListed) out << kHudSettingsText;
        if (out && !lateListed) out << kLateHeadSettingsText;
        if (out && !smoothnessListed) out << kSmoothnessSettingsText;
        if (out && !capListed) out << FrameCapSettingsText();
        if (out && !menuListed) out << kMenuSettingsText;
        if (out && !headListed) out << kHeadSettingsText;
        if (out && !cinemaListed) out << kCinemaSettingsText;
        if (out && !handsListed) out << kHandsSettingsText;
        if (out && !hudShownListed) out << kHudShownSettingsText;
        if (out && !combatListed) out << kCombatSettingsText;
        if (out && !listed("market_culling")) out << kMarketCullText;
        if (out && !listed("motion_reuse")) out << kMotionReuseText;
        if (out && !vertexLightingListed) out << kVertexLightingText;
        if (out && !stalfosPoiseListed) out << kStalfosPoiseText;
        if (out && !contactHapticsListed) out << kContactHapticsText;
        if (out && !listed("grab_cue")) out << kGrabCueText;
        if (out && !listed("red_ganondorf_blood")) out << kBloodText;
        if (out && !listed("field_enemies")) out << kFieldAdditionsText;
        if (out && !listed("king_zora_speed")) out << kKingZoraText;
        if (out && !listed("dialogue_position")) out << kDialogueText;
        if (out && !listed("dialogue_size")) out << kDialogueLookText;
        if (out && !listed("bottle_trigger")) out << kBottleTriggerText;
        if (out && !listed("show_body")) out << kShowBodyText;
        if (out && !listed("show_arms")) out << kShowArmsText;
        if (out && !listed("fishing_reverse_reel")) out << kReverseReelText;
        if (out && !trialShieldRecoilListed) out << kTrialShieldRecoilText;
        if (out && !climbListed) out << kClimbSettingsText;
        if (out && !roomListed) out << kRoomScaleSettingsText;
        if (out && !lockOnListed) out << kLockOnSettingsText;
        if (out && !hudLayerListed) out << kHudLayerSettingsText;
        if (out && !lightingListed) out << kLightingSettingsText;
        if (out && !foveationListed) out << kFoveationSettingsText;
        if (out && !adaptiveListed) out << kAdaptiveRateSettingsText;
        if (out && !dynamicListed) out << DynamicResolutionSettingsText();
        if (out && !questListed) out << QuestSettingsText();
        if (out && !titleListed) out << kTitleSettingsText;
        if (out && !climbViewListed) out << kClimbViewSettingsText;
        if (out && !worldScaleListed) out << kWorldScaleSettingsText;
        if (out && !daySpeedListed) out << kDaySpeedSettingsText;
        if (out && !wheelListed) out << kWheelSettingsText;
        if (out && !wheelHoldListed) out << kWheelHoldSettingsText;
        if (out && !throwListed) out << kThrowSettingsText;
        if (out && !listed("riding_stamina")) out << kRidingStaminaText;
        if (out && !wristMapListed) out << kWristMapSettingsText;
        if (out && !wristLiftListed) out << kWristLiftSettingsText;
        if (out && !steadinessListed) out << kHandSteadinessSettingsText;
        if (out && !soundListed) out << kSoundSettingsText;
        if (out && !areaNameListed) out << kAreaNameSettingsText;
#if defined(_WIN32)
        if (out && !hdTexturesListed) out << kHdTexturesSettingsText;
        if (out && !musicFilesListed) out << kMusicFilesSettingsText;
        if (out && !models3dListed) out << kModels3dSettingsText;
        if (out && !lightingChosenListed) out << kLightingChosenText;
#endif
    }
#if defined(_WIN32)
    if (lightingTurnedOff) {
        WriteConfigSwitch("vr_lighting", false);
        WriteConfigSwitch("vr_shadows", false);
        Log("settings: vr_lighting and vr_shadows turned off once (an older version's default)");
    }
#endif
    if (const char* foveation = std::getenv("TRIAEVUM_VR_FOVEATION"))
        s.Config.Foveation = std::clamp(static_cast<int>(std::strtol(foveation, nullptr, 10)), 0, 3);
    if (const char* msaa = std::getenv("TRIAEVUM_VR_MSAA")) (void)ApplySetting(s.Config, "vr_msaa", msaa);
    if (const char* aa = std::getenv("TRIAEVUM_VR_AA")) (void)ApplySetting(s.Config, "vr_aa", aa);
    if (const char* market = std::getenv("TRIAEVUM_VR_MARKET_CLUSTERS"))
        (void)ApplySetting(s.Config, "market_culling", market);
    if (const char* motion = std::getenv("TRIAEVUM_VR_MOTION_REUSE"))
        (void)ApplySetting(s.Config, "motion_reuse", motion);
    Log("performance at startup: Market culling %d, SpaceWarp reuse %d", int(s.Config.MarketCulling), int(s.Config.MotionReuse));
    if (const char* warp = std::getenv("TRIAEVUM_VR_SPACEWARP")) (void)ApplySetting(s.Config, "spacewarp", warp);
    if (const char* sound3d = std::getenv("TRIAEVUM_VR_SOUND_3D")) (void)ApplySetting(s.Config, "sound_3d", sound3d);
    s.LockOn.store(s.Config.LockOn);
    s.HudLayer.store(s.Config.HudLayer);
    s.VertexLighting.store(s.Config.VertexLighting);
    s.EnhancedLighting.store(s.Config.EnhancedLighting);
    if (const char* rate = std::getenv("TRIAEVUM_VR_HEADSET_RATE")) s.Config.HeadsetRate = std::strcmp(rate, "0") != 0;
    if (const char* head = std::getenv("TRIAEVUM_VR_GAME_CAMERA_HEAD")) s.Config.GameCameraHead = std::strcmp(head, "0") != 0;
    if (const char* cinema = std::getenv("TRIAEVUM_VR_CINEMA")) s.Config.Cinema = std::strcmp(cinema, "0") != 0;
    if (const char* late = std::getenv("TRIAEVUM_VR_LATE_HEAD")) s.Config.LateHead = std::strcmp(late, "0") != 0;
    // Developer tests only: the third-person views are in no menu or vr.cfg
    if (const char* view = std::getenv("TRIAEVUM_VR_VIEW"))
        s.Config.View = std::strcmp(view, "camera") == 0 ? ViewMode::Camera
                      : std::strcmp(view, "first_person") == 0 ? ViewMode::FirstPerson : ViewMode::Yaw;
    if (const char* scale = std::getenv("TRIAEVUM_VR_UNITS_PER_METRE"))
        s.Config.UnitsPerMetre = std::clamp(std::strtof(scale, nullptr), 0.0F, 1000.0F);
    Log("settings: view %s, %.0f units per metre, positional %d, fov scale %.2f; lower screen %s, %.2f m wide, "
        "offset %.2f, %.2f, %.2f, %d quarter turns",
        s.Config.View == ViewMode::Camera ? "camera" : s.Config.View == ViewMode::FirstPerson ? "first person" : "yaw",
        s.Config.UnitsPerMetre,
        int(s.Config.Positional), s.Config.FovScale,
        s.Config.LowerScreen == LowerScreenAnchor::Off ? "off" : s.Config.LowerScreen == LowerScreenAnchor::Head ? "below the view" : "on the left wrist",
        s.Config.LowerScreenWidth, s.Config.LowerScreenOffset[0], s.Config.LowerScreenOffset[1],
        s.Config.LowerScreenOffset[2], s.Config.LowerScreenRotation);
    if (s.Config.HudPanel)
        Log("settings: HUD on a panel %.1f m ahead, %.1f m wide", s.Config.HudDistance, s.Config.HudWidth);
    if (s.Config.Cinema)
        Log("settings: the title, file select and cutscenes on a cinema screen %.1f m ahead, %.1f m wide, 3D %.2f "
            "(the title and file select %s)",
            s.Config.CinemaDistance, s.Config.CinemaWidth, s.Config.CinemaDepth, s.Config.TitleStereo ? "too" : "flat");
    Log("settings: late head look %s", s.Config.LateHead ? "on (the eyes take the head's pose as they are drawn)"
                                                         : "off (the pose of the game's camera update)");
    if (s.Config.GameCameraHead)
        Log("settings: the game's camera follows the head (game_camera_head = 1)");
    else
        Log("settings: the head is applied to every draw as the eyes are drawn; the game's camera has none, its "
            "culling widened %.1fx", s.Config.CullWidening);
    Log("settings: %s (at most %u a second); in VR ambient occlusion %s, reflections %s, grass %s, "
        "per-pixel lighting %s, shadows %s, foveation %d",
        s.Config.HeadsetRate ? "the game interpolated to the headset's refresh rate" : "30 pictures per second",
        s.Config.FrameRateCap,
        s.Config.AmbientOcclusion ? "on" : "off", s.Config.Reflections ? "on" : "off", s.Config.Grass ? "on" : "off",
        s.Config.EnhancedLighting ? "on" : "off", s.Config.Shadows ? "on" : "off", s.Config.Foveation);
    if (s.Config.SpaceWarpHz != 0U)
        Log("settings: Application SpaceWarp asked for - the headset at %u Hz, the game drawing %u a second (if the "
            "headset offers it; held there - TRIAEVUM_VR_SPACEWARP_STEPS=1: lower rates in turn, to 72 Hz, while that is "
            "not kept)", s.Config.SpaceWarpHz,
            s.Config.SpaceWarpHz / 2U);
}

void QuaternionFromYawPitch(float yaw, float pitch, float out[4]) {
    // yaw about +y (positive turns left, as OpenXR's right-handed y-up space), then pitch about +x
    const float cy = std::cos(yaw * 0.5F), sy = std::sin(yaw * 0.5F);
    const float cp = std::cos(pitch * 0.5F), sp = std::sin(pitch * 0.5F);
    out[0] = cy * sp;
    out[1] = sy * cp;
    out[2] = -sy * sp;
    out[3] = cy * cp;
}

// The fake head's step mode (TRIAEVUM_VR_FAKE_STEP): dumps (TRIAEVUM_VR_DUMP) the first picture
// whose late look turned it by more than 5 degrees ("late": drawn by the game before the turn),
// then one drawn after the turn ("steady") 0.6 s later. Both should face the same way.
void NoteFakeLateLook(const float turn[4], std::chrono::steady_clock::time_point start);

void FakeHeadAt(float t, HeadState* out) {
    // TRIAEVUM_VR_FAKE_STEP=<degrees>: the head turns that far left and back every 1.5 s, at once
    // (tests of the late look: a frame the game drew before a turn is drawn after it)
    static const float step = [] {
        const char* value = std::getenv("TRIAEVUM_VR_FAKE_STEP");
        return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
    }();
    const bool stepped = step != 0.0F;
    // TRIAEVUM_VR_FAKE_TURN="<seconds>:<degrees>": from then on the head is turned that far left in
    // the room (the player turned round bodily; tests of the view on arriving somewhere)
    static const std::pair<float, float> turn = [] {
        std::pair<float, float> parsed{0.0F, 0.0F};
        const char* value = std::getenv("TRIAEVUM_VR_FAKE_TURN");
        if (value == nullptr || std::sscanf(value, "%f:%f", &parsed.first, &parsed.second) != 2) parsed = {0.0F, 0.0F};
        return parsed;
    }();
    // TRIAEVUM_VR_FAKE_SPIN="<seconds>:<degrees>:<period>": from then on the head turns that far left
    // every period, held still between (a look all round from one spot, a picture each step)
    static const std::array<float, 3> spin = [] {
        std::array<float, 3> parsed{0.0F, 0.0F, 1.0F};
        const char* value = std::getenv("TRIAEVUM_VR_FAKE_SPIN");
        if (value == nullptr || std::sscanf(value, "%f:%f:%f", &parsed[0], &parsed[1], &parsed[2]) != 3 || parsed[2] <= 0.0F)
            parsed = {0.0F, 0.0F, 1.0F};
        return parsed;
    }();
    const float spun = spin[1] != 0.0F && t >= spin[0] ? std::floor((t - spin[0]) / spin[2]) * spin[1] * kRadians : 0.0F;
    const float turned = spun + (turn.second != 0.0F && t >= turn.first ? turn.second * kRadians : 0.0F);
    const float yaw = turned + (stepped ? (static_cast<int>(t / 1.5F) % 2 != 0 ? step * kRadians : 0.0F)
                                        : 30.0F * kRadians * std::sin(t * 2.0F * kPi / 8.0F));
    // TRIAEVUM_VR_FAKE_PITCH="<degrees>": with TRIAEVUM_VR_FAKE_STEP, the head looks that far up
    // (negative: down) instead of level
    static const float fakePitch = [] {
        const char* value = std::getenv("TRIAEVUM_VR_FAKE_PITCH");
        return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
    }();
    const float pitch = stepped ? fakePitch * kRadians : 12.0F * kRadians * std::sin(t * 2.0F * kPi / 11.0F);
    QuaternionFromYawPitch(yaw, pitch, out->Head.Orientation);
    // TRIAEVUM_VR_FAKE_ROLL="<degrees>:<period>": the head also rolls that far each way about its view axis
    // (positive first: the top of the head to the left), a sine of that period in seconds
    static const std::pair<float, float> roll = [] {
        std::pair<float, float> parsed{0.0F, 1.0F};
        const char* value = std::getenv("TRIAEVUM_VR_FAKE_ROLL");
        if (value == nullptr || std::sscanf(value, "%f:%f", &parsed.first, &parsed.second) != 2 || !(parsed.second > 0.0F))
            parsed = {0.0F, 1.0F};
        return parsed;
    }();
    if (roll.first != 0.0F) {
        const float angle = roll.first * kRadians * std::sin(t * 2.0F * kPi / roll.second);
        const float c = std::cos(angle * 0.5F), s = std::sin(angle * 0.5F);
        float* q = out->Head.Orientation;
        const float x = q[0], y = q[1], z = q[2], w = q[3];
        q[0] = x * c + y * s, q[1] = y * c - x * s, q[2] = z * c + w * s, q[3] = w * c - z * s;
    }
    out->Head.Position[0] = stepped ? 0.0F : 0.05F * std::sin(t * 2.0F * kPi / 6.0F);
    out->Head.Position[1] = 0.0F;
    out->Head.Position[2] = 0.0F;
    // TRIAEVUM_VR_FAKE_LEAN="<seconds>:<metres>": from then on the head leans that far forward
    // (tests of the view's walls); a negative distance crouches instead
    static const std::pair<float, float> lean = [] {
        const char* value = std::getenv("TRIAEVUM_VR_FAKE_LEAN");
        char* end = nullptr;
        const float at = value != nullptr ? std::strtof(value, &end) : 0.0F;
        if (value == nullptr || end == value || *end != ':') return std::pair<float, float>{0.0F, 0.0F};
        return std::pair<float, float>{at, std::strtof(end + 1, nullptr)};
    }();
    if (lean.second != 0.0F && t >= lean.first) {
        if (lean.second > 0.0F) out->Head.Position[2] = -lean.second;
        else out->Head.Position[1] = lean.second;
    }
    // TRIAEVUM_VR_FAKE_WALK="<seconds>:<metres>:<seconds>": from then the head walks that far forward
    // in the room at an even pace over the last time (tests of room-scale); negative: backwards
    static const std::array<float, 3> walk = [] {
        std::array<float, 3> parsed{0.0F, 0.0F, 1.0F};
        const char* value = std::getenv("TRIAEVUM_VR_FAKE_WALK");
        if (value == nullptr || std::sscanf(value, "%f:%f:%f", &parsed[0], &parsed[1], &parsed[2]) != 3 ||
            !(parsed[2] > 0.0F))
            parsed = {0.0F, 0.0F, 1.0F};
        return parsed;
    }();
    if (walk[1] != 0.0F && t >= walk[0]) out->Head.Position[2] -= walk[1] * std::min(1.0F, (t - walk[0]) / walk[2]);
    // TRIAEVUM_VR_FAKE_RISE="<seconds>:<metres>": from then the head is that far up (with TRIAEVUM_VR_FAKE_PITCH
    // -89: a plan of the place from above, in the game's own drawing)
    static const std::pair<float, float> rise = [] {
        const char* value = std::getenv("TRIAEVUM_VR_FAKE_RISE");
        float at = 0.0F, metres = 0.0F;
        if (value == nullptr || std::sscanf(value, "%f:%f", &at, &metres) != 2) return std::pair<float, float>{0.0F, 0.0F};
        return std::pair<float, float>{at, metres};
    }();
    if (rise.second != 0.0F && t >= rise.first) out->Head.Position[1] += rise.second;
    // TRIAEVUM_VR_FAKE_FOV "outer,inner,up,down" degrees: the eyes' own, mirrored - "54,40,44,55" is
    // the Quest 3's - else the same symmetric view for both
    static const std::array<float, 4> fakeFov = [] {
        std::array<float, 4> f{50.0F, 50.0F, 45.0F, 50.0F};
        if (const char* value = std::getenv("TRIAEVUM_VR_FAKE_FOV"))
            if (std::sscanf(value, "%f,%f,%f,%f", &f[0], &f[1], &f[2], &f[3]) != 4) f = {50.0F, 50.0F, 45.0F, 50.0F};
        return f;
    }();
    out->Eyes[0] = {-fakeFov[0] * kRadians, fakeFov[1] * kRadians, fakeFov[2] * kRadians, -fakeFov[3] * kRadians};
    out->Eyes[1] = {-fakeFov[1] * kRadians, fakeFov[0] * kRadians, fakeFov[2] * kRadians, -fakeFov[3] * kRadians};
    out->DisplayTime = 0;
    out->Serial = static_cast<uint64_t>(t * 1000.0F) + 1U;
    out->Valid = true;
}

void FakeHead(HeadState* out) {
    FakeHeadAt(std::chrono::duration<float>(std::chrono::steady_clock::now() - S().FakeStart).count(), out);
}

// The fake hands' overhead blow (slam): 0 raised, 1 down - brought down from 1.0 s to 1.25 s of every 2 s
// (smoothstep, about 5 m/s at the hand), held to 1.4 s, raised again by 1.9 s
float FakeSlamAt(double time) {
    const double phase = std::fmod(time, 2.0);
    double u = phase < 1.0 ? 0.0 : phase < 1.25 ? (phase - 1.0) / 0.25 : phase < 1.4 ? 1.0 : phase < 1.9 ? 1.0 - (phase - 1.4) / 0.5 : 0.0;
    u = u * u * (3.0 - 2.0 * u);
    return static_cast<float>(u);
}

// The title's own hooks on the hands (SetFakeHandTest, SetLateHandsFilter).
std::atomic<FakeHandTest> gFakeHandTest{nullptr};
std::atomic<LateHandsFilter> gLateHandsFilter{nullptr};
std::atomic<LateGripFilter> gLateGripFilter{nullptr};

// The fake hands (TRIAEVUM_VR_FAKE_HANDS = swing, stab, chop, wheel or still): both hands in front of
// the fake head (along its heading), the dominant one striking every 2 s at about 4 m/s
// (swing: right to left, stab: forward, chop: downward) and coming back slowly.
bool FakeHandAt(int hand, double t, HandSample* out) {
    // TRIAEVUM_VR_FAKE_HANDS=<pattern> or "<pattern>@<seconds>:<pattern>" (the second from then on)
    struct Patterns {
        std::string First, Second;
        double SwitchAt = 1.0e30;
    };
    static const Patterns patterns = [] {
        Patterns out;
        const char* text = std::getenv("TRIAEVUM_VR_FAKE_HANDS");
        if (text == nullptr) return out;
        const std::string value = text;
        const size_t at = value.find('@'), colon = value.find(':');
        if (at == std::string::npos || colon == std::string::npos || colon < at) {
            out.First = value;
            return out;
        }
        out.First = value.substr(0, at);
        out.SwitchAt = std::strtod(value.c_str() + at + 1, nullptr);
        out.Second = value.substr(colon + 1);
        return out;
    }();
    const char* const pattern = (t < patterns.SwitchAt ? patterns.First : patterns.Second).c_str();
    if (*pattern == '\0') return false;
    const bool drawPattern = std::strcmp(pattern, "draw") == 0;
    // The bowfront and bowside patterns: the bow held still at eye level 32 cm ahead, seen from its string's
    // side or turned a quarter so its shot points right.
    const bool bowFront = std::strcmp(pattern, "bowfront") == 0, bowSide = std::strcmp(pattern, "bowside") == 0;
    HeadState head;
    FakeHeadAt(static_cast<float>(t), &head);
    const float* q = head.Head.Orientation;
    const float forwardX = -2.0F * (q[0] * q[2] + q[3] * q[1]);
    const float forwardZ = -(1.0F - 2.0F * (q[0] * q[0] + q[1] * q[1]));
    // TRIAEVUM_VR_FAKE_HANDS_YAW="<degrees>": the hands' whole pattern turned that far left about the
    // head (negative: right) - a drawn bow seen side-on from the eyes, which look on ahead
    static const float handsYaw = [] {
        const char* value = std::getenv("TRIAEVUM_VR_FAKE_HANDS_YAW");
        return value != nullptr ? std::strtof(value, nullptr) * 0.0174532925F : 0.0F;
    }();
    const float yaw = std::atan2(-forwardX, -forwardZ) + handsYaw;
    const auto offsetAt = [&](double time, float offset[3]) {
        const bool dominant = hand == (CurrentSettings().LeftHanded ? kLeftHand : kRightHand);
        offset[0] = dominant ? 0.22F : -0.20F, offset[1] = -0.30F, offset[2] = -0.30F;
        if (bowFront || bowSide) {
            if (dominant) offset[0] = 0.30F, offset[1] = -0.70F, offset[2] = 0.10F;
            else offset[0] = 0.0F, offset[1] = -0.02F, offset[2] = -0.32F;
            return;
        }
        if (drawPattern) {
            // A bow's draw (the off hand holds it out, its grip turned so the bow points ahead):
            // the string hand at its rest (13 cm behind the grip) from 0 s, drawn back 47 cm from
            // 2 s to 3 s of every 6 s, held until 6 s
            offset[0] = -0.10F, offset[1] = -0.12F, offset[2] = -0.55F;
            if (dominant) {
                const double phase = std::fmod(time, 6.0);
                const double u = phase < 2.0 ? 0.0 : phase < 3.0 ? phase - 2.0 : 1.0;
                offset[2] += 0.13F + 0.47F * static_cast<float>(u * u * (3.0 - 2.0 * u));
            }
            return;
        }
        if (std::strcmp(pattern, "twohand") == 0) {
            // Both hands on one hilt: the sword hand ahead, the other 12 cm below it (the Biggoron Sword)
            if (dominant) offset[0] = 0.05F, offset[1] = -0.18F, offset[2] = -0.38F;
            else offset[0] = 0.01F, offset[1] = -0.30F, offset[2] = -0.36F;
            return;
        }
        if (std::strcmp(pattern, "at") == 0 || std::strcmp(pattern, "atthrow") == 0) {
            // Each hand where TRIAEVUM_VR_FAKE_HAND_AT="lx,ly,lz;rx,ry,rz" puts it (metres along the heading: x right,
            // y up, z back); atthrow: both thrown forward and up together (0.80 m ahead, 0.35 m up) from 1.0 s to
            // 1.15 s of every 2 s, back by 1.9 s
            static const std::array<float, 6> at = [] {
                std::array<float, 6> v{-0.20F, -0.30F, -0.30F, 0.22F, -0.30F, -0.30F};
                if (const char* text = std::getenv("TRIAEVUM_VR_FAKE_HAND_AT"))
                    (void)std::sscanf(text, "%f,%f,%f;%f,%f,%f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]);
                return v;
            }();
            // TRIAEVUM_VR_FAKE_HAND_AT_FIRST="lx,ly,lz;rx,ry,rz@<seconds>": those places until then (a reach down first)
            static const std::array<float, 7> first = [] {
                std::array<float, 7> v{0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, -1.0F};
                if (const char* text = std::getenv("TRIAEVUM_VR_FAKE_HAND_AT_FIRST"))
                    (void)std::sscanf(text, "%f,%f,%f;%f,%f,%f@%f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]);
                return v;
            }();
            const int side = hand == kRightHand ? 3 : 0;
            const float* place = time < first[6] ? first.data() : at.data();
            offset[0] = place[side], offset[1] = place[side + 1], offset[2] = place[side + 2];
            // TRIAEVUM_VR_FAKE_HAND_SEQ="lx,ly,lz;rx,ry,rz@<seconds>/...": from each time those places, moved there
            // from the last over 1.5 s (smoothly; slow enough not to read as a throw)
            static const std::vector<std::array<float, 7>> sequence = [] {
                std::vector<std::array<float, 7>> out;
                const char* text = std::getenv("TRIAEVUM_VR_FAKE_HAND_SEQ");
                for (std::string rest = text != nullptr ? text : ""; !rest.empty();) {
                    const size_t end = std::min(rest.find('/'), rest.size());
                    std::array<float, 7> v{};
                    if (std::sscanf(rest.substr(0, end).c_str(), "%f,%f,%f;%f,%f,%f@%f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5],
                                    &v[6]) == 7)
                        out.push_back(v);
                    rest = end < rest.size() ? rest.substr(end + 1U) : std::string();
                }
                return out;
            }();
            // ... with TRIAEVUM_VR_FAKE_HAND_SEQ_FROM_EVENT=1 the times count from an event's (FakeHandSequenceFrom: a lift)
            static const bool fromEvent = std::getenv("TRIAEVUM_VR_FAKE_HAND_SEQ_FROM_EVENT") != nullptr;
            const float origin = fromEvent ? gFakeHandSequenceFrom.load() : 0.0F;
            const double since = origin >= 0.0F ? time - origin : -1.0e30;
            for (size_t i = 0; i < sequence.size() && since >= sequence[i][6]; ++i) {
                const double u = i == 0U ? 1.0 : std::clamp((since - sequence[i][6]) / 1.5, 0.0, 1.0);
                const float k = static_cast<float>(u * u * (3.0 - 2.0 * u));
                const float* from = i == 0U ? sequence[0].data() : sequence[i - 1U].data();
                for (int axis = 0; axis < 3; ++axis)
                    offset[axis] = from[side + axis] + (sequence[i][side + axis] - from[side + axis]) * k;
            }
            if (pattern[2] == 't') {
                const double phase = std::fmod(time, 2.0);
                double k = 0.0;
                if (phase >= 1.0 && phase < 1.15) {
                    const double u = (phase - 1.0) / 0.15;
                    k = u * u * (3.0 - 2.0 * u);
                } else if (phase >= 1.15 && phase < 1.9) {
                    k = 1.0 - (phase - 1.15) / 0.75;
                }
                offset[1] += 0.35F * static_cast<float>(k), offset[2] -= 0.80F * static_cast<float>(k);
            }
            return;
        }
        if (std::strcmp(pattern, "raised") == 0) {
            // Both hands raised over the head, a little ahead (a person carried overhead)
            offset[0] = dominant ? 0.18F : -0.18F, offset[1] = 0.22F, offset[2] = -0.12F;
            return;
        }
        if (std::strcmp(pattern, "feet") == 0) {
            // Both hands down at the feet (with TRIAEVUM_VR_FAKE_LEAN's crouch: the boots gesture)
            offset[0] = dominant ? 0.15F : -0.15F, offset[1] = -0.65F, offset[2] = -0.25F;
            return;
        }
        if (std::strcmp(pattern, "away") == 0) {
            // Both hands up behind the head: out of a view straight down (TRIAEVUM_VR_FAKE_RISE's plans)
            offset[0] = dominant ? 0.15F : -0.15F, offset[1] = 0.40F, offset[2] = 0.50F;
            return;
        }
        if (std::strcmp(pattern, "shield") == 0) {
            // The off hand up in front of the chest, its shield facing ahead (turned below).
            // TRIAEVUM_VR_FAKE_OFF_AT="x,y,z" (metres, along the heading) puts it elsewhere: held out to
            // see what it holds
            if (!dominant) offset[0] = 0.0F, offset[1] = -0.15F, offset[2] = -0.25F;
            if (const char* at = std::getenv("TRIAEVUM_VR_FAKE_OFF_AT"); at != nullptr && !dominant)
                (void)std::sscanf(at, "%f,%f,%f", &offset[0], &offset[1], &offset[2]);
            // PC regression only, a short advance and a slower return of the tracked off-hand.
            static const bool push = std::getenv("TRIAEVUM_VR_FAKE_SHIELD_PUSH") != nullptr;
            if (push && !dominant) {
                const double p = std::fmod(time, 0.6);
                offset[2] -= 0.14F * static_cast<float>(p < 0.14 ? p / 0.14 : (0.6 - p) / 0.46);
            }
            return;
        }
        if (std::strcmp(pattern, "ownshoulder") == 0) {
            // The off hand reached over its own shoulder (the left one, right-handed): the bow's slot
            if (!dominant) offset[0] = CurrentSettings().LeftHanded ? 0.18F : -0.18F, offset[1] = -0.10F, offset[2] = 0.15F;
            return;
        }
        if (std::strcmp(pattern, "ocarina") == 0) {
            // The off hand held to the mouth (7 cm below and 12 cm in front of the eyes): the Ocarina
            if (!dominant) offset[0] = 0.0F, offset[1] = -0.07F, offset[2] = -0.12F;
            return;
        }
        if (!dominant || std::strcmp(pattern, "still") == 0) return;
        if (std::strcmp(pattern, "mouth") == 0) {
            // A drink: the hand ahead, then (2 s to 4 s of every 4 s) at the mouth - its bottle's
            // mouth, 10 cm along the grip's -z, 7 cm below and 10 cm before the eyes
            // (moved there over half a second, from 1.5 s, and back from 3.5 s: no tracking jump)
            const double phase = std::fmod(time, 4.0);
            double u = phase < 1.5 ? 0.0 : phase < 2.0 ? (phase - 1.5) / 0.5 : phase < 3.5 ? 1.0 : 1.0 - (phase - 3.5) / 0.5;
            u = u * u * (3.0 - 2.0 * u);
            const float k = static_cast<float>(u);
            offset[0] += (0.0F - offset[0]) * k, offset[1] += (-0.07F - offset[1]) * k, offset[2] += (0.0F - offset[2]) * k;
            return;
        }
        if (std::strcmp(pattern, "pour") == 0) {
            // A pour: the hand ahead (upright, turned over from 1 s: the orientation below), shaken
            // 8 cm sideways at 3 Hz from 1.5 s, of every 4 s
            const double phase = std::fmod(time, 4.0);
            if (phase >= 1.5) offset[0] += 0.08F * static_cast<float>(std::sin((phase - 1.5) * 6.0 * 3.14159265358979));
            return;
        }
        if (std::strcmp(pattern, "pull") == 0) {
            // A climbing pull: the hand down at 0.5 m/s, back up every 4 s
            offset[0] = 0.20F, offset[1] = 0.30F - 0.50F * static_cast<float>(std::fmod(time, 4.0)), offset[2] = -0.35F;
            return;
        }
        if (std::strcmp(pattern, "shoulder") == 0) {
            // The hand over the shoulder, behind the head
            offset[0] = 0.10F, offset[1] = -0.05F, offset[2] = 0.15F;
            return;
        }
        if (std::strcmp(pattern, "offshoulder") == 0) {
            // The hand reached over the other shoulder (the left one, right-handed): the bow's slot
            offset[0] = CurrentSettings().LeftHanded ? 0.18F : -0.18F, offset[1] = -0.10F, offset[2] = 0.12F;
            return;
        }
        if (std::strcmp(pattern, "floor") == 0 || std::strcmp(pattern, "floorchild") == 0) {
            // The hand down at the floor ahead (an adult Link's eyes are about 1.4 m up, a child's 0.95)
            offset[0] = 0.15F, offset[1] = pattern[5] == 'c' ? -0.80F : -1.30F, offset[2] = -0.45F;
            return;
        }
        if (std::strncmp(pattern, "wheel", 5) == 0) {
            // The item wheel's right (wheel), top (wheelup) or left (wheelleft) slot: 0.14 m from 1 s
            // to 2 s of every 4 s, back from 3 s
            const double phase = std::fmod(time, 4.0);
            const double u = phase < 1.0 ? 0.0 : phase < 2.0 ? phase - 1.0 : phase < 3.0 ? 1.0 : 4.0 - phase;
            const bool up = std::strcmp(pattern, "wheelup") == 0, leftward = std::strcmp(pattern, "wheelleft") == 0;
            const bool down = std::strcmp(pattern, "wheeldown") == 0;   // The bottom slot
            offset[up || down ? 1 : 0] += (leftward || down ? -0.14F : 0.14F) * static_cast<float>(u * u * (3.0 - 2.0 * u));
            return;
        }
        if (std::strncmp(pattern, "slam", 4) == 0) {
            // An overhead blow (the Megaton Hammer's ground shake): the hand over the head, brought down to the
            // floor ahead (slam: 0.6 m above it for an adult's eyes 1.4 m up; slamshort 0.85 m), the grip pitched
            // with it (below: up and back at rest, ahead and 55 degrees down at the bottom)
            const float k = FakeSlamAt(time);
            const float low = std::strcmp(pattern, "slamshort") == 0 ? -0.55F : -0.80F;
            offset[0] = 0.18F, offset[1] = 0.10F + (low - 0.10F) * k, offset[2] = -0.05F - 0.40F * k;
            return;
        }
        const double phase = std::fmod(time, 2.0);
        // The stroke from 1.0 s to 1.15 s (smoothstep), back from 1.15 s to 1.9 s
        double k = 0.0;
        if (phase >= 1.0 && phase < 1.15) {
            const double u = (phase - 1.0) / 0.15;
            k = u * u * (3.0 - 2.0 * u);
        } else if (phase >= 1.15 && phase < 1.9) {
            k = 1.0 - (phase - 1.15) / 0.75;
        }
        const float f = static_cast<float>(k);
        if (std::strcmp(pattern, "stab") == 0) {
            offset[2] = -0.15F - 0.45F * f;
        } else if (std::strcmp(pattern, "chop") == 0) {
            offset[1] = 0.15F - 0.60F * f, offset[2] = -0.45F;
        } else {   // swing
            offset[0] = 0.35F - 0.65F * f, offset[2] = -0.40F;
        }
    };
    const auto place = [&](double time, float position[3]) {
        float offset[3];
        offsetAt(time, offset);
        const float c = std::cos(yaw), sn = std::sin(yaw);
        // The head's yaw turns the offset (x right, z back); OpenXR's yaw is about +y
        position[0] = head.Head.Position[0] + c * offset[0] + sn * offset[2];
        position[1] = head.Head.Position[1] + offset[1];
        position[2] = head.Head.Position[2] - sn * offset[0] + c * offset[2];
    };
    HandSample sample;
    place(t, sample.Grip.Position);
    float before[3], after[3];
    place(t - 0.004, before);
    place(t + 0.004, after);
    for (int axis = 0; axis < 3; ++axis) sample.Velocity[axis] = (after[axis] - before[axis]) / 0.008F;
    // The grip turned with the head's heading (its -z along the heading, +y up); the draw's bow hand
    // pitched a quarter turn more (its -y, the bow's shot, along the heading)
    const bool bowHand = (drawPattern || bowFront || bowSide) && hand != (CurrentSettings().LeftHanded ? kLeftHand : kRightHand);
    // The shield pattern: the off hand turned a quarter right, so the shield on it faces ahead - held up to block
    const bool shieldHand = std::strcmp(pattern, "shield") == 0 && hand != (CurrentSettings().LeftHanded ? kLeftHand : kRightHand);
    const float turnYaw = (bowSide && bowHand) || shieldHand ? yaw - 1.5707963F : yaw;
    const float sy = std::sin(turnYaw * 0.5F), cy = std::cos(turnYaw * 0.5F), r = std::sqrt(0.5F);
    const bool pourHand = std::strcmp(pattern, "pour") == 0 && hand == (CurrentSettings().LeftHanded ? kLeftHand : kRightHand);
    const bool slamHand = std::strncmp(pattern, "slam", 4) == 0 && hand == (CurrentSettings().LeftHanded ? kLeftHand : kRightHand);
    if (slamHand) {
        // Its -z pitched from 100 degrees up to 55 degrees down over the blow: the yaw's turn, then the pitch
        const float pitch = 1.745F - 2.705F * FakeSlamAt(t);
        const float sp = std::sin(pitch * 0.5F), cp = std::cos(pitch * 0.5F);
        sample.Grip.Orientation[0] = cy * sp, sample.Grip.Orientation[1] = sy * cp;
        sample.Grip.Orientation[2] = -sy * sp, sample.Grip.Orientation[3] = cy * cp;
    } else if (bowHand) {
        sample.Grip.Orientation[0] = cy * r, sample.Grip.Orientation[1] = sy * r;
        sample.Grip.Orientation[2] = -sy * r, sample.Grip.Orientation[3] = cy * r;
    } else if (pourHand) {
        // Its -z up for the first second of every 4, then down: a quarter turn about x either way
        const float px = std::fmod(t, 4.0) < 1.0 ? r : -r;
        sample.Grip.Orientation[0] = cy * px, sample.Grip.Orientation[1] = r * sy;
        sample.Grip.Orientation[2] = -sy * px, sample.Grip.Orientation[3] = cy * r;
    } else {
        sample.Grip.Orientation[0] = 0.0F, sample.Grip.Orientation[1] = sy;
        sample.Grip.Orientation[2] = 0.0F, sample.Grip.Orientation[3] = cy;
        // TRIAEVUM_VR_FAKE_OFF_TURN="<pitch>" (degrees about the grip's own x): the shield hand's
        // grip turned up (positive) or down - "90" holds it pointing up, the shield still facing
        // ahead and its handle upright, as a player holds it up before the face
        static const float offTurn = [] {
            const char* value = std::getenv("TRIAEVUM_VR_FAKE_OFF_TURN");
            return value != nullptr ? std::strtof(value, nullptr) * 0.0174532925F : 0.0F;
        }();
        // TRIAEVUM_VR_FAKE_GRIP_TURN="<pitch>": both hands' grips so instead ("45": as a person holds the controllers)
        static const float gripTurn = [] {
            const char* value = std::getenv("TRIAEVUM_VR_FAKE_GRIP_TURN");
            return value != nullptr ? std::strtof(value, nullptr) * 0.0174532925F : 0.0F;
        }();
        const float turnUp = shieldHand && offTurn != 0.0F ? offTurn : gripTurn;
        if (turnUp != 0.0F) {
            const float sp = std::sin(turnUp * 0.5F), cp = std::cos(turnUp * 0.5F);
            // The heading's turn about y, then the pitch about the turned grip's x: q = (0,sy,0,cy) * (sp,0,0,cp)
            sample.Grip.Orientation[0] = cy * sp, sample.Grip.Orientation[1] = sy * cp;
            sample.Grip.Orientation[2] = -sy * sp, sample.Grip.Orientation[3] = cy * cp;
        }
    }
    sample.Time = t;
    sample.Valid = sample.VelocityValid = true;
    sample.Aim = sample.Grip;   // The fake hands point where their grips do
    sample.AimValid = true;
    for (int axis = 0; axis < 3; ++axis) sample.Head[axis] = head.Head.Position[axis];
    sample.HeadValid = true;
    *out = sample;
    return true;
}

} // namespace

void SetRequested(bool requested) {
    S().Requested.store(requested);
    S().RequestedRead = true;
}

bool Requested() {
    auto& s = S();
    if (!s.RequestedRead) {
        s.RequestedRead = true;
        s.Fake = EnvironmentFlag("TRIAEVUM_VR_FAKE");
        if (EnvironmentFlag("TRIAEVUM_VR") || s.Fake) s.Requested.store(true);
    }
    // The fake headset's variable once (SetRequested may have come first); not per call: this is
    // asked on every guest block and draw, and getenv takes the environment's lock
    static const bool fake = EnvironmentFlag("TRIAEVUM_VR_FAKE");
    if (fake) s.Fake = true;
    return s.Requested.load();
}

bool Fake() {
    (void)Requested();
    return S().Fake;
}

const Settings& CurrentSettings() {
    ReadSettings();
    return S().Config;
}

bool Available() { return S().Available; }
bool Running() { return S().Available && S().Running.load(); }

bool RecommendedEyeSize(uint32_t* width, uint32_t* height) {
    auto& s = S();
    if (!s.Available || s.EyeWidth == 0 || s.EyeHeight == 0) return false;
    *width = s.EyeWidth;
    *height = s.EyeHeight;
    return true;
}

bool CanvasEyeExtent(uint32_t* width, uint32_t* height) {
    uint32_t eyeWidth = 0, eyeHeight = 0;
    if (!Active() || !CurrentSettings().Canvas || !RecommendedEyeSize(&eyeWidth, &eyeHeight)) return false;
    const float scale = CurrentSettings().ResolutionScale;
    // Even sizes, within what every Vulkan 1.1 device and OpenXR runtime takes
    const auto scaled = [&](uint32_t size) {
        return std::clamp<uint32_t>(static_cast<uint32_t>(std::lround(size * scale / 2.0F)) * 2U, 256U, 4096U);
    };
    *width = scaled(eyeWidth);
    *height = scaled(eyeHeight);
    return true;
}

bool StereoActive() {
    uint32_t width = 0, height = 0;
    return CurrentSettings().Stereo && CanvasEyeExtent(&width, &height);
}

bool HudExtent(uint32_t* width, uint32_t* height) { return HudExtent(S().RenderCinema.load(), width, height); }

bool HudExtent(bool cinema, uint32_t* width, uint32_t* height) {
    uint32_t eyeWidth = 0, eyeHeight = 0;
    // The preparation screen (SetPreparationCover) is drawn on the panel even in a flat cinema
    if ((cinema && !CinemaStereo() && !PreparationCover()) || !CurrentSettings().HudPanel ||
        !CanvasEyeExtent(&eyeWidth, &eyeHeight))
        return false;
    // Four times the 3DS screen's 400 x 240, smaller only for a small eye
    const uint32_t h = std::min<uint32_t>(960U, eyeHeight / 2U * 2U);
    *height = h;
    *width = (h * 5U / 3U) / 2U * 2U;
    return true;
}

bool HudWheelRegion(uint32_t* x, uint32_t* y, uint32_t* side) {
    uint32_t width = 0, height = 0;
    if (!HudExtent(false, &width, &height)) return false;
    *x = 0U, *y = height, *side = (height / 2U) & ~1U;
    return *side != 0U && *side <= width;
}

bool HudGridRegion(uint32_t* x, uint32_t* y, uint32_t* width, uint32_t* height) {
    uint32_t wheelX = 0, wheelY = 0, side = 0, panelWidth = 0, panelHeight = 0;
    if (!HudWheelRegion(&wheelX, &wheelY, &side) || !HudExtent(false, &panelWidth, &panelHeight)) return false;
    *x = wheelX + side, *y = wheelY, *height = side, *width = (side * 4U / 3U) & ~1U;
    return *width != 0U && *x + *width <= panelWidth;
}

bool HudWristRegion(uint32_t* x, uint32_t* y, uint32_t* side) {
    uint32_t gridX = 0, gridY = 0, gridWidth = 0, gridHeight = 0, panelWidth = 0, panelHeight = 0;
    if (!HudGridRegion(&gridX, &gridY, &gridWidth, &gridHeight) || !HudExtent(false, &panelWidth, &panelHeight)) return false;
    *x = gridX + gridWidth, *y = gridY, *side = std::min(gridHeight, panelWidth - *x) & ~1U;
    return *side != 0U;
}

bool HudWordsRegion(uint32_t* x, uint32_t* y, uint32_t* width, uint32_t* height) {
    uint32_t wristX = 0, wristY = 0, wristSide = 0, panelWidth = 0, panelHeight = 0;
    if (!HudWristRegion(&wristX, &wristY, &wristSide) || !HudExtent(false, &panelWidth, &panelHeight)) return false;
    *x = 0U, *y = panelHeight, *width = wristX, *height = (panelHeight / 2U) & ~1U;
    return *width != 0U && *height != 0U;
}

void SetWheel(bool open, const Pose& anchor) {
    auto& s = S();
    std::scoped_lock lock(s.WheelMutex);
    s.WheelIsOpen = open;
    s.WheelAnchor = anchor;
}

bool WheelOpen(Pose* anchor) {
    auto& s = S();
    std::scoped_lock lock(s.WheelMutex);
    if (s.WheelIsOpen) *anchor = s.WheelAnchor;
    return s.WheelIsOpen;
}

void SetArrowPicker(bool shown, int hand) {
    auto& s = S();
    std::scoped_lock lock(s.WheelMutex);
    s.ArrowPickerShown = shown;
    s.ArrowPickerHand = hand;
}

bool ArrowPickerPose(Pose* pose) {
    auto& s = S();
    int side = 0;
    {
        std::scoped_lock lock(s.WheelMutex);
        if (!s.ArrowPickerShown) return false;
        side = s.ArrowPickerHand;
    }
    Pose hand;
    HeadState head;
    if (!LatestRenderHand(side, &hand) || !LatestHead(&head)) return false;
    // The picture's middle from the hand: 19 cm to the string hand's side of the bow as the eyes see it, 2 cm up
    const float dx = hand.Position[0] - head.Head.Position[0], dz = hand.Position[2] - head.Head.Position[2];
    const float flat = std::hypot(dx, dz);
    if (flat < 0.05F) return false;
    const float out = side == kRightHand ? -0.19F : 0.19F;
    pose->Position[0] = hand.Position[0] - dz / flat * out;
    pose->Position[1] = hand.Position[1] + 0.022F;
    pose->Position[2] = hand.Position[2] + dx / flat * out;
    // Upright, its face (+z) towards the eyes
    const float to[3] = {head.Head.Position[0] - pose->Position[0], head.Head.Position[1] - pose->Position[1],
                         head.Head.Position[2] - pose->Position[2]};
    const float length = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
    const float yaw = 0.5F * std::atan2(to[0], to[2]);
    const float pitch = -0.5F * std::asin(std::clamp(to[1] / std::max(length, 1e-3F), -1.0F, 1.0F));
    const float sy = std::sin(yaw), cy = std::cos(yaw), sp = std::sin(pitch), cp = std::cos(pitch);
    pose->Orientation[0] = cy * sp, pose->Orientation[1] = sy * cp, pose->Orientation[2] = -sy * sp, pose->Orientation[3] = cy * cp;
    return true;
}

void SetRenderEye(int eye) {
    auto& s = S();
    // The same choice for both eyes even if the menu changes it during a picture.
    if (eye == 0 || eye == kRenderBothEyes)
        s.EyeVertexLighting = s.VertexLighting.load(std::memory_order_relaxed) && !s.RenderCinema.load();
    s.RenderEye = eye;
}
bool RenderVertexLighting() {
    const auto& s = S();
    return s.EyeVertexLighting && (s.RenderEye == 0 || s.RenderEye == 1 || s.RenderEye == kRenderBothEyes);
}
int RenderEye() { return S().RenderEye; }

float RenderEyeShiftUnits() {
    auto& s = S();
    // Both eyes at once: the draw's own uniforms are the left eye's
    const int eye = s.RenderEye == kRenderBothEyes ? 0 : s.RenderEye;
    if (eye < 0 || eye > 1 || s.RenderCinema.load()) return 0.0F;
    return EyeShiftUnits(eye);
}

float EyeShiftUnits(int eye) {
    auto& s = S();
    if (eye < 0 || eye > 1 || s.RenderCinema.load()) return 0.0F;
    if (s.RenderShiftSet) return s.RenderShift[eye];
    float eyeX;
    {
        std::scoped_lock lock(s.AppliedMutex);
        eyeX = s.Applied.EyeX[eye];
    }
    // The world moves opposite to the eye: a point seen from an eye at x is at -x relative to it
    // (under a mirrored world's projection, the mirror image of that: SetWorldMirrored)
    return (s.WorldMirrored.load() ? eyeX : -eyeX) * UnitsPerMetre();
}

bool SuggestedWindowSize(uint32_t* width, uint32_t* height) {
    uint32_t eyeWidth = 0, eyeHeight = 0;
    uint32_t canvasWidth = 0, canvasHeight = 0;
    if (CanvasEyeExtent(&canvasWidth, &canvasHeight)) return false;   // the window only mirrors the canvas
    if (!RecommendedEyeSize(&eyeWidth, &eyeHeight)) return false;
    uint32_t maximum = 1080;
#ifdef _WIN32
    const int desktop = GetSystemMetrics(SM_CYMAXIMIZED);   // a maximized window's height
    if (desktop > 480) maximum = static_cast<uint32_t>(desktop) - 40U;   // the title bar
#endif
    const uint32_t h = std::min(eyeHeight, maximum);
    *height = h;
    *width = std::max<uint32_t>(64U, static_cast<uint32_t>(std::lround(
        static_cast<double>(h) * eyeWidth / eyeHeight)));
    return true;
}

bool LatestHead(HeadState* out) {
    auto& s = S();
    if (!s.Available) return false;
    if (s.Fake) {
        FakeHead(out);
        return true;
    }
    std::scoped_lock lock(s.HeadMutex);
    if (!s.Head.Valid) return false;
    *out = s.Head;
    return true;
}

namespace {
std::atomic<float> gHeadMaxOffset{std::numeric_limits<float>::infinity()};
std::atomic<float> gRoomOrigin[3] = {0.0F, 0.0F, 0.0F};   // room-scale: the offset the body took up
std::atomic<float> gHeadLift{0.0F};
std::atomic<float> gViewDarkness{0.0F};   // first person under the ground (SetViewDarkness)
std::atomic<bool> gPreparationCover{false};   // the shader screen: no picture of the game (SetPreparationCover)
std::atomic<float> gDumpFrom{-1.0F};      // tests: numbered dumps from then (DumpPicturesFrom; -1 none asked)
} // namespace

void SetPreparationCover(bool cover) { gPreparationCover.store(cover); }
namespace {
std::atomic<bool> gCreditsPanel{false};   // the end credits' theatre panel (SetCreditsPanel)
} // namespace
void SetCreditsPanel(bool credits) { gCreditsPanel.store(credits); }
bool CreditsPanel() { return gCreditsPanel.load(); }
bool PreparationCover() { return gPreparationCover.load(); }

void SetViewDarkness(float darkness) {
    gViewDarkness.store(std::isfinite(darkness) ? std::clamp(darkness, 0.0F, 1.0F) : 0.0F);
}

void DumpPicturesFrom(float seconds) { gDumpFrom.store(std::isfinite(seconds) ? std::max(seconds, 0.0F) : -1.0F); }
void FakeHandSequenceFrom(float seconds) { gFakeHandSequenceFrom.store(std::isfinite(seconds) ? std::max(seconds, 0.0F) : -1.0F); }

// The curtain (SetCurtain): a ramp in time from where it was to the target, read by any thread at any moment - the
// compositor each headset frame, the dumps, the window host - so it moves as evenly as the headset's own frames
namespace {
struct CurtainRamp {
    std::mutex Mutex;
    float From = 0.0F, To = 0.0F;
    double Seconds = 0.0;
    std::chrono::steady_clock::time_point Start{};
};
CurtainRamp& Curtain() {
    static CurtainRamp ramp;
    return ramp;
}
float CurtainAt(const CurtainRamp& ramp, std::chrono::steady_clock::time_point now) {
    if (!(ramp.Seconds > 0.0)) return ramp.To;
    const double t = std::clamp(std::chrono::duration<double>(now - ramp.Start).count() / ramp.Seconds, 0.0, 1.0);
    return ramp.From + (ramp.To - ramp.From) * static_cast<float>(t);
}
std::atomic<uint8_t> gRenderMenu{0U};   // SetRenderMenu: the HUD picture being drawn's menu state
} // namespace

void SetCurtain(bool closed, float seconds) {
    auto& ramp = Curtain();
    std::scoped_lock lock(ramp.Mutex);
    const float to = closed ? 1.0F : 0.0F;
    if (to == ramp.To) return;
    const auto now = std::chrono::steady_clock::now();
    ramp.From = CurtainAt(ramp, now);
    // Halfway: the rest of the way at the same pace
    ramp.Seconds = std::isfinite(seconds) && seconds > 0.0F ? static_cast<double>(seconds) * std::fabs(to - ramp.From) : 0.0;
    ramp.To = to;
    ramp.Start = now;
    Log("the curtain %s over %.2f s (from %.2f)", closed ? "closes" : "opens", ramp.Seconds, ramp.From);
}

float CurtainLevel() {
    auto& ramp = Curtain();
    std::scoped_lock lock(ramp.Mutex);
    return std::clamp(CurtainAt(ramp, std::chrono::steady_clock::now()), 0.0F, 1.0F);
}

bool CurtainClosed() {
    auto& ramp = Curtain();
    std::scoped_lock lock(ramp.Mutex);
    return ramp.To > 0.5F;
}

void SetRenderMenu(uint8_t bits) { gRenderMenu.store(bits); }

namespace {
std::mutex gDialogueMutex;
DialoguePage gRenderDialogue;        // SetRenderDialogue: the HUD picture being drawn's
DialoguePage gHeldDialogue;          // HoldRenderDialogue: ... that shows an earlier one's page (Shown: it does)
DialogueSpeaker gDialogueSpeaker;    // SetDialogueSpeaker (game thread), read by the headset thread
} // namespace
void SetRenderDialogue(const DialoguePage& page) {
    std::scoped_lock lock(gDialogueMutex);
    gRenderDialogue = page;
}
DialoguePage RenderDialogue() {
    std::scoped_lock lock(gDialogueMutex);
    return gHeldDialogue.Shown && gRenderDialogue.Shown ? gHeldDialogue : gRenderDialogue;
}
// The dialogue of the HUD picture shown, `page`, as it is by now: that picture stays as it is while the next page's
// window opens, and until its first letters are drawn
DialoguePage DialogueNow(DialoguePage page) {
    std::scoped_lock lock(gDialogueMutex);
    if (!page.Shown) page.Opening = gRenderDialogue.Opening || gRenderDialogue.Shown;
    return page;
}
void HoldRenderDialogue(const DialoguePage* page) {
    std::scoped_lock lock(gDialogueMutex);
    gHeldDialogue = page != nullptr ? *page : DialoguePage{};
    gHeldDialogue.Turning = true;
}
void SetDialogueSpeaker(const DialogueSpeaker& speaker) {
    std::scoped_lock lock(gDialogueMutex);
    gDialogueSpeaker = speaker;
}
DialogueSpeaker LatestDialogueSpeaker() {
    std::scoped_lock lock(gDialogueMutex);
    return gDialogueSpeaker;
}

bool SmoothTransitions() {
    static const bool on = [] {
        const char* value = std::getenv("TRIAEVUM_VR_TRANSITIONS");
        return value == nullptr || value[0] != '0';
    }();
    return on;
}

void NoteAppliedPose(const Pose& head) {
    auto& s = S();
    float eyeX[2];
    {
        std::scoped_lock lock(s.HeadMutex);
        eyeX[0] = s.EyeX[0], eyeX[1] = s.EyeX[1];
    }
    std::scoped_lock lock(s.AppliedMutex);
    s.Applied.EyeX[0] = eyeX[0], s.Applied.EyeX[1] = eyeX[1];
    s.Applied.Head = head;
    // The origin the camera hook has just set: this frame's camera stands at Link's eyes with it
    for (int axis = 0; axis < 3; ++axis) s.Applied.RoomOrigin[axis] = gRoomOrigin[axis].load();
    s.Applied.HasRoomOrigin = true;
    s.Applied.Darkness = gViewDarkness.load();   // As this frame's camera found the eyes: under the ground or not
    s.Applied.AppliedXrTime = s.CurrentDisplayTime.load();
    s.Applied.GameXrTime = s.Applied.AppliedXrTime;
    ++s.Applied.Serial;
}

void NoteAppliedFrustum(const Fov& frustum) {
    auto& s = S();
    std::scoped_lock lock(s.AppliedMutex);
    s.Applied.Frustum = frustum;
    s.Applied.HasFrustum = true;
}

AppliedView LastApplied() {
    auto& s = S();
    std::scoped_lock lock(s.AppliedMutex);
    return s.Applied;
}

void TraceOrder(const char* what, uint64_t value) {
    static const long limit = [] {
        const char* v = std::getenv("TRIAEVUM_VR_ORDER_TRACE");
        return v != nullptr ? std::strtol(v, nullptr, 10) : 0L;
    }();
    if (limit <= 0) return;
    static const double after = [] {
        const char* v = std::getenv("TRIAEVUM_VR_ORDER_TRACE_AFTER");
        return v != nullptr ? std::strtod(v, nullptr) : 15.0;
    }();
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - S().FakeStart).count();
    if (t < after) return;
    static std::atomic<long> count{0};
    const long n = count.fetch_add(1);
    if (n < limit)
        std::fprintf(stderr, "TRIAEVUM_VR order %ld %.3f ms %s %llu\n", n, t * 1000.0, what,
                     static_cast<unsigned long long>(value));
}

void SetPresentedView(const AppliedView& view) {
    auto& s = S();
    std::scoped_lock lock(s.AppliedMutex);
    s.Presented = view;
    s.HasPresented = true;
}

AppliedView PresentedView() {
    auto& s = S();
    std::scoped_lock lock(s.AppliedMutex);
    return s.HasPresented ? s.Presented : s.Applied;
}

// The GPU's time on a picture's drawing, smoothed (milliseconds; 0: not measured yet) - the GPU watch's
// (below, with the held copies), read by even pacing
std::atomic<float> gGpuBusyMs{0.0F};
// How long after the headset frame it was submitted in an eyes' picture reached the GPU, smoothed
// (milliseconds): with SubmitBeforeHeadsetWait, its recording - the GPU's time to draw it starts
// that much into the frame (PictureDue)
std::atomic<float> gSubmitAfterTickMs{0.0F};
// Dynamic resolution (fast/vr/vr_picture_scale.h): its judgement (fed by the GPU watch's thread, read by
// the render thread for each picture and by the headset thread for even pacing and the log); the level
// this frame's picture is drawn at; and whether this frame scanned out the eyes' picture at all
std::mutex gPictureScaleMutex;
PictureScaleControl gPictureScale;
std::atomic<int> gPictureLevelDrawn{0};
std::atomic<bool> gPictureIsEyes{false};
// The last scene change the game noted (steady clock, nanoseconds): even pacing's judgement waits
std::atomic<int64_t> gSceneChangeNs{0};
// Independent of the ten-second logs. Sample peaks at the same boundary as headset cadence,
// without taking any render, GPU watch or game thread locks on the headset thread.
std::atomic<int> gPacingScene{-1};
struct PacingPeak {
    std::atomic<uint32_t> Value{0};
    void Note(uint32_t value) {
        auto peak = Value.load(std::memory_order_relaxed);
        while (peak < value && !Value.compare_exchange_weak(peak, value, std::memory_order_relaxed)) {}
    }
    uint32_t Take() { return Value.exchange(0U, std::memory_order_relaxed); }
};
PacingPeak gGuestUs, gEyesUs, gGpuUs, gTurnUs, gDrawPeak;
// How busy the game's and the render thread are, each noted by the thread itself and read by the headset thread
struct ThreadLoad {
    ThreadLoadWindow Window;   // Its own thread's
    std::atomic<float> Load{0.0F}, Work{0.0F};
    std::atomic<int64_t> At{0};
    void Note(double busy, double gap) {
        Load.store(Window.Note(busy, gap), std::memory_order_relaxed);
        Work.store(Window.Work(), std::memory_order_relaxed);
        At.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
    }
    // Nothing once its frames have stopped for half a second
    [[nodiscard]] float Now(int64_t now) const {
        return Fresh(now) ? Load.load(std::memory_order_relaxed) : 0.0F;
    }
    // Seconds at work on a picture
    [[nodiscard]] float WorkNow(int64_t now) const { return Fresh(now) ? Work.load(std::memory_order_relaxed) : 0.0F; }
    [[nodiscard]] bool Fresh(int64_t now) const { return now - At.load(std::memory_order_relaxed) < 500000000LL; }
};
ThreadLoad gGameLoad, gRenderLoad;
std::atomic<bool> gGameHeld{true};
// The GPU's time on the latest picture it needed longer for than pictures are apart (TakeHeavyPicture)
std::atomic<uint32_t> gHeavyPictureUs{0U};
// The share of each side NextPictureLevel chose for the resolution test's picture (0: the level's own scale)
std::atomic<float> gPictureShareDrawn{0.0F};
// The left eye's drawn part of the latest eyes' picture, in the headset image's pixels (NotePictureParts)
std::atomic<uint32_t> gPicturePartWidth{0U}, gPicturePartHeight{0U};

uint32_t DynamicResolutionRateHz();

// The resolution test (StartResolutionTest, vr_head.h). Its state is behind one mutex; the atomics let the
// per-picture hooks return at once while it is not active, so play without it is unchanged. The steps advance
// on the GPU watch's thread (ResolutionTestTick, at each finished picture and at least every 200 ms).
namespace {
enum class TestPhase { Off, Armed, Running, Done };
struct ResolutionTestState {
    std::mutex Mutex;
    TestPhase Phase = TestPhase::Off;
    std::string From, Stopped;
    std::vector<float> Scales;                       // Absolute scales, in order
    size_t Step = 0;
    float Canvas = 1.0F, BudgetMs = 0.0F, StepSeconds = 4.0F;
    uint32_t PacedHz = 0U;
    std::chrono::steady_clock::time_point ReadySince{}, StepStart{}, LastPlace{}, LastEyes{}, EndedAt{};
    // Where it is measured (NoteResolutionTestPlace): now, at the start, at this step's start
    int Scene = -1, Room = 0, Age = -1, StartScene = -1;
    float Place[3] = {}, StepPlace[3] = {};
    float Moved = 0.0F;                              // This step: the farthest Link went from its start (units)
    // This step's measured part (after the first second)
    std::vector<float> Busy;                         // The GPU's time on each eyes' picture (ms)
    uint32_t Drawn = 0U;                             // Eyes' pictures the render thread drew
    double RenderSeconds = 0.0;                      // Their time on the render thread
    uint64_t Draws = 0U;
    uint32_t DrawPictures = 0U;
    uint32_t Shown = 0U, Wanted = 0U, Seconds = 0U, ShortSeconds = 0U;   // The headset's seconds (SpaceWarp)
    std::vector<std::pair<float, float>> Results;   // Each step: scale, GPU mean
};
ResolutionTestState& Test() {
    static ResolutionTestState state;
    return state;
}
std::atomic<bool> gTestActive{false};    // Armed or running
std::atomic<bool> gTestRunning{false};
std::atomic<float> gTestShare{0.0F};     // The share of each side the eyes are drawn at now (0: not running)
std::atomic<int64_t> gTestEndedNs{0};
// What the headset said about its clocks and heat (XR_EXT_performance_settings notifications): the level each
// domain (CPU, GPU) and sub-domain (compositing, rendering, thermal) last reported; -1 none yet
std::atomic<int> gXrPerfNotice[2][3] = {{-1, -1, -1}, {-1, -1, -1}};

constexpr float kTestSettleSeconds = 1.0F;
constexpr float kTestReadySeconds = 3.0F;
constexpr float kTestLeastShare = 0.5F;   // Half of each side: a quarter of the canvas

const char* AgeName(int age) { return age == 0 ? "adult" : age == 1 ? "child" : "unknown"; }
const char* LevelName(int value) {
    return value <= 0 ? "power_savings" : value == 1 ? "sustained_low" : value == 2 ? "sustained_high" : "boost";
}
const char* NoticeName(int level) { return level <= 0 ? "normal" : level < 50 ? "warning" : "impaired"; }

// A number from a file (sysfs), or false where the file cannot be read
bool ReadNumberFile(const char* path, double* value) {
    std::ifstream file(path);
    return file && (file >> *value);
}

// What is readable of the headset's heat and clocks, as "key=value" words: Android's thermal status (0 none ..
// 6 shutdown) and headroom (1.0: throttling), the GPU's clock and busy share and the battery's temperature where
// sysfs lets the app read them, and the OpenXR runtime's notices. "na": not readable here.
std::string ThermalWords() {
    std::string out;
    char text[96];
    const auto add = [&](const char* key, bool ok, const char* format, double value) {
        if (ok) std::snprintf(text, sizeof(text), format, value);
        else std::snprintf(text, sizeof(text), "na");
        out += ' ';
        out += key;
        out += '=';
        out += text;
    };
#if defined(__ANDROID__)
    struct AndroidThermal {
        void* Manager = nullptr;
        int (*Status)(void*) = nullptr;
        float (*Headroom)(void*, int) = nullptr;
    };
    // libandroid's AThermal functions (API 30 and 31), looked up at run time
    static const AndroidThermal thermal = [] {
        AndroidThermal found;
        if (void* library = dlopen("libandroid.so", RTLD_NOW)) {
            const auto acquire = reinterpret_cast<void* (*)()>(dlsym(library, "AThermal_acquireManager"));
            found.Status = reinterpret_cast<int (*)(void*)>(dlsym(library, "AThermal_getCurrentThermalStatus"));
            found.Headroom = reinterpret_cast<float (*)(void*, int)>(dlsym(library, "AThermal_getThermalHeadroom"));
            if (acquire != nullptr) found.Manager = acquire();
        }
        return found;
    }();
    const bool status = thermal.Manager != nullptr && thermal.Status != nullptr;
    add("thermal_status", status, "%.0f", status ? static_cast<double>(thermal.Status(thermal.Manager)) : 0.0);
    const float headroom = thermal.Manager != nullptr && thermal.Headroom != nullptr ? thermal.Headroom(thermal.Manager, 0)
                                                                                      : std::numeric_limits<float>::quiet_NaN();
    add("thermal_headroom", std::isfinite(headroom), "%.2f", static_cast<double>(headroom));
#else
    add("thermal_status", false, "", 0.0);
    add("thermal_headroom", false, "", 0.0);
#endif
    double value = 0.0;
    const bool clock = ReadNumberFile("/sys/class/kgsl/kgsl-3d0/gpuclk", &value) ||
                       ReadNumberFile("/sys/class/kgsl/kgsl-3d0/devfreq/cur_freq", &value);
    add("gpu_mhz", clock, "%.0f", value / 1.0e6);
    value = 0.0;
    add("gpu_busy_pct", ReadNumberFile("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage", &value), "%.0f", value);
    value = 0.0;
    add("battery_c", ReadNumberFile("/sys/class/power_supply/battery/temp", &value), "%.1f", value / 10.0);
    static constexpr const char* kDomains[2] = {"cpu", "gpu"};
    static constexpr const char* kSubDomains[3] = {"compositing", "rendering", "thermal"};
    std::string notices;
    for (int domain = 0; domain < 2; ++domain)
        for (int sub = 0; sub < 3; ++sub)
            if (const int level = gXrPerfNotice[domain][sub].load(); level >= 0) {
                notices += notices.empty() ? "" : ",";
                notices += std::string(kDomains[domain]) + ':' + kSubDomains[sub] + ':' + NoticeName(level);
            }
    out += " xr_notices=" + (notices.empty() ? std::string("none") : notices);
    return out;
}

// The steps' scales: 0.70 .. 1.40 that fit this run's canvas (half of each side to the whole), the canvas
// itself, then back down. TRIAEVUM_VR_RES_SWEEP_SCALES="<scale>,...": others (the same limits).
std::vector<float> TestScales(float canvas) {
    std::vector<float> wanted;
    if (const char* list = std::getenv("TRIAEVUM_VR_RES_SWEEP_SCALES"); list != nullptr && list[0] != '\0') {
        for (const char* at = list; *at != '\0';) {
            char* end = nullptr;
            const float scale = std::strtof(at, &end);
            if (end == at) break;
            wanted.push_back(scale);
            at = *end == ',' ? end + 1 : end;
        }
    } else {
        for (int tenth = 7; tenth <= 14; ++tenth) wanted.push_back(static_cast<float>(tenth) / 10.0F);
        wanted.push_back(canvas);
    }
    std::vector<float> up;
    for (const float scale : wanted)
        if (scale >= canvas * kTestLeastShare - 0.001F && scale <= canvas + 0.001F &&
            std::none_of(up.begin(), up.end(), [&](float have) { return std::fabs(have - scale) < 0.005F; }))
            up.push_back(scale);
    std::sort(up.begin(), up.end());
    std::vector<float> steps = up;
    for (size_t index = up.size(); index-- > 1U;) steps.push_back(up[index - 1U]);
    return steps;
}

void TestBeginStep(ResolutionTestState& t, std::chrono::steady_clock::time_point now) {
    const float share = std::clamp(t.Scales[t.Step] / t.Canvas, kTestLeastShare, 1.0F);
    gTestShare.store(share >= 0.999F ? 1.0F : share);
    t.StepStart = now;
    for (int axis = 0; axis < 3; ++axis) t.StepPlace[axis] = t.Place[axis];
    t.Moved = 0.0F;
    t.Busy.clear();
    t.Drawn = t.DrawPictures = t.Shown = t.Wanted = t.Seconds = t.ShortSeconds = 0U;
    t.RenderSeconds = 0.0;
    t.Draws = 0U;
}

// One step's line: key=value words, read by the analysis script
void TestEndStep(ResolutionTestState& t, std::chrono::steady_clock::time_point now) {
    std::vector<float> busy = t.Busy;
    std::sort(busy.begin(), busy.end());
    double sum = 0.0;
    uint32_t over = 0U;
    for (const float value : busy) sum += value, over += value > t.BudgetMs ? 1U : 0U;
    const double mean = busy.empty() ? 0.0 : sum / static_cast<double>(busy.size());
    const double p95 = busy.empty() ? 0.0 : busy[std::min(busy.size() - 1U, busy.size() * 95U / 100U)];
    const double longest = busy.empty() ? 0.0 : busy.back();
    const double measured = std::max(0.001, std::chrono::duration<double>(now - t.StepStart).count() - kTestSettleSeconds);
    const auto& settings = CurrentSettings();
    Log("resolution test: step=%zu/%zu scene=%d room=%d age=%s link=%.1f,%.1f,%.1f moved=%.1f foveation=%d scale=%.2f "
        "canvas=%.2f share=%.3f eye=%ux%u gpu_mean=%.2f gpu_p95=%.2f gpu_max=%.2f pictures=%zu over_budget=%u "
        "budget=%.1f drawn_per_s=%.1f paced_hz=%u shown=%u/%u short_seconds=%u display_hz=%u spacewarp_hz=%u "
        "eye_draws=%.0f render_ms=%.2f cpu=%s gpu=%s%s",
        t.Step + 1U, t.Scales.size(), t.Scene, t.Room, AgeName(t.Age), t.StepPlace[0], t.StepPlace[1], t.StepPlace[2],
        t.Moved, settings.Foveation, t.Scales[t.Step], t.Canvas, gTestShare.load(), gPicturePartWidth.load(),
        gPicturePartHeight.load(), mean, p95, longest, busy.size(), over, t.BudgetMs, t.Drawn / measured,
        PresentationRateHz(), t.Shown, t.Wanted, t.ShortSeconds, S().DisplayRateHz.load(), S().SpaceWarpRateHz.load(),
        t.DrawPictures != 0U ? static_cast<double>(t.Draws) / t.DrawPictures : 0.0,
        t.Drawn != 0U ? t.RenderSeconds * 1000.0 / t.Drawn : 0.0, LevelName(settings.CpuLevel),
        LevelName(settings.GpuLevel), ThermalWords().c_str());
    t.Results.emplace_back(t.Scales[t.Step], static_cast<float>(mean));
}

// The test over (finished or stopped): the eyes' size, dynamic resolution and the rates as they were
void TestEnd(ResolutionTestState& t, std::chrono::steady_clock::time_point now, const char* why) {
    const bool running = t.Phase == TestPhase::Running;
    t.Phase = TestPhase::Done;
    t.EndedAt = now;
    t.Stopped = why != nullptr ? why : "";
    gTestShare.store(0.0F);
    gTestRunning.store(false);
    gTestActive.store(false);
    gTestEndedNs.store(now.time_since_epoch().count());
    std::string summary;
    char text[32];
    for (const auto& [scale, mean] : t.Results) {
        std::snprintf(text, sizeof(text), " %.2f:%.2f", scale, mean);
        summary += text;
    }
    if (why == nullptr)
        Log("resolution test: done, %zu steps in scene %d; GPU mean ms by scale:%s; dynamic resolution, the eyes' size "
            "and the refresh rate are back as they were", t.Results.size(), t.Scene, summary.c_str());
    else
        Log("resolution test: stopped %s (%s); %zu steps logged:%s; everything is back as it was",
            running ? "while running" : "before it began", why, t.Results.size(), summary.c_str());
}

void TestBegin(ResolutionTestState& t, std::chrono::steady_clock::time_point now) {
    const auto& settings = CurrentSettings();
    t.Canvas = settings.ResolutionScale;
    t.Scales = TestScales(t.Canvas);
    if (t.Scales.empty()) return TestEnd(t, now, "no size fits this canvas");
    // TRIAEVUM_VR_RES_SWEEP_STEP=<seconds>: each step's length (2 .. 30, the first second not counted)
    t.StepSeconds = 4.0F;
    if (const char* value = std::getenv("TRIAEVUM_VR_RES_SWEEP_STEP"); value != nullptr && value[0] != '\0')
        t.StepSeconds = std::clamp(std::strtof(value, nullptr), 2.0F, 30.0F);
    // The budget dynamic resolution works to: the largest GPU time the picture latch still shows on time at half
    // SpaceWarp's rate (12.2 ms at 120 Hz), else at the paced rate
    t.PacedHz = DynamicResolutionRateHz();
    t.BudgetMs = t.PacedHz != 0U ? (1000.0F / static_cast<float>(t.PacedHz) - 2.0F) / 1.2F : 0.0F;
    t.StartScene = t.Scene;
    t.Step = 0;
    t.Results.clear();
    t.Phase = TestPhase::Running;
    gTestRunning.store(true);
    int level = 0;
    {
        std::scoped_lock scaleLock(gPictureScaleMutex);
        level = gPictureScale.Level();
    }
    std::string steps;
    char text[16];
    for (const float scale : t.Scales) {
        std::snprintf(text, sizeof(text), " %.2f", scale);
        steps += text;
    }
    Log("resolution test: begun (%s) in scene %d room %d (%s) at %.1f, %.1f, %.1f; canvas %.2f (resolution_scale), "
        "foveation %d, budget %.1f ms for %u pictures a second (display %u Hz, SpaceWarp %u Hz); dynamic resolution "
        "(%s, scale %.2f now), the refresh rate and even pacing held; %zu steps of %.0f s:%s%s",
        t.From.c_str(), t.Scene, t.Room, AgeName(t.Age), t.Place[0], t.Place[1], t.Place[2], t.Canvas, settings.Foveation,
        t.BudgetMs, t.PacedHz, S().DisplayRateHz.load(), S().SpaceWarpRateHz.load(),
        settings.DynamicResolution ? "on" : "off", kPictureScales[level], t.Scales.size(), t.StepSeconds, steps.c_str(),
        t.Canvas < 1.395F ? "; larger sizes need a larger resolution_scale first (Eye resolution, after a restart)" : "");
    TestBeginStep(t, now);
}
} // namespace

void StartResolutionTest(const char* from) {
    auto& t = Test();
    std::scoped_lock lock(t.Mutex);
    const auto now = std::chrono::steady_clock::now();
    if (t.Phase == TestPhase::Armed || t.Phase == TestPhase::Running) return TestEnd(t, now, "started again");
    t.Phase = TestPhase::Armed;
    t.From = from != nullptr ? from : "";
    t.Stopped.clear();
    t.Results.clear();
    t.ReadySince = {};
    gTestActive.store(true);
    Log("resolution test: armed (%s) - it begins after 3 s of first-person play with no menu; stand still", t.From.c_str());
}

bool ResolutionTestActive() { return gTestActive.load(std::memory_order_relaxed); }

// Running (dynamic resolution's judgement, the refresh rate's steps and even pacing are held)
bool ResolutionTestRunning() { return gTestRunning.load(std::memory_order_relaxed); }

// Dynamic resolution's judgement waits while the test runs and for half a second after it: pictures drawn at
// the test's sizes are still in flight
bool ResolutionTestHoldsScale() {
    return gTestRunning.load(std::memory_order_relaxed) ||
           std::chrono::steady_clock::now().time_since_epoch().count() - gTestEndedNs.load() < 500000000LL;
}

void NoteResolutionTestPlace(int scene, int room, int age, float x, float y, float z) {
    if (!gTestActive.load(std::memory_order_relaxed)) return;
    auto& t = Test();
    std::scoped_lock lock(t.Mutex);
    t.Scene = scene, t.Room = room, t.Age = age;
    t.Place[0] = x, t.Place[1] = y, t.Place[2] = z;
    t.LastPlace = std::chrono::steady_clock::now();
    if (t.Phase == TestPhase::Running) {
        const float dx = x - t.StepPlace[0], dy = y - t.StepPlace[1], dz = z - t.StepPlace[2];
        t.Moved = std::max(t.Moved, std::sqrt(dx * dx + dy * dy + dz * dz));
    }
}

void NoteResolutionTestDraws(uint32_t draws) {
    gDrawPeak.Note(draws);
    if (!gTestRunning.load(std::memory_order_relaxed)) return;
    auto& t = Test();
    std::scoped_lock lock(t.Mutex);
    if (std::chrono::duration<float>(std::chrono::steady_clock::now() - t.StepStart).count() < kTestSettleSeconds) return;
    t.Draws += draws;
    ++t.DrawPictures;
}

// The render thread's eyes' picture (NoteEyesDrawn)
void ResolutionTestEyesDrawn(double seconds) {
    if (!gTestRunning.load(std::memory_order_relaxed)) return;
    auto& t = Test();
    std::scoped_lock lock(t.Mutex);
    if (std::chrono::duration<float>(std::chrono::steady_clock::now() - t.StepStart).count() < kTestSettleSeconds) return;
    ++t.Drawn;
    t.RenderSeconds += seconds;
}

// The headset thread's second with Application SpaceWarp: pictures it was given, pictures it wanted
void ResolutionTestSecond(uint32_t shown, uint32_t wanted) {
    if (!gTestRunning.load(std::memory_order_relaxed)) return;
    auto& t = Test();
    std::scoped_lock lock(t.Mutex);
    if (std::chrono::duration<float>(std::chrono::steady_clock::now() - t.StepStart).count() < kTestSettleSeconds + 1.0F)
        return;   // A second that began in the settling one
    t.Shown += shown, t.Wanted += wanted, ++t.Seconds;
    t.ShortSeconds += wanted >= 10U && shown * 10U < wanted * 9U ? 1U : 0U;
}

// The GPU watch's thread: a finished submission (`eyes`: an eyes' picture) and its GPU time
void ResolutionTestSample(float busyMs, bool eyes) {
    if (!gTestActive.load(std::memory_order_relaxed) || !eyes) return;
    auto& t = Test();
    std::scoped_lock lock(t.Mutex);
    const auto now = std::chrono::steady_clock::now();
    t.LastEyes = now;
    if (t.Phase == TestPhase::Running && busyMs >= 0.0F && busyMs < 100.0F &&
        std::chrono::duration<float>(now - t.StepStart).count() >= kTestSettleSeconds)
        t.Busy.push_back(busyMs);
}

// The GPU watch's thread, at each finished picture and at least every 200 ms: the test's steps
void ResolutionTestTick() {
    if (!gTestActive.load(std::memory_order_relaxed)) return;
    auto& t = Test();
    std::scoped_lock lock(t.Mutex);
    const auto now = std::chrono::steady_clock::now();
    const auto since = [&](std::chrono::steady_clock::time_point at) {
        return at == std::chrono::steady_clock::time_point{} ? 1.0e9F : std::chrono::duration<float>(now - at).count();
    };
    const bool menu = S().MenuOpen.load();
    if (t.Phase == TestPhase::Armed) {
        const bool ready = !menu && since(t.LastPlace) < 0.5F && since(t.LastEyes) < 0.5F;
        if (!ready) t.ReadySince = {};
        else if (t.ReadySince == std::chrono::steady_clock::time_point{}) t.ReadySince = now;
        else if (since(t.ReadySince) >= kTestReadySeconds) TestBegin(t, now);
        return;
    }
    if (t.Phase != TestPhase::Running) return;
    if (menu) return TestEnd(t, now, "a menu opened");
    if (t.Scene != t.StartScene) return TestEnd(t, now, "the scene changed");
    if (since(t.LastPlace) > 2.0F || since(t.LastEyes) > 2.0F)
        return TestEnd(t, now, "first-person play left the screen (a cutscene, the cinema or a load)");
    if (since(t.StepStart) < t.StepSeconds) return;
    TestEndStep(t, now);
    if (++t.Step >= t.Scales.size()) return TestEnd(t, now, nullptr);
    TestBeginStep(t, now);
}

bool ResolutionTestIndicator(std::string* text) {
    if (!gTestActive.load(std::memory_order_relaxed) && gTestEndedNs.load(std::memory_order_relaxed) == 0) return false;
    auto& t = Test();
    std::scoped_lock lock(t.Mutex);
    char line[128];
    switch (t.Phase) {
    case TestPhase::Off: return false;
    case TestPhase::Armed:
        std::snprintf(line, sizeof(line), "Resolution test: stand still - it starts %s",
                      t.ReadySince == std::chrono::steady_clock::time_point{} ? "once you are in play" : "in a moment");
        break;
    case TestPhase::Running:
        std::snprintf(line, sizeof(line), "Resolution test %zu/%zu: %.2fx - keep still", t.Step + 1U, t.Scales.size(),
                      t.Scales[t.Step]);
        break;
    case TestPhase::Done:
        if (std::chrono::steady_clock::now() - t.EndedAt > std::chrono::seconds(8)) return false;
        if (t.Stopped.empty()) std::snprintf(line, sizeof(line), "Resolution test done: %zu steps logged", t.Results.size());
        else std::snprintf(line, sizeof(line), "Resolution test stopped: %s", t.Stopped.c_str());
        break;
    }
    *text = line;
    return true;
}

// The headset's performance notice (XR_EXT_performance_settings): domain 1 CPU, 2 GPU; sub-domain 1
// compositing, 2 rendering, 3 thermal; level 0 normal, 25 warning, 75 impaired
void NoteXrPerfNotice(int domain, int subDomain, int level) {
    if (domain >= 1 && domain <= 2 && subDomain >= 1 && subDomain <= 3) gXrPerfNotice[domain - 1][subDomain - 1].store(level);
}

float PictureShareDrawn() { return gPictureShareDrawn.load(std::memory_order_relaxed); }

static std::atomic<GanonPhase> gGanonPhase{GanonPhase::None};
void NoteGanonPhase(GanonPhase phase) {
    if (gGanonPhase.load(std::memory_order_relaxed) != phase)
        gGanonPhase.store(phase, std::memory_order_relaxed);
}

namespace {
// Headset frames per new picture: 1, or for a headset faster than the frame cap the smallest
// whole share at or below the cap (120 Hz with a 90 cap: every second frame, 60 a second), so
// every picture is shown equally long; an uneven 90 on 120 Hz would judder.
uint32_t HeadsetFramesPerPicture(uint32_t headsetHz) {
    // Application SpaceWarp: the runtime makes every second frame itself - a picture every two
    if (S().SpaceWarpPacing.load()) return 2U;
    const uint32_t cap = CurrentSettings().FrameRateCap;
    const uint32_t capped = cap == 0U || headsetHz <= cap ? 1U : (headsetHz + cap - 1U) / cap;
    // Even pacing: half the headset's rate while the full rate cannot be kept
    return std::max(capped, S().AdaptiveDivisor.load());
}

// Even pacing, once a headset frame (headset thread): a second's share of frames with a new
// picture; under 85% of what n frames a picture give (1/n) two seconds running -> a slower share (at
// most 4: 90 Hz 45, 30, 22.5; 120 Hz 60, 40, 30), every picture shown equally long. Back a step when
// the render thread idled enough of its n frames and the GPU's time on a picture fits n - 1 frames.
// Also when the headset's own frames come late (`missedPeriods`, the refreshes skipped before this
// frame): more than 4% of the refreshes missed two seconds running -> a slower share as well. A GPU
// too busy for the eyes' pictures at a rate makes the headset's copies of them late; the Quest's
// compositor then shows stale frames. TRIAEVUM_VR_PACE_ON_MISSED=0: the pictures' share alone.
// The judgement itself: fast/vr/vr_even_pacing.h.
void UpdateAdaptiveRate(bool newPicture, int64_t periodNs, uint32_t missedPeriods) {
    auto& s = S();
    // The resolution test holds the paced rate: its measurements are at one rate throughout
    if (ResolutionTestRunning()) return;
    static int64_t windowNs = 0;
    static uint32_t frames = 0, pictures = 0, missed = 0;
    static EvenPacing pacing;   // The judgement itself: fast/vr/vr_even_pacing.h
    static const bool paceOnMissed = [] {
        const char* value = std::getenv("TRIAEVUM_VR_PACE_ON_MISSED");
        return value == nullptr || std::string_view(value) != "0";
    }();
    // With each picture on its own tick - PictureDue - a picture has its rate's whole interval; the
    // step back is gated on the GPU's time. TRIAEVUM_VR_PACE_GPU=0: on the render thread's idle share alone
    static const bool paceOnGpu = [] {
        const char* value = std::getenv("TRIAEVUM_VR_PACE_GPU");
        return value == nullptr || std::string_view(value) != "0";
    }();
    // The longest wait for a new picture this second: a quarter of a second or more is a stall -
    // pipelines compiled on first sight, a load - not the steady rate
    static int64_t sinceNewNs = 0, longestGapNs = 0;
    sinceNewNs = newPicture ? 0 : sinceNewNs + periodNs * (1 + static_cast<int64_t>(std::min(missedPeriods, 64U)));
    longestGapNs = std::max(longestGapNs, sinceNewNs);
    missedPeriods = std::min(missedPeriods, 8U);   // A stall is not the steady rate
    windowNs += periodNs * (1 + static_cast<int64_t>(missedPeriods));
    ++frames;
    missed += missedPeriods;
    pictures += newPicture ? 1U : 0U;
    if (windowNs < 1000000000LL) return;
    const double share = double(pictures) / double(frames);
    const double missedShare = double(missed) / double(frames + missed);
    const int64_t gapNs = longestGapNs;
    windowNs = 0, frames = pictures = missed = 0;
    longestGapNs = sinceNewNs;
    s.ReadNewShare.store(static_cast<float>(share));
    if (!CurrentSettings().AdaptiveRate || s.Fake) {
        pacing.Reset();
        if (s.AdaptiveDivisor.exchange(1U) != 1U) Log("even pacing off: the headset's full rate");
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const uint32_t hz = s.DisplayRateHz.load() != 0U ? s.DisplayRateHz.load() : 90U;
    const uint32_t cap = CurrentSettings().FrameRateCap;
    EvenPacingSecond second;
    second.Now = std::chrono::duration<double>(now.time_since_epoch()).count();
    second.Share = share;
    second.MissedShare = missedShare;
    second.LongestGapSeconds = double(gapNs) / 1.0e9;
    second.GpuMs = gGpuBusyMs.load();
    second.RenderIdleShare = s.RenderIdleShare.load();
    second.HeadsetHz = hz;
    second.CappedFrames = cap == 0U || hz <= cap ? 1U : (hz + cap - 1U) / cap;
    // A load or warp and the seconds after it, and anything not gameplay, are not the steady rate: while an area
    // loads in, under half of the frames may have a new picture, which would step the rate down and hold it there.
    second.AfterSceneChange = now.time_since_epoch().count() - gSceneChangeNs.load() < 5000000000LL;
    second.PaceOnMissed = paceOnMissed;
    second.PaceOnGpu = paceOnGpu;
    // Dynamic resolution: a faster rate is weighed against the smallest picture allowed, and late frames
    // are left to it while it can still draw smaller
    if (CurrentSettings().DynamicResolution) {
        const int floor = PictureScaleControl::FloorLevel(CurrentSettings().DynamicResolutionMin);
        std::scoped_lock scaleLock(gPictureScaleMutex);
        if (gPictureScale.WholeMs() > 0.0F) second.RoomGpuMs = gPictureScale.WholeMs() * PictureScaleControl::Cost(floor);
        second.ResolutionCanGive = gPictureScale.Level() < floor;
    }
    const uint32_t before = pacing.Divisor();
    const EvenPacingResult result = pacing.Judge(second);
    switch (result.Event) {
    case EvenPacingEvent::SceneChange: {
        static int64_t told = 0;
        if (told != gSceneChangeNs.load()) {
            told = gSceneChangeNs.load();
            Log("even pacing: %.0f%% of the frames had a new picture after a scene change: not judged", share * 100.0);
        }
        break;
    }
    case EvenPacingEvent::Stall: {
        static uint32_t stallsLogged = 0U;
        if (stallsLogged < 20U) {
            ++stallsLogged;
            Log("even pacing: a %.2f s wait for a picture this second (a stall): not judged", double(gapNs) / 1.0e9);
        }
        break;
    }
    case EvenPacingEvent::Down:
        // A GPU too busy for the eyes' pictures at a rate makes the headset's copies of them late; the Quest's
        // compositor then shows stale frames, several in a row. A higher priority for the headset's queue does not help.
        s.AdaptiveDivisor.store(result.Divisor);
        s.RenderIdleShare.store(0.0F);
        Log("even pacing: %.0f%% of the headset's frames had a new picture, %.0f%% of its refreshes missed; %u pictures "
            "a second, each shown %u times",
            share * 100.0, missedShare * 100.0, hz / result.Divisor, result.Divisor);
        if (result.Divisor > before + 1U)
            Log("even pacing: the GPU spends %.1f ms on a picture - straight to %u a second", second.GpuMs, hz / result.Divisor);
        break;
    case EvenPacingEvent::Up:
        s.AdaptiveDivisor.store(result.Divisor);
        s.RenderIdleShare.store(0.0F);
        Log("even pacing: room for %u pictures a second again", hz / result.Divisor);
        break;
    case EvenPacingEvent::NoTry: {
        static auto told = std::chrono::steady_clock::time_point{};
        if (now - told > std::chrono::seconds(30)) {
            told = now;
            if (result.Remembered)
                Log("even pacing: no try at %u pictures a second - the GPU spends %.1f ms on a picture, and that rate did "
                    "not hold the last time (tried again under %.1f ms)", hz / (before - 1U), second.GpuMs, result.AllowedMs);
            else
                Log("even pacing: no try at %u pictures a second - the GPU spends %.1f ms on a picture, %.1f ms each is all "
                    "that rate allows", hz / (before - 1U), second.GpuMs, result.FasterMs);
        }
        break;
    }
    case EvenPacingEvent::None: break;
    }
}
} // namespace

uint32_t PresentationRateHz() {
    auto& s = S();
    if (!Active() || !CurrentSettings().HeadsetRate) return 0U;
    if (s.Fake) {
        static const uint32_t fake = [] {
            const char* value = std::getenv("TRIAEVUM_VR_FAKE_HZ");
            const long hz = value != nullptr ? std::strtol(value, nullptr, 10) : 90L;
            return static_cast<uint32_t>(std::clamp(hz, 30L, 240L));
        }();
        const uint32_t cap = CurrentSettings().FrameRateCap;
        return cap != 0U ? std::min(fake, cap) : fake;
    }
    const uint32_t rate = s.DisplayRateHz.load();
    const uint32_t headset = rate != 0U ? rate : 90U;
    return headset / HeadsetFramesPerPicture(headset);
}

// The rate dynamic resolution's budget is worked out for: half Application SpaceWarp's refresh rate while it
// is asked for and not given up - also while it is paused, so the eyes stay as small as its rate needs and it
// can be tried again (with the eyes drawn whole again during a pause, every further try fails at once) - else
// the paced rate
uint32_t DynamicResolutionRateHz() {
    const uint32_t warp = S().SpaceWarpRateHz.load();
    const uint32_t paced = PresentationRateHz();
    return warp != 0U && paced != 0U ? warp / 2U : paced;
}

AppliedView InterpolateView(const AppliedView& a, const AppliedView& b, float alpha) {
    if (a.Serial == 0U || !(alpha < 1.0F)) return b;
    if (!(alpha > 0.0F)) alpha = 0.0F;
    AppliedView out = b;
    const float* p = a.Head.Orientation;
    float q[4] = {b.Head.Orientation[0], b.Head.Orientation[1], b.Head.Orientation[2], b.Head.Orientation[3]};
    float dot = p[0] * q[0] + p[1] * q[1] + p[2] * q[2] + p[3] * q[3];
    if (dot < 0.0F) {   // the shorter way round
        for (float& value : q) value = -value;
        dot = -dot;
    }
    float wa = 1.0F - alpha, wb = alpha;
    if (dot < 0.9995F) {
        const float angle = std::acos(std::clamp(dot, -1.0F, 1.0F));
        const float sine = std::sin(angle);
        wa = std::sin((1.0F - alpha) * angle) / sine;
        wb = std::sin(alpha * angle) / sine;
    }
    float length = 0.0F;
    for (int i = 0; i < 4; ++i) {
        out.Head.Orientation[i] = wa * p[i] + wb * q[i];
        length += out.Head.Orientation[i] * out.Head.Orientation[i];
    }
    length = std::sqrt(length);
    if (length > 1.0e-6F)
        for (float& value : out.Head.Orientation) value /= length;
    for (int axis = 0; axis < 3; ++axis)
        out.Head.Position[axis] = a.Head.Position[axis] + (b.Head.Position[axis] - a.Head.Position[axis]) * alpha;
    if (a.HasRoomOrigin && b.HasRoomOrigin)
        for (int axis = 0; axis < 3; ++axis)
            out.RoomOrigin[axis] = a.RoomOrigin[axis] + (b.RoomOrigin[axis] - a.RoomOrigin[axis]) * alpha;
    out.GameXrTime = a.GameXrTime > 0 && b.GameXrTime > 0
        ? a.GameXrTime + static_cast<int64_t>(static_cast<double>(b.GameXrTime - a.GameXrTime) * alpha)
        : b.GameXrTime;
    out.AppliedXrTime = out.GameXrTime;
    // First person's hands: the grips the two frames took, blended as their draws are (late hands)
    for (int side = 0; side < 2; ++side) {
        const DrawnHand& from = a.Hands[side];
        DrawnHand& to = out.Hands[side];
        if (!to.Valid) continue;
        if (!from.Valid || from.Controller != to.Controller) {
            to.Valid = false;
            continue;
        }
        float sign = 0.0F;
        for (int i = 0; i < 4; ++i) sign += from.Orientation[i] * to.Orientation[i];
        sign = sign < 0.0F ? -1.0F : 1.0F;
        float turn[4], length = 0.0F;
        for (int i = 0; i < 4; ++i) {
            turn[i] = from.Orientation[i] * (1.0F - alpha) + sign * to.Orientation[i] * alpha;
            length += turn[i] * turn[i];
        }
        length = std::sqrt(length);
        if (!(length > 1.0e-6F)) {
            to.Valid = false;
            continue;
        }
        for (int i = 0; i < 4; ++i) to.Orientation[i] = turn[i] / length;
        for (int axis = 0; axis < 3; ++axis) {
            to.Origin[axis] = from.Origin[axis] + (to.Origin[axis] - from.Origin[axis]) * alpha;
            to.Pivot[axis] = from.Pivot[axis] + (to.Pivot[axis] - from.Pivot[axis]) * alpha;
        }
        to.Time = from.Time + (to.Time - from.Time) * alpha;
    }
    // Taking hold of the string or letting it go: the two poses are close, and hand 1's motion fits both
    out.HandsTogether = a.HandsTogether || b.HandsTogether;
    if (a.ChainValid && b.ChainValid)
        for (int axis = 0; axis < 3; ++axis) {
            out.ChainHook[axis] = a.ChainHook[axis] + (b.ChainHook[axis] - a.ChainHook[axis]) * alpha;
            out.ChainHand[axis] = a.ChainHand[axis] + (b.ChainHand[axis] - a.ChainHand[axis]) * alpha;
        }
    out.SampleAlpha = alpha;
    return out;
}

namespace {
std::mutex gPassMutex;
double gPassSeconds[4] = {};
uint32_t gPassCount[4] = {};
} // namespace

// The threads the headset's scheduler is told about (the headset thread tells it, once its session
// runs, and again whenever one registers)
std::atomic<int32_t> gPerformanceThreads[3] = {};
std::atomic<uint32_t> gPerformanceThreadsChanged{0};

void RegisterPerformanceThread(int kind) {
#if defined(__ANDROID__)
    if (kind < 0 || kind > 2) return;
    gPerformanceThreads[kind].store(static_cast<int32_t>(gettid()));
    gPerformanceThreadsChanged.fetch_add(1U);
#else
    (void)kind;
#endif
}

void NotePassDrawn(int kind, double seconds) {
    if (kind < 0 || kind > 3) return;
    std::scoped_lock lock(gPassMutex);
    gPassSeconds[kind] += seconds;
    ++gPassCount[kind];
}

std::atomic<int> gPictureKind{-1};
void NotePictureKind(int kind) { gPictureKind.store(kind); }

void NoteEyesDrawn(double seconds, bool interpolated) {
    static std::mutex mutex;
    static uint32_t pictures = 0, interpolations = 0;
    static double total = 0.0, longest = 0.0;
    static auto since = std::chrono::steady_clock::now();
    // The readout's second
    static uint32_t secondPictures = 0;
    static double secondTotal = 0.0;
    static auto secondSince = std::chrono::steady_clock::now();
    if (seconds > 0 && seconds < 60) gEyesUs.Note(static_cast<uint32_t>(seconds * 1e6));
    ResolutionTestEyesDrawn(seconds);
    std::scoped_lock lock(mutex);
    ++pictures;
    interpolations += interpolated ? 1U : 0U;
    total += seconds;
    longest = std::max(longest, seconds);
    const auto now = std::chrono::steady_clock::now();
    ++secondPictures;
    secondTotal += seconds;
    if (const double second = std::chrono::duration<double>(now - secondSince).count(); second >= 1.0) {
        S().ReadPictures.store(static_cast<float>(secondPictures / second));
        S().ReadEyeMs.store(static_cast<float>(secondTotal * 1000.0 / secondPictures));
        secondPictures = 0, secondTotal = 0.0, secondSince = now;
    }
    const double elapsed = std::chrono::duration<double>(now - since).count();
    if (elapsed >= 10.0) {
        Log("%u pictures drawn in %.0f s (%.1f/s, %u interpolated; the game paced to %u Hz): their eyes took "
            "%.1f ms on average on the render thread, %.1f ms at most",
            pictures, elapsed, pictures / elapsed, interpolations, PresentationRateHz(), total * 1000.0 / pictures,
            longest * 1000.0);
        {
            std::scoped_lock passLock(gPassMutex);
            const auto average = [](int kind) {
                return gPassCount[kind] != 0U ? gPassSeconds[kind] * 1000.0 / gPassCount[kind] : 0.0;
            };
            Log("passes per picture: left %.2f ms, right %.2f ms, HUD %.2f ms (%u); the game frames' native pass "
                "%.2f ms (%u, %.1f ms a second)",
                average(0), average(1), average(2), gPassCount[2], average(3), gPassCount[3],
                gPassSeconds[3] * 1000.0 / elapsed);
            for (int kind = 0; kind < 4; ++kind) gPassSeconds[kind] = 0.0, gPassCount[kind] = 0U;
        }
        pictures = interpolations = 0;
        total = longest = 0.0;
        since = now;
    }
}

std::atomic<uint64_t> gMissedPictureSlots{0};

bool WaitForHeadsetFrame() {
    auto& s = S();
    if (s.Fake || !Running() || !CurrentSettings().HeadsetRate) return false;
    // A headset faster than the cap: every n-th of its frames
    const uint32_t every = HeadsetFramesPerPicture(s.DisplayRateHz.load() != 0U ? s.DisplayRateHz.load() : 90U);
    static uint64_t seen = 0;   // render thread
    const auto waitStart = std::chrono::steady_clock::now();
    std::unique_lock lock(s.FrameTickMutex);
    if (!s.FrameTick.wait_for(lock, std::chrono::milliseconds(50 * every),
                              [&] { return s.FrameTicks >= seen + every || s.FrameTicks < seen; }))
        return false;
    // Even pacing's measure: the share of this picture's frames the render thread waited
    {
        const uint32_t hz = s.DisplayRateHz.load() != 0U ? s.DisplayRateHz.load() : 90U;
        const double budget = double(every) / double(hz);
        const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - waitStart).count();
        const float idle = static_cast<float>(std::clamp(waited / budget, 0.0, 1.0));
        s.RenderIdleShare.store(s.RenderIdleShare.load() * 0.95F + idle * 0.05F);
    }
    // A render thread that fell behind starts its count afresh rather than catching up. The picture slots it
    // passed are counted for the game's picture clock (MissedPictureSlots).
    if (seen != 0U && s.FrameTicks >= seen + 2U * every) {
        const uint64_t missed = std::min<uint64_t>((s.FrameTicks - seen) / every - 1U, 240U);
        gMissedPictureSlots.fetch_add(missed, std::memory_order_relaxed);
    }
    seen = s.FrameTicks;
    return true;
}

uint64_t MissedPictureSlots() { return gMissedPictureSlots.load(std::memory_order_relaxed); }

bool PacedByHeadsetFrames() {
    auto& s = S();
    return !s.Fake && Running() && CurrentSettings().HeadsetRate;
}

uint64_t HeadsetFrameCount() {
    auto& s = S();
    std::scoped_lock lock(s.FrameTickMutex);
    return s.FrameTicks;
}

int64_t HeadsetDisplayTimeNs() { return S().CurrentDisplayTime.load(); }

// Submitted after the wait, each picture waits a picture's frames between its drawing and its submit, then as
// many again for the GPU and its beat. Submitted first, the GPU's frames start with the drawing's.
bool SubmitBeforeHeadsetWait() {
    // TRIAEVUM_VR_SUBMIT_FIRST=2, a PC test: the fake headset's pictures too, submitted before the pacer's wait
    static const char* const setting = std::getenv("TRIAEVUM_VR_SUBMIT_FIRST");
    static const bool enabled = setting == nullptr || std::string_view(setting) != "0";
    static const bool fakeToo = setting != nullptr && std::string_view(setting) == "2";
    auto& s = S();
    return enabled && (!s.Fake || fakeToo) && Running() && CurrentSettings().HeadsetRate;
}

void SetMenuOpen(bool open) { S().MenuOpen.store(open); }

void SetMenuOnScreen(bool onScreen) { S().MenuOnScreen.store(onScreen); }
bool MenuOnScreen() { return S().MenuOnScreen.load(); }

void SetPanelFixed(bool fixed) { S().PanelFixed.store(fixed); }

void SetCinema(bool cinema) {
    auto& s = S();
    cinema = cinema && Active() && CurrentSettings().Cinema;
    if (s.GameCinema.exchange(cinema) == cinema) return;
    Log(cinema ? "cinema: the title, file select or a cutscene, on the cinema screen"
               : "cinema over: the game in the headset again, recentred where you look");
    // Majora's Mask VR recentres on every change: where the head looks at the screen becomes forward
    if (!cinema) RequestRecenter();
}

bool GameCinema() { return S().GameCinema.load(); }

uint64_t RecentreCount() { return S().Recentres.load(); }

void SetCinemaTitle(bool title) { S().GameCinemaTitle.store(title); }

bool CinemaTitle() { return S().GameCinemaTitle.load(); }

void SetRenderCinemaTitle(bool title) { S().RenderCinemaTitle.store(title); }

bool CinemaStereo() {
    const auto& settings = CurrentSettings();
    // The title, its intro and the file select are flat unless title_3d is set.
    if (S().RenderCinemaTitle.load() && !settings.TitleStereo) return false;
    return settings.CinemaDepth > 0.0F && StereoActive();
}

void NoteCinemaFocus(float distance) {
    if (std::isfinite(distance)) S().CinemaFocus.store(std::clamp(distance, 30.0F, 3000.0F));
}

float CinemaPictureShift() { return 0.015F * CurrentSettings().CinemaDepth; }

bool RenderCinemaFlatShift(float* ndc) {
    auto& s = S();
    // The left eye's window on the screen starts CinemaPictureShift of the width further right
    // than the right eye's: a flat draw drawn that much further right in the left eye lands on the
    // same place in both
    if (s.RenderEye != 0 || !s.RenderCinema.load() || !CinemaStereo()) return false;
    *ndc = 2.0F * CinemaPictureShift();
    return true;
}

bool RenderCinemaEye(float viewScaleX, float viewScaleY, float* shift) {
    auto& s = S();
    const int eye = s.RenderEye;
    if ((eye != 0 && eye != 1) || !s.RenderCinema.load() || !CinemaStereo() || !(viewScaleX > 0.0F)) return false;
    // The scene camera's projection only (the frustum hook noted it)
    const float gameX = s.GameProjectionX.load(), gameY = s.GameProjectionY.load();
    const auto close = [](float a, float b) { return std::fabs(a - b) <= 0.01F * std::fabs(b); };
    if (!(gameX > 0.0F) || !close(viewScaleX, gameX) || !close(viewScaleY, gameY)) return false;
    // Parallel cameras e apart from the centre: a point at depth d is at (x +- e) sx / d, so the
    // eyes see it 2 e sx / d apart (of the picture's 2 wide): at the look-at distance D that is
    // the picture shift k (CinemaPictureShift, of the width), so e = k D / sx. Slid back by k on
    // the screen, D has no offset and the far distance is k apart: CinemaDepth x 1.5 % of the
    // screen's width, behind it (a deep but comfortable distance; the eyes never diverge).
    const float depth = s.CinemaFocus.load();
    const float e = CinemaPictureShift() * depth / viewScaleX;
    *shift = eye == 0 ? e : -e;   // the world moves opposite to the eye (the left eye is at -x)
    // A mirrored world's projection mirrors view x after this: the shift goes in mirrored, so the
    // left eye still sees from the left - SetWorldMirrored
    if (s.WorldMirrored.load()) *shift = -*shift;
    return true;
}

void SetRenderCinema(bool cinema) { S().RenderCinema.store(cinema); }

bool RenderCinema() { return S().RenderCinema.load(); }

void SetPlayerModelHidden(bool hidden) { S().PlayerModelHidden.store(hidden); }

void SetPlayerHands(uint64_t renderer, bool mirrored) {
    S().HandsRenderer.store(renderer);
    S().HandsMirrored.store(mirrored);
}

namespace {
std::atomic<bool> gHandsHidden{false};   // SetPlayerHandsHidden
} // namespace

void SetPlayerHandsHidden(bool hidden) { gHandsHidden.store(hidden); }

uint64_t PlayerHandsRenderer() { return gHandsHidden.load() ? 0U : S().HandsRenderer.load(); }

bool PlayerHandsMirrored() { return S().HandsMirrored.load(); }

void SetPlayerHoverGlow(uint64_t renderer) { S().HoverGlow.store(renderer); }

uint64_t PlayerHoverGlow() { return S().HoverGlow.load(); }

void SetPlayerGetItemModels(uint64_t first, uint64_t second) {
    S().GetItemModels[0].store(first);
    S().GetItemModels[1].store(second);
}

bool PlayerGetItemModel(uint64_t renderer) {
    const auto& models = S().GetItemModels;
    return renderer != 0U && (models[0].load() == renderer || models[1].load() == renderer);
}

namespace {
std::mutex gItemGetPanelMutex;
ItemGetPanelAnchor gItemGetPanel;   // SetItemGetPanel (game thread), read by the headset thread
} // namespace

void SetItemGetPanel(const ItemGetPanelAnchor& anchor) {
    std::scoped_lock lock(gItemGetPanelMutex);
    if (anchor.On != gItemGetPanel.On)
        Log("the HUD panel %s", anchor.On ? "is placed with the received item" : "follows the head again");
    gItemGetPanel = anchor;
}

bool ItemGetPanel(ItemGetPanelAnchor* out) {
    std::scoped_lock lock(gItemGetPanelMutex);
    *out = gItemGetPanel;
    return gItemGetPanel.On;
}

void ItemGetPanelPose(const ItemGetPanelAnchor& anchor, const float eye[3], const float hudSize[2], Pose* pose,
                      float size[2]) {
    // Turned to the heading (the quad's -z along it), then pitched down to the box: yaw x pitch
    const float yaw = std::atan2(-anchor.Heading[0], -anchor.Heading[1]), pitch = -anchor.Pitch;
    const float sy = std::sin(yaw * 0.5F), cy = std::cos(yaw * 0.5F), sp = std::sin(pitch * 0.5F), cp = std::cos(pitch * 0.5F);
    const float q[4] = {cy * sp, sy * cp, -sy * sp, cy * cp};
    const float scale = anchor.Distance / std::max(0.1F, CurrentSettings().HudDistance);
    size[0] = hudSize[0] * scale, size[1] = hudSize[1] * scale;
    // The box's point on the quad (x right, y up from its centre), straight ahead of the eyes at the distance
    const float box[3] = {(anchor.Box[0] / 400.0F - 0.5F) * size[0], (0.5F - anchor.Box[1] / 240.0F) * size[1], 0.0F};
    const float offset[3] = {-box[0], -box[1], -anchor.Distance};
    float turned[3];
    Rotate(q, offset, turned);
    for (int axis = 0; axis < 3; ++axis) pose->Position[axis] = eye[axis] + turned[axis];
    for (int axis = 0; axis < 4; ++axis) pose->Orientation[axis] = q[axis];
}

void SetWorldMirrored(bool mirrored) {
    if (S().WorldMirrored.exchange(mirrored) != mirrored)
        Log("the world is %s (the game mirrors its view: Master Quest)", mirrored ? "mirrored" : "no longer mirrored");
}

bool WorldMirrored() { return S().WorldMirrored.load(); }

bool HidePlayerModel() {
    auto& s = S();
    return (s.RenderEye == 0 || s.RenderEye == 1 || s.RenderEye == kRenderBothEyes) && !s.RenderCinema.load() &&
           s.PlayerModelHidden.load();
}

Pose RecenterPose() {
    auto& s = S();
    if (s.RecenterRequested.load()) {
        HeadState head;
        if (LatestRenderHead(&head)) (void)GameHead(head.Head);   // takes the request
    }
    std::scoped_lock lock(s.RecenterMutex);
    Pose pose;
    pose.Orientation[0] = 0.0F;
    pose.Orientation[1] = std::sin(s.RecenterYaw * 0.5F);
    pose.Orientation[2] = 0.0F;
    pose.Orientation[3] = std::cos(s.RecenterYaw * 0.5F);
    for (int axis = 0; axis < 3; ++axis) pose.Position[axis] = s.RecenterPosition[axis];
    return pose;
}

float CullWideningScale() {
    const auto& settings = CurrentSettings();
    return settings.GameCameraHead ? 1.0F : std::max(1.0F, settings.CullWidening);
}

void NoteGameProjectionScales(float x, float y) {
    S().GameProjectionX.store(x);
    S().GameProjectionY.store(y);
}

float RenderProjectionNarrowing(float x, float y) {
    auto& s = S();
    if ((s.RenderEye < 0 || s.RenderEye > 1) && s.RenderEye != kRenderBothEyes) return 1.0F;
    if (s.RenderCinema.load()) return 1.0F;
    const float widening = CullWideningScale();
    const float gameX = s.GameProjectionX.load(), gameY = s.GameProjectionY.load();
    if (widening <= 1.0F || !(gameX > 0.0F) || !(gameY > 0.0F)) return 1.0F;
    const auto close = [](float a, float b) { return std::fabs(a - b) <= 0.01F * b; };
    return close(x, gameX) && close(y, gameY) ? widening : 1.0F;
}

bool LatestRenderHead(HeadState* out) {
    auto& s = S();
    if (!s.Available) return false;
    if (s.Fake) {
        FakeHead(out);
        return true;
    }
    std::scoped_lock lock(s.HeadMutex);
    const HeadState& head = s.RenderHead.Valid ? s.RenderHead : s.Head;
    if (!head.Valid) return false;
    *out = head;
    return true;
}

namespace {
struct WristState {
    std::mutex Mutex;
    Fast::Vr::WristScreen Shown;
    Fast::Vr::WristScreen PauseGrid;   // The START menu's item grid in front, where it is shown
    Fast::Vr::WristScreen HudPanel;    // The HUD panel, where it is shown: the pause screens' pointer
    float Dot[3] = {};
    float DotOrientation[4] = {0.0F, 0.0F, 0.0F, 1.0F};
    bool DotOriented = false;          // the dot turned as DotOrientation (on the HUD panel)
    std::chrono::steady_clock::time_point DotUntil{};
};
WristState& Wrist() {
    static WristState state;
    return state;
}
std::atomic<bool> gWristExpanded{false}, gWristNormal{false}, gWristPlain{false}, gWristGrid{false}, gPauseGrid{false};
} // namespace

void SetWristGrid(bool shown) { gWristGrid.store(shown); }

bool WristGridShown() { return gWristGrid.load(); }

void SetPauseGrid(bool shown) {
    if (gPauseGrid.exchange(shown) != shown) Log("the START menu's item grid %s", shown ? "in front" : "gone");
}

bool PauseGridShown() { return gPauseGrid.load(); }

bool LatestWristScreen(WristScreen* out) {
    std::scoped_lock lock(Wrist().Mutex);
    *out = Wrist().Shown;
    return out->Valid;
}

bool LatestPauseGrid(WristScreen* out) {
    std::scoped_lock lock(Wrist().Mutex);
    *out = Wrist().PauseGrid;
    return out->Valid;
}

void SetWristExpanded(bool expanded) {
    if (gWristExpanded.exchange(expanded) != expanded)
        Log("the wrist screen %s", expanded ? "expanded" : "collapsed to its VIEW button");
}

bool WristExpanded() { return gWristExpanded.load(); }

void SetWristScreenNormal(bool normal, bool plain) {
    gWristNormal.store(normal);
    gWristPlain.store(normal && plain);
}

std::atomic<bool> gHudOnWrists{false};
void SetHudOnWrists(bool split) { gHudOnWrists.store(split); }
bool HudOnWrists() { return gHudOnWrists.load(); }

namespace {
std::mutex gAreaNameMutex;
Fast::Vr::AreaNameCard gAreaName;
std::chrono::steady_clock::time_point gAreaNameAt{};
} // namespace
namespace {
std::mutex gSideCardsMutex;
Fast::Vr::SideCards gSideCards;
std::chrono::steady_clock::time_point gSideCardsAt{};
} // namespace
void SetSideCards(const SideCards& cards) {
    std::scoped_lock lock(gSideCardsMutex);
    if (cards.Hash != gSideCards.Hash || cards.Pixels.size() != gSideCards.Pixels.size()) gSideCards = cards;
    else {
        std::copy(std::begin(cards.Size), std::end(cards.Size), std::begin(gSideCards.Size));
        std::copy(&cards.Centre[0][0], &cards.Centre[0][0] + 4, &gSideCards.Centre[0][0]);
        std::copy(std::begin(cards.Alpha), std::end(cards.Alpha), std::begin(gSideCards.Alpha));
    }
    gSideCardsAt = std::chrono::steady_clock::now();
}
bool LatestSideCards(SideCards* out) {
    std::scoped_lock lock(gSideCardsMutex);
    if (gSideCardsAt == std::chrono::steady_clock::time_point{} ||
        std::chrono::steady_clock::now() - gSideCardsAt > std::chrono::milliseconds(250))
        return false;
    if (out != nullptr) *out = gSideCards;
    return true;
}
void SetAreaNameCard(const AreaNameCard& card) {
    // TRIAEVUM_VR_AREA_NAME_DUMP: each new card's pictures as they are captured - the PC's stand-in headset
    // assembles no layers, so this is where its tests see them
    static const bool dump = std::getenv("TRIAEVUM_VR_AREA_NAME_DUMP") != nullptr;
    static uint64_t dumped = 0;
    bool fresh = false;
    {
        std::scoped_lock lock(gAreaNameMutex);
        gAreaName = card;
        gAreaNameAt = std::chrono::steady_clock::now();
        if (dump && !card.Texels.empty() && card.Hash != dumped) dumped = card.Hash, fresh = true;
    }
    if (fresh) Fast::VrVulkan::DumpAreaNameCard(card);
}
// Fresh: drawn by the game in the last quarter of a second - the HUD replay draws it every game frame
// while it shows
bool LatestAreaNameCard(AreaNameCard* out) {
    std::scoped_lock lock(gAreaNameMutex);
    if (gAreaNameAt == std::chrono::steady_clock::time_point{} ||
        std::chrono::steady_clock::now() - gAreaNameAt > std::chrono::milliseconds(250))
        return false;
    // An empty draw notification is for the camera only (nullptr), never for the panel.
    if (out != nullptr && gAreaName.Texels.empty()) return false;
    if (out != nullptr) *out = gAreaName;
    return true;
}

namespace {
std::mutex gAimMutex;
AmmoAtlas gAimGlyphs;
Fast::Vr::AimMarker gAim;
std::chrono::steady_clock::time_point gAimAt{};
} // namespace

void SetAimGlyphs(const AmmoAtlas& atlas) {
    std::scoped_lock lock(gAimMutex);
    gAimGlyphs = atlas;
}

void SetAimMarker(const AimMarker& marker) {
    std::scoped_lock lock(gAimMutex);
    gAim = marker;
    gAimAt = std::chrono::steady_clock::now();
}
void AimMarkerInPicture(const AimMarker& marker, const AppliedView& picture, float out[3]) {
    for (int axis = 0; axis < 3; ++axis) out[axis] = marker.Position[axis];
    // A point fixed to one of the marker's grips, as the picture has that grip
    const auto carried = [&](int index, const float point[3], float to[3]) {
        const int controller = marker.Controllers[index];
        if (controller < 0 || controller > 1 || !picture.Grips[controller].Valid) return false;
        const Pose& then = marker.Grips[index];
        const Pose& now = picture.Grips[controller].Grip;
        const float inverse[4] = {-then.Orientation[0], -then.Orientation[1], -then.Orientation[2], then.Orientation[3]};
        const float from[3] = {point[0] - then.Position[0], point[1] - then.Position[1], point[2] - then.Position[2]};
        float held[3], turned[3];
        Rotate(inverse, from, held);
        Rotate(now.Orientation, held, turned);
        for (int axis = 0; axis < 3; ++axis) to[axis] = now.Position[axis] + turned[axis];
        return true;
    };
    if (marker.Follows == AimMarker::Aim::OneHand) {
        (void)carried(0, marker.Position, out);
    } else if (marker.Follows == AimMarker::Aim::TwoHands) {
        float front[3], back[3];
        if (!carried(0, marker.Ends[0], front) || !carried(1, marker.Ends[1], back)) return;
        const auto distance = [](const float a[3], const float b[3]) {
            return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
        };
        const float apart = distance(front, back);
        if (!(apart > 0.02F)) return;
        const float reach = distance(marker.Position, marker.Ends[0]) / apart;
        for (int axis = 0; axis < 3; ++axis) out[axis] = front[axis] + (front[axis] - back[axis]) * reach;
    }
}
std::atomic<int> gAimAmmo{-1};
void SetAimAmmo(int ammo) { gAimAmmo.store(ammo); }
int LatestAimAmmo() { return gAimAmmo.load(); }
bool LatestAimMarker(AimMarker* out) {
    std::scoped_lock lock(gAimMutex);
    if (!gAim.Shown || std::chrono::steady_clock::now() - gAimAt > std::chrono::milliseconds(150)) return false;
    *out = gAim;
    return true;
}

void SetWristDot(bool shown, const float position[3], const float orientation[4]) {
    std::scoped_lock lock(Wrist().Mutex);
    if (!shown) {
        Wrist().DotUntil = {};
        return;
    }
    for (int axis = 0; axis < 3; ++axis) Wrist().Dot[axis] = position[axis];
    Wrist().DotOriented = orientation != nullptr;
    if (orientation != nullptr)
        for (int axis = 0; axis < 4; ++axis) Wrist().DotOrientation[axis] = orientation[axis];
    Wrist().DotUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
}

bool LatestHudPanel(WristScreen* out) {
    std::scoped_lock lock(Wrist().Mutex);
    *out = Wrist().HudPanel;
    return out->Valid;
}

namespace {
std::mutex gHudCanvasMutex;
float gHudCanvas[4] = {0.0F, 0.0F, 1.0F, 1.0F};
bool gHudCanvasNoted = false;
} // namespace

void NoteHudCanvas(float x, float y, float width, float height) {
    if (!(width > 0.0F) || !(height > 0.0F)) return;
    std::scoped_lock lock(gHudCanvasMutex);
    gHudCanvas[0] = x, gHudCanvas[1] = y, gHudCanvas[2] = width, gHudCanvas[3] = height;
    gHudCanvasNoted = true;
}

bool HudCanvas(float out[4]) {
    std::scoped_lock lock(gHudCanvasMutex);
    for (int i = 0; i < 4; ++i) out[i] = gHudCanvas[i];
    return gHudCanvasNoted;
}

void TopScreenOnPanel(float x, float y, float panelAspect, float out[2], float* pixel) {
    // The top screen fitted in the panel's canvas, centred (in panel widths)
    float canvas[4];
    (void)HudCanvas(canvas);
    const float height = 1.0F / std::max(0.1F, panelAspect), canvasHeight = canvas[3] * height;
    const float unit = std::min(canvas[2] / 400.0F, canvasHeight / 240.0F);
    out[0] = canvas[0] + 0.5F * (canvas[2] - 400.0F * unit) + x * unit;
    out[1] = (canvas[1] * height + 0.5F * (canvasHeight - 240.0F * unit) + y * unit) / height;
    if (pixel != nullptr) *pixel = unit;
}


namespace {
// One of vr.cfg's lines rewritten (the rest of the file kept; added if missing)
void WriteConfigValue(const std::string& key, const std::string& value) {
    std::ifstream in(S().ConfigPath);
    if (!in) return;
    std::string text, line;
    bool replaced = false;
    while (std::getline(in, line)) {
        const size_t start = line.find_first_not_of(" \t");
        if (start != std::string::npos && line.compare(start, key.size(), key) == 0) {   // Every copy of it
            const size_t after = line.find_first_not_of(" \t", start + key.size());
            if (after != std::string::npos && line[after] == '=') {
                line = key + " = " + value;
                replaced = true;
            }
        }
        text += line + "\n";
    }
    in.close();
    if (!replaced) text += key + " = " + value + "\n";
    std::ofstream out(S().ConfigPath, std::ios::trunc);
    if (!out) {
        // A file the game cannot write: on the Quest, one pushed over adb belongs to the shell user and is read-only
        // to the app, so every change would be lost at the next start. Its folder is the app's, so the file is made
        // anew as the app's own.
        std::error_code ignored;
        std::filesystem::remove(S().ConfigPath, ignored);
        out.open(S().ConfigPath, std::ios::trunc);
    }
    if (out) out << text;
    else Log("vr.cfg could not be written (%s): %s = %s is for this run only", S().ConfigPath.c_str(), key.c_str(), value.c_str());
}

void WriteConfigSwitch(const std::string& key, bool on) { WriteConfigValue(key, on ? "1" : "0"); }
} // namespace

bool LockOnEnabled() {
    ReadSettings();
    return S().LockOn.load();
}

void SetLockOnEnabled(bool enabled) {
    auto& s = S();
    ReadSettings();
    if (s.LockOn.exchange(enabled) == enabled) return;
    Log("Z-targeting in first person %s", enabled ? "on" : "off");
    s.Saved.LockOn = s.Config.LockOn = enabled;
    WriteConfigSwitch("lock_on", enabled);
}

bool HudLayerShown() {
    ReadSettings();
    return S().HudLayer.load();
}

void SetHudLayerShown(bool shown) {
    auto& s = S();
    ReadSettings();
    if (s.HudLayer.exchange(shown) == shown) return;
    Log("the HUD panel %s", shown ? "shown" : "hidden");
    s.Saved.HudLayer = s.Config.HudLayer = shown;
    WriteConfigSwitch("hud_layer", shown);
}

bool HudLayerVisible() { return HudLayerShown() || S().MenuOpen.load(); }

bool SettingAppliesAtStart(const std::string& key) {
    return key == "view" || key == "resolution_scale" || key == "foveation" || key == "headset_rate" ||
           key == "stereo" || key == "canvas" || key == "game_camera_head" || key == "fov_scale" ||
           key == "units_per_metre" || key == "hud_panel" || key == "cinema" || key == "frame_rate_cap" ||
           key == "spacewarp" || key == "market_culling" || key == "motion_reuse";
}

const Settings& SavedSettings() {
    ReadSettings();
    return S().Saved;
}

int PendingRestartSettings() {
    ReadSettings();
    const Settings& now = S().Saved;
    const Settings& was = S().AtStart;
    // SettingAppliesAtStart's keys, one each
    return (now.View != was.View) + (now.ResolutionScale != was.ResolutionScale) + (now.Foveation != was.Foveation) +
           (now.HeadsetRate != was.HeadsetRate) + (now.Stereo != was.Stereo) + (now.Canvas != was.Canvas) +
           (now.GameCameraHead != was.GameCameraHead) + (now.FovScale != was.FovScale) +
           (now.UnitsPerMetre != was.UnitsPerMetre) + (now.HudPanel != was.HudPanel) + (now.Cinema != was.Cinema) +
           (now.FrameRateCap != was.FrameRateCap) + (now.SpaceWarpHz != was.SpaceWarpHz) +
           (now.MarketCulling != was.MarketCulling) + (now.MotionReuse != was.MotionReuse);
}

bool SetSetting(const std::string& key, const std::string& value) {
    auto& s = S();
    ReadSettings();
    if (!ApplySetting(s.Saved, key, value)) return false;
    // Read at start: the file and the saved values change, this run keeps its own
    if (SettingAppliesAtStart(key)) {
        Log("setting %s = %s (from the next start)", key.c_str(), value.c_str());
        WriteConfigValue(key, value);
        return true;
    }
    (void)ApplySetting(s.Config, key, value);
    // The settings with state of their own beside the file's value
    if (key == "lock_on") s.LockOn.store(s.Config.LockOn);
    else if (key == "hud_layer") s.HudLayer.store(s.Config.HudLayer);
    else if (key == "vr_vertex_lighting") s.VertexLighting.store(s.Config.VertexLighting);
    else if (key == "vr_lighting") s.EnhancedLighting.store(s.Config.EnhancedLighting);
    if (key == "vr_lighting" || key == "vr_shadows" || key == "vr_grass" || key == "vr_ambient_occlusion" ||
        key == "vr_reflections" || key == "vr_msaa" || key == "vr_aa" || key == "hd_textures")
        Extension::GraphicsSettingsRuntime::Instance().NotifyRenderOverrideChanged();
    if (key == "cpu_level" || key == "gpu_level") s.PerfLevelsChanged.store(true);
    Log("setting %s = %s", key.c_str(), value.c_str());
    WriteConfigValue(key, value);
    return true;
}

Settings ReadSettingsFile(const std::string& path) {
    Settings out = DefaultSettings();
    std::ifstream in(path);
    std::vector<std::string> seen;
    std::string line;
    const auto trim = [](const std::string& text) {
        const size_t first = text.find_first_not_of(" \t\r");
        const size_t last = text.find_last_not_of(" \t\r");
        return first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
    };
    while (std::getline(in, line)) {
        const size_t hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        const size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        const std::string key = trim(line.substr(0, equals));
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;   // The first line of a key counts
        if (ApplySetting(out, key, trim(line.substr(equals + 1)))) seen.push_back(key);
    }
    return out;
}

bool IsSettingKey(const std::string& key) {
    Settings scratch;
    return ApplySetting(scratch, key, key == "view" ? "first_person" : "0");   // (Values that log nothing)
}

bool HeadsetUnfocused() {
    const auto& s = S();
    return !s.Fake && s.SessionCreated.load() && !s.Focused.load() && !s.RuntimeEnded.load();
}

bool RuntimeEndedSession() { return S().RuntimeEnded.load(); }

PerformanceReadout LatestPerformance() {
    auto& s = S();
    PerformanceReadout out;
    out.PicturesPerSecond = s.ReadPictures.load();
    out.EyeMilliseconds = s.ReadEyeMs.load();
    out.NewFrameShare = s.ReadNewShare.load();
    out.DrawToHeadsetMilliseconds = s.ReadLatencyMs.load();
    out.GuestShare = s.ReadGuest.load();
    out.HeadsetHz = s.Fake ? 90U : s.DisplayRateHz.load();
    out.FramesPerPicture = HeadsetFramesPerPicture(out.HeadsetHz != 0U ? out.HeadsetHz : 90U);
    return out;
}

std::string DataDirectory() { return ExecutableDirectory() + "/data"; }

std::string SettingsPath() { return S().ConfigPath; }

void NotePacingScene(int scene) {
    gPacingScene.store(scene, std::memory_order_relaxed);
}

void NoteSceneChange() {
    gSceneChangeNs.store(std::chrono::steady_clock::now().time_since_epoch().count());
}

void NoteGuestSeconds(double seconds) {
    if (seconds > 0 && seconds < 60) gGuestUs.Note(static_cast<uint32_t>(seconds * 1e6));
    static std::mutex mutex;
    static double busy = 0.0;
    static auto since = std::chrono::steady_clock::now();
    std::scoped_lock lock(mutex);
    busy += seconds;
    const auto now = std::chrono::steady_clock::now();
    // Every ten seconds on a headset: the time the game's own code takes, which the GPU's and the eyes' figures
    // do not show.
    static double tenBusy = 0.0, tenLongest = 0.0;
    static uint32_t tenRuns = 0U, tenOver = 0U;
    static auto tenSince = now;
    tenBusy += seconds, tenLongest = std::max(tenLongest, seconds), ++tenRuns;
    if (seconds > 0.0333) ++tenOver;
    if (const double ten = std::chrono::duration<double>(now - tenSince).count(); ten >= 10.0) {
        if (Active() && !S().Fake)
            Log("the game's own code: %.0f ms a second in %u runs (%.1f ms each on average, %.1f ms the longest; %u took over 33 ms)",
                tenBusy / ten * 1000.0, tenRuns, tenRuns != 0U ? tenBusy / tenRuns * 1000.0 : 0.0, tenLongest * 1000.0, tenOver);
        tenBusy = tenLongest = 0.0, tenRuns = tenOver = 0U, tenSince = now;
    }
    if (const double second = std::chrono::duration<double>(now - since).count(); second >= 1.0) {
        S().ReadGuest.store(static_cast<float>(std::min(1.0, busy / second)));
        busy = 0.0, since = now;
    }
}

void NoteGameThreadTime(double busy, double gap, bool held) {
    gGameHeld.store(held, std::memory_order_relaxed);
    gGameLoad.Note(busy, gap);
}

void NoteRenderThreadTime(double busy, double gap) { gRenderLoad.Note(busy, gap); }

bool TakeHeavyPicture(float* gpuMs) {
    enum class Mode { Off, Heavy, Test };
    static const Mode mode = [] {
        const char* text = std::getenv("TRIAEVUM_VR_HEAVY_PICTURES");
        const std::string_view value = text != nullptr ? text : "";
        if (value == "0") return Mode::Off;
        if (value == "test") return Mode::Test;
#if defined(__ANDROID__)
        return Mode::Heavy;
#else
        return value == "1" ? Mode::Heavy : Mode::Off;
#endif
    }();
    if (mode == Mode::Off) return false;
    const uint32_t us = gHeavyPictureUs.exchange(0U, std::memory_order_relaxed);
    if (us == 0U && mode != Mode::Test) return false;
    // Measuring a picture's draws takes the render thread some time of its own: a few seconds apart, not in an area's
    // first seconds, and a hundred a session at most
    static auto last = std::chrono::steady_clock::time_point{};
    static uint32_t taken = 0U;
    const auto now = std::chrono::steady_clock::now();
    if (taken >= 100U || (taken != 0U && now - last < std::chrono::seconds(3)) ||
        now.time_since_epoch().count() - gSceneChangeNs.load() < 5000000000LL)
        return false;
    last = now;
    ++taken;
    *gpuMs = static_cast<float>(us) * 0.001F;
    return true;
}

bool EnhancedLightingOn() {
    ReadSettings();
    return S().EnhancedLighting.load();
}

void SetEnhancedLightingOn(bool on) {
    auto& s = S();
    ReadSettings();
    if (s.EnhancedLighting.exchange(on) == on) return;
    Log("per-pixel lighting in VR %s", on ? "on" : "off");
    s.Saved.EnhancedLighting = s.Config.EnhancedLighting = on;
    WriteConfigSwitch("vr_lighting", on);
    Extension::GraphicsSettingsRuntime::Instance().NotifyRenderOverrideChanged();
}

namespace {
std::atomic<bool> gTexturePackFound{false};
}

// Called as the game starts, before the graphics settings exist; they read this flag when the first picture
// is drawn. The graphics settings are not notified here: they must not be created before their file's
// loader is installed.
void SetTexturePackFound(bool found) { gTexturePackFound.store(found); }

bool TexturePackFound() { return gTexturePackFound.load(std::memory_order_relaxed); }

void SetHeadBounds(float maxOffsetMetres, float liftMetres) {
    gHeadMaxOffset.store(std::isfinite(maxOffsetMetres) && maxOffsetMetres >= 0.0F
                             ? maxOffsetMetres : std::numeric_limits<float>::infinity());
    gHeadLift.store(std::isfinite(liftMetres) ? std::max(0.0F, liftMetres) : 0.0F);
}

void SetRoomOrigin(const float local[3]) {
    for (int axis = 0; axis < 3; ++axis) gRoomOrigin[axis].store(std::isfinite(local[axis]) ? local[axis] : 0.0F);
}

void BeginPresentedView(const AppliedView& drawn) {
    auto& s = S();
    ++s.TracePicture;
    const auto& settings = CurrentSettings();
    const float units = UnitsPerMetre();
    AppliedView presented = drawn;
    // The head's motion since the game's camera update, as a view-space transform: a point the
    // game's view put at v is at R v + t from the head now (R = now^-1 drawn, t = now^-1 (drawn's
    // position - now's), in game units). The recentre cancels out: both views share it.
    float rotation[3][3] = {{1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    float translation[3] = {};
    HeadState now;
    // The game's camera without the head: it stands for the recentre pose, every frame alike, so
    // the head's whole pose is applied here, exactly, whatever the frame or its interpolation
    Pose recentre;
    if (!settings.GameCameraHead) {
        recentre = RecenterPose();
        presented.Head = recentre;
    }
    const bool late = !settings.GameCameraHead || (settings.LateHead && drawn.Serial != 0U);
    if (late && LatestRenderHead(&now)) {
        const float* g = settings.GameCameraHead ? drawn.Head.Orientation : recentre.Orientation;
        const float* n = now.Head.Orientation;
        const float inverse[4] = {-n[0], -n[1], -n[2], n[3]};
        // inverse * g
        const float q[4] = {
            inverse[3] * g[0] + inverse[0] * g[3] + inverse[1] * g[2] - inverse[2] * g[1],
            inverse[3] * g[1] - inverse[0] * g[2] + inverse[1] * g[3] + inverse[2] * g[0],
            inverse[3] * g[2] + inverse[0] * g[1] - inverse[1] * g[0] + inverse[2] * g[3],
            inverse[3] * g[3] - inverse[0] * g[0] - inverse[1] * g[1] - inverse[2] * g[2]};
        for (int column = 0; column < 3; ++column) {
            float axis[3] = {}, turned[3];
            axis[column] = 1.0F;
            Rotate(q, axis, turned);
            for (int row = 0; row < 3; ++row) rotation[row][column] = turned[row];
        }
        if (settings.Positional && units > 0.0F) {
            const float* from = settings.GameCameraHead ? drawn.Head.Position : recentre.Position;
            float head[3] = {now.Head.Position[0] - from[0], now.Head.Position[1] - from[1],
                             now.Head.Position[2] - from[2]};
            if (!settings.GameCameraHead) {
                // The head's lean: what is left of its offset once room-scale's walking has taken up
                // its part (the origin, as the drawn frame's camera had it: that camera stands at
                // Link's eyes), within first person's walls and water (SetHeadBounds)
                float origin[3] = {gRoomOrigin[0].load(), gRoomOrigin[1].load(), gRoomOrigin[2].load()};
                if (drawn.HasRoomOrigin)
                    for (int axis = 0; axis < 3; ++axis) origin[axis] = drawn.RoomOrigin[axis];
                float lean[3] = {head[0] - origin[0], head[1] - origin[1], head[2] - origin[2]};
                const float limit = gHeadMaxOffset.load();
                const float length = std::sqrt(lean[0] * lean[0] + lean[1] * lean[1] + lean[2] * lean[2]);
                if (length > limit)
                    for (float& axis : lean) axis *= limit / length;
                for (int axis = 0; axis < 3; ++axis) head[axis] = lean[axis];
                head[1] += gHeadLift.load();
            }
            const float moved[3] = {-head[0] * units, -head[1] * units, -head[2] * units};
            Rotate(inverse, moved, translation);
        }
        presented.Head = now.Head;
        presented.AppliedXrTime = s.CurrentDisplayTime.load();
        // Tests (the fake head's step mode): pictures drawn across a turn, and one after it
        if (s.Fake) NoteFakeLateLook(q, s.FakeStart);
    }
    // A mirrored world (Master Quest): the game's projection mirrors view x after the view this
    // motion goes on, so it goes on mirrored - conjugated by that reflection (S M S, S = diag(-1, 1,
    // 1): the terms between x and y or z change sign, and x's translation) - and the mirror turns it
    // back into the head's own: a turn to the right turns the picture right, a lean right leans right
    const bool mirrored = s.WorldMirrored.load();
    if (mirrored) {
        rotation[0][1] = -rotation[0][1], rotation[0][2] = -rotation[0][2];
        rotation[1][0] = -rotation[1][0], rotation[2][0] = -rotation[2][0];
        translation[0] = -translation[0];
    }
    bool moved = false;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            s.RenderMotion[row * 4 + column] = rotation[row][column];
            moved = moved || std::fabs(rotation[row][column] - (row == column ? 1.0F : 0.0F)) > 1.0e-7F;
        }
        s.RenderMotion[row * 4 + 3] = translation[row];
        moved = moved || translation[row] != 0.0F;
    }
    s.RenderMotionValid = moved;
    // Each eye's offset along the head's x axis: the world moves opposite to the eye (one picture
    // for both eyes: none). Mirrored (Master Quest), the offset goes in as its mirror image: the
    // game's mirror then has the left eye see from the left (not swapped: depth inside out)
    const bool stereo = StereoActive();
    for (int eye = 0; eye < 2; ++eye)
        s.RenderShift[eye] = stereo ? (mirrored ? drawn.EyeX[eye] : -drawn.EyeX[eye]) * units : 0.0F;
    s.RenderShiftSet = true;
    // Late hands: a frame's hands are placed from the controllers' poses when the game takes them, a whole frame
    // and its way to the headset earlier (about 120 ms on the Quest); each hand is moved on here to where its
    // controller is as this picture is drawn - its turn about the bone's origin and the origin's move, from the
    // grip the frame took (DrawnHand) to the one now (LatestRenderHand), in the game camera's view: a LOCAL
    // direction d is g^-1 d there (g the pose that camera stands for, as the head's motion above), metres times
    // the units. TRIAEVUM_VR_LATE_HANDS=0: off.
    static const bool lateHands = [] {
        const char* value = std::getenv("TRIAEVUM_VR_LATE_HANDS");
        return value == nullptr || value[0] != '0';
    }();
    const auto multiply = [](const float a[4], const float b[4], float out[4]) {
        out[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
        out[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
        out[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
        out[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
    };
    const float* cameraTurn = settings.GameCameraHead ? drawn.Head.Orientation : recentre.Orientation;
    const float cameraInverse[4] = {-cameraTurn[0], -cameraTurn[1], -cameraTurn[2], cameraTurn[3]};
    for (auto& grip : presented.Grips) grip.Valid = false;
    s.RenderHandMotionValid[kChainMotion] = false;
    const LateGripFilter gripFilter = gLateGripFilter.load();
    for (int side = 0; side < 2; ++side) {
        s.RenderHandMotionValid[side] = false;
        const DrawnHand& hand = drawn.Hands[side];
        Pose grip;
        if (!lateHands || !hand.Valid || !(units > 0.0F) || !LatestRenderHand(hand.Controller, &grip)) continue;
        if (gripFilter != nullptr) gripFilter(hand, &grip);
        const float oldInverse[4] = {-hand.Orientation[0], -hand.Orientation[1], -hand.Orientation[2], hand.Orientation[3]};
        float turn[4], half[4], viewTurn[4];
        multiply(grip.Orientation, oldInverse, turn);
        float offset[3], moved[3];
        Rotate(grip.Orientation, hand.Offset, offset);
        for (int axis = 0; axis < 3; ++axis) moved[axis] = grip.Position[axis] + offset[axis] - hand.Origin[axis];
        // A controller lost and found again since that frame took it: not its hand's motion, and the hand stays as the
        // frame has it until a frame has the new place. A fast swing goes as far in a picture's time.
        const float distance = std::sqrt(moved[0] * moved[0] + moved[1] * moved[1] + moved[2] * moved[2]);
        if ((!(distance < 0.6F) || !(std::fabs(turn[3]) > 0.5F)) && HandJumpedSince(hand.Controller, hand.Time)) continue;
        multiply(cameraInverse, turn, half);
        multiply(half, cameraTurn, viewTurn);
        float shift[3];
        Rotate(cameraInverse, moved, shift);
        const float x = viewTurn[0], y = viewTurn[1], z = viewTurn[2], w = viewTurn[3];
        float r[3][3] = {
            {1.0F - 2.0F * (y * y + z * z), 2.0F * (x * y - z * w), 2.0F * (x * z + y * w)},
            {2.0F * (x * y + z * w), 1.0F - 2.0F * (x * x + z * z), 2.0F * (y * z - x * w)},
            {2.0F * (x * z - y * w), 2.0F * (y * z + x * w), 1.0F - 2.0F * (x * x + y * y)},
        };
        // A mirrored world has the hands as the controllers' mirror image: their motion is mirrored too, as the
        // head's is above
        if (mirrored) {
            r[0][1] = -r[0][1], r[0][2] = -r[0][2];
            r[1][0] = -r[1][0], r[2][0] = -r[2][0];
            shift[0] = -shift[0];
        }
        // v' = R (v - pivot) + pivot + shift
        float* m = s.RenderHandMotion[side];
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 3; ++column) m[row * 4 + column] = r[row][column];
            m[row * 4 + 3] = hand.Pivot[row] + shift[row] * units -
                             (r[row][0] * hand.Pivot[0] + r[row][1] * hand.Pivot[1] + r[row][2] * hand.Pivot[2]);
        }
        // Tests: TRIAEVUM_VR_LATE_HAND_NUDGE="x,y,z" moves each corrected hand that much further, in the view's
        // units: what moves with it in a picture is what was found to be its
        struct Nudge {
            float At[3] = {0.0F, 0.0F, 0.0F};
        };
        static const Nudge nudge = [] {
            Nudge out;
            if (const char* value = std::getenv("TRIAEVUM_VR_LATE_HAND_NUDGE"); value != nullptr)
                (void)std::sscanf(value, "%f,%f,%f", &out.At[0], &out.At[1], &out.At[2]);
            return out;
        }();
        for (int row = 0; row < 3; ++row) m[row * 4 + 3] += nudge.At[row];
        s.RenderHandMotionValid[side] = true;
        if (hand.Controller >= 0 && hand.Controller < 2) presented.Grips[hand.Controller] = {true, grip};
        // TRIAEVUM_VR_HAND_TRACE: now and then, the hand's origin as drawn and where it is moved to, with the
        // times of the grips - the fake hands' later frames, drawn with a grip of that time, must agree
        if (static const bool trace = std::getenv("TRIAEVUM_VR_HAND_TRACE") != nullptr; trace) {
            static uint32_t pictures = 0U;
            HandSample now;
            if (++pictures % 5U == 1U && LatestHand(hand.Controller, &now))
                std::fprintf(stderr, "TRIAEVUM_VR_LATE_HAND side %d drawn %.4f now %.4f pivot %.2f %.2f %.2f moved %.2f %.2f %.2f turn %.1f\n",
                             side, hand.Time, now.Time, hand.Pivot[0], hand.Pivot[1], hand.Pivot[2], hand.Pivot[0] + shift[0] * units,
                             hand.Pivot[1] + shift[1] * units, hand.Pivot[2] + shift[2] * units,
                             2.0 * std::acos(std::min(1.0F, std::fabs(turn[3]))) * 57.29578);
        }
    }
    // The title's filter on the hands' motions (a held sword kept out of the shield in the other hand)
    if (const LateHandsFilter filter = gLateHandsFilter.load(); filter != nullptr && units > 0.0F)
        filter(drawn, s.RenderHandMotion, s.RenderHandMotionValid);
    if (s.RenderHandMotionValid[1]) {
        const float* m = s.RenderHandMotion[1];
        if (drawn.HandsTogether) {
            std::memcpy(s.RenderHandMotion[0], m, sizeof(s.RenderHandMotion[0]));
            s.RenderHandMotionValid[0] = true;
        }
        // The chain: each point moved by the hand end's own move, by how far along from the hook it is
        // (x' = x + move (x - hook) . along / length^2); one hardly out yet goes with the hand whole
        if (drawn.ChainValid) {
            const float* hook = drawn.ChainHook;
            const float* end = drawn.ChainHand;
            const float along[3] = {end[0] - hook[0], end[1] - hook[1], end[2] - hook[2]};
            const float length2 = along[0] * along[0] + along[1] * along[1] + along[2] * along[2];
            float* chain = s.RenderHandMotion[kChainMotion];
            if (length2 > 4.0F) {
                const float from = (hook[0] * along[0] + hook[1] * along[1] + hook[2] * along[2]) / length2;
                for (int row = 0; row < 3; ++row) {
                    const float move = m[row * 4] * end[0] + m[row * 4 + 1] * end[1] + m[row * 4 + 2] * end[2] +
                                       m[row * 4 + 3] - end[row];
                    for (int column = 0; column < 3; ++column)
                        chain[row * 4 + column] = (row == column ? 1.0F : 0.0F) + move * along[column] / length2;
                    chain[row * 4 + 3] = -move * from;
                }
            } else {
                std::memcpy(chain, m, sizeof(s.RenderHandMotion[kChainMotion]));
            }
            s.RenderHandMotionValid[kChainMotion] = true;
        }
    }
    // TRIAEVUM_VR_UNDER_TRACE=1: the darkness each picture is drawn for, under the ground - what the headset is
    // handed with it
    if (static const bool underTrace = std::getenv("TRIAEVUM_VR_UNDER_TRACE") != nullptr; underTrace) {
        static float lastTraced = 0.0F;   // Render thread
        if (presented.Darkness > 0.0F || lastTraced > 0.0F)
            std::fprintf(stderr, "TRIAEVUM_VR under the ground: a picture drawn for game frame %llu, darkened %.2f\n",
                         static_cast<unsigned long long>(presented.Serial), presented.Darkness);
        lastTraced = presented.Darkness;
    }
    SetPresentedView(presented);
}

bool RenderHeadMotion(float out[12]) {
    auto& s = S();
    const int eye = s.RenderEye;
    if ((eye < 0 || eye > 1) && eye != kRenderBothEyes) return false;
    if (!s.RenderMotionValid || s.RenderCinema.load()) return false;
    std::memcpy(out, s.RenderMotion, sizeof(s.RenderMotion));
    return true;
}

bool HandSteadyTrace() {
    static const bool trace = std::getenv("TRIAEVUM_VR_HAND_STEADY_TRACE") != nullptr;
    return trace;
}

void TraceRenderHand(int side, const float wrist[3]) {
    auto& s = S();
    if (!HandSteadyTrace() || side < 0 || side > 1) return;
    // Once a picture for each hand: the first eye's pass (or both eyes')
    static uint64_t traced[2] = {0U, 0U};   // Render thread
    if (s.RenderEye == 1 || traced[side] == s.TracePicture) return;
    traced[side] = s.TracePicture;
    const AppliedView view = PresentedView();
    std::fprintf(stderr, "TRIAEVUM_VR_HAND_STEADY picture %llu frame %llu alpha %.3f kind %d side %d wrist %.3f %.3f %.3f "
                 "head %.3f %.3f %.3f\n",
                 static_cast<unsigned long long>(s.TracePicture), static_cast<unsigned long long>(view.Serial),
                 view.SampleAlpha, gPictureKind.load(), side, wrist[0], wrist[1], wrist[2], s.RenderMotion[3],
                 s.RenderMotion[7], s.RenderMotion[11]);
}

bool RenderHandMotion(int side, float out[12]) {
    auto& s = S();
    const int eye = s.RenderEye;
    if (side < 0 || side > kChainMotion || ((eye < 0 || eye > 1) && eye != kRenderBothEyes)) return false;
    if (!s.RenderHandMotionValid[side] || s.RenderCinema.load()) return false;
    std::memcpy(out, s.RenderHandMotion[side], sizeof(s.RenderHandMotion[side]));
    return true;
}

void NoteLowerScreen(uint64_t renderTargetNamespace, uint32_t outputAddress) {
    auto& s = S();
    s.LowerNamespace.store(renderTargetNamespace);
    // The lower screen is double-buffered: the address alternates, the first one is logged.
    if (s.LowerAddress.exchange(outputAddress) == 0U)
        Log("lower screen: display transfer to 0x%08X (namespace %llu)", outputAddress,
            static_cast<unsigned long long>(renderTargetNamespace));
}

bool LowerScreen(uint64_t* renderTargetNamespace, uint32_t* outputAddress) {
    auto& s = S();
    const uint32_t address = s.LowerAddress.load();
    if (address == 0U || CurrentSettings().LowerScreen == LowerScreenAnchor::Off) return false;
    *renderTargetNamespace = s.LowerNamespace.load();
    *outputAddress = address;
    return true;
}

bool FrustumHalfAngles(float pictureAspect, Fov* out) {
    auto& s = S();
    if (!s.Available || !(pictureAspect > 0.0F) || !std::isfinite(pictureAspect)) return false;
    Fov eyes[2];
    if (s.Fake) {
        HeadState head;
        FakeHead(&head);
        eyes[0] = head.Eyes[0];
        eyes[1] = head.Eyes[1];
    } else {
        std::scoped_lock lock(s.HeadMutex);
        if (!s.FovKnown) return false;
        eyes[0] = s.EyeFov[0];
        eyes[1] = s.EyeFov[1];
    }
    // The union of both eyes' tangents: one picture covers what each eye sees.
    float left = std::min(std::tan(eyes[0].Left), std::tan(eyes[1].Left));
    float right = std::max(std::tan(eyes[0].Right), std::tan(eyes[1].Right));
    float up = std::max(std::tan(eyes[0].Up), std::tan(eyes[1].Up));
    float down = std::min(std::tan(eyes[0].Down), std::tan(eyes[1].Down));
    const float scale = CurrentSettings().FovScale;
    left *= scale, right *= scale, up *= scale, down *= scale;
    // Widen one axis about its centre to the picture's shape: square pixels, nothing the eyes see cut.
    const float width = right - left, height = up - down;
    if (!(width > 0.0F) || !(height > 0.0F)) return false;
    if (width / height < pictureAspect) {
        const float centre = (left + right) * 0.5F, half = height * pictureAspect * 0.5F;
        left = centre - half, right = centre + half;
    } else {
        const float centre = (up + down) * 0.5F, half = width / pictureAspect * 0.5F;
        down = centre - half, up = centre + half;
    }
    *out = {std::atan(left), std::atan(right), std::atan(up), std::atan(down)};
    return true;
}

bool EyeFields(Fov out[2]) {
    auto& s = S();
    if (!s.Available) return false;
    if (s.Fake) {
        HeadState head;
        FakeHead(&head);
        out[0] = head.Eyes[0], out[1] = head.Eyes[1];
        return true;
    }
    std::scoped_lock lock(s.HeadMutex);
    if (!s.FovKnown) return false;
    out[0] = s.EyeFov[0], out[1] = s.EyeFov[1];
    return true;
}

int EyeCrop() {
    static const int crop = [] {
        const char* value = std::getenv("TRIAEVUM_VR_EYE_CROP");
        // On by default. With the pictures copied to the headset, the cut costs the Quest 3 about 1.2 GB of memory in
        // the copies' driver scratch; drawn straight into the headset's images there is none, and the cut saves about
        // 1.5 to 2 ms of GPU time a picture. With the copies (TRIAEVUM_VR_DIRECT=0) it stays off unless asked for.
        const int chosen = value != nullptr ? std::clamp(static_cast<int>(std::strtol(value, nullptr, 10)), 0, 2)
                                            : Fast::VrVulkan::DirectEnabled() ? 2 : 0;
        Log("each eye's picture cut to its own view: %s", chosen == 0 ? "no (TRIAEVUM_VR_EYE_CROP=0, or the pictures copied)"
                                                         : chosen == 1 ? "the scan-out only (TRIAEVUM_VR_EYE_CROP=1)"
                                                                       : "the scan-out and the eyes' drawing");
        return chosen;
    }();
    return crop;
}

void Rotate(const float q[4], const float v[3], float out[3]) {
    // v + 2w (u x v) + 2 u x (u x v), u = q.xyz
    const float ux = q[0], uy = q[1], uz = q[2], w = q[3];
    const float tx = 2.0F * (uy * v[2] - uz * v[1]);
    const float ty = 2.0F * (uz * v[0] - ux * v[2]);
    const float tz = 2.0F * (ux * v[1] - uy * v[0]);
    out[0] = v[0] + w * tx + (uy * tz - uz * ty);
    out[1] = v[1] + w * ty + (uz * tx - ux * tz);
    out[2] = v[2] + w * tz + (ux * ty - uy * tx);
}

#ifndef ENABLE_OOT3D_VULKAN
bool Start() {
    if (!Requested()) return false;
    auto& s = S();
    if (s.Started) return s.Available;
    s.Started = true;
    ReadSettings();
    if (s.Fake) {
        s.Available = true, s.Running = true, s.EyeWidth = 1440, s.EyeHeight = 1584;
        Log("fake headset: no OpenXR runtime; the camera follows a slowly turning head");
    } else {
        Log("this build has no Vulkan renderer: VR is off");
    }
    return s.Available;
}
#endif

} // namespace Fast::Vr

#ifdef ENABLE_OOT3D_VULKAN

namespace Fast::Vr {
// The headset thread's synced controllers (false: none this frame).
void PublishControllers(const ControllerState& controls, bool valid);
void PublishHand(int hand, const HandSample& sample);
} // namespace Fast::Vr

namespace Fast::VrVulkan {
namespace {

using Fast::Vr::Log;

#define TRIAEVUM_XR_FUNCTIONS(X)                                                                   \
    X(xrEnumerateInstanceExtensionProperties) X(xrCreateInstance) X(xrDestroyInstance)            \
    X(xrGetInstanceProperties) X(xrResultToString) X(xrGetSystem) X(xrGetSystemProperties)          \
    X(xrEnumerateViewConfigurationViews) X(xrCreateSession) X(xrDestroySession) X(xrBeginSession)   \
    X(xrEndSession) X(xrRequestExitSession) X(xrCreateReferenceSpace) X(xrDestroySpace)             \
    X(xrEnumerateSwapchainFormats) X(xrCreateSwapchain) X(xrDestroySwapchain)                       \
    X(xrEnumerateSwapchainImages) X(xrAcquireSwapchainImage) X(xrWaitSwapchainImage)                \
    X(xrReleaseSwapchainImage) X(xrPollEvent) X(xrWaitFrame) X(xrBeginFrame) X(xrEndFrame)          \
    X(xrLocateViews) X(xrGetVulkanGraphicsRequirements2KHR) X(xrCreateVulkanInstanceKHR)           \
    X(xrGetVulkanGraphicsDevice2KHR) X(xrCreateVulkanDeviceKHR) X(xrStringToPath)                  \
    X(xrCreateActionSet) X(xrDestroyActionSet) X(xrCreateAction)                                    \
    X(xrSuggestInteractionProfileBindings) X(xrAttachSessionActionSets) X(xrCreateActionSpace)      \
    X(xrSyncActions) X(xrLocateSpace) X(xrGetActionStateBoolean) X(xrGetActionStateFloat)             \
    X(xrGetActionStateVector2f) X(xrApplyHapticFeedback)

// Held copies per set: the newest one being written, the newest the GPU has finished (the one the
// headset takes), the ones the headset's copies still read, and slack for the GPU running a frame
// or two behind the render thread.
constexpr uint32_t kHeld = 5;
constexpr int kMainSet = 0;    // the game's picture
constexpr int kLowerSet = 1;   // the 3DS lower screen
constexpr int kHudSet = 2;     // the HUD panel
constexpr int kSets = 3;

const char* SetName(int set) {
    return set == kMainSet ? "picture" : set == kLowerSet ? "lower screen" : "HUD";
}

// A dialogue page's larger copy in the HUD image (NoteHudWords): its place there, how much larger it is than the page
// on the panel, and where on the panel that is
struct HudWords {
    bool Shown = false;
    float X = 0.0F, Y = 0.0F, Width = 0.0F, Height = 0.0F, Scale = 1.0F, PanelX = 0.0F, PanelY = 0.0F;

    // Whole pixels of the image for a layer, and that layer's middle and size in the panel's pixels
    XrRect2Di Rect(float (&middle)[2], float (&size)[2]) const {
        const int32_t left = static_cast<int32_t>(std::floor(X)), top = static_cast<int32_t>(std::floor(Y));
        const int32_t right = static_cast<int32_t>(std::ceil(X + Width)), bottom = static_cast<int32_t>(std::ceil(Y + Height));
        middle[0] = PanelX + (0.5F * static_cast<float>(left + right) - X) / Scale;
        middle[1] = PanelY + (0.5F * static_cast<float>(top + bottom) - Y) / Scale;
        size[0] = static_cast<float>(right - left) / Scale, size[1] = static_cast<float>(bottom - top) / Scale;
        return {{left, top}, {right - left, bottom - top}};
    }
};
HudWords gHudWords;   // Render thread: the HUD image's as it is now

struct HeldImage {
    VkImage Image = VK_NULL_HANDLE;
    VkDeviceMemory Memory = VK_NULL_HANDLE;
    uint32_t Width = 0, Height = 0;
    VkFormat Format = VK_FORMAT_UNDEFINED;
    uint64_t Value = 0;            // the timeline value whose signal completes its copy
    Fast::Vr::AppliedView View;
    uint64_t Frame = 0;            // render frame that wrote it (0: never)
    bool XrBusy = false;           // the headset thread is copying from it
    bool Stereo = false;           // both eyes side by side (left half, right half)
    bool Cinema = false;           // a flat picture for the cinema screen, at CinemaPicture
    VkRect2D CinemaPicture{};
    uint8_t Menu = 0U;             // the HUD's: the menu state it was drawn with (Fast::Vr::SetRenderMenu's bits)
    Fast::Vr::DialoguePage Dialogue;   // ... and the dialogue page in it (Fast::Vr::SetRenderDialogue)
    HudWords Words;                    // ... and that page's larger copy
    // Dynamic resolution: each eye's drawn part of this image (HasParts; else its two halves)
    bool HasParts = false;
    VkRect2D Parts[2]{};
    // The parts cut to each eye's view (Fast::Vr::EyeCrop): the field of view each is shown over
    bool HasPartFields = false;
    Fast::Vr::Fov PartFields[2]{};
    // SpaceWarp's motion vectors and depth drawn for it (both eyes side by side, in TRANSFER_SRC; the renderer's
    // motion pass, NoteMotion): none - zero motion
    VkImage MotionColor = VK_NULL_HANDLE, MotionDepth = VK_NULL_HANDLE;
    // ... already in headset images of its own, written with the picture (XrState::WarpSlots); -1: not
    int WarpSlot = -1;
};

struct HeldSet {
    HeldImage Held[kHeld];
    int Latest = -1;               // the newest written held image
};

struct Retired {
    VkImage Image;
    VkDeviceMemory Memory;
    uint64_t Frame;
};

struct XrState {
    PFN_xrGetInstanceProcAddr Gipa = nullptr;
#define TRIAEVUM_XR_FIELD(name) PFN_##name name = nullptr;
    TRIAEVUM_XR_FUNCTIONS(TRIAEVUM_XR_FIELD)
#undef TRIAEVUM_XR_FIELD
    XrInstance Instance = XR_NULL_HANDLE;
    XrSystemId System = XR_NULL_SYSTEM_ID;
    bool Enabled = false;          // a real runtime and headset (not the fake)

    VkInstance VkInstanceHandle = VK_NULL_HANDLE;
    VkPhysicalDevice Physical = VK_NULL_HANDLE;
    VkDevice Device = VK_NULL_HANDLE;
    uint32_t Family = 0, QueueIndex = 0;
    VkQueue Queue = VK_NULL_HANDLE;        // the headset thread's (the session's binding queue)
    VkQueue RenderQueue = VK_NULL_HANDLE;  // the fake headset's dump: the renderer's, render thread only
    VkSemaphore Timeline = VK_NULL_HANDLE;
    uint64_t TimelineValue = 0;    // render thread: the last value handed out
    uint64_t PendingValue = 0;     // render thread: recorded, not yet in a submission
    VkPhysicalDeviceMemoryProperties MemoryProperties{};

    std::mutex HeldMutex;          // the held images, between the render and headset threads
    HeldSet Sets[kSets];
    uint64_t RenderFrames = 0;
    std::vector<Retired> RetiredImages;
    bool Dumped = false;
    std::atomic<const char*> DumpLabel{nullptr};   // a requested dump (render thread), and the
    uint64_t DumpAfterFrame = 0;                   // copy it waits for
    std::mutex IssueMutex;                         // Log an issue's pictures: their folder (game
    std::string IssueFolder;                       // thread), taken by the render thread's dump

    std::thread Thread;
    std::atomic<bool> Stop{false};
    std::string RuntimeDescription;        // the runtime and headset, for the log file
    // XR_FB_display_refresh_rate, where the runtime has it: the headset is asked for the frame cap
    bool RefreshRateExtension = false;
    PFN_xrEnumerateDisplayRefreshRatesFB EnumerateDisplayRefreshRates = nullptr;
    PFN_xrRequestDisplayRefreshRateFB RequestDisplayRefreshRate = nullptr;
    // XR_EXT_performance_settings (Quest standalone): sustained high CPU and GPU levels, asked for as
    // the session becomes ready and again on each focus, as Majora's Mask VR does
    PFN_xrPerfSettingsSetPerformanceLevelEXT SetPerformanceLevel = nullptr;
    // XR_KHR_android_thread_settings (Quest): the game's, render and headset threads marked for the
    // runtime's scheduler (Fast::Vr::RegisterPerformanceThread)
#if defined(__ANDROID__)
    PFN_xrSetAndroidApplicationThreadKHR SetAndroidThread = nullptr;
#endif
    // XR_FB_composition_layer_settings (Quest): sharpening and supersampling of the picture's layer
    bool LayerSettingsExtension = false;
    bool AutoFilterExtension = false;   // XR_META_automatic_layer_filter: the runtime picks from the filters asked for
    bool ColorScaleExtension = false;   // XR_KHR_composition_layer_color_scale_bias: the aim marker's fade
    // Application SpaceWarp (Settings::SpaceWarp): XR_FB_space_warp enabled - only when asked for, since enabling
    // it alone changes the runtime's frame timing (Phase Sync) - its motion-vector size, and the display's own
    // refresh rate (XR_FB_display_refresh_rate's xrGetDisplayRefreshRateFB: the period the runtime reports
    // doubles while it makes every other frame). SpaceWarpDead: off for the rest of the session.
    bool SpaceWarpExtension = false;
    std::atomic<bool> SpaceWarpDead{false};
    uint32_t SpaceWarpWidth = 0, SpaceWarpHeight = 0;
    std::atomic<int> SpaceWarpDepthFormat{0};   // Its depth swapchains' format, once painted: the motion pass's
    PFN_xrGetDisplayRefreshRateFB GetDisplayRefreshRate = nullptr;
#if defined(__ANDROID__)
    void* JavaVm = nullptr;        // the app's Java VM and activity (a global reference) for the loader
    void* JavaActivity = nullptr;
#endif
    // GPU markers around the headset thread's copies (VK_AMD_buffer_marker, which the breadcrumbs
    // enable): per set, the number of the copy last started and last finished. On a lost device
    // they show whether one of these copies was on the GPU.
    PFN_vkCmdWriteBufferMarkerAMD WriteMarker = nullptr;
    // The timeline semaphore's Vulkan 1.2 calls, from the device (Android's API-29 libvulkan
    // exports only Vulkan 1.1; the _KHR names for a 1.1 device with the extension)
    PFN_vkGetSemaphoreCounterValue GetCounter = nullptr;
    PFN_vkWaitSemaphores WaitSemaphores = nullptr;
    VkBuffer MarkerBuffer = VK_NULL_HANDLE;
    VkDeviceMemory MarkerMemory = VK_NULL_HANDLE;
    volatile uint32_t* Markers = nullptr;   // [set * 2] started, [set * 2 + 1] finished
    uint32_t CopiesRecorded[3] = {};
    // Held by the headset thread around everything that may use its queue (its copies and the
    // runtime's calls that submit on it), and by DeviceWaitIdle: vkDeviceWaitIdle needs all queues.
    std::timed_mutex QueueMutex;
    std::atomic<bool> Abandoned{false};    // the headset thread was left to the process's exit
    // Bumped when a held image or a headset swapchain is made: the headset thread's pre-recorded
    // copies (CachedHeldCopies) name the old images and are dropped
    std::atomic<uint32_t> CopyGeneration{0};
    std::atomic<bool> DeviceLost{false};   // the renderer's or the headset thread's submission failed so
    std::atomic<bool> ThreadDone{false};   // the headset thread has returned
    std::atomic<bool> Bound{false};
    bool FakeBound = false;

    // The eyes' picture drawn straight into headset images (gfx_vulkan_openxr.h, "direct"): the slots.
    // Under HeldMutex but for what is said to be one thread's.
    struct DirectSlot {
        XrSwapchain Handle = XR_NULL_HANDLE;      // The fake headset: none
        uint32_t First = 0U, Count = 0U;          // its images in DirectImages
        VkDeviceMemory Memory = VK_NULL_HANDLE;   // The fake headset's own image
        uint32_t Acquired = 0U;                   // render thread: the image drawn last (its index in the slot)
        bool Shown = false;                       // the headset's layer names this slot
        HeldImage Info;                           // the picture it holds (Frame 0: none yet, or being drawn)
    };
    // As the held images: the newest written, the newest finished, the one shown, and slack
    static constexpr int kDirectSlots = 5;
    DirectSlot Direct[kDirectSlots];
    std::vector<VkImage> DirectImages;            // every slot's images, as the renderer adopts them
    VkFormat DirectFormat = VK_FORMAT_UNDEFINED, DirectWantFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D DirectExtent{}, DirectWantExtent{};
    bool DirectMade = false;                      // slots of DirectFormat and DirectExtent exist
    bool DirectInUse = false;                     // the renderer holds views of their images
    bool DirectFailed = false;                    // they could not be made, or failed: the copies from now on
    int DirectLatest = -1;                        // the slot written last
    int DirectDrawing = -1;                       // render thread: the slot acquired for the frame being drawn
    bool DirectPendingValid = false;              // render thread: DirectRecordEnd noted the frame's picture
    HeldImage DirectPending;
    std::atomic<uint32_t> DirectGeneration{0U};
    // SpaceWarp's images for each direct slot's picture: the left eye's motion and depth, the right eye's. Written by
    // the picture's own commands and finished with it, so nothing is left to do as the picture is shown, and a picture
    // shown again still has its own depth. Made by the headset thread (EnsureWarpSlots). Under HeldMutex.
    struct WarpImages {
        XrSwapchain Handles[4] = {};
        std::vector<VkImage> Images[4];
        uint32_t Acquired[4] = {};                // render thread: the images taken for the frame being drawn
        bool Made = false, Held = false;          // Held: taken from the runtime, not yet given back
    };
    WarpImages WarpSlots[kDirectSlots];
    bool WarpSlotsFailed = false;                 // they could not be made, or taken: handed over as shown from now on
};

XrState& X() {
    static XrState state;
    return state;
}

const char* XrError(XrResult result) {
    static thread_local char text[XR_MAX_RESULT_STRING_SIZE];
    auto& x = X();
    if (x.Instance != XR_NULL_HANDLE && x.xrResultToString != nullptr &&
        x.xrResultToString(x.Instance, result, text) == XR_SUCCESS)
        return text;
    std::snprintf(text, sizeof(text), "XrResult %d", static_cast<int>(result));
    return text;
}

// ---- quaternions (x, y, z, w)
void QuatAxis(float ax, float ay, float az, float angle, float out[4]) {
    const float s = std::sin(angle * 0.5F);
    out[0] = ax * s, out[1] = ay * s, out[2] = az * s, out[3] = std::cos(angle * 0.5F);
}

void QuatMul(const float a[4], const float b[4], float out[4]) {
    const float x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    const float y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    const float z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    const float w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
    out[0] = x, out[1] = y, out[2] = z, out[3] = w;
}

// ---- the runtime: manifest, DLL, negotiation
bool ManifestLibrary(const std::string& manifest, std::string* library) {
    std::ifstream in(manifest, std::ios::binary);
    if (!in) return Log("cannot read the runtime manifest %s", manifest.c_str()), false;
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const size_t key = text.find("\"library_path\"");
    if (key == std::string::npos) return Log("no library_path in %s", manifest.c_str()), false;
    size_t p = text.find(':', key + 14);
    if (p != std::string::npos) p = text.find('"', p);
    if (p == std::string::npos) return Log("malformed library_path in %s", manifest.c_str()), false;
    std::string lib;
    for (++p; p < text.size() && text[p] != '"'; ++p) {
        if (text[p] == '\\' && p + 1 < text.size()) ++p;   // \\ and \/ escapes
        lib += text[p];
    }
    const bool absolute = !lib.empty() && (lib[0] == '/' || lib[0] == '\\' || (lib.size() > 1 && lib[1] == ':'));
    if (absolute) {
        *library = lib;
    } else {
        const size_t slash = manifest.find_last_of("\\/");
        *library = slash == std::string::npos ? lib : manifest.substr(0, slash + 1) + lib;
    }
    return true;
}

bool ActiveManifest(std::string* manifest) {
    if (const char* overridePath = std::getenv("XR_RUNTIME_JSON"); overridePath && *overridePath) {
        *manifest = overridePath;
        return true;
    }
#ifdef _WIN32
    char value[1024];
    DWORD size = sizeof(value);
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Khronos\\OpenXR\\1", "ActiveRuntime", RRF_RT_REG_SZ,
                     nullptr, value, &size) == ERROR_SUCCESS && value[0] != '\0') {
        *manifest = value;
        return true;
    }
#endif
    Log("no active OpenXR runtime in the registry (Virtual Desktop, SteamVR or Meta Quest Link must be installed)");
    return false;
}

bool LoadRuntime() {
#ifdef _WIN32
    std::string manifest, library;
    if (!ActiveManifest(&manifest)) return false;
    if (manifest.size() > 5 && _stricmp(manifest.c_str() + manifest.size() - 5, ".json") == 0) {
        if (!ManifestLibrary(manifest, &library)) return false;
    } else {
        library = manifest;
    }
    HMODULE dll = LoadLibraryExA(library.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (dll == nullptr) return Log("cannot load the OpenXR runtime %s", library.c_str()), false;
    auto negotiate = reinterpret_cast<PFN_xrNegotiateLoaderRuntimeInterface>(
        reinterpret_cast<void*>(GetProcAddress(dll, "xrNegotiateLoaderRuntimeInterface")));
    if (negotiate == nullptr) return Log("%s is not an OpenXR runtime", library.c_str()), false;
    XrNegotiateLoaderInfo loaderInfo{};
    loaderInfo.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
    loaderInfo.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
    loaderInfo.structSize = sizeof(loaderInfo);
    loaderInfo.minInterfaceVersion = 1;
    loaderInfo.maxInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
    loaderInfo.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
    loaderInfo.maxApiVersion = XR_CURRENT_API_VERSION;
    XrNegotiateRuntimeRequest request{};
    request.structType = XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST;
    request.structVersion = XR_RUNTIME_INFO_STRUCT_VERSION;
    request.structSize = sizeof(request);
    if (negotiate(&loaderInfo, &request) != XR_SUCCESS || request.getInstanceProcAddr == nullptr)
        return Log("the OpenXR runtime %s refused the loader interface", library.c_str()), false;
    X().Gipa = request.getInstanceProcAddr;
    Log("OpenXR runtime %s (manifest %s), api %u.%u.%u", library.c_str(), manifest.c_str(),
        XR_VERSION_MAJOR(request.runtimeApiVersion), XR_VERSION_MINOR(request.runtimeApiVersion),
        XR_VERSION_PATCH(request.runtimeApiVersion));
    return true;
#elif defined(__ANDROID__)
    // As Majora's Mask VR's Quest build (runtime_android_session.inc): the Khronos loader packaged with the app,
    // initialised with the Java VM and the activity (XR_KHR_loader_init_android) before any instance
    void* loader = dlopen("libopenxr_loader.so", RTLD_NOW | RTLD_LOCAL);
    if (loader == nullptr) return Log("no OpenXR loader in this APK (%s)", dlerror()), false;
    X().Gipa = reinterpret_cast<PFN_xrGetInstanceProcAddr>(dlsym(loader, "xrGetInstanceProcAddr"));
    if (X().Gipa == nullptr) return Log("libopenxr_loader.so has no xrGetInstanceProcAddr"), false;
    if (!TriAevumAndroidJavaContext(&X().JavaVm, &X().JavaActivity) || X().JavaVm == nullptr ||
        X().JavaActivity == nullptr)
        return Log("no Android activity for the OpenXR loader"), false;
    PFN_xrInitializeLoaderKHR initialize = nullptr;
    if (X().Gipa(XR_NULL_HANDLE, "xrInitializeLoaderKHR", reinterpret_cast<PFN_xrVoidFunction*>(&initialize)) !=
            XR_SUCCESS || initialize == nullptr)
        return Log("the OpenXR loader has no xrInitializeLoaderKHR"), false;
    XrLoaderInitInfoAndroidKHR loaderInfo{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    loaderInfo.applicationVM = X().JavaVm;
    loaderInfo.applicationContext = X().JavaActivity;
    const XrResult initialized = initialize(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&loaderInfo));
    if (initialized != XR_SUCCESS)
        return Log("xrInitializeLoaderKHR failed (%d)", static_cast<int>(initialized)), false;
    Log("OpenXR loader (APK) initialised for the Android activity");
    return true;
#else
    Log("OpenXR runtimes are loaded on Windows and Android only in this build");
    return false;
#endif
}

bool LoadFunctions(XrInstance instance) {
    auto& x = X();
    bool ok = true;
#define TRIAEVUM_XR_LOAD(name)                                                                     \
    if (x.Gipa(instance, #name, reinterpret_cast<PFN_xrVoidFunction*>(&x.name)) != XR_SUCCESS ||   \
        x.name == nullptr) {                                                                       \
        if (instance != XR_NULL_HANDLE) Log("the runtime has no " #name), ok = false;              \
    }
    TRIAEVUM_XR_FUNCTIONS(TRIAEVUM_XR_LOAD)
#undef TRIAEVUM_XR_LOAD
    return ok;
}

} // namespace

bool StartRuntime() {
    auto& x = X();
    if (!LoadRuntime()) return false;
    LoadFunctions(XR_NULL_HANDLE);
    if (x.xrCreateInstance == nullptr || x.xrEnumerateInstanceExtensionProperties == nullptr)
        return Log("the runtime lacks xrCreateInstance"), false;
    uint32_t count = 0;
    x.xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr);
    std::vector<XrExtensionProperties> extensions(count, {XR_TYPE_EXTENSION_PROPERTIES});
    x.xrEnumerateInstanceExtensionProperties(nullptr, count, &count, extensions.data());
    const bool vulkan2 = std::any_of(extensions.begin(), extensions.end(), [](const auto& e) {
        return std::strcmp(e.extensionName, XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME) == 0;
    });
    if (!vulkan2) return Log("the runtime has no %s", XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME), false;
    x.RefreshRateExtension = std::any_of(extensions.begin(), extensions.end(), [](const auto& e) {
        return std::strcmp(e.extensionName, XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME) == 0;
    });
    const auto offered = [&extensions](const char* name) {
        return std::any_of(extensions.begin(), extensions.end(),
                           [name](const auto& e) { return std::strcmp(e.extensionName, name) == 0; });
    };
    std::vector<const char*> enabled{XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME};
    if (x.RefreshRateExtension) enabled.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    // The aim marker's fade in and out: its layers' colour scaled, where the runtime offers it
    x.ColorScaleExtension = offered(XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME);
    if (x.ColorScaleExtension) enabled.push_back(XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME);
    Log("the aim reticle's fade: %s", x.ColorScaleExtension ? "by the layers' colour scale" : "not offered (it only grows and shrinks)");
    // Application SpaceWarp: what the runtime offers, always logged; enabled only when asked for
    {
        const bool offeredWarp = offered(XR_FB_SPACE_WARP_EXTENSION_NAME);
        const bool asked = Fast::Vr::CurrentSettings().SpaceWarpHz != 0U;
        Fast::Vr::gSpaceWarpSupported.store(offeredWarp && x.RefreshRateExtension, std::memory_order_relaxed);
        x.SpaceWarpExtension = asked && offeredWarp && x.RefreshRateExtension;
        if (x.SpaceWarpExtension) enabled.push_back(XR_FB_SPACE_WARP_EXTENSION_NAME);
        Log("Application SpaceWarp: the runtime %s %s%s; %s", offeredWarp ? "offers" : "does not offer",
            XR_FB_SPACE_WARP_EXTENSION_NAME, offered("XR_EXT_frame_synthesis") ? " (and XR_EXT_frame_synthesis)" : "",
            !asked ? "not asked for (the VR menu's Performance page, or vr.cfg spacewarp = 72, 90 or 120, turns it on)"
            : x.SpaceWarpExtension ? "asked for: on, the headset at its rate"
            : !offeredWarp ? "asked for, not offered: off"
                           : "asked for, but the runtime cannot tell its refresh rate (XR_FB_display_refresh_rate): off");
    }
    XrInstanceCreateInfo createInfo{XR_TYPE_INSTANCE_CREATE_INFO};
#if defined(__ANDROID__)
    // As Majora's Mask VR's Quest build: the instance knows its activity; sustained performance levels
    if (!offered(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME))
        return Log("the runtime has no %s", XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME), false;
    enabled.push_back(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME);
    const bool performance = offered(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    if (performance) enabled.push_back(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    // The application's and renderer's main threads on the headset's fast cores (Meta's advice for
    // CPU-bound apps): asked for once the session runs
    const bool threadSettings = offered(XR_KHR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME);
    if (threadSettings) enabled.push_back(XR_KHR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME);
    // The compositor's sharpening and supersampling of the game's picture (vr.cfg compositor_*)
    x.LayerSettingsExtension = offered(XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME);
    if (x.LayerSettingsExtension) enabled.push_back(XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME);
    x.AutoFilterExtension = x.LayerSettingsExtension && offered(XR_META_AUTOMATIC_LAYER_FILTER_EXTENSION_NAME);
    if (x.AutoFilterExtension) enabled.push_back(XR_META_AUTOMATIC_LAYER_FILTER_EXTENSION_NAME);
    XrInstanceCreateInfoAndroidKHR android{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    android.applicationVM = x.JavaVm;
    android.applicationActivity = x.JavaActivity;
    createInfo.next = &android;
#else
    const bool performance = false;
#endif
    createInfo.enabledExtensionCount = static_cast<uint32_t>(enabled.size());
    createInfo.enabledExtensionNames = enabled.data();
    std::snprintf(createInfo.applicationInfo.applicationName, XR_MAX_APPLICATION_NAME_SIZE, "OcarinaQuest");   // The public name; the engine stays TriAevum's
    std::snprintf(createInfo.applicationInfo.engineName, XR_MAX_ENGINE_NAME_SIZE, "OcarinaQuest");
    createInfo.applicationInfo.applicationVersion = 1;
    createInfo.applicationInfo.engineVersion = 1;
    createInfo.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    XrResult result = x.xrCreateInstance(&createInfo, &x.Instance);
    if (result != XR_SUCCESS) {
        x.Instance = XR_NULL_HANDLE;
        return Log("xrCreateInstance failed (%d)", static_cast<int>(result)), false;
    }
    if (!LoadFunctions(x.Instance)) return false;
    if (x.RefreshRateExtension &&
        (x.Gipa(x.Instance, "xrEnumerateDisplayRefreshRatesFB",
                reinterpret_cast<PFN_xrVoidFunction*>(&x.EnumerateDisplayRefreshRates)) != XR_SUCCESS ||
         x.Gipa(x.Instance, "xrRequestDisplayRefreshRateFB",
                reinterpret_cast<PFN_xrVoidFunction*>(&x.RequestDisplayRefreshRate)) != XR_SUCCESS ||
         x.EnumerateDisplayRefreshRates == nullptr || x.RequestDisplayRefreshRate == nullptr))
        x.RefreshRateExtension = false;
    if (x.SpaceWarpExtension &&
        (!x.RefreshRateExtension ||
         x.Gipa(x.Instance, "xrGetDisplayRefreshRateFB", reinterpret_cast<PFN_xrVoidFunction*>(&x.GetDisplayRefreshRate)) !=
             XR_SUCCESS ||
         x.GetDisplayRefreshRate == nullptr)) {
        x.GetDisplayRefreshRate = nullptr;
        x.SpaceWarpDead.store(true);
        Log("Application SpaceWarp: the runtime's refresh rate cannot be read (xrGetDisplayRefreshRateFB): off");
    }
    Log("the runtime %s the game choose the headset's refresh rate (%s)", x.RefreshRateExtension ? "lets" : "does not let",
        XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    if (performance &&
        (x.Gipa(x.Instance, "xrPerfSettingsSetPerformanceLevelEXT",
                reinterpret_cast<PFN_xrVoidFunction*>(&x.SetPerformanceLevel)) != XR_SUCCESS))
        x.SetPerformanceLevel = nullptr;
#if defined(__ANDROID__)
    if (threadSettings &&
        (x.Gipa(x.Instance, "xrSetAndroidApplicationThreadKHR",
                reinterpret_cast<PFN_xrVoidFunction*>(&x.SetAndroidThread)) != XR_SUCCESS))
        x.SetAndroidThread = nullptr;
    Log("the runtime %s told which threads are the game's and the renderer's (%s)",
        x.SetAndroidThread != nullptr ? "is" : "cannot be", XR_KHR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME);
#endif
    XrInstanceProperties instanceProperties{XR_TYPE_INSTANCE_PROPERTIES};
    x.xrGetInstanceProperties(x.Instance, &instanceProperties);
    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    result = x.xrGetSystem(x.Instance, &systemInfo, &x.System);
    if (result != XR_SUCCESS)
        return Log("no headset: xrGetSystem failed (%s); is the headset connected and its streamer running?",
                   XrError(result)), false;
    XrSystemProperties systemProperties{XR_TYPE_SYSTEM_PROPERTIES};
    XrSystemSpaceWarpPropertiesFB spaceWarpProperties{XR_TYPE_SYSTEM_SPACE_WARP_PROPERTIES_FB};
    if (x.SpaceWarpExtension) systemProperties.next = &spaceWarpProperties;
    x.xrGetSystemProperties(x.Instance, x.System, &systemProperties);
    if (x.SpaceWarpExtension) {
        x.SpaceWarpWidth = spaceWarpProperties.recommendedMotionVectorImageRectWidth;
        x.SpaceWarpHeight = spaceWarpProperties.recommendedMotionVectorImageRectHeight;
        Log("Application SpaceWarp: motion vectors and depth %u x %u an eye recommended", x.SpaceWarpWidth, x.SpaceWarpHeight);
        if (x.SpaceWarpWidth < 16U || x.SpaceWarpHeight < 16U || x.SpaceWarpWidth > 4096U || x.SpaceWarpHeight > 4096U) {
            x.SpaceWarpDead.store(true);
            Log("Application SpaceWarp: no usable motion-vector size: off");
        }
    }
    XrViewConfigurationView views[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
    uint32_t viewCount = 0;
    x.xrEnumerateViewConfigurationViews(x.Instance, x.System, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2,
                                        &viewCount, views);
    XrGraphicsRequirementsVulkan2KHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
    result = x.xrGetVulkanGraphicsRequirements2KHR(x.Instance, x.System, &requirements);
    if (result != XR_SUCCESS)
        return Log("xrGetVulkanGraphicsRequirements2KHR failed (%s)", XrError(result)), false;
    auto& s = Fast::Vr::S();
    s.EyeWidth = views[0].recommendedImageRectWidth;
    s.EyeHeight = views[0].recommendedImageRectHeight;
    char description[512];
    std::snprintf(description, sizeof(description), "%s %u.%u.%u, headset \"%s\", %u x %u per eye recommended",
                  instanceProperties.runtimeName, XR_VERSION_MAJOR(instanceProperties.runtimeVersion),
                  XR_VERSION_MINOR(instanceProperties.runtimeVersion), XR_VERSION_PATCH(instanceProperties.runtimeVersion),
                  systemProperties.systemName, s.EyeWidth, s.EyeHeight);
    x.RuntimeDescription = description;
    Log("%s", description);
    x.Enabled = true;
    return true;
}

namespace {

// ---- the headset thread
struct Swapchain {
    XrSwapchain Handle = XR_NULL_HANDLE;
    std::vector<VkImage> Images;
    uint32_t Width = 0, Height = 0;
    VkFormat Format = VK_FORMAT_UNDEFINED;
    VkFormat SourceFormat = VK_FORMAT_UNDEFINED;
    bool Copy = true;              // same layout: copied bit for bit (else blitted)
    const char* Name = "picture";
};

VkFormat SrgbOf(VkFormat format) {
    switch (format) {
    case VK_FORMAT_B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_SRGB;
    case VK_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_SRGB;
    default: return format;
    }
}

bool EnsureSwapchain(XrSession session, Swapchain* chain, VkFormat sourceFormat, uint32_t width, uint32_t height) {
    auto& x = X();
    if (chain->Handle != XR_NULL_HANDLE && chain->Width == width && chain->Height == height &&
        chain->SourceFormat == sourceFormat)
        return true;
    const char* name = chain->Name;
    x.CopyGeneration.fetch_add(1U);
    if (chain->Handle != XR_NULL_HANDLE) x.xrDestroySwapchain(chain->Handle);
    *chain = {};
    chain->Name = name;
    uint32_t count = 0;
    x.xrEnumerateSwapchainFormats(session, 0, &count, nullptr);
    std::vector<int64_t> formats(count);
    x.xrEnumerateSwapchainFormats(session, count, &count, formats.data());
    const auto offered = [&](VkFormat format) {
        return std::find(formats.begin(), formats.end(), static_cast<int64_t>(format)) != formats.end();
    };
    // The pictures hold sRGB-encoded colours in UNORM images; the compositor reads them as sRGB
    // from the sRGB view of the same bits.
    VkFormat format = SrgbOf(sourceFormat);
    bool copy = true;
    if (!offered(format)) {
        copy = false;
        format = VK_FORMAT_UNDEFINED;
        for (VkFormat candidate : {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_SRGB})
            if (offered(candidate)) { format = candidate; break; }
        if (format == VK_FORMAT_UNDEFINED)
            return Log("the runtime offers no 8-bit sRGB swapchain format"), false;
    }
    XrSwapchainCreateInfo createInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    createInfo.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT |
                            XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    createInfo.format = static_cast<int64_t>(format);
    createInfo.sampleCount = 1;
    createInfo.width = width;
    createInfo.height = height;
    createInfo.faceCount = 1;
    createInfo.arraySize = 1;
    createInfo.mipCount = 1;
    XrResult result = x.xrCreateSwapchain(session, &createInfo, &chain->Handle);
    if (result != XR_SUCCESS)
        return Log("xrCreateSwapchain %u x %u failed (%s)", width, height, XrError(result)), false;
    x.xrEnumerateSwapchainImages(chain->Handle, 0, &count, nullptr);
    std::vector<XrSwapchainImageVulkan2KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
    result = x.xrEnumerateSwapchainImages(chain->Handle, count, &count,
                                          reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
    if (result != XR_SUCCESS || count == 0) {
        x.xrDestroySwapchain(chain->Handle);
        chain->Handle = XR_NULL_HANDLE;
        return Log("xrEnumerateSwapchainImages failed (%s)", XrError(result)), false;
    }
    for (const auto& image : images) chain->Images.push_back(image.image);
    chain->Width = width, chain->Height = height, chain->Format = format, chain->SourceFormat = sourceFormat;
    chain->Copy = copy;
    Log("headset swapchain (%s) %u x %u, format %d (%s), %u images", name, width, height, static_cast<int>(format),
        copy ? "copied" : "blitted", count);
    return true;
}

void ImageBarrier(VkCommandBuffer command, VkImage image, VkImageLayout from, VkImageLayout to,
                  VkAccessFlags srcAccess, VkAccessFlags dstAccess, VkPipelineStageFlags srcStage,
                  VkPipelineStageFlags dstStage) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcAccessMask = srcAccess;
    barrier.dstAccessMask = dstAccess;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(command, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

void PublishHead(const XrView views[2], XrViewStateFlags flags, int64_t displayTime, bool render) {
    auto& s = Fast::Vr::S();
    Fast::Vr::HeadState head;
    const XrPosef& left = views[0].pose;
    const XrPosef& right = views[1].pose;
    head.Head.Orientation[0] = left.orientation.x;
    head.Head.Orientation[1] = left.orientation.y;
    head.Head.Orientation[2] = left.orientation.z;
    head.Head.Orientation[3] = left.orientation.w;
    const bool positionValid = (flags & XR_VIEW_STATE_POSITION_VALID_BIT) != 0;
    head.Head.Position[0] = positionValid ? (left.position.x + right.position.x) * 0.5F : 0.0F;
    head.Head.Position[1] = positionValid ? (left.position.y + right.position.y) * 0.5F : 0.0F;
    head.Head.Position[2] = positionValid ? (left.position.z + right.position.z) * 0.5F : 0.0F;
    for (int eye = 0; eye < 2; ++eye)
        head.Eyes[eye] = {views[eye].fov.angleLeft, views[eye].fov.angleRight, views[eye].fov.angleUp,
                          views[eye].fov.angleDown};
    head.DisplayTime = displayTime;
    head.Valid = true;
    // Each eye's offset along the head's x axis (the headset's eye distance): the eyes' positions
    // relative to the centre, turned back into head space.
    float eyeX[2] = {-0.032F, 0.032F};
    if (positionValid) {
        const float inverse[4] = {-head.Head.Orientation[0], -head.Head.Orientation[1], -head.Head.Orientation[2],
                                  head.Head.Orientation[3]};
        for (int eye = 0; eye < 2; ++eye) {
            const XrVector3f& p = views[eye].pose.position;
            const float offset[3] = {p.x - head.Head.Position[0], p.y - head.Head.Position[1], p.z - head.Head.Position[2]};
            float local[3];
            Fast::Vr::Rotate(inverse, offset, local);
            if (std::fabs(local[0]) > 0.015F && std::fabs(local[0]) < 0.05F) eyeX[eye] = local[0];
        }
    }
    std::scoped_lock lock(s.HeadMutex);
    if (render) {
        head.Serial = s.RenderHead.Serial + 1U;
        s.RenderHead = head;
        return;
    }
    s.EyeX[0] = eyeX[0], s.EyeX[1] = eyeX[1];
    head.Serial = s.Head.Serial + 1U;
    if (!s.FovKnown)
        Log("headset field of view: left eye %.1f .. %.1f x %.1f .. %.1f degrees",
            head.Eyes[0].Left / Fast::Vr::kRadians, head.Eyes[0].Right / Fast::Vr::kRadians,
            head.Eyes[0].Down / Fast::Vr::kRadians, head.Eyes[0].Up / Fast::Vr::kRadians);
    s.FovKnown = true;
    s.EyeFov[0] = head.Eyes[0];
    s.EyeFov[1] = head.Eyes[1];
    s.Head = head;
}

// The controllers (OpenXR actions): the left controller's aim pose for the wrist panel, and the
// Touch controllers' buttons, sticks, triggers and grips for the game (Fast::Vr::ControllerState).
struct Hand {
    XrActionSet Set = XR_NULL_HANDLE;
    XrAction Aim = XR_NULL_HANDLE;
    XrPath Left = XR_NULL_PATH;
    XrSpace Space = XR_NULL_HANDLE;
    XrAction Buttons[7] = {};      // ControllerButton bit order: A, B, X, Y, menu, stick clicks
    XrAction Sticks[2] = {};       // left, right
    XrAction Triggers[2] = {};
    XrAction Grips[2] = {};
    bool Controls = false;         // the controllers' bindings were taken
    XrPath Right = XR_NULL_PATH;
    XrAction GripPose = XR_NULL_HANDLE;   // both hands' grip poses (subaction paths left, right)
    XrAction Haptic = XR_NULL_HANDLE;     // both hands' vibration
    XrSpace GripSpaces[2] = {};
    XrAction RightAim = XR_NULL_HANDLE;   // the right hand's aim pose (its pointer at the wrist screen)
    XrSpace RightAimSpace = XR_NULL_HANDLE;
};

// Reads the synced actions (headset thread).
Fast::Vr::ControllerState ReadControls(XrSession session, const Hand& hand) {
    auto& x = X();
    Fast::Vr::ControllerState controls;
    XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
    for (int index = 0; index < 7; ++index) {
        XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
        get.action = hand.Buttons[index];
        if (x.xrGetActionStateBoolean(session, &get, &state) == XR_SUCCESS && state.isActive && state.currentState)
            controls.Buttons |= 1U << index;
    }
    for (int side = 0; side < 2; ++side) {
        XrActionStateVector2f stick{XR_TYPE_ACTION_STATE_VECTOR2F};
        get.action = hand.Sticks[side];
        if (x.xrGetActionStateVector2f(session, &get, &stick) == XR_SUCCESS && stick.isActive) {
            float* out = side == 0 ? controls.LeftStick : controls.RightStick;
            out[0] = std::clamp(stick.currentState.x, -1.0F, 1.0F);
            out[1] = std::clamp(stick.currentState.y, -1.0F, 1.0F);
        }
        XrActionStateFloat value{XR_TYPE_ACTION_STATE_FLOAT};
        get.action = hand.Triggers[side];
        if (x.xrGetActionStateFloat(session, &get, &value) == XR_SUCCESS && value.isActive)
            (side == 0 ? controls.LeftTrigger : controls.RightTrigger) = std::clamp(value.currentState, 0.0F, 1.0F);
        value = {XR_TYPE_ACTION_STATE_FLOAT};
        get.action = hand.Grips[side];
        if (x.xrGetActionStateFloat(session, &get, &value) == XR_SUCCESS && value.isActive)
            (side == 0 ? controls.LeftGrip : controls.RightGrip) = std::clamp(value.currentState, 0.0F, 1.0F);
    }
    return controls;
}

bool SetUpHand(XrSession session, Hand* hand) {
    auto& x = X();
    const auto path = [&](const char* text) {
        XrPath value = XR_NULL_PATH;
        x.xrStringToPath(x.Instance, text, &value);
        return value;
    };
    hand->Left = path("/user/hand/left");
    XrActionSetCreateInfo setInfo{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::snprintf(setInfo.actionSetName, XR_MAX_ACTION_SET_NAME_SIZE, "triaevum_vr");
    std::snprintf(setInfo.localizedActionSetName, XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE, "OcarinaQuest");
    if (x.xrCreateActionSet(x.Instance, &setInfo, &hand->Set) != XR_SUCCESS) return false;
    XrActionCreateInfo actionInfo{XR_TYPE_ACTION_CREATE_INFO};
    actionInfo.actionType = XR_ACTION_TYPE_POSE_INPUT;
    std::snprintf(actionInfo.actionName, XR_MAX_ACTION_NAME_SIZE, "left_hand");
    std::snprintf(actionInfo.localizedActionName, XR_MAX_LOCALIZED_ACTION_NAME_SIZE, "Left hand (lower screen)");
    actionInfo.countSubactionPaths = 1;
    actionInfo.subactionPaths = &hand->Left;
    if (x.xrCreateAction(hand->Set, &actionInfo, &hand->Aim) != XR_SUCCESS) return false;
    // Both hands' grip poses and vibration (first person's hands)
    hand->Right = path("/user/hand/right");
    const XrPath bothHands[2] = {hand->Left, hand->Right};
    actionInfo.countSubactionPaths = 2;
    actionInfo.subactionPaths = bothHands;
    std::snprintf(actionInfo.actionName, XR_MAX_ACTION_NAME_SIZE, "hands");
    std::snprintf(actionInfo.localizedActionName, XR_MAX_LOCALIZED_ACTION_NAME_SIZE, "Hands (sword, shield, items)");
    if (x.xrCreateAction(hand->Set, &actionInfo, &hand->GripPose) != XR_SUCCESS) hand->GripPose = XR_NULL_HANDLE;
    actionInfo.actionType = XR_ACTION_TYPE_VIBRATION_OUTPUT;
    std::snprintf(actionInfo.actionName, XR_MAX_ACTION_NAME_SIZE, "vibration");
    std::snprintf(actionInfo.localizedActionName, XR_MAX_LOCALIZED_ACTION_NAME_SIZE, "Vibration");
    if (x.xrCreateAction(hand->Set, &actionInfo, &hand->Haptic) != XR_SUCCESS) hand->Haptic = XR_NULL_HANDLE;
    {
        // The right hand's pointing ray (the runtime's own, as its system pointer): the wrist screen's pointer
        XrActionCreateInfo aimInfo{XR_TYPE_ACTION_CREATE_INFO};
        aimInfo.actionType = XR_ACTION_TYPE_POSE_INPUT;
        std::snprintf(aimInfo.actionName, XR_MAX_ACTION_NAME_SIZE, "right_pointer");
        std::snprintf(aimInfo.localizedActionName, XR_MAX_LOCALIZED_ACTION_NAME_SIZE, "Right hand pointer (wrist screen)");
        aimInfo.countSubactionPaths = 1;
        aimInfo.subactionPaths = &hand->Right;
        if (x.xrCreateAction(hand->Set, &aimInfo, &hand->RightAim) != XR_SUCCESS) hand->RightAim = XR_NULL_HANDLE;
    }
    actionInfo.actionType = XR_ACTION_TYPE_POSE_INPUT;
    actionInfo.countSubactionPaths = 1;
    // The Touch controllers, one action per input (no subaction paths), as Majora's Mask VR has them
    const auto create = [&](XrActionType type, const char* name, const char* localized, XrAction* action) {
        XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
        info.actionType = type;
        std::snprintf(info.actionName, XR_MAX_ACTION_NAME_SIZE, "%s", name);
        std::snprintf(info.localizedActionName, XR_MAX_LOCALIZED_ACTION_NAME_SIZE, "%s", localized);
        return x.xrCreateAction(hand->Set, &info, action) == XR_SUCCESS;
    };
    static const char* const kButtonNames[7][2] = {{"a", "A"}, {"b", "B"}, {"x", "X"}, {"y", "Y"}, {"menu", "Menu"},
                                                   {"left_stick_click", "Left stick click (recentre)"},
                                                   {"right_stick_click", "Right stick click (menu)"}};
    bool controls = true;
    for (int index = 0; index < 7; ++index)
        controls = controls && create(XR_ACTION_TYPE_BOOLEAN_INPUT, kButtonNames[index][0], kButtonNames[index][1],
                                      &hand->Buttons[index]);
    controls = controls && create(XR_ACTION_TYPE_VECTOR2F_INPUT, "left_stick", "Left stick (move)", &hand->Sticks[0]) &&
               create(XR_ACTION_TYPE_VECTOR2F_INPUT, "right_stick", "Right stick (camera)", &hand->Sticks[1]) &&
               create(XR_ACTION_TYPE_FLOAT_INPUT, "left_trigger", "Left trigger (shield)", &hand->Triggers[0]) &&
               create(XR_ACTION_TYPE_FLOAT_INPUT, "right_trigger", "Right trigger (item)", &hand->Triggers[1]) &&
               create(XR_ACTION_TYPE_FLOAT_INPUT, "left_grip", "Left grip (target)", &hand->Grips[0]) &&
               create(XR_ACTION_TYPE_FLOAT_INPUT, "right_grip", "Right grip (item)", &hand->Grips[1]);
    int suggested = 0;
    for (const char* profile : {"/interaction_profiles/oculus/touch_controller", "/interaction_profiles/meta/touch_controller_plus",
                                "/interaction_profiles/valve/index_controller", "/interaction_profiles/htc/vive_controller",
                                "/interaction_profiles/microsoft/motion_controller", "/interaction_profiles/khr/simple_controller"}) {
        std::vector<XrActionSuggestedBinding> list{{hand->Aim, path("/user/hand/left/input/aim/pose")}};
        if (hand->GripPose != XR_NULL_HANDLE) {
            list.push_back({hand->GripPose, path("/user/hand/left/input/grip/pose")});
            list.push_back({hand->GripPose, path("/user/hand/right/input/grip/pose")});
        }
        if (hand->Haptic != XR_NULL_HANDLE) {
            list.push_back({hand->Haptic, path("/user/hand/left/output/haptic")});
            list.push_back({hand->Haptic, path("/user/hand/right/output/haptic")});
        }
        if (hand->RightAim != XR_NULL_HANDLE) list.push_back({hand->RightAim, path("/user/hand/right/input/aim/pose")});
        const bool touch = std::strstr(profile, "touch_controller") != nullptr;
        if (controls && touch) {
            const char* const buttons[7] = {"/user/hand/right/input/a/click", "/user/hand/right/input/b/click",
                                            "/user/hand/left/input/x/click", "/user/hand/left/input/y/click",
                                            "/user/hand/left/input/menu/click", "/user/hand/left/input/thumbstick/click",
                                            "/user/hand/right/input/thumbstick/click"};
            for (int index = 0; index < 7; ++index) list.push_back({hand->Buttons[index], path(buttons[index])});
            list.push_back({hand->Sticks[0], path("/user/hand/left/input/thumbstick")});
            list.push_back({hand->Sticks[1], path("/user/hand/right/input/thumbstick")});
            list.push_back({hand->Triggers[0], path("/user/hand/left/input/trigger/value")});
            list.push_back({hand->Triggers[1], path("/user/hand/right/input/trigger/value")});
            list.push_back({hand->Grips[0], path("/user/hand/left/input/squeeze/value")});
            list.push_back({hand->Grips[1], path("/user/hand/right/input/squeeze/value")});
        }
        XrInteractionProfileSuggestedBinding bindings{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        bindings.interactionProfile = path(profile);
        bindings.countSuggestedBindings = static_cast<uint32_t>(list.size());
        bindings.suggestedBindings = list.data();
        bool accepted = bindings.interactionProfile != XR_NULL_PATH &&
                        x.xrSuggestInteractionProfileBindings(x.Instance, &bindings) == XR_SUCCESS;
        if (!accepted && list.size() > 1U) {   // the aim pose alone
            bindings.countSuggestedBindings = 1;
            accepted = x.xrSuggestInteractionProfileBindings(x.Instance, &bindings) == XR_SUCCESS;
        } else if (accepted && touch) {
            hand->Controls = true;
        }
        suggested += accepted;
    }
    Log(hand->Controls ? "Touch controller bindings suggested (the Majora's Mask VR layout)"
                       : "no Touch controller bindings: the controllers only place the wrist panel");
    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &hand->Set;
    if (suggested == 0 || x.xrAttachSessionActionSets(session, &attach) != XR_SUCCESS) return false;
    XrActionSpaceCreateInfo spaceInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    spaceInfo.action = hand->Aim;
    spaceInfo.subactionPath = hand->Left;
    spaceInfo.poseInActionSpace.orientation.w = 1.0F;
    if (hand->GripPose != XR_NULL_HANDLE) {
        for (int side = 0; side < 2; ++side) {
            XrActionSpaceCreateInfo gripInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
            gripInfo.action = hand->GripPose;
            gripInfo.subactionPath = side == 0 ? hand->Left : hand->Right;
            gripInfo.poseInActionSpace.orientation.w = 1.0F;
            if (x.xrCreateActionSpace(session, &gripInfo, &hand->GripSpaces[side]) != XR_SUCCESS)
                hand->GripSpaces[side] = XR_NULL_HANDLE;
        }
        Log("hands: grip poses %s, vibration %s",
            hand->GripSpaces[0] != XR_NULL_HANDLE && hand->GripSpaces[1] != XR_NULL_HANDLE ? "on" : "off",
            hand->Haptic != XR_NULL_HANDLE ? "on" : "off");
    }
    if (hand->RightAim != XR_NULL_HANDLE) {
        XrActionSpaceCreateInfo aimInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        aimInfo.action = hand->RightAim;
        aimInfo.subactionPath = hand->Right;
        aimInfo.poseInActionSpace.orientation.w = 1.0F;
        if (x.xrCreateActionSpace(session, &aimInfo, &hand->RightAimSpace) != XR_SUCCESS)
            hand->RightAimSpace = XR_NULL_HANDLE;
        Log("the right hand's pointer (wrist screen) %s", hand->RightAimSpace != XR_NULL_HANDLE ? "on" : "off");
    }
    return x.xrCreateActionSpace(session, &spaceInfo, &hand->Space) == XR_SUCCESS;
}

// Copies the newest completed held image of a set into its headset swapchain, if not shown yet.
// The headset thread's copies of one set into the runtime's images: submitted and left to the GPU
// (the runtime orders its own use of the image after them on the binding queue), never waited for
// inside the headset frame. A held image stays reserved (XrBusy) until its copy has finished.
// Recording costs: on the Quest's driver resetting a command buffer - alone or its whole pool -
// frees its memory and the next recording allocates it again: a kernel call (kgsl_sharedmem_alloc)
// per copy, ~25-40% of a core at 25-30 pictures a second, stalling the game and audio threads. So
// the plain copies (the eyes, the HUD) are recorded once per held/runtime image pair and
// resubmitted (simultaneous use; TRIAEVUM_VR_COPY_CACHE=0 records each copy again). The wrist's
// copy (its VIEW button snapshot) is recorded each time, from its entry's own pool
// (TRIAEVUM_VR_COPY_POOLS=0: one pool and per-buffer resets).
constexpr int kCopyRing = 3;
bool CopyEnvironment(const char* name, bool fallback) {
    const char* value = std::getenv(name);
    return value == nullptr ? fallback : std::string_view(value) == "1";
}
bool CopyPoolsEnabled() {
    static const bool enabled = CopyEnvironment("TRIAEVUM_VR_COPY_POOLS", true);
    return enabled;
}
bool CopyCacheEnabled() {
    static const bool enabled = CopyEnvironment("TRIAEVUM_VR_COPY_CACHE", true);
    return enabled;
}
// The recorded copies go through a staging image of the ring's own (TRIAEVUM_VR_COPY_STAGE=0: straight
// from each held image). On the Quest 3's driver a recorded copy into a runtime image keeps a scratch of
// 16 bytes a pixel for as long as it stays recorded (VK_EXT_device_memory_report: 90 MB for the
// 3360 x 1760 picture, 35 MB for the 1600 x 1440 HUD) - one per held/runtime image pair, 5 x 3 = 15 of
// them, 1.35 GB for the picture and 0.5 GB for the HUD. A copy between two of the renderer's own images of
// the same format keeps none (the renderer's into the held images). So: each held image into the stage (one
// recorded copy per held image, no scratch), the stage into each runtime image (one per runtime image:
// 3 scratches). The cost is a second copy of the image, on the GPU only.
bool CopyStageEnabled() {
    static const bool enabled = CopyEnvironment("TRIAEVUM_VR_COPY_STAGE", true);
    return enabled;
}
struct RecordedHeldCopy {
    VkImage Source = VK_NULL_HANDLE, Target = VK_NULL_HANDLE;
    uint32_t Width = 0, Height = 0;
    bool Copy = false;
    // The eyes' parts it copies alone, when they are cut to the eyes' views: PictureCopyRegions
    bool Cut = false;
    VkRect2D Parts[2]{};
    VkCommandBuffer Command = VK_NULL_HANDLE;
};

bool SameRect(const VkRect2D& a, const VkRect2D& b) {
    return a.offset.x == b.offset.x && a.offset.y == b.offset.y && a.extent.width == b.extent.width &&
           a.extent.height == b.extent.height;
}

// What of a width x height picture is worth copying: with each eye's part cut to its view (Fast::Vr::EyeCrop),
// the two parts and the few pixels round them the scan-out drew (its guard) - what lies between is never
// shown; else the whole picture. One region when the two touch.
uint32_t PictureCopyRegions(uint32_t width, uint32_t height, bool cut, const VkRect2D parts[2], VkRect2D out[2]) {
    out[0] = {{0, 0}, {width, height}};
    if (!cut || width == 0U || height == 0U) return 1U;
    constexpr int64_t kGuard = 8;
    int64_t box[2][4];
    for (int eye = 0; eye < 2; ++eye) {
        box[eye][0] = std::clamp<int64_t>(int64_t{parts[eye].offset.x} - kGuard, 0, width);
        box[eye][1] = std::clamp<int64_t>(int64_t{parts[eye].offset.y} - kGuard, 0, height);
        box[eye][2] = std::clamp<int64_t>(int64_t{parts[eye].offset.x} + parts[eye].extent.width + kGuard, 0, width);
        box[eye][3] = std::clamp<int64_t>(int64_t{parts[eye].offset.y} + parts[eye].extent.height + kGuard, 0, height);
        if (box[eye][2] <= box[eye][0] || box[eye][3] <= box[eye][1]) return 1U;
    }
    const auto rect = [](const int64_t b[4]) {
        return VkRect2D{{static_cast<int32_t>(b[0]), static_cast<int32_t>(b[1])},
                        {static_cast<uint32_t>(b[2] - b[0]), static_cast<uint32_t>(b[3] - b[1])}};
    };
    const bool apart = box[0][2] < box[1][0] || box[1][2] < box[0][0] || box[0][3] < box[1][1] || box[1][3] < box[0][1];
    if (!apart) {
        const int64_t both[4] = {std::min(box[0][0], box[1][0]), std::min(box[0][1], box[1][1]),
                                 std::max(box[0][2], box[1][2]), std::max(box[0][3], box[1][3])};
        out[0] = rect(both);
        return 1U;
    }
    out[0] = rect(box[0]), out[1] = rect(box[1]);
    return 2U;
}
struct CopyRing {
    VkCommandBuffer Commands[kCopyRing] = {};
    VkCommandPool Pools[kCopyRing] = {};
    VkFence Fences[kCopyRing] = {};
    int HeldSlot[kCopyRing] = {-1, -1, -1};
    bool Pending[kCopyRing] = {};
    VkCommandPool CachePool = VK_NULL_HANDLE;
    uint32_t CacheGeneration = 0;
    std::vector<RecordedHeldCopy> Cache;
    // The staging image the recorded copies go through (CopyStageEnabled): held -> stage -> runtime image
    VkImage Stage = VK_NULL_HANDLE;
    VkDeviceMemory StageMemory = VK_NULL_HANDLE;
    uint32_t StageWidth = 0, StageHeight = 0;
    VkFormat StageFormat = VK_FORMAT_UNDEFINED;
};

// Frees the held images whose copies the GPU has finished.
void ReapCopies(int set, CopyRing* ring) {
    auto& x = X();
    for (int entry = 0; entry < kCopyRing; ++entry) {
        if (!ring->Pending[entry]) continue;
        const VkResult status = vkGetFenceStatus(x.Device, ring->Fences[entry]);
        if (status == VK_NOT_READY) continue;
        if (status == VK_ERROR_DEVICE_LOST) x.DeviceLost.store(true);
        std::scoped_lock lock(x.HeldMutex);
        if (ring->HeldSlot[entry] >= 0) x.Sets[set].Held[ring->HeldSlot[entry]].XrBusy = false;
        ring->HeldSlot[entry] = -1;
        ring->Pending[entry] = false;
    }
}

struct HeldShown {
    Fast::Vr::AppliedView View;
    uint64_t Frame = 0;
    uint32_t Width = 0, Height = 0;
    bool Have = false;
    bool Stereo = false;
    bool Cinema = false;
    VkRect2D CinemaPicture{};
    uint8_t Menu = 0U;             // HeldImage's
    Fast::Vr::DialoguePage Dialogue;   // HeldImage's
    HudWords Words;
    bool HudLayoutPending = false; // first release across a wrist/menu layout change
    bool DialoguePending = false;  // ... with a dialogue page where there was none, or the other way round
    bool HasParts = false;
    VkRect2D Parts[2]{};
    bool HasPartFields = false;
    Fast::Vr::Fov PartFields[2]{};
    VkImage MotionColor = VK_NULL_HANDLE, MotionDepth = VK_NULL_HANDLE;   // HeldImage's
    int WarpSlot = -1;                                                    // HeldImage's
};

// The VIEW button's snapshot (the wrist screen collapsed while the game's lower screen is not in
// its normal layout shows it): taken from the lower screen while it is
using Fast::Vr::Wrist;
using Fast::Vr::gWristExpanded;
using Fast::Vr::gWristNormal;
using Fast::Vr::gHudOnWrists;
using Fast::Vr::gWristPlain;
using Fast::Vr::gWristGrid;

struct ViewSnapshot {
    VkImage Image = VK_NULL_HANDLE;
    VkDeviceMemory Memory = VK_NULL_HANDLE;
    VkFormat Format = VK_FORMAT_UNDEFINED;
    VkExtent2D Extent{};
    bool Valid = false;
};
ViewSnapshot& Snapshot() {
    static ViewSnapshot snapshot;
    return snapshot;
}

VkRect2D WristViewRect(uint32_t width, uint32_t height) {
    const float sx = static_cast<float>(width) / 240.0F, sy = static_cast<float>(height) / 320.0F;
    return {{static_cast<int32_t>(std::lround(Fast::Vr::kWristViewRect[0] * sx)),
             static_cast<int32_t>(std::lround(Fast::Vr::kWristViewRect[1] * sy))},
            {static_cast<uint32_t>(std::lround(Fast::Vr::kWristViewRect[2] * sx)),
             static_cast<uint32_t>(std::lround(Fast::Vr::kWristViewRect[3] * sy))}};
}

bool CreateBoundImage(VkDevice device, VkFormat format, VkExtent2D extent, VkImageUsageFlags usage, VkImage* image,
                      VkDeviceMemory* memory);

// In the lower screen's copy (the target in TRANSFER_DST, the held image in TRANSFER_SRC): the
// snapshot taken, or (collapsed, the screen not normal) put over the VIEW button's place
void RecordViewSnapshot(VkCommandBuffer command, const HeldImage& held, VkImage target, bool copy) {
    auto& x = X();
    auto& snap = Snapshot();
    const VkRect2D rect = WristViewRect(held.Width, held.Height);
    if (rect.extent.width == 0U || rect.extent.height == 0U ||
        static_cast<uint32_t>(rect.offset.x) + rect.extent.width > held.Width ||
        static_cast<uint32_t>(rect.offset.y) + rect.extent.height > held.Height)
        return;
    if (snap.Image != VK_NULL_HANDLE && (snap.Format != held.Format || snap.Extent.width != rect.extent.width ||
                                         snap.Extent.height != rect.extent.height)) {
        // Another size of the lower screen, rarely: earlier copies may still read it; the
        // headset thread holds the queue
        vkQueueWaitIdle(x.Queue);
        vkDestroyImage(x.Device, snap.Image, nullptr);
        vkFreeMemory(x.Device, snap.Memory, nullptr);
        snap = {};
    }
    if (snap.Image == VK_NULL_HANDLE) {
        if (!CreateBoundImage(x.Device, held.Format, rect.extent,
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &snap.Image,
                              &snap.Memory))
            return;
        snap.Format = held.Format;
        snap.Extent = rect.extent;
    }
    VkImageCopy region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {rect.extent.width, rect.extent.height, 1};
    // Taken once (the button does not change but for Navi's glow, which `plain` excludes; later,
    // the screen could be one of its pages, whose corner is not the button)
    if (!snap.Valid && gWristPlain.load()) {
        ImageBarrier(command, snap.Image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                     VK_ACCESS_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        region.srcOffset = {rect.offset.x, rect.offset.y, 0};
        vkCmdCopyImage(command, held.Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, snap.Image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        ImageBarrier(command, snap.Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                     VK_PIPELINE_STAGE_TRANSFER_BIT);
        Log("the wrist's VIEW button snapped (%u x %u)", rect.extent.width, rect.extent.height);
        snap.Valid = true;
        return;
    }
    if (!snap.Valid || gWristNormal.load() || gWristExpanded.load()) return;
    // The target's own copy of the held image is done: this goes over its VIEW button
    ImageBarrier(command, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                 VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                 VK_PIPELINE_STAGE_TRANSFER_BIT);
    if (copy) {
        region.dstOffset = {rect.offset.x, rect.offset.y, 0};
        vkCmdCopyImage(command, snap.Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    } else {
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = {static_cast<int32_t>(rect.extent.width), static_cast<int32_t>(rect.extent.height), 1};
        blit.dstOffsets[0] = {rect.offset.x, rect.offset.y, 0};
        blit.dstOffsets[1] = {rect.offset.x + static_cast<int32_t>(rect.extent.width),
                              rect.offset.y + static_cast<int32_t>(rect.extent.height), 1};
        vkCmdBlitImage(command, snap.Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
    }
}

// The fingertip's dot: a small swapchain painted once (a warm yellow)
uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags flags);

// The pointer's dot: a round one, kDotSide pixels, an amber disc with a thin dark rim (seen on light
// and dark panels alike), transparent around it, its colour weighted by its alpha (the quad blends
// by the texture's alpha)
constexpr uint32_t kDotSide = 32U;

bool PaintPixels(XrSession session, Swapchain* chain, VkFormat format, uint32_t width, uint32_t height,
                 const std::vector<uint8_t>& pixels, VkCommandPool pool, bool waitForGpu = true);

bool PaintDot(XrSession session, Swapchain* chain, VkFormat format, VkCommandPool pool) {
    // The disc's pixels, in the swapchain's byte order
    const bool bgra = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
    std::vector<uint8_t> pixels(size_t(kDotSide) * kDotSide * 4U);
    const float centre = 0.5F * float(kDotSide), radius = centre - 0.5F;
    for (uint32_t y = 0; y < kDotSide; ++y)
        for (uint32_t px = 0; px < kDotSide; ++px) {
            const float d = std::hypot(float(px) + 0.5F - centre, float(y) + 0.5F - centre);
            const float alpha = std::clamp(radius - d, 0.0F, 1.0F);
            const bool rim = d > radius - 3.0F;
            const float rgb[3] = {rim ? 0.10F : 1.0F, rim ? 0.08F : 0.85F, rim ? 0.03F : 0.25F};
            uint8_t* out = &pixels[(size_t(y) * kDotSide + px) * 4U];
            out[bgra ? 2 : 0] = uint8_t(std::lround(rgb[0] * alpha * 255.0F));
            out[1] = uint8_t(std::lround(rgb[1] * alpha * 255.0F));
            out[bgra ? 0 : 2] = uint8_t(std::lround(rgb[2] * alpha * 255.0F));
            out[3] = uint8_t(std::lround(alpha * 255.0F));
        }
    const bool painted = PaintPixels(session, chain, format, kDotSide, kDotSide, pixels, pool);
    Log("the pointer's dot %s", painted ? "painted" : "could not be painted");
    return painted;
}

// The dialogue's bubble: a dark see-through pill with soft edges, `width` x `height` pixels, in the middle of a picture
// kBubbleWidth x kBubbleHeight; premultiplied. All of that picture is shown, whatever the bubble's size: a frame that
// still has the picture before has a bubble a little smaller or larger, never a part of one. A quarter is worked out, and
// of that only the edge: it is painted for every frame its size changes in
constexpr uint32_t kBubbleWidth = 832U, kBubbleHeight = 320U;
constexpr float kBubbleSoft = 6.0F, kBubbleDensity = 2.0F;   // Its pixels to one of the top screen's

std::vector<uint8_t> DialogueBubblePixels(float width, float height, float density, float opacity, bool bgra) {
    std::vector<uint8_t> pixels(size_t(kBubbleWidth) * kBubbleHeight * 4U);
    const float half[2] = {0.5F * width, 0.5F * height}, round = std::min({half[0], half[1], 16.0F * density});
    const auto pixel = [&](uint32_t px, uint32_t y) {
        const float dx = std::fabs(float(px) + 0.5F - 0.5F * float(kBubbleWidth)) - (half[0] - round);
        const float dy = std::fabs(float(y) + 0.5F - 0.5F * float(kBubbleHeight)) - (half[1] - round);
        const float outside = std::hypot(std::max(dx, 0.0F), std::max(dy, 0.0F)) + std::min(std::max(dx, dy), 0.0F) - round;
        const float edge = std::clamp(0.5F - outside / (2.0F * kBubbleSoft - 1.0F), 0.0F, 1.0F);
        const float alpha = opacity * edge * edge * (3.0F - 2.0F * edge);
        std::array<uint8_t, 4> out{};
        out[bgra ? 2 : 0] = uint8_t(std::lround(8.0F * alpha));
        out[1] = uint8_t(std::lround(9.0F * alpha));
        out[bgra ? 0 : 2] = uint8_t(std::lround(14.0F * alpha));
        out[3] = uint8_t(std::lround(alpha * 255.0F));
        return out;
    };
    const auto row = [&](uint32_t y) { return pixels.data() + size_t(y) * kBubbleWidth * 4U; };
    constexpr size_t kRow = size_t(kBubbleWidth) * 4U;
    const auto from = [](float middle, float reach) { return static_cast<uint32_t>(std::max(0.0F, std::floor(middle - reach))); };
    const uint32_t left = from(0.5F * float(kBubbleWidth), half[0] + kBubbleSoft), top = from(0.5F * float(kBubbleHeight), half[1] + kBubbleSoft);
    // Right of `even`, and below `level`, up to the middle, a row is one colour and the rows are the same
    const uint32_t even = std::min(kBubbleWidth / 2U - 1U, from(0.5F * float(kBubbleWidth), half[0] - round) + 1U);
    const uint32_t level = std::min(kBubbleHeight / 2U - 1U, from(0.5F * float(kBubbleHeight), half[1] - round) + 1U);
    for (uint32_t y = top; y < kBubbleHeight / 2U; ++y) {
        if (y > level) {
            std::memcpy(row(y), row(level), kRow);
        } else {
            for (uint32_t px = left; px < kBubbleWidth / 2U; ++px) {
                uint8_t* out = row(y) + size_t(px) * 4U;
                if (px > even) std::memcpy(out, row(y) + size_t(even) * 4U, 4U);
                else std::memcpy(out, pixel(px, y).data(), 4U);
                std::memcpy(row(y) + size_t(kBubbleWidth - 1U - px) * 4U, out, 4U);
            }
        }
        std::memcpy(row(kBubbleHeight - 1U - y), row(y), kRow);
    }
    return pixels;
}

// A paint's copy left to the GPU (PaintPixels without waitForGpu): its command buffer, fence and staging
// buffer, freed by a later paint once the fence has signalled
struct PaintInFlight {
    VkCommandPool Pool = VK_NULL_HANDLE;
    VkCommandBuffer Command = VK_NULL_HANDLE;
    VkFence Fence = VK_NULL_HANDLE;
    VkBuffer Staging = VK_NULL_HANDLE;
    VkDeviceMemory StagingMemory = VK_NULL_HANDLE;
};
std::vector<PaintInFlight> gPaintsInFlight;

void FreePaintsDone(VkDevice device) {
    std::erase_if(gPaintsInFlight, [device](const PaintInFlight& paint) {
        if (vkGetFenceStatus(device, paint.Fence) != VK_SUCCESS) return false;
        vkDestroyFence(device, paint.Fence, nullptr);
        vkFreeCommandBuffers(device, paint.Pool, 1, &paint.Command);
        vkDestroyBuffer(device, paint.Staging, nullptr);
        vkFreeMemory(device, paint.StagingMemory, nullptr);
        return true;
    });
}

// An image's premultiplied RGBA bytes (in the swapchain's byte order) into a new swapchain, once. waitForGpu
// false (a name card, painted as an area is entered): the copy is submitted and the image released without
// waiting for the GPU - the runtime reads the image after the queue's earlier work - so the frame loop does
// not wait for the picture already on the GPU; its buffers are freed by a later paint.
bool PaintPixels(XrSession session, Swapchain* chain, VkFormat format, uint32_t width, uint32_t height,
                 const std::vector<uint8_t>& pixels, VkCommandPool pool, bool waitForGpu) {
    auto& x = X();
    FreePaintsDone(x.Device);
    if (!EnsureSwapchain(session, chain, format, width, height)) return false;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
    {
        VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bufferInfo.size = pixels.size();
        bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(x.Device, &bufferInfo, nullptr, &staging) != VK_SUCCESS) return false;
        VkMemoryRequirements needs{};
        vkGetBufferMemoryRequirements(x.Device, staging, &needs);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = needs.size;
        allocation.memoryTypeIndex =
            MemoryType(needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        void* mapped = nullptr;
        if (allocation.memoryTypeIndex == UINT32_MAX ||
            vkAllocateMemory(x.Device, &allocation, nullptr, &stagingMemory) != VK_SUCCESS ||
            vkBindBufferMemory(x.Device, staging, stagingMemory, 0) != VK_SUCCESS ||
            vkMapMemory(x.Device, stagingMemory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            if (stagingMemory != VK_NULL_HANDLE) vkFreeMemory(x.Device, stagingMemory, nullptr);
            vkDestroyBuffer(x.Device, staging, nullptr);
            return false;
        }
        std::memcpy(mapped, pixels.data(), pixels.size());
        vkUnmapMemory(x.Device, stagingMemory);
    }
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocateInfo.commandPool = pool;
    allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocateInfo.commandBufferCount = 1;
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(x.Device, &allocateInfo, &command) != VK_SUCCESS ||
        vkCreateFence(x.Device, &fenceInfo, nullptr, &fence) != VK_SUCCESS) {
        vkDestroyBuffer(x.Device, staging, nullptr);
        vkFreeMemory(x.Device, stagingMemory, nullptr);
        return false;
    }
    bool painted = false;
    uint32_t index = 0;
    XrSwapchainImageAcquireInfo acquireInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    XrSwapchainImageWaitInfo imageWait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    imageWait.timeout = 1000000000LL;
    if (x.xrAcquireSwapchainImage(chain->Handle, &acquireInfo, &index) == XR_SUCCESS) {
        if (x.xrWaitSwapchainImage(chain->Handle, &imageWait) == XR_SUCCESS) {
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkBeginCommandBuffer(command, &begin);
            const VkImage target = chain->Images[index];
            ImageBarrier(command, target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                         VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {width, height, 1U};
            vkCmdCopyBufferToImage(command, staging, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            ImageBarrier(command, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                         VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
            vkEndCommandBuffer(command);
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &command;
            const bool submitted = vkQueueSubmit(x.Queue, 1, &submit, fence) == VK_SUCCESS;
            if (submitted && !waitForGpu) {
                XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                x.xrReleaseSwapchainImage(chain->Handle, &releaseInfo);
                gPaintsInFlight.push_back({pool, command, fence, staging, stagingMemory});
                return true;
            }
            painted = submitted && vkWaitForFences(x.Device, 1, &fence, VK_TRUE, 1000000000ULL) == VK_SUCCESS;
        }
        XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        x.xrReleaseSwapchainImage(chain->Handle, &releaseInfo);
    }
    vkDestroyFence(x.Device, fence, nullptr);
    vkFreeCommandBuffers(x.Device, pool, 1, &command);
    vkDestroyBuffer(x.Device, staging, nullptr);
    vkFreeMemory(x.Device, stagingMemory, nullptr);
    return painted;
}

bool WritePng(const std::string& path, const uint8_t* pixels, uint32_t width, uint32_t height, bool bgra);

// The area name's picture for its own panel: the game's 256 x 32 IA8 card decoded (rows top down, as the
// decoder gives them), enlarged `scale` times, premultiplied, in the swapchain's byte order. Brightness (the
// letters' white and their dark rim) and alpha (their shape) are enlarged smoothly (Catmull-Rom, the
// brightness carried premultiplied so no dark fringe comes in from the clear texels round the letters); then
// the alpha's edges are drawn in again round the half-way contour, which stays where it was: a ramp one of the
// game's texels wide becomes about one of the panel's, so the letters keep sharp edges instead of blurring.
// The edge between the letters' fill and their dark rim is drawn in half as steeply (at the full steepness
// their curves show steps), between black and the fill's own brightness. TRIAEVUM_VR_AREA_NAME_DUMP=<folder>:
// each card as decoded and as enlarged, PNGs, and the same as raw RGBA bytes (.rgba, straight, then
// premultiplied) for tuning in tests.
float CatmullRom(float t, float a, float b, float c, float d) {
    return b + 0.5F * t * (c - a + t * (2.0F * a - 5.0F * b + 4.0F * c - d + t * (3.0F * (b - c) + d - a)));
}

// Where the game draws a name card on the HUD panel (width x height pixels): its centre and size there. The
// panel shows the replay's picture in the canvas Vr::HudCanvas notes, the top screen's 400 x 240 fitted
// in that, centred (as the text box's staff is placed: about 0.57 of a panel unit to the screen's pixel)
bool AreaNamePlace(const Fast::Vr::AreaNameCard& card, float width, float height, float out[4]) {
    float canvas[4] = {0.0F, 0.0F, 1.0F, 1.0F};
    const bool noted = Fast::Vr::HudCanvas(canvas);
    const float canvasWidth = canvas[2] * width, canvasHeight = canvas[3] * height;
    const float pixel = std::min(canvasWidth / 400.0F, canvasHeight / 240.0F);
    const float left = canvas[0] * width + 0.5F * (canvasWidth - 400.0F * pixel);
    const float top = canvas[1] * height + 0.5F * (canvasHeight - 240.0F * pixel);
    out[0] = left + card.Centre[0] * pixel, out[1] = top + card.Centre[1] * pixel;
    out[2] = card.Size[0] * pixel, out[3] = card.Size[1] * pixel;
    return noted;
}

std::vector<uint8_t> AreaNamePixels(const Fast::Vr::AreaNameCard& card, uint32_t scale, bool bgra) {
    const uint32_t kWidth = card.Width, kHeight = card.Height;
    if (kWidth == 0U || kHeight == 0U || kWidth > 512U || kHeight > 256U) return {};
    std::vector<uint8_t> rgba;
    const std::span<const uint8_t> bytes(card.Texels.data(), card.Texels.size());
    if (!Fast::Extension::DecodePicaTextureRgba8(card.Format, static_cast<uint16_t>(kWidth), static_cast<uint16_t>(kHeight), bytes, rgba) ||
        rgba.size() < size_t(kWidth) * kHeight * 4U)
        return {};
    std::vector<float> alpha(size_t(kWidth) * kHeight), light(size_t(kWidth) * kHeight);
    for (uint32_t y = 0; y < kHeight; ++y)
        for (uint32_t x = 0; x < kWidth; ++x) {
            const uint8_t* texel = &rgba[(size_t(y) * kWidth + x) * 4U];
            const float a = float(texel[3]) / 255.0F;
            alpha[size_t(y) * kWidth + x] = a;
            light[size_t(y) * kWidth + x] = float(texel[0]) / 255.0F * a;
        }
    float top = 0.0F;   // The fill's brightness: the brightest texel of the letters
    for (size_t i = 0; i < alpha.size(); ++i)
        if (alpha[i] >= 0.5F) top = std::max(top, light[i] / alpha[i]);
    scale = std::clamp(scale, 1U, 4U);
    const float fillSteep = std::max(1.0F, 0.5F * float(scale));
    const uint32_t width = kWidth * scale, height = kHeight * scale;
    std::vector<uint8_t> out(size_t(width) * height * 4U);
    const auto at = [&](const std::vector<float>& plane, int x, int y) {
        x = std::clamp(x, 0, int(kWidth) - 1), y = std::clamp(y, 0, int(kHeight) - 1);
        return plane[size_t(y) * kWidth + size_t(x)];
    };
    const auto sample = [&](const std::vector<float>& plane, float sx, float sy) {
        const int x0 = int(std::floor(sx)), y0 = int(std::floor(sy));
        const float tx = sx - float(x0), ty = sy - float(y0);
        float rows[4];
        for (int j = -1; j <= 2; ++j)
            rows[j + 1] = CatmullRom(tx, at(plane, x0 - 1, y0 + j), at(plane, x0, y0 + j), at(plane, x0 + 1, y0 + j), at(plane, x0 + 2, y0 + j));
        return CatmullRom(ty, rows[0], rows[1], rows[2], rows[3]);
    };
    static const float sharpen = [] {
        const char* value = std::getenv("TRIAEVUM_VR_AREA_NAME_SHARPEN");
        return value != nullptr ? std::clamp(std::strtof(value, nullptr), 0.0F, 1.0F) : 1.0F;
    }();
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x) {
            const float sx = (float(x) + 0.5F) / float(scale) - 0.5F, sy = (float(y) + 0.5F) / float(scale) - 0.5F;
            float a = std::clamp(sample(alpha, sx, sy), 0.0F, 1.0F);
            float l = std::clamp(sample(light, sx, sy), 0.0F, 1.0F);
            float brightness = a > 1.0e-4F ? std::clamp(l / a, 0.0F, 1.0F) : 0.0F;
            if (fillSteep > 1.0F && top > 0.0F) {
                const float steep = std::clamp((brightness - 0.5F * top) * fillSteep + 0.5F * top, 0.0F, top);
                brightness = brightness + sharpen * (steep - brightness);
            }
            if (scale > 1U) {
                // The edge's ramp steepened `scale` times about the half-way contour
                const float steep = std::clamp((a - 0.5F) * float(scale) + 0.5F, 0.0F, 1.0F);
                a = a + sharpen * (steep - a);
            }
            l = brightness * a;
            uint8_t* pixel = &out[(size_t(y) * width + x) * 4U];
            const uint8_t value = uint8_t(std::lround(l * 255.0F));
            pixel[bgra ? 2 : 0] = value, pixel[1] = value, pixel[bgra ? 0 : 2] = value;
            pixel[3] = uint8_t(std::lround(a * 255.0F));
        }
    if (const char* folder = std::getenv("TRIAEVUM_VR_AREA_NAME_DUMP")) {
        char name[64];
        std::snprintf(name, sizeof(name), "/area_name_%016llx", static_cast<unsigned long long>(card.Hash));
        const std::string stem = std::string(folder) + name;
        (void)WritePng(stem + "_game.png", rgba.data(), kWidth, kHeight, false);
        (void)WritePng(stem + "_x" + std::to_string(scale) + ".png", out.data(), width, height, bgra);
        std::ofstream(stem + "_game.rgba", std::ios::binary).write(reinterpret_cast<const char*>(rgba.data()), std::streamsize(rgba.size()));
        std::ofstream(stem + "_x" + std::to_string(scale) + ".rgba", std::ios::binary)
            .write(reinterpret_cast<const char*>(out.data()), std::streamsize(out.size()));
    }
    return out;
}

// A premultiplied picture with a layer's colour scale put into it (`light` its colour's, `alpha` its alpha's), for a
// runtime without XR_KHR_composition_layer_color_scale_bias. The runtime scales the light itself and every swapchain
// here is sRGB (EnsureSwapchain), so the colour is decoded, scaled and coded again.
std::vector<uint8_t> ScaledPixels(const std::vector<uint8_t>& pixels, float light, float alpha) {
    std::array<uint8_t, 256> colour{}, cover{};
    for (int i = 0; i < 256; ++i) {
        const float value = float(i) / 255.0F;
        const float linear = (value <= 0.04045F ? value / 12.92F : std::pow((value + 0.055F) / 1.055F, 2.4F)) * light;
        const float scaled = linear <= 0.0031308F ? linear * 12.92F : 1.055F * std::pow(linear, 1.0F / 2.4F) - 0.055F;
        colour[i] = uint8_t(std::lround(std::clamp(scaled, 0.0F, 1.0F) * 255.0F));
        cover[i] = uint8_t(std::lround(std::clamp(value * alpha, 0.0F, 1.0F) * 255.0F));
    }
    std::vector<uint8_t> out(pixels.size());
    for (size_t i = 0; i + 3U < pixels.size(); i += 4U) {
        for (size_t channel = 0; channel < 3U; ++channel) out[i + channel] = colour[pixels[i + channel]];
        out[i + 3U] = cover[pixels[i + 3U]];
    }
    return out;
}
} // namespace

void DumpAreaNameCard(const Fast::Vr::AreaNameCard& card) {
    // On the HUD panel in its 400 x 240 units
    float place[4];
    const bool noted = AreaNamePlace(card, 400.0F, 240.0F, place);
    const float x = place[0], y = place[1], w = place[2], h = place[3];
    float canvas[4] = {0.0F, 0.0F, 1.0F, 1.0F};
    (void)Fast::Vr::HudCanvas(canvas);
    Log("a name card%s: %016llx %u x %u, colour %.2f %.2f %.2f %.2f, centre %.1f, %.1f, size %.1f x %.1f on the top screen; "
        "canvas %d %.3f %.3f %.3f %.3f: on the panel x %.1f .. %.1f, y %.1f .. %.1f", card.Cinema ? " in the cinema" : "",
        static_cast<unsigned long long>(card.Hash),
        card.Width, card.Height, card.Colour[0], card.Colour[1], card.Colour[2], card.Colour[3], card.Centre[0], card.Centre[1],
        card.Size[0], card.Size[1], int(noted), canvas[0], canvas[1], canvas[2], canvas[3], x - 0.5F * w, x + 0.5F * w, y - 0.5F * h,
        y + 0.5F * h);
    for (const uint32_t scale : {1U, 2U, 4U}) (void)AreaNamePixels(card, scale, false);
}

namespace {
// Application SpaceWarp's images (XR_FB_space_warp) without motion: for each eye its own motion vectors
// (RGBA16F) all zero and its own depth all at the far plane, as in TimeSplitters 2 VR: `width` x `height` each (the part the layers
// name, SpaceWarpMargin) with a quarter of that again painted the same round it on every side. Every image of
// every one of its swapchains is painted here, once: nothing is drawn into them later, and whichever image the
// runtime reads holds the same. Each eye has its own images, all painted: with both eyes side by side in one
// image, or one image of the three painted, part of the right eye flashes black while SpaceWarp runs. The
// margin is far too, because the runtime reads past the part's edge.
VkExtent2D SpaceWarpMargin(uint32_t width, uint32_t height) { return {width / 4U, height / 4U}; }

bool PaintSpaceWarp(XrSession session, Swapchain motion[2], Swapchain depth[2], uint32_t width, uint32_t height,
                    VkCommandPool pool) {
    auto& x = X();
    const VkExtent2D margin = SpaceWarpMargin(width, height);
    const uint32_t wholeWidth = width + 2U * margin.width, wholeHeight = height + 2U * margin.height;
    uint32_t count = 0;
    x.xrEnumerateSwapchainFormats(session, 0, &count, nullptr);
    std::vector<int64_t> formats(count);
    x.xrEnumerateSwapchainFormats(session, count, &count, formats.data());
    const auto offered = [&](VkFormat format) {
        return std::find(formats.begin(), formats.end(), static_cast<int64_t>(format)) != formats.end();
    };
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    for (VkFormat candidate : {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT})
        if (offered(candidate)) { depthFormat = candidate; break; }
    if (!offered(VK_FORMAT_R16G16B16A16_SFLOAT) || depthFormat == VK_FORMAT_UNDEFINED)
        return Log("Application SpaceWarp: the runtime offers no RGBA16F or depth swapchain format"), false;
    const auto make = [&](Swapchain* chain, VkFormat format, XrSwapchainUsageFlags usage) {
        if (chain->Handle != XR_NULL_HANDLE) return true;
        XrSwapchainCreateInfo createInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        createInfo.usageFlags = usage | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        createInfo.format = static_cast<int64_t>(format);
        createInfo.sampleCount = 1;
        createInfo.width = wholeWidth;
        createInfo.height = wholeHeight;
        createInfo.faceCount = 1;
        createInfo.arraySize = 1;
        createInfo.mipCount = 1;
        XrResult result = x.xrCreateSwapchain(session, &createInfo, &chain->Handle);
        if (result != XR_SUCCESS)
            return Log("Application SpaceWarp: xrCreateSwapchain (%s) failed (%s)", chain->Name, XrError(result)), false;
        uint32_t images = 0;
        x.xrEnumerateSwapchainImages(chain->Handle, 0, &images, nullptr);
        std::vector<XrSwapchainImageVulkan2KHR> list(images, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
        result = x.xrEnumerateSwapchainImages(chain->Handle, images, &images,
                                              reinterpret_cast<XrSwapchainImageBaseHeader*>(list.data()));
        if (result != XR_SUCCESS || images == 0) {
            x.xrDestroySwapchain(chain->Handle);
            chain->Handle = XR_NULL_HANDLE;
            return Log("Application SpaceWarp: xrEnumerateSwapchainImages (%s) failed (%s)", chain->Name, XrError(result)), false;
        }
        chain->Images.clear();
        for (const auto& image : list) chain->Images.push_back(image.image);
        chain->Width = wholeWidth, chain->Height = wholeHeight, chain->Format = format, chain->SourceFormat = format;
        Log("headset swapchain (%s) %u x %u, format %d, %u images", chain->Name, wholeWidth, wholeHeight,
            static_cast<int>(format), images);
        return true;
    };
    for (int eye = 0; eye < 2; ++eye)
        if (!make(&motion[eye], VK_FORMAT_R16G16B16A16_SFLOAT, XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) ||
            !make(&depth[eye], depthFormat, XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT))
            return false;
    const VkImageAspectFlags depthAspect = depthFormat == VK_FORMAT_D24_UNORM_S8_UINT
                                               ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT
                                               : VK_IMAGE_ASPECT_DEPTH_BIT;
    // One image taken from the runtime, cleared (zero motion, or the far plane) and given back in the layout
    // OpenXR's Vulkan binding asks for (colour or depth attachment); *index: the image's
    const auto paint = [&](Swapchain* chain, bool isDepth, uint32_t* index) {
        XrSwapchainImageAcquireInfo acquireInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        XrSwapchainImageWaitInfo imageWait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        imageWait.timeout = 1000000000LL;
        XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        if (x.xrAcquireSwapchainImage(chain->Handle, &acquireInfo, index) != XR_SUCCESS) return false;
        // An image not waited for cannot be given back: SpaceWarp is off then, its swapchains unused
        if (x.xrWaitSwapchainImage(chain->Handle, &imageWait) != XR_SUCCESS) return false;
        bool painted = false;
        VkCommandBuffer command = VK_NULL_HANDLE;
        VkCommandBufferAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocateInfo.commandPool = pool;
        allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocateInfo.commandBufferCount = 1;
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence fence = VK_NULL_HANDLE;
        if (*index < chain->Images.size() && vkAllocateCommandBuffers(x.Device, &allocateInfo, &command) == VK_SUCCESS) {
            if (vkCreateFence(x.Device, &fenceInfo, nullptr, &fence) == VK_SUCCESS) {
                VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                vkBeginCommandBuffer(command, &begin);
                VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.image = chain->Images[*index];
                barrier.subresourceRange = {isDepth ? depthAspect : static_cast<VkImageAspectFlags>(VK_IMAGE_ASPECT_COLOR_BIT),
                                            0, 1, 0, 1};
                barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barrier.srcAccessMask = 0;
                barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                                     0, nullptr, 1, &barrier);
                if (isDepth) {
                    const VkClearDepthStencilValue farDepth{kWarpFarDepth, 0U};
                    vkCmdClearDepthStencilImage(command, barrier.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &farDepth, 1,
                                                &barrier.subresourceRange);
                } else {
                    const VkClearColorValue zero{};
                    vkCmdClearColorImage(command, barrier.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1,
                                         &barrier.subresourceRange);
                }
                barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                barrier.newLayout = isDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | (isDepth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT
                                                                             : VK_ACCESS_COLOR_ATTACHMENT_READ_BIT);
                vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
                                     0, nullptr, 1, &barrier);
                vkEndCommandBuffer(command);
                VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
                submit.commandBufferCount = 1;
                submit.pCommandBuffers = &command;
                painted = vkQueueSubmit(x.Queue, 1, &submit, fence) == VK_SUCCESS &&
                          vkWaitForFences(x.Device, 1, &fence, VK_TRUE, 1000000000ULL) == VK_SUCCESS;
                vkDestroyFence(x.Device, fence, nullptr);
            }
            vkFreeCommandBuffers(x.Device, pool, 1, &command);
        }
        x.xrReleaseSwapchainImage(chain->Handle, &releaseInfo);
        return painted;
    };
    // Each swapchain's images in turn (the runtime hands them out in turn; a few more tries if it does not)
    bool painted = true;
    uint32_t paintedImages = 0U, images = 0U;
    for (int eye = 0; eye < 2 && painted; ++eye) {
        for (Swapchain* chain : {&motion[eye], &depth[eye]}) {
            std::vector<bool> done(chain->Images.size(), false);
            size_t left = done.size();
            images += static_cast<uint32_t>(done.size());
            for (size_t tries = 0; painted && left != 0 && tries < done.size() * 3; ++tries) {
                uint32_t index = UINT32_MAX;
                painted = paint(chain, chain == &depth[eye], &index);
                if (painted && index < done.size() && !done[index]) done[index] = true, --left, ++paintedImages;
            }
            if (!painted) break;
        }
    }
    if (painted) x.SpaceWarpDepthFormat.store(static_cast<int>(depthFormat));
    Log("Application SpaceWarp: motion vectors (zero) and depth (far, format %d) %s, %u x %u an eye, its own pair for each "
        "eye, named at %u, %u in images of %u x %u; %u of %u images painted",
        static_cast<int>(depthFormat), painted ? "painted" : "could not be painted", width, height, margin.width,
        margin.height, wholeWidth, wholeHeight, paintedImages, images);
    return painted;
}

// SpaceWarp's images for the next direct slot without them (XrState::WarpSlots): one slot a call, so that making them
// does not hold up a frame. The same formats and size as the painted ones
void EnsureWarpSlots(XrSession session, const Swapchain& motion, const Swapchain& depth) {
    auto& x = X();
    int index = -1;
    {
        std::scoped_lock lock(x.HeldMutex);
        if (!x.DirectMade || x.WarpSlotsFailed) return;
        for (int slot = 0; slot < XrState::kDirectSlots && index < 0; ++slot)
            if (!x.WarpSlots[slot].Made) index = slot;
    }
    const int depthFormat = x.SpaceWarpDepthFormat.load();
    if (index < 0 || depthFormat == 0 || motion.Images.empty() || depth.Images.empty()) return;
    XrState::WarpImages made;
    for (int item = 0; item < 4; ++item) {
        const bool isDepth = (item % 2) == 1;
        XrSwapchainCreateInfo createInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        createInfo.usageFlags = (isDepth ? XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) |
                                XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        createInfo.format = isDepth ? depthFormat : static_cast<int64_t>(VK_FORMAT_R16G16B16A16_SFLOAT);
        createInfo.sampleCount = 1;
        createInfo.width = isDepth ? depth.Width : motion.Width;
        createInfo.height = isDepth ? depth.Height : motion.Height;
        createInfo.faceCount = 1;
        createInfo.arraySize = 1;
        createInfo.mipCount = 1;
        XrResult result = x.xrCreateSwapchain(session, &createInfo, &made.Handles[item]);
        uint32_t images = 0;
        std::vector<XrSwapchainImageVulkan2KHR> list;
        if (result == XR_SUCCESS) {
            x.xrEnumerateSwapchainImages(made.Handles[item], 0, &images, nullptr);
            list.assign(images, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
            result = x.xrEnumerateSwapchainImages(made.Handles[item], images, &images,
                                                  reinterpret_cast<XrSwapchainImageBaseHeader*>(list.data()));
        }
        if (result != XR_SUCCESS || images == 0U) {
            for (XrSwapchain handle : made.Handles)
                if (handle != XR_NULL_HANDLE) x.xrDestroySwapchain(handle);
            Log("Application SpaceWarp: no images of its own for a picture (%s): handed over as each is shown", XrError(result));
            std::scoped_lock lock(x.HeldMutex);
            x.WarpSlotsFailed = true;
            return;
        }
        for (const auto& image : list) made.Images[item].push_back(image.image);
    }
    made.Made = true;
    std::scoped_lock lock(x.HeldMutex);
    x.WarpSlots[index] = std::move(made);
    if (index == XrState::kDirectSlots - 1)
        Log("Application SpaceWarp: each picture has motion and depth images of its own (%d sets, %u x %u an eye)",
            XrState::kDirectSlots, motion.Width, motion.Height);
}

// SpaceWarp's real motion vectors (the renderer's motion pass, gfx_vulkan_vr_motion.cpp): a new picture that has
// them - its slot's motion and depth images, a layer an eye, the swapchains' size - is
// copied into an image of each eye's motion and depth swapchains (all of it, margin too, as in
// TimeSplitters 2 VR: the runtime reads round the named rect). A picture shown again, or one without them, gets zero motion and far depth once (the runtime
// otherwise moves the same picture on again). Submitted on the headset's queue before the images are released
// (the runtime waits for that queue's work). True: the layer has real vectors.
bool HandSpaceWarpMotion(Swapchain motion[2], Swapchain depth[2], const HeldShown& picture, bool newPicture,
                         VkCommandPool pool) {
    auto& x = X();
    static bool zeroHanded = true;   // PaintSpaceWarp left them all zero
    static VkCommandBuffer command = VK_NULL_HANDLE;
    static VkFence fence = VK_NULL_HANDLE;
    static uint64_t handed = 0, zeroed = 0, failed = 0;
    static auto told = std::chrono::steady_clock::now();
    const bool real = newPicture && picture.MotionColor != VK_NULL_HANDLE && picture.MotionDepth != VK_NULL_HANDLE;
    if (!real && zeroHanded) return false;   // Zero already: nothing to hand over
    const int format = x.SpaceWarpDepthFormat.load();
    if (format == 0) return false;
    const VkImageAspectFlags depthAspect = format == VK_FORMAT_D24_UNORM_S8_UINT
                                               ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT
                                               : VK_IMAGE_ASPECT_DEPTH_BIT;
    if (command == VK_NULL_HANDLE) {
        VkCommandBufferAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocateInfo.commandPool = pool;
        allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocateInfo.commandBufferCount = 1;
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (vkAllocateCommandBuffers(x.Device, &allocateInfo, &command) != VK_SUCCESS ||
            vkCreateFence(x.Device, &fenceInfo, nullptr, &fence) != VK_SUCCESS) {
            command = VK_NULL_HANDLE;
            return false;
        }
    }
    // The last hand-over's commands finished long since: a frame ago
    if (vkWaitForFences(x.Device, 1, &fence, VK_TRUE, 100000000ULL) != VK_SUCCESS) return ++failed, false;
    // The four images taken from the runtime
    uint32_t index[2][2] = {};
    int acquired = 0;
    bool ok = true;
    Swapchain* chains[4] = {&motion[0], &depth[0], &motion[1], &depth[1]};
    for (Swapchain* chain : chains) {
        XrSwapchainImageAcquireInfo acquireInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        XrSwapchainImageWaitInfo imageWait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        imageWait.timeout = 100000000LL;
        uint32_t* slot = &index[acquired / 2][acquired % 2];
        if (x.xrAcquireSwapchainImage(chain->Handle, &acquireInfo, slot) != XR_SUCCESS) { ok = false; break; }
        ++acquired;
        if (x.xrWaitSwapchainImage(chain->Handle, &imageWait) != XR_SUCCESS || *slot >= chain->Images.size()) {
            ok = false;
            break;
        }
    }
    if (ok) {
        vkResetFences(x.Device, 1, &fence);
        vkResetCommandBuffer(command, 0);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(command, &begin);
        VkImageMemoryBarrier barriers[4]{};
        for (int item = 0; item < 4; ++item) {
            const bool isDepth = (item % 2) == 1;
            auto& barrier = barriers[item];
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = chains[item]->Images[index[item / 2][item % 2]];
            barrier.subresourceRange = {isDepth ? depthAspect : static_cast<VkImageAspectFlags>(VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1};
            barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.srcAccessMask = 0;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        }
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 4, barriers);
        for (int eye = 0; eye < 2; ++eye) {
            Swapchain* colorChain = chains[eye * 2];
            Swapchain* depthChain = chains[eye * 2 + 1];
            const VkImage colorImage = colorChain->Images[index[eye][0]];
            const VkImage depthImage = depthChain->Images[index[eye][1]];
            if (real) {
                VkImageCopy region{};
                region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, static_cast<uint32_t>(eye), 1};
                region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                region.extent = {colorChain->Width, colorChain->Height, 1};
                vkCmdCopyImage(command, picture.MotionColor, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, colorImage,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
                region.srcSubresource = {depthAspect, 0, static_cast<uint32_t>(eye), 1};
                region.dstSubresource = {depthAspect, 0, 0, 1};
                vkCmdCopyImage(command, picture.MotionDepth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depthImage,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            } else {
                const VkClearColorValue zero{};
                const VkImageSubresourceRange colorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                vkCmdClearColorImage(command, colorImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &colorRange);
                const VkClearDepthStencilValue farDepth{kWarpFarDepth, 0U};
                const VkImageSubresourceRange depthRange{depthAspect, 0, 1, 0, 1};
                vkCmdClearDepthStencilImage(command, depthImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &farDepth, 1, &depthRange);
            }
        }
        for (int item = 0; item < 4; ++item) {
            const bool isDepth = (item % 2) == 1;
            auto& barrier = barriers[item];
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.newLayout = isDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | (isDepth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT
                                                                         : VK_ACCESS_COLOR_ATTACHMENT_READ_BIT);
        }
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                             nullptr, 4, barriers);
        vkEndCommandBuffer(command);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        // The frame loop holds QueueMutex from xrBeginFrame to xrEndFrame, so it is not taken here: taking it would
        // hang the headset thread.
        ok = vkQueueSubmit(x.Queue, 1, &submit, fence) == VK_SUCCESS;
    }
    // Every image taken is given back, written or not
    for (int item = 0; item < acquired; ++item) {
        XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        x.xrReleaseSwapchainImage(chains[item]->Handle, &releaseInfo);
    }
    if (!ok) {
        ++failed;
        zeroHanded = false;   // Unknown now: zeroed at the next chance
        return false;
    }
    if (real) ++handed; else ++zeroed;
    zeroHanded = !real;
    const auto now = std::chrono::steady_clock::now();
    if (now - told >= std::chrono::seconds(10)) {
        Log("Application SpaceWarp: real motion vectors handed over with %llu pictures, zero motion %llu times, %llu "
            "hand-overs failed (10 s)", static_cast<unsigned long long>(handed), static_cast<unsigned long long>(zeroed),
            static_cast<unsigned long long>(failed));
        handed = zeroed = failed = 0;
        told = now;
    }
    return real;
}

// The aim marker's image (SetAimMarker): the bow's reticle - three cream marks round a dot, with a
// thin dark edge - at (0, 0, 64, 64); the hookshot's red dot
// with its glow at (64, 0, 64, 64); the beam's cross-section (a red core fading out) at (128, 0, 16,
// 64), stretched along its length; the digits 0..9 at (32 d, 64, 32, 32), cream with the dark edge.
constexpr uint32_t kAimWidth = 320U, kAimHeight = 96U;

std::vector<uint8_t> AimPixels(bool bgra) {
    std::vector<float> rgba(size_t(kAimWidth) * kAimHeight * 4U, 0.0F);
    const auto over = [&](uint32_t px, uint32_t py, const float colour[3], float alpha) {
        if (alpha <= 0.0F) return;
        float* out = &rgba[(size_t(py) * kAimWidth + px) * 4U];
        for (int c = 0; c < 3; ++c) out[c] = colour[c] * alpha + out[c] * (1.0F - alpha);   // Premultiplied
        out[3] = alpha + out[3] * (1.0F - alpha);
    };
    const auto segment = [](float px, float py, float ax, float ay, float bx, float by) {
        const float abx = bx - ax, aby = by - ay, apx = px - ax, apy = py - ay;
        const float l2 = abx * abx + aby * aby;
        const float t = l2 > 0.0F ? std::clamp((apx * abx + apy * aby) / l2, 0.0F, 1.0F) : 0.0F;
        return std::hypot(apx - abx * t, apy - aby * t);
    };
    const float cream[3] = {1.0F, 0.97F, 0.88F}, dark[3] = {0.12F, 0.09F, 0.06F};
    // Strokes: a dark edge, the cream ink over it
    const auto strokes = [&](uint32_t left, uint32_t top, uint32_t side, const std::vector<std::array<float, 4>>& lines,
                             float half, float dot) {
        for (uint32_t y = 0; y < side; ++y)
            for (uint32_t px = 0; px < side; ++px) {
                const float fx = float(px) + 0.5F, fy = float(y) + 0.5F;
                float d = 1e9F;
                for (const auto& l : lines) d = std::min(d, segment(fx, fy, l[0], l[1], l[2], l[3]) - half);
                if (dot > 0.0F) d = std::min(d, std::hypot(fx - side * 0.5F, fy - side * 0.5F) - dot);
                over(left + px, top + y, dark, std::clamp(2.2F - d, 0.0F, 1.0F) * 0.8F);
                over(left + px, top + y, cream, std::clamp(0.5F - d, 0.0F, 1.0F));
            }
    };
    {   // the reticle: a mark up, two down to the sides (screen y down), and the dot
        std::vector<std::array<float, 4>> marks;
        for (const float degrees : {90.0F, 210.0F, 330.0F}) {
            const float a = degrees * 3.14159265F / 180.0F, c = std::cos(a), sn = -std::sin(a);
            marks.push_back({32.0F + 11.0F * c, 32.0F + 11.0F * sn, 32.0F + 24.0F * c, 32.0F + 24.0F * sn});
        }
        strokes(0U, 0U, 64U, marks, 1.8F, 3.2F);
    }
    for (uint32_t y = 0; y < 64U; ++y)   // the red dot and its glow
        for (uint32_t px = 0; px < 64U; ++px) {
            const float d = std::hypot(float(px) + 0.5F - 32.0F, float(y) + 0.5F - 32.0F);
            const float red[3] = {1.0F, 0.12F, 0.08F}, core[3] = {1.0F, 0.85F, 0.8F};
            over(64U + px, y, red, 0.5F * std::exp(-(d * d) / (2.0F * 9.0F * 9.0F)));
            over(64U + px, y, red, std::clamp(8.0F - d, 0.0F, 1.0F));
            over(64U + px, y, core, std::clamp(3.5F - d, 0.0F, 1.0F));
        }
    for (uint32_t y = 0; y < 64U; ++y)   // the yellow dot (the hookshot on what it grabs, or an actor)
        for (uint32_t px = 0; px < 64U; ++px) {
            const float d = std::hypot(float(px) + 0.5F - 32.0F, float(y) + 0.5F - 32.0F);
            const float yellow[3] = {1.0F, 0.82F, 0.08F}, core[3] = {1.0F, 0.98F, 0.8F};
            over(144U + px, y, yellow, 0.55F * std::exp(-(d * d) / (2.0F * 10.0F * 10.0F)));
            over(144U + px, y, yellow, std::clamp(9.0F - d, 0.0F, 1.0F));
            over(144U + px, y, core, std::clamp(3.5F - d, 0.0F, 1.0F));
        }
    for (uint32_t y = 0; y < 64U; ++y)   // the beam's cross-section
        for (uint32_t px = 0; px < 16U; ++px) {
            const float d = std::fabs(float(px) + 0.5F - 8.0F);
            const float red[3] = {1.0F, 0.15F, 0.1F}, core[3] = {1.0F, 0.55F, 0.5F};
            over(128U + px, y, red, 0.55F * std::exp(-(d * d) / (2.0F * 2.6F * 2.6F)));
            over(128U + px, y, core, std::clamp(1.6F - d, 0.0F, 1.0F) * 0.95F);
        }
    // Two 56 px cells on the unused end of the reticle row. Keep the centre
    // open around the directional marks so the surface stays visible.
    for (uint32_t left : {208U, 264U}) {
        for (uint32_t y = 0; y < 56U; ++y)
            for (uint32_t x = 0; x < 56U; ++x) {
                const float d = std::abs(std::hypot(float(x) - 27.5F, float(y) - 27.5F) - 21.5F);
                over(left + x, y, dark, std::clamp(4.0F - d, 0.0F, 1.0F) * 0.80F);
                over(left + x, y, cream, std::clamp(2.0F - d, 0.0F, 1.0F));
            }
    }
    strokes(208, 0, 56, {{21, 22, 15, 28}, {15, 28, 21, 34}, {35, 22, 41, 28}, {41, 28, 35, 34}}, 1.6F, 2.4F);
    strokes(264, 0, 56, {{18, 27, 28, 17}, {28, 17, 38, 27}, {28, 18, 28, 35}, {20, 39, 36, 39}}, 1.6F, 0.0F);
    // Same coverage as the wheel. Only the ten digits fit in this row.
    {
        std::scoped_lock lock(Fast::Vr::gAimMutex);
        const auto& glyphs = Fast::Vr::gAimGlyphs;
        for (uint32_t y = 0; y < glyphs.Cell; ++y) {
            for (uint32_t px = 0; px < kAimWidth; ++px) {
                over(px, 64U + y, dark, glyphs.alpha[y * glyphs.Width + px] * (0.8F / 255.0F));
                over(px, 64U + y, cream, glyphs.alpha[(y + glyphs.Cell) * glyphs.Width + px] / 255.0F);
            }
        }
    }
    std::vector<uint8_t> bytes(rgba.size());
    for (size_t i = 0; i < size_t(kAimWidth) * kAimHeight; ++i) {
        const float* in = &rgba[i * 4U];
        uint8_t* out = &bytes[i * 4U];
        out[bgra ? 2 : 0] = uint8_t(std::lround(std::clamp(in[0], 0.0F, 1.0F) * 255.0F));
        out[1] = uint8_t(std::lround(std::clamp(in[1], 0.0F, 1.0F) * 255.0F));
        out[bgra ? 0 : 2] = uint8_t(std::lround(std::clamp(in[2], 0.0F, 1.0F) * 255.0F));
        out[3] = uint8_t(std::lround(std::clamp(in[3], 0.0F, 1.0F) * 255.0F));
    }
    return bytes;
}

// A rotation's quaternion from its matrix's columns (x, y, z axes)
XrQuaternionf QuatFromAxes(const float xAxis[3], const float yAxis[3], const float zAxis[3]) {
    const float m00 = xAxis[0], m11 = yAxis[1], m22 = zAxis[2];
    const float trace = m00 + m11 + m22;
    XrQuaternionf q{};
    if (trace > 0.0F) {
        const float s2 = std::sqrt(trace + 1.0F) * 2.0F;
        q.w = 0.25F * s2, q.x = (yAxis[2] - zAxis[1]) / s2, q.y = (zAxis[0] - xAxis[2]) / s2, q.z = (xAxis[1] - yAxis[0]) / s2;
    } else if (m00 > m11 && m00 > m22) {
        const float s2 = std::sqrt(1.0F + m00 - m11 - m22) * 2.0F;
        q.w = (yAxis[2] - zAxis[1]) / s2, q.x = 0.25F * s2, q.y = (yAxis[0] + xAxis[1]) / s2, q.z = (zAxis[0] + xAxis[2]) / s2;
    } else if (m11 > m22) {
        const float s2 = std::sqrt(1.0F + m11 - m00 - m22) * 2.0F;
        q.w = (zAxis[0] - xAxis[2]) / s2, q.x = (yAxis[0] + xAxis[1]) / s2, q.y = 0.25F * s2, q.z = (zAxis[1] + yAxis[2]) / s2;
    } else {
        const float s2 = std::sqrt(1.0F + m22 - m00 - m11) * 2.0F;
        q.w = (xAxis[1] - yAxis[0]) / s2, q.x = (zAxis[0] + xAxis[2]) / s2, q.y = (zAxis[1] + yAxis[2]) / s2, q.z = 0.25F * s2;
    }
    return q;
}

// The held image into the runtime's image (left in TRANSFER_DST for anything recorded after).
void RecordHeldToTarget(VkCommandBuffer command, const HeldImage& held, VkImage target, bool copy) {
    ImageBarrier(command, target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                 VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkRect2D rects[2];
    const uint32_t count = PictureCopyRegions(held.Width, held.Height, held.HasParts && held.HasPartFields, held.Parts, rects);
    if (copy) {
        VkImageCopy regions[2]{};
        for (uint32_t i = 0; i < count; ++i) {
            regions[i].srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            regions[i].dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            regions[i].srcOffset = regions[i].dstOffset = {rects[i].offset.x, rects[i].offset.y, 0};
            regions[i].extent = {rects[i].extent.width, rects[i].extent.height, 1};
        }
        vkCmdCopyImage(command, held.Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions);
    } else {
        VkImageBlit regions[2]{};
        for (uint32_t i = 0; i < count; ++i) {
            regions[i].srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            regions[i].dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            regions[i].srcOffsets[0] = {rects[i].offset.x, rects[i].offset.y, 0};
            regions[i].srcOffsets[1] = {rects[i].offset.x + static_cast<int32_t>(rects[i].extent.width),
                                        rects[i].offset.y + static_cast<int32_t>(rects[i].extent.height), 1};
            regions[i].dstOffsets[0] = regions[i].srcOffsets[0];
            regions[i].dstOffsets[1] = regions[i].srcOffsets[1];
        }
        vkCmdBlitImage(command, held.Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions, VK_FILTER_NEAREST);
    }
}

void RecordTargetDone(VkCommandBuffer command, VkImage target) {
    ImageBarrier(command, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                 VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT,
                 VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
}

// The ring's recorded copies are dropped (none of its submissions is on the GPU after: only this ring's
// fences guard them).
void ClearCopyCache(CopyRing* ring) {
    auto& x = X();
    if (ring->Cache.empty()) return;
    for (int entry = 0; entry < kCopyRing; ++entry)
        if (ring->Pending[entry]) vkWaitForFences(x.Device, 1, &ring->Fences[entry], VK_TRUE, 1000000000ULL);
    vkResetCommandPool(x.Device, ring->CachePool, 0);
    std::vector<VkCommandBuffer> commands;
    for (const auto& recorded : ring->Cache) commands.push_back(recorded.Command);
    vkFreeCommandBuffers(x.Device, ring->CachePool, static_cast<uint32_t>(commands.size()), commands.data());
    ring->Cache.clear();
}

void DestroyCopyStage(CopyRing* ring) {
    auto& x = X();
    if (ring->Stage != VK_NULL_HANDLE) vkDestroyImage(x.Device, ring->Stage, nullptr);
    if (ring->StageMemory != VK_NULL_HANDLE) vkFreeMemory(x.Device, ring->StageMemory, nullptr);
    ring->Stage = VK_NULL_HANDLE, ring->StageMemory = VK_NULL_HANDLE;
    ring->StageWidth = ring->StageHeight = 0, ring->StageFormat = VK_FORMAT_UNDEFINED;
}

uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags flags);

// The ring's staging image, of the held image's size and format (made now if it has none of them; the
// recorded copies naming an old one dropped first). False when it cannot be made.
bool EnsureCopyStage(CopyRing* ring, const HeldImage& held) {
    auto& x = X();
    if (ring->Stage != VK_NULL_HANDLE && ring->StageWidth == held.Width && ring->StageHeight == held.Height &&
        ring->StageFormat == held.Format)
        return true;
    static bool failed = false;
    if (failed) return false;
    ClearCopyCache(ring);
    DestroyCopyStage(ring);
    VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = held.Format;
    imageInfo.extent = {held.Width, held.Height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkMemoryRequirements requirements{};
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    if (vkCreateImage(x.Device, &imageInfo, nullptr, &ring->Stage) != VK_SUCCESS) ring->Stage = VK_NULL_HANDLE;
    if (ring->Stage != VK_NULL_HANDLE) {
        vkGetImageMemoryRequirements(x.Device, ring->Stage, &requirements);
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    }
    if (ring->Stage == VK_NULL_HANDLE || allocation.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(x.Device, &allocation, nullptr, &ring->StageMemory) != VK_SUCCESS ||
        vkBindImageMemory(x.Device, ring->Stage, ring->StageMemory, 0) != VK_SUCCESS) {
        DestroyCopyStage(ring);
        Log("cannot make the copies' staging image (%u x %u): each held image copied straight in", held.Width,
            held.Height);
        failed = true;
        return false;
    }
    ring->StageWidth = held.Width, ring->StageHeight = held.Height, ring->StageFormat = held.Format;
    return true;
}

// The ring's recorded command buffer copying source into target, for held's size and eyes' parts (recorded
// now by record(command) if new); VK_NULL_HANDLE when it cannot be. Simultaneous use: an earlier submission
// of it may still be on the GPU.
template <typename Record>
VkCommandBuffer CachedCommand(CopyRing* ring, VkImage source, VkImage target, const HeldImage& held, bool copy,
                              Record record) {
    auto& x = X();
    const bool cut = held.HasParts && held.HasPartFields;
    for (const auto& recorded : ring->Cache)
        if (recorded.Source == source && recorded.Target == target && recorded.Width == held.Width &&
            recorded.Height == held.Height && recorded.Copy == copy && recorded.Cut == cut &&
            (!cut || (SameRect(recorded.Parts[0], held.Parts[0]) && SameRect(recorded.Parts[1], held.Parts[1]))))
            return recorded.Command;
    VkCommandBufferAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocateInfo.commandPool = ring->CachePool;
    allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocateInfo.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(x.Device, &allocateInfo, &command) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
    vkBeginCommandBuffer(command, &begin);
    record(command);
    if (vkEndCommandBuffer(command) != VK_SUCCESS) {
        vkFreeCommandBuffers(x.Device, ring->CachePool, 1, &command);
        return VK_NULL_HANDLE;
    }
    ring->Cache.push_back({source, target, held.Width, held.Height, copy, cut,
                           {cut ? held.Parts[0] : VkRect2D{}, cut ? held.Parts[1] : VkRect2D{}}, command});
    return command;
}

// The ring's recorded copies of this held image into this runtime image, to submit in this order (recorded
// now if new): through the ring's staging image (two: held -> stage, stage -> runtime image) or straight
// (one). 0 when they cannot be had (the caller records one as before).
uint32_t CachedHeldCopies(CopyRing* ring, const HeldImage& held, VkImage target, bool copy, VkCommandBuffer out[2]) {
    auto& x = X();
    if (ring->CachePool == VK_NULL_HANDLE) return 0;
    const uint32_t generation = x.CopyGeneration.load();
    if (ring->CacheGeneration != generation || ring->Cache.size() >= 48U) {
        // New held or runtime images, rarely: the recorded copies name the old ones
        ClearCopyCache(ring);
        ring->CacheGeneration = generation;
    }
    if (copy && CopyStageEnabled() && EnsureCopyStage(ring, held)) {
        const VkImage stage = ring->Stage;
        // Held -> stage. (Its last contents are not wanted: from UNDEFINED. The stage's last reader, the
        // previous stage -> runtime copy, is earlier on this queue: the barrier waits for its transfer.)
        out[0] = CachedCommand(ring, held.Image, stage, held, copy, [&](VkCommandBuffer command) {
            ImageBarrier(command, stage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                         VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkRect2D rects[2];
            const uint32_t count =
                PictureCopyRegions(held.Width, held.Height, held.HasParts && held.HasPartFields, held.Parts, rects);
            VkImageCopy regions[2]{};
            for (uint32_t i = 0; i < count; ++i) {
                regions[i].srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                regions[i].dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                regions[i].srcOffset = regions[i].dstOffset = {rects[i].offset.x, rects[i].offset.y, 0};
                regions[i].extent = {rects[i].extent.width, rects[i].extent.height, 1};
            }
            vkCmdCopyImage(command, held.Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, stage,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions);
            ImageBarrier(command, stage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT);
        });
        // Stage -> runtime image: the same copy as from a held image
        HeldImage staged = held;
        staged.Image = stage;
        out[1] = out[0] == VK_NULL_HANDLE ? VK_NULL_HANDLE
                                          : CachedCommand(ring, stage, target, held, copy, [&](VkCommandBuffer command) {
                                                RecordHeldToTarget(command, staged, target, copy);
                                                RecordTargetDone(command, target);
                                            });
        if (out[0] != VK_NULL_HANDLE && out[1] != VK_NULL_HANDLE) return 2U;
    }
    out[0] = CachedCommand(ring, held.Image, target, held, copy, [&](VkCommandBuffer command) {
        RecordHeldToTarget(command, held, target, copy);
        RecordTargetDone(command, target);
    });
    return out[0] != VK_NULL_HANDLE ? 1U : 0U;
}

bool TakeGpuWatch(uint32_t* count, double* busy, double* busyMax, double* turn, double* turnMax);
bool PictureDue(uint64_t value);
// The picture latch: its frames after the submit now, and how often that number changed - the ten seconds' line
std::atomic<uint32_t> gLatchChanges{0U}, gLatchFrames{0U};

// On Quest the first release can still present the previous HUD pixels. The menu uses the
// whole image where gameplay cuts out the map and A button. Prime the new layout once,
// then publish it on the next successful release, even when the paused HUD is cached.
bool HudLayoutChanged(uint8_t previous, uint8_t next) {
    return ((previous ^ next) & Fast::Vr::kRenderMenuOpen) != 0U &&
           ((previous | next) & Fast::Vr::kRenderHudOnWrists) != 0U;
}

bool ShowHeld(XrSession session, int set, Swapchain* chain, HeldShown* shown, CopyRing* ring) {
    auto& x = X();
    ReapCopies(set, ring);
    // A free copy slot (the GPU finishes a copy within a frame or two; waiting is the exception)
    int entry = -1;
    for (int candidate = 0; candidate < kCopyRing && entry < 0; ++candidate)
        if (!ring->Pending[candidate]) entry = candidate;
    if (entry < 0) {
        vkWaitForFences(x.Device, kCopyRing, ring->Fences, VK_FALSE, 100000000ULL);
        ReapCopies(set, ring);
        for (int candidate = 0; candidate < kCopyRing && entry < 0; ++candidate)
            if (!ring->Pending[candidate]) entry = candidate;
        if (entry < 0) return false;
    }
    const VkCommandBuffer command = ring->Commands[entry];
    const VkFence fence = ring->Fences[entry];
    int slot = -1;
    HeldImage held;
    {
        std::scoped_lock lock(x.HeldMutex);
        auto& heldSet = x.Sets[set];
        uint64_t completed = 0;
        x.GetCounter(x.Device, x.Timeline, &completed);
        // The newest picture the GPU has finished copying, if newer than the one shown. (The very
        // newest is usually still on the GPU: the render thread runs ahead of it.)
        for (int index = 0; index < static_cast<int>(kHeld); ++index) {
            const auto& candidate = heldSet.Held[index];
            if (candidate.Image == VK_NULL_HANDLE || candidate.Frame == 0U || candidate.Value > completed ||
                candidate.Frame < shown->Frame)
                continue;
            // Prefer a newer picture. Reuse the primed one only after its copy fence
            // has retired, so two pending copies never share the same XrBusy bit.
            if (candidate.Frame == shown->Frame && !shown->HudLayoutPending && !shown->DialoguePending) continue;
            if (set == kHudSet && candidate.XrBusy) continue;
            // The eyes' pictures each on their own tick: PictureDue
            if (set == kMainSet && !PictureDue(candidate.Value)) continue;
            if (slot < 0 || candidate.Frame > heldSet.Held[slot].Frame) slot = index;
        }
        if (slot >= 0) {
            heldSet.Held[slot].XrBusy = true;
            held = heldSet.Held[slot];
        }
    }
    if (slot < 0) return false;
    bool done = false;
    uint32_t index = 0;
    XrSwapchainImageAcquireInfo acquireInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    XrSwapchainImageWaitInfo imageWait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    imageWait.timeout = 1000000000LL;
    if (EnsureSwapchain(session, chain, held.Format, held.Width, held.Height) &&
        x.xrAcquireSwapchainImage(chain->Handle, &acquireInfo, &index) == XR_SUCCESS) {
        if (x.xrWaitSwapchainImage(chain->Handle, &imageWait) == XR_SUCCESS) {
            const VkImage target = chain->Images[index];
            const uint32_t copyNumber = ++x.CopiesRecorded[set];
            // The eyes and the HUD: a recorded copy (the wrist's has the VIEW button's snapshot,
            // and the copy markers number each copy)
            VkCommandBuffer submitCommands[2] = {};
            uint32_t submitCount = set != kLowerSet && x.WriteMarker == nullptr && CopyCacheEnabled()
                ? CachedHeldCopies(ring, held, target, chain->Copy, submitCommands) : 0U;
            if (submitCount == 0U) {
                submitCommands[0] = command;
                submitCount = 1U;
                if (ring->Pools[entry] != VK_NULL_HANDLE)
                    vkResetCommandPool(x.Device, ring->Pools[entry], 0);
                else
                    vkResetCommandBuffer(command, 0);
                VkCommandBufferBeginInfo commandBegin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                commandBegin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                vkBeginCommandBuffer(command, &commandBegin);
                if (x.WriteMarker != nullptr)
                    x.WriteMarker(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, x.MarkerBuffer,
                                  sizeof(uint32_t) * 2U * static_cast<uint32_t>(set), copyNumber);
                RecordHeldToTarget(command, held, target, chain->Copy);
                if (set == kLowerSet) RecordViewSnapshot(command, held, target, chain->Copy);
                RecordTargetDone(command, target);
                if (x.WriteMarker != nullptr)
                    x.WriteMarker(command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, x.MarkerBuffer,
                                  sizeof(uint32_t) * (2U * static_cast<uint32_t>(set) + 1U), copyNumber);
                vkEndCommandBuffer(command);
            }
            // The held image's copy was signalled on the renderer's queue: wait for it here too,
            // which also makes its writes visible to this queue.
            const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
            timeline.waitSemaphoreValueCount = 1;
            timeline.pWaitSemaphoreValues = &held.Value;
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.pNext = &timeline;
            submit.waitSemaphoreCount = 1;
            submit.pWaitSemaphores = &x.Timeline;
            submit.pWaitDstStageMask = &waitStage;
            submit.commandBufferCount = submitCount;
            submit.pCommandBuffers = submitCommands;
            vkResetFences(x.Device, 1, &fence);
            const VkResult submitted = vkQueueSubmit(x.Queue, 1, &submit, fence);
            if (submitted == VK_SUCCESS) {
                // Not waited for: the image is released at once (the runtime's use of it follows
                // the copy on this queue); the held image stays reserved until the copy is done
                ring->Pending[entry] = true;
                ring->HeldSlot[entry] = slot;
                done = true;
            } else {
                Log("vkQueueSubmit of the headset copy failed (%d)", static_cast<int>(submitted));
                if (submitted == VK_ERROR_DEVICE_LOST) x.DeviceLost.store(true);
            }
        }
        XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        const XrResult released = x.xrReleaseSwapchainImage(chain->Handle, &releaseInfo);
        if (set == kHudSet && done && released != XR_SUCCESS) {
            // The GPU still owns this slot until ReapCopies. Keep the previous layout.
            Log("xrReleaseSwapchainImage for %s failed (%s)", chain->Name, XrError(released));
            return false;
        }
    }
    if (!done) {   // nothing on the GPU reads it
        std::scoped_lock lock(x.HeldMutex);
        x.Sets[set].Held[slot].XrBusy = false;
    }
    if (done) {
        if (!shown->Have) Log("first %s on the headset (%u x %u)", chain->Name, held.Width, held.Height);
        shown->View = held.View;
        shown->Frame = held.Frame;
        shown->Width = held.Width, shown->Height = held.Height;
        shown->Stereo = held.Stereo;
        shown->Cinema = held.Cinema;
        shown->CinemaPicture = held.CinemaPicture;
        shown->HudLayoutPending = set == kHudSet && shown->Have &&
                                  HudLayoutChanged(shown->Menu, held.Menu);
        shown->DialoguePending = set == kHudSet && shown->Have && shown->Dialogue.Shown != held.Dialogue.Shown;
        shown->Menu = held.Menu;
        shown->Dialogue = held.Dialogue;
        shown->Words = held.Words;
        shown->HasParts = held.HasParts;
        shown->Parts[0] = held.Parts[0], shown->Parts[1] = held.Parts[1];
        shown->HasPartFields = held.HasPartFields;
        shown->PartFields[0] = held.PartFields[0], shown->PartFields[1] = held.PartFields[1];
        shown->MotionColor = VK_NULL_HANDLE, shown->MotionDepth = VK_NULL_HANDLE;   // Copies: no motion
        shown->Have = true;
    }
    return done;
}

// ---- the eyes' picture drawn straight into headset images (gfx_vulkan_openxr.h): the headset thread's part
bool DirectEnabled();

// The slots wanted by the renderer are made (or those no longer wanted destroyed). True when slots were
// destroyed: the caller's layer must not name one any more.
bool EnsureDirect(XrSession session) {
    auto& x = X();
    if (!DirectEnabled()) return false;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    XrSwapchain old[XrState::kDirectSlots] = {};
    bool destroyed = false;
    {
        std::scoped_lock lock(x.HeldMutex);
        // In use: the renderer lets go of them before it asks for others - DirectDrop, DirectWant
        if (x.DirectFailed || x.DirectInUse) return false;
        format = x.DirectWantFormat, extent = x.DirectWantExtent;
        if (x.DirectMade && x.DirectFormat == format && x.DirectExtent.width == extent.width &&
            x.DirectExtent.height == extent.height)
            return false;
        if (!x.DirectMade && (format == VK_FORMAT_UNDEFINED || extent.width == 0U || extent.height == 0U)) return false;
        for (int index = 0; index < XrState::kDirectSlots; ++index) {
            old[index] = x.Direct[index].Handle;
            destroyed = destroyed || old[index] != XR_NULL_HANDLE;
            x.Direct[index] = {};
        }
        x.DirectImages.clear();
        x.DirectMade = false;
        x.DirectLatest = -1;
    }
    for (XrSwapchain handle : old)
        if (handle != XR_NULL_HANDLE) x.xrDestroySwapchain(handle);
    if (destroyed) x.DirectGeneration.fetch_add(1U);
    if (format == VK_FORMAT_UNDEFINED || extent.width == 0U || extent.height == 0U) return destroyed;
    const auto fail = [&](const char* what, XrResult result, XrSwapchain* made, int count) {
        for (int index = 0; index < count; ++index)
            if (made[index] != XR_NULL_HANDLE) x.xrDestroySwapchain(made[index]);
        Log("direct pictures: %s (%s): the copies stay", what, XrError(result));
        std::scoped_lock lock(x.HeldMutex);
        x.DirectFailed = true;
        return destroyed;
    };
    // The renderer draws sRGB-encoded colours through a UNORM view; the compositor reads the same bits
    // as sRGB: the swapchain is of the sRGB format with views of another allowed (mutable format)
    const VkFormat swapchainFormat = SrgbOf(format);
    uint32_t count = 0;
    x.xrEnumerateSwapchainFormats(session, 0, &count, nullptr);
    std::vector<int64_t> formats(count);
    x.xrEnumerateSwapchainFormats(session, count, &count, formats.data());
    if (swapchainFormat == format ||
        std::find(formats.begin(), formats.end(), static_cast<int64_t>(swapchainFormat)) == formats.end())
        return fail("the runtime has no sRGB swapchain format of the canvas's", XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED, old, 0);
    XrSwapchain made[XrState::kDirectSlots] = {};
    std::vector<VkImage> images;
    uint32_t first[XrState::kDirectSlots] = {}, counts[XrState::kDirectSlots] = {};
    for (int index = 0; index < XrState::kDirectSlots; ++index) {
        XrSwapchainCreateInfo createInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        createInfo.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT |
                                XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT |
                                XR_SWAPCHAIN_USAGE_MUTABLE_FORMAT_BIT;
        createInfo.format = static_cast<int64_t>(swapchainFormat);
        createInfo.sampleCount = 1;
        createInfo.width = extent.width;
        createInfo.height = extent.height;
        createInfo.faceCount = 1;
        createInfo.arraySize = 1;
        createInfo.mipCount = 1;
        XrResult result = x.xrCreateSwapchain(session, &createInfo, &made[index]);
        if (result != XR_SUCCESS) return fail("xrCreateSwapchain with a mutable format failed", result, made, index);
        uint32_t imageCount = 0;
        x.xrEnumerateSwapchainImages(made[index], 0, &imageCount, nullptr);
        std::vector<XrSwapchainImageVulkan2KHR> listed(imageCount, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
        result = x.xrEnumerateSwapchainImages(made[index], imageCount, &imageCount,
                                              reinterpret_cast<XrSwapchainImageBaseHeader*>(listed.data()));
        if (result != XR_SUCCESS || imageCount == 0U)
            return fail("xrEnumerateSwapchainImages failed", result, made, index + 1);
        first[index] = static_cast<uint32_t>(images.size());
        counts[index] = imageCount;
        for (const auto& image : listed) images.push_back(image.image);
    }
    {
        std::scoped_lock lock(x.HeldMutex);
        for (int index = 0; index < XrState::kDirectSlots; ++index) {
            x.Direct[index] = {};
            x.Direct[index].Handle = made[index];
            x.Direct[index].First = first[index];
            x.Direct[index].Count = counts[index];
        }
        x.DirectImages = std::move(images);
        x.DirectFormat = format, x.DirectExtent = extent;
        x.DirectMade = true;
    }
    x.DirectGeneration.fetch_add(1U);
    Log("direct pictures: %d headset swapchains of %u x %u (format %d, drawn through views of format %d), %u images each: "
        "the eyes' picture is drawn straight into them",
        XrState::kDirectSlots, extent.width, extent.height, static_cast<int>(swapchainFormat), static_cast<int>(format),
        counts[0]);
    return destroyed;
}

// The newest picture drawn straight into a slot that the GPU has finished and that is due: its slot is
// the one the layer names from now on (nothing is copied). False: none newer than the one shown.
bool ShowDirect(HeldShown* shown, Swapchain* alias) {
    auto& x = X();
    std::scoped_lock lock(x.HeldMutex);
    if (!x.DirectMade) return false;
    uint64_t completed = 0;
    x.GetCounter(x.Device, x.Timeline, &completed);
    int chosen = -1;
    for (int index = 0; index < XrState::kDirectSlots; ++index) {
        const auto& info = x.Direct[index].Info;
        if (info.Frame == 0U || info.Value > completed || info.Frame <= shown->Frame) continue;
        if (!PictureDue(info.Value)) continue;
        if (chosen < 0 || info.Frame > x.Direct[chosen].Info.Frame) chosen = index;
    }
    if (chosen < 0) return false;
    for (auto& slot : x.Direct) slot.Shown = false;
    auto& slot = x.Direct[chosen];
    slot.Shown = true;
    const HeldImage& held = slot.Info;
    if (alias->Handle == XR_NULL_HANDLE) Log("first picture on the headset drawn straight into its image (%u x %u)", held.Width, held.Height);
    alias->Handle = slot.Handle;
    alias->Width = held.Width, alias->Height = held.Height;
    alias->Format = SrgbOf(held.Format), alias->SourceFormat = held.Format;
    shown->View = held.View;
    shown->Frame = held.Frame;
    shown->Width = held.Width, shown->Height = held.Height;
    shown->Stereo = held.Stereo;
    shown->Cinema = held.Cinema;
    shown->CinemaPicture = held.CinemaPicture;
    shown->HasParts = held.HasParts;
    shown->Parts[0] = held.Parts[0], shown->Parts[1] = held.Parts[1];
    shown->HasPartFields = held.HasPartFields;
    shown->PartFields[0] = held.PartFields[0], shown->PartFields[1] = held.PartFields[1];
    shown->MotionColor = held.MotionColor, shown->MotionDepth = held.MotionDepth;
    shown->WarpSlot = held.WarpSlot;
    shown->Have = true;
    return true;
}

// Where the lower-screen panel goes (LOCAL space); false: not shown this frame.
bool LowerScreenPanel(XrSession session, const Hand& hand, XrSpace local, int64_t displayTime, const HeldShown& lower,
                      XrPosef* pose, XrExtent2Df* size, XrQuaternionf* upright = nullptr) {
    auto& x = X();
    const auto& settings = Fast::Vr::CurrentSettings();
    if (settings.LowerScreen == Fast::Vr::LowerScreenAnchor::Off || !lower.Have) return false;
    Fast::Vr::HeadState head;
    if (!Fast::Vr::LatestHead(&head)) return false;
    // The display image keeps the console's framebuffer layout, the screen transposed: with its
    // rows reversed in the held copy, a quarter turn anticlockwise shows it upright.
    const bool portrait = lower.Height > lower.Width;
    const int turns = ((portrait ? 1 : 0) + settings.LowerScreenRotation) % 4;
    float roll[4];
    QuatAxis(0.0F, 0.0F, 1.0F, turns * 0.5F * Fast::Vr::kPi, roll);
    const float imageAspect = static_cast<float>(lower.Width) / static_cast<float>(lower.Height);
    const float visibleAspect = (turns % 2) != 0 ? 1.0F / imageAspect : imageAspect;
    const float visibleWidth = settings.LowerScreenWidth, visibleHeight = visibleWidth / visibleAspect;
    *size = (turns % 2) != 0 ? XrExtent2Df{visibleHeight, visibleWidth} : XrExtent2Df{visibleWidth, visibleHeight};
    float position[3], facing[4];
    static int tracked = -1;
    if (settings.LowerScreen == Fast::Vr::LowerScreenAnchor::Wrist) {
        if (hand.Space == XR_NULL_HANDLE) return false;
        XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
        const bool valid = x.xrLocateSpace(hand.Space, local, displayTime, &location) == XR_SUCCESS &&
            (location.locationFlags & (XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) ==
                (XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
        if (int(valid) != tracked) {
            Log(valid ? "left controller tracked: the lower screen is on its wrist"
                      : "left controller not tracked: the wrist panel is hidden (lower_screen = head shows it below the view)");
            tracked = int(valid);
        }
        if (!valid) return false;
        const float aim[4] = {location.pose.orientation.x, location.pose.orientation.y, location.pose.orientation.z,
                              location.pose.orientation.w};
        // vr.cfg wrist_left_lift: further off the wrist (+) or closer (-), along the controller's up
        const float lifted[3] = {settings.LowerScreenOffset[0], settings.LowerScreenOffset[1] + settings.WristLift[0],
                                 settings.LowerScreenOffset[2]};
        float offset[3];
        Fast::Vr::Rotate(aim, lifted, offset);
        position[0] = location.pose.position.x + offset[0];
        position[1] = location.pose.position.y + offset[1];
        position[2] = location.pose.position.z + offset[2];
        // Turned to face the eyes: +z of the panel towards the head
        float d[3] = {head.Head.Position[0] - position[0], head.Head.Position[1] - position[1],
                      head.Head.Position[2] - position[2]};
        float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (length < 1.0e-3F) d[0] = 0.0F, d[1] = 0.0F, d[2] = 1.0F, length = 1.0F;
        float yaw[4], pitch[4];
        QuatAxis(0.0F, 1.0F, 0.0F, std::atan2(d[0], d[2]), yaw);
        QuatAxis(1.0F, 0.0F, 0.0F, -std::asin(std::clamp(d[1] / length, -1.0F, 1.0F)), pitch);
        QuatMul(yaw, pitch, facing);
    } else {
        // Below the view, following the head's heading (not its pitch), tipped up towards the eyes
        const float back[3] = {0.0F, 0.0F, -1.0F};
        float forward[3];
        Fast::Vr::Rotate(head.Head.Orientation, back, forward);
        float yaw[4], tilt[4];
        QuatAxis(0.0F, 1.0F, 0.0F, std::atan2(-forward[0], -forward[2]), yaw);
        const float ahead[3] = {0.0F, -0.32F, -0.55F};
        float offset[3];
        Fast::Vr::Rotate(yaw, ahead, offset);
        for (int axis = 0; axis < 3; ++axis) position[axis] = head.Head.Position[axis] + offset[axis];
        QuatAxis(1.0F, 0.0F, 0.0F, -35.0F * Fast::Vr::kRadians, tilt);
        QuatMul(yaw, tilt, facing);
    }
    float orientation[4];
    QuatMul(facing, roll, orientation);
    pose->orientation = {orientation[0], orientation[1], orientation[2], orientation[3]};
    if (upright != nullptr) *upright = {facing[0], facing[1], facing[2], facing[3]};
    pose->position = {position[0], position[1], position[2]};
    return true;
}

// A standalone headset's CPU and GPU levels (vr.cfg cpu_level, gpu_level; XR_EXT_performance_settings),
// asked for as the session becomes ready, on each focus and when the settings change. The CPU's boost is asked for
// only while `boost` (vr_cpu_boost.h): sustained high otherwise
void ApplyPerformanceLevels(XrSession session, const char* when, bool boost) {
    auto& x = X();
    if (x.SetPerformanceLevel == nullptr) return;
    const auto level = [](int value) {
        return value <= 0 ? XR_PERF_SETTINGS_LEVEL_POWER_SAVINGS_EXT
             : value == 1 ? XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT
             : value == 2 ? XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT : XR_PERF_SETTINGS_LEVEL_BOOST_EXT;
    };
    const auto name = [](int value) {
        return value <= 0 ? "power savings" : value == 1 ? "sustained low" : value == 2 ? "sustained high" : "boost";
    };
    const auto& settings = Fast::Vr::CurrentSettings();
    const int cpuLevel = settings.CpuLevel >= 3 && !boost ? 2 : settings.CpuLevel;
    const XrResult cpu = x.SetPerformanceLevel(session, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, level(cpuLevel));
    const XrResult gpu = x.SetPerformanceLevel(session, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, level(settings.GpuLevel));
    Fast::Vr::Log("%s: CPU %s%s (%s), GPU %s (%s) asked for", when, name(cpuLevel),
                  cpuLevel != settings.CpuLevel ? ", boost when it is short of time" : "", XrError(cpu),
                  name(settings.GpuLevel), XrError(gpu));
}

void HeadsetThread() {
    auto& x = X();
    auto& s = Fast::Vr::S();
    Fast::Vr::RegisterPerformanceThread(2);
    struct Done {
        ~Done() { X().ThreadDone.store(true); }
    } done;
    XrGraphicsBindingVulkan2KHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
    binding.instance = x.VkInstanceHandle;
    binding.physicalDevice = x.Physical;
    binding.device = x.Device;
    binding.queueFamilyIndex = x.Family;
    binding.queueIndex = x.QueueIndex;
    XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO};
    sessionInfo.next = &binding;
    sessionInfo.systemId = x.System;
    XrSession session = XR_NULL_HANDLE;
    XrResult result;
    {
        std::lock_guard queueLock(x.QueueMutex);
        result = x.xrCreateSession(x.Instance, &sessionInfo, &session);
    }
    if (result != XR_SUCCESS) {
        Log("xrCreateSession failed (%s); the window carries on", XrError(result));
        return;
    }
    XrSpace local = XR_NULL_HANDLE;
    XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceInfo.poseInReferenceSpace.orientation.w = 1.0F;
    if (x.xrCreateReferenceSpace(session, &spaceInfo, &local) != XR_SUCCESS) {
        Log("xrCreateReferenceSpace failed; the window carries on");
        x.xrDestroySession(session);
        return;
    }
    // The HUD panel is fixed in front of the eyes: a quad in the VIEW space.
    XrSpace viewSpace = XR_NULL_HANDLE;
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    // The headset's floor (Majora's Mask VR's world scale): its STAGE space, a floor reference only,
    // located in LOCAL each frame (none: the boundary off, or a runtime without one)
    XrSpace stageSpace = XR_NULL_HANDLE;
    {
        XrReferenceSpaceCreateInfo stageInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        stageInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
        stageInfo.poseInReferenceSpace.orientation.w = 1.0F;
        if (x.xrCreateReferenceSpace(session, &stageInfo, &stageSpace) != XR_SUCCESS) {
            stageSpace = XR_NULL_HANDLE;
            Log("no STAGE reference space (the headset's floor): the world scale takes standing_eye_height");
        }
    }
    if (x.xrCreateReferenceSpace(session, &spaceInfo, &viewSpace) != XR_SUCCESS) {
        viewSpace = XR_NULL_HANDLE;
        Log("no VIEW reference space: the HUD panel is not shown");
    }
    Hand hand;
    if (!SetUpHand(session, &hand))
        Log("no controller actions: the lower screen cannot follow the left hand");
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = x.Family;
    CopyRing rings[kSets];
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkCommandBufferAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocateInfo.commandBufferCount = kCopyRing;
    bool resources = vkCreateCommandPool(x.Device, &poolInfo, nullptr, &pool) == VK_SUCCESS;
    allocateInfo.commandPool = pool;
    VkCommandPoolCreateInfo entryPoolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    entryPoolInfo.queueFamilyIndex = x.Family;
    for (auto& ring : rings) {
        // Each entry's own pool, reset whole; the shared one if that cannot be made
        for (int entry = 0; entry < kCopyRing; ++entry) {
            VkCommandBufferAllocateInfo entryAllocate = allocateInfo;
            entryAllocate.commandBufferCount = 1;
            if (CopyPoolsEnabled() &&
                vkCreateCommandPool(x.Device, &entryPoolInfo, nullptr, &ring.Pools[entry]) == VK_SUCCESS) {
                entryAllocate.commandPool = ring.Pools[entry];
            } else {
                ring.Pools[entry] = VK_NULL_HANDLE;
            }
            resources = resources &&
                        vkAllocateCommandBuffers(x.Device, &entryAllocate, &ring.Commands[entry]) == VK_SUCCESS;
        }
        if (!CopyCacheEnabled() || vkCreateCommandPool(x.Device, &entryPoolInfo, nullptr, &ring.CachePool) != VK_SUCCESS)
            ring.CachePool = VK_NULL_HANDLE;
        ring.CacheGeneration = x.CopyGeneration.load();
        for (auto& fence : ring.Fences)
            resources = resources && vkCreateFence(x.Device, &fenceInfo, nullptr, &fence) == VK_SUCCESS;
    }
    if (!resources) {
        Log("no command resources for the headset thread");
        if (stageSpace != XR_NULL_HANDLE) x.xrDestroySpace(stageSpace);
        x.xrDestroySpace(local);
        x.xrDestroySession(session);
        return;
    }
    Log("session created; waiting for the runtime to make it ready");
    s.SessionCreated.store(true);

    Swapchain chains[kSets];
    Swapchain dotChain;
    dotChain.Name = "wrist dot";
    Swapchain areaNameChain;
    areaNameChain.Name = "area name";
    Swapchain sideCardsChain;   // The title's version cards (Vr::SideCards)
    sideCardsChain.Name = "side cards";
    Swapchain bubbleChain;   // The dialogue's bubble (vr_dialogue.h)
    bubbleChain.Name = "dialogue bubble";
    float bubblePainted[4] = {};   // Its width and height (the top screen's pixels), its density and its opacity
    Fast::Vr::DialogueBubble dialogue;
    auto dialogueAt = std::chrono::steady_clock::now();
    uint64_t sideCardsPainted = 0;
    uint64_t areaNamePainted = 0;
    int areaNameScalePainted = 0;
    // Without the runtime's colour scale: the card's picture before its fade, and the fade painted into it last
    std::vector<uint8_t> areaNamePlain;
    int areaNameLightPainted = -1, areaNameAlphaPainted = -1;
    Swapchain aimChain;
    aimChain.Name = "aim marker";
    bool aimPainted = false;
    bool dotPainted = false;
    chains[kMainSet].Name = "picture";
    // The picture's swapchain the layers name: the copies' own, or the slot a picture was drawn straight
    // into (an alias: the slot's swapchain is not this thread's to destroy)
    Swapchain directAlias;
    Swapchain* mainChain = &chains[kMainSet];
    chains[kLowerSet].Name = "lower screen";
    chains[kHudSet].Name = "HUD";
    HeldShown shown[kSets];
    bool running = false, lost = false, exitRequested = false, focused = false;
    Fast::Vr::CpuBoostControl cpuBoost;
    std::chrono::steady_clock::time_point boostStart{};   // the first frame the boost was looked at
    std::chrono::steady_clock::time_point recentreAgainAt{};   // The headset's own recentre, below
    XrTime recentreAfterTime = 0, lastDisplayTime = 0;
    // latency: the game camera's pose to its picture's display; renderLatency: the renderer's late
    // look to its display
    int64_t period = 11111111, latency = 0, renderLatency = 0;
    unsigned shownFrames = 0, periods = 0;
    // Application SpaceWarp (Settings::SpaceWarp): its images (zero motion, far depth, PaintSpaceWarp), the
    // display's own period while the runtime reports twice it, and its guards - wake-ups that come a single
    // refresh after a frame with its layers (the runtime not making the other frame: off for the session, as in
    // TimeSplitters 2 VR), and too few pictures for every second refresh (paused for 30 s)
    Swapchain warpMotion[2], warpDepth[2];   // Each eye its own pair, as in TimeSplitters 2 VR
    warpMotion[0].Name = "SpaceWarp motion, left eye", warpMotion[1].Name = "SpaceWarp motion, right eye";
    warpDepth[0].Name = "SpaceWarp depth, left eye", warpDepth[1].Name = "SpaceWarp depth, right eye";
    bool warpPainted = false, warpChainedLast = false;
    int64_t displayPeriod = 0, lastReportedPeriod = 0;
    auto warpPausedUntil = std::chrono::steady_clock::time_point{};
    auto warpSecondStart = std::chrono::steady_clock::now();
    int lastScene = -1;
    uint32_t arrivalSeconds = 0U, playRefreshes = 0U, playFresh = 0U, panelRefreshes = 0U, playSkipped = 0U;
    uint32_t warpGuardChained = 0U, warpGuardEarly = 0U;                // The early wake-ups' guard
    uint32_t warpSecondRefreshes = 0U, warpSecondPictures = 0U, warpShortSeconds = 0U;   // The pictures' guard
    // TRIAEVUM_VR_SPACEWARP_STEPS=1: the rate steps down while it is not kept (otherwise the asked rate is held)
    static const bool warpStepsDown = [] {
        const char* v = std::getenv("TRIAEVUM_VR_SPACEWARP_STEPS");
        return v != nullptr && std::string_view(v) == "1";
    }();
    uint32_t warpChained = 0U, warpTwice = 0U, warpEarly = 0U, warpShort = 0U, warpPauses = 0U;   // The 10-second line
    uint32_t warpDoubled = 0U;   // Wake-ups with the period reported doubled, for that line
    // Its refresh rate now (warpHzNow): the one asked for at the start (vr.cfg spacewarp: the most), a step down
    // to the headset's next rate when a picture for every second refresh is not kept - 120, 90, 80, 72 (36 a
    // second, which the Quest 3 keeps in heavy areas where 60 and 45 are not kept) - paused only at the
    // lowest; a step back up when the GPU's time on a picture fits the faster rate again, tried after warpUpWait
    // (twice as long, at most four minutes, after an up that had to be taken back within a minute).
    // warpRates: the headset's rates it may use, fastest first. warpRateReads: frames left to read the display's
    // own rate each frame after a change (SpaceWarp counts refreshes in it).
    float warpHzNow = 0.0F;
    std::vector<float> warpRates;
    auto warpRateChangedAt = std::chrono::steady_clock::now();
    auto warpUpWait = std::chrono::seconds(5);   // Short, so that the faster rate is tried again soon after a load
    bool warpSteppedUp = false;
    uint32_t warpRateReads = 0U, warpSteps = 0U;
    auto stopAt = std::chrono::steady_clock::time_point::max();
    bool menuPlaced = false, placedForMenu = false;
    float panelAlpha = 0.0F;   // The menu panel's fade (0 gone .. 1 shown)
    XrPosef menuPose{{0.0F, 0.0F, 0.0F, 1.0F}, {0.0F, 0.0F, -1.8F}};
    // The cinema screen: placed when a cinema picture first shows (and on a recentre), kept there
    bool screenPlaced = false;
    XrPosef screenPose{{0.0F, 0.0F, 0.0F, 1.0F}, {0.0F, 0.0F, -3.0F}};
    // Majora's Mask VR's theatre pose: level, at the head's height, `distance` ahead of its heading
    const auto theaterPose = [](const XrPosef& head, float distance) {
        const auto& q = head.orientation;
        const float forwardX = -2.0F * (q.x * q.z + q.w * q.y);
        const float forwardZ = -(1.0F - 2.0F * (q.x * q.x + q.y * q.y));
        const float yaw = std::atan2(-forwardX, -forwardZ);
        XrPosef pose;
        pose.orientation = {0.0F, std::sin(yaw * 0.5F), 0.0F, std::cos(yaw * 0.5F)};
        pose.position = {head.position.x - distance * std::sin(yaw), head.position.y,
                         head.position.z - distance * std::cos(yaw)};
        return pose;
    };
    uint64_t screenRecentre = 0;
    // The head it was placed from, and the distance it was placed at: a change of cinema_distance moves it
    // there at once, the same way ahead.
    XrPosef screenHead{{0.0F, 0.0F, 0.0F, 1.0F}, {0.0F, 0.0F, 0.0F}};
    float screenDistance = 0.0F;
    // The preparation screen's theatre (SetPreparationCover): where the cinema screen is, once it is placed;
    // before that its own place, chosen the same way (level, cinema_distance ahead of where the head looks) and
    // placed again by a recentre
    bool prepPlaced = false;
    uint64_t prepRecentre = 0;
    XrPosef prepPose{{0.0F, 0.0F, 0.0F, 1.0F}, {0.0F, 0.0F, -3.0F}};

    while (!lost) {
        if (x.DeviceLost.load()) {
            // Nothing more can be drawn or copied; the runtime's frame calls would only wait.
            if (x.Markers != nullptr) {
                Log("the GPU device was lost; headset copies (recorded / started on the GPU / finished): picture %u/%u/%u, "
                    "lower screen %u/%u/%u, HUD %u/%u/%u",
                    x.CopiesRecorded[kMainSet], x.Markers[0], x.Markers[1], x.CopiesRecorded[kLowerSet], x.Markers[2],
                    x.Markers[3], x.CopiesRecorded[kHudSet], x.Markers[4], x.Markers[5]);
            }
            Log("the GPU device was lost: the headset session ends");
            break;
        }
        if (x.Stop.load() && !exitRequested) {
            exitRequested = true;
            stopAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
            if (running) x.xrRequestExitSession(session);
        }
        if (exitRequested && (!running || std::chrono::steady_clock::now() > stopAt)) break;
        // The settings window's VR tab changed the CPU or GPU level: asked for now
        if (running && s.PerfLevelsChanged.exchange(false)) ApplyPerformanceLevels(session, "settings", cpuBoost.On());
        // The CPU's boost, where the settings allow it: on while a thread is short of time, in any area
        if (running && x.SetPerformanceLevel != nullptr && Fast::Vr::CurrentSettings().CpuLevel >= 3) {
            using State = Fast::Vr::CpuBoostControl::State;
            const auto boostNow = std::chrono::steady_clock::now();
            if (boostStart == std::chrono::steady_clock::time_point{}) boostStart = boostNow;
            const double seconds = std::chrono::duration<double>(boostNow - boostStart).count();
            const int64_t nowNs = boostNow.time_since_epoch().count();
            const float game = Fast::Vr::gGameLoad.Now(nowNs), render = Fast::Vr::gRenderLoad.Now(nowNs);
            const State state = seconds < 15.0 ? State::Starting
                                : Fast::Vr::gGameHeld.load(std::memory_order_relaxed) ? State::Held
                                : nowNs - Fast::Vr::gSceneChangeNs.load() < 5000000000LL ? State::Arriving : State::Play;
            const bool was = cpuBoost.On();
            const float rate = static_cast<float>(Fast::Vr::DynamicResolutionRateHz());
            const float gpu = Fast::Vr::gGpuBusyMs.load() * rate / 1000.0F;
            const float work = std::max(Fast::Vr::gGameLoad.WorkNow(nowNs), Fast::Vr::gRenderLoad.WorkNow(nowNs)) * rate;
            const bool on = cpuBoost.Update(seconds, state, std::max(game, render), work, gpu);
            if (on != was) {
                const XrResult asked = x.SetPerformanceLevel(
                    session, XR_PERF_SETTINGS_DOMAIN_CPU_EXT,
                    on ? XR_PERF_SETTINGS_LEVEL_BOOST_EXT : XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT);
                char after[32] = "";
                if (!on) std::snprintf(after, sizeof(after), " after %.1f s", cpuBoost.OnFor());
                Log("CPU boost %s%s (%s): the game thread %.0f%% busy, the render thread %.0f%%, the GPU %.0f%%, a picture's work "
                    "%.0f%% of its time; %.1f s of it saved up", on ? "asked for" : "let go", after, XrError(asked),
                    game * 100.0F, render * 100.0F, gpu * 100.0F, work * 100.0F, cpuBoost.Credit());
            }
        }
#if defined(__ANDROID__)
        // The game's, render and headset threads for the runtime's scheduler, as they register
        static uint32_t toldThreads = ~0U;
        if (
            running && x.SetAndroidThread != nullptr &&
            toldThreads != Fast::Vr::gPerformanceThreadsChanged.load()) {
            toldThreads = Fast::Vr::gPerformanceThreadsChanged.load();
            constexpr XrAndroidThreadTypeKHR kTypes[3] = {XR_ANDROID_THREAD_TYPE_APPLICATION_MAIN_KHR,
                                                          XR_ANDROID_THREAD_TYPE_RENDERER_MAIN_KHR,
                                                          XR_ANDROID_THREAD_TYPE_RENDERER_WORKER_KHR};
            constexpr const char* kNames[3] = {"game", "render", "headset"};
            // The headset thread waits for, begins and ends the runtime's frames. Meta's runtime refuses it as a
            // renderer worker (XR_ERROR_ANDROID_THREAD_SETTINGS_FAILURE_KHR), which leaves it at the default
            // priority: it is then marked as a renderer main thread, the type of the thread that submits frames.
            // TRIAEVUM_VR_HEADSET_THREAD_MAIN=0: no second try.
            static const bool headsetAsMain = [] {
                const char* value = std::getenv("TRIAEVUM_VR_HEADSET_THREAD_MAIN");
                return value == nullptr || std::string_view(value) != "0";
            }();
            for (int kind = 0; kind < 3; ++kind)
                if (const int32_t tid = Fast::Vr::gPerformanceThreads[kind].load(); tid != 0) {
                    const XrResult marked = x.SetAndroidThread(session, kTypes[kind], static_cast<uint32_t>(tid));
                    Log("the %s thread (%d) marked for the headset's scheduler: %s", kNames[kind], tid, XrError(marked));
                    if (kind == 2 && headsetAsMain && marked != XR_SUCCESS)
                        Log("the headset thread (%d) marked as a renderer main thread instead: %s", tid,
                            XrError(x.SetAndroidThread(session, XR_ANDROID_THREAD_TYPE_RENDERER_MAIN_KHR,
                                                       static_cast<uint32_t>(tid))));
                }
        }
#endif
        for (;;) {
            XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
            if (x.xrPollEvent(x.Instance, &event) != XR_SUCCESS) break;
            if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
                Log("the OpenXR runtime is going away; the window carries on");
                lost = true;
                s.RuntimeEnded.store(true);
            } else if (event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
                // The headset's own recentre (the Meta button held) moves its LOCAL space: every pose from then on is in
                // the new one, so the game's centre, taken in the old one, is taken again (Majora's Mask VR recentres on
                // it too); otherwise the head is measured from a stale centre and the view can end up at the floor.
                // Its event comes before the change: poses keep the old space until changeTime, so the game recentres
                // only on the first frame displayed after it, and once more a second later. Recentring at once would
                // catch the head in the old space on the Quest.
                const auto& change = *reinterpret_cast<const XrEventDataReferenceSpaceChangePending*>(&event);
                if (change.referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL) {
                    Log("the headset recentres its space (in %.2f s): the game recentres with it",
                        change.changeTime > 0 && lastDisplayTime > 0
                            ? static_cast<double>(change.changeTime - lastDisplayTime) / 1.0e9 : 0.0);
                    recentreAfterTime = change.changeTime > 0 ? change.changeTime : 0;
                    recentreAgainAt = std::chrono::steady_clock::now() +
                                      std::chrono::milliseconds(change.changeTime > 0 ? 3000 : 1000);
                }
            } else if (event.type == XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB) {
                // Application SpaceWarp's steps, or the system's own: the display's period read again, each
                // frame for a while - SpaceWarp counts refreshes in it
                const auto& changed = *reinterpret_cast<const XrEventDataDisplayRefreshRateChangedFB*>(&event);
                Log("the headset's refresh rate changed: %.0f Hz to %.0f Hz", changed.fromDisplayRefreshRate,
                    changed.toDisplayRefreshRate);
                displayPeriod = 0;
                warpRateReads = 180U;
            } else if (event.type == XR_TYPE_EVENT_DATA_PERF_SETTINGS_EXT) {
                // The headset's notice that a domain's clocks or heat crossed a level (XR_EXT_performance_settings):
                // logged, and kept for the resolution test's lines
                const auto& notice = *reinterpret_cast<const XrEventDataPerfSettingsEXT*>(&event);
                const auto level = [](XrPerfSettingsNotificationLevelEXT value) {
                    return value == XR_PERF_SETTINGS_NOTIF_LEVEL_NORMAL_EXT    ? "normal"
                           : value == XR_PERF_SETTINGS_NOTIF_LEVEL_WARNING_EXT ? "warning"
                                                                              : "impaired";
                };
                const int sub = static_cast<int>(notice.subDomain);
                Log("the headset's performance notice: %s %s from %s to %s",
                    notice.domain == XR_PERF_SETTINGS_DOMAIN_CPU_EXT ? "CPU" : "GPU",
                    sub == 1 ? "compositing" : sub == 2 ? "rendering" : "thermal", level(notice.fromLevel),
                    level(notice.toLevel));
                Fast::Vr::NoteXrPerfNotice(static_cast<int>(notice.domain), sub, static_cast<int>(notice.toLevel));
            } else if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                const auto& changed = *reinterpret_cast<const XrEventDataSessionStateChanged*>(&event);
                const bool wasFocused = focused;
                focused = changed.state == XR_SESSION_STATE_FOCUSED;
                s.Focused.store(focused);
                // Majora's Mask VR (Quest): the runtime may defer a READY-state request until the app
                // owns the foreground, so the refresh rate and the sustained CPU/GPU levels are asked
                // for again on each focus transition (never per frame)
                const auto standalone = [&](const char* when) { ApplyPerformanceLevels(session, when, cpuBoost.On()); };
                // The refresh rate to ask for: Application SpaceWarp's while it is on - the game draws half of it -
                // else the frame cap; 0 leaves the headset's own
                const auto refreshAsked = [&] {
                    return x.SpaceWarpExtension ? (warpHzNow > 0.0F ? static_cast<uint32_t>(std::lround(warpHzNow))
                                                                    : s.Config.SpaceWarpHz)
                                                : s.Config.FrameRateCap;
                };
                if (focused && !wasFocused && running) {
                    standalone("focused");
#if defined(__ANDROID__)
                    if (x.RefreshRateExtension && refreshAsked() != 0U) {
                        uint32_t rateCount = 0;
                        x.EnumerateDisplayRefreshRates(session, 0, &rateCount, nullptr);
                        std::vector<float> rates(rateCount);
                        float chosen = 0.0F;
                        if (rateCount != 0U &&
                            x.EnumerateDisplayRefreshRates(session, rateCount, &rateCount, rates.data()) == XR_SUCCESS)
                            for (const float rate : rates)
                                if (rate <= static_cast<float>(refreshAsked()) + 0.5F && rate > chosen)
                                    chosen = rate;
                        if (chosen > 0.0F)
                            Log("focused: %.0f Hz asked for again: %s", chosen,
                                XrError(x.RequestDisplayRefreshRate(session, chosen)));
                    }
#endif
                }
                if (changed.state == XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo beginInfo{XR_TYPE_SESSION_BEGIN_INFO};
                    beginInfo.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    {
                        std::lock_guard queueLock(x.QueueMutex);
                        result = x.xrBeginSession(session, &beginInfo);
                    }
                    running = result == XR_SUCCESS;
                    s.Running.store(running);
                    if (running) standalone("session ready");
                    // The headset at the frame cap (or the nearest rate below it), where it can be asked - at
                    // Application SpaceWarp's own rate while it is on
                    const uint32_t cap = refreshAsked();
                    if (running && x.RefreshRateExtension && cap != 0U) {
                        uint32_t rateCount = 0;
                        x.EnumerateDisplayRefreshRates(session, 0, &rateCount, nullptr);
                        std::vector<float> rates(rateCount);
                        if (rateCount != 0U &&
                            x.EnumerateDisplayRefreshRates(session, rateCount, &rateCount, rates.data()) == XR_SUCCESS) {
                            std::string list;
                            float chosen = 0.0F;
                            for (const float rate : rates) {
                                list += (list.empty() ? "" : ", ") + std::to_string(static_cast<int>(std::lround(rate)));
                                if (rate <= static_cast<float>(cap) + 0.5F && rate > chosen) chosen = rate;
                            }
                            if (chosen > 0.0F) {
                                const XrResult requested = x.RequestDisplayRefreshRate(session, chosen);
                                Log("headset refresh rates %s Hz: asked for %.0f Hz (%s %u): %s", list.c_str(), chosen,
                                    x.SpaceWarpExtension ? "Application SpaceWarp's rate" : "frame cap", cap,
                                    XrError(requested));
                                // Application SpaceWarp: the rates it may step down to, 72 Hz the least
                                if (x.SpaceWarpExtension && requested == XR_SUCCESS && warpHzNow <= 0.0F) {
                                    warpRates.clear();
                                    for (const float rate : rates)
                                        if (rate >= 71.5F && rate <= chosen + 0.5F) warpRates.push_back(rate);
                                    std::sort(warpRates.begin(), warpRates.end(), std::greater<float>());
                                    warpHzNow = chosen;
                                    warpRateChangedAt = std::chrono::steady_clock::now();
                                    s.SpaceWarpRateHz.store(static_cast<uint32_t>(std::lround(chosen)));
                                    std::string steps;
                                    for (size_t i = 1; i < warpRates.size(); ++i)
                                        steps += (steps.empty() ? "" : ", ") + std::to_string(std::lround(warpRates[i]));
                                    Log("Application SpaceWarp: %.0f Hz; %s", chosen,
                                        steps.empty() ? "no lower rate to step down to (paused while it is not kept)"
                                                      : ("down to " + steps + " Hz in turn while a picture for every second "
                                                         "refresh is not kept").c_str());
                                }
                            } else {
                                Log("headset refresh rates %s Hz: none at or below the frame cap %u", list.c_str(), cap);
                            }
                        }
                    }
                    Log(running ? "session running: the game is on the headset" : "xrBeginSession failed (%s)",
                        XrError(result));
                    // The renderer takes the slots for pictures drawn straight into headset images again:
                    // it left them when the session stopped
                    if (running) x.DirectGeneration.fetch_add(1U);
                } else if (changed.state == XR_SESSION_STATE_STOPPING) {
                    {
                        std::lock_guard queueLock(x.QueueMutex);
                        x.xrEndSession(session);
                    }
                    running = false;
                    s.Running.store(false);
                    Log("session stopped by the runtime");
                } else if (changed.state == XR_SESSION_STATE_EXITING ||
                           changed.state == XR_SESSION_STATE_LOSS_PENDING) {
                    Log("session %s; the window carries on",
                        changed.state == XR_SESSION_STATE_EXITING ? "exiting" : "lost");
                    lost = true;
                    s.RuntimeEnded.store(true);
                }
            }
        }
        if (lost) break;
        // The headset's own recentre: the second, safety one - or the only one when it gave no time
        if (recentreAgainAt != std::chrono::steady_clock::time_point{} && std::chrono::steady_clock::now() >= recentreAgainAt) {
            recentreAgainAt = {};
            Fast::Vr::RequestRecenter();
        }
        if (!running) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        XrFrameState frame{XR_TYPE_FRAME_STATE};
        XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
        result = x.xrWaitFrame(session, &waitInfo, &frame);
        if (result != XR_SUCCESS) {
            Log("xrWaitFrame failed (%s); the window carries on", XrError(result));
            break;
        }
        const XrTime previousDisplayTime = lastDisplayTime;   // Application SpaceWarp's refresh count, below
        lastDisplayTime = frame.predictedDisplayTime;
        // The headset's floor in LOCAL, for the world scale's measurement at a recentre
        if (stageSpace != XR_NULL_HANDLE && frame.predictedDisplayTime > 0) {
            XrSpaceLocation floor{XR_TYPE_SPACE_LOCATION};
            const bool located = x.xrLocateSpace(stageSpace, local, frame.predictedDisplayTime, &floor) == XR_SUCCESS &&
                                 (floor.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
            if (located) s.StageFloorY.store(floor.pose.position.y);
            // The eye's height above that floor, every headset frame: a head cannot move a tenth of a
            // metre in one, so a jump of it is the headset changing its mind about its floor or its
            // space (on the Quest a session started seated may report a standing height and, a few seconds
            // after the Meta button's recentre, the seated one: the hands and the world too large until then).
            // The world scale's fitted height follows the jump then and there, instead of keeping the
            // wrong one until the next recentre.
            if (located) {
                static float lastAbove = 0.0F, lastFloor = 0.0F;
                static bool lastValid = false;
                XrSpaceLocation eyes{XR_TYPE_SPACE_LOCATION};
                const bool seen = x.xrLocateSpace(viewSpace, local, frame.predictedDisplayTime, &eyes) == XR_SUCCESS &&
                                  (eyes.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
                const float above = seen ? eyes.pose.position.y - floor.pose.position.y : 0.0F;
                if (seen && lastValid && std::fabs(above - lastAbove) > 0.1F) {
                    const float fitted = s.FloorEye.load();
                    const float now = fitted + (above - lastAbove);
                    if (fitted > 0.0F && now >= 0.4F && now <= 2.5F && !Vr::CurrentSettings().FitHeight)
                        s.FloorEye.store(now);
                    Log("the headset's floor moved under you: your eyes %.2f m above it, were %.2f (the floor %.2f m below "
                        "the space's centre, was %.2f); the world scale's height %.2f m, was %.2f",
                        above, lastAbove, -floor.pose.position.y, -lastFloor, s.FloorEye.load(), fitted);
                }
                if (seen) lastAbove = above, lastFloor = floor.pose.position.y;
                lastValid = seen;
            }
            if (located != s.StageFloorValid.load()) {
                s.StageFloorValid.store(located);
                Log(located ? "the headset's floor: %.2f m below where the session began"
                            : "the headset's floor lost (%.2f): the world scale keeps its last measure",
                    -floor.pose.position.y);
            }
        }
        // The headset's own recentre: the game's, once this frame's poses are in the new space -
        // 50 ms past its change time
        if (recentreAfterTime > 0 && frame.predictedDisplayTime >= recentreAfterTime + 50000000) {
            recentreAfterTime = 0;
            Log("the headset's recentre has happened: the game recentres");
            Fast::Vr::RequestRecenter();
        }
        // Application SpaceWarp in use this frame: asked for, not given up and not paused - the
        // render thread then draws a picture every second refresh (HeadsetFramesPerPicture)
        const auto wakeTime = std::chrono::steady_clock::now();
        const bool warpUsable = x.SpaceWarpExtension && !x.SpaceWarpDead.load() && wakeTime >= warpPausedUntil &&
                                Fast::Vr::CurrentSettings().HeadsetRate;
        // Application SpaceWarp: while frames carry its layers the runtime wakes the game every second refresh
        // and reports twice the display's period. The display keeps its own rate: the period here stays the
        // display's (xrGetDisplayRefreshRateFB, read again when the reported one changes) and a wake-up counts
        // the refreshes since the last one (refreshesThisWake, 1 or 2), so every count here and in the pacing
        // stays in refreshes. Counted from the predicted display times, not the reported period: on the Quest
        // the period may come doubled while most wake-ups are a single refresh apart, and the render thread,
        // told two refreshes each time, would draw a picture for every one of them.
        uint32_t refreshesThisWake = 1U;
        int64_t reportedPeriod = frame.predictedDisplayPeriod;
        if (x.SpaceWarpExtension && x.GetDisplayRefreshRate != nullptr && reportedPeriod > 0) {
            if (displayPeriod == 0 || warpRateReads > 0U ||
                std::llabs(static_cast<long long>(reportedPeriod - lastReportedPeriod)) > 100000LL) {
                if (warpRateReads > 0U) --warpRateReads;
                float hz = 0.0F;
                if (x.GetDisplayRefreshRate(session, &hz) == XR_SUCCESS && hz >= 30.0F && hz <= 240.0F)
                    displayPeriod = std::llround(1e9 / static_cast<double>(hz));
                lastReportedPeriod = reportedPeriod;
            }
            const bool doubled =
                displayPeriod > 0 && reportedPeriod > displayPeriod * 3 / 2 && reportedPeriod < displayPeriod * 5 / 2;
            if (doubled) {
                refreshesThisWake = 2U;
                reportedPeriod = displayPeriod;
                ++warpDoubled;
            }
            if (displayPeriod > 0 && (doubled || warpUsable) && previousDisplayTime > 0 &&
                frame.predictedDisplayTime > previousDisplayTime) {
                const int64_t apart = (frame.predictedDisplayTime - previousDisplayTime + displayPeriod / 2) / displayPeriod;
                refreshesThisWake = static_cast<uint32_t>(std::clamp<int64_t>(apart, 1, 2));
            }
        }
        // The Quest's runtime reports a period that jitters by nanoseconds each frame: a change is
        // more than 0.1 ms
        if (reportedPeriod > 0 && reportedPeriod != period &&
            std::llabs(static_cast<long long>(reportedPeriod - period)) <= 100000LL)
            period = reportedPeriod;
        if (reportedPeriod > 0 && reportedPeriod != period) {
            if (reportedPeriod > period * 3 / 2)
                Log("the headset runtime halved the game's frame rate (its pictures came too late): lower "
                    "resolution_scale in vr.cfg or the streaming quality if this repeats");
            period = reportedPeriod;
            Log("headset display period %.3f ms (%.1f Hz)", period / 1e6, 1e9 / static_cast<double>(period));
            s.DisplayRateHz.store(static_cast<uint32_t>(std::lround(1e9 / static_cast<double>(period))));
        }
        if (s.SpaceWarpPacing.exchange(warpUsable) != warpUsable)
            Log(warpUsable ? "Application SpaceWarp: on - a picture every second refresh, the runtime makes the others"
                           : "Application SpaceWarp: not in use - the pictures paced as without it");
        s.CurrentDisplayTime.store(frame.predictedDisplayTime);
        {
            std::scoped_lock tickLock(s.FrameTickMutex);
            s.FrameTicks += refreshesThisWake;
            s.FrameTickAt = std::chrono::steady_clock::now();
        }
        s.FrameTick.notify_all();
        // The game draws its next frame with this pose: as far ahead as frames take from the
        // camera to the headset (measured; two periods until measured).
        const int64_t ahead = std::clamp<int64_t>(latency > 0 ? latency : 2 * period, 0, 10 * period);
        // The renderer's late look: as far ahead as a picture takes from its drawing to the headset
        const int64_t renderAhead = std::clamp<int64_t>(renderLatency > 0 ? renderLatency : 2 * period, 0, 10 * period);
        for (int which = 0; which < 2; ++which) {
            XrViewLocateInfo locateInfo{XR_TYPE_VIEW_LOCATE_INFO};
            locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            locateInfo.displayTime = frame.predictedDisplayTime + (which == 0 ? ahead : renderAhead);
            locateInfo.space = local;
            XrViewState viewState{XR_TYPE_VIEW_STATE};
            XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            uint32_t viewCount = 0;
            if (x.xrLocateViews(session, &locateInfo, &viewState, 2, &viewCount, views) == XR_SUCCESS &&
                viewCount == 2 && (viewState.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) != 0)
                PublishHead(views, viewState.viewStateFlags, locateInfo.displayTime, which == 1);
        }
        if (hand.Set != XR_NULL_HANDLE && focused) {
            XrActiveActionSet active{hand.Set, XR_NULL_PATH};
            XrActionsSyncInfo syncInfo{XR_TYPE_ACTIONS_SYNC_INFO};
            syncInfo.countActiveActionSets = 1;
            syncInfo.activeActionSets = &active;
            const bool synced = x.xrSyncActions(session, &syncInfo) == XR_SUCCESS;
            Fast::Vr::PublishControllers(synced && hand.Controls ? ReadControls(session, hand) : Fast::Vr::ControllerState{},
                                         synced && hand.Controls);
            // The hands where they are at this frame's display (with their velocities), and the
            // vibration asked for since the last frame
            XrSpaceLocation headAt{XR_TYPE_SPACE_LOCATION};
            const bool headLocated =
                synced && viewSpace != XR_NULL_HANDLE &&
                x.xrLocateSpace(viewSpace, local, frame.predictedDisplayTime, &headAt) == XR_SUCCESS &&
                (headAt.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
            for (int side = 0; synced && side < 2; ++side) {
                if (hand.GripSpaces[side] == XR_NULL_HANDLE) continue;
                XrSpaceVelocity velocity{XR_TYPE_SPACE_VELOCITY};
                XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
                location.next = &velocity;
                Fast::Vr::HandSample sample;
                constexpr XrSpaceLocationFlags valid =
                    XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
                if (x.xrLocateSpace(hand.GripSpaces[side], local, frame.predictedDisplayTime, &location) == XR_SUCCESS &&
                    (location.locationFlags & valid) == valid) {
                    const auto& pose = location.pose;
                    sample.Grip.Orientation[0] = pose.orientation.x, sample.Grip.Orientation[1] = pose.orientation.y;
                    sample.Grip.Orientation[2] = pose.orientation.z, sample.Grip.Orientation[3] = pose.orientation.w;
                    sample.Grip.Position[0] = pose.position.x, sample.Grip.Position[1] = pose.position.y;
                    sample.Grip.Position[2] = pose.position.z;
                    sample.Valid = true;
                    sample.VelocityValid = (velocity.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT) != 0;
                    sample.Velocity[0] = velocity.linearVelocity.x, sample.Velocity[1] = velocity.linearVelocity.y;
                    sample.Velocity[2] = velocity.linearVelocity.z;
                    sample.AngularVelocity[0] = velocity.angularVelocity.x;
                    sample.AngularVelocity[1] = velocity.angularVelocity.y;
                    sample.AngularVelocity[2] = velocity.angularVelocity.z;
                }
                // Its pointing ray (the aim pose): the left's is the wrist panel's space
                const XrSpace aimSpace = side == 0 ? hand.Space : hand.RightAimSpace;
                XrSpaceLocation aimLocation{XR_TYPE_SPACE_LOCATION};
                if (sample.Valid && aimSpace != XR_NULL_HANDLE &&
                    x.xrLocateSpace(aimSpace, local, frame.predictedDisplayTime, &aimLocation) == XR_SUCCESS &&
                    (aimLocation.locationFlags & valid) == valid) {
                    const auto& pose = aimLocation.pose;
                    sample.Aim.Orientation[0] = pose.orientation.x, sample.Aim.Orientation[1] = pose.orientation.y;
                    sample.Aim.Orientation[2] = pose.orientation.z, sample.Aim.Orientation[3] = pose.orientation.w;
                    sample.Aim.Position[0] = pose.position.x, sample.Aim.Position[1] = pose.position.y;
                    sample.Aim.Position[2] = pose.position.z;
                    sample.AimValid = true;
                }
                if (headLocated) {
                    sample.Head[0] = headAt.pose.position.x, sample.Head[1] = headAt.pose.position.y;
                    sample.Head[2] = headAt.pose.position.z;
                    sample.HeadValid = true;
                }
                sample.Time = static_cast<double>(frame.predictedDisplayTime) * 1e-9;
                Fast::Vr::PublishHand(side, sample);
                // The grip again for the renderer's late look (late hands): predicted as far ahead as the head's
                // for it, when a picture drawn now shows.
                // Steadiness (vr.cfg hand_smoothing, ms): the look ahead shortened - none from 24 ms - and the
                // grip smoothed as Majora's Mask VR smooths a held item (ItemPoseSmoother: its time constant
                // shorter the faster the hand moves, never more than a little behind, a jump taken whole).
                // Predicted 20 to 80 ms past the display, a controller's tracking noise grows with the look ahead
                // and the hands shake.
                const float steadiness = std::clamp(Fast::Vr::CurrentSettings().HandSmoothing, 0.0F, 40.0F);
                const auto lookAhead = static_cast<int64_t>(
                    static_cast<double>(renderAhead) * std::max(0.0, 1.0 - static_cast<double>(steadiness) / 24.0));
                XrSpaceLocation late{XR_TYPE_SPACE_LOCATION};
                Fast::Vr::Pose lateGrip;
                const bool lateValid =
                    sample.Valid &&
                    x.xrLocateSpace(hand.GripSpaces[side], local, frame.predictedDisplayTime + lookAhead, &late) == XR_SUCCESS &&
                    (late.locationFlags & valid) == valid;
                if (lateValid) {
                    lateGrip.Orientation[0] = late.pose.orientation.x, lateGrip.Orientation[1] = late.pose.orientation.y;
                    lateGrip.Orientation[2] = late.pose.orientation.z, lateGrip.Orientation[3] = late.pose.orientation.w;
                    lateGrip.Position[0] = late.pose.position.x, lateGrip.Position[1] = late.pose.position.y;
                    lateGrip.Position[2] = late.pose.position.z;
                }
                static Fast::Vr::Pose steadyGrip[2];
                static int64_t steadyTime[2] = {0, 0};
                static bool steadyHave[2] = {false, false};
                if (lateValid && steadiness > 0.0F) {
                    const double dt = steadyHave[side] ? static_cast<double>(frame.predictedDisplayTime - steadyTime[side]) * 1e-9 : -1.0;
                    auto& steady = steadyGrip[side];
                    float gap[3], gapLength = 0.0F;
                    for (int axis = 0; axis < 3; ++axis) {
                        gap[axis] = lateGrip.Position[axis] - steady.Position[axis];
                        gapLength += gap[axis] * gap[axis];
                    }
                    gapLength = std::sqrt(gapLength);
                    if (!steadyHave[side] || !(dt > 0.0) || dt > 0.1 || gapLength > 0.25F) {
                        steady = lateGrip;   // The first, after a gap or a jump: taken whole
                    } else {
                        const auto length = [](const float* v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); };
                        const float speed = sample.VelocityValid ? length(sample.Velocity) : 0.0F;
                        const float turning = sample.VelocityValid ? length(sample.AngularVelocity) : 0.0F;
                        const double tau = static_cast<double>(steadiness) * 0.001 /
                            (1.0 + 8.0 * std::max(0.0F, speed - 0.3F) + 0.5 * std::max(0.0F, turning - 2.0F));
                        const auto alpha = static_cast<float>(1.0 - std::exp(-dt / tau));
                        // Never further behind than 1.5 cm and 4 degrees at 12 ms - more the steadier
                        const float most = 0.015F * steadiness / 12.0F, mostAngle = 0.07F * steadiness / 12.0F;
                        const float behind = gapLength * (1.0F - alpha);
                        const float keep = behind > most ? most / behind : 1.0F;
                        for (int axis = 0; axis < 3; ++axis)
                            steady.Position[axis] = lateGrip.Position[axis] - gap[axis] * (1.0F - alpha) * keep;
                        // The turn: towards the grip by alpha, then within mostAngle of it - a normalised blend
                        const float* q = lateGrip.Orientation;
                        float* p = steady.Orientation;
                        float dot = p[0] * q[0] + p[1] * q[1] + p[2] * q[2] + p[3] * q[3];
                        const float sign = dot < 0.0F ? -1.0F : 1.0F;
                        dot = std::min(1.0F, std::fabs(dot));
                        const float angle = 2.0F * std::acos(dot);   // Between the two
                        float share = alpha;                         // Of the way to the grip
                        if (angle * (1.0F - share) > mostAngle) share = 1.0F - mostAngle / angle;
                        float blended[4], size = 0.0F;
                        for (int axis = 0; axis < 4; ++axis) {
                            blended[axis] = p[axis] * sign * (1.0F - share) + q[axis] * share;
                            size += blended[axis] * blended[axis];
                        }
                        size = std::sqrt(size);
                        if (size > 1.0e-6F)
                            for (int axis = 0; axis < 4; ++axis) p[axis] = blended[axis] / size;
                        else
                            for (int axis = 0; axis < 4; ++axis) p[axis] = q[axis];
                    }
                    steadyHave[side] = true;
                    steadyTime[side] = frame.predictedDisplayTime;
                    lateGrip = steady;
                } else {
                    steadyHave[side] = false;
                }
                auto& state = Fast::Vr::S();
                std::scoped_lock lateLock(state.HandMutex);
                state.RenderHand[side] = lateGrip;
                state.RenderHandValid[side] = lateValid;
            }
            float pulses[2][2] = {};
            {
                auto& state = Fast::Vr::S();
                std::scoped_lock hapticLock(state.HapticMutex);
                for (int side = 0; side < 2; ++side) {
                    pulses[side][0] = state.HapticStrength[side], pulses[side][1] = state.HapticSeconds[side];
                    state.HapticStrength[side] = state.HapticSeconds[side] = 0.0F;
                }
            }
            for (int side = 0; synced && hand.Haptic != XR_NULL_HANDLE && side < 2; ++side) {
                if (!(pulses[side][0] > 0.0F)) continue;
                XrHapticActionInfo info{XR_TYPE_HAPTIC_ACTION_INFO};
                info.action = hand.Haptic;
                info.subactionPath = side == 0 ? hand.Left : hand.Right;
                XrHapticVibration vibration{XR_TYPE_HAPTIC_VIBRATION};
                vibration.duration = static_cast<XrDuration>(pulses[side][1] * 1e9);
                vibration.frequency = XR_FREQUENCY_UNSPECIFIED;
                vibration.amplitude = std::clamp(pulses[side][0], 0.0F, 1.0F);
                x.xrApplyHapticFeedback(session, &info, reinterpret_cast<const XrHapticBaseHeader*>(&vibration));
            }
        } else {
            Fast::Vr::PublishControllers({}, false);
        }
        XrFrameBeginInfo beginInfo{XR_TYPE_FRAME_BEGIN_INFO};
        // From here to xrEndFrame the runtime and the copies use the queue
        std::unique_lock queueLock(x.QueueMutex);
        result = x.xrBeginFrame(session, &beginInfo);
        if (result != XR_SUCCESS && result != XR_FRAME_DISCARDED) {
            Log("xrBeginFrame failed (%s)", XrError(result));
            break;
        }
        XrCompositionLayerProjectionView projectionViews[2]{};
        XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
        XrCompositionLayerQuad hudQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
        XrCompositionLayerQuad wheelQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
        XrCompositionLayerQuad screenQuads[2] = {{XR_TYPE_COMPOSITION_LAYER_QUAD}, {XR_TYPE_COMPOSITION_LAYER_QUAD}};
        const XrCompositionLayerBaseHeader* layers[16] = {};
        // The minimap on the wrist, under the wrist panel's other readouts: the game draws its minimap on the
        // top screen, so on the HUD panel ahead - in plain play (gWristNormal: first person, no pause page, no
        // text box) the panel is shown without the map's part of it (three pieces around it) and that
        // part is shown under the wrist panel instead. The part: the canvas's x 251..352, y 135..216
        // (the field's map sits at 266..308, 146..186, a dungeon's up to 253.5..308, 137..186).
        // TRIAEVUM_VR_WRIST_MAP=0: the map stays on the panel ahead.
        static const bool wristMapOn = [] {
            const char* value = std::getenv("TRIAEVUM_VR_WRIST_MAP");
            return value == nullptr || value[0] != '0';
        }();
        // Cut the A button, map and native riding stamina out of the panel ahead. The carrots
        // use a separate low view-space quad by default, or follow the right wrist by choice.
        static XrCompositionLayerQuad hudPieces[5], mapQuad, actionQuad, actionWordQuad, bowQuad, carrotQuad;
        // The wrist's minimap's opacity, vr.cfg wrist_map_opacity: its colour and alpha scaled - the image is
        // premultiplied, so that fades it as it looks - XR_KHR_composition_layer_color_scale_bias
        static XrCompositionLayerColorScaleBiasKHR wristMapFade{XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
        bool mapOnWrist = false;
        XrRect2Di mapRect{}, actionRect{}, bowRect{}, carrotRect{};
        uint32_t layerCount = 0;
        bool newPicture = false;
        // Application SpaceWarp: the picture layer shown this frame; a first-person frame - the game in the eyes,
        // no cinema, no menu panel - whose pictures its guard counts; its layers on this frame's picture
        bool projectionShown = false, warpCounted = false, warpChainedNow = false;
        bool warpPlay = false, warpPanel = false;
        if (frame.shouldRender) {
            // The slots for pictures drawn straight into headset images, made or unmade as the renderer asks
            if (EnsureDirect(session) && mainChain == &directAlias) {
                directAlias = {};
                mainChain = &chains[kMainSet];
                shown[kMainSet].Have = false;   // Its slot is gone: no picture layer until the next picture
            }
            bool newMain = ShowDirect(&shown[kMainSet], &directAlias);
            if (newMain) mainChain = &directAlias;
            else if (ShowHeld(session, kMainSet, &chains[kMainSet], &shown[kMainSet], &rings[kMainSet])) {
                newMain = true;
                mainChain = &chains[kMainSet];
            }
            if (newMain) {
                ++shownFrames;
                newPicture = true;
                const auto measure = [&](int64_t taken, int64_t* average) {
                    const int64_t measured = frame.predictedDisplayTime - taken;
                    if (taken > 0 && measured > 0 && measured < 20 * period)
                        *average = *average > 0 ? (*average * 7 + measured) / 8 : measured;
                };
                measure(shown[kMainSet].View.GameXrTime, &latency);
                measure(shown[kMainSet].View.AppliedXrTime, &renderLatency);
                s.ReadLatencyMs.store(static_cast<float>(renderLatency / 1e6));
            }
            (void)ShowHeld(session, kLowerSet, &chains[kLowerSet], &shown[kLowerSet], &rings[kLowerSet]);
            // The menu's panel fades in and out (about 150 ms, kPanelFade): in as its first picture is shown; out with
            // its last picture kept on it - the HUD's next pictures, drawn without the menu, wait until it is gone
            constexpr float kPanelFade = 0.15F;
            static auto panelClock = std::chrono::steady_clock::now();
            const auto panelNow = std::chrono::steady_clock::now();
            const float panelStep = std::chrono::duration<float>(panelNow - panelClock).count() / kPanelFade;
            panelClock = panelNow;
            const bool menuShown = shown[kHudSet].Have && (shown[kHudSet].Menu & Fast::Vr::kRenderMenuOpen) != 0U;
            bool panelClosing = false;
            if (menuShown) {
                std::scoped_lock lock(x.HeldMutex);
                const auto& hudHeld = x.Sets[kHudSet];
                panelClosing = hudHeld.Latest >= 0 && hudHeld.Held[hudHeld.Latest].Frame > shown[kHudSet].Frame &&
                               (hudHeld.Held[hudHeld.Latest].Menu & Fast::Vr::kRenderMenuOpen) == 0U;
            }
            if (!Fast::Vr::SmoothTransitions()) {
                (void)ShowHeld(session, kHudSet, &chains[kHudSet], &shown[kHudSet], &rings[kHudSet]);
                panelAlpha = 1.0F;
            } else if (panelClosing && panelAlpha > 0.0F) {
                panelAlpha = std::max(0.0F, panelAlpha - panelStep);   // The menu's picture stays while it fades
            } else {
                (void)ShowHeld(session, kHudSet, &chains[kHudSet], &shown[kHudSet], &rings[kHudSet]);
                const bool menuNow = shown[kHudSet].Have && (shown[kHudSet].Menu & Fast::Vr::kRenderMenuOpen) != 0U;
                panelAlpha = menuNow && !shown[kHudSet].HudLayoutPending
                                 ? std::min(1.0F, panelAlpha + panelStep) : 0.0F;
            }
            const auto& picture = shown[kMainSet];
            const bool cinema = picture.Have && picture.Cinema && (*mainChain).Handle != XR_NULL_HANDLE;
            if (!cinema) screenPlaced = false;
            // A recentre (the left stick click) places the screen again where the head looks
            const uint64_t recentres = Fast::Vr::RecentreCount();
            if (cinema && (!screenPlaced || recentres != screenRecentre) && viewSpace != XR_NULL_HANDLE) {
                XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
                constexpr XrSpaceLocationFlags valid =
                    XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
                if (x.xrLocateSpace(viewSpace, local, frame.predictedDisplayTime, &head) == XR_SUCCESS &&
                    (head.locationFlags & valid) == valid) {
                    screenHead = head.pose;
                    screenDistance = Fast::Vr::CurrentSettings().CinemaDistance;
                    screenPose = theaterPose(screenHead, screenDistance);
                    screenPlaced = true;
                    screenRecentre = recentres;
                    Log("cinema screen placed: level, %.1f m ahead, %.1f m wide",
                        Fast::Vr::CurrentSettings().CinemaDistance, Fast::Vr::CurrentSettings().CinemaWidth);
                }
            } else if (cinema && screenPlaced && Fast::Vr::CurrentSettings().CinemaDistance != screenDistance) {
                screenDistance = Fast::Vr::CurrentSettings().CinemaDistance;
                screenPose = theaterPose(screenHead, screenDistance);
            }
            // (the end credits' panel, SetCreditsPanel, is placed the same way)
            if (!Fast::Vr::PreparationCover() && !Fast::Vr::CreditsPanel()) {
                prepPlaced = false;
            } else if (cinema && screenPlaced) {
                prepPose = screenPose, prepPlaced = true, prepRecentre = recentres;
            } else if ((!prepPlaced || recentres != prepRecentre) && viewSpace != XR_NULL_HANDLE) {
                XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
                constexpr XrSpaceLocationFlags valid =
                    XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
                if (x.xrLocateSpace(viewSpace, local, frame.predictedDisplayTime, &head) == XR_SUCCESS &&
                    (head.locationFlags & valid) == valid) {
                    prepPose = theaterPose(head.pose, Fast::Vr::CurrentSettings().CinemaDistance);
                    prepPlaced = true;
                    prepRecentre = recentres;
                    Log("%s placed: level, %.1f m ahead, %.1f m wide",
                        Fast::Vr::PreparationCover() ? "preparation screen" : "credits panel",
                        Fast::Vr::CurrentSettings().CinemaDistance, Fast::Vr::CurrentSettings().CinemaWidth);
                }
            }
            const bool cinemaStereoScreen =
                cinema && screenPlaced && picture.Stereo && Fast::Vr::CurrentSettings().CinemaDepth > 0.0F;
            if (cinema && screenPlaced) {
                // The cinema (Majora's Mask VR's theatre): the picture alone, an opaque screen fixed
                // in the room, black around it. In 3D each eye sees its own picture there (the
                // right eye's in the canvas's right half), as on the 3DS.
                const VkRect2D& rect = picture.CinemaPicture;
                const float width = Fast::Vr::CurrentSettings().CinemaWidth;
                const bool stereoScreen = picture.Stereo && Fast::Vr::CurrentSettings().CinemaDepth > 0.0F;
                for (int eye = 0; eye < (stereoScreen ? 2 : 1); ++eye) {
                    auto& screenQuad = screenQuads[eye];
                    screenQuad.layerFlags = 0;
                    screenQuad.space = local;
                    screenQuad.eyeVisibility = !stereoScreen ? XR_EYE_VISIBILITY_BOTH
                                               : eye == 0    ? XR_EYE_VISIBILITY_LEFT
                                                             : XR_EYE_VISIBILITY_RIGHT;
                    // In 3D the eyes' pictures are slid apart by the cinema's picture shift (the
                    // left eye's window starts that much further right): the look-at distance
                    // lands on the screen, as on the 3DS
                    const int32_t slide = stereoScreen
                        ? static_cast<int32_t>(std::lround(Fast::Vr::CinemaPictureShift() * static_cast<float>(rect.extent.width)))
                        : 0;
                    screenQuad.subImage.swapchain = (*mainChain).Handle;
                    screenQuad.subImage.imageRect = {
                        {rect.offset.x + (eye == 1 ? static_cast<int32_t>((*mainChain).Width / 2U) : slide), rect.offset.y},
                        {static_cast<int32_t>(rect.extent.width) - slide, static_cast<int32_t>(rect.extent.height)}};
                    screenQuad.subImage.imageArrayIndex = 0;
                    screenQuad.pose = screenPose;
                    screenQuad.size = {width, width * static_cast<float>(rect.extent.height) /
                                                  static_cast<float>(std::max<int32_t>(1, screenQuad.subImage.imageRect.extent.width))};
                    // Not under the shader screen: the game runs unseen there
                    if (!Fast::Vr::PreparationCover())
                        layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&screenQuad);
                }
            } else if (picture.Have && !cinema && (*mainChain).Handle != XR_NULL_HANDLE) {
                // One picture for both eyes, at the pose and field of view it was drawn with: the
                // runtime reprojects it to each eye where the head is now.
                // Stereo: each eye its half of the canvas, at the eye's own position (the head's
                // centre plus its offset along the head's x axis), the offset it was drawn with.
                const Fast::Vr::Fov fov = picture.View.HasFrustum ? picture.View.Frustum : Fast::Vr::Fov{-0.8F, 0.8F, 0.8F, -0.8F};
                const int32_t eyeWidth = static_cast<int32_t>(picture.Stereo ? (*mainChain).Width / 2U : (*mainChain).Width);
                for (int eye = 0; eye < 2; ++eye) {
                    auto& view = projectionViews[eye];
                    const float* q = picture.View.Head.Orientation;
                    float position[3] = {picture.View.Head.Position[0], picture.View.Head.Position[1],
                                         picture.View.Head.Position[2]};
                    if (picture.Stereo) {
                        const float offset[3] = {picture.View.EyeX[eye], 0.0F, 0.0F};
                        float world[3];
                        Fast::Vr::Rotate(q, offset, world);
                        for (int axis = 0; axis < 3; ++axis) position[axis] += world[axis];
                    }
                    view.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
                    view.pose.orientation = {q[0], q[1], q[2], q[3]};
                    view.pose.position = {position[0], position[1], position[2]};
                    view.fov = {fov.Left, fov.Right, fov.Up, fov.Down};
                    // Each eye's part cut to its own view: shown over that view
                    if (picture.Stereo && picture.HasParts && picture.HasPartFields) {
                        const Fast::Vr::Fov& field = picture.PartFields[eye];
                        view.fov = {field.Left, field.Right, field.Up, field.Down};
                    }
                    view.subImage.swapchain = (*mainChain).Handle;
                    view.subImage.imageRect = {{picture.Stereo ? eye * eyeWidth : 0, 0},
                                               {eyeWidth, static_cast<int32_t>((*mainChain).Height)}};
                    // Dynamic resolution: the part of the image this picture's eye was drawn on, shown over
                    // the same field of view
                    if (picture.Stereo && picture.HasParts && picture.Parts[eye].extent.width != 0U &&
                        picture.Parts[eye].extent.height != 0U)
                        view.subImage.imageRect = {{picture.Parts[eye].offset.x, picture.Parts[eye].offset.y},
                                                   {static_cast<int32_t>(picture.Parts[eye].extent.width),
                                                    static_cast<int32_t>(picture.Parts[eye].extent.height)}};
                    view.subImage.imageArrayIndex = 0;
                }
                projection.space = local;
                projection.viewCount = 2;
                projection.views = projectionViews;
                // The compositor's sharpening and supersampling (vr.cfg compositor_*, Quest)
                static XrCompositionLayerSettingsFB layerSettings{XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB};
                const auto& compositor = Fast::Vr::CurrentSettings();
                layerSettings.layerFlags =
                    (compositor.Sharpening >= 2 ? XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SHARPENING_BIT_FB
                     : compositor.Sharpening == 1 ? XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SHARPENING_BIT_FB : 0) |
                    (compositor.Supersampling >= 2 ? XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SUPER_SAMPLING_BIT_FB
                     : compositor.Supersampling == 1 ? XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SUPER_SAMPLING_BIT_FB : 0);
                projection.next = x.LayerSettingsExtension && layerSettings.layerFlags != 0 ? &layerSettings : nullptr;
                // First person under the ground (Fast::Vr::SetViewDarkness: the eyes gone below the surface Link
                // fell from, into a grotto's hole): the
                // picture's colour scaled down to black by the layer (XR_KHR_composition_layer_color_scale_bias,
                // the Quest offers it); without that, no picture at all once it is mostly dark - the headset's
                // black
                const float darkness = std::clamp(picture.View.Darkness, 0.0F, 1.0F);
                static XrCompositionLayerColorScaleBiasKHR darken{XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
                if (darkness > 0.001F && x.ColorScaleExtension) {
                    const float keep = 1.0F - darkness;
                    darken.colorScale = {keep, keep, keep, 1.0F};
                    darken.next = projection.next;
                    projection.next = &darken;
                }
                static float darknessLogged = 0.0F;
                if ((darkness > 0.001F) != (darknessLogged > 0.001F) || (darkness >= 0.999F && darknessLogged < 0.999F)) {
                    Log("the picture %s (under the ground: darkened %.2f, %s)", darkness > 0.001F ? "darkened" : "shown as drawn again",
                        darkness, x.ColorScaleExtension ? "by the layer's colour scale" : "no colour scale: hidden past half");
                }
                darknessLogged = darkness;
                if ((x.ColorScaleExtension || darkness < 0.5F) && !Fast::Vr::PreparationCover()) {
                    layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection);
                    projectionShown = true;
                }
            }
            // The HUD over the picture, fixed in front of the eyes (the Majora's Mask VR plane): its
            // image is transparent around the HUD, its colour already weighted by its alpha.
            const auto& settings = Fast::Vr::CurrentSettings();
            // A menu open: the panel is the menu's, fixed in the room (Majora's Mask VR's theatre
            // pose): level, at the head's height, ahead of where it looked when the menu opened.
            // A menu drawn on the cinema's flat screen (SetMenuOnScreen) has no panel placed: the screen is then
            // its pointer's target. The same holds for a pause screen there: the file select's cards in the flat title.
            const bool menuOnScreen = (s.MenuOpen.load() || s.PanelFixed.load()) && s.MenuOnScreen.load() && cinema &&
                                      screenPlaced && !cinemaStereoScreen;
            // The panel's place by the state its picture was drawn with (HeldImage::Menu), not the live one: the frame
            // the menu opens or closes, the HUD's picture and the menu's place still belong together
            const uint8_t presentedMenu = shown[kHudSet].Have ? shown[kHudSet].Menu : 0U;
            const bool useLiveMenu = !Fast::Vr::SmoothTransitions() &&
                                     (presentedMenu & Fast::Vr::kRenderHudOnWrists) == 0U;
            const uint8_t hudMenu = useLiveMenu
                                        ? static_cast<uint8_t>((s.MenuOpen.load() ? Fast::Vr::kRenderMenuOpen : 0U) |
                                                               (s.PanelFixed.load() ? Fast::Vr::kRenderPanelFixed : 0U))
                                        : presentedMenu;
            const bool menuOpen = (hudMenu & Fast::Vr::kRenderMenuOpen) != 0U && !menuOnScreen;
            // The pause screens too (SetPanelFixed): the HUD panel fixed in the room at the HUD's
            // distance and width while one is open, so its pointer aims at a still target
            const bool panelFixed = menuOpen || ((hudMenu & Fast::Vr::kRenderPanelFixed) != 0U && !menuOnScreen);
            // Application SpaceWarp's layers on the picture's two views: on every first-person frame, a picture
            // shown again too (never the cinema or a menu's panel). Its images are painted the first time.
            // Identity delta pose; with zero motion and far depth the runtime makes the other frame from the head's
            // own motion alone. With zero motion a picture shown again is harmless, and frames without the layers
            // between ones with them keep the Quest's runtime waking every refresh, so every frame carries them, as in TimeSplitters 2 VR.
            warpPanel = warpUsable && panelFixed;
            warpPlay = warpUsable && projectionShown && !cinema && !panelFixed;
            warpCounted = warpPlay &&
                          std::chrono::steady_clock::now().time_since_epoch().count() - Fast::Vr::gSceneChangeNs.load() >=
                              5000000000LL;
            if (warpUsable && projectionShown && !cinema && !panelFixed) {
                if (!warpPainted) {
                    warpPainted = PaintSpaceWarp(session, warpMotion, warpDepth, x.SpaceWarpWidth, x.SpaceWarpHeight, pool);
                    if (!warpPainted) {
                        x.SpaceWarpDead.store(true);
                        Log("Application SpaceWarp: off for this session (its images could not be made)");
                    }
                }
                // Real vectors are the picture's own, copied in as it is first shown; a picture shown again gets zero
                // motion and far depth. The named rect sits inside a painted margin, so whatever the runtime samples
                // round its edges is painted too.
                // A picture with images of its own (WarpSlots) needs nothing written now: they were finished with it.
                // Shown again it stands still, at the same pose: no motion, and its own depth still - a depth that
                // jumped to the far plane and back for one picture would be a change that is not in it.
                if (warpPainted) EnsureWarpSlots(session, warpMotion[0], warpDepth[0]);
                XrSwapchain ownWarp[4] = {};
                if (warpPainted && picture.WarpSlot >= 0 && mainChain == &directAlias) {
                    std::scoped_lock lock(x.HeldMutex);
                    const auto& own = x.WarpSlots[picture.WarpSlot];
                    for (int item = 0; own.Made && item < 4; ++item) ownWarp[item] = own.Handles[item];
                }
                const bool hasOwnWarp = ownWarp[0] != XR_NULL_HANDLE;
                if (warpPainted && !(hasOwnWarp && newMain))
                    (void)HandSpaceWarpMotion(warpMotion, warpDepth, picture, newMain && !hasOwnWarp, pool);
                if (warpPainted) {
                    static XrCompositionLayerSpaceWarpInfoFB warpInfo[2];
                    const int32_t warpWidth = static_cast<int32_t>(x.SpaceWarpWidth);
                    const int32_t warpHeight = static_cast<int32_t>(x.SpaceWarpHeight);
                    const VkExtent2D margin = SpaceWarpMargin(x.SpaceWarpWidth, x.SpaceWarpHeight);
                    const XrOffset2Di warpOffset{static_cast<int32_t>(margin.width), static_cast<int32_t>(margin.height)};
                    for (int eye = 0; eye < 2; ++eye) {
                        auto& info = warpInfo[eye];
                        info = {XR_TYPE_COMPOSITION_LAYER_SPACE_WARP_INFO_FB};
                        info.layerFlags = 0;
                        info.motionVectorSubImage.swapchain = hasOwnWarp && newMain ? ownWarp[eye * 2] : warpMotion[eye].Handle;
                        info.motionVectorSubImage.imageRect = {warpOffset, {warpWidth, warpHeight}};
                        info.motionVectorSubImage.imageArrayIndex = 0;
                        info.appSpaceDeltaPose = {{0.0F, 0.0F, 0.0F, 1.0F}, {0.0F, 0.0F, 0.0F}};
                        info.depthSubImage.swapchain = hasOwnWarp ? ownWarp[eye * 2 + 1] : warpDepth[eye].Handle;
                        info.depthSubImage.imageRect = {warpOffset, {warpWidth, warpHeight}};
                        info.depthSubImage.imageArrayIndex = 0;
                        info.minDepth = 0.0F;
                        info.maxDepth = kWarpFarDepth;
                        info.nearZ = kWarpNearMetres;
                        info.farZ = kWarpFarMetres;
                        projectionViews[eye].next = &info;
                    }
                    warpChainedNow = true;
                }
            }
            if (menuPlaced && placedForMenu != menuOpen) menuPlaced = false;   // Another kind: placed afresh
            if (panelFixed && !menuPlaced && viewSpace != XR_NULL_HANDLE) {
                const float distance = menuOpen ? settings.MenuDistance : settings.HudDistance;
                XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
                if (x.xrLocateSpace(viewSpace, local, frame.predictedDisplayTime, &head) == XR_SUCCESS &&
                    (head.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0) {
                    const auto& q = head.pose.orientation;
                    const float forwardX = -2.0F * (q.x * q.z + q.w * q.y);
                    const float forwardZ = -(1.0F - 2.0F * (q.x * q.x + q.y * q.y));
                    const float yaw = std::atan2(-forwardX, -forwardZ);
                    menuPose.orientation = {0.0F, std::sin(yaw * 0.5F), 0.0F, std::cos(yaw * 0.5F)};
                    menuPose.position = {head.pose.position.x - distance * std::sin(yaw),
                                         head.pose.position.y,
                                         head.pose.position.z - distance * std::cos(yaw)};
                    menuPlaced = true;
                    placedForMenu = menuOpen;
                    Log("%s panel placed %.1f m ahead, %.1f m wide", menuOpen ? "menu" : "pause screen", distance,
                        menuOpen ? settings.MenuWidth : settings.HudWidth);
                }
            }
            if (!panelFixed) menuPlaced = false;
            bool hudPanelPublished = false;
            if (menuOnScreen) {
                // A menu on the cinema's flat screen (the picture it is drawn on): the screen is the pointer's
                // panel, its dot on the picture, so the menu is a flat theatre image and not a panel in the room.
                const auto& screen = screenQuads[0];
                std::scoped_lock lock(Wrist().Mutex);
                auto& h = Wrist().HudPanel;
                h.Valid = h.Expanded = true;
                h.Grid = false;
                h.Position[0] = screen.pose.position.x, h.Position[1] = screen.pose.position.y, h.Position[2] = screen.pose.position.z;
                h.Orientation[0] = screen.pose.orientation.x, h.Orientation[1] = screen.pose.orientation.y;
                h.Orientation[2] = screen.pose.orientation.z, h.Orientation[3] = screen.pose.orientation.w;
                h.Size[0] = screen.size.width, h.Size[1] = screen.size.height;
                h.Rect[0] = 0.0F, h.Rect[1] = 0.0F, h.Rect[2] = 400.0F, h.Rect[3] = 240.0F;
                h.ImageWidth = 400U, h.ImageHeight = 240U;
                h.Screen = true;
                hudPanelPublished = true;
            }
            // A name card - an area's as you enter it, a boss's as it is introduced - on its own panel (vr.cfg
            // area_name_panel; the game's draw of it left out of the HUD panel, or of the cinema's picture in a
            // cutscene - Vr::AreaNameCard): its picture enlarged area_name_scale times, painted once a card;
            // the game's fade and darkening by the layer (premultiplied: the colour by brightness x alpha, the
            // alpha by alpha). In play where the game draws it on the HUD panel (below, whether or not the
            // panel's own layer is shown), in the cinema where it is on the screen
            static Fast::Vr::AreaNameCard areaName;
            static XrCompositionLayerQuad areaNameQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
            static XrCompositionLayerColorScaleBiasKHR areaNameFade{XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
            // The card's fade: its colour by brightness x alpha, its alpha by alpha
            const auto areaNameAlpha = [&] { return std::clamp(areaName.Colour[3], 0.0F, 1.0F); };
            const auto areaNameLight = [&] { return std::clamp(areaName.Colour[0], 0.0F, 1.0F) * areaNameAlpha(); };
            const auto areaNameReady = [&](bool inCinema) {
                if (menuOpen || menuOnScreen || menuPlaced ||
                    layerCount >= static_cast<uint32_t>(std::size(layers)) || !Fast::Vr::LatestAreaNameCard(&areaName) ||
                    areaName.Cinema != inCinema)
                    return false;
                const int scale = std::clamp(settings.AreaNameScale, 1, 4);
                const uint32_t cardWidth = areaName.Width * static_cast<uint32_t>(scale),
                               cardHeight = areaName.Height * static_cast<uint32_t>(scale);
                const VkFormat areaFormat = chains[kHudSet].SourceFormat != VK_FORMAT_UNDEFINED ? chains[kHudSet].SourceFormat
                                                                                                : (*mainChain).SourceFormat;
                const int lightStep = static_cast<int>(std::lround(areaNameLight() * 255.0F)),
                          alphaStep = static_cast<int>(std::lround(areaNameAlpha() * 255.0F));
                if ((areaName.Hash != areaNamePainted || scale != areaNameScalePainted) && areaFormat != VK_FORMAT_UNDEFINED) {
                    const bool bgra = areaFormat == VK_FORMAT_B8G8R8A8_SRGB || areaFormat == VK_FORMAT_B8G8R8A8_UNORM;
                    auto pixels = AreaNamePixels(areaName, static_cast<uint32_t>(scale), bgra);
                    if (!x.ColorScaleExtension) {
                        areaNamePlain = std::move(pixels);
                        pixels = ScaledPixels(areaNamePlain, areaNameLight(), areaNameAlpha());
                        areaNameLightPainted = lightStep, areaNameAlphaPainted = alphaStep;
                    }
                    const bool painted = !pixels.empty() &&
                                         PaintPixels(session, &areaNameChain, areaFormat, cardWidth, cardHeight, pixels, pool, false);
                    areaNamePainted = areaName.Hash, areaNameScalePainted = scale;
                    Log("a name card (%016llx, %u x %u%s) %s on its own panel, enlarged %d times",
                        static_cast<unsigned long long>(areaName.Hash), areaName.Width, areaName.Height,
                        inCinema ? ", in the cinema" : "", painted ? "painted" : "could not be painted", scale);
                    if (!painted) areaNameChain.Width = 0;
                } else if (!x.ColorScaleExtension && !areaNamePlain.empty() && areaNameChain.Width == cardWidth &&
                           areaNameChain.Height == cardHeight &&
                           (lightStep != areaNameLightPainted || alphaStep != areaNameAlphaPainted)) {
                    // The runtime cannot scale the layer: the game's next step of the fade painted into the picture
                    if (PaintPixels(session, &areaNameChain, areaFormat, cardWidth, cardHeight,
                                    ScaledPixels(areaNamePlain, areaNameLight(), areaNameAlpha()), pool, false))
                        areaNameLightPainted = lightStep, areaNameAlphaPainted = alphaStep;
                }
                return areaNameChain.Handle != XR_NULL_HANDLE && areaNameChain.Width == cardWidth && areaNameChain.Height == cardHeight;
            };
            const auto addAreaName = [&](XrSpace space, const XrPosef& pose, float width, float height) {
                areaNameQuad = XrCompositionLayerQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
                areaNameQuad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                areaNameQuad.space = space;
                areaNameQuad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                areaNameQuad.subImage.swapchain = areaNameChain.Handle;
                areaNameQuad.subImage.imageRect = {{0, 0}, {static_cast<int32_t>(areaNameChain.Width),
                                                            static_cast<int32_t>(areaNameChain.Height)}};
                areaNameQuad.subImage.imageArrayIndex = 0;
                areaNameQuad.pose = pose;
                areaNameQuad.size = {width, height};
                const float alpha = areaNameAlpha(), light = areaNameLight();
                areaNameFade.colorScale = {light, light, light, alpha};
                areaNameFade.colorBias = {0.0F, 0.0F, 0.0F, 0.0F};
                if (x.ColorScaleExtension) areaNameQuad.next = &areaNameFade;
                layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&areaNameQuad);
            };
            // A cutscene's card, on the flat cinema screen: the cinema's 16:9 picture shows the top screen's
            // 5:3 UI in its middle at its full height
            if (cinema && screenPlaced && !cinemaStereoScreen && areaNameReady(true)) {
                const auto& screen = screenQuads[0];
                const float pixel = screen.size.height / 240.0F;
                const float grow = std::clamp(settings.AreaNameSize, 0.5F, 2.0F);
                const float at[3] = {(areaName.Centre[0] - 200.0F) * pixel, (120.0F - areaName.Centre[1]) * pixel, 0.0F};
                const float turn[4] = {screen.pose.orientation.x, screen.pose.orientation.y, screen.pose.orientation.z,
                                       screen.pose.orientation.w};
                float moved[3];
                Fast::Vr::Rotate(turn, at, moved);
                XrPosef pose = screen.pose;
                pose.position = {pose.position.x + moved[0], pose.position.y + moved[1], pose.position.z + moved[2]};
                addAreaName(screen.space, pose, areaName.Size[0] * pixel * grow, areaName.Size[1] * pixel * grow);
            }
            // The title's version cards (Vr::SideCards): two panels in the cinema screen's plane, over its picture and
            // facing as it does, each cut to the picture's edges (a card sliding in or out shows only its part on the
            // picture) and faded by its opacity; their picture painted once a change (the pointed-at card's frame)
            static Fast::Vr::SideCards sideCards;
            static XrCompositionLayerQuad sideQuads[2]{{XR_TYPE_COMPOSITION_LAYER_QUAD}, {XR_TYPE_COMPOSITION_LAYER_QUAD}};
            static XrCompositionLayerColorScaleBiasKHR sideFades[2]{{XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR},
                                                                     {XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR}};
            if (cinema && screenPlaced && !cinemaStereoScreen && Fast::Vr::LatestSideCards(&sideCards) &&
                sideCards.Width != 0U && sideCards.Height != 0U &&
                sideCards.Pixels.size() == size_t(sideCards.Width) * 2U * sideCards.Height * 4U &&
                layerCount + 2U <= static_cast<uint32_t>(std::size(layers))) {
                const VkFormat sideFormat = chains[kHudSet].SourceFormat != VK_FORMAT_UNDEFINED ? chains[kHudSet].SourceFormat
                                                                                                : (*mainChain).SourceFormat;
                // The compositor can filter across a subimage boundary. Repeat each card's inner
                // edge in the gap so the gold frame cannot bleed into the neighbouring card.
                const uint32_t rightStart = sideCards.Width + 2U;
                const uint32_t sideWidth = rightStart + sideCards.Width, sideHeight = sideCards.Height;
                if (sideCards.Hash != sideCardsPainted && sideFormat != VK_FORMAT_UNDEFINED) {
                    const bool bgra = sideFormat == VK_FORMAT_B8G8R8A8_SRGB || sideFormat == VK_FORMAT_B8G8R8A8_UNORM;
                    std::vector<uint8_t> pixels(size_t(sideWidth) * sideHeight * 4U);
                    const size_t cardBytes = size_t(sideCards.Width) * 4U;
                    for (uint32_t row = 0; row < sideHeight; ++row) {
                        const auto* src = sideCards.Pixels.data() + row * (2U * cardBytes);
                        auto* dst = pixels.data() + size_t(row) * sideWidth * 4U;
                        std::memcpy(dst, src, cardBytes);
                        std::memcpy(dst + cardBytes, src + cardBytes - 4U, 8U);   // Last left and first right texels
                        std::memcpy(dst + cardBytes + 8U, src + cardBytes, cardBytes);
                    }
                    if (bgra)
                        for (size_t at = 0; at + 3U < pixels.size(); at += 4U) std::swap(pixels[at], pixels[at + 2U]);
                    if (!PaintPixels(session, &sideCardsChain, sideFormat, sideWidth, sideHeight, pixels, pool))
                        sideCardsChain.Width = 0;
                    sideCardsPainted = sideCards.Hash;
                }
                if (sideCardsChain.Handle != XR_NULL_HANDLE && sideCardsChain.Width == sideWidth &&
                    sideCardsChain.Height == sideHeight) {
                    const auto& screen = screenQuads[0];
                    const float unit = screen.size.height / 240.0F;   // One picture unit, in metres
                    const float halfWidth = 0.5F * screen.size.width / unit;   // The picture's half width, in its units
                    const float turn[4] = {screen.pose.orientation.x, screen.pose.orientation.y, screen.pose.orientation.z,
                                           screen.pose.orientation.w};
                    const float texel[2] = {sideCards.Size[0] / static_cast<float>(sideCards.Width),
                                            sideCards.Size[1] / static_cast<float>(sideHeight)};   // Units a texel
                    for (int side = 0; side < 2; ++side) {
                        const float alpha = std::clamp(sideCards.Alpha[side], 0.0F, 1.0F);
                        if (alpha <= 0.0F || (!x.ColorScaleExtension && alpha < 0.5F)) continue;   // Without the fade: half way
                        // The card's texels on the picture: whole texels, the quad cut to match them
                        const float left = sideCards.Centre[side][0] - 0.5F * sideCards.Size[0];
                        const float top = sideCards.Centre[side][1] - 0.5F * sideCards.Size[1];
                        const int x0 = std::clamp(static_cast<int>(std::ceil((-halfWidth - left) / texel[0] - 0.001F)), 0,
                                                  static_cast<int>(sideCards.Width));
                        const int x1 = std::clamp(static_cast<int>(std::floor((halfWidth - left) / texel[0] + 0.001F)), 0,
                                                  static_cast<int>(sideCards.Width));
                        const int y0 = std::clamp(static_cast<int>(std::ceil((0.0F - top) / texel[1] - 0.001F)), 0,
                                                  static_cast<int>(sideHeight));
                        const int y1 = std::clamp(static_cast<int>(std::floor((240.0F - top) / texel[1] + 0.001F)), 0,
                                                  static_cast<int>(sideHeight));
                        if (x1 <= x0 || y1 <= y0) continue;
                        const float centre[2] = {left + 0.5F * static_cast<float>(x0 + x1) * texel[0],
                                                 top + 0.5F * static_cast<float>(y0 + y1) * texel[1]};
                        const float at[3] = {centre[0] * unit, (120.0F - centre[1]) * unit, 0.0F};
                        float moved[3];
                        Fast::Vr::Rotate(turn, at, moved);
                        auto& quad = sideQuads[side];
                        quad = XrCompositionLayerQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
                        quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                        quad.space = screen.space;
                        quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                        quad.subImage.swapchain = sideCardsChain.Handle;
                        quad.subImage.imageRect = {{static_cast<int32_t>(rightStart) * side + x0, y0},
                                                   {x1 - x0, y1 - y0}};
                        quad.subImage.imageArrayIndex = 0;
                        quad.pose = screen.pose;
                        quad.pose.position = {screen.pose.position.x + moved[0], screen.pose.position.y + moved[1],
                                              screen.pose.position.z + moved[2]};
                        quad.size = {static_cast<float>(x1 - x0) * texel[0] * unit,
                                     static_cast<float>(y1 - y0) * texel[1] * unit};
                        // The picture is premultiplied: the colour scales with the opacity too
                        if (alpha < 1.0F && x.ColorScaleExtension) {
                            sideFades[side].colorScale = {alpha, alpha, alpha, alpha};
                            sideFades[side].colorBias = {0.0F, 0.0F, 0.0F, 0.0F};
                            quad.next = &sideFades[side];
                        }
                        layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
                    }
                }
            }
            // The shader screen (SetPreparationCover) is drawn by ImGui on the HUD panel, the only layer shown while it
            // is up. The game is still at its boot screens then, a flat cinema that otherwise has no panel: without
            // this the headset would show nothing at all for as long as the shaders take.
            // The end credits' text, on that panel too (SetCreditsPanel): a theatre screen, never on the wrists
            const bool preparationPanel = Fast::Vr::PreparationCover() || Fast::Vr::CreditsPanel();
            if ((!cinema || menuPlaced || cinemaStereoScreen || preparationPanel) && settings.HudPanel &&
                viewSpace != XR_NULL_HANDLE && shown[kHudSet].Have && !shown[kHudSet].HudLayoutPending &&
                chains[kHudSet].Handle != XR_NULL_HANDLE) {
                hudQuad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                hudQuad.space = viewSpace;
                hudQuad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                // The panel's part of the HUD image (the wheel's square is below it)
                uint32_t panelWidth = chains[kHudSet].Width, panelHeight = chains[kHudSet].Height;
                (void)Fast::Vr::HudExtent(false, &panelWidth, &panelHeight);
                panelWidth = std::min(panelWidth, chains[kHudSet].Width);
                panelHeight = std::min(panelHeight, chains[kHudSet].Height);
                hudQuad.subImage.swapchain = chains[kHudSet].Handle;
                hudQuad.subImage.imageRect = {{0, 0}, {static_cast<int32_t>(panelWidth), static_cast<int32_t>(panelHeight)}};
                hudQuad.subImage.imageArrayIndex = 0;
                hudQuad.pose.orientation = {0.0F, 0.0F, 0.0F, 1.0F};
                hudQuad.pose.position = {0.0F, 0.0F, -settings.HudDistance};
                hudQuad.size = {settings.HudWidth, settings.HudWidth * static_cast<float>(panelHeight) /
                                                       static_cast<float>(std::max<uint32_t>(1U, panelWidth))};
                // The preparation screen is a theatre screen fixed in the room, as the title's: at the cinema
                // screen's place and width (vr.cfg cinema_distance, cinema_width), not following the head
                if (preparationPanel && !menuPlaced && prepPlaced) {
                    hudQuad.space = local;
                    hudQuad.pose = prepPose;
                    hudQuad.size = {settings.CinemaWidth, settings.CinemaWidth * static_cast<float>(panelHeight) /
                                                              static_cast<float>(std::max<uint32_t>(1U, panelWidth))};
                }
                if (cinemaStereoScreen && !menuPlaced && !preparationPanel) {
                    // The cinema in 3D: the HUD on the screen (a hair in front of it), at the screen's
                    // depth in both eyes. The UI's picture (the top screen as the HUD replay drew it,
                    // the cinema's 16:9: its placed UI 5:3 in the middle, full-screen washes and fades
                    // over all of it) covers the screen exactly; the panel's transparent bands above
                    // and below it reach past the screen's edges.
                    const VkRect2D& rect = picture.CinemaPicture;
                    const int32_t slide = static_cast<int32_t>(
                        std::lround(Fast::Vr::CinemaPictureShift() * static_cast<float>(rect.extent.width)));
                    const float screenWidth = settings.CinemaWidth;
                    const float screenHeight = screenWidth * static_cast<float>(rect.extent.height) /
                                               static_cast<float>(std::max<int32_t>(1, static_cast<int32_t>(rect.extent.width) - slide));
                    // The HUD scanout fits the replay's picture - the cinema picture's shape - into
                    // the panel, centred: the same fit as Vr::NoteHudCanvas notes, here without
                    // waiting for a replay with UI to note it.
                    float canvas[4] = {0.0F, 0.0F, 1.0F, 1.0F};
                    if (rect.extent.width != 0U && rect.extent.height != 0U && panelWidth != 0U && panelHeight != 0U) {
                        const float fit = std::min(static_cast<float>(panelWidth) / static_cast<float>(rect.extent.width),
                                                   static_cast<float>(panelHeight) / static_cast<float>(rect.extent.height));
                        canvas[2] = static_cast<float>(rect.extent.width) * fit / static_cast<float>(panelWidth);
                        canvas[3] = static_cast<float>(rect.extent.height) * fit / static_cast<float>(panelHeight);
                        canvas[0] = 0.5F * (1.0F - canvas[2]);
                        canvas[1] = 0.5F * (1.0F - canvas[3]);
                    }
                    const float front[3] = {(0.5F - canvas[0] - 0.5F * canvas[2]) * screenWidth / canvas[2],
                                            (canvas[1] + 0.5F * canvas[3] - 0.5F) * screenHeight / canvas[3], 0.01F};
                    const float q[4] = {screenPose.orientation.x, screenPose.orientation.y, screenPose.orientation.z,
                                        screenPose.orientation.w};
                    float out[3];
                    Fast::Vr::Rotate(q, front, out);
                    hudQuad.space = local;
                    hudQuad.pose = screenPose;
                    hudQuad.pose.position = {screenPose.position.x + out[0], screenPose.position.y + out[1],
                                             screenPose.position.z + out[2]};
                    hudQuad.size = {screenWidth / canvas[2], screenHeight / canvas[3]};
                }
                if (menuPlaced) {
                    const float width = placedForMenu ? settings.MenuWidth : settings.HudWidth;
                    hudQuad.space = local;
                    hudQuad.pose = menuPose;
                    hudQuad.size = {width, width * static_cast<float>(panelHeight) /
                                               static_cast<float>(std::max<uint32_t>(1U, panelWidth))};
                }
                // A received item floating ahead (SetItemGetPanel): the panel, its text box, placed with it in the
                // room, from the eyes' position at this frame's display time
                Fast::Vr::ItemGetPanelAnchor itemGet;
                if (!cinema && !menuPlaced && !preparationPanel && !cinemaStereoScreen && Fast::Vr::ItemGetPanel(&itemGet)) {
                    XrSpaceLocation view{XR_TYPE_SPACE_LOCATION};
                    constexpr XrSpaceLocationFlags kValid = XR_SPACE_LOCATION_POSITION_VALID_BIT;
                    if (x.xrLocateSpace(viewSpace, local, frame.predictedDisplayTime, &view) == XR_SUCCESS &&
                        (view.locationFlags & kValid) == kValid) {
                        const float eyes[3] = {view.pose.position.x, view.pose.position.y, view.pose.position.z};
                        const float hudSize[2] = {hudQuad.size.width, hudQuad.size.height};
                        Fast::Vr::Pose placed;
                        float placedSize[2];
                        Fast::Vr::ItemGetPanelPose(itemGet, eyes, hudSize, &placed, placedSize);
                        hudQuad.space = local;
                        hudQuad.pose.orientation = {placed.Orientation[0], placed.Orientation[1], placed.Orientation[2],
                                                    placed.Orientation[3]};
                        hudQuad.pose.position = {placed.Position[0], placed.Position[1], placed.Position[2]};
                        hudQuad.size = {placedSize[0], placedSize[1]};
                    }
                }
                // The panel itself only when shown (vr.cfg hud_layer, hidden by default) or while the
                // settings window, drawn on it, is open; the wheel below uses its own square
                // While equipping the Ocarina the host is already in the music UI, but the headset
                // can still be showing the last gameplay image. Keep its cut-outs until that image
                // is replaced, so the staff can then use the whole panel without a timed delay.
                const uint8_t hudFlags = shown[kHudSet].Have ? shown[kHudSet].Menu : 0U;
                const bool splitHud = (hudFlags & Fast::Vr::kRenderHudOnWrists) != 0U;
                const bool mirrorHud = (hudFlags & Fast::Vr::kRenderHudMirrored) != 0U;
                mapOnWrist = wristMapOn && splitHud && !shown[kHudSet].Dialogue.Shown && !cinema && !menuPlaced && !menuOpen && !preparationPanel &&
                             panelWidth >= 400U;
                if (mapOnWrist) {
                    const float unit = static_cast<float>(panelWidth) / 400.0F;
                    const auto px = [unit](float value) { return static_cast<int32_t>(value * unit); };
                    const int32_t bottom = static_cast<int32_t>(panelHeight), right = static_cast<int32_t>(panelWidth);
                    // Every dungeon's map, the room's outline on its faint square, grows up and left from the
                    // corner the field's map shares, (308, 186): the largest, Dodongo's Cavern's, reaches x 253.5 and
                    // the Well's and the Water Temple's y 137. The cut is two units clear of them, so that no edge of
                    // their square stays in the panel ahead as a faint line fixed in the view; down to the carrots'
                    // band only, so their right end never joins it.
                    // Master Quest mirrors the map, not the 400-wide HUD. Keep the original
                    // footprint and its reflection about the map anchor (308); the same rect
                    // masks the panel ahead and supplies either wrist, with no second flip.
                    const int32_t mapEnd = px(mirrorHud ? 2.0F * 308.0F - 251.0F : 352.0F);
                    mapRect = {{px(251.0F), std::min(px(135.0F), bottom)},
                               {mapEnd - px(251.0F), std::min(px(216.0F), bottom) - std::min(px(135.0F), bottom)}};
                    // The A ring and its word under it: the word runs on below y 70, so the cut reaches y 86 and none of it
                    // is left in the panel ahead.
                    actionRect = {{px(236.0F), px(50.0F)}, {px(306.0F) - px(236.0F), px(86.0F) - px(50.0F)}};
                    bowRect = {{px(243.0F), px(53.0F)}, {px(258.0F) - px(243.0F), px(70.0F) - px(53.0F)}};
                    carrotRect = {{px(147.0F), px(216.0F)}, {px(253.0F) - px(147.0F), px(238.0F) - px(216.0F)}};
                    mapOnWrist = mapRect.extent.height > 0 && px(238.0F) <= bottom && mapEnd <= right;
                }
                // TRIAEVUM_VR_PANEL_TRACE: each change of the panel ahead, whole or split round the wrists' parts
                if (static bool lastSplit = false; mapOnWrist != lastSplit) {
                    lastSplit = mapOnWrist;
                    static const bool trace = std::getenv("TRIAEVUM_VR_PANEL_TRACE") != nullptr;
                    if (trace)
                        Log("the HUD panel ahead %s (frame %llu, play %d, cinema %d, menu %d/%d, mirror %d, map x %d..%d)",
                            mapOnWrist ? "split round the wrists' parts" : "whole",
                            static_cast<unsigned long long>(shown[kHudSet].Frame), int(splitHud), int(cinema),
                            int(menuPlaced), int(menuOpen), int(mirrorHud), mapOnWrist ? mapRect.offset.x : 0,
                            mapOnWrist ? mapRect.offset.x + mapRect.extent.width : 0);
                }
                // What someone says, in its bubble in the room (vr_dialogue.h): the bubble, its part of the HUD's
                // picture over it, and the panel ahead round that part. Between two texts the bubble alone, over the panel
                // as it is in play
                static XrCompositionLayerQuad dialogueQuads[6];
                static XrCompositionLayerColorScaleBiasKHR wordsFade{XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
                const auto page = Fast::Vr::DialogueNow(shown[kHudSet].Dialogue);
                bool dialogueShown = false;   // The panel ahead is laid out round it
                // The picture before may still be the one shown, with a page or without: the panel keeps clear of both
                const bool pageSettles = shown[kHudSet].DialoguePending;
                const auto dialogueNow = std::chrono::steady_clock::now();
                const float dialogueSeconds = std::chrono::duration<float>(dialogueNow - dialogueAt).count();
                dialogueAt = dialogueNow;
                XrSpaceLocation dialogueView{XR_TYPE_SPACE_LOCATION};
                constexpr XrSpaceLocationFlags kViewValid = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
                if ((!page.Shown && !dialogue.Change.Shown()) || !s.HudLayer.load() || cinema || menuPlaced || menuOpen || preparationPanel ||
                    hudQuad.space != viewSpace || panelWidth == 0U || panelHeight == 0U ||
                    layerCount + std::size(dialogueQuads) > std::size(layers) ||
                    x.xrLocateSpace(viewSpace, local, frame.predictedDisplayTime, &dialogueView) != XR_SUCCESS ||
                    (dialogueView.locationFlags & kViewValid) != kViewValid) {
                    dialogue.Change.Reset();
                } else {
                    const float w = static_cast<float>(panelWidth), h = static_cast<float>(panelHeight);
                    // One of the top screen's pixels, and one of the panel's, a metre away: as large to the eye as on the panel,
                    // times the player's size for it
                    float corner[2], pixel = 0.0F;
                    Fast::Vr::TopScreenOnPanel(0.0F, 0.0F, w / h, corner, &pixel);
                    const float panelUnit = hudQuad.size.width / w / std::max(0.1F, settings.HudDistance) * settings.DialogueSize;
                    const float unit = pixel * w * panelUnit;
                    const float eye[3] = {dialogueView.pose.position.x, dialogueView.pose.position.y, dialogueView.pose.position.z};
                    const float head[4] = {dialogueView.pose.orientation.x, dialogueView.pose.orientation.y, dialogueView.pose.orientation.z,
                                           dialogueView.pose.orientation.w};
                    dialogue.Update(page, Fast::Vr::LatestDialogueSpeaker(), eye, head, unit, settings.DialogueInFront, dialogueSeconds);
                    const auto& placed = dialogue.Pose;
                    const float* q = placed.Orientation;
                    // Where a part of the top screen is on the panel, in its whole pixels
                    const auto onPanel = [&](const float (&part)[4]) {
                        float from[2], to[2], one = 0.0F;
                        Fast::Vr::TopScreenOnPanel(part[0], part[1], w / h, from, &one);
                        Fast::Vr::TopScreenOnPanel(part[0] + part[2], part[1] + part[3], w / h, to, &one);
                        const int32_t left = std::clamp(static_cast<int32_t>(std::floor(from[0] * w)), 0, static_cast<int32_t>(panelWidth));
                        const int32_t top = std::clamp(static_cast<int32_t>(std::floor(from[1] * h)), 0, static_cast<int32_t>(panelHeight));
                        const int32_t right = std::clamp(static_cast<int32_t>(std::ceil(to[0] * w)), left, static_cast<int32_t>(panelWidth));
                        const int32_t bottom = std::clamp(static_cast<int32_t>(std::ceil(to[1] * h)), top, static_cast<int32_t>(panelHeight));
                        return XrRect2Di{{left, top}, {right - left, bottom - top}};
                    };
                    auto& bubble = dialogueQuads[0];
                    bubble = hudQuad;
                    bubble.space = local;
                    bubble.pose.orientation = {q[0], q[1], q[2], q[3]};
                    bubble.pose.position = {placed.Position[0], placed.Position[1], placed.Position[2]};
                    const float opacity = Fast::Vr::DialogueBackground(settings.DialogueOpacity) * dialogue.Change.Background();
                    const VkFormat format = chains[kHudSet].SourceFormat;
                    if (dialogue.Change.Shown() && !dialogue.Change.Boards() && opacity > 0.0F && format != VK_FORMAT_UNDEFINED) {
                        const float size[2] = {dialogue.Change.Size(0), dialogue.Change.Size(1)};
                        const auto differs = [](float one, float other, float step) { return std::fabs(one - other) >= step; };
                        const bool settled = dialogue.Change.Background() >= 1.0F;   // To the last step exactly
                        if (bubblePainted[2] <= 0.0F || differs(size[0], bubblePainted[0], 0.2F) || differs(size[1], bubblePainted[1], 0.2F) ||
                            differs(opacity, bubblePainted[3], settled ? 0.001F : 0.01F)) {
                            const float density = std::min({kBubbleDensity, (float(kBubbleWidth) - 2.0F * kBubbleSoft) / std::max(1.0F, size[0]),
                                                            (float(kBubbleHeight) - 2.0F * kBubbleSoft) / std::max(1.0F, size[1])});
                            const bool bgra = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
                            const bool painted = PaintPixels(session, &bubbleChain, format, kBubbleWidth, kBubbleHeight,
                                                             DialogueBubblePixels(size[0] * density, size[1] * density, density, opacity, bgra),
                                                             pool, false);
                            bubblePainted[0] = size[0], bubblePainted[1] = size[1], bubblePainted[2] = painted ? density : 0.0F;
                            bubblePainted[3] = opacity;
                            if (static bool told = false; !std::exchange(told, true) || !painted)
                                Log("the dialogue's bubble %s (%.0f x %.0f of the top screen)", painted ? "painted" : "could not be painted",
                                    size[0], size[1]);
                        }
                        if (bubblePainted[2] > 0.0F && bubbleChain.Handle != XR_NULL_HANDLE) {
                            bubble.subImage.swapchain = bubbleChain.Handle;
                            bubble.subImage.imageRect = {{0, 0}, {static_cast<int32_t>(kBubbleWidth), static_cast<int32_t>(kBubbleHeight)}};
                            const float bubbleUnit = unit / bubblePainted[2] * placed.Distance;
                            bubble.size = {static_cast<float>(kBubbleWidth) * bubbleUnit, static_cast<float>(kBubbleHeight) * bubbleUnit};
                            layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&bubble);
                        }
                    }
                    const float light = dialogue.Change.Shown() ? dialogue.Change.Words(page) : 0.0F;
                    if (const auto rect = onPanel(page.Image);
                        light > (x.ColorScaleExtension ? 0.0F : 0.5F) && rect.extent.width > 0 && rect.extent.height > 0) {
                        float middle[2], one = 0.0F;
                        Fast::Vr::TopScreenOnPanel(page.Bubble[0] + 0.5F * page.Bubble[2], page.Bubble[1] + 0.5F * page.Bubble[3], w / h,
                                                   middle, &one);
                        auto& words = dialogueQuads[1];
                        words = bubble;
                        words.subImage.swapchain = chains[kHudSet].Handle;
                        const float wordUnit = panelUnit * placed.Distance;
                        const auto place = [&](const XrRect2Di& part, const float (&centre)[2], const float (&size)[2]) {
                            words.subImage.imageRect = part;
                            words.size = {size[0] * wordUnit, size[1] * wordUnit};
                            const float at[3] = {(centre[0] - middle[0] * w) * wordUnit, (middle[1] * h - centre[1]) * wordUnit, 0.0F};
                            float moved[3];
                            Fast::Vr::Rotate(q, at, moved);
                            words.pose.position = {placed.Position[0] + moved[0], placed.Position[1] + moved[1], placed.Position[2] + moved[2]};
                        };
                        float centre[2] = {static_cast<float>(rect.offset.x) + 0.5F * static_cast<float>(rect.extent.width),
                                           static_cast<float>(rect.offset.y) + 0.5F * static_cast<float>(rect.extent.height)};
                        float size[2] = {static_cast<float>(rect.extent.width), static_cast<float>(rect.extent.height)};
                        // From the page's larger copy where the picture has one: the same place and size, more letters' pixels
                        if (const auto& fine = shown[kHudSet].Words; fine.Shown && fine.Scale > 0.0F) {
                            const auto part = fine.Rect(centre, size);
                            place(part, centre, size);
                        } else {
                            place(rect, centre, size);
                        }
                        // The picture is premultiplied: its colour fades with it
                        wordsFade.colorScale = {light, light, light, light};
                        wordsFade.colorBias = {0.0F, 0.0F, 0.0F, 0.0F};
                        if (light < 1.0F && x.ColorScaleExtension) words.next = &wordsFade;
                        layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&words);
                    }
                    // The rest of the panel ahead: above, below, left and right of the words' place
                    if (float kept[4]; (page.Shown || pageSettles) && dialogue.Change.Kept(kept)) {
                        dialogueShown = true;
                        const auto cut = onPanel(kept);
                        const int32_t wide = static_cast<int32_t>(panelWidth), high = static_cast<int32_t>(panelHeight);
                        int32_t left = cut.offset.x, top = cut.offset.y, right = left + cut.extent.width, bottom = top + cut.extent.height;
                        // ... and, while that settles, round the wrists' parts as well: from the carrots to the map's end, the A
                        // ring's top to the panel's foot
                        if (pageSettles && wristMapOn && splitHud) {
                            left = std::min(left, wide * 147 / 400), top = std::min(top, wide * 50 / 400);
                            right = std::max(right, wide * 352 / 400), bottom = high;
                        }
                        const XrRect2Di rest[4] = {{{0, 0}, {wide, top}}, {{0, bottom}, {wide, high - bottom}},
                                                   {{0, top}, {left, bottom - top}}, {{right, top}, {wide - right, bottom - top}}};
                        for (int index = 0; index < 4; ++index) {
                            const auto& rect = rest[index];
                            if (rect.extent.width <= 0 || rect.extent.height <= 0) continue;
                            auto& part = dialogueQuads[2 + index];
                            part = hudQuad;   // Straight ahead in the view's own space
                            part.subImage.imageRect = rect;
                            part.size = {hudQuad.size.width * static_cast<float>(rect.extent.width) / w,
                                         hudQuad.size.height * static_cast<float>(rect.extent.height) / h};
                            part.pose.position.x += ((static_cast<float>(rect.offset.x) + 0.5F * static_cast<float>(rect.extent.width)) / w - 0.5F) *
                                                    hudQuad.size.width;
                            part.pose.position.y += (0.5F - (static_cast<float>(rect.offset.y) + 0.5F * static_cast<float>(rect.extent.height)) / h) *
                                                    hudQuad.size.height;
                            layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&part);
                        }
                    }
                }
                // The game's own message box, on the panel (a received item's text, the Ocarina's staff, dialogue_position =
                // head): from its larger copy, in its place, and the panel round it
                static XrCompositionLayerQuad boxQuads[5];
                if (const auto& fine = shown[kHudSet].Words; dialogueShown) {
                    // Shown above
                } else if (fine.Shown && fine.Scale > 0.0F && s.HudLayer.load() && !mapOnWrist && !menuPlaced && !menuOpen &&
                           !preparationPanel && panelWidth != 0U && panelHeight != 0U && layerCount + std::size(boxQuads) <= std::size(layers)) {
                    const float w = static_cast<float>(panelWidth), h = static_cast<float>(panelHeight);
                    const float q[4] = {hudQuad.pose.orientation.x, hudQuad.pose.orientation.y, hudQuad.pose.orientation.z,
                                        hudQuad.pose.orientation.w};
                    const auto place = [&](XrCompositionLayerQuad& part, const XrRect2Di& rect, const float (&middle)[2], const float (&size)[2]) {
                        if (rect.extent.width <= 0 || rect.extent.height <= 0) return;
                        part = hudQuad;
                        part.subImage.imageRect = rect;
                        part.size = {hudQuad.size.width * size[0] / w, hudQuad.size.height * size[1] / h};
                        const float at[3] = {(middle[0] / w - 0.5F) * hudQuad.size.width, (0.5F - middle[1] / h) * hudQuad.size.height, 0.0F};
                        float out[3];
                        Fast::Vr::Rotate(q, at, out);
                        part.pose.position = {hudQuad.pose.position.x + out[0], hudQuad.pose.position.y + out[1], hudQuad.pose.position.z + out[2]};
                        layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&part);
                    };
                    const int32_t wide = static_cast<int32_t>(panelWidth), high = static_cast<int32_t>(panelHeight);
                    const int32_t left = std::clamp(static_cast<int32_t>(std::lround(fine.PanelX)), 0, wide);
                    const int32_t top = std::clamp(static_cast<int32_t>(std::lround(fine.PanelY)), 0, high);
                    const int32_t right = std::clamp(static_cast<int32_t>(std::lround(fine.PanelX + fine.Width / fine.Scale)), left, wide);
                    const int32_t bottom = std::clamp(static_cast<int32_t>(std::lround(fine.PanelY + fine.Height / fine.Scale)), top, high);
                    const XrRect2Di rest[4] = {{{0, 0}, {wide, top}}, {{0, bottom}, {wide, high - bottom}},
                                               {{0, top}, {left, bottom - top}}, {{right, top}, {wide - right, bottom - top}}};
                    float middle[2], size[2];
                    for (int index = 0; index < 4; ++index) {
                        const auto& rect = rest[index];
                        size[0] = static_cast<float>(rect.extent.width), size[1] = static_cast<float>(rect.extent.height);
                        middle[0] = static_cast<float>(rect.offset.x) + 0.5F * size[0], middle[1] = static_cast<float>(rect.offset.y) + 0.5F * size[1];
                        place(boxQuads[index], rect, middle, size);
                    }
                    const auto rect = fine.Rect(middle, size);
                    place(boxQuads[4], rect, middle, size);
                } else if ((s.HudLayer.load() || menuOpen || preparationPanel) && !mapOnWrist) {
                    layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hudQuad);
                    if (static bool told = false; preparationPanel && !std::exchange(told, true))
                        Log("the shader screen on the headset: %s, %.2f m wide (cinema %d)",
                            hudQuad.space == local ? "a theatre screen fixed in the room" : "ahead of the eyes",
                            hudQuad.size.width, int(cinema));
                } else if (s.HudLayer.load()) {
                    // The panel around those parts: above the A ring's band, between it and the map's top,
                    // left of the map down to the carrots' band, right of the map, left of the carrots
                    const int32_t w = static_cast<int32_t>(panelWidth), h = static_cast<int32_t>(panelHeight);
                    const int32_t bandTop = actionRect.offset.y, bandBottom = actionRect.offset.y + actionRect.extent.height;
                    const int32_t mapTop = mapRect.offset.y, mapLeft = mapRect.offset.x, mapRight = mapRect.offset.x + mapRect.extent.width;
                    const int32_t carrotTop = carrotRect.offset.y, carrotLeft = carrotRect.offset.x;
                    const XrRect2Di pieces[5] = {
                        {{0, 0}, {w, bandTop}},
                        {{0, bandBottom}, {w, mapTop - bandBottom}},
                        {{0, mapTop}, {mapLeft, carrotTop - mapTop}},
                        {{mapRight, mapTop}, {w - mapRight, h - mapTop}},
                        {{0, carrotTop}, {carrotLeft, h - carrotTop}}};
                    const float q[4] = {hudQuad.pose.orientation.x, hudQuad.pose.orientation.y, hudQuad.pose.orientation.z,
                                        hudQuad.pose.orientation.w};
                    for (int piece = 0; piece < 5; ++piece) {
                        const auto& rect = pieces[piece];
                        if (rect.extent.width <= 0 || rect.extent.height <= 0 || layerCount >= static_cast<uint32_t>(std::size(layers))) continue;
                        auto& part = hudPieces[piece];
                        part = hudQuad;
                        part.subImage.imageRect = rect;
                        part.size = {hudQuad.size.width * static_cast<float>(rect.extent.width) / static_cast<float>(panelWidth),
                                     hudQuad.size.height * static_cast<float>(rect.extent.height) / static_cast<float>(panelHeight)};
                        const float at[3] = {
                            ((static_cast<float>(rect.offset.x) + 0.5F * static_cast<float>(rect.extent.width)) /
                             static_cast<float>(panelWidth) - 0.5F) * hudQuad.size.width,
                            (0.5F - (static_cast<float>(rect.offset.y) + 0.5F * static_cast<float>(rect.extent.height)) /
                             static_cast<float>(panelHeight)) * hudQuad.size.height, 0.0F};
                        float out[3];
                        Fast::Vr::Rotate(q, at, out);
                        part.pose.position = {hudQuad.pose.position.x + out[0], hudQuad.pose.position.y + out[1],
                                              hudQuad.pose.position.z + out[2]};
                        layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&part);
                    }
                }
                // The native strip is already absent from all five pieces above. Keep its original
                // pixels and alpha, including the dim icons at zero. A lowered or untracked hand
                // must not hide it. The flag belongs to the HUD image actually being presented.
                if (mapOnWrist && (hudFlags & Fast::Vr::kRenderHorseStamina) != 0U &&
                    !settings.RidingStaminaWrist && s.HudLayer.load() && layerCount < std::size(layers)) {
                    carrotQuad = hudQuad;
                    carrotQuad.space = viewSpace;
                    carrotQuad.subImage.imageRect = carrotRect;
                    // Face both eyes at the chosen HUD distance, 14 degrees below centre, 15 degrees wide.
                    const float d = settings.HudDistance, width = 0.263305F * d;
                    carrotQuad.pose.orientation = {-0.121869F, 0.0F, 0.0F, 0.992546F};
                    carrotQuad.pose.position = {0.0F, -0.241922F * d, -0.970296F * d};
                    carrotQuad.size = {width, width * static_cast<float>(carrotRect.extent.height) /
                                                  static_cast<float>(carrotRect.extent.width)};
                    layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&carrotQuad);
                }
                // A name card in play: where the game draws it on the HUD panel, as big as the game's there
                // times area_name_size, about its middle
                if (!cinema && gHudOnWrists.load() && areaNameReady(false)) {
                    float place[4];
                    (void)AreaNamePlace(areaName, static_cast<float>(panelWidth), static_cast<float>(panelHeight), place);
                    const float grow = std::clamp(settings.AreaNameSize, 0.5F, 2.0F);
                    const float metre = hudQuad.size.width / static_cast<float>(std::max<uint32_t>(1U, panelWidth));
                    const float at[3] = {(place[0] / static_cast<float>(std::max<uint32_t>(1U, panelWidth)) - 0.5F) * hudQuad.size.width,
                                         (0.5F - place[1] / static_cast<float>(std::max<uint32_t>(1U, panelHeight))) * hudQuad.size.height,
                                         0.0F};
                    const float turn[4] = {hudQuad.pose.orientation.x, hudQuad.pose.orientation.y, hudQuad.pose.orientation.z,
                                           hudQuad.pose.orientation.w};
                    float moved[3];
                    Fast::Vr::Rotate(turn, at, moved);
                    XrPosef pose = hudQuad.pose;
                    pose.position = {pose.position.x + moved[0], pose.position.y + moved[1], pose.position.z + moved[2]};
                    addAreaName(hudQuad.space, pose, place[2] * metre * grow, place[3] * metre * grow);
                }
                // Where the panel is in LOCAL, for the pointers (the pause screens' ray, the menu's
                // stick pointer): one fixed in front of the eyes through the head's pose at this
                // frame's display time, a menu's fixed in the room
                if (s.HudLayer.load() || menuOpen) {
                    XrPosef pose = hudQuad.pose;
                    bool placed = hudQuad.space == local;
                    if (hudQuad.space == viewSpace) {
                        XrSpaceLocation view{XR_TYPE_SPACE_LOCATION};
                        constexpr XrSpaceLocationFlags kValid =
                            XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
                        if (x.xrLocateSpace(viewSpace, local, frame.predictedDisplayTime, &view) == XR_SUCCESS &&
                            (view.locationFlags & kValid) == kValid) {
                            const float q[4] = {view.pose.orientation.x, view.pose.orientation.y,
                                                view.pose.orientation.z, view.pose.orientation.w};
                            const float offset[3] = {pose.position.x, pose.position.y, pose.position.z};
                            const float own[4] = {pose.orientation.x, pose.orientation.y, pose.orientation.z,
                                                  pose.orientation.w};
                            float turned[3], combined[4];
                            Fast::Vr::Rotate(q, offset, turned);
                            QuatMul(q, own, combined);
                            pose.position = {view.pose.position.x + turned[0], view.pose.position.y + turned[1],
                                             view.pose.position.z + turned[2]};
                            pose.orientation = {combined[0], combined[1], combined[2], combined[3]};
                            placed = true;
                        }
                    }
                    if (placed) {
                        std::scoped_lock lock(Wrist().Mutex);
                        auto& h = Wrist().HudPanel;
                        h.Valid = h.Expanded = true;
                        h.Grid = false;
                        h.Position[0] = pose.position.x, h.Position[1] = pose.position.y, h.Position[2] = pose.position.z;
                        h.Orientation[0] = pose.orientation.x, h.Orientation[1] = pose.orientation.y;
                        h.Orientation[2] = pose.orientation.z, h.Orientation[3] = pose.orientation.w;
                        h.Size[0] = hudQuad.size.width, h.Size[1] = hudQuad.size.height;
                        h.Rect[0] = 0.0F, h.Rect[1] = 0.0F, h.Rect[2] = 400.0F, h.Rect[3] = 240.0F;
                        h.ImageWidth = 400U, h.ImageHeight = 240U;
                        h.Screen = false;
                        hudPanelPublished = true;
                    }
                }
                // First person's item wheel (Majora's Mask VR's): the image's square at the hand, or the bow's arrows
                Fast::Vr::Pose anchor;
                uint32_t wheelX = 0, wheelY = 0, wheelSide = 0;
                const bool wheel = Fast::Vr::WheelOpen(&anchor);
                if (!cinema && !menuPlaced && (wheel || Fast::Vr::ArrowPickerPose(&anchor)) &&
                    Fast::Vr::HudWheelRegion(&wheelX, &wheelY, &wheelSide) && wheelY + wheelSide <= chains[kHudSet].Height) {
                    wheelQuad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                    wheelQuad.space = local;
                    wheelQuad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    wheelQuad.subImage.swapchain = chains[kHudSet].Handle;
                    wheelQuad.subImage.imageRect = {{static_cast<int32_t>(wheelX), static_cast<int32_t>(wheelY)},
                                                    {static_cast<int32_t>(wheelSide), static_cast<int32_t>(wheelSide)}};
                    wheelQuad.subImage.imageArrayIndex = 0;
                    wheelQuad.pose.orientation = {anchor.Orientation[0], anchor.Orientation[1], anchor.Orientation[2],
                                                  anchor.Orientation[3]};
                    wheelQuad.pose.position = {anchor.Position[0], anchor.Position[1], anchor.Position[2]};
                    const float across = wheel ? Fast::Vr::kWheelQuadMetres : Fast::Vr::kArrowPickerMetres;
                    wheelQuad.size = {across, across};
                    layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&wheelQuad);
                }
            }
            bool wristShown = false;
            XrQuaternionf upright{0.0F, 0.0F, 0.0F, 1.0F};
            // The wrist panel (the left wrist, facing you): the HUD's hearts, magic, keys, A and the
            // Ocarina button, the HUD image's wrist square (the game side draws it)
            uint32_t wristX = 0, wristY = 0, wristSide = 0;
            if (!cinema && chains[kHudSet].Handle != XR_NULL_HANDLE && Fast::Vr::HudWristRegion(&wristX, &wristY, &wristSide) &&
                wristX + wristSide <= chains[kHudSet].Width && wristY + wristSide <= chains[kHudSet].Height &&
                LowerScreenPanel(session, hand, local, frame.predictedDisplayTime, shown[kLowerSet], &quad.pose, &quad.size,
                                 &upright)) {
                quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                quad.space = local;
                quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                quad.subImage.swapchain = chains[kHudSet].Handle;
                quad.subImage.imageRect = {{static_cast<int32_t>(wristX), static_cast<int32_t>(wristY)},
                                           {static_cast<int32_t>(wristSide), static_cast<int32_t>(wristSide)}};
                quad.subImage.imageArrayIndex = 0;
                quad.pose.orientation = upright;
                const float width = settings.LowerScreenWidth;
                quad.size = {width, width};
                layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
                wristShown = true;
                // The minimap by it: the HUD image's part the panel ahead leaves out, a quarter larger than
                // the panel's own pixels times vr.cfg wrist_map_size; below it by default, its top just under
                // the rupees - 0.77 of the wrist square down - or above it, left or right of it (vr.cfg wrist_map);
                // on the right wrist: placed with its panel, below.
                if (mapOnWrist && shown[kHudSet].Have && settings.WristMapOpacity > 0.01F &&
                    settings.WristMap != Fast::Vr::Settings::WristMapPlace::RightWrist) {
                    mapQuad = quad;
                    mapQuad.subImage.imageRect = mapRect;
                    const float mapOpacity = std::clamp(settings.WristMapOpacity, 0.0F, 1.0F);
                    wristMapFade.colorScale = {mapOpacity, mapOpacity, mapOpacity, mapOpacity};
                    wristMapFade.colorBias = {0.0F, 0.0F, 0.0F, 0.0F};
                    if (x.ColorScaleExtension && mapOpacity < 0.999F) mapQuad.next = &wristMapFade;
                    const float metre = 1.25F * settings.WristMapSize * width / static_cast<float>(wristSide);
                    mapQuad.size = {static_cast<float>(mapRect.extent.width) * metre, static_cast<float>(mapRect.extent.height) * metre};
                    const float q[4] = {upright.x, upright.y, upright.z, upright.w};
                    const float gap = 0.02F * width;
                    float move[3] = {0.0F, -((0.77F - 0.5F) * width + 0.5F * mapQuad.size.height), 0.0F};
                    switch (settings.WristMap) {
                    case Fast::Vr::Settings::WristMapPlace::Above: move[1] = 0.5F * width + gap + 0.5F * mapQuad.size.height; break;
                    case Fast::Vr::Settings::WristMapPlace::Left: move[0] = -(0.5F * width + gap + 0.5F * mapQuad.size.width), move[1] = 0.0F; break;
                    case Fast::Vr::Settings::WristMapPlace::Right: move[0] = 0.5F * width + gap + 0.5F * mapQuad.size.width, move[1] = 0.0F; break;
                    default: break;
                    }
                    float out[3];
                    Fast::Vr::Rotate(q, move, out);
                    mapQuad.pose.position = {quad.pose.position.x + out[0], quad.pose.position.y + out[1], quad.pose.position.z + out[2]};
                    layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&mapQuad);
                    static float loggedMap[4] = {-1.0F, -1.0F, -1.0F, -1.0F};
                    const float nowMap[4] = {static_cast<float>(settings.WristMap), settings.WristMapSize, settings.WristMapOpacity, width};
                    if (!std::equal(std::begin(nowMap), std::end(nowMap), std::begin(loggedMap))) {
                        std::copy(std::begin(nowMap), std::end(nowMap), std::begin(loggedMap));
                        Log("the wrist's minimap: %.3f x %.3f m, %.3f %.3f %.3f m from the wrist panel's middle, opacity %.2f%s",
                            mapQuad.size.width, mapQuad.size.height, move[0], move[1], move[2], settings.WristMapOpacity,
                            settings.WristMapOpacity < 0.999F && !x.ColorScaleExtension ? " (no colour scale here: solid)" : "");
                    }
                }
                std::scoped_lock lock(Wrist().Mutex);
                auto& w = Wrist().Shown;
                w.Valid = true;
                w.Expanded = true;
                w.Position[0] = quad.pose.position.x, w.Position[1] = quad.pose.position.y, w.Position[2] = quad.pose.position.z;
                w.Orientation[0] = quad.pose.orientation.x, w.Orientation[1] = quad.pose.orientation.y;
                w.Orientation[2] = quad.pose.orientation.z, w.Orientation[3] = quad.pose.orientation.w;
                w.Size[0] = quad.size.width, w.Size[1] = quad.size.height;
                // Touches in its canvas units
                w.Rect[0] = 0.0F, w.Rect[1] = 0.0F, w.Rect[2] = 240.0F, w.Rect[3] = 240.0F;
                w.ImageWidth = 240U, w.ImageHeight = 240U;
                w.Grid = false;
            }
            if (!wristShown) {
                std::scoped_lock lock(Wrist().Mutex);
                Wrist().Shown.Valid = false;
            }
            // The right wrist's panel (the A button, optional map and optional riding stamina): over the
            // right controller as the left wrist's is over the left, turned to face the eyes.
            // Placed from the right controller's aim pose, as the left wrist's panel from the left's: the grip
            // pose is tilted otherwise, and the same offset from it would put the panel far lower than the left
            // wrist's.
            const XrSpace rightWrist = hand.RightAimSpace != XR_NULL_HANDLE ? hand.RightAimSpace : hand.GripSpaces[1];
            if (mapOnWrist && shown[kHudSet].Have && rightWrist != XR_NULL_HANDLE &&
                layerCount + (settings.RidingStaminaWrist ? 4U : 3U) <= std::size(layers)) {
                XrSpaceLocation grip{XR_TYPE_SPACE_LOCATION};
                Fast::Vr::HeadState eyes;
                constexpr XrSpaceLocationFlags kPosed = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
                if (x.xrLocateSpace(rightWrist, local, frame.predictedDisplayTime, &grip) == XR_SUCCESS &&
                    (grip.locationFlags & kPosed) == kPosed && Fast::Vr::LatestHead(&eyes)) {
                    const float turn[4] = {grip.pose.orientation.x, grip.pose.orientation.y, grip.pose.orientation.z, grip.pose.orientation.w};
                    // vr.cfg wrist_right_lift: the whole display further off the wrist (+) or closer (-)
                    const float lifted[3] = {settings.LowerScreenOffset[0], settings.LowerScreenOffset[1] + settings.WristLift[1],
                                             settings.LowerScreenOffset[2]};
                    float offset[3];
                    Fast::Vr::Rotate(turn, lifted, offset);
                    const float at[3] = {grip.pose.position.x + offset[0], grip.pose.position.y + offset[1], grip.pose.position.z + offset[2]};
                    float d[3] = {eyes.Head.Position[0] - at[0], eyes.Head.Position[1] - at[1], eyes.Head.Position[2] - at[2]};
                    float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                    if (length < 1.0e-3F) d[0] = 0.0F, d[1] = 0.0F, d[2] = 1.0F, length = 1.0F;
                    float yaw[4], pitch[4], facing[4];
                    QuatAxis(0.0F, 1.0F, 0.0F, std::atan2(d[0], d[2]), yaw);
                    QuatAxis(1.0F, 0.0F, 0.0F, -std::asin(std::clamp(d[1] / length, -1.0F, 1.0F)), pitch);
                    QuatMul(yaw, pitch, facing);
                    uint32_t side = 0, sideX = 0, sideY = 0;
                    const float metre = Fast::Vr::HudWristRegion(&sideX, &sideY, &side) && side != 0U
                                            ? settings.LowerScreenWidth / static_cast<float>(side) : 0.0F;
                    // The A button prompt's own place (Settings::WristAOffset), moved in the controller's aim space
                    // with its roll about the forearm taken out: its up is the world's up as far as the forearm
                    // allows, so turning the wrist does not swing the button round the carrots. A forearm held
                    // upright (no level up across it) keeps the controller's own axes.
                    float aMoved[3];
                    {
                        const float back[3] = {0.0F, 0.0F, 1.0F};
                        float z[3], y[3];
                        Fast::Vr::Rotate(turn, back, z);
                        const float along = z[1];   // the world's up along the forearm
                        y[0] = -along * z[0], y[1] = 1.0F - along * z[1], y[2] = -along * z[2];
                        const float yLength = std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
                        if (yLength > 0.2F) {
                            y[0] /= yLength, y[1] /= yLength, y[2] /= yLength;
                            const float xAxis[3] = {y[1] * z[2] - y[2] * z[1], y[2] * z[0] - y[0] * z[2], y[0] * z[1] - y[1] * z[0]};
                            const float* o = settings.WristAOffset;
                            for (int i = 0; i < 3; ++i) aMoved[i] = xAxis[i] * o[0] + y[i] * o[1] + z[i] * o[2];
                        } else {
                            Fast::Vr::Rotate(turn, settings.WristAOffset, aMoved);
                        }
                    }
                    const float aAt[3] = {at[0] + aMoved[0], at[1] + aMoved[1], at[2] + aMoved[2]};
                    const auto placeFrom = [&](const float origin[3], XrCompositionLayerQuad& out, const XrRect2Di& rect, float down,
                                               float scale) {
                        out = XrCompositionLayerQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
                        out.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                        out.space = local;
                        out.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                        out.subImage.swapchain = chains[kHudSet].Handle;
                        out.subImage.imageRect = rect;
                        out.subImage.imageArrayIndex = 0;
                        out.size = {static_cast<float>(rect.extent.width) * metre * scale, static_cast<float>(rect.extent.height) * metre * scale};
                        const float below[3] = {0.0F, -down, 0.0F};
                        float moved[3];
                        Fast::Vr::Rotate(facing, below, moved);
                        out.pose.orientation = {facing[0], facing[1], facing[2], facing[3]};
                        out.pose.position = {origin[0] + moved[0], origin[1] + moved[1], origin[2] + moved[2]};
                        layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&out);
                    };
                    const auto place = [&](XrCompositionLayerQuad& out, const XrRect2Di& rect, float down, float scale) {
                        placeFrom(at, out, rect, down, scale);
                    };
                    if (metre > 0.0F) {
                        // The A ring with its word at the top, the carrots under it.
                        // The ring alone - x 258..284, y 50..70: the horseback bow's icon beside it, x 243..258, is left out -
                        // and its word's row under it.
                        const XrRect2Di ringRect{{actionRect.offset.x + (actionRect.extent.width * 22) / 70, actionRect.offset.y},
                                                 {(actionRect.extent.width * 26) / 70, (actionRect.extent.height * 20) / 36}};
                        const XrRect2Di wordRect{{actionRect.offset.x, ringRect.offset.y + ringRect.extent.height},
                                                 {actionRect.extent.width, actionRect.extent.height - ringRect.extent.height}};
                        const float unitHeight = metre * 1.5F;
                        const float carrotHeight = static_cast<float>(carrotRect.extent.height) * metre;
                        // Settings::WristASize: the ring and its word sized about the ring's middle
                        const float aSize = std::clamp(settings.WristASize, 0.5F, 2.0F);
                        placeFrom(aAt, actionQuad, ringRect, 0.0F, 1.5F * aSize);
                        placeFrom(aAt, actionWordQuad, wordRect,
                                  0.5F * static_cast<float>(ringRect.extent.height + wordRect.extent.height) * unitHeight * aSize,
                                  1.5F * aSize);
                        if (static float logged[4] = {0.0F, 0.0F, 0.0F, 1.0F};
                            logged[0] != settings.WristAOffset[0] || logged[1] != settings.WristAOffset[1] ||
                            logged[2] != settings.WristAOffset[2] || logged[3] != aSize) {
                            logged[0] = settings.WristAOffset[0], logged[1] = settings.WristAOffset[1];
                            logged[2] = settings.WristAOffset[2], logged[3] = aSize;
                            Log("the right wrist's A button: moved %.3f, %.3f, %.3f m, size %.2f", logged[0], logged[1], logged[2], aSize);
                        }
                        float under = (0.5F * static_cast<float>(ringRect.extent.height) + static_cast<float>(wordRect.extent.height)) * unitHeight;
                        // vr.cfg wrist_map = right_wrist: the minimap under the A button's word, the carrots under it
                        if (settings.WristMap == Fast::Vr::Settings::WristMapPlace::RightWrist && settings.WristMapOpacity > 0.01F) {
                            const float scale = 1.25F * settings.WristMapSize;
                            const float mapHeight = static_cast<float>(mapRect.extent.height) * metre * scale;
                            const float gap = 0.02F * settings.LowerScreenWidth;
                            place(mapQuad, mapRect, under + gap + 0.5F * mapHeight, scale);
                            const float mapOpacity = std::clamp(settings.WristMapOpacity, 0.0F, 1.0F);
                            wristMapFade.colorScale = {mapOpacity, mapOpacity, mapOpacity, mapOpacity};
                            wristMapFade.colorBias = {0.0F, 0.0F, 0.0F, 0.0F};
                            if (x.ColorScaleExtension && mapOpacity < 0.999F) mapQuad.next = &wristMapFade;
                            under += gap + mapHeight;
                            static float logged = -1.0F;
                            if (logged != settings.WristMapSize + 10.0F * mapOpacity) {
                                logged = settings.WristMapSize + 10.0F * mapOpacity;
                                Log("the wrist's minimap on the right wrist: %.3f x %.3f m, under the A button, opacity %.2f",
                                    mapQuad.size.width, mapQuad.size.height, mapOpacity);
                            }
                        }
                        if (settings.RidingStaminaWrist)
                            place(carrotQuad, carrotRect, under + 0.55F * carrotHeight, 1.0F);
                        (void)bowRect;   // The horseback bow's icon is not shown
                    }
                }
            }
            // The START menu's item grid (the HUD image's grid region) in front, for the pointer:
            // placed where you look when it opens, 0.75 m ahead and a little below, tipped towards you
            static bool pauseGridPlaced = false;
            static XrPosef pauseGridPose{{0.0F, 0.0F, 0.0F, 1.0F}, {0.0F, 0.0F, -0.75F}};
            static XrCompositionLayerQuad pauseQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
            uint32_t gridX = 0, gridY = 0, gridWidth = 0, gridHeight = 0;
            bool pauseGridShown = false;
            Fast::Vr::HeadState pauseHead;
            if (Fast::Vr::PauseGridShown() && chains[kHudSet].Handle != XR_NULL_HANDLE &&
                Fast::Vr::HudGridRegion(&gridX, &gridY, &gridWidth, &gridHeight) &&
                gridX + gridWidth <= chains[kHudSet].Width && gridY + gridHeight <= chains[kHudSet].Height &&
                layerCount < static_cast<uint32_t>(std::size(layers)) && Fast::Vr::LatestHead(&pauseHead)) {
                if (!pauseGridPlaced) {
                    XrPosef headPose;
                    headPose.orientation = {pauseHead.Head.Orientation[0], pauseHead.Head.Orientation[1],
                                            pauseHead.Head.Orientation[2], pauseHead.Head.Orientation[3]};
                    headPose.position = {pauseHead.Head.Position[0], pauseHead.Head.Position[1], pauseHead.Head.Position[2]};
                    pauseGridPose = theaterPose(headPose, 0.75F);
                    pauseGridPose.position.y -= 0.18F;
                    float yaw[4] = {pauseGridPose.orientation.x, pauseGridPose.orientation.y, pauseGridPose.orientation.z,
                                    pauseGridPose.orientation.w};
                    float tilt[4], turned[4];
                    QuatAxis(1.0F, 0.0F, 0.0F, 15.0F * Fast::Vr::kRadians, tilt);
                    QuatMul(yaw, tilt, turned);
                    pauseGridPose.orientation = {turned[0], turned[1], turned[2], turned[3]};
                    pauseGridPlaced = true;
                }
                pauseQuad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                pauseQuad.space = local;
                pauseQuad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                pauseQuad.subImage.swapchain = chains[kHudSet].Handle;
                pauseQuad.subImage.imageRect = {{static_cast<int32_t>(gridX), static_cast<int32_t>(gridY)},
                                                {static_cast<int32_t>(gridWidth), static_cast<int32_t>(gridHeight)}};
                pauseQuad.subImage.imageArrayIndex = 0;
                pauseQuad.pose = pauseGridPose;
                pauseQuad.size = {0.56F, 0.56F * static_cast<float>(gridHeight) / static_cast<float>(gridWidth)};
                layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&pauseQuad);
                pauseGridShown = true;
                std::scoped_lock lock(Wrist().Mutex);
                auto& g = Wrist().PauseGrid;
                g.Valid = true;
                g.Expanded = true;
                g.Position[0] = pauseQuad.pose.position.x, g.Position[1] = pauseQuad.pose.position.y;
                g.Position[2] = pauseQuad.pose.position.z;
                g.Orientation[0] = pauseQuad.pose.orientation.x, g.Orientation[1] = pauseQuad.pose.orientation.y;
                g.Orientation[2] = pauseQuad.pose.orientation.z, g.Orientation[3] = pauseQuad.pose.orientation.w;
                g.Size[0] = pauseQuad.size.width, g.Size[1] = pauseQuad.size.height;
                g.Rect[0] = 0.0F, g.Rect[1] = 0.0F, g.Rect[2] = 320.0F, g.Rect[3] = 240.0F;
                g.ImageWidth = 320U, g.ImageHeight = 240U;
                g.Grid = true;
            }
            if (!pauseGridShown) {
                pauseGridPlaced = false;
                std::scoped_lock lock(Wrist().Mutex);
                Wrist().PauseGrid.Valid = false;
            }
            // The pointer's dot, just in front of the panel it points at
            if (!hudPanelPublished) {
                std::scoped_lock lock(Wrist().Mutex);
                Wrist().HudPanel.Valid = false;
            }
            if (wristShown || pauseGridShown || hudPanelPublished) {
                float dot[3], dotTurn[4] = {0.0F, 0.0F, 0.0F, 1.0F};
                bool dotShown = false, dotOriented = false;
                {
                    std::scoped_lock lock(Wrist().Mutex);
                    dotShown = std::chrono::steady_clock::now() < Wrist().DotUntil;
                    for (int axis = 0; axis < 3; ++axis) dot[axis] = Wrist().Dot[axis];
                    dotOriented = Wrist().DotOriented;
                    for (int axis = 0; axis < 4; ++axis) dotTurn[axis] = Wrist().DotOrientation[axis];
                }
                // In the lower screen's format, or the HUD's or the picture's: lower_screen = off
                // has no lower-screen chain, and the dot was never painted
                const VkFormat dotFormat = chains[kLowerSet].SourceFormat != VK_FORMAT_UNDEFINED ? chains[kLowerSet].SourceFormat
                                         : chains[kHudSet].SourceFormat != VK_FORMAT_UNDEFINED ? chains[kHudSet].SourceFormat
                                                                                                : (*mainChain).SourceFormat;
                if (!dotPainted && dotFormat != VK_FORMAT_UNDEFINED)
                    dotPainted = PaintDot(session, &dotChain, dotFormat, pool);
                if (dotShown && dotPainted && layerCount < static_cast<uint32_t>(std::size(layers))) {
                    static XrCompositionLayerQuad dotQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
                    dotQuad.space = local;
                    dotQuad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    dotQuad.subImage.swapchain = dotChain.Handle;
                    dotQuad.subImage.imageRect = {{0, 0}, {static_cast<int32_t>(kDotSide), static_cast<int32_t>(kDotSide)}};
                    dotQuad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                    dotQuad.subImage.imageArrayIndex = 0;
                    dotQuad.pose.orientation = dotOriented ? XrQuaternionf{dotTurn[0], dotTurn[1], dotTurn[2], dotTurn[3]}
                                               : pauseGridShown ? pauseQuad.pose.orientation : quad.pose.orientation;
                    dotQuad.pose.position = {dot[0], dot[1], dot[2]};
                    // Small and round: on a panel metres away about a third of a degree
                    dotQuad.size = dotOriented ? XrExtent2Df{0.014F, 0.014F} : XrExtent2Df{0.008F, 0.008F};
                    // On the cinema's screen, further than a menu's panel: as large to the eye
                    if (menuOnScreen) {
                        const float farther = std::max(1.0F, settings.CinemaDistance / std::max(0.5F, settings.MenuDistance));
                        dotQuad.size = {dotQuad.size.width * farther, dotQuad.size.height * farther};
                    }
                    layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&dotQuad);
                }
            }
        }
        // The aim marker (SetAimMarker): at the point the item would hit, facing the eyes, a constant
        // size to the eye (about 1.8 degrees: as near or far it reads the same); the ammo count up and
        // to the right of the reticle; the hookshot's beam a thin strip from the hand to its dot,
        // turned about its length to face the eyes. Over the scene (a layer: never hidden by it).
        {
            Fast::Vr::AimMarker aim;
            Fast::Vr::HeadState eyes;
            const VkFormat aimFormat = chains[kHudSet].SourceFormat != VK_FORMAT_UNDEFINED ? chains[kHudSet].SourceFormat
                                                                                              : (*mainChain).SourceFormat;
            // The bow's and the slingshot's reticle comes in larger and fades in, shrinking to its size as it
            // does, and goes the opposite way after the shot, where it was. Timed by the headset's frames, from
            // wherever it is: a shot drawn straight after turns it back mid-fade. The hookshot's dot fades the
            // same way, out too when it is off anything the hookshot can reach.
            static Fast::Vr::AimMarker lastBowAim;
            static float aimLevel = 0.0F;
            static auto aimLevelAt = std::chrono::steady_clock::now();
            const auto aimNow = std::chrono::steady_clock::now();
            const float aimStep = std::min(0.1F, std::chrono::duration<float>(aimNow - aimLevelAt).count());
            aimLevelAt = aimNow;
            const bool aimLive = Fast::Vr::LatestAimMarker(&aim) &&
                (!aim.IsGrab() || (!s.MenuOpen.load() && !s.PanelFixed.load() && !Fast::Vr::RenderCinema() &&
                                   !Fast::Vr::HeadsetUnfocused()));
            const bool cinema = Fast::Vr::GameCinema();
            // Another kind of marker than the one fading: it starts from nothing
            if (aimLive && aim.Kind != lastBowAim.Kind) aimLevel = 0.0F;
            if (aimLive) {
                // Where the weapon of the picture shown has it. Fading out, it stays where it was last.
                float at[3];
                Fast::Vr::AimMarkerInPicture(aim, shown[kMainSet].View, at);
                std::copy_n(at, 3, aim.Position);
                lastBowAim = aim;
            }
            // An invalid offer, including an accepted grab, must disappear immediately.
            if (cinema || (!aimLive && lastBowAim.IsGrab())) aimLevel = 0.0F;
            else if (aimLive && aim.IsGrab()) aimLevel = std::min(1.0F, aimLevel + aimStep / 0.10F);
            // Weapon markers in 0.3 s, out 0.4 s
            else if (aimLive) aimLevel = std::min(1.0F, aimLevel + aimStep / 0.3F);
            else aimLevel = std::max(0.0F, aimLevel - aimStep / 0.4F);
            bool aimDrawn = false;
            if (!aimDrawn && aimLevel > 0.0F) {
                const float eased = aimLevel * aimLevel * (3.0F - 2.0F * aimLevel);
                aim = lastBowAim;
                // The count as it is now: one less as soon as the shot has gone
                if (const int ammo = Fast::Vr::LatestAimAmmo(); ammo >= 0 && aim.Ammo >= 0) aim.Ammo = ammo;
                aim.Opacity = eased;
                aim.Scale = 1.0F + 0.5F * (1.0F - eased);   // Half as large again at the start
                aimDrawn = true;
            }
            if (aimDrawn && Fast::Vr::LatestHead(&eyes)) {
                if (!aimPainted && aimFormat != VK_FORMAT_UNDEFINED) {
                    const bool bgra = aimFormat == VK_FORMAT_B8G8R8A8_SRGB || aimFormat == VK_FORMAT_B8G8R8A8_UNORM;
                    aimPainted = PaintPixels(session, &aimChain, aimFormat, kAimWidth, kAimHeight, AimPixels(bgra), pool);
                    Log("the aim marker's image %s", aimPainted ? "painted" : "could not be painted");
                }
                const float* eye = eyes.Head.Position;
                float toEye[3] = {eye[0] - aim.Position[0], eye[1] - aim.Position[1], eye[2] - aim.Position[2]};
                const float distance = std::max(0.05F, std::sqrt(toEye[0] * toEye[0] + toEye[1] * toEye[1] + toEye[2] * toEye[2]));
                float yaw[4], pitch[4], facing[4];
                QuatAxis(0.0F, 1.0F, 0.0F, std::atan2(toEye[0], toEye[2]), yaw);
                QuatAxis(1.0F, 0.0F, 0.0F, -std::asin(std::clamp(toEye[1] / distance, -1.0F, 1.0F)), pitch);
                QuatMul(yaw, pitch, facing);
                static XrCompositionLayerQuad aimQuads[6];
                // The fade in and out: the layers' colour, alpha with it - the image is premultiplied - scaled
                // by the marker's opacity; without the extension it only grows and shrinks
                static XrCompositionLayerColorScaleBiasKHR aimFade{XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
                // A compositor layer has no scene depth. Yield as either tracked
                // hand reaches across the line of sight to the indicated grip.
                if (aim.IsGrab()) {
                    for (int side = 0; side < 2; ++side) {
                        Fast::Vr::Pose hand;
                        if (!Fast::Vr::LatestRenderHand(side, &hand)) continue;
                        float delta[3], depth = 0.0F;
                        for (int i = 0; i < 3; ++i) {
                            delta[i] = hand.Position[i] - eye[i];
                            depth -= delta[i] * toEye[i] / distance;
                        }
                        if (depth < 0.05F || depth > distance + 0.06F) continue;
                        float separation2 = 0.0F;
                        for (int i = 0; i < 3; ++i) {
                            const float miss = delta[i] + depth * toEye[i] / distance;
                            separation2 += miss * miss;
                        }
                        const float clear = std::clamp((std::sqrt(separation2) - 0.045F) / 0.045F, 0.0F, 1.0F);
                        aim.Opacity *= clear;
                    }
                }
                const float opacity = std::clamp(aim.Opacity, 0.0F, 1.0F);
                aimFade.colorScale = {opacity, opacity, opacity, opacity};
                aimFade.colorBias = {0.0F, 0.0F, 0.0F, 0.0F};
                int used = 0;
                const auto add = [&](XrRect2Di rect, const float at[3], XrQuaternionf turn, XrExtent2Df size) {
                    if (!aimPainted || used >= 6 || layerCount >= static_cast<uint32_t>(std::size(layers))) return;
                    auto& q = aimQuads[used++];
                    q = XrCompositionLayerQuad{XR_TYPE_COMPOSITION_LAYER_QUAD};
                    if (x.ColorScaleExtension && opacity < 0.999F) q.next = &aimFade;
                    q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;   // Premultiplied, as the dot
                    q.space = local;
                    q.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    q.subImage.swapchain = aimChain.Handle;
                    q.subImage.imageRect = rect;
                    q.subImage.imageArrayIndex = 0;
                    q.pose.orientation = turn;
                    q.pose.position = {at[0], at[1], at[2]};
                    q.size = size;
                    layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&q);
                };
                const XrQuaternionf face{facing[0], facing[1], facing[2], facing[3]};
                if (aim.Kind == 1 && aim.Beam) {
                    const float dir[3] = {aim.Position[0] - aim.Hand[0], aim.Position[1] - aim.Hand[1], aim.Position[2] - aim.Hand[2]};
                    const float length = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                    if (length > 0.05F) {
                        const float yAxis[3] = {dir[0] / length, dir[1] / length, dir[2] / length};
                        const float middle[3] = {aim.Hand[0] + dir[0] * 0.5F, aim.Hand[1] + dir[1] * 0.5F, aim.Hand[2] + dir[2] * 0.5F};
                        float zAxis[3] = {eye[0] - middle[0], eye[1] - middle[1], eye[2] - middle[2]};
                        const float along = zAxis[0] * yAxis[0] + zAxis[1] * yAxis[1] + zAxis[2] * yAxis[2];
                        for (int axis = 0; axis < 3; ++axis) zAxis[axis] -= yAxis[axis] * along;
                        const float zLength = std::sqrt(zAxis[0] * zAxis[0] + zAxis[1] * zAxis[1] + zAxis[2] * zAxis[2]);
                        if (zLength > 1e-4F) {
                            for (float& v : zAxis) v /= zLength;
                            const float xAxis[3] = {yAxis[1] * zAxis[2] - yAxis[2] * zAxis[1], yAxis[2] * zAxis[0] - yAxis[0] * zAxis[2],
                                                    yAxis[0] * zAxis[1] - yAxis[1] * zAxis[0]};
                            add({{128, 0}, {16, 64}}, middle, QuatFromAxes(xAxis, yAxis, zAxis), {0.006F, length});
                        }
                    }
                }
                if (aim.IsGrab()) {
                    // LOCAL +Z points out of the face. Omit back faces, grazing
                    // views and room-scale lean-throughs. Use a fixed physical size.
                    const float* n = aim.Normal;
                    const float front = n[0] * toEye[0] + n[1] * toEye[1] + n[2] * toEye[2];
                    const float flat = std::hypot(n[0], n[2]);
                    if (opacity > 0.01F && flat > 0.1F && front > 0.14F * distance && distance > 0.18F && distance < 2.0F) {
                        const float right[3] = {n[2] / flat, 0.0F, -n[0] / flat};
                        const float up[3] = {n[1] * right[2], flat, -n[1] * right[0]};
                        const int cell = aim.Kind == Fast::Vr::AimMarker::Lift ? 264 : 208;
                        const float side = x.ColorScaleExtension ? 0.105F : 0.105F * (0.65F + 0.35F * opacity);
                        add({{cell, 0}, {56, 56}}, aim.Position, QuatFromAxes(right, up, n), {side, side});
                    }
                } else if (aim.Kind == 1) {
                    const float side = std::max(0.012F, distance * 0.026F) * (aim.Hit ? 1.0F : 0.6F) * aim.Scale;
                    add({{aim.Target ? 144 : 64, 0}, {64, 64}}, aim.Position, face, {side, side});
                } else {
                    const float side = std::max(0.02F, distance * 0.032F) * aim.Scale;   // The ammo with it
                    add({{0, 0}, {64, 64}}, aim.Position, face, {side, side});
                    if (aim.Ammo >= 0) {
                        const std::string number = std::to_string(std::min(aim.Ammo, 999));
                        // Rotate the number as a unit in the reticle plane. Keep all
                        // three aiming marks and their existing scale envelope intact.
                        constexpr float angle = -26.0F * 3.14159265F / 180.0F;
                        const float roll[4] = {0.0F, 0.0F, std::sin(angle * 0.5F), std::cos(angle * 0.5F)};
                        float turned[4];
                        QuatMul(facing, roll, turned);
                        const XrQuaternionf digits{turned[0], turned[1], turned[2], turned[3]};
                        const float unit = side / 64.0F;
                        // A digit cell is 42% of the sight's width, plus 10%.
                        // Both atlases use 25.8px of ink.
                        const float height = side * 0.42F * 1.10F;
                        const float step = height * Fast::Vr::AmmoAtlas::Advance / Fast::Vr::AmmoAtlas::Cell;
                        for (size_t i = 0; i < number.size(); ++i) {
                            const float advance = step * static_cast<float>(i);
                            const float local2[3] = {31.0F * unit + advance * std::cos(angle),
                                                     11.0F * unit + advance * std::sin(angle), 0.0F};
                            float moved[3];
                            Fast::Vr::Rotate(facing, local2, moved);
                            const float at[3] = {aim.Position[0] + moved[0], aim.Position[1] + moved[1], aim.Position[2] + moved[2]};
                            add({{(number[i] - '0') * 32, 64}, {32, 32}}, at, digits, {height, height});
                        }
                    }
                }
            }
        }
        // Diagnostics (TRIAEVUM_VR_BLACK_WATCH=1, with the pictures' own check in RecordCopy): what the
        // headset is handed - a frame with no picture layer, a picture far from where the head looks
        // now, a long wait for a new picture, a late frame - logged (at most 20 a 10 s) and counted
        if (static const bool watch = std::getenv("TRIAEVUM_VR_BLACK_WATCH") != nullptr; watch && frame.shouldRender) {
            static int64_t lastNew = 0, lastFrame = 0, longestWait = 0;
            static uint32_t noLayer = 0, offHead = 0, waits = 0, late = 0, logged = 0, frames = 0;
            static auto since = std::chrono::steady_clock::now();
            const int64_t now = frame.predictedDisplayTime;
            const auto& picture = shown[kMainSet];
            bool hasProjection = false;
            for (uint32_t layer = 0; layer < layerCount; ++layer)
                hasProjection = hasProjection || layers[layer] == reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection);
            ++frames;
            if (!hasProjection && !(picture.Have && picture.Cinema)) {
                ++noLayer;
                if (logged++ < 20U)
                    Log("black watch: a headset frame with no picture layer (have %d, cinema %d, %u layers)",
                        picture.Have ? 1 : 0, picture.Cinema ? 1 : 0, layerCount);
            }
            if (newPicture) {
                const int64_t gap = lastNew != 0 ? now - lastNew : 0;
                longestWait = std::max(longestWait, gap);
                if (gap > 100000000LL) {
                    ++waits;
                    if (logged++ < 20U) Log("black watch: %.0f ms without a new picture", gap / 1e6);
                }
                lastNew = now;
            }
            if (lastFrame != 0 && now - lastFrame > 3 * period) {
                ++late;
                if (logged++ < 20U) Log("black watch: %.0f ms between headset frames", (now - lastFrame) / 1e6);
            }
            lastFrame = now;
            XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
            if (hasProjection && viewSpace != XR_NULL_HANDLE &&
                x.xrLocateSpace(viewSpace, local, frame.predictedDisplayTime, &head) == XR_SUCCESS &&
                (head.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0) {
                const float* q = picture.View.Head.Orientation;
                const auto& h = head.pose.orientation;
                const float dot = std::fabs(q[0] * h.x + q[1] * h.y + q[2] * h.z + q[3] * h.w);
                const float degrees = 2.0F * std::acos(std::clamp(dot, 0.0F, 1.0F)) * 57.2958F;
                if (degrees > 25.0F || !std::isfinite(degrees)) {
                    ++offHead;
                    if (logged++ < 20U)
                        Log("black watch: the picture (frame %llu) is %.0f degrees from the head now; its fov %.2f %.2f %.2f %.2f",
                            static_cast<unsigned long long>(picture.Frame), degrees, picture.View.Frustum.Left,
                            picture.View.Frustum.Right, picture.View.Frustum.Up, picture.View.Frustum.Down);
                }
            }
            if (std::chrono::steady_clock::now() - since >= std::chrono::seconds(10)) {
                Log("black watch: %u headset frames in 10 s: %u without a picture layer, %u with a picture over 25 degrees "
                    "off, %u waits over 100 ms for a new picture (longest %.0f ms), %u late frames",
                    frames, noLayer, offHead, waits, longestWait / 1e6, late);
                frames = noLayer = offHead = waits = late = logged = 0;
                longestWait = 0;
                since = std::chrono::steady_clock::now();
            }
        }
        // The curtain (Fast::Vr::SetCurtain) over every layer, and the menu panel's fade on its own: each layer's colour
        // scaled by the layer (XR_KHR_composition_layer_color_scale_bias) - a scale already on a layer (the name card's
        // fade, the darkness under the ground) multiplied, its own value put back after the frame. Even in brightness:
        // the level is taken as the share of the light seen (the scale applies to linear light: keep^2.2). Without the
        // extension, no layer at all once the curtain is mostly closed - the headset's black.
        struct ScaleUndo {
            XrCompositionLayerBaseHeader* Layer;
            const void* Next;
            XrCompositionLayerColorScaleBiasKHR* Scale;
            XrColor4f Was;
        };
        ScaleUndo scaleUndo[std::size(layers)];
        uint32_t scaleUndone = 0U;
        {
            static XrCompositionLayerColorScaleBiasKHR curtainScale[std::size(layers)];
            const float curtain = Fast::Vr::CurtainLevel();
            const float keep = std::pow(1.0F - curtain, 2.2F);
            const auto* panelLayer = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hudQuad);
            const float panelFade = menuPlaced && placedForMenu ? panelAlpha : 1.0F;
            static float curtainLogged = 0.0F;
            if ((curtain > 0.001F) != (curtainLogged > 0.001F) || (curtain >= 0.999F) != (curtainLogged >= 0.999F))
                Log("the curtain %s (%.2f)", curtain >= 0.999F ? "closed: black" : curtain > 0.001F ? "moving" : "open", curtain);
            curtainLogged = curtain;
            if (!x.ColorScaleExtension) {
                if (curtain > 0.5F) layerCount = 0;
            } else {
                for (uint32_t index = 0; index < layerCount; ++index) {
                    const bool panel = layers[index] == panelLayer;
                    const float rgb = keep * (panel ? panelFade : 1.0F), alpha = panel ? panelFade : 1.0F;
                    if (rgb >= 0.999F && alpha >= 0.999F) continue;
                    auto* layer = const_cast<XrCompositionLayerBaseHeader*>(layers[index]);
                    XrCompositionLayerColorScaleBiasKHR* existing = nullptr;
                    for (auto* next = static_cast<const XrBaseInStructure*>(layer->next); next != nullptr; next = next->next)
                        if (next->type == XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR)
                            existing = reinterpret_cast<XrCompositionLayerColorScaleBiasKHR*>(const_cast<XrBaseInStructure*>(next));
                    bool shared = false;   // One scale on several layers (the HUD's pieces): multiplied once
                    for (uint32_t undo = 0; undo < scaleUndone; ++undo) shared = shared || (existing != nullptr && scaleUndo[undo].Scale == existing);
                    if (existing != nullptr) {
                        if (shared) continue;
                        scaleUndo[scaleUndone++] = {nullptr, nullptr, existing, existing->colorScale};
                        existing->colorScale = {existing->colorScale.r * rgb, existing->colorScale.g * rgb, existing->colorScale.b * rgb,
                                                existing->colorScale.a * alpha};
                    } else {
                        auto& scale = curtainScale[index];
                        scale = {XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
                        scale.colorScale = {rgb, rgb, rgb, alpha};
                        scale.colorBias = {0.0F, 0.0F, 0.0F, 0.0F};
                        scale.next = layer->next;
                        scaleUndo[scaleUndone++] = {layer, layer->next, nullptr, {}};
                        layer->next = &scale;
                    }
                }
            }
        }
        // The HUD image's layers - the menus, the dialogue, the wheels, the wrist: lettering. The headset filters each as it
        // needs where it is: evened out where it is finer than the display, sharpened where it is coarser, neither
        // where it is about the same
        XrCompositionLayerSettingsFB lettering[std::size(layers)];
        XrCompositionLayerBaseHeader* lettered[std::size(layers)];
        uint32_t letteredCount = 0;
        for (uint32_t index = 0; x.AutoFilterExtension && chains[kHudSet].Handle != XR_NULL_HANDLE && index < layerCount; ++index) {
            if (layers[index]->type != XR_TYPE_COMPOSITION_LAYER_QUAD ||
                reinterpret_cast<const XrCompositionLayerQuad*>(layers[index])->subImage.swapchain != chains[kHudSet].Handle)
                continue;
            auto* layer = const_cast<XrCompositionLayerBaseHeader*>(layers[index]);
            auto& filter = lettering[letteredCount];
            filter = {XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB};
            filter.next = layer->next;
            filter.layerFlags = XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SUPER_SAMPLING_BIT_FB |
                                XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SHARPENING_BIT_FB |
                                XR_COMPOSITION_LAYER_SETTINGS_AUTO_LAYER_FILTER_BIT_META;
            layer->next = &filter;
            lettered[letteredCount++] = layer;
        }
        XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
        endInfo.displayTime = frame.predictedDisplayTime;
        endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        endInfo.layerCount = layerCount;
        endInfo.layers = layerCount != 0 ? layers : nullptr;
        result = x.xrEndFrame(session, &endInfo);
        for (uint32_t index = 0; index < letteredCount; ++index) lettered[index]->next = const_cast<void*>(lettering[index].next);
        for (uint32_t undo = 0; undo < scaleUndone; ++undo) {   // The layers' own chains and scales as they were
            if (scaleUndo[undo].Layer != nullptr) scaleUndo[undo].Layer->next = scaleUndo[undo].Next;
            if (scaleUndo[undo].Scale != nullptr) scaleUndo[undo].Scale->colorScale = scaleUndo[undo].Was;
        }
        queueLock.unlock();
        if (result != XR_SUCCESS) {
            static bool reported = false;
            if (!reported) Log("xrEndFrame failed (%s)", XrError(result)), reported = true;
            // Refused with Application SpaceWarp's layers on: off for the session, as in TimeSplitters 2 VR
            if (warpChainedNow && !x.SpaceWarpDead.exchange(true)) {
                s.SpaceWarpRateHz.store(0U);
                Log("Application SpaceWarp: off for this session (the runtime refused a frame with its layers: %s)",
                    XrError(result));
            }
        }
        // The refreshes skipped since the last frame (its predicted display time a whole period or
        // more beyond the one after it, or two with Application SpaceWarp's wake-ups): this frame or the
        // last came late
        static int64_t lastDisplay = 0;
        uint32_t skipped = 0U, refreshesSince = refreshesThisWake;
        if (lastDisplay != 0 && period > 0 && frame.predictedDisplayTime > lastDisplay) {
            const int64_t periods = (frame.predictedDisplayTime - lastDisplay + period / 2) / period;
            refreshesSince = static_cast<uint32_t>(std::clamp<int64_t>(periods, 1, 1000));
            skipped = periods > refreshesThisWake ? static_cast<uint32_t>(std::min<int64_t>(periods - refreshesThisWake, 1000))
                                                  : 0U;
        }
        lastDisplay = frame.predictedDisplayTime;
        // Application SpaceWarp's guards. After a frame with its layers the next wake-up should come two
        // refreshes later: one refresh later is the runtime not making the other frame - over half of 120 such
        // frames, off for the session (TimeSplitters 2 VR's guard). And a picture for every second refresh of first-person
        // play: under 90% of that two seconds running (five while dynamic resolution can still draw smaller), the
        // headset's next lower rate (warpRates), and only at the lowest paused for 30 s (even pacing takes over
        // meanwhile); back up a rate once the GPU's time fits it (warpUpWait).
        if (x.SpaceWarpExtension) {
            if (warpChainedLast) {
                ++warpGuardChained;
                if (refreshesSince < 2U) ++warpGuardEarly, ++warpEarly;
                if (warpGuardChained >= 120U) {
                    if (warpGuardEarly * 2U > warpGuardChained && !x.SpaceWarpDead.exchange(true)) {
                        s.SpaceWarpRateHz.store(0U);
                        Log("Application SpaceWarp: off for this session (%u of %u frames with its layers were followed "
                            "a single refresh later: the runtime is not making the other frames)",
                            warpGuardEarly, warpGuardChained);
                    }
                    warpGuardChained = warpGuardEarly = 0U;
                }
            }
            warpChainedLast = warpChainedNow;
            if (warpChainedNow) ++warpChained;
            if (refreshesThisWake == 2U) ++warpTwice;
            // Include the five seconds excluded by the rate guard, keeping menus separate.
            if (warpPlay) {
                playRefreshes += refreshesSince;
                playFresh += newPicture ? 1U : 0U;
                playSkipped += skipped;
            }
            if (warpPanel) panelRefreshes += refreshesSince;
            if (warpCounted) {
                warpSecondRefreshes += refreshesSince;
                warpSecondPictures += newPicture ? 1U : 0U;
            }
            if (wakeTime - warpSecondStart >= std::chrono::seconds(1)) {
                const uint32_t wanted = warpSecondRefreshes / 2U;
                const bool shortSecond = wanted >= 10U && warpSecondPictures * 10U < wanted * 9U;
                // A second within 5 s of a scene change - loading, its pipelines - is not counted either way: a load
                // would otherwise set off a step down to a lower rate.
                const bool nearSceneChange =
                    wakeTime.time_since_epoch().count() - Fast::Vr::gSceneChangeNs.load() < 5000000000LL;
                const int scene = Fast::Vr::gPacingScene.load(std::memory_order_relaxed);
                const auto guest = Fast::Vr::gGuestUs.Take(), eyes = Fast::Vr::gEyesUs.Take();
                const auto gpu = Fast::Vr::gGpuUs.Take(), turn = Fast::Vr::gTurnUs.Take();
                const auto draws = Fast::Vr::gDrawPeak.Take();
                if (scene != lastScene || nearSceneChange) arrivalSeconds = 5U;
                if (playRefreshes && (arrivalSeconds || playFresh * 2U + 2U < playRefreshes || panelRefreshes)) {
                    Log("area pacing scene %d -> %d, entry %d, play %u fresh / %u refreshes at %.1f Hz, "
                        "%u skipped, panel %u refreshes, end scale level %d, window peaks game %.1f ms, "
                        "eyes %.1f ms, GPU %.1f ms, submit to done %.1f ms, %u draws",
                        lastScene, scene, arrivalSeconds != 0U, playFresh, playRefreshes, warpHzNow,
                        playSkipped, panelRefreshes, Fast::Vr::gPictureLevelDrawn.load(std::memory_order_relaxed),
                        guest * 0.001, eyes * 0.001, gpu * 0.001, turn * 0.001, draws);
                    if (arrivalSeconds) --arrivalSeconds;
                }
                lastScene = scene;
                playRefreshes = playFresh = panelRefreshes = playSkipped = 0U;
                if (!nearSceneChange) warpShortSeconds = shortSecond ? warpShortSeconds + 1U : 0U;
                warpShort += shortSecond ? 1U : 0U;
                // Dynamic resolution still able to draw smaller: a few more seconds for it before a step
                bool resolutionCanGive = false;
                float floorMs = Fast::Vr::gGpuBusyMs.load();   // The GPU's time on a picture as small as allowed
                if (const auto& settings = Fast::Vr::CurrentSettings(); settings.DynamicResolution) {
                    const int floor = Fast::Vr::PictureScaleControl::FloorLevel(settings.DynamicResolutionMin);
                    std::scoped_lock scaleLock(Fast::Vr::gPictureScaleMutex);
                    resolutionCanGive = Fast::Vr::gPictureScale.Level() < floor;
                    if (Fast::Vr::gPictureScale.WholeMs() > 0.0F)
                        floorMs = Fast::Vr::gPictureScale.WholeMs() * Fast::Vr::PictureScaleControl::Cost(floor);
                }
                const auto changeRate = [&](float hz, bool up) {
                    if (x.RequestDisplayRefreshRate(session, hz) != XR_SUCCESS) return false;
                    warpHzNow = hz;
                    s.SpaceWarpRateHz.store(static_cast<uint32_t>(std::lround(hz)));
                    warpRateChangedAt = wakeTime;
                    warpSteppedUp = up;
                    warpShortSeconds = 0U;
                    warpGuardChained = warpGuardEarly = 0U;
                    displayPeriod = 0;
                    warpRateReads = 180U;
                    ++warpSteps;
                    return true;
                };
                const auto lower = std::find_if(warpRates.begin(), warpRates.end(),
                                                [&](float rate) { return rate < warpHzNow - 0.5F; });
                // The resolution test holds the rate (no step down, up or pause) and counts the seconds
                if (Fast::Vr::ResolutionTestRunning()) {
                    warpShortSeconds = 0U;
                    Fast::Vr::ResolutionTestSecond(warpSecondPictures, wanted);
                // The asked rate is held (vr.cfg spacewarp): short seconds are counted and logged, but the
                // headset's rate is not stepped down nor SpaceWarp paused. A step changes the headset's refresh
                // (a visible blip of its own), and after an area's first seconds - its load, first draws and
                // name card - the asked rate is kept again. TRIAEVUM_VR_SPACEWARP_STEPS=1: the steps down to
                // 90, 80 and 72 Hz instead.
                } else if (!warpStepsDown && warpShortSeconds >= 4U && warpUsable) {
                    if (warpShortSeconds == 4U)
                        Log("Application SpaceWarp: %.0f Hz held (%u pictures in the last second, %u wanted; the GPU "
                            "%.1f ms a picture; 4 short seconds running)",
                            warpHzNow, warpSecondPictures, wanted, Fast::Vr::gGpuBusyMs.load());
                // 4 short seconds running before a step - a hitch or two is not a rate the game can't keep
                } else if (warpShortSeconds >= 4U && warpUsable && !(resolutionCanGive && warpShortSeconds < 6U)) {
                    const float from = warpHzNow;
                    // An up taken back within a minute: twice the wait before the next
                    if (warpSteppedUp && wakeTime - warpRateChangedAt < std::chrono::seconds(60))
                        warpUpWait = std::min(warpUpWait * 2, std::chrono::seconds(60));
                    if (lower != warpRates.end() && changeRate(*lower, false)) {
                        Log("Application SpaceWarp: %.0f Hz not kept (%u pictures in the last second, %u wanted; the GPU "
                            "%.1f ms a picture) - down to %.0f Hz, the game drawing %.0f a second",
                            from, warpSecondPictures, wanted, Fast::Vr::gGpuBusyMs.load(), warpHzNow, warpHzNow / 2.0F);
                    } else {
                        warpPausedUntil = wakeTime + std::chrono::seconds(30);
                        warpShortSeconds = 0U;
                        ++warpPauses;
                        Log("Application SpaceWarp: paused for 30 s (%u pictures in the last second, %u wanted - a "
                            "picture for every second refresh is not being kept at %.0f Hz, its lowest)",
                            warpSecondPictures, wanted, warpHzNow);
                    }
                } else if (warpUsable && !shortSecond && !warpRates.empty() && warpHzNow < warpRates.front() - 0.5F &&
                           wakeTime - warpRateChangedAt >= warpUpWait &&
                           wakeTime.time_since_epoch().count() - Fast::Vr::gSceneChangeNs.load() >= 5000000000LL) {
                    // A step back up when a picture as small as allowed would fit the faster rate's budget with
                    // room (as dynamic resolution's own step up: under 0.84 of it)
                    float faster = warpRates.front();
                    for (const float rate : warpRates)
                        if (rate > warpHzNow + 0.5F) faster = rate;   // The next one up: rates go fastest first
                    const float budget = (2000.0F / faster - 2.0F) / 1.2F;
                    if (floorMs > 0.0F && floorMs < 0.84F * budget) {
                        const float from = warpHzNow;
                        if (changeRate(faster, true))
                            Log("Application SpaceWarp: room for %.0f Hz again (the GPU %.1f ms a picture at its smallest, "
                                "%.1f allowed) - up from %.0f Hz", faster, floorMs, budget, from);
                    }
                }
                warpSecondRefreshes = warpSecondPictures = 0U;
                warpSecondStart = wakeTime;
            }
        }
        // Even pacing stands aside while Application SpaceWarp is in use: two refreshes a picture, exactly
        if (frame.shouldRender && !warpUsable) Fast::Vr::UpdateAdaptiveRate(newPicture, period, skipped);
        // A ten-second mean hides a short Light Arrow burst. Sample by game-thread time
        // (a submitted picture can trail the game), without resetting the normal counters.
        {
            using Fast::Vr::GanonPhase;
            struct Sample {
                GanonPhase Phase = GanonPhase::None;
                uint32_t Fresh = 0, Refreshes = 0, Missed = 0, Held = 0, Longest = 0;
                int64_t Duration = 0;
                float MinScale = 1.0F;
            };
            static Sample sample;
            const auto phase = frame.shouldRender ? Fast::Vr::gGanonPhase.load(std::memory_order_relaxed)
                                                  : GanonPhase::None;
            if (phase != sample.Phase) {
                if (sample.Duration > 0) {
                    constexpr const char* names[] = {"none", "burst", "fall", "grounded", "recovery"};
                    Log("Ganondorf Light Arrow %s: %.3f s, %u fresh / %u refreshes (%.1f/s), %u skipped, "
                        "longest interval %u refreshes, lowest draw scale %.0f%%",
                        names[static_cast<unsigned>(sample.Phase)], sample.Duration * 1e-9,
                        sample.Fresh, sample.Refreshes, sample.Fresh * 1e9 / sample.Duration, sample.Missed,
                        sample.Longest, sample.MinScale * 100.0F);
                }
                sample = {};
                sample.Phase = phase;
            }
            if (phase != GanonPhase::None && period > 0) {
                sample.Duration += period * refreshesSince;
                sample.Refreshes += refreshesSince;
                sample.Missed += skipped;
                sample.Held += refreshesSince;
                sample.Longest = std::max(sample.Longest, sample.Held);
                if (newPicture) {
                    ++sample.Fresh;
                    sample.Held = 0;
                }
                const int level = Fast::Vr::gPictureLevelDrawn.load(std::memory_order_relaxed);
                if (level >= 0 && level < Fast::Vr::kPictureScaleCount)
                    sample.MinScale = std::min(sample.MinScale, Fast::Vr::kPictureScales[level]);
            }
        }

        // The cadence: how many headset frames each picture was shown for (1, 2, 3, 4, 5 or more) - an
        // even rate is all in one column
        static uint32_t cadence[5] = {}, heldFor = 0U;
        heldFor += refreshesThisWake + skipped;
        if (newPicture) {
            ++cadence[std::min(heldFor, 5U) - 1U];
            heldFor = 0U;
        }
        if ((periods + refreshesThisWake) * period >= 10000000000LL) {
            uint32_t gpuCount = 0U;
            double busy = 0.0, busyMax = 0.0, turn = 0.0, turnMax = 0.0;
            if (TakeGpuWatch(&gpuCount, &busy, &busyMax, &turn, &turnMax))
                Log("GPU per picture (its drawing's submission; the headset's copy is another, not timed): %u in 10 s, busy %.1f ms "
                    "mean, %.1f longest; submit to done %.1f ms mean, %.1f longest", gpuCount, busy, busyMax, turn, turnMax);
            Log("pictures shown for 1 / 2 / 3 / 4 / 5+ headset frames: %u / %u / %u / %u / %u", cadence[0], cadence[1], cadence[2],
                cadence[3], cadence[4]);
            if (Fast::Vr::CurrentSettings().DynamicResolution) {
                Fast::Vr::PictureScaleControl::Counts counts;
                int level = 0;
                float whole = 0.0F;
                {
                    std::scoped_lock scaleLock(Fast::Vr::gPictureScaleMutex);
                    counts = Fast::Vr::gPictureScale.TakeCounts();
                    level = Fast::Vr::gPictureScale.Level();
                    whole = Fast::Vr::gPictureScale.WholeMs();
                }
                if (counts.Pictures != 0U)
                    Log("dynamic resolution: scale %.2f now, %.2f on average, %.2f the least; %u steps down (%u at once), "
                        "%u up; a whole picture would take the GPU %.1f ms",
                        Fast::Vr::kPictureScales[level], counts.ScaleSum / static_cast<float>(counts.Pictures), counts.Least,
                        counts.Downs, counts.AtOnce, counts.Ups, whole);
            }
            if (const uint32_t changes = gLatchChanges.exchange(0U); changes != 0U)
                Log("picture latch: shown %u headset frames after its submit; that number changed %u times in 10 s",
                    gLatchFrames.load(), changes);
            if (x.SpaceWarpExtension) {
                Log("Application SpaceWarp (%s): %u frames with its layers in 10 s, %u wake-ups two refreshes apart "
                    "(the period reported doubled on %u), %u wake-ups a single refresh after one with its layers, %u "
                    "seconds short of pictures, %u pauses; the display %.1f Hz, SpaceWarp's rate %.0f Hz (%u changes)",
                    x.SpaceWarpDead.load() ? "off for the session"
                    : wakeTime < warpPausedUntil ? "paused"
                                                 : "on",
                    warpChained, warpTwice, warpDoubled, warpEarly, warpShort, warpPauses,
                    displayPeriod > 0 ? 1e9 / static_cast<double>(displayPeriod) : 0.0, warpHzNow, warpSteps);
                warpChained = warpTwice = warpDoubled = warpEarly = warpShort = warpPauses = warpSteps = 0U;
            }
            for (uint32_t& count : cadence) count = 0U;
        }
        if ((periods += refreshesThisWake) * period >= 10000000000LL) {   // the 10-second line
            Log("%u frames shown in %u headset periods (%.1f/s), camera to headset %.1f ms, drawing to headset %.1f ms; "
                "pictures shown %u headset frames after the one they were submitted in (%s, %.1f ms into it)",
                shownFrames, periods, shownFrames / (periods * (period / 1e9)), latency / 1e6, renderLatency / 1e6,
                gLatchFrames.load(), Fast::Vr::SubmitBeforeHeadsetWait() ? "submitted before the wait" : "after the wait",
                Fast::Vr::gSubmitAfterTickMs.load());
            periods = 0, shownFrames = 0;
        }
    }
    s.Running.store(false);
    // The slots for pictures drawn straight into headset images go with the session. The renderer may be
    // drawing into one: it is told (the copies from now on) and given a moment to let go - not when it
    // is the renderer that ends the session (Shutdown, which let go first and waits for this thread).
    {
        bool inUse = false;
        {
            std::scoped_lock lock(x.HeldMutex);
            x.DirectFailed = true;
            inUse = x.DirectInUse;
        }
        x.DirectGeneration.fetch_add(1U);
        for (int tries = 0; inUse && tries < 150 && !x.Stop.load(); ++tries) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            std::scoped_lock lock(x.HeldMutex);
            inUse = x.DirectInUse;
        }
        XrSwapchain slots[XrState::kDirectSlots] = {};
        std::vector<XrSwapchain> warpSlots;
        {
            std::scoped_lock lock(x.HeldMutex);
            for (int index = 0; index < XrState::kDirectSlots; ++index) {
                slots[index] = x.Direct[index].Handle;
                x.Direct[index] = {};
                warpSlots.insert(warpSlots.end(), std::begin(x.WarpSlots[index].Handles), std::end(x.WarpSlots[index].Handles));
                x.WarpSlots[index] = {};
            }
            x.DirectImages.clear();
            x.DirectMade = false;
            x.DirectLatest = x.DirectDrawing = -1;
        }
        for (XrSwapchain slot : slots)
            if (slot != XR_NULL_HANDLE) x.xrDestroySwapchain(slot);
        for (XrSwapchain slot : warpSlots)
            if (slot != XR_NULL_HANDLE) x.xrDestroySwapchain(slot);
    }
    std::unique_lock teardownLock(x.QueueMutex, std::defer_lock);
    if (!x.DeviceLost.load()) {
        teardownLock.lock();
        vkQueueWaitIdle(x.Queue);
    }
    for (auto& chain : chains)
        if (chain.Handle != XR_NULL_HANDLE) x.xrDestroySwapchain(chain.Handle);
    if (dotChain.Handle != XR_NULL_HANDLE) x.xrDestroySwapchain(dotChain.Handle);
    if (areaNameChain.Handle != XR_NULL_HANDLE) x.xrDestroySwapchain(areaNameChain.Handle);
    if (sideCardsChain.Handle != XR_NULL_HANDLE) x.xrDestroySwapchain(sideCardsChain.Handle);
    if (bubbleChain.Handle != XR_NULL_HANDLE) x.xrDestroySwapchain(bubbleChain.Handle);
    if (aimChain.Handle != XR_NULL_HANDLE) x.xrDestroySwapchain(aimChain.Handle);
    for (int eye = 0; eye < 2; ++eye) {
        if (warpMotion[eye].Handle != XR_NULL_HANDLE) x.xrDestroySwapchain(warpMotion[eye].Handle);
        if (warpDepth[eye].Handle != XR_NULL_HANDLE) x.xrDestroySwapchain(warpDepth[eye].Handle);
    }
    s.SpaceWarpPacing.store(false);
    s.SpaceWarpRateHz.store(0U);
    if (Snapshot().Image != VK_NULL_HANDLE) {
        vkDestroyImage(x.Device, Snapshot().Image, nullptr);
        vkFreeMemory(x.Device, Snapshot().Memory, nullptr);
        Snapshot() = {};
    }
    for (auto& ring : rings) {
        for (auto fence : ring.Fences) vkDestroyFence(x.Device, fence, nullptr);
        for (auto entryPool : ring.Pools)
            if (entryPool != VK_NULL_HANDLE) vkDestroyCommandPool(x.Device, entryPool, nullptr);
        if (ring.CachePool != VK_NULL_HANDLE) vkDestroyCommandPool(x.Device, ring.CachePool, nullptr);
        DestroyCopyStage(&ring);
    }
    vkDestroyCommandPool(x.Device, pool, nullptr);
    if (hand.Space != XR_NULL_HANDLE) x.xrDestroySpace(hand.Space);
    for (auto space : hand.GripSpaces)
        if (space != XR_NULL_HANDLE) x.xrDestroySpace(space);
    if (hand.RightAimSpace != XR_NULL_HANDLE) x.xrDestroySpace(hand.RightAimSpace);
    if (hand.Set != XR_NULL_HANDLE) x.xrDestroyActionSet(hand.Set);
    if (viewSpace != XR_NULL_HANDLE) x.xrDestroySpace(viewSpace);
    if (stageSpace != XR_NULL_HANDLE) x.xrDestroySpace(stageSpace);
    x.xrDestroySpace(local);
    x.xrDestroySession(session);
    Log("session ended");
}

uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags flags) {
    const auto& properties = X().MemoryProperties;
    for (uint32_t index = 0; index < properties.memoryTypeCount; ++index)
        if ((bits & (1U << index)) != 0 && (properties.memoryTypes[index].propertyFlags & flags) == flags)
            return index;
    return UINT32_MAX;
}

bool CreateHeld(HeldImage* held, VkFormat format, uint32_t width, uint32_t height) {
    auto& x = X();
    x.CopyGeneration.fetch_add(1U);
    VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = format;
    imageInfo.extent = {width, height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(x.Device, &imageInfo, nullptr, &held->Image) != VK_SUCCESS) {
        held->Image = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(x.Device, held->Image, &requirements);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (allocation.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(x.Device, &allocation, nullptr, &held->Memory) != VK_SUCCESS ||
        vkBindImageMemory(x.Device, held->Image, held->Memory, 0) != VK_SUCCESS) {
        vkDestroyImage(x.Device, held->Image, nullptr);
        if (held->Memory != VK_NULL_HANDLE) vkFreeMemory(x.Device, held->Memory, nullptr);
        held->Image = VK_NULL_HANDLE, held->Memory = VK_NULL_HANDLE;
        return false;
    }
    held->Width = width, held->Height = height, held->Format = format, held->Frame = 0;
    return true;
}

// GPU time per picture, measured on the device. A picture's frame submission
// signals one timeline value; a thread of its own waits for each value in turn and stamps when the GPU
// reached it. Busy time = done - max(submitted, the one before it done): what the GPU spent on that
// submission alone, not the time it queued behind the last. One picture is this submission plus the
// headset thread's copy of it into the headset's image (a separate, smaller submission, not timed
// here): this figure is the picture's own drawing - eyes, HUD, the game-frame pass, scanout, the copy
// to the held image.
struct GpuWatchState {
    std::mutex Mutex;
    static constexpr uint32_t kRing = 64;
    uint64_t Value[kRing] = {};
    std::chrono::steady_clock::time_point Submitted[kRing] = {};
    uint64_t Tick[kRing] = {};     // the headset frame it was submitted in (PictureDue)
    int Level[kRing] = {};         // dynamic resolution: the level its picture was drawn at (-1: not the eyes')
    // The ten seconds' sums: read and cleared by the headset thread's line
    uint32_t Count = 0;
    double BusySum = 0.0, BusyMax = 0.0, TurnSum = 0.0, TurnMax = 0.0;
    std::thread Thread;
    std::atomic<bool> Stop{false};
};
GpuWatchState& GpuWatch() {
    static GpuWatchState state;
    return state;
}
void GpuWatchSubmitted(uint64_t value) {
    auto& w = GpuWatch();
    uint64_t tick = 0U;
    std::chrono::steady_clock::time_point tickAt{};
    {
        std::scoped_lock tickLock(Fast::Vr::S().FrameTickMutex);
        tick = Fast::Vr::S().FrameTicks;
        tickAt = Fast::Vr::S().FrameTickAt;
    }
    const auto now = std::chrono::steady_clock::now();
    const bool eyes = Fast::Vr::gPictureIsEyes.exchange(false);
    // PictureDue's allowance for the time between the frame's start and the submit: under 100 ms, the
    // eyes' pictures only
    if (eyes && tickAt != std::chrono::steady_clock::time_point{}) {
        const float after = std::chrono::duration<float, std::milli>(now - tickAt).count();
        if (after >= 0.0F && after < 100.0F) {
            const float before = Fast::Vr::gSubmitAfterTickMs.load();
            Fast::Vr::gSubmitAfterTickMs.store(before <= 0.0F ? after : before + (after - before) * 0.1F);
        }
    }
    std::scoped_lock lock(w.Mutex);
    w.Value[value % GpuWatchState::kRing] = value;
    w.Tick[value % GpuWatchState::kRing] = tick;
    w.Level[value % GpuWatchState::kRing] = eyes ? Fast::Vr::gPictureLevelDrawn.load() : -1;
    w.Submitted[value % GpuWatchState::kRing] = now;
}
void GpuWatchLoop();
void StartGpuWatch() {
    auto& w = GpuWatch();
    if (w.Thread.joinable()) return;
    w.Stop.store(false);
    w.Thread = std::thread(GpuWatchLoop);
}
void StopGpuWatch() {
    auto& w = GpuWatch();
    w.Stop.store(true);
    if (w.Thread.joinable()) w.Thread.join();
}
// True: the ten seconds' figures - pictures, mean and longest GPU busy time, mean and longest time
// from the submit to done - in milliseconds
bool TakeGpuWatch(uint32_t* count, double* busy, double* busyMax, double* turn, double* turnMax) {
    auto& w = GpuWatch();
    std::scoped_lock lock(w.Mutex);
    *count = w.Count;
    *busy = w.Count != 0U ? w.BusySum / w.Count : 0.0, *busyMax = w.BusyMax;
    *turn = w.Count != 0U ? w.TurnSum / w.Count : 0.0, *turnMax = w.TurnMax;
    w.Count = 0U, w.BusySum = w.BusyMax = w.TurnSum = w.TurnMax = 0.0;
    return *count != 0U;
}

// Each picture on its own tick. Shown as soon as the GPU has it, a picture a little quicker or slower
// lands a headset frame early or late, two meet in one frame, one of them is never shown, and even
// pacing steps down although the GPU's time is well inside the interval between pictures. With
// pictures paced to a share of the headset's rate, a picture is shown a fixed number of headset
// frames after the one it was submitted in - counted in the headset's own frames, so no picture
// lands a frame early or late by a millisecond (a wait measured in time does). That number is
// what the GPU's time on a picture needs, at least 2 and at most a picture's own share of frames; it rises
// at once and falls only once there has been time to spare for a while (vr_picture_latch.h).
// A picture the GPU has not finished by then is shown when it is. TRIAEVUM_VR_LATCH=0: each picture
// is shown as soon as it is finished.
bool PictureDue(uint64_t value) {
    static const bool latch = [] {
        const char* v = std::getenv("TRIAEVUM_VR_LATCH");
        return v == nullptr || std::string_view(v) != "0";
    }();
    if (!latch) return true;
    auto& s = Fast::Vr::S();
    const uint32_t headset = s.DisplayRateHz.load();
    const uint32_t paced = Fast::Vr::PresentationRateHz();
    if (headset == 0U || paced == 0U || paced >= headset) return true;   // A picture every headset frame: nothing to even out
    const uint32_t share = std::max(2U, (headset + paced / 2U) / paced);
    const float period = 1000.0F / static_cast<float>(headset);
    const float gpu = Fast::Vr::gGpuBusyMs.load();
    // Submitted before the wait - SubmitBeforeHeadsetWait - its GPU time starts its recording's time into
    // the frame it was submitted in: the beat allows for that too, and may come up to two frames after the
    // picture's share. Pictures still come a share of frames apart, so each is shown as long.
    const bool first = Fast::Vr::SubmitBeforeHeadsetWait();
    const float after = first ? std::max(0.0F, Fast::Vr::gSubmitAfterTickMs.load()) : 0.0F;
    const uint32_t most = share + (first ? std::min(2U, static_cast<uint32_t>(std::ceil(after / period))) : 0U);
    // With SpaceWarp at 120/60 the headset's frames come in pairs: the number moves by two and settles for
    // longer (vr_picture_latch.h). TRIAEVUM_VR_STABLE_LATCH=0 turns that off for latency comparisons.
    static const bool stable = [] {
        const char* value = std::getenv("TRIAEVUM_VR_STABLE_LATCH");
        const bool enabled = value ? std::string_view(value) == "1"
                                   : Fast::Vr::DetectedHeadset() == Fast::Vr::Headset::Quest3;
        Log("120/60 SpaceWarp latch settling in pairs %s", enabled ? "enabled" : "disabled");
        return enabled;
    }();
    const bool pairs = stable && first && headset == 120U && paced == 60U && s.SpaceWarpPacing.load();
    static Fast::Vr::PictureLatch control;
    const uint32_t framesBefore = control.Frames();
    const uint32_t frames = control.Update(
        std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(), gpu, after, period,
        share, most, pairs);
    if (frames != framesBefore) gLatchChanges.fetch_add(1U, std::memory_order_relaxed);
    gLatchFrames.store(frames, std::memory_order_relaxed);
    uint64_t now = 0U;
    {
        std::scoped_lock tickLock(s.FrameTickMutex);
        now = s.FrameTicks;
    }
    auto& w = GpuWatch();
    std::scoped_lock lock(w.Mutex);
    const uint32_t slot = static_cast<uint32_t>(value % GpuWatchState::kRing);
    if (w.Value[slot] != value || now < w.Tick[slot]) return true;
    return now - w.Tick[slot] >= frames;
}

bool CreateTimeline(VkDevice device) {
    auto& x = X();
    const auto load = [device](const char* name, const char* khr) {
        PFN_vkVoidFunction function = vkGetDeviceProcAddr(device, name);
        return function != nullptr ? function : vkGetDeviceProcAddr(device, khr);
    };
    x.GetCounter = reinterpret_cast<PFN_vkGetSemaphoreCounterValue>(
        load("vkGetSemaphoreCounterValue", "vkGetSemaphoreCounterValueKHR"));
    x.WaitSemaphores = reinterpret_cast<PFN_vkWaitSemaphores>(load("vkWaitSemaphores", "vkWaitSemaphoresKHR"));
    if (x.GetCounter == nullptr || x.WaitSemaphores == nullptr) return false;
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    semaphoreInfo.pNext = &type;
    if (vkCreateSemaphore(device, &semaphoreInfo, nullptr, &x.Timeline) != VK_SUCCESS) return false;
    StartGpuWatch();
    return true;
}

void GpuWatchLoop() {
    auto& x = X();
    auto& w = GpuWatch();
    uint64_t next = 0U;
    auto lastDone = std::chrono::steady_clock::now();
    while (!w.Stop.load()) {
        if (x.Timeline == VK_NULL_HANDLE || x.DeviceLost.load()) break;
        if (next == 0U) {
            uint64_t completed = 0U;
            x.GetCounter(x.Device, x.Timeline, &completed);
            next = completed + 1U;
        }
        VkSemaphoreWaitInfo waitInfo{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        waitInfo.semaphoreCount = 1;
        waitInfo.pSemaphores = &x.Timeline;
        waitInfo.pValues = &next;
        const VkResult waited = x.WaitSemaphores(x.Device, &waitInfo, 200000000ULL);
        Fast::Vr::ResolutionTestTick();
        if (waited != VK_SUCCESS) continue;
        const auto done = std::chrono::steady_clock::now();
        {
            std::scoped_lock lock(w.Mutex);
            const uint32_t slot = static_cast<uint32_t>(next % GpuWatchState::kRing);
            if (w.Value[slot] == next) {
                const auto submitted = w.Submitted[slot];
                const double turn = std::chrono::duration<double, std::milli>(done - submitted).count();
                const double busy = std::chrono::duration<double, std::milli>(done - std::max(submitted, lastDone)).count();
                if (turn >= 0.0 && turn < 2000.0) {
                    // Smoothed over about a second of pictures; a stall's long one is not the steady cost
                    if (busy < 100.0) {
                        const float before = Fast::Vr::gGpuBusyMs.load();
                        Fast::Vr::gGpuBusyMs.store(before <= 0.0F ? static_cast<float>(busy) : before + (static_cast<float>(busy) - before) * 0.04F);
                    }
                    // Dynamic resolution's judgement, a picture at a time. Its budget: the largest GPU time
                    // the picture latch still shows on time at the paced rate. Hold for 2 s after a stall.
                    // At 60 fps, allow sustained overload relief as the scene opens. TRIAEVUM_VR_DYNRES_BUDGET_MS: a budget for tests. Not fed
                    // at all while the resolution test holds it: it carries on afterwards from where it was.
                    Fast::Vr::ResolutionTestSample(static_cast<float>(busy), w.Level[slot] >= 0);
                    if (const auto& settings = Fast::Vr::CurrentSettings();
                        settings.DynamicResolution && !Fast::Vr::ResolutionTestHoldsScale()) {
                        static const float testBudget = [] {
                            const char* value = std::getenv("TRIAEVUM_VR_DYNRES_BUDGET_MS");
                            return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
                        }();
                        static auto stalled = std::chrono::steady_clock::time_point{};
                        if (busy >= 100.0) stalled = done;
                        const uint32_t paced = Fast::Vr::DynamicResolutionRateHz();
                        const float budget = testBudget > 0.0F ? testBudget
                            : paced != 0U ? (1000.0F / static_cast<float>(paced) - 2.0F) / 1.2F : 0.0F;
                        const auto elapsed = done.time_since_epoch().count() - Fast::Vr::gSceneChangeNs.load();
                        const bool arriving = elapsed < 5000000000LL;
                        const bool hold = done - stalled < std::chrono::seconds(2) ||
                            (arriving && (paced != 60U || elapsed < 100000000LL));
                        std::scoped_lock scaleLock(Fast::Vr::gPictureScaleMutex);
                        Fast::Vr::gPictureScale.Sample(static_cast<float>(busy), w.Level[slot], budget,
                            Fast::Vr::PictureScaleControl::FloorLevel(settings.DynamicResolutionMin), hold, arriving);
                    }
                    if (w.Level[slot] >= 0) {
                        Fast::Vr::gGpuUs.Note(static_cast<uint32_t>(busy * 1000.0));
                        Fast::Vr::gTurnUs.Note(static_cast<uint32_t>(turn * 1000.0));
                        if (const uint32_t paced = Fast::Vr::DynamicResolutionRateHz();
                            paced != 0U && busy < 100.0 && busy * paced > 1000.0)
                            Fast::Vr::gHeavyPictureUs.store(static_cast<uint32_t>(busy * 1000.0), std::memory_order_relaxed);
                    }
                    ++w.Count;
                    w.BusySum += busy, w.BusyMax = std::max(w.BusyMax, busy);
                    w.TurnSum += turn, w.TurnMax = std::max(w.TurnMax, turn);
                }
            }
        }
        lastDone = done;
        // Several done at once: each still counted in turn, the later ones with no time of their own
        ++next;
    }
}

// One timeline value per frame, shared by the frame's copies (render thread, under HeldMutex).
uint64_t FrameValue() {
    auto& x = X();
    if (x.PendingValue == 0U) x.PendingValue = ++x.TimelineValue;
    return x.PendingValue;
}

// Diagnostics (TRIAEVUM_VR_BLACK_WATCH=1): a 4 x 4 grid of each picture's pixels copied to a buffer
// as it is held for the headset, and once its copy has finished, a picture whose samples are all
// black logged (its frame, the sample kind, the frames since the last black one); a count every 10 s
struct BlackWatch {
    bool Enabled = false, Tried = false;
    VkBuffer Buffer = VK_NULL_HANDLE;
    VkDeviceMemory Memory = VK_NULL_HANDLE;
    const uint8_t* Mapped = nullptr;
    bool Pending[kHeld] = {};
    uint64_t Value[kHeld] = {}, Frame[kHeld] = {};
    int Kind[kHeld] = {};
    uint64_t Checked = 0, Black = 0, LastBlackFrame = 0;
    std::chrono::steady_clock::time_point Since = std::chrono::steady_clock::now();
};
BlackWatch& Watch() {
    static BlackWatch watch;
    return watch;
}
// The held picture a black-watch dump writes (kept from reuse until then), or -1: the latest
int gDumpHeldSlot = -1;
constexpr uint32_t kWatchPoints = 16U;

bool BlackWatchReady(VkFormat format) {
    auto& w = Watch();
    if (!w.Tried) {
        w.Tried = true;
        w.Enabled = std::getenv("TRIAEVUM_VR_BLACK_WATCH") != nullptr;
        if (!w.Enabled) return false;
        auto& x = X();
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = kHeld * kWatchPoints * 4U;
        info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VkMemoryRequirements requirements{};
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        void* mapped = nullptr;
        if (vkCreateBuffer(x.Device, &info, nullptr, &w.Buffer) != VK_SUCCESS) return w.Enabled = false;
        vkGetBufferMemoryRequirements(x.Device, w.Buffer, &requirements);
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (allocation.memoryTypeIndex == UINT32_MAX ||
            vkAllocateMemory(x.Device, &allocation, nullptr, &w.Memory) != VK_SUCCESS ||
            vkBindBufferMemory(x.Device, w.Buffer, w.Memory, 0) != VK_SUCCESS ||
            vkMapMemory(x.Device, w.Memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            Log("black watch: no host-visible buffer");
            return w.Enabled = false;
        }
        w.Mapped = static_cast<const uint8_t*>(mapped);
        Log("black watch on: each picture's 4 x 4 grid of pixels is checked for black");
    }
    if (!w.Enabled) return false;
    // 8-bit RGBA or BGRA only
    switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB: return true;
    default: {
        static bool reported = false;
        if (!reported) reported = true, Log("black watch: the picture's format %d is not checked", static_cast<int>(format));
        return false;
    }
    }
}

// The finished samples' verdicts (under HeldMutex)
void CheckBlackWatch(uint64_t completed) {
    auto& w = Watch();
    if (!w.Enabled || w.Mapped == nullptr) return;
    for (uint32_t slot = 0; slot < kHeld; ++slot) {
        if (!w.Pending[slot] || w.Value[slot] > completed) continue;
        w.Pending[slot] = false;
        ++w.Checked;
        const uint8_t* p = w.Mapped + slot * kWatchPoints * 4U;
        // Black: all 16 points; mostly black: 10 or more - the scene gone round a few lit things;
        // one eye black: all 8 points of a stereo picture's half, its other half lit - the grid's
        // columns 0-1 are the left eye's, 2-3 the right's
        uint32_t blackPoints = 0U, blackHalf[2] = {0U, 0U};
        for (uint32_t point = 0; point < kWatchPoints; ++point) {
            uint32_t brightest = 0U;
            for (uint32_t channel = 0; channel < 3U; ++channel) brightest = std::max<uint32_t>(brightest, p[point * 4U + channel]);
            const bool black = brightest < 8U;
            blackPoints += black ? 1U : 0U;
            blackHalf[(point % 4U) / 2U] += black ? 1U : 0U;
        }
        const int oneEye = blackHalf[0] == 8U && blackHalf[1] < 4U ? 0 : blackHalf[1] == 8U && blackHalf[0] < 4U ? 1 : -1;
        if (blackPoints >= 10U || oneEye >= 0) {
            ++w.Black;
            Log("black watch: picture %llu is %s (%u of 16 points, left %u right %u of 8; sample kind %d; %llu pictures "
                "since the last one)",
                static_cast<unsigned long long>(w.Frame[slot]),
                oneEye == 0 ? "black in the left eye" : oneEye == 1 ? "black in the right eye"
                : blackPoints == kWatchPoints ? "black" : "mostly black",
                blackPoints, blackHalf[0], blackHalf[1], w.Kind[slot],
                static_cast<unsigned long long>(w.LastBlackFrame != 0U ? w.Frame[slot] - w.LastBlackFrame : 0U));
            w.LastBlackFrame = w.Frame[slot];
            // With TRIAEVUM_VR_DUMP: the next picture dumped (they come in runs), the first three times
            // (under HeldMutex already: the request's fields set here)
            // TRIAEVUM_VR_BLACK_WATCH=<n>: only from picture n on
            static int dumpsAsked = 0;
            static const uint64_t dumpFrom = std::strtoull(std::getenv("TRIAEVUM_VR_BLACK_WATCH"), nullptr, 10);
            auto& x = X();
            if (std::getenv("TRIAEVUM_VR_DUMP") != nullptr && dumpsAsked < 3 && x.DumpLabel.load() == nullptr &&
                w.Frame[slot] >= dumpFrom) {
                ++dumpsAsked;
                // This very picture: kept from reuse until the dump has written it
                gDumpHeldSlot = static_cast<int>(slot);
                x.Sets[kMainSet].Held[slot].XrBusy = true;
                x.DumpAfterFrame = 0U;
                x.DumpLabel.store(dumpsAsked == 1 ? "black1" : dumpsAsked == 2 ? "black2" : "black3");
            }
        }
    }
    if (std::chrono::steady_clock::now() - w.Since >= std::chrono::seconds(10)) {
        Log("black watch: %llu pictures checked in 10 s, %llu black", static_cast<unsigned long long>(w.Checked),
            static_cast<unsigned long long>(w.Black));
        w.Checked = w.Black = 0;
        w.Since = std::chrono::steady_clock::now();
    }
}

// After the held image's copy (it in TRANSFER_SRC): its grid into the slot's part of the buffer
void RecordBlackWatch(VkCommandBuffer command, uint32_t slot, VkImage image, uint32_t width, uint32_t height,
                      uint64_t value, uint64_t frame) {
    auto& w = Watch();
    VkBufferImageCopy regions[kWatchPoints]{};
    for (uint32_t point = 0; point < kWatchPoints; ++point) {
        auto& region = regions[point];
        region.bufferOffset = (slot * kWatchPoints + point) * 4U;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageOffset = {static_cast<int32_t>(width * (2U * (point % 4U) + 1U) / 8U),
                              static_cast<int32_t>(height * (2U * (point / 4U) + 1U) / 8U), 0};
        region.imageExtent = {1U, 1U, 1U};
    }
    vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, w.Buffer, kWatchPoints, regions);
    VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = w.Buffer;
    barrier.offset = slot * kWatchPoints * 4U;
    barrier.size = kWatchPoints * 4U;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
                         &barrier, 0, nullptr);
    w.Pending[slot] = true;
    w.Value[slot] = value;
    w.Frame[slot] = frame;
    w.Kind[slot] = Fast::Vr::gPictureKind.load();
}

// Dynamic resolution: the eyes' drawn parts on the canvas, noted by this frame's scan-out - render thread
bool gPicturePartsNoted = false;
VkRect2D gPictureParts[2]{};
bool gPictureFieldsNoted = false;
Fast::Vr::Fov gPictureFields[2]{};
// The window mirror: this frame's scan-out noted the eyes' parts (MirrorPresent takes it) - render thread
bool gMirrorPartsNoted = false;

void TraceDialogueBubble(const Fast::Vr::DialoguePage& hud);

// What a picture written this frame is told with (the held image's, or a direct slot's): its timeline
// value, the pose it was drawn with, the eyes' parts (dynamic resolution), the cinema's picture.
// Render thread, under HeldMutex.
void NotePicture(int set, HeldImage& held, VkOffset2D offset, VkExtent2D extent, const VkRect2D* cinemaPicture) {
    auto& x = X();
    held.Value = FrameValue();
    held.View = Fast::Vr::PresentedView();
    if (set == kMainSet) {
        // Dynamic resolution: the eyes' drawn parts the scan-out noted for this frame, in this image's
        // own pixels, kept inside it
        held.HasParts = false;
        held.HasPartFields = false;
        if (gPicturePartsNoted) {
            gPicturePartsNoted = false;
            held.HasParts = true;
            held.HasPartFields = gPictureFieldsNoted;
            held.PartFields[0] = gPictureFields[0], held.PartFields[1] = gPictureFields[1];
            for (int eye = 0; eye < 2; ++eye) {
                const int64_t left = std::clamp<int64_t>(int64_t{gPictureParts[eye].offset.x} - offset.x, 0, extent.width - 1);
                const int64_t top = std::clamp<int64_t>(int64_t{gPictureParts[eye].offset.y} - offset.y, 0, extent.height - 1);
                const int64_t right = std::clamp<int64_t>(left + gPictureParts[eye].extent.width, left + 1, extent.width);
                const int64_t bottom = std::clamp<int64_t>(top + gPictureParts[eye].extent.height, top + 1, extent.height);
                held.Parts[eye] = {{static_cast<int32_t>(left), static_cast<int32_t>(top)},
                                   {static_cast<uint32_t>(right - left), static_cast<uint32_t>(bottom - top)}};
            }
            // Said for the first few sizes: where the headset is told to look
            static uint32_t told = 0U, lastWidth = 0U;
            if (held.Parts[0].extent.width != lastWidth && told < 12U) {
                ++told;
                lastWidth = held.Parts[0].extent.width;
                Log("dynamic resolution: the eyes' parts of the %u x %u picture: left %u x %u at %d, %d; right %u x %u at %d, %d",
                    extent.width, extent.height, held.Parts[0].extent.width, held.Parts[0].extent.height, held.Parts[0].offset.x,
                    held.Parts[0].offset.y, held.Parts[1].extent.width, held.Parts[1].extent.height, held.Parts[1].offset.x,
                    held.Parts[1].offset.y);
                if (held.HasPartFields)
                    Log("each eye's part cut to its own view: left eye %.1f .. %.1f x %.1f .. %.1f degrees, right eye %.1f .. "
                        "%.1f x %.1f .. %.1f (the picture's %.1f .. %.1f x %.1f .. %.1f)",
                        held.PartFields[0].Left / Fast::Vr::kRadians, held.PartFields[0].Right / Fast::Vr::kRadians,
                        held.PartFields[0].Down / Fast::Vr::kRadians, held.PartFields[0].Up / Fast::Vr::kRadians,
                        held.PartFields[1].Left / Fast::Vr::kRadians, held.PartFields[1].Right / Fast::Vr::kRadians,
                        held.PartFields[1].Down / Fast::Vr::kRadians, held.PartFields[1].Up / Fast::Vr::kRadians,
                        held.View.Frustum.Left / Fast::Vr::kRadians, held.View.Frustum.Right / Fast::Vr::kRadians,
                        held.View.Frustum.Down / Fast::Vr::kRadians, held.View.Frustum.Up / Fast::Vr::kRadians);
            }
        }
        // How often the picture's own pose is not the game's latest (the game runs ahead)
        static uint32_t pictures = 0, behind = 0;
        static auto since = std::chrono::steady_clock::now();
        ++pictures;
        behind += held.View.Serial != Fast::Vr::LastApplied().Serial ? 1U : 0U;
        if (std::chrono::steady_clock::now() - since >= std::chrono::seconds(10)) {
            Log("%u pictures to the headset in 10 s, %u drawn with an earlier game frame's pose than the latest "
                "(each told its own)", pictures, behind);
            pictures = behind = 0;
            since = std::chrono::steady_clock::now();
        }
    }
    held.Frame = x.RenderFrames;
    held.Menu = set == kHudSet ? Fast::Vr::gRenderMenu.load() : 0U;
    held.Dialogue = set == kHudSet ? Fast::Vr::RenderDialogue() : Fast::Vr::DialoguePage{};
    if (const auto& hud = x.Sets[kHudSet]; set == kMainSet && hud.Latest >= 0) TraceDialogueBubble(hud.Held[hud.Latest].Dialogue);
    held.Words = set == kHudSet ? gHudWords : HudWords{};
    // A flat cinema picture - the title or file select, or cinema_3d 0 - is one picture: no eyes
    held.Stereo = set == kMainSet && Fast::Vr::StereoActive() && !(Fast::Vr::RenderCinema() && !Fast::Vr::CinemaStereo());
    // The cinema's picture, inside the region (clamped to it)
    held.Cinema = false;
    if (set == kMainSet && cinemaPicture != nullptr && cinemaPicture->extent.width != 0U &&
        cinemaPicture->extent.height != 0U) {
        const int32_t x0 = std::clamp<int32_t>(cinemaPicture->offset.x, 0, static_cast<int32_t>(extent.width) - 1);
        const int32_t y0 = std::clamp<int32_t>(cinemaPicture->offset.y, 0, static_cast<int32_t>(extent.height) - 1);
        held.CinemaPicture.offset = {x0, y0};
        held.CinemaPicture.extent = {std::min(cinemaPicture->extent.width, extent.width - static_cast<uint32_t>(x0)),
                                     std::min(cinemaPicture->extent.height, extent.height - static_cast<uint32_t>(y0))};
        held.Cinema = true;
    }
}

bool RecordCopy(int set, VkCommandBuffer command, VkImage source, VkFormat format, VkImageLayout sourceLayout,
                VkOffset2D offset, VkExtent2D extent, bool flipRows = false, const VkRect2D* cinemaPicture = nullptr) {
    auto& x = X();
    const bool active = (x.Bound.load() && Fast::Vr::S().Running.load()) || x.FakeBound;
    if (!active || source == VK_NULL_HANDLE || extent.width == 0 || extent.height == 0) return false;
    std::scoped_lock lock(x.HeldMutex);
    if (set == kMainSet) {
        ++x.RenderFrames;
        for (auto it = x.RetiredImages.begin(); it != x.RetiredImages.end();) {
            if (it->Frame + 8U < x.RenderFrames) {
                vkDestroyImage(x.Device, it->Image, nullptr);
                vkFreeMemory(x.Device, it->Memory, nullptr);
                it = x.RetiredImages.erase(it);
            } else {
                ++it;
            }
        }
    }
    auto& heldSet = x.Sets[set];
    // The oldest free slot: the newest copy (maybe still on the GPU) and the newest finished one
    // (what the headset takes next) stay
    uint64_t completed = 0;
    x.GetCounter(x.Device, x.Timeline, &completed);
    if (set == kMainSet) CheckBlackWatch(completed);
    int newestFinished = -1;
    for (int index = 0; index < static_cast<int>(kHeld); ++index) {
        const auto& candidate = heldSet.Held[index];
        if (candidate.Frame != 0U && candidate.Value <= completed &&
            (newestFinished < 0 || candidate.Frame > heldSet.Held[newestFinished].Frame))
            newestFinished = index;
    }
    int slot = -1;
    for (int index = 0; index < static_cast<int>(kHeld); ++index) {
        const auto& candidate = heldSet.Held[index];
        if (index == heldSet.Latest || index == newestFinished || candidate.XrBusy) continue;
        if (slot < 0 || candidate.Frame < heldSet.Held[slot].Frame) slot = index;
    }
    if (slot < 0) return false;
    HeldImage& held = heldSet.Held[slot];
    if (held.Image != VK_NULL_HANDLE && (held.Width != extent.width || held.Height != extent.height || held.Format != format)) {
        x.RetiredImages.push_back({held.Image, held.Memory, x.RenderFrames});
        held.Image = VK_NULL_HANDLE, held.Memory = VK_NULL_HANDLE;
    }
    if (held.Image == VK_NULL_HANDLE && !CreateHeld(&held, format, extent.width, extent.height)) {
        static bool reported = false;
        if (!reported) Log("cannot create the held images (%u x %u)", extent.width, extent.height), reported = true;
        return false;
    }
    // The source was written by colour, transfer or compute work of this frame.
    ImageBarrier(command, source, sourceLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                 VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                 VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    ImageBarrier(command, held.Image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                 VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    if (flipRows) {
        // Rows reversed (a blit with the source's y offsets swapped): the compositor can turn a
        // quad but not mirror it.
        VkImageBlit region{};
        region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.srcOffsets[0] = {offset.x, offset.y + static_cast<int32_t>(extent.height), 0};
        region.srcOffsets[1] = {offset.x + static_cast<int32_t>(extent.width), offset.y, 1};
        region.dstOffsets[1] = {static_cast<int32_t>(extent.width), static_cast<int32_t>(extent.height), 1};
        vkCmdBlitImage(command, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, held.Image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_NEAREST);
    } else {
        // The eyes' parts alone when they are cut to the eyes' views - the scan-out noted them this frame -
        // in this image's own pixels
        VkRect2D parts[2]{}, rects[2];
        const bool cut = set == kMainSet && gPicturePartsNoted && gPictureFieldsNoted;
        if (cut)
            for (int eye = 0; eye < 2; ++eye)
                parts[eye] = {{gPictureParts[eye].offset.x - offset.x, gPictureParts[eye].offset.y - offset.y},
                              gPictureParts[eye].extent};
        const uint32_t count = PictureCopyRegions(extent.width, extent.height, cut, parts, rects);
        VkImageCopy regions[2]{};
        for (uint32_t i = 0; i < count; ++i) {
            regions[i].srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            regions[i].dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            regions[i].srcOffset = {offset.x + rects[i].offset.x, offset.y + rects[i].offset.y, 0};
            regions[i].dstOffset = {rects[i].offset.x, rects[i].offset.y, 0};
            regions[i].extent = {rects[i].extent.width, rects[i].extent.height, 1};
        }
        vkCmdCopyImage(command, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, held.Image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions);
    }
    ImageBarrier(command, held.Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                 VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                 VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    if (set == kMainSet && BlackWatchReady(format))
        RecordBlackWatch(command, static_cast<uint32_t>(slot), held.Image, extent.width, extent.height, FrameValue(),
                         x.RenderFrames);
    ImageBarrier(command, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sourceLayout, VK_ACCESS_TRANSFER_READ_BIT,
                 VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
                 VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    NotePicture(set, held, offset, extent, cinemaPicture);
    heldSet.Latest = slot;
    return true;
}

// A 24-bit PNG of a mapped image (the dumps: the fake headset's, the issue pictures); never an uncompressed
// format, whose test pictures add up to many gigabytes. Paeth-filtered rows, zlib.
bool WritePng(const std::string& path, const uint8_t* pixels, uint32_t width, uint32_t height, bool bgra) {
    if (width == 0U || height == 0U) return false;
    const size_t rowBytes = static_cast<size_t>(width) * 3U;
    std::vector<uint8_t> filtered((rowBytes + 1U) * height);
    std::vector<uint8_t> previous(rowBytes, 0), current(rowBytes);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* source = pixels + static_cast<size_t>(y) * width * 4U;
        for (uint32_t px = 0; px < width; ++px) {
            const uint8_t* p = source + px * 4U;
            current[px * 3U + 0U] = bgra ? p[2] : p[0];
            current[px * 3U + 1U] = p[1];
            current[px * 3U + 2U] = bgra ? p[0] : p[2];
        }
        uint8_t* out = filtered.data() + y * (rowBytes + 1U);
        out[0] = 4U;   // Paeth
        for (size_t at = 0; at < rowBytes; ++at) {
            const int a = at >= 3U ? current[at - 3U] : 0, b = previous[at], c = at >= 3U ? previous[at - 3U] : 0;
            const int estimate = a + b - c;
            const int pa = std::abs(estimate - a), pb = std::abs(estimate - b), pc = std::abs(estimate - c);
            const int predictor = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            out[1U + at] = static_cast<uint8_t>(current[at] - predictor);
        }
        previous.swap(current);
    }
    uLongf packedSize = compressBound(static_cast<uLong>(filtered.size()));
    std::vector<uint8_t> packed(packedSize);
    // The fastest level everywhere: at the default level a 4200 x 2200 picture holds the game for about 3 s on
    // a PC.
    constexpr int kLevel = Z_BEST_SPEED;
    if (compress2(packed.data(), &packedSize, filtered.data(), static_cast<uLong>(filtered.size()), kLevel) != Z_OK)
        return false;
    packed.resize(packedSize);
    std::ofstream file(path, std::ios::binary);
    if (!file) return false;
    const auto chunk = [&](const char* type, const uint8_t* data, size_t size) {
        uint8_t head[8] = {static_cast<uint8_t>(size >> 24), static_cast<uint8_t>(size >> 16),
                           static_cast<uint8_t>(size >> 8), static_cast<uint8_t>(size),
                           static_cast<uint8_t>(type[0]), static_cast<uint8_t>(type[1]),
                           static_cast<uint8_t>(type[2]), static_cast<uint8_t>(type[3])};
        uLong crc = crc32(0L, head + 4, 4U);
        if (size != 0U) crc = crc32(crc, data, static_cast<uInt>(size));
        const uint8_t tail[4] = {static_cast<uint8_t>(crc >> 24), static_cast<uint8_t>(crc >> 16),
                                 static_cast<uint8_t>(crc >> 8), static_cast<uint8_t>(crc)};
        file.write(reinterpret_cast<const char*>(head), 8);
        if (size != 0U) file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
        file.write(reinterpret_cast<const char*>(tail), 4);
    };
    static constexpr uint8_t kSignature[8] = {0x89U, 'P', 'N', 'G', 0x0DU, 0x0AU, 0x1AU, 0x0AU};
    file.write(reinterpret_cast<const char*>(kSignature), 8);
    const uint8_t header[13] = {static_cast<uint8_t>(width >> 24), static_cast<uint8_t>(width >> 16),
                                static_cast<uint8_t>(width >> 8), static_cast<uint8_t>(width),
                                static_cast<uint8_t>(height >> 24), static_cast<uint8_t>(height >> 16),
                                static_cast<uint8_t>(height >> 8), static_cast<uint8_t>(height),
                                8U, 2U, 0U, 0U, 0U};   // 8 bits, RGB
    chunk("IHDR", header, sizeof(header));
    chunk("IDAT", packed.data(), packed.size());
    chunk("IEND", nullptr, 0U);
    return static_cast<bool>(file);
}

} // namespace

} // namespace Fast::VrVulkan

namespace Fast::Vr {
void RequestIssuePictures(const std::string& folder) {
    auto& x = VrVulkan::X();
    std::scoped_lock lock(x.IssueMutex);
    x.IssueFolder = folder;
}
} // namespace Fast::Vr

namespace Fast::Vr {
namespace {
void NoteFakeLateLook(const float turn[4], std::chrono::steady_clock::time_point start) {
    static const bool fakeStep = std::getenv("TRIAEVUM_VR_FAKE_STEP") != nullptr;
    if (!fakeStep) return;
    auto& x = VrVulkan::X();
    static int stage = 0;
    static std::chrono::steady_clock::time_point lateAt;
    const float angle = 2.0F * std::acos(std::clamp(std::fabs(turn[3]), 0.0F, 1.0F)) / kRadians;
    const auto now = std::chrono::steady_clock::now();
    const double t = std::chrono::duration<double>(now - start).count();
    static const double after = [] {
        const char* value = std::getenv("TRIAEVUM_VR_FAKE_STEP_AFTER");
        return value != nullptr ? std::strtod(value, nullptr) : 10.0;
    }();
    // TRIAEVUM_VR_FAKE_STEP_STEADY_MS: the steady picture is the first after this long (default 600)
    static const long steadyAfterMs = [] {
        const char* value = std::getenv("TRIAEVUM_VR_FAKE_STEP_STEADY_MS");
        return value != nullptr ? std::strtol(value, nullptr, 10) : 600L;
    }();
    const auto request = [&](const char* label) {
        std::scoped_lock lock(x.HeldMutex);
        x.DumpAfterFrame = x.RenderFrames;
        x.DumpLabel.store(label);
    };
    if (x.DumpLabel.load() != nullptr) return;   // one dump at a time
    // "before": the last picture before a turn (the head and the game's view agree), "late": the
    // first one across it (the late look turns it by the step), "steady": one the game drew after it
    const double phase = std::fmod(t, 3.0);
    if (stage == 0 && t > after && angle < 0.5F && phase > 1.35 && phase < 1.5) {
        Log("step test: the last picture before a turn");
        request("before");
        stage = 1;
    } else if (stage == 1 && angle > 5.0F) {
        Log("step test: a picture the game drew %.1f degrees away from the head now, turned by the late look", angle);
        request("late");
        lateAt = now, stage = 2;
    } else if (stage == 2 && angle < 0.5F && now - lateAt > std::chrono::milliseconds(steadyAfterMs)) {
        Log("step test: a picture the game drew with the head's pose");
        request("steady");
        stage = 3;
    }
}
} // namespace
} // namespace Fast::Vr

namespace Fast::VrVulkan {

bool Enabled() { return X().Enabled; }

VkResult CreateInstance(const VkInstanceCreateInfo* createInfo, VkInstance* instance) {
    auto& x = X();
    XrVulkanInstanceCreateInfoKHR info{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
    info.systemId = x.System;
    info.pfnGetInstanceProcAddr = &vkGetInstanceProcAddr;
    info.vulkanCreateInfo = createInfo;
    VkResult vulkan = VK_ERROR_INITIALIZATION_FAILED;
    const XrResult result = x.xrCreateVulkanInstanceKHR(x.Instance, &info, instance, &vulkan);
    if (result != XR_SUCCESS || vulkan != VK_SUCCESS) {
        Log("xrCreateVulkanInstanceKHR failed (%s, Vulkan %d); VR off", XrError(result), static_cast<int>(vulkan));
        x.Enabled = false;
        Fast::Vr::S().Available = false;
        return vkCreateInstance(createInfo, nullptr, instance);
    }
    return VK_SUCCESS;
}

VkPhysicalDevice PhysicalDevice(VkInstance instance) {
    auto& x = X();
    if (!x.Enabled) return VK_NULL_HANDLE;
    XrVulkanGraphicsDeviceGetInfoKHR info{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
    info.systemId = x.System;
    info.vulkanInstance = instance;
    VkPhysicalDevice device = VK_NULL_HANDLE;
    const XrResult result = x.xrGetVulkanGraphicsDevice2KHR(x.Instance, &info, &device);
    if (result != XR_SUCCESS) {
        Log("xrGetVulkanGraphicsDevice2KHR failed (%s); VR off", XrError(result));
        x.Enabled = false;
        Fast::Vr::S().Available = false;
    }
    return device;
}

VkResult CreateDevice(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo* createInfo, VkDevice* device) {
    auto& x = X();
    XrVulkanDeviceCreateInfoKHR info{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
    info.systemId = x.System;
    info.pfnGetInstanceProcAddr = &vkGetInstanceProcAddr;
    info.vulkanPhysicalDevice = physicalDevice;
    info.vulkanCreateInfo = createInfo;
    VkResult vulkan = VK_ERROR_INITIALIZATION_FAILED;
    const XrResult result = x.xrCreateVulkanDeviceKHR(x.Instance, &info, device, &vulkan);
    if (result != XR_SUCCESS || vulkan != VK_SUCCESS) {
        Log("xrCreateVulkanDeviceKHR failed (%s, Vulkan %d); VR off", XrError(result), static_cast<int>(vulkan));
        x.Enabled = false;
        Fast::Vr::S().Available = false;
        return vkCreateDevice(physicalDevice, createInfo, nullptr, device);
    }
    return VK_SUCCESS;
}

void Bind(VkInstance instance, VkPhysicalDevice physicalDevice, VkDevice device, uint32_t queueFamily,
          uint32_t queueIndex) {
    auto& x = X();
    if (!x.Enabled || x.Bound.load()) return;
    x.VkInstanceHandle = instance, x.Physical = physicalDevice, x.Device = device;
    x.Family = queueFamily, x.QueueIndex = queueIndex;
    vkGetDeviceQueue(device, queueFamily, queueIndex, &x.Queue);
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &x.MemoryProperties);
    if (x.Queue == VK_NULL_HANDLE || !CreateTimeline(device)) {
        Log("no headset queue or timeline semaphore; VR off");
        x.Enabled = false;
        Fast::Vr::S().Available = false;
        return;
    }
    x.WriteMarker = reinterpret_cast<PFN_vkCmdWriteBufferMarkerAMD>(vkGetDeviceProcAddr(device, "vkCmdWriteBufferMarkerAMD"));
    if (x.WriteMarker != nullptr) {
        VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bufferInfo.size = sizeof(uint32_t) * 2U * kSets;
        bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VkMemoryRequirements requirements{};
        void* mapped = nullptr;
        if (vkCreateBuffer(device, &bufferInfo, nullptr, &x.MarkerBuffer) == VK_SUCCESS) {
            vkGetBufferMemoryRequirements(device, x.MarkerBuffer, &requirements);
            VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocation.allocationSize = requirements.size;
            allocation.memoryTypeIndex = MemoryType(requirements.memoryTypeBits,
                                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            if (allocation.memoryTypeIndex != UINT32_MAX &&
                vkAllocateMemory(device, &allocation, nullptr, &x.MarkerMemory) == VK_SUCCESS &&
                vkBindBufferMemory(device, x.MarkerBuffer, x.MarkerMemory, 0) == VK_SUCCESS &&
                vkMapMemory(device, x.MarkerMemory, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS) {
                x.Markers = static_cast<volatile uint32_t*>(mapped);
                for (int index = 0; index < 2 * kSets; ++index) x.Markers[index] = 0U;
            }
        }
        if (x.Markers == nullptr) x.WriteMarker = nullptr;
    }
    x.Bound.store(true);
    x.Stop.store(false);
    x.Thread = std::thread(HeadsetThread);
    Log("headset thread started on queue family %u, queue %u; %s; copy markers %s", queueFamily, queueIndex,
        x.RuntimeDescription.c_str(), x.WriteMarker != nullptr ? "on" : "off");
}

void BindFake(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue renderQueue, uint32_t queueFamily) {
    auto& x = X();
    if (x.Bound.load() || x.FakeBound || !Fast::Vr::Fake()) return;
    x.Physical = physicalDevice, x.Device = device, x.RenderQueue = renderQueue, x.Family = queueFamily;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &x.MemoryProperties);
    if (!CreateTimeline(device)) return Log("fake headset: no timeline semaphore; no held copies");
    x.FakeBound = true;
    // The renderer's canvas may be there already: it asks for slots again - DirectWant makes the fake
    // headset's at once
    x.DirectGeneration.fetch_add(1U);
    Log("fake headset: the headset copies run without a session");
}

bool TakePendingSignal(VkSemaphore* signal, uint64_t* value) {
    auto& x = X();
    if (x.PendingValue == 0U || x.Timeline == VK_NULL_HANDLE) return false;
    *signal = x.Timeline;
    *value = x.PendingValue;
    GpuWatchSubmitted(x.PendingValue);
    x.PendingValue = 0U;
    // Tests: the fake headset has no frame loop to log the GPU's line - every 10 s here (PC: other programs on the
    // same GPU count too)
    if (x.FakeBound) {
        static auto since = std::chrono::steady_clock::now();
        if (std::chrono::steady_clock::now() - since >= std::chrono::seconds(10)) {
            since = std::chrono::steady_clock::now();
            uint32_t gpuCount = 0U;
            double busy = 0.0, busyMax = 0.0, turn = 0.0, turnMax = 0.0;
            if (TakeGpuWatch(&gpuCount, &busy, &busyMax, &turn, &turnMax))
                Log("GPU per picture (fake headset): %u in 10 s, busy %.2f ms mean, %.1f longest; submit to done %.2f ms mean, "
                    "%.1f longest", gpuCount, busy, busyMax, turn, turnMax);
        }
    }
    return true;
}

void NotePictureParts(const VkRect2D parts[2], const Fast::Vr::Fov* fields) {
    gPictureParts[0] = parts[0], gPictureParts[1] = parts[1];
    Fast::Vr::gPicturePartWidth.store(parts[0].extent.width, std::memory_order_relaxed);
    Fast::Vr::gPicturePartHeight.store(parts[0].extent.height, std::memory_order_relaxed);
    gPicturePartsNoted = true;
    gMirrorPartsNoted = true;
    gPictureFieldsNoted = fields != nullptr;
    if (fields != nullptr) gPictureFields[0] = fields[0], gPictureFields[1] = fields[1];
    Fast::Vr::gPictureIsEyes.store(true);
}

bool RecordFrameCopy(VkCommandBuffer command, VkImage source, VkFormat format, VkImageLayout sourceLayout,
                     VkOffset2D offset, VkExtent2D extent, const VkRect2D* cinemaPicture) {
    return RecordCopy(kMainSet, command, source, format, sourceLayout, offset, extent, false, cinemaPicture);
}

bool RecordLowerScreenCopy(VkCommandBuffer command, VkImage source, VkFormat format, VkImageLayout sourceLayout,
                           VkExtent2D extent) {
    static bool reported = false;
    // The console's framebuffer is the screen transposed: rows reversed here, and the panel turns
    // it a quarter (LowerScreenPanel) when it is portrait.
    const bool flip = extent.height > extent.width;
    const bool recorded = RecordCopy(kLowerSet, command, source, format, sourceLayout, {0, 0}, extent, flip);
    if (recorded && !reported) {
        reported = true;
        Log("lower screen: %u x %u display image goes to the %s", extent.width, extent.height,
            Fast::Vr::Fake() ? "fake headset's held copies" : "headset");
    }
    return recorded;
}

// ---- the eyes' picture drawn straight into headset images (gfx_vulkan_openxr.h)
namespace {

bool DirectEnabled() {
    // On unless switched off (TRIAEVUM_VR_DIRECT=0: the copies). Measured on the Quest 3 in play
    // (Hyrule Field, 60 pictures a second on 120 Hz, the GPU's own memory report): with the copies the game
    // holds 2.7 GB of GPU memory, 1.9 GB of it the driver's for the recorded copies (CachedHeldCopies) - each
    // copy of the 3360 x 1760 picture keeps 90 MB of its own (16 bytes a pixel) for as long as it stays
    // recorded, and there are 15 (5 held images x 3 headset images). Drawn straight in, 1.17 GB, with the
    // GPU's and the render thread's time on a picture and the stale frames much the same. Recording each copy
    // again instead (TRIAEVUM_VR_COPY_CACHE=0) frees the 90 MB, but the driver takes and gives it back every
    // copy: 1.06 GB, 40 pictures a second. The copies go through a staging image (CopyStageEnabled): 3 of
    // those scratches, not 15.
    static const bool enabled = [] {
        const char* value = std::getenv("TRIAEVUM_VR_DIRECT");
        if (value != nullptr && value[0] != 0) return value[0] != '0';
        return true;
    }();
    return enabled;
}

// The fake headset's slots: plain images of its own, one a slot (render thread, under HeldMutex)
void DestroyFakeDirect() {
    auto& x = X();
    for (auto& slot : x.Direct) {
        if (slot.Handle == XR_NULL_HANDLE && slot.Count != 0U) {
            for (uint32_t index = 0; index < slot.Count; ++index) vkDestroyImage(x.Device, x.DirectImages[slot.First + index], nullptr);
            if (slot.Memory != VK_NULL_HANDLE) vkFreeMemory(x.Device, slot.Memory, nullptr);
        }
        slot = {};
    }
    x.DirectImages.clear();
    x.DirectMade = false;
    x.DirectLatest = x.DirectDrawing = -1;
}

bool MakeFakeDirect(VkFormat format, VkExtent2D extent) {
    auto& x = X();
    DestroyFakeDirect();
    for (int index = 0; index < XrState::kDirectSlots; ++index) {
        auto& slot = x.Direct[index];
        VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = format;
        imageInfo.extent = {extent.width, extent.height, 1U};
        imageInfo.mipLevels = 1U;
        imageInfo.arrayLayers = 1U;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                          VK_IMAGE_USAGE_SAMPLED_BIT;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage image = VK_NULL_HANDLE;
        VkMemoryRequirements requirements{};
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        bool made = vkCreateImage(x.Device, &imageInfo, nullptr, &image) == VK_SUCCESS;
        if (made) {
            vkGetImageMemoryRequirements(x.Device, image, &requirements);
            allocation.allocationSize = requirements.size;
            allocation.memoryTypeIndex = MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            made = allocation.memoryTypeIndex != UINT32_MAX &&
                   vkAllocateMemory(x.Device, &allocation, nullptr, &slot.Memory) == VK_SUCCESS &&
                   vkBindImageMemory(x.Device, image, slot.Memory, 0) == VK_SUCCESS;
        }
        if (!made) {
            if (image != VK_NULL_HANDLE) vkDestroyImage(x.Device, image, nullptr);
            if (slot.Memory != VK_NULL_HANDLE) vkFreeMemory(x.Device, slot.Memory, nullptr);
            slot = {};
            DestroyFakeDirect();
            Log("direct pictures: the fake headset's slot images (%u x %u) could not be made", extent.width, extent.height);
            return false;
        }
        slot.First = static_cast<uint32_t>(x.DirectImages.size());
        slot.Count = 1U;
        x.DirectImages.push_back(image);
    }
    x.DirectFormat = format, x.DirectExtent = extent;
    x.DirectMade = true;
    x.DirectGeneration.fetch_add(1U);
    Log("direct pictures: %d slots of %u x %u (the fake headset's own images)", XrState::kDirectSlots, extent.width, extent.height);
    return true;
}

// The slot acquired for the frame is given back (real: released to the runtime), its picture told
// (publish) or not
void FinishDirectDrawing(bool publish) {
    auto& x = X();
    int drawing = -1;
    XrSwapchain handle = XR_NULL_HANDLE, warp[4] = {};
    {
        std::scoped_lock lock(x.HeldMutex);
        drawing = x.DirectDrawing;
        if (drawing < 0) return;
        handle = x.Direct[drawing].Handle;
        if (std::exchange(x.WarpSlots[drawing].Held, false))
            std::copy(std::begin(x.WarpSlots[drawing].Handles), std::end(x.WarpSlots[drawing].Handles), std::begin(warp));
    }
    if (handle != XR_NULL_HANDLE) {
        // The runtime may use the session's queue in this call: the headset thread's
        std::scoped_lock queueLock(x.QueueMutex);
        XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        const XrResult released = x.xrReleaseSwapchainImage(handle, &releaseInfo);
        if (released != XR_SUCCESS) {
            static bool reported = false;
            if (!reported) Log("direct pictures: xrReleaseSwapchainImage failed (%s)", XrError(released)), reported = true;
            publish = false;
        }
        for (XrSwapchain image : warp)
            if (image != XR_NULL_HANDLE) x.xrReleaseSwapchainImage(image, &releaseInfo);
    }
    std::scoped_lock lock(x.HeldMutex);
    auto& slot = x.Direct[drawing];
    if (publish && x.DirectPendingValid) {
        slot.Info = x.DirectPending;
        x.DirectLatest = drawing;
    }
    x.DirectPendingValid = false;
    x.DirectDrawing = -1;
}

} // namespace

void DirectWant(VkFormat format, VkExtent2D extent) {
    auto& x = X();
    if (!DirectEnabled()) return;
    // Kept whether or not a headset is bound yet: its thread makes them once its session runs
    std::scoped_lock lock(x.HeldMutex);
    x.DirectWantFormat = format, x.DirectWantExtent = extent;
    // The fake headset has no thread of its own: made here, at once
    if (x.FakeBound && !x.DirectInUse && !x.DirectFailed &&
        !(x.DirectMade && x.DirectFormat == format && x.DirectExtent.width == extent.width &&
          x.DirectExtent.height == extent.height)) {
        if (extent.width == 0U || extent.height == 0U) {
            if (x.DirectMade) DestroyFakeDirect(), x.DirectGeneration.fetch_add(1U);
        } else if (!MakeFakeDirect(format, extent)) {
            x.DirectFailed = true;
        }
    }
}

void DirectDrop() {
    auto& x = X();
    FinishDirectDrawing(false);
    std::scoped_lock lock(x.HeldMutex);
    x.DirectInUse = false;
}

bool DirectAdopt(VkFormat format, VkExtent2D extent, uint32_t* count, VkImage* images, uint32_t capacity) {
    auto& x = X();
    if (!DirectEnabled()) return false;
    std::scoped_lock lock(x.HeldMutex);
    // A session that does not run takes no pictures: the renderer keeps its own canvas meanwhile
    if (x.Bound.load() && !Fast::Vr::S().Running.load()) return false;
    if (!x.DirectMade || x.DirectFailed || x.DirectFormat != format || x.DirectExtent.width != extent.width ||
        x.DirectExtent.height != extent.height || x.DirectImages.empty() || x.DirectImages.size() > capacity)
        return false;
    *count = static_cast<uint32_t>(x.DirectImages.size());
    std::copy(x.DirectImages.begin(), x.DirectImages.end(), images);
    x.DirectInUse = true;
    return true;
}

uint32_t DirectGeneration() { return X().DirectGeneration.load(); }

// A headset's slots are swapchains of the sRGB format (EnsureDirect makes no others); the fake headset's are
// plain images of the canvas's own format (MakeFakeDirect)
bool DirectImagesSrgb() { return X().Bound.load(); }

VkImageLayout DirectRestLayout() { return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; }

int DirectBegin() {
    auto& x = X();
    FinishDirectDrawing(false);   // A frame that never reached its end
    int chosen = -1;
    XrSwapchain handle = XR_NULL_HANDLE;
    {
        std::scoped_lock lock(x.HeldMutex);
        if (!x.DirectMade || !x.DirectInUse || x.DirectFailed) return -1;
        if (x.Bound.load() && !Fast::Vr::S().Running.load()) return -1;   // The session stopped
        uint64_t completed = 0;
        x.GetCounter(x.Device, x.Timeline, &completed);
        // As the held images: the newest written (maybe still on the GPU), the newest finished (what the
        // headset takes next) and the one it shows stay; of the rest the oldest
        int newestFinished = -1;
        for (int index = 0; index < XrState::kDirectSlots; ++index) {
            const auto& info = x.Direct[index].Info;
            if (info.Frame != 0U && info.Value <= completed &&
                (newestFinished < 0 || info.Frame > x.Direct[newestFinished].Info.Frame))
                newestFinished = index;
        }
        for (int index = 0; index < XrState::kDirectSlots; ++index) {
            const auto& slot = x.Direct[index];
            if (index == x.DirectLatest || index == newestFinished || slot.Shown) continue;
            if (chosen < 0 || slot.Info.Frame < x.Direct[chosen].Info.Frame) chosen = index;
        }
        if (chosen < 0) return -1;
        x.Direct[chosen].Info.Frame = 0U;   // Its picture is gone: the headset must not take it now
        x.DirectDrawing = chosen;
        x.DirectPendingValid = false;
        handle = x.Direct[chosen].Handle;
    }
    uint32_t image = 0U;
    if (handle != XR_NULL_HANDLE) {
        XrResult result = XR_SUCCESS;
        // Split direct-frame stalls without changing queue ownership. Clock reads
        // and slow-frame logging are opt-in via the existing frame-start probe.
        static const bool trace = [] {
            const char* value = std::getenv("TRIAEVUM_FRAME_START_TIMING");
            return value && std::string_view(value) == "1";
        }();
        using Clock = std::chrono::steady_clock;
        const auto start = trace ? Clock::now() : Clock::time_point{};
        auto locked = start;
        VkExtent2D inner{}, margin{};
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        XrSwapchain warp[4] = {};
        uint32_t warpImages[4] = {}, warpCounts[4] = {};
        int warpTaken = 0;
        if (MotionWanted(&inner, &margin, &depthFormat)) {
            std::scoped_lock lock(x.HeldMutex);
            const auto& own = x.WarpSlots[chosen];
            for (int item = 0; own.Made && !own.Held && !x.WarpSlotsFailed && item < 4; ++item)
                warp[item] = own.Handles[item], warpCounts[item] = static_cast<uint32_t>(own.Images[item].size());
        }
        {
            std::scoped_lock queueLock(x.QueueMutex);
            if (trace) locked = Clock::now();
            XrSwapchainImageAcquireInfo acquireInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            result = x.xrAcquireSwapchainImage(handle, &acquireInfo, &image);
            while (result == XR_SUCCESS && warpTaken < 4 && warp[warpTaken] != XR_NULL_HANDLE &&
                   x.xrAcquireSwapchainImage(warp[warpTaken], &acquireInfo, &warpImages[warpTaken]) == XR_SUCCESS)
                ++warpTaken;
        }
        if (warpTaken != 0) {
            bool ready = warpTaken == 4;
            XrSwapchainImageWaitInfo warpWait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
            warpWait.timeout = 100000000LL;
            for (int item = 0; item < warpTaken; ++item)
                ready = x.xrWaitSwapchainImage(warp[item], &warpWait) == XR_SUCCESS && warpImages[item] < warpCounts[item] && ready;
            if (!ready) {
                Log("Application SpaceWarp: a picture's own images could not be had: handed over as each is shown");
                std::scoped_lock queueLock(x.QueueMutex);
                XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                for (int item = 0; item < warpTaken; ++item) x.xrReleaseSwapchainImage(warp[item], &releaseInfo);
            }
            std::scoped_lock lock(x.HeldMutex);
            x.WarpSlots[chosen].Held = ready;
            std::copy(std::begin(warpImages), std::end(warpImages), std::begin(x.WarpSlots[chosen].Acquired));
            if (!ready) x.WarpSlotsFailed = true;
        }
        const auto afterAcquire = trace ? Clock::now() : start;
        bool acquired = result == XR_SUCCESS;
        if (acquired) {
            XrSwapchainImageWaitInfo imageWait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
            imageWait.timeout = 1000000000LL;
            result = x.xrWaitSwapchainImage(handle, &imageWait);
        }
        if (trace) {
            const auto end = Clock::now();
            if (end - start >= std::chrono::milliseconds(4)) {
                using Millis = std::chrono::duration<double, std::milli>;
                Log("direct start tick=%llu slot=%d queue_ms=%.3f acquire_ms=%.3f wait_ms=%.3f result=%d",
                    static_cast<unsigned long long>(Fast::Vr::HeadsetFrameCount()), chosen,
                    Millis(locked - start).count(), Millis(afterAcquire - locked).count(),
                    Millis(end - afterAcquire).count(), static_cast<int>(result));
            }
        }
        std::scoped_lock lock(x.HeldMutex);
        if (result != XR_SUCCESS || image >= x.Direct[chosen].Count) {
            Log("direct pictures: a slot's image could not be had (%s%s): the copies from now on", XrError(result),
                acquired ? ", waiting for it" : "");
            // An image acquired and not waited for is released all the same: FinishDirectDrawing
            x.DirectFailed = true;
            if (!acquired) x.DirectDrawing = -1;
            x.DirectGeneration.fetch_add(1U);
            return -1;
        }
    }
    std::scoped_lock lock(x.HeldMutex);
    x.Direct[chosen].Acquired = image;
    return static_cast<int>(x.Direct[chosen].First + image);
}

bool DirectRecordEnd(VkCommandBuffer command, VkImage image, VkFormat format, VkExtent2D extent,
                     const VkRect2D* cinemaPicture) {
    auto& x = X();
    // The canvas was left in PRESENT_SRC by the renderer's passes: the headset takes its images as colour
    // attachments
    ImageBarrier(command, image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                 VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                 VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT |
                     VK_ACCESS_TRANSFER_READ_BIT,
                 VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    const bool active = (x.Bound.load() && Fast::Vr::S().Running.load()) || x.FakeBound;
    std::scoped_lock lock(x.HeldMutex);
    if (x.DirectDrawing < 0 || !active) return false;
    ++x.RenderFrames;
    // Held images the copies retired - the lower screen's, the HUD's - go here too
    for (auto it = x.RetiredImages.begin(); it != x.RetiredImages.end();) {
        if (it->Frame + 8U < x.RenderFrames) {
            vkDestroyImage(x.Device, it->Image, nullptr);
            vkFreeMemory(x.Device, it->Memory, nullptr);
            it = x.RetiredImages.erase(it);
        } else {
            ++it;
        }
    }
    HeldImage& held = x.DirectPending;
    held = {};
    held.Image = image;
    held.Width = extent.width, held.Height = extent.height;
    held.Format = format;
    NotePicture(kMainSet, held, {0, 0}, extent, cinemaPicture);
    x.DirectPendingValid = true;
    return true;
}

void DirectSubmitted() { FinishDirectDrawing(true); }

std::atomic<bool> gMotionDumpAsk{false};

bool MotionWanted(VkExtent2D* inner, VkExtent2D* margin, VkFormat* depthFormat) {
    auto& x = X();
    // TRIAEVUM_VR_MOTION_TEST=1, the PC: the pass drawn at the Quest 3's size without a headset, for its dumps
    static const bool test = [] {
        const char* value = std::getenv("TRIAEVUM_VR_MOTION_TEST");
        return value != nullptr && value[0] == '1';
    }();
    if (test) {
        *inner = {420U, 440U};
        *margin = SpaceWarpMargin(420U, 440U);
        *depthFormat = VK_FORMAT_D32_SFLOAT;
        return true;
    }
    const auto& settings = Fast::Vr::CurrentSettings();
    const int format = x.SpaceWarpDepthFormat.load();
    if (settings.SpaceWarpMotion == 0 || settings.SpaceWarpHz == 0U || !x.SpaceWarpExtension || x.SpaceWarpDead.load() ||
        format == 0 || x.SpaceWarpWidth == 0U || x.SpaceWarpHeight == 0U)
        return false;
    *inner = {x.SpaceWarpWidth, x.SpaceWarpHeight};
    *margin = SpaceWarpMargin(x.SpaceWarpWidth, x.SpaceWarpHeight);
    *depthFormat = static_cast<VkFormat>(format);
    return true;
}

int DirectDrawingSlot() {
    auto& x = X();
    std::scoped_lock lock(x.HeldMutex);
    return x.DirectDrawing;
}

void NoteMotion(VkCommandBuffer command, VkImage color, VkImage depth) {
    auto& x = X();
    std::scoped_lock lock(x.HeldMutex);
    if (!x.DirectPendingValid) return;
    const int slot = x.DirectDrawing;
    if (slot < 0 || !x.WarpSlots[slot].Held) {
        x.DirectPending.MotionColor = color;   // Copied as the picture is shown
        x.DirectPending.MotionDepth = depth;
        return;
    }
    const auto& own = x.WarpSlots[slot];
    const VkImageAspectFlags depthAspect = x.SpaceWarpDepthFormat.load() == VK_FORMAT_D24_UNORM_S8_UINT
                                               ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT
                                               : VK_IMAGE_ASPECT_DEPTH_BIT;
    const VkExtent2D margin = SpaceWarpMargin(x.SpaceWarpWidth, x.SpaceWarpHeight);
    const VkExtent3D whole{x.SpaceWarpWidth + 2U * margin.width, x.SpaceWarpHeight + 2U * margin.height, 1U};
    VkImageMemoryBarrier barriers[4]{};
    for (int item = 0; item < 4; ++item) {
        auto& barrier = barriers[item];
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = own.Images[item][own.Acquired[item]];
        barrier.subresourceRange = {(item % 2) == 1 ? depthAspect : static_cast<VkImageAspectFlags>(VK_IMAGE_ASPECT_COLOR_BIT),
                                    0, 1, 0, 1};
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    }
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 4, barriers);
    for (int item = 0; item < 4; ++item) {
        VkImageCopy region{};
        region.srcSubresource = {barriers[item].subresourceRange.aspectMask, 0, static_cast<uint32_t>(item / 2), 1};
        region.dstSubresource = {barriers[item].subresourceRange.aspectMask, 0, 0, 1};
        region.extent = whole;
        vkCmdCopyImage(command, (item % 2) == 1 ? depth : color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, barriers[item].image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }
    for (int item = 0; item < 4; ++item) {
        const bool isDepth = (item % 2) == 1;
        auto& barrier = barriers[item];
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = isDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | (isDepth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT
                                                                     : VK_ACCESS_COLOR_ATTACHMENT_READ_BIT);
    }
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                         nullptr, 4, barriers);
    x.DirectPending.WarpSlot = slot;
}

bool WriteDumpPng(const std::string& path, const uint8_t* rgba, uint32_t width, uint32_t height) {
    return WritePng(path, rgba, width, height, false);
}

namespace {

struct HudTarget {
    VkDevice Device = VK_NULL_HANDLE;
    VkImage Color = VK_NULL_HANDLE, Depth = VK_NULL_HANDLE;
    VkDeviceMemory ColorMemory = VK_NULL_HANDLE, DepthMemory = VK_NULL_HANDLE;
    VkImageView ColorView = VK_NULL_HANDLE, DepthView = VK_NULL_HANDLE;
    VkFramebuffer Framebuffer = VK_NULL_HANDLE;
    VkFormat Format = VK_FORMAT_UNDEFINED;
    VkExtent2D Extent{};       // the whole image: the panel, the wheel's square below it
    VkExtent2D Panel{};        // the HUD panel's part (top)
};

HudTarget& Hud() {
    static HudTarget hud;
    return hud;
}

bool CreateBoundImage(VkDevice device, VkFormat format, VkExtent2D extent, VkImageUsageFlags usage, VkImage* image,
                      VkDeviceMemory* memory) {
    VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = format;
    imageInfo.extent = {extent.width, extent.height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = usage;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device, &imageInfo, nullptr, image) != VK_SUCCESS) {
        *image = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device, *image, &requirements);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    return allocation.memoryTypeIndex != UINT32_MAX &&
           vkAllocateMemory(device, &allocation, nullptr, memory) == VK_SUCCESS &&
           vkBindImageMemory(device, *image, *memory, 0) == VK_SUCCESS;
}

VkImageView CreateView(VkDevice device, VkImage image, VkFormat format, VkImageAspectFlags aspect) {
    VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    viewInfo.image = image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.subresourceRange = {aspect, 0, 1, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    return vkCreateImageView(device, &viewInfo, nullptr, &view) == VK_SUCCESS ? view : VK_NULL_HANDLE;
}

} // namespace

bool HudCreate(VkDevice device, VkFormat colorFormat, VkFormat depthFormat, VkRenderPass overlayPass) {
    HudDestroy();
    uint32_t width = 0, height = 0;
    // The panel exists whether or not the cinema has the HUD in its picture now
    if (!Fast::Vr::HudExtent(false, &width, &height) || overlayPass == VK_NULL_HANDLE) return false;
    auto& hud = Hud();
    hud.Device = device;
    hud.Format = colorFormat;
    uint32_t wheelX = 0, wheelY = 0, wheelSide = 0;
    (void)Fast::Vr::HudWheelRegion(&wheelX, &wheelY, &wheelSide);
    hud.Panel = {width, height};
    hud.Extent = {width, height + wheelSide};
    const bool depthStencil = depthFormat == VK_FORMAT_D24_UNORM_S8_UINT || depthFormat == VK_FORMAT_D32_SFLOAT_S8_UINT ||
                              depthFormat == VK_FORMAT_D16_UNORM_S8_UINT;
    bool created =
        CreateBoundImage(device, colorFormat, hud.Extent,
                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                         &hud.Color, &hud.ColorMemory) &&
        CreateBoundImage(device, depthFormat, hud.Extent, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, &hud.Depth,
                         &hud.DepthMemory);
    if (created) {
        hud.ColorView = CreateView(device, hud.Color, colorFormat, VK_IMAGE_ASPECT_COLOR_BIT);
        hud.DepthView = CreateView(device, hud.Depth, depthFormat,
                                   VK_IMAGE_ASPECT_DEPTH_BIT | (depthStencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0U));
        created = hud.ColorView != VK_NULL_HANDLE && hud.DepthView != VK_NULL_HANDLE;
    }
    if (created) {
        const VkImageView attachments[] = {hud.ColorView, hud.DepthView};
        VkFramebufferCreateInfo framebufferInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        framebufferInfo.renderPass = overlayPass;
        framebufferInfo.attachmentCount = 2;
        framebufferInfo.pAttachments = attachments;
        // The whole image: the item wheel, the wrist panel and the item grid are drawn below the
        // panel's part (a framebuffer of the panel's height alone clips them on a tiled GPU, the
        // Quest's, where they never showed)
        framebufferInfo.width = hud.Extent.width;
        framebufferInfo.height = hud.Extent.height;
        framebufferInfo.layers = 1;
        created = vkCreateFramebuffer(device, &framebufferInfo, nullptr, &hud.Framebuffer) == VK_SUCCESS;
    }
    if (!created) {
        Log("cannot create the HUD panel image (%u x %u): the HUD stays in the picture", width, height);
        HudDestroy();
        return false;
    }
    static bool reported = false;
    if (!reported) Log("HUD panel %u x %u: the HUD is drawn apart from the picture", width, height), reported = true;
    return true;
}

void HudDestroy() {
    auto& hud = Hud();
    if (hud.Device == VK_NULL_HANDLE) return;
    if (hud.Framebuffer != VK_NULL_HANDLE) vkDestroyFramebuffer(hud.Device, hud.Framebuffer, nullptr);
    if (hud.ColorView != VK_NULL_HANDLE) vkDestroyImageView(hud.Device, hud.ColorView, nullptr);
    if (hud.DepthView != VK_NULL_HANDLE) vkDestroyImageView(hud.Device, hud.DepthView, nullptr);
    if (hud.Color != VK_NULL_HANDLE) vkDestroyImage(hud.Device, hud.Color, nullptr);
    if (hud.Depth != VK_NULL_HANDLE) vkDestroyImage(hud.Device, hud.Depth, nullptr);
    if (hud.ColorMemory != VK_NULL_HANDLE) vkFreeMemory(hud.Device, hud.ColorMemory, nullptr);
    if (hud.DepthMemory != VK_NULL_HANDLE) vkFreeMemory(hud.Device, hud.DepthMemory, nullptr);
    hud = HudTarget{};
}

bool HudFramebuffer(VkFramebuffer* framebuffer, VkExtent2D* extent, bool imgui) {
    const auto& hud = Hud();
    // ImGui reaches the panel in a flat cinema too while a menu is on it, and the host UI as well while the
    // preparation screen (SetPreparationCover, drawn in the pause panel's stone by the host UI) is
    if (hud.Framebuffer == VK_NULL_HANDLE ||
        (Fast::Vr::RenderCinema() && !Fast::Vr::CinemaStereo() &&
         !((imgui && Fast::Vr::S().MenuOpen.load()) || Fast::Vr::PreparationCover())))
        return false;
    *framebuffer = hud.Framebuffer;
    *extent = hud.Extent;   // the framebuffer's: the whole image (the panel, the wheel, the wrist, the grid)
    return true;
}

bool HudPanelExtent(VkExtent2D* extent) {
    const auto& hud = Hud();
    if (hud.Color == VK_NULL_HANDLE) return false;
    *extent = hud.Panel;
    return true;
}

bool HudImage(VkImage* image, VkImageView* view, VkFormat* format, VkExtent2D* extent) {
    const auto& hud = Hud();
    if (hud.Color == VK_NULL_HANDLE) return false;
    *image = hud.Color;
    *view = hud.ColorView;
    *format = hud.Format;
    *extent = hud.Extent;
    return true;
}

void NoteHudWords(float x, float y, float width, float height, float scale, float panelX, float panelY) {
    gHudWords = {true, x, y, width, height, scale, panelX, panelY};
}

void HudBeginFrame(VkCommandBuffer command) {
    const auto& hud = Hud();
    if (hud.Color == VK_NULL_HANDLE) return;
    gHudWords = {};
    ImageBarrier(command, hud.Color, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                 VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                 VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    const VkClearColorValue transparent{};
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(command, hud.Color, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &transparent, 1, &range);
    ImageBarrier(command, hud.Color, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                 VK_ACCESS_TRANSFER_WRITE_BIT,
                 VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT,
                 VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
}

namespace {
// Tests: TRIAEVUM_VR_DIALOGUE_TRACE, how and where the headset would show the dialogue with each picture
void TraceDialogueBubble(const Fast::Vr::DialoguePage& hud) {
    static const bool trace = std::getenv("TRIAEVUM_VR_DIALOGUE_TRACE") != nullptr;
    Fast::Vr::HeadState head;
    if (!trace || !Fast::Vr::LatestHead(&head)) return;
    static Fast::Vr::DialogueBubble bubble;
    static const auto began = std::chrono::steady_clock::now();
    static auto then = began;
    const auto now = std::chrono::steady_clock::now();
    const auto& settings = Fast::Vr::CurrentSettings();
    const auto page = Fast::Vr::DialogueNow(hud);
    const auto told = Fast::Vr::LatestDialogueSpeaker();
    float corner[2], pixel = 0.0F, kept[4];
    Fast::Vr::TopScreenOnPanel(0.0F, 0.0F, 400.0F / 240.0F, corner, &pixel);
    const float unit = pixel * settings.HudWidth / std::max(0.1F, settings.HudDistance) * settings.DialogueSize;
    const bool was = bubble.Change.Shown();
    bubble.Update(page, told, head.Head.Position, head.Head.Orientation, unit, settings.DialogueInFront,
                  std::chrono::duration<float>(now - then).count());
    then = now;
    if (!was && !bubble.Change.Shown()) return;
    const auto& placed = bubble.Pose;
    const bool cut = bubble.Change.Kept(kept);
    const float *p = placed.Position, *q = placed.Orientation, *e = head.Head.Position, *o = head.Head.Orientation, *f = told.Face;
    std::fprintf(stderr, "TRIAEVUM_VR dialogue pose: %.4f %.4f %.4f %.5f %.5f %.5f %.5f away %.3f unit %.6f pixel %.6f corner %.5f %.5f head %.4f %.4f %.4f "
                 "%.5f %.5f %.5f %.5f face %.4f %.4f %.4f known %d side %d pitch %.1f yaw %.1f size %.2f crown %.3f brow %.3f chin %.3f at %.3f background %.2f "
                 "share %.2f words %.2f bubble %.1f %.1f kept %d %.0f %.0f %.0f %.0f talk %u page %u %s%s%s%s\n",
                 p[0], p[1], p[2], q[0], q[1], q[2], q[3], placed.Distance, unit, pixel, corner[0], corner[1], e[0], e[1], e[2], o[0], o[1], o[2], o[3],
                 f[0], f[1], f[2], told.Known ? 1 : 0, static_cast<int>(told.Side), placed.Pitch / Fast::Vr::DialoguePlacer::kDegree,
                 placed.Yaw / Fast::Vr::DialoguePlacer::kDegree, told.Size, told.Crown, told.Brow, told.Chin,
                 std::chrono::duration<float>(now - began).count(), Fast::Vr::DialogueBackground(settings.DialogueOpacity), bubble.Change.Background(),
                 bubble.Change.Words(page), bubble.Change.Size(0), bubble.Change.Size(1), cut ? 1 : 0, kept[0], kept[1], kept[2], kept[3], told.Talk,
                 page.Number, page.Shown ? "shown" : "none", page.Turning ? " turning" : "", page.Closing ? " closing" : "", page.Opening ? " opening" : "");
}
} // namespace

bool RecordHudCopy(VkCommandBuffer command) {
    const auto& hud = Hud();
    if (hud.Color == VK_NULL_HANDLE) return false;
    // A flat cinema draws its UI on the picture: the HUD panel's image is not copied there - but once, cleared, as the
    // cinema begins, so the panel never keeps the last picture of play (a pause panel's "Quit to the title?") with its
    // menu state for whatever shows the HUD next
    static bool clearedForCinema = false;
    if (Fast::Vr::RenderCinema() && !Fast::Vr::CinemaStereo() && !Fast::Vr::S().MenuOpen.load() &&
        !Fast::Vr::PreparationCover()) {
        if (std::exchange(clearedForCinema, true) || !Fast::Vr::SmoothTransitions()) return false;
        Fast::Vr::gRenderMenu.store(0U);   // Nothing of a menu is drawn in it
        Fast::Vr::SetRenderDialogue({});
    } else {
        clearedForCinema = false;
    }
    return RecordCopy(kHudSet, command, hud.Color, hud.Format, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, {0, 0}, hud.Extent);
}

// The held pictures (each set's latest: the eyes, the lower screen, the HUD) as PNGs in `folder` (written on a thread of their own)
// Render thread: the copy waits on the headset's queue
void DumpSets(const std::string& folder, const std::string& numbered, bool mainOnly) {
    auto& x = X();
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.queueFamilyIndex = x.Family;
    if (vkCreateCommandPool(x.Device, &poolInfo, nullptr, &pool) != VK_SUCCESS) return;
    for (int set = 0; set < kSets; ++set) {
        if (mainOnly && set != kMainSet) continue;
        HeldImage held;
        bool direct = false;   // A picture drawn straight into a slot's image: it rests as a colour attachment
        {
            std::scoped_lock lock(x.HeldMutex);
            const int latest = x.Sets[set].Latest;
            if (set == kMainSet && x.DirectLatest >= 0 && x.Direct[x.DirectLatest].Info.Frame != 0U &&
                (latest < 0 || x.Direct[x.DirectLatest].Info.Frame > x.Sets[set].Held[latest].Frame)) {
                held = x.Direct[x.DirectLatest].Info;
                direct = true;
            } else if (latest < 0) {
                Log("dump: no %s held yet", SetName(set));
                continue;
            } else {
                held = x.Sets[set].Held[latest];
                // A black-watch dump: the picture it found, freed for reuse once read below
                if (set == kMainSet && gDumpHeldSlot >= 0) held = x.Sets[set].Held[gDumpHeldSlot];
            }
        }
        VkSemaphoreWaitInfo waitInfo{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        waitInfo.semaphoreCount = 1;
        waitInfo.pSemaphores = &x.Timeline;
        waitInfo.pValues = &held.Value;
        if (x.WaitSemaphores(x.Device, &waitInfo, 2000000000ULL) != VK_SUCCESS) continue;
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(held.Width) * held.Height * 4U;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bufferInfo.size = bytes;
        bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (vkCreateBuffer(x.Device, &bufferInfo, nullptr, &buffer) != VK_SUCCESS) continue;
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(x.Device, buffer, &requirements);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = MemoryType(requirements.memoryTypeBits,
                                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkCommandBuffer command = VK_NULL_HANDLE;
        VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        commandInfo.commandPool = pool;
        commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        commandInfo.commandBufferCount = 1;
        if (allocation.memoryTypeIndex != UINT32_MAX &&
            vkAllocateMemory(x.Device, &allocation, nullptr, &memory) == VK_SUCCESS &&
            vkBindBufferMemory(x.Device, buffer, memory, 0) == VK_SUCCESS &&
            vkAllocateCommandBuffers(x.Device, &commandInfo, &command) == VK_SUCCESS) {
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkBeginCommandBuffer(command, &begin);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {held.Width, held.Height, 1};
            if (direct)
                ImageBarrier(command, held.Image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            vkCmdCopyImageToBuffer(command, held.Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
            if (direct)
                ImageBarrier(command, held.Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                             VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
            vkEndCommandBuffer(command);
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &command;
            void* mapped = nullptr;
            const VkQueue queue = x.FakeBound ? x.RenderQueue : x.Queue;
            bool copied = false;
            {
                std::unique_lock<std::timed_mutex> queueLock;
                if (!x.FakeBound) queueLock = std::unique_lock<std::timed_mutex>(x.QueueMutex);
                copied = vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS &&
                         vkQueueWaitIdle(queue) == VK_SUCCESS;
            }
            if (set == kMainSet && gDumpHeldSlot >= 0) {
                std::scoped_lock lock(x.HeldMutex);
                x.Sets[kMainSet].Held[gDumpHeldSlot].XrBusy = false;
                gDumpHeldSlot = -1;
            }
            if (copied && vkMapMemory(x.Device, memory, 0, bytes, 0, &mapped) == VK_SUCCESS) {
                // The pixels copied out once (mapped memory is slow to read) and the PNGs made on a thread of their
                // own: compressing a 4200 x 2200 picture here would hold the game for about 2 s.
                auto image = std::make_shared<std::vector<uint8_t>>(static_cast<const uint8_t*>(mapped),
                                                                    static_cast<const uint8_t*>(mapped) + bytes);
                vkUnmapMemory(x.Device, memory);
                const bool bgra = held.Format == VK_FORMAT_B8G8R8A8_UNORM || held.Format == VK_FORMAT_B8G8R8A8_SRGB;
                const std::string path = std::string(folder) + (set == kMainSet ? "/vr_picture" : set == kLowerSet ? "/vr_lower_screen" : "/vr_hud") +
                                         numbered + ".png";
                // What the cinema screen shows: the picture's 16:9 part of the canvas - in 3D each eye's window,
                // slid apart as the headset shows them
                const bool cinemaCrop = set == kMainSet && held.Cinema;
                const bool stereoScreen = cinemaCrop && held.Stereo && Fast::Vr::CurrentSettings().CinemaDepth > 0.0F;
                const uint32_t slide = stereoScreen
                    ? static_cast<uint32_t>(std::lround(Fast::Vr::CinemaPictureShift() * static_cast<float>(held.CinemaPicture.extent.width)))
                    : 0U;
                const uint32_t width = held.Width, height = held.Height;
                const int format = static_cast<int>(held.Format);
                const VkRect2D cinemaPicture = held.CinemaPicture;
                const std::string base = std::string(folder);
                const float curtain = Fast::Vr::CurtainLevel();
                char page[224] = "";
                if (held.Words.Shown)
                    std::snprintf(page, sizeof(page), ", %s image %.0f %.0f %.0f %.0f, larger copy at %.2f %.2f %.2f %.2f x %.4f of %.0f %.0f",
                                  held.Dialogue.Shown ? "dialogue" : "message box", held.Dialogue.Image[0], held.Dialogue.Image[1],
                                  held.Dialogue.Image[2], held.Dialogue.Image[3], held.Words.X, held.Words.Y, held.Words.Width, held.Words.Height,
                                  held.Words.Scale, held.Words.PanelX, held.Words.PanelY);
                else if (held.Dialogue.Shown)
                    std::snprintf(page, sizeof(page), ", dialogue %.0f %.0f %.0f %.0f image %.0f %.0f %.0f %.0f", held.Dialogue.Bubble[0],
                                  held.Dialogue.Bubble[1], held.Dialogue.Bubble[2], held.Dialogue.Bubble[3], held.Dialogue.Image[0],
                                  held.Dialogue.Image[1], held.Dialogue.Image[2], held.Dialogue.Image[3]);
                std::thread([image, page = std::string(page), path, base, numbered = std::string(numbered), set, bgra, cinemaCrop, stereoScreen, slide,
                             width, height, format, direct, cinemaPicture, curtain] {
                    const uint8_t* pixels = image->data();
                    if (set == kHudSet) {
                        // The HUD over mid grey, as the headset composes it over the picture
                        auto& overGrey = *image;
                        for (size_t at = 0; at + 3 < overGrey.size(); at += 4) {
                            const int behind = (255 - overGrey[at + 3]) * 128 / 255;
                            for (int channel = 0; channel < 3; ++channel)
                                overGrey[at + channel] = static_cast<uint8_t>(std::min(255, overGrey[at + channel] + behind));
                        }
                    }
                    // The curtain as the headset shows it (the compositor's colour scale; the pixels here are stored as seen)
                    if (curtain > 0.001F) {
                        const int keep = static_cast<int>(std::lround((1.0F - curtain) * 256.0F));
                        auto& darkened = *image;
                        for (size_t at = 0; at + 3 < darkened.size(); at += 4)
                            for (int channel = 0; channel < 3; ++channel)
                                darkened[at + channel] = static_cast<uint8_t>(darkened[at + channel] * keep / 256);
                    }
                    const bool written = WritePng(path, pixels, width, height, bgra);
                    Log("dump: %s %u x %u (format %d%s%s) %s %s", SetName(set), width, height, format,
                        direct ? ", drawn straight into its slot" : "", page.c_str(), written ? "written to" : "could not be written to",
                        path.c_str());
                    if (!cinemaCrop) return;
                    VkRect2D r = cinemaPicture;
                    r.offset.x += static_cast<int32_t>(slide);
                    r.extent.width -= slide;
                    std::vector<uint8_t> crop(static_cast<size_t>(r.extent.width) * r.extent.height * 4U);
                    for (uint32_t row = 0; row < r.extent.height; ++row)
                        std::memcpy(crop.data() + static_cast<size_t>(row) * r.extent.width * 4U,
                                    pixels + (static_cast<size_t>(r.offset.y + row) * width + r.offset.x) * 4U,
                                    static_cast<size_t>(r.extent.width) * 4U);
                    const std::string screen = base + "/vr_cinema" + numbered + ".png";
                    const bool cropped = WritePng(screen, crop.data(), r.extent.width, r.extent.height, bgra);
                    Log("dump: cinema screen %u x %u at %d, %d of the canvas %s %s", r.extent.width, r.extent.height,
                        r.offset.x, r.offset.y, cropped ? "written to" : "could not be written to", screen.c_str());
                    if (stereoScreen) {
                        const uint32_t right = width / 2U - slide;
                        for (uint32_t row = 0; row < r.extent.height; ++row)
                            std::memcpy(crop.data() + static_cast<size_t>(row) * r.extent.width * 4U,
                                        pixels + (static_cast<size_t>(r.offset.y + row) * width + right + r.offset.x) * 4U,
                                        static_cast<size_t>(r.extent.width) * 4U);
                        const std::string rightScreen = base + "/vr_cinema_right" + numbered + ".png";
                        Log("dump: the cinema's right eye %s %s",
                            WritePng(rightScreen, crop.data(), r.extent.width, r.extent.height, bgra) ? "written to"
                                                                                                      : "could not be written to",
                            rightScreen.c_str());
                    }
                }).detach();
            }
        }
        if (memory != VK_NULL_HANDLE) vkFreeMemory(x.Device, memory, nullptr);
        vkDestroyBuffer(x.Device, buffer, nullptr);
    }
    vkDestroyCommandPool(x.Device, pool, nullptr);
}

void DebugDump() {
    auto& x = X();
    // The newest picture's frame, copied into a held image or drawn straight into a slot's; 0: none yet.
    // Under HeldMutex.
    const auto latestPictureFrame = [&x] {
        const auto& set = x.Sets[kMainSet];
        const uint64_t held = set.Latest >= 0 ? set.Held[set.Latest].Frame : 0U;
        const uint64_t direct = x.DirectLatest >= 0 ? x.Direct[x.DirectLatest].Info.Frame : 0U;
        return std::max(held, direct);
    };
    static const char* envFolder = std::getenv("TRIAEVUM_VR_DUMP");
    // The fake headset, or a real one (the Quest standalone, where the headset's own pictures are the
    // only way to see what it shows): the copy goes on the headset's queue under its lock
    if (!(x.FakeBound || x.Bound.load())) return;
    // Log an issue's pictures (the VR menu): every set, once, into the issue's folder
    std::string issue;
    {
        std::scoped_lock lock(x.IssueMutex);
        issue.swap(x.IssueFolder);
    }
    if (!issue.empty()) {
        DumpSets(issue, "", false);
        return;
    }
    if (envFolder == nullptr || *envFolder == '\0') return;
    const std::string folder = envFolder;
    // A requested dump: once the frame it was requested in has been copied
    const char* label = x.DumpLabel.load();
    if (label != nullptr) {
        std::scoped_lock lock(x.HeldMutex);
        if (latestPictureFrame() <= x.DumpAfterFrame) label = nullptr;
    }
    if (label != nullptr) x.DumpLabel.store(nullptr);
    // A test's event, DumpPicturesFrom: the numbered dumps again from that time - with TRIAEVUM_VR_DUMP_SECONDS
    // set past the run, they are the event's alone
    static float eventFrom = -1.0F;
    if (const float from = Fast::Vr::gDumpFrom.exchange(-1.0F); from >= 0.0F) eventFrom = from, x.Dumped = false;
    if (label == nullptr && x.Dumped) return;
    static const uint64_t dumpFrame = [] {
        const char* value = std::getenv("TRIAEVUM_VR_DUMP_FRAME");
        return value != nullptr ? std::strtoull(value, nullptr, 10) : 1800ULL;
    }();
    // TRIAEVUM_VR_DUMP_SECONDS: at that many seconds after the start instead of a frame
    static const float dumpSeconds = [] {
        const char* value = std::getenv("TRIAEVUM_VR_DUMP_SECONDS");
        return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
    }();
    // TRIAEVUM_VR_DUMP_EVERY: again every that many seconds (files numbered _1, _2 ...), at most 12 times
    static const float dumpEvery = [] {
        const char* value = std::getenv("TRIAEVUM_VR_DUMP_EVERY");
        return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
    }();
    static float nextDump = dumpSeconds;
    static int dumpCount = 0;
    if (eventFrom >= 0.0F) nextDump = eventFrom, dumpCount = 0, eventFrom = -1.0F;
    const float now = std::chrono::duration<float>(std::chrono::steady_clock::now() - Fast::Vr::S().FakeStart).count();
    if (label != nullptr) {
    } else if (dumpSeconds > 0.0F) {
        if (now < nextDump) return;
    } else if (x.RenderFrames < dumpFrame) {
        return;
    }
    // Not before the headset has a picture (a real headset may still be asleep): try again later
    if (label == nullptr) {
        std::scoped_lock lock(x.HeldMutex);
        if (latestPictureFrame() == 0U) return;
    }
    std::string numbered;
    if (label == nullptr && dumpEvery > 0.0F) {
        numbered = "_" + std::to_string(++dumpCount);
        nextDump = now + dumpEvery;
        // TRIAEVUM_VR_DUMP_COUNT: how many (12 by default, 60 at most) - a transition's frames on one sheet
        static const int dumpMost = [] {
            const char* value = std::getenv("TRIAEVUM_VR_DUMP_COUNT");
            return value != nullptr ? std::clamp(std::atoi(value), 1, 60) : 12;
        }();
        if (dumpCount >= dumpMost) x.Dumped = true;
    } else if (label == nullptr) {
        x.Dumped = true;
    }
    if (label != nullptr) numbered = std::string("_") + label;
    gMotionDumpAsk.store(true);   // SpaceWarp's motion pass dumps its images of the moment too
    DumpSets(folder, numbered, label != nullptr);
}

bool TakeMotionDumpAsk() { return gMotionDumpAsk.exchange(false); }

namespace {

constexpr uint32_t kMirrorSlots = 4;

struct MirrorState {
    VkDevice Device = VK_NULL_HANDLE;
    VkSwapchainKHR Swapchain = VK_NULL_HANDLE;
    std::vector<VkImage> Images;
    std::vector<VkSemaphore> Presented;   // per image
    VkExtent2D Extent{};
    VkCommandPool Pool = VK_NULL_HANDLE;
    VkCommandBuffer Commands[kMirrorSlots] = {};
    VkFence Fences[kMirrorSlots] = {};
    VkSemaphore Acquired[kMirrorSlots] = {};
    bool Pending[kMirrorSlots] = {};      // the slot's fence belongs to a submission
    uint32_t Next = 0;
    uint64_t Presents = 0;
};

MirrorState& Mirror() {
    static MirrorState state;
    return state;
}

} // namespace

bool MirrorCreate(VkPhysicalDevice physicalDevice, VkDevice device, VkSurfaceKHR surface, VkSurfaceFormatKHR format,
                  VkPresentModeKHR presentMode, VkExtent2D extent, uint32_t imageCount, uint32_t queueFamily,
                  VkSurfaceTransformFlagBitsKHR transform) {
    (void)physicalDevice;
    MirrorDestroy();
#if defined(__ANDROID__)
    // Quest standalone: an immersive app's window is never shown (Majora's Mask VR's Quest build has
    // no mirror either); presenting to it would only cost GPU time
    (void)device, (void)surface, (void)format, (void)presentMode, (void)extent, (void)imageCount, (void)queueFamily,
        (void)transform;
    return false;
#endif
    auto& m = Mirror();
    m.Device = device;
    VkSwapchainCreateInfoKHR createInfo{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    createInfo.surface = surface;
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = format.format;
    createInfo.imageColorSpace = format.colorSpace;
    createInfo.imageExtent = extent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    createInfo.preTransform = transform;
    createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    createInfo.presentMode = presentMode;
    createInfo.clipped = VK_TRUE;
    if (vkCreateSwapchainKHR(device, &createInfo, nullptr, &m.Swapchain) != VK_SUCCESS) {
        m.Swapchain = VK_NULL_HANDLE;
        return Log("window mirror: vkCreateSwapchainKHR %u x %u failed", extent.width, extent.height), false;
    }
    uint32_t count = 0;
    vkGetSwapchainImagesKHR(device, m.Swapchain, &count, nullptr);
    m.Images.resize(count);
    vkGetSwapchainImagesKHR(device, m.Swapchain, &count, m.Images.data());
    VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    m.Presented.assign(count, VK_NULL_HANDLE);
    for (auto& semaphore : m.Presented) vkCreateSemaphore(device, &semaphoreInfo, nullptr, &semaphore);
    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = queueFamily;
    vkCreateCommandPool(device, &poolInfo, nullptr, &m.Pool);
    VkCommandBufferAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocateInfo.commandPool = m.Pool;
    allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocateInfo.commandBufferCount = kMirrorSlots;
    vkAllocateCommandBuffers(device, &allocateInfo, m.Commands);
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    for (uint32_t slot = 0; slot < kMirrorSlots; ++slot) {
        vkCreateFence(device, &fenceInfo, nullptr, &m.Fences[slot]);
        vkCreateSemaphore(device, &semaphoreInfo, nullptr, &m.Acquired[slot]);
    }
    m.Extent = extent;
    static bool reported = false;
    if (!reported) Log("window mirror %u x %u: the window shows the left eye of the canvas", extent.width, extent.height), reported = true;
    return true;
}

void MirrorDestroy() {
    auto& m = Mirror();
    if (m.Device == VK_NULL_HANDLE) return;
    DeviceWaitIdle(m.Device);
    for (uint32_t slot = 0; slot < kMirrorSlots; ++slot) {
        if (m.Fences[slot] != VK_NULL_HANDLE) vkDestroyFence(m.Device, m.Fences[slot], nullptr);
        if (m.Acquired[slot] != VK_NULL_HANDLE) vkDestroySemaphore(m.Device, m.Acquired[slot], nullptr);
        m.Fences[slot] = VK_NULL_HANDLE, m.Acquired[slot] = VK_NULL_HANDLE, m.Commands[slot] = VK_NULL_HANDLE;
        m.Pending[slot] = false;
    }
    for (auto semaphore : m.Presented) vkDestroySemaphore(m.Device, semaphore, nullptr);
    m.Presented.clear();
    if (m.Pool != VK_NULL_HANDLE) vkDestroyCommandPool(m.Device, m.Pool, nullptr);
    m.Pool = VK_NULL_HANDLE;
    if (m.Swapchain != VK_NULL_HANDLE) vkDestroySwapchainKHR(m.Device, m.Swapchain, nullptr);
    m.Swapchain = VK_NULL_HANDLE;
    m.Images.clear();
    m.Extent = {};
    m.Device = VK_NULL_HANDLE;
}

VkExtent2D MirrorExtent() { return Mirror().Extent; }

bool MirrorPresent(VkImage canvas, VkExtent2D region, VkQueue graphicsQueue, VkQueue presentQueue,
                   VkImageLayout canvasLayout) {
    auto& m = Mirror();
    // Whether this frame's scan-out noted the eyes' parts of the canvas (both eyes drawn in one pass), and
    // whether the picture is the eyes' at all, not the cinema screen's
    const bool parts = std::exchange(gMirrorPartsNoted, false);
    const bool eyes = !Fast::Vr::RenderCinema();
    if (m.Swapchain == VK_NULL_HANDLE || canvas == VK_NULL_HANDLE || region.width == 0 || region.height == 0) return true;
    const bool trace = m.Presents < 3U;
    const uint32_t slot = m.Next % kMirrorSlots;
    // The desktop is a spectator. Never hold the XR frame for a busy mirror slot.
    if (m.Pending[slot]) {
        const auto status = vkGetFenceStatus(m.Device, m.Fences[slot]);
        if (status == VK_NOT_READY) return true;
        if (status != VK_SUCCESS) return Log("window mirror: fence query failed (%d)", static_cast<int>(status)), false;
    }
    m.Pending[slot] = false;
    uint32_t index = 0;
    // A window that cannot take a frame now (minimised, the compositor busy) skips it
    const VkResult acquired = vkAcquireNextImageKHR(m.Device, m.Swapchain, 0, m.Acquired[slot], VK_NULL_HANDLE, &index);
    if (acquired == VK_TIMEOUT || acquired == VK_NOT_READY) return true;
    if (trace) Log("window mirror: present %llu: acquire %d", static_cast<unsigned long long>(m.Presents), static_cast<int>(acquired));
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) return false;
    if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) {
        static bool reported = false;
        if (!reported) Log("window mirror: vkAcquireNextImageKHR failed (%d)", static_cast<int>(acquired)), reported = true;
        return false;
    }
    ++m.Next;
    vkResetFences(m.Device, 1, &m.Fences[slot]);
    VkCommandBuffer command = m.Commands[slot];
    vkResetCommandBuffer(command, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(command, &begin);
    const VkImage target = m.Images[index];
    ImageBarrier(command, canvas, canvasLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                 VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                 VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    ImageBarrier(command, target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                 VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    const VkClearColorValue black{{0.0F, 0.0F, 0.0F, 1.0F}};
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(command, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    if (eyes) {
        // The eyes' picture fills the window: the part of the left eye's view that has the window's shape,
        // round the point straight ahead (a 16:9 window takes the eye's whole width and the rows round that
        // point). The left eye's picture: the part this frame's scan-out noted, else its whole side.
        const VkRect2D part = parts ? gPictureParts[0] : VkRect2D{{0, 0}, region};
        double x0 = static_cast<double>(std::clamp<int64_t>(part.offset.x, 0, int64_t{region.width} - 1));
        double y0 = static_cast<double>(std::clamp<int64_t>(part.offset.y, 0, int64_t{region.height} - 1));
        double x1 = std::clamp(x0 + part.extent.width, x0 + 1.0, static_cast<double>(region.width));
        double y1 = std::clamp(y0 + part.extent.height, y0 + 1.0, static_cast<double>(region.height));
        // Straight ahead, from the picture's left and top edges, by the tangents of its field of view. A
        // picture not cut to the eye's own view is drawn over both eyes' views: the eye's share of it is
        // taken, so the window shows the same view whichever way the eyes are drawn.
        double ahead[2] = {0.5, 0.5};
        const Fast::Vr::AppliedView view = Fast::Vr::PresentedView();
        const bool cut = parts && gPictureFieldsNoted;
        if (cut || view.HasFrustum) {
            const Fast::Vr::Fov& field = cut ? gPictureFields[0] : view.Frustum;
            double tanLeft = std::tan(field.Left), tanRight = std::tan(field.Right);
            double tanUp = std::tan(field.Up), tanDown = std::tan(field.Down);
            Fast::Vr::Fov eyeFields[2];
            float share[4];
            if (!cut && Fast::Vr::EyeFields(eyeFields) && Fast::Vr::EyeShare(view.Frustum, eyeFields[0], share)) {
                const double across = x1 - x0, down = y1 - y0;
                const double tanAcross = tanRight - tanLeft, tanDownward = tanUp - tanDown;
                x1 = x0 + share[1] * across, x0 += share[0] * across;
                y1 = y0 + share[3] * down, y0 += share[2] * down;
                tanRight = tanLeft + share[1] * tanAcross, tanLeft += share[0] * tanAcross;
                tanDown = tanUp - share[3] * tanDownward, tanUp -= share[2] * tanDownward;
            }
            if (tanRight > tanLeft && tanUp > tanDown) {
                ahead[0] = std::clamp(-tanLeft / (tanRight - tanLeft), 0.0, 1.0);
                ahead[1] = std::clamp(tanUp / (tanUp - tanDown), 0.0, 1.0);
            }
        }
        const double partWidth = std::max(1.0, x1 - x0), partHeight = std::max(1.0, y1 - y0);
        const double shape = static_cast<double>(m.Extent.width) / m.Extent.height;
        double width = partWidth, height = partWidth / shape;
        if (height > partHeight) height = partHeight, width = partHeight * shape;
        const double left = std::clamp(x0 + ahead[0] * partWidth - width * 0.5, x0, x0 + partWidth - width);
        const double top = std::clamp(y0 + ahead[1] * partHeight - height * 0.5, y0, y0 + partHeight - height);
        blit.srcOffsets[0] = {static_cast<int32_t>(std::lround(left)), static_cast<int32_t>(std::lround(top)), 0};
        blit.srcOffsets[1] = {static_cast<int32_t>(std::lround(left + width)), static_cast<int32_t>(std::lround(top + height)), 1};
        blit.srcOffsets[1].x = std::clamp(blit.srcOffsets[1].x, blit.srcOffsets[0].x + 1, static_cast<int32_t>(region.width));
        blit.srcOffsets[1].y = std::clamp(blit.srcOffsets[1].y, blit.srcOffsets[0].y + 1, static_cast<int32_t>(region.height));
        blit.dstOffsets[1] = {static_cast<int32_t>(m.Extent.width), static_cast<int32_t>(m.Extent.height), 1};
        // Said for the first few sizes
        static uint32_t told = 0U, lastWidth = 0U, lastWindow = 0U;
        const auto saidWidth = static_cast<uint32_t>(std::lround(partWidth));
        if (told < 8U && (lastWidth != saidWidth || lastWindow != m.Extent.width)) {
            ++told, lastWidth = saidWidth, lastWindow = m.Extent.width;
            Log("window mirror: the %u x %u window filled with %d x %d at %d, %d of the left eye's %.0f x %.0f view at %.0f, %.0f "
                "(straight ahead at %.3f, %.3f of it; %s)",
                m.Extent.width, m.Extent.height, blit.srcOffsets[1].x - blit.srcOffsets[0].x,
                blit.srcOffsets[1].y - blit.srcOffsets[0].y, blit.srcOffsets[0].x, blit.srcOffsets[0].y, partWidth, partHeight,
                x0, y0, ahead[0], ahead[1], parts ? "both eyes drawn in one pass" : "an eye a pass");
        }
    } else {
        // Any other picture (the cinema screen's): the whole region fitted inside the window, centred
        const double scale = std::min(static_cast<double>(m.Extent.width) / region.width,
                                      static_cast<double>(m.Extent.height) / region.height);
        const int32_t width = std::max(1, static_cast<int32_t>(region.width * scale));
        const int32_t height = std::max(1, static_cast<int32_t>(region.height * scale));
        const int32_t left = (static_cast<int32_t>(m.Extent.width) - width) / 2;
        const int32_t top = (static_cast<int32_t>(m.Extent.height) - height) / 2;
        blit.srcOffsets[1] = {static_cast<int32_t>(region.width), static_cast<int32_t>(region.height), 1};
        blit.dstOffsets[0] = {left, top, 0};
        blit.dstOffsets[1] = {left + width, top + height, 1};
    }
    ImageBarrier(command, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                 VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                 VK_PIPELINE_STAGE_TRANSFER_BIT);
    vkCmdBlitImage(command, canvas, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &blit, VK_FILTER_LINEAR);
    ImageBarrier(command, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                 VK_ACCESS_TRANSFER_WRITE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    // Later frames' writes to the canvas wait for this read
    ImageBarrier(command, canvas, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, canvasLayout,
                 VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                     VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                 VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    vkEndCommandBuffer(command);
    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &m.Acquired[slot];
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &m.Presented[index];
    const VkResult submitted = vkQueueSubmit(graphicsQueue, 1, &submit, m.Fences[slot]);
    if (submitted != VK_SUCCESS) {
        Log("window mirror: vkQueueSubmit failed (%d)", static_cast<int>(submitted));
        return false;
    }
    m.Pending[slot] = true;
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &m.Presented[index];
    present.swapchainCount = 1;
    present.pSwapchains = &m.Swapchain;
    present.pImageIndices = &index;
    const VkResult presented = vkQueuePresentKHR(presentQueue, &present);
    if (trace) Log("window mirror: present %llu: %d", static_cast<unsigned long long>(m.Presents), static_cast<int>(presented));
    ++m.Presents;
    return presented != VK_ERROR_OUT_OF_DATE_KHR;
}

void NoteDeviceLost() { X().DeviceLost.store(true); }

VkResult DeviceWaitIdle(VkDevice device) {
    auto& x = X();
    if (!x.Bound.load() || x.Abandoned.load()) return vkDeviceWaitIdle(device);
    std::unique_lock lock(x.QueueMutex, std::defer_lock);
    while (!lock.try_lock_for(std::chrono::milliseconds(100))) {
        if (x.DeviceLost.load()) return VK_ERROR_DEVICE_LOST;   // the runtime may never let go
    }
    return vkDeviceWaitIdle(device);
}

void Shutdown() {
    auto& x = X();
    MirrorDestroy();
    if (!x.Bound.load() && !x.FakeBound) return;
    DirectDrop();   // The renderer draws no more: the slots' images are let go before their swapchains go
    if (x.Bound.load()) {
        x.Stop.store(true);
        if (x.Thread.joinable()) {
            // The session ends within a few headset frames; a runtime stuck on a lost device must
            // not keep the game from closing.
            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::seconds(x.DeviceLost.load() ? 2 : 6);
            while (!x.ThreadDone.load() && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if (!x.ThreadDone.load()) {
                Log("the headset thread did not end in time: it is left to the game's exit");
                x.Abandoned.store(true);
                x.Thread.detach();
                return;   // its images stay alive until the process ends
            }
            x.Thread.join();
        }
    }
    if (!x.DeviceLost.load()) vkDeviceWaitIdle(x.Device);
    std::scoped_lock lock(x.HeldMutex);
    if (x.FakeBound) DestroyFakeDirect();
    for (auto& set : x.Sets) {
        for (auto& held : set.Held) {
            if (held.Image != VK_NULL_HANDLE) vkDestroyImage(x.Device, held.Image, nullptr);
            if (held.Memory != VK_NULL_HANDLE) vkFreeMemory(x.Device, held.Memory, nullptr);
            held = {};
        }
        set.Latest = -1;
    }
    for (const auto& retired : x.RetiredImages) {
        vkDestroyImage(x.Device, retired.Image, nullptr);
        vkFreeMemory(x.Device, retired.Memory, nullptr);
    }
    x.RetiredImages.clear();
    StopGpuWatch();
    if (x.Timeline != VK_NULL_HANDLE) vkDestroySemaphore(x.Device, x.Timeline, nullptr);
    x.Timeline = VK_NULL_HANDLE;
    x.Bound.store(false);
    x.FakeBound = false;
}

} // namespace Fast::VrVulkan

namespace Fast::Vr {
// The game frame the HUD panel's replay is about to draw from: vr_head.h
namespace {
std::atomic<uint64_t> gHudGameFrame{0U};
}
void NoteHudGameFrame(uint64_t key) noexcept { gHudGameFrame.store(key, std::memory_order_relaxed); }
uint64_t HudGameFrame() noexcept { return gHudGameFrame.load(std::memory_order_relaxed); }

// Dynamic resolution: the level the next picture's eyes are drawn at.
// TRIAEVUM_VR_SCENE_SCALE=<0.75 .. 1>: one fixed scale, the nearest level (tests and measurements).
int NextPictureLevel() {
    // The resolution test: its size, any share of each side; the level is the nearest (the foveation map's slot)
    if (const float share = gTestShare.load(); share > 0.0F) {
        int nearest = 0;
        for (int level = 1; level < kPictureScaleCount; ++level)
            if (std::fabs(kPictureScales[level] - share) < std::fabs(kPictureScales[nearest] - share)) nearest = level;
        gPictureShareDrawn.store(share >= 0.999F ? 0.0F : share);
        gPictureLevelDrawn.store(nearest);
        return nearest;
    }
    gPictureShareDrawn.store(0.0F);
    // TRIAEVUM_VR_SCENE_SCALE=sweep: a level further every 30 pictures, round and round - every size and every
    // change, for tests
    static const bool sweep = [] {
        const char* value = std::getenv("TRIAEVUM_VR_SCENE_SCALE");
        return value != nullptr && std::string_view(value) == "sweep";
    }();
    if (sweep) {
        static uint32_t pictures = 0U;
        const int level = static_cast<int>((pictures++ / 30U) % static_cast<uint32_t>(kPictureScaleCount));
        gPictureLevelDrawn.store(level);
        return level;
    }
    static const int fixed = [] {
        const char* value = std::getenv("TRIAEVUM_VR_SCENE_SCALE");
        if (value == nullptr || value[0] == '\0') return -1;
        const float wanted = std::strtof(value, nullptr);
        int best = 0;
        for (int level = 1; level < kPictureScaleCount; ++level)
            if (std::fabs(kPictureScales[level] - wanted) < std::fabs(kPictureScales[best] - wanted)) best = level;
        return best;
    }();
    int level = 0;
    if (fixed >= 0) {
        level = fixed;
    } else if (CurrentSettings().DynamicResolution) {
        std::scoped_lock lock(gPictureScaleMutex);
        level = gPictureScale.Level();
    }
    gPictureLevelDrawn.store(level);
    return level;
}


bool Start() {
    if (!Requested()) return false;
    auto& s = S();
    if (s.Started) return s.Available;
    s.Started = true;
    ReadSettings();
    if (s.Fake) {
        s.Available = true;
        s.Running.store(true);
        s.EyeWidth = 1440, s.EyeHeight = 1584;
        // Tests: TRIAEVUM_VR_FAKE_EYE=<width>x<height> stands in for another headset's size
        if (const char* eye = std::getenv("TRIAEVUM_VR_FAKE_EYE")) {
            unsigned width = 0U, height = 0U;
            if (std::sscanf(eye, "%ux%u", &width, &height) == 2 && width >= 256U && height >= 256U)
                s.EyeWidth = width, s.EyeHeight = height;
        }
        Log("fake headset: no OpenXR runtime; the camera follows a slowly turning head");
        return true;
    }
    gStartReasonKept.store(true);
    s.Available = Fast::VrVulkan::StartRuntime();
    gStartReasonKept.store(false);
#if defined(_WIN32)
    if (!s.Available) Log("no headset to play on: the game ends with a message (it is VR only)");
#else
    if (!s.Available) Log("VR is off for this run; the game plays in the window");
#endif
    return s.Available;
}

std::string StartFailure() {
    std::scoped_lock lock(gStartReasonMutex);
    return S().Available ? std::string() : gStartReason;
}

void RequestRecenter() {
    ++S().Recentres;
    S().RecenterRequested.store(true);
    Log("recentre requested (applied with the next game camera update)");
}

float FloorEyeHeight() { return S().FloorEye.load(); }

void SetWorldUnitsPerMetre(float units) { S().WorldUnits.store(std::isfinite(units) && units > 0.0F ? units : 0.0F); }

float UnitsPerMetre() {
    const float world = S().WorldUnits.load();
    return world > 0.0F ? world : CurrentSettings().UnitsPerMetre;
}

Pose GameHead(const Pose& head) {
    auto& s = S();
    if (s.RecenterRequested.exchange(false)) {
        const float back[3] = {0.0F, 0.0F, -1.0F};
        float forward[3];
        Rotate(head.Orientation, back, forward);
        std::scoped_lock lock(s.RecenterMutex);
        s.RecenterYaw = std::atan2(-forward[0], -forward[2]);
        for (int axis = 0; axis < 3; ++axis) s.RecenterPosition[axis] = head.Position[axis];
        // Majora's Mask VR's world-scale calibration: the eye's height above the headset's floor,
        // measured now (0.4 .. 2.5 m), else the setting's
        const float aboveFloor = head.Position[1] - s.StageFloorY.load();
        const bool measured = s.StageFloorValid.load() && std::isfinite(aboveFloor) && aboveFloor >= 0.4F &&
                              aboveFloor <= 2.5F;
        const bool height = CurrentSettings().FitHeight;
        s.FloorEye.store(height     ? CurrentSettings().PlayerHeight * 0.936F
                         : measured ? aboveFloor
                                    : CurrentSettings().StandingEyeHeight);
        Log("recentred: forward is now the heading %.0f degrees; your eyes %.2f m above the floor (%s; your head %.2f, "
            "the floor %.2f in the headset's space, %.2f m above it)",
            s.RecenterYaw / kRadians, s.FloorEye.load(),
            height ? "your height" : measured ? "the headset's floor" : "no headset floor: standing_eye_height",
            head.Position[1], s.StageFloorY.load(), aboveFloor);
    }
    float yaw, centre[3];
    {
        std::scoped_lock lock(s.RecenterMutex);
        yaw = s.RecenterYaw;
        for (int axis = 0; axis < 3; ++axis) centre[axis] = s.RecenterPosition[axis];
    }
    if (yaw == 0.0F && centre[0] == 0.0F && centre[1] == 0.0F && centre[2] == 0.0F) return head;
    // The inverse of the heading (a turn about +y by -yaw), then the head relative to the centre
    const float inverse[4] = {0.0F, -std::sin(yaw * 0.5F), 0.0F, std::cos(yaw * 0.5F)};
    const float* q = head.Orientation;
    Pose out = head;
    out.Orientation[0] = inverse[3] * q[0] + inverse[0] * q[3] + inverse[1] * q[2] - inverse[2] * q[1];
    out.Orientation[1] = inverse[3] * q[1] - inverse[0] * q[2] + inverse[1] * q[3] + inverse[2] * q[0];
    out.Orientation[2] = inverse[3] * q[2] + inverse[0] * q[1] - inverse[1] * q[0] + inverse[2] * q[3];
    out.Orientation[3] = inverse[3] * q[3] - inverse[0] * q[0] - inverse[1] * q[1] - inverse[2] * q[2];
    const float relative[3] = {head.Position[0] - centre[0], head.Position[1] - centre[1], head.Position[2] - centre[2]};
    Rotate(inverse, relative, out.Position);
    return out;
}

bool LatestControllers(ControllerState* out) {
    auto& s = S();
    // Tests on a real headset (the Quest, driven over adb): TRIAEVUM_VR_SCRIPT_CONTROLS, the same
    // script, replaces its controllers; its seconds count from the first controller reading.
    static const bool realScript = !s.Fake && std::getenv("TRIAEVUM_VR_SCRIPT_CONTROLS") != nullptr;
    static const auto realScriptStart = std::chrono::steady_clock::now();
    if (s.Fake || realScript) {
        // Tests: TRIAEVUM_VR_FAKE_CONTROLS="seconds:mask,..." holds the ControllerButton mask (hex)
        // from each time (seconds since the fake headset started) to the next; none: no controllers.
        static const std::vector<std::pair<float, uint32_t>> script = [] {
            std::vector<std::pair<float, uint32_t>> steps;
            const char* text = std::getenv(realScript ? "TRIAEVUM_VR_SCRIPT_CONTROLS" : "TRIAEVUM_VR_FAKE_CONTROLS");
            while (text != nullptr && *text != '\0') {
                char* end = nullptr;
                const float at = std::strtof(text, &end);
                if (end == text || *end != ':') break;
                const uint32_t mask = static_cast<uint32_t>(std::strtoul(end + 1, &end, 16));
                steps.emplace_back(at, mask);
                text = *end == ',' ? end + 1 : end;
            }
            if (!steps.empty()) Log("fake controllers: %zu scripted steps", steps.size());
            return steps;
        }();
        if (script.empty()) return false;
        const float now = std::chrono::duration<float>(std::chrono::steady_clock::now() -
                                                       (realScript ? realScriptStart : s.FakeStart)).count();
        *out = ControllerState{};
        uint32_t mask = 0U;
        for (const auto& [at, step] : script)
            if (now >= at) mask = step;
        // ... TRIAEVUM_VR_FAKE_EVENT_CONTROLS="seconds:mask,...": more held, the seconds counted from an event's time
        // (FakeHandSequenceFrom: a lift), added to those
        static const std::vector<std::pair<float, uint32_t>> eventScript = [] {
            std::vector<std::pair<float, uint32_t>> steps;
            const char* text = std::getenv("TRIAEVUM_VR_FAKE_EVENT_CONTROLS");
            while (text != nullptr && *text != '\0') {
                char* end = nullptr;
                const float at = std::strtof(text, &end);
                if (end == text || *end != ':') break;
                const uint32_t step = static_cast<uint32_t>(std::strtoul(end + 1, &end, 16));
                steps.emplace_back(at, step);
                text = *end == ',' ? end + 1 : end;
            }
            return steps;
        }();
        if (const float origin = gFakeHandSequenceFrom.load(); !realScript && origin >= 0.0F) {
            uint32_t more = 0U;
            for (const auto& [at, step] : eventScript)
                if (now - origin >= at) more = step;
            mask |= more;
        }
        // Bits 8..11 push the left stick up, down, left, right; 12 and 13 pull the right and left
        // triggers, 14 and 15 squeeze the right and left grips, 16..19 push the right stick up,
        // down, left, right
        out->Buttons = mask & 0xFFU;
        out->RightStick[1] = (mask & 0x10000U) != 0U ? 1.0F : (mask & 0x20000U) != 0U ? -1.0F : 0.0F;
        out->RightStick[0] = (mask & 0x40000U) != 0U ? -1.0F : (mask & 0x80000U) != 0U ? 1.0F : 0.0F;
        out->LeftStick[1] = (mask & 0x100U) != 0U ? 1.0F : (mask & 0x200U) != 0U ? -1.0F : 0.0F;
        out->LeftStick[0] = (mask & 0x400U) != 0U ? -1.0F : (mask & 0x800U) != 0U ? 1.0F : 0.0F;
        out->RightTrigger = (mask & 0x1000U) != 0U ? 1.0F : 0.0F;
        out->LeftTrigger = (mask & 0x2000U) != 0U ? 1.0F : 0.0F;
        out->RightGrip = (mask & 0x4000U) != 0U ? 1.0F : 0.0F;
        out->LeftGrip = (mask & 0x8000U) != 0U ? 1.0F : 0.0F;
        out->Serial = static_cast<uint64_t>(now * 1000.0F);
        return true;
    }
    std::scoped_lock lock(s.ControlMutex);
    if (!s.ControlsValid) return false;
    *out = s.Controls;
    return true;
}

void PublishHand(int hand, const HandSample& sample) {
    auto& s = S();
    if (hand < 0 || hand > 1) return;
    std::scoped_lock lock(s.HandMutex);
    if (sample.Valid) s.HandJumps[hand].Add(sample.Grip.Position, sample.Grip.Orientation, sample.Time);
    s.HandRing[hand][s.HandNext[hand]] = sample;
    s.HandNext[hand] = (s.HandNext[hand] + 1U) % kHandHistory;
    s.HandCount[hand] = std::min(s.HandCount[hand] + 1U, kHandHistory);
}

// Tests: TRIAEVUM_VR_FAKE_HAND_LAG_MS=<ms> - the fake hands reach the game that long late (their samples, as the
// game takes them, are from that long ago) while each picture's late re-pose takes them as they are now: the gap
// between a game frame's grip and a picture's on the headset (about 120 ms on the Quest; next to none on the PC).
double FakeHandLag() {
    static const double lag = [] {
        const char* value = std::getenv("TRIAEVUM_VR_FAKE_HAND_LAG_MS");
        return value != nullptr ? std::clamp(std::strtod(value, nullptr), 0.0, 500.0) / 1000.0 : 0.0;
    }();
    return lag;
}
void SetFakeHandTest(FakeHandTest test) { gFakeHandTest.store(test); }
void SetLateHandsFilter(LateHandsFilter filter) { gLateHandsFilter.store(filter); }
void SetLateGripFilter(LateGripFilter filter) { gLateGripFilter.store(filter); }

bool LatestHand(int hand, HandSample* out) {
    auto& s = S();
    if (hand < 0 || hand > 1) return false;
    if (s.Fake) {
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.FakeStart).count();
        return FakeHandAt(hand, now - FakeHandLag(), out);
    }
    std::scoped_lock lock(s.HandMutex);
    if (s.HandCount[hand] == 0U) return false;
    *out = s.HandRing[hand][(s.HandNext[hand] + kHandHistory - 1U) % kHandHistory];
    return out->Valid;
}

bool LatestRenderHand(int hand, Pose* out) {
    auto& s = S();
    if (hand < 0 || hand > 1) return false;
    if (s.Fake) {
        // The fake hands where they are now: the fake head's late look is now as well (the title's test motions
        // on them too, as the game's samples have them)
        HandSample sample;
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.FakeStart).count();
        if (!FakeHandAt(hand, now, &sample) || !sample.Valid) return false;
        if (const FakeHandTest test = gFakeHandTest.load(); test != nullptr) test(hand, &sample);
        if (!sample.Valid) return false;
        *out = sample.Grip;
        std::scoped_lock lock(s.HandMutex);
        s.HandJumps[hand].Add(sample.Grip.Position, sample.Grip.Orientation, sample.Time);
        return true;
    }
    std::scoped_lock lock(s.HandMutex);
    if (!s.RenderHandValid[hand]) return false;
    *out = s.RenderHand[hand];
    return true;
}

bool HandJumpedSince(int hand, double time) {
    auto& s = S();
    if (hand < 0 || hand > 1) return false;
    std::scoped_lock lock(s.HandMutex);
    return s.HandJumps[hand].Since(time);
}

size_t HandHistory(int hand, double after, HandSample* out, size_t max) {
    auto& s = S();
    if (hand < 0 || hand > 1 || max == 0U) return 0U;
    if (s.Fake) {
        // The fake hands at the headset's rate (90 a second) from `after` (at most 0.7 s back)
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.FakeStart).count() - FakeHandLag();
        const double step = 1.0 / 90.0;
        double t = std::max(after + 1e-6, now - 0.7);
        t = std::ceil(t / step) * step;
        size_t count = 0U;
        for (; t <= now && count < max; t += step)
            if (FakeHandAt(hand, t, &out[count])) ++count;
        return count;
    }
    std::scoped_lock lock(s.HandMutex);
    size_t count = 0U;
    const size_t total = s.HandCount[hand];
    for (size_t index = 0; index < total && count < max; ++index) {
        const auto& sample = s.HandRing[hand][(s.HandNext[hand] + kHandHistory - total + index) % kHandHistory];
        if (sample.Valid && sample.Time > after) out[count++] = sample;
    }
    return count;
}

void HapticPulse(int hand, float strength, float seconds) {
    auto& s = S();
    if (hand < 0 || hand > 1) return;
    const float amplitude = strength * CurrentSettings().Haptics;
    if (!(amplitude > 0.0F)) return;
    if (s.Fake) {
        static const bool trace = std::getenv("TRIAEVUM_VR_HAND_TRACE") != nullptr;
        if (trace) Log("haptic pulse: %s hand %.2f for %.0f ms", hand == kLeftHand ? "left" : "right", amplitude, seconds * 1000.0F);
        return;
    }
    std::scoped_lock lock(s.HapticMutex);
    s.HapticStrength[hand] = std::max(s.HapticStrength[hand], amplitude);
    s.HapticSeconds[hand] = std::max(s.HapticSeconds[hand], seconds);
}

void PublishControllers(const ControllerState& controls, bool valid) {
    auto& s = S();
    std::scoped_lock lock(s.ControlMutex);
    s.ControlsValid = valid;
    if (valid) {
        const uint64_t serial = s.Controls.Serial + 1U;
        s.Controls = controls;
        s.Controls.Serial = serial;
    }
}

} // namespace Fast::Vr

#endif
