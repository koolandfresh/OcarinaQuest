#include "fast/extension/graphics_settings_window.h"
#include "fast/extension/grass_scene_bridge.h"
#include "fast/extension/graphics_settings_runtime.h"
#include "fast/extension/settings_panel_widgets.h"
#include "fast/vr/vr_head.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <cstdio>
#include <atomic>
#include <chrono>
#include <iterator>
#include <mutex>
#include <string_view>
#include <utility>

namespace Fast::Extension {
namespace {
std::atomic<bool> gDisplayConfirmationDeferred{false};

std::mutex& PanelTabMutex() {
    static std::mutex mutex;
    return mutex;
}

std::vector<std::shared_ptr<GraphicsSettingsPanelTab>>& PanelTabs() {
    static std::vector<std::shared_ptr<GraphicsSettingsPanelTab>> tabs;
    return tabs;
}

std::vector<std::shared_ptr<GraphicsSettingsPanelTab>> SnapshotPanelTabs() {
    std::scoped_lock lock(PanelTabMutex());
    return PanelTabs();
}

std::string& WindowTitle() {
    static std::string title = "OOT3D Graphics";
    return title;
}

#if defined(TRIAEVUM_RENDERER_DEVELOPER_TOOLS)
std::string& RequestedTab() {
    static std::string name;
    return name;
}
#endif
} // namespace

#if defined(TRIAEVUM_RENDERER_DEVELOPER_TOOLS)
void RequestGraphicsSettingsTab(std::string name) {
    std::scoped_lock lock(PanelTabMutex());
    RequestedTab() = std::move(name);
}
#endif

std::function<void()>& QuitAction() {
    static std::function<void()> quit;
    return quit;
}

void InstallGraphicsSettingsQuitAction(std::function<void()> quit) {
    std::scoped_lock lock(PanelTabMutex());
    QuitAction() = std::move(quit);
}

std::pair<std::function<bool()>, std::function<void(bool)>>& VrHudToggle() {
    static std::pair<std::function<bool()>, std::function<void(bool)>> toggle;
    return toggle;
}

void InstallGraphicsSettingsVrHudToggle(std::function<bool()> shown, std::function<void(bool)> show) {
    std::scoped_lock lock(PanelTabMutex());
    VrHudToggle() = {std::move(shown), std::move(show)};
}

struct VrToggle {
    std::string Label, Help;
    std::function<bool()> On;
    std::function<void(bool)> Set;
};

std::vector<VrToggle>& VrToggles() {
    static std::vector<VrToggle> toggles;
    return toggles;
}

void InstallGraphicsSettingsVrToggle(std::string label, std::string help, std::function<bool()> on,
                                     std::function<void(bool)> set) {
    std::scoped_lock lock(PanelTabMutex());
    VrToggles().push_back({std::move(label), std::move(help), std::move(on), std::move(set)});
}

std::function<void()>& VrPanel() {
    static std::function<void()> panel;
    return panel;
}

void InstallGraphicsSettingsVrPanel(std::function<void()> draw) {
    std::scoped_lock lock(PanelTabMutex());
    VrPanel() = std::move(draw);
}

namespace {
// VR panel widgets: a controller moves between them and presses A, so values change in steps
// (buttons) or choices (combos), each change saved at once; the help wraps below the widget.
void VrHelp(const char* text, bool atStart) {
    ImGui::Indent();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    if (atStart) ImGui::TextWrapped("%s (from the next start)", text);
    else ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
    ImGui::Unindent();
}

void VrHeading(const char* text) {
    ImGui::Spacing();
    ImGui::SeparatorText(text);
}

void VrCheck(const char* label, const char* key, bool value, const char* help) {
    bool on = value;
    if (ImGui::Checkbox(label, &on)) (void)Vr::SetSetting(key, on ? "1" : "0");
    VrHelp(help, Vr::SettingAppliesAtStart(key));
}

struct VrChoice {
    const char* Label;
    const char* Value;
};

void VrCombo(const char* label, const char* key, std::initializer_list<VrChoice> choices, size_t current,
             const char* help) {
    const VrChoice* items = choices.begin();
    if (current >= choices.size()) current = 0;
    if (ImGui::BeginCombo(label, items[current].Label)) {
        for (size_t index = 0; index < choices.size(); ++index) {
            const bool selected = index == current;
            if (ImGui::Selectable(items[index].Label, selected) && !selected) (void)Vr::SetSetting(key, items[index].Value);
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    VrHelp(help, Vr::SettingAppliesAtStart(key));
}

// A number stepped with - and + (clamped to low .. high), shown with `format`
void VrStep(const char* label, const char* key, float value, float step, float low, float high, const char* format,
            const char* help) {
    ImGui::PushID(key);
    const float pressed = ImGui::Button(" - ") ? -step : 0.0F;
    ImGui::SameLine();
    const float raised = ImGui::Button(" + ") ? step : 0.0F;
    ImGui::SameLine();
    char text[48];
    std::snprintf(text, sizeof(text), format, value);
    ImGui::Text("%s  %s", text, label);
    if (pressed != 0.0F || raised != 0.0F) {
        const float next = std::clamp(std::round((value + pressed + raised) / step) * step, low, high);
        char number[32];
        std::snprintf(number, sizeof(number), "%g", next);
        (void)Vr::SetSetting(key, number);
    }
    ImGui::PopID();
    VrHelp(help, Vr::SettingAppliesAtStart(key));
}
} // namespace

void DrawVrSettingsPanel() {
    const auto& v = Vr::SavedSettings();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("Every change is saved to vr.cfg at once. Those marked take effect when the game next starts.");
    ImGui::PopStyleColor();

    VrHeading("Comfort and movement");
    // No view choice: VR is first person everywhere
    VrCombo("Day and night", "day_speed",
            {{"Very slow (four times as long)", "0.25"}, {"Slow (twice as long)", "0.5"}, {"The game's pace", "1"},
             {"Faster (1.5x)", "1.5"}, {"Double", "2"}},
            v.DaySpeed < 0.375F ? 0U : v.DaySpeed < 0.75F ? 1U : v.DaySpeed < 1.25F ? 2U : v.DaySpeed < 1.75F ? 3U : 4U,
            "How fast day and night pass, against the game's own pace");
    VrCombo("Turning", "snap_turn",
            {{"Smooth", "0"}, {"Snap 15 degrees", "15"}, {"Snap 30 degrees", "30"}, {"Snap 45 degrees", "45"}},
            v.SnapTurnDegrees <= 0.0F ? 0U : v.SnapTurnDegrees <= 20.0F ? 1U : v.SnapTurnDegrees <= 35.0F ? 2U : 3U,
            "First person: the right stick turns smoothly or in steps");
    VrStep("degrees a second", "smooth_turn_speed", v.SmoothTurnDegreesPerSecond, 20.0F, 60.0F, 400.0F, "%.0f",
           "Smooth turning's speed");
    VrCheck("Room-scale walking", "room_scale", v.RoomScale,
            "First person: walking in your room walks Link; walls and drops stop him");
    VrCombo("Follow targeted enemy", "lock_on_orbit", {{"Off", "0"}, {"Gentle", "1"}, {"Tight", "2"}},
            static_cast<size_t>(v.LockOnOrbit),
            "With Z-targeting, Off leaves turning to you. Gentle keeps your view still while the enemy is near the "
            "centre or behind you. Tight turns faster, up to a limit, and follows the enemy even as it passes behind you.");
    VrCheck("Stalfos poise", "stalfos_poise", v.StalfosPoise,
            "Two sword hits in three seconds slow the second hurt reaction. Four seconds to recover.");
    VrCheck("Sword contact vibration", "contact_haptics", v.ContactHaptics,
            "One pulse on a hit, two taps against a guard. Uses your vibration strength.");
    VrCheck("Trials shield recoil", "trial_shield_recoil", v.TrialShieldRecoil,
            "Push your shield into a Stalfos strike in the Trials to knock it back slightly.");

    VrHeading("Hands");
    VrCheck("Left-handed", "left_handed", v.LeftHanded,
            "The sword, the items and the bow's string in the left hand, the shield in the right");
    VrStep("vibration", "haptics", v.Haptics, 0.1F, 0.0F, 1.0F, "%.1f", "The controllers' vibration strength (0: none)");
    VrStep("ms hand steadiness", "hand_smoothing", v.HandSmoothing, 2.0F, 0.0F, 40.0F, "%.0f",
           "The drawn hands smoothed and predicted less far ahead: steadier, a little later (0: as the headset predicts them)");
    VrCheck("Throw by hand", "hand_throw", v.HandThrow,
            "Bombs, Deku Nuts and Bombchus: hold the trigger, throw, let go");
    VrStep("x your hand's speed (throws)", "throw_gain", v.ThrowGain, 0.05F, 0.5F, 2.0F, "%.2f",
           "What you throw leaves your hand at the hand's own speed times this");
    VrStep("x a real fall (thrown bombs)", "throw_gravity", v.ThrowGravity, 0.1F, 0.5F, 2.5F, "%.1f",
           "How fast a bomb you throw falls: 1 as a real thing would, more is heavier (vr.cfg 0: the game's own heavy fall)");
    VrCheck("Grab markers", "grab_cue", v.GrabCue, "Mark reachable objects for a trigger grab.");
    VrCheck("Red blood for Ganondorf", "red_ganondorf_blood", v.RedGanondorfBlood, "Change the blood in Ganondorf's defeat scene from green to red.");
    VrCheck("Reverse reel direction", "fishing_reverse_reel", v.FishingReverseReel, "Wind the reel in the other direction.");
    VrCheck("Climb by hand", "hand_climb", v.HandClimb, "Ladders, vines and ledges: hold a trigger and pull");
    VrStep("m further back (climbing)", "climb_back", v.ClimbBack, 0.05F, 0.0F, 1.5F, "%.2f",
           "Climbing a ladder or vine the view is at Link's body (your hands at it), this much further back");
    VrCheck("Aim reticle", "aim_reticle", v.AimReticle, "Where the hookshot and the bow would hit");

    VrHeading("HUD and menus");
    VrStep("m away (HUD panel)", "hud_distance", v.HudDistance, 0.25F, 0.75F, 6.0F, "%.2f",
           "How far ahead the HUD panel is");
    VrStep("m wide (HUD panel)", "hud_width", v.HudWidth, 0.25F, 1.0F, 6.0F, "%.2f", "The HUD panel's width");
    VrStep("m away (this menu)", "menu_distance", v.MenuDistance, 0.1F, 0.6F, 4.0F, "%.1f",
           "How far ahead this settings panel opens");
    VrStep("m wide (this menu)", "menu_width", v.MenuWidth, 0.1F, 0.8F, 4.0F, "%.1f", "This settings panel's width");
    VrCombo("Lower screen", "lower_screen",
            {{"On the left wrist", "wrist"}, {"Below the view", "head"}, {"Off", "off"}},
            v.LowerScreen == Vr::LowerScreenAnchor::Wrist ? 0U : v.LowerScreen == Vr::LowerScreenAnchor::Head ? 1U : 2U,
            "The 3DS's lower screen (map, items, Ocarina)");
    VrStep("m wide (lower screen)", "lower_screen_width", v.LowerScreenWidth, 0.02F, 0.08F, 0.5F, "%.2f",
           "The lower screen's width");
    VrCombo("Riding stamina", "riding_stamina", {{"Forward", "forward"}, {"Wrist", "wrist"}},
            v.RidingStaminaWrist ? 1U : 0U, "Epona's carrots low on the HUD panel or on your right wrist");
    VrCombo("Wrist minimap", "wrist_map",
            {{"Below the wrist panel", "below"}, {"Above it", "above"}, {"Left of it", "left"}, {"Right of it", "right"},
             {"On the right wrist", "right_wrist"}},
            static_cast<unsigned>(v.WristMap), "Where the minimap sits on the wrist");
    VrStep("x (wrist minimap size)", "wrist_map_size", v.WristMapSize, 0.1F, 0.5F, 2.0F, "%.1f", "The wrist minimap's size");
    VrStep("(wrist minimap opacity)", "wrist_map_opacity", v.WristMapOpacity, 0.1F, 0.0F, 1.0F, "%.1f",
           "How solid the wrist minimap is (0: hidden)");

    VrHeading("Cinema (title, file select, cutscenes)");
    VrCheck("Cinema screen", "cinema", v.Cinema,
            "The title, the file select and cutscenes on a big screen ahead of you (off: around you like the game)");
    VrStep("m away (screen)", "cinema_distance", v.CinemaDistance, 0.5F, 1.5F, 12.0F, "%.1f", "The screen's distance");
    VrStep("m wide (screen)", "cinema_width", v.CinemaWidth, 0.2F, 1.0F, 12.0F, "%.1f", "The screen's width");
    // No 3D rows: the cinema screen is flat

    VrHeading("Graphics and performance");
    VrStep("x the headset's resolution", "resolution_scale", v.ResolutionScale, 0.05F, 0.5F, 1.5F, "%.2f",
           "Each eye's picture size: higher is sharper and slower");
    VrCombo("Frame rate", "frame_rate_cap",
            {{"The headset's rate", "0"}, {"72 a second", "72"}, {"80 a second", "80"}, {"90 a second", "90"},
             {"120 a second", "120"}},
            v.FrameRateCap == 0U ? 0U : v.FrameRateCap <= 72U ? 1U : v.FrameRateCap <= 80U ? 2U
                : v.FrameRateCap <= 90U ? 3U : 4U,
            "The most pictures a second; the headset is asked to run at it");
    VrCheck("Even pacing", "adaptive_rate", v.AdaptiveRate,
            "When the game cannot keep the headset's rate it is drawn at half of it, each picture shown twice, "
            "instead of an uneven mix that judders when you turn your head");
    VrCombo("Foveation", "foveation", {{"Off", "0"}, {"Low", "1"}, {"Medium", "2"}, {"High", "3"}},
            static_cast<size_t>(std::clamp(v.Foveation, 0, 3)),
            "The edges of each eye (blurred by the lenses) drawn with less detail, for speed");
#if !defined(__ANDROID__)
    // Not on the Quest, where grass, ambient occlusion and reflections are always off
    VrCheck("Grass", "vr_grass", v.Grass, "The graphics settings' grass");
    VrCheck("Ambient occlusion", "vr_ambient_occlusion", v.AmbientOcclusion,
            "Costly in VR: the eyes then wait for each other");
    VrCheck("Reflections", "vr_reflections", v.Reflections, "Costly in VR: the eyes then wait for each other");
#endif
    VrCheck("Smooth motion", "headset_rate", v.HeadsetRate,
            "The game drawn at the headset's rate between its own 30 frames (off: 30 pictures a second)");

    VrHeading("Quest 3 (standalone headset)");
    const VrChoice levels[] = {{"Power savings", "power_savings"}, {"Sustained low", "sustained_low"},
                               {"Sustained high (default)", "sustained_high"}, {"Boost", "boost"}};
    VrCombo("CPU level", "cpu_level", {levels[0], levels[1], levels[2], levels[3]},
            static_cast<size_t>(std::clamp(v.CpuLevel, 0, 3)),
            "The headset's processor clock. Boost: the most it gives while cool enough (hotter, the battery "
            "drains sooner); the game logic and the eyes' drawing on the CPU gain");
    VrCombo("GPU level", "gpu_level", {levels[0], levels[1], levels[2], levels[3]},
            static_cast<size_t>(std::clamp(v.GpuLevel, 0, 3)),
            "The headset's graphics clock. Boost: faster pictures while cool enough (hotter, shorter battery)");
    VrCombo("Sharpening", "compositor_sharpening", {{"Off", "0"}, {"Normal", "1"}, {"Quality", "2"}},
            static_cast<size_t>(std::clamp(v.Sharpening, 0, 2)),
            "The headset sharpens the game's picture as it shows it (crisper text and edges, a little "
            "shimmer on fine detail)");
    VrCombo("Supersampling", "compositor_supersampling", {{"Off", "0"}, {"Normal", "1"}, {"Quality", "2"}},
            static_cast<size_t>(std::clamp(v.Supersampling, 0, 2)),
            "The headset filters the game's picture as it shows it (smoother, less shimmer; a little softer)");

    VrHeading("Advanced");
    VrCheck("Late head tracking", "late_head", v.LateHead,
            "The eyes take your head's pose just before each picture is drawn");
    VrCheck("Fit the world to your height", "world_scale", v.WorldScale,
            "At each recentre your eye height above the floor becomes Link's, so your floor is his (Majora's Mask "
            "VR's world-scale calibration)");
    VrStep("m floor to eyes (no headset floor)", "standing_eye_height", v.StandingEyeHeight, 0.01F, 0.4F, 2.5F, "%.2f",
           "Your eye height, used when the headset has no floor (its boundary off); recentre after changing it");
    VrStep("game units a metre", "units_per_metre", v.UnitsPerMetre, 2.0F, 20.0F, 80.0F, "%.0f",
           "The world's scale around you when not fitted to your height (40 as in Majora's Mask VR)");
    VrStep("x culling widening", "cull_widening", v.CullWidening, 0.5F, 1.0F, 6.0F, "%.1f",
           "How far beyond the view the game keeps drawing, so turning your head shows no gaps");
}

void InstallGraphicsSettingsWindowTitle(std::string title) {
    std::scoped_lock lock(PanelTabMutex());
    WindowTitle() = std::move(title);
}

std::string GraphicsSettingsWindowTitle() {
    std::scoped_lock lock(PanelTabMutex());
    return WindowTitle();
}
void InstallGraphicsSettingsPanelTabs(
    std::vector<std::shared_ptr<GraphicsSettingsPanelTab>> tabs) {
    std::erase(tabs, nullptr);
    std::scoped_lock lock(PanelTabMutex());
    PanelTabs() = std::move(tabs);
}

void InstallGraphicsSettingsPanelTab(
    std::shared_ptr<GraphicsSettingsPanelTab> tab) {
    std::vector<std::shared_ptr<GraphicsSettingsPanelTab>> tabs;
    if (tab != nullptr) {
        tabs.push_back(std::move(tab));
    }
    InstallGraphicsSettingsPanelTabs(std::move(tabs));
}

void EndGraphicsSettingsPreviews() {
    GrassSceneBridge::Instance().HighlightMask(std::nullopt);
    for (const auto& tab : SnapshotPanelTabs())
        if (tab)
            tab->EndPreview();
}
void ToggleGraphicsNativePresentation() {
    GraphicsSettingsRuntime::Instance().ToggleNativePresentationOverride();
    EndGraphicsSettingsPreviews();
}

namespace {
struct HostNotice {
    std::string Text;
    bool Failure = false;
    std::chrono::steady_clock::time_point Until{};
    // A startup notice waits for its first frame.
    bool Pending = false;
};

std::chrono::seconds HostNoticeDuration(bool failure) {
    // Failures stay longer: they point the player at F1.
    return std::chrono::seconds(failure ? 8 : 3);
}
std::mutex& HostNoticeMutex() {
    static std::mutex mutex;
    return mutex;
}
HostNotice& CurrentHostNotice() {
    static HostNotice notice;
    return notice;
}
} // namespace

void PostHostNotice(std::string text, bool failure) {
    std::scoped_lock lock(HostNoticeMutex());
    auto& notice = CurrentHostNotice();
    notice.Text = std::move(text);
    notice.Failure = failure;
    notice.Pending = false;
    notice.Until = std::chrono::steady_clock::now() + HostNoticeDuration(failure);
}

void PostStartupHostNotice(std::string text, bool failure) {
    std::scoped_lock lock(HostNoticeMutex());
    auto& notice = CurrentHostNotice();
    notice.Text = std::move(text);
    notice.Failure = failure;
    notice.Pending = true;
}

bool HostNoticeActive() {
    std::scoped_lock lock(HostNoticeMutex());
    const auto& notice = CurrentHostNotice();
    return notice.Pending || std::chrono::steady_clock::now() < notice.Until;
}

void DrawHostNotice() {
    HostNotice notice;
    {
        std::scoped_lock lock(HostNoticeMutex());
        auto& current = CurrentHostNotice();
        if (current.Pending) {
            current.Pending = false;
            current.Until = std::chrono::steady_clock::now() + HostNoticeDuration(current.Failure);
        }
        notice = current;
    }
    if (std::chrono::steady_clock::now() >= notice.Until) return;
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + 16.0F, viewport->WorkPos.y + 16.0F),
                            ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.75F);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("##TriAevumHostNotice", nullptr, flags)) {
        if (notice.Failure) {
            ImGui::TextColored(ImVec4(1.0F, 0.45F, 0.4F, 1.0F), "%s", notice.Text.c_str());
        } else {
            ImGui::TextUnformatted(notice.Text.c_str());
        }
    }
    ImGui::End();
}

void DrawVrPerformanceOverlay() {
    const auto readout = Vr::LatestPerformance();
    const auto& settings = Vr::CurrentSettings();
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + 12.0F, viewport->WorkPos.y + 12.0F), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.6F);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("##TriAevumVrPerformance", nullptr, flags)) {
        const uint32_t hz = readout.HeadsetHz != 0U ? readout.HeadsetHz : 90U;
        const uint32_t target = hz / std::max(1U, readout.FramesPerPicture);
        // Green while the pictures keep the paced rate, amber below it
        const bool keeping = readout.PicturesPerSecond >= 0.9F * static_cast<float>(target);
        ImGui::TextColored(keeping ? ImVec4(0.45F, 0.9F, 0.45F, 1.0F) : ImVec4(1.0F, 0.75F, 0.3F, 1.0F),
                           "%.0f pictures/s (paced to %u of %u Hz)", readout.PicturesPerSecond, target, hz);
        ImGui::Text("new on %.0f%% of the headset's frames", readout.NewFrameShare * 100.0F);
        ImGui::Text("eyes %.1f ms   draw to headset %.0f ms", readout.EyeMilliseconds,
                    readout.DrawToHeadsetMilliseconds);
        ImGui::Text("game logic %.0f%% of its thread", readout.GuestShare * 100.0F);
        static constexpr const char* kLevels[] = {"power savings", "sustained low", "sustained high", "boost"};
        ImGui::TextDisabled("%.2fx  foveation %d  CPU %s  GPU %s", settings.ResolutionScale, settings.Foveation,
                            kLevels[std::clamp(settings.CpuLevel, 0, 3)], kLevels[std::clamp(settings.GpuLevel, 0, 3)]);
    }
    ImGui::End();
}

void DeferDisplayConfirmation(bool deferred) {
    gDisplayConfirmationDeferred.store(deferred, std::memory_order_relaxed);
}

bool DisplayConfirmationDeferred() {
    return gDisplayConfirmationDeferred.load(std::memory_order_relaxed);
}

void DrawDisplayConfirmation() {
    auto& runtime = GraphicsSettingsRuntime::Instance();
    const bool awaiting = runtime.PresentationStatus().Phase == PresentationTransactionPhase::AwaitingConfirmation &&
                          !DisplayConfirmationDeferred();
    constexpr const char* title = "Keep display settings?";
    if (awaiting && !ImGui::IsPopupOpen(title)) ImGui::OpenPopup(title);
    if (!awaiting && !ImGui::IsPopupOpen(title)) return;
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5F, 0.5F));
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0),
        ImVec2(std::max(240.0F, viewport->WorkSize.x - 16.0F), viewport->WorkSize.y - 16.0F));
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove)) {
        if (!awaiting) {
            ImGui::CloseCurrentPopup();
        } else {
            runtime.PresentationConfirmationVisible();
            const auto metrics = runtime.DisplayMetrics();
            if (metrics.OutputWidth)
                ImGui::Text("Output: %u x %u", metrics.OutputWidth, metrics.OutputHeight);
            ImGui::Text("Reverting in %u seconds", (runtime.PresentationStatus().RemainingMilliseconds + 999U) / 1000U);
            if (ImGui::Button("Keep display settings")) {
                runtime.ConfirmPresentation();
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Button("Revert display settings")) {
                runtime.RollbackPresentation();
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
}
void GraphicsSettingsPanel::DrawPresentationStatus() {
    auto& runtime = GraphicsSettingsRuntime::Instance();
    runtime.TickPresentation();
    if (!ImGui::IsAnyItemActive()) runtime.SavePending();
    const auto status = runtime.PresentationStatus();
    const auto rejection = runtime.LastPresentationRejection();
    if (!rejection.empty()) {
        ImGui::TextWrapped("Display change reverted: %s", rejection.c_str());
    }
    if (status.Phase == PresentationTransactionPhase::AwaitingConfirmation) {
        ImGui::TextUnformatted("Waiting for display confirmation...");
    } else if (status.Phase == PresentationTransactionPhase::ApplyRequested) {
        ImGui::TextUnformatted("Applying display settings...");
    } else if (status.Phase == PresentationTransactionPhase::RollbackRequested) {
        ImGui::TextUnformatted("Restoring previous display settings...");
    }
    switch (runtime.SaveState()) {
        case GraphicsSettingsSaveState::Failed:
            ImGui::TextWrapped("Settings applied, but could not be saved.");
            if (ImGui::Button("Retry saving graphics")) runtime.RetrySave();
            break;
        case GraphicsSettingsSaveState::SessionOnly:
            ImGui::TextDisabled("Graphics: session only");
            break;
        case GraphicsSettingsSaveState::Pending:
            ImGui::TextDisabled("Graphics: unsaved");
            break;
        case GraphicsSettingsSaveState::Saved:
            ImGui::TextDisabled("Graphics: saved");
            break;
        case GraphicsSettingsSaveState::WaitingForDisplay:
            break;
    }
}

void GraphicsSettingsPanel::Draw() {
    GrassSceneBridge::Instance().HighlightMask(std::nullopt);
    // Quit game, first in the window (a controller reaches it with its first move), asking first
    std::function<void()> quit;
    {
        std::scoped_lock lock(PanelTabMutex());
        quit = QuitAction();
    }
    if (quit) {
        if (ImGui::Button("Quit game")) ImGui::OpenPopup("Quit the game?###TriAevumF1Quit");
        ImGui::SameLine();
        ImGui::TextDisabled("Settings are kept; the game's progress only by saving in the game.");
        if (ImGui::BeginPopupModal("Quit the game?###TriAevumF1Quit", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Close the game now? Progress is kept only if you saved in the game.");
            if (ImGui::Button("Keep playing")) {
                std::fprintf(stderr, "TRIAEVUM_MENU_QUIT declined in the settings window\n");
                ImGui::CloseCurrentPopup();
            }
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            if (ImGui::Button("Quit")) {
                ImGui::CloseCurrentPopup();
                quit();
            }
            ImGui::EndPopup();
        }
    }
    std::pair<std::function<bool()>, std::function<void(bool)>> hud;
    std::vector<VrToggle> toggles;
    std::function<void()> vrPanel;
    {
        std::scoped_lock lock(PanelTabMutex());
        hud = VrHudToggle();
        toggles = VrToggles();
        vrPanel = VrPanel();
    }
    // The VR ticks: on the VR tab when there is one (each help line below its tick, the panel
    // being narrow at VR's doubled size), else above the tabs
    const auto drawVrTicks = [&](bool wrapped) {
        const auto help = [wrapped](const char* text) {
            if (wrapped) {
                ImGui::Indent();
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("%s", text);
                ImGui::PopStyleColor();
                ImGui::Unindent();
            } else {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", text);
            }
        };
        if (hud.first && hud.second) {
            bool shown = hud.first();
            if (ImGui::Checkbox("Show the HUD in VR", &shown)) hud.second(shown);
            help("Hearts, items, the map; text boxes and menus always show. Saved to vr.cfg.");
        }
        for (const auto& toggle : toggles) {
            if (!toggle.On || !toggle.Set) continue;
            bool on = toggle.On();
            if (ImGui::Checkbox(toggle.Label.c_str(), &on)) toggle.Set(on);
            if (!toggle.Help.empty()) help(toggle.Help.c_str());
        }
    };
    const bool windowAppearing = ImGui::IsWindowAppearing();
    if (!vrPanel) drawVrTicks(false);
    if (quit || (!vrPanel && ((hud.first && hud.second) || !toggles.empty()))) ImGui::Separator();
    // The graphics header (F2, the preset): above the tabs, or with a VR tab at the top of the
    // Display tab, so the VR tab has the panel's height
    const auto drawGraphicsHeader = [&]() {
        const bool nativeRequired = GraphicsSettingsRuntime::Instance().NativePresentationOverrideRequired();
        if (nativeRequired) {
            ImGui::TextWrapped("Native presentation: Grass, Toon/outline, AO and reflections are unavailable in this build.");
        } else {
            ImGui::TextWrapped("F2: quick native presentation - Grass, Toon/outline, AO and reflections off.");
        }
        const bool nativeOverride = GraphicsSettingsRuntime::Instance().NativePresentationOverrideActive();
        ImGui::PushStyleColor(ImGuiCol_Text, nativeOverride ? ImVec4(1.0F, 0.78F, 0.25F, 1.0F)
                                                          : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped(nativeRequired ? "Vulkan/NRI active. Configured effect values are preserved." : nativeOverride
            ? "F2 override ACTIVE. Configured effects are suspended; press F2 to restore."
            : "F2 override inactive. Using configured effects.");
        ImGui::PopStyleColor();
        DrawTitleSceneViewNotice();
        ImGui::Separator();
    };
    const bool nativeRequired = GraphicsSettingsRuntime::Instance().NativePresentationOverrideRequired();
    if (!vrPanel) drawGraphicsHeader();
    DrawPresentationStatus();
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.48F);
    if (!vrPanel) DrawPresetSelector();
    // Application tabs: the Display and Lighting groups join the built-in
    // tabs of those names; every other group (or ungrouped tab) is a
    // top-level tab, in the order it was first installed.
    std::vector<std::shared_ptr<GraphicsSettingsPanelTab>> displayTabs;
    std::vector<std::shared_ptr<GraphicsSettingsPanelTab>> lightingTabs;
    std::vector<std::pair<std::string, std::vector<std::shared_ptr<GraphicsSettingsPanelTab>>>> groups;
    for (const auto& tab : SnapshotPanelTabs()) {
        const char* group = tab->Group();
        if (group != nullptr && std::string_view(group) == kDisplaySettingsGroup) {
            displayTabs.push_back(tab);
            continue;
        }
        if (group != nullptr && std::string_view(group) == kLightingSettingsGroup) {
            lightingTabs.push_back(tab);
            continue;
        }
        const std::string name = group != nullptr ? group : tab->Label();
        auto existing = std::find_if(groups.begin(), groups.end(),
                                     [&](const auto& entry) { return entry.first == name; });
        if (existing == groups.end()) {
            groups.emplace_back(name, std::vector<std::shared_ptr<GraphicsSettingsPanelTab>>{});
            existing = std::prev(groups.end());
        }
        existing->second.push_back(tab);
    }
    const auto drawApplicationTab = [](const std::shared_ptr<GraphicsSettingsPanelTab>& tab) {
        ImGui::PushID(tab->Label());
        tab->Draw();
        ImGui::PopID();
    };
    // An unsaved preview (the scene lights before their Save) is marked on its
    // tab and its group, and named above the tabs, wherever F1 is (#68).
    const bool lightingPreview = std::any_of(lightingTabs.begin(), lightingTabs.end(),
                                             [](const auto& tab) { return tab->HasUnsavedPreview(); });
    if (lightingPreview) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0F, 0.78F, 0.25F, 1.0F));
        ImGui::TextWrapped("Lighting > Lights & Shadows: %s. Save the scene lights there to keep the edits.",
                           kUnsavedPreviewMarker);
        ImGui::PopStyleColor();
    }
    if (ImGui::BeginTabBar("##Oot3dSettingsTabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
        // VR: its own tab, first, open whenever the window opens
        if (vrPanel && ImGui::BeginTabItem("VR", nullptr,
                                           windowAppearing ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None)) {
            ImGui::BeginChild("##VrContent");
            ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.45F);
            drawVrTicks(true);
            ImGui::Separator();
            vrPanel();
            ImGui::PopItemWidth();
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Display")) {
            // The renderer's sections, then the application's below them.
            ImGui::BeginChild("##DisplayContent");
            if (vrPanel) {
                ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.48F);
                drawGraphicsHeader();
                DrawPresetSelector();
                ImGui::PopItemWidth();
                ImGui::Separator();
            }
            DrawSettingsSections({&GraphicsSettingsPanel::DrawDisplaySettings,
                                  &GraphicsSettingsPanel::DrawAntialiasingSettings,
                                  &GraphicsSettingsPanel::DrawMotionSettings});
            for (const auto& tab : displayTabs) drawApplicationTab(tab);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Lighting", nullptr,
                                lightingPreview ? ImGuiTabItemFlags_UnsavedDocument : ImGuiTabItemFlags_None)) {
            DrawLightingTab(lightingTabs);
            ImGui::EndTabItem();
        }
        if (!nativeRequired && ImGui::BeginTabItem("Grass")) {
            DrawGrassSettings();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Materials")) {
            DrawMaterialsTab();
            ImGui::EndTabItem();
        }
        // A developer lab tab request; product builds have none.
        std::string requested;
#if defined(TRIAEVUM_RENDERER_DEVELOPER_TOOLS)
        {
            std::scoped_lock lock(PanelTabMutex());
            requested = std::exchange(RequestedTab(), {});
        }
#endif
        for (const auto& [name, tabs] : groups) {
            if (!ImGui::BeginTabItem(name.c_str(), nullptr,
                                     name == requested ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None))
                continue;
            if (tabs.size() == 1U && tabs.front()->Group() == nullptr) {
                drawApplicationTab(tabs.front());
            } else if (ImGui::BeginTabBar(("##" + name + "Sections").c_str(), ImGuiTabBarFlags_FittingPolicyScroll)) {
                for (const auto& tab : tabs) {
                    if (ImGui::BeginTabItem(tab->Label())) {
                        drawApplicationTab(tab);
                        ImGui::EndTabItem();
                    }
                }
                ImGui::EndTabBar();
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::PopItemWidth();
}

void GraphicsSettingsPanel::DrawTitleSceneViewNotice() {
    // Grass and the view-dependent effects keep their settings but stay
    // inactive while the title publishes no scene view.
    const auto capabilities = GraphicsSettingsRuntime::Instance().Capabilities();
    if (capabilities.Has(GraphicsCapability::TitleSceneView)) return;
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0F, 0.78F, 0.25F, 1.0F));
    ImGui::TextWrapped("%s Grass, shadows, ambient occlusion, reflections and global "
                       "illumination stay inactive; their settings are kept.",
                       capabilities.Get(GraphicsCapability::TitleSceneView).Reason.c_str());
    ImGui::PopStyleColor();
}

void GraphicsSettingsPanel::DrawGrassSettings() {
    auto& runtime = GraphicsSettingsRuntime::Instance();
    auto settings = runtime.Snapshot();
    if (DrawGrassSettingsPanel(settings.Grass, settings.GrassSavedPreset, mGrassPanelState)) {
        settings.Preset = GraphicsPreset::Custom;
        mGrassPanelState.Status = SettingsUi::DescribeApply(
            runtime.Apply(settings, !ImGui::IsAnyItemActive()));
    }
}

void GraphicsSettingsPanel::DrawTextureSettings() {
    auto& runtime = GraphicsSettingsRuntime::Instance();
    auto settings = runtime.Snapshot();
    if (DrawAzaharTexturePackPanel(settings.TexturePacks.Azahar, mTexturePackPanelState)) {
        settings.Preset = GraphicsPreset::Custom;
        mTexturePackPanelState.Status = SettingsUi::DescribeApply(runtime.Apply(settings));
    }
}

// The graphics preset covers every graphics tab, so it sits above them: the
// built-in presets, the user's own, then Custom. Choosing one applies it.
void GraphicsSettingsPanel::DrawPresetSelector() {
    auto& runtime = GraphicsSettingsRuntime::Instance();
    auto settings = runtime.Snapshot();
    const auto userPresets = runtime.UserPresetNames();
    const auto activeUserPreset = runtime.ActiveUserPreset();
    const bool custom = settings.Preset == GraphicsPreset::Custom;
    const std::string shown = !custom ? GraphicsPresetDisplayName(settings.Preset)
                              : !activeUserPreset.empty() ? activeUserPreset : "Custom";
    const auto applyBuiltIn = [&](GraphicsPreset preset) {
        settings = GraphicsSettingsService::PresetForCurrent(preset, settings);
        mRendererStatus = SettingsUi::DescribeApply(runtime.Apply(settings));
        mRenderScaleEditing = false;
        mOutputResolutionEditing = false;
    };
    if (ImGui::BeginCombo("Graphics preset", shown.c_str())) {
        for (const auto preset : BuiltInGraphicsPresets(mPresetHost)) {
            if (ImGui::Selectable(GraphicsPresetDisplayName(preset), settings.Preset == preset)) applyBuiltIn(preset);
        }
        if (!userPresets.empty()) ImGui::SeparatorText("Your presets");
        ImGui::PushID("UserPresets");
        for (const auto& name : userPresets) {
            if (!ImGui::Selectable(name.c_str(), custom && name == activeUserPreset)) continue;
            const auto change = runtime.LoadUserPreset(name);
            mRendererStatus = change.Message;
            mPresetStatus = change.Message;
            mPresetStatusFailed = !change.Succeeded;
            mPresetPendingDelete.clear();
            mRenderScaleEditing = false;
            mOutputResolutionEditing = false;
        }
        ImGui::PopID();
        ImGui::Separator();
        if (ImGui::Selectable("Custom", custom && activeUserPreset.empty())) applyBuiltIn(GraphicsPreset::Custom);
        ImGui::EndCombo();
    }
    DrawUserPresetControls(activeUserPreset);
    if (!mRendererStatus.empty() && ImGui::TreeNode("Last change")) {
        ImGui::TextWrapped("%s", mRendererStatus.c_str());
        ImGui::TreePop();
    }
}

void GraphicsSettingsPanel::DrawUserPresetControls(const std::string& activeUserPreset) {
    auto& runtime = GraphicsSettingsRuntime::Instance();
    if (!ImGui::TreeNode("Save or delete presets")) return;
    const auto readOnly = runtime.UserPresetsReadOnlyReason();
    if (!readOnly.empty()) {
        ImGui::TextWrapped("%s Presets cannot be saved or deleted here.", readOnly.c_str());
        ImGui::TreePop();
        return;
    }
    ImGui::TextWrapped("Built-in presets cannot be changed. Save the current settings as a preset of "
                       "your own; window, output and texture packs stay as they are when it is loaded.");
    ImGui::InputTextWithHint("Preset name", "Name of a new preset", mPresetName.data(), mPresetName.size());
    const std::string_view typed(mPresetName.data());
    const auto nameError = GraphicsPresetLibrary::ValidateName(typed);
    const bool replaces = nameError == GraphicsPresetNameError::None && runtime.HasUserPreset(typed);
    ImGui::BeginDisabled(nameError != GraphicsPresetNameError::None);
    if (ImGui::Button(replaces ? "Overwrite preset" : "Save preset")) {
        const auto change = runtime.SaveUserPreset(typed);
        mPresetStatus = change.Message;
        mPresetStatusFailed = !change.Succeeded;
        mPresetPendingDelete.clear();
        if (change.Succeeded) mPresetName.fill('\0');
    }
    ImGui::EndDisabled();
    if (nameError != GraphicsPresetNameError::None && nameError != GraphicsPresetNameError::Empty) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0F, 0.45F, 0.35F, 1.0F), "%s", GraphicsPresetLibrary::DescribeNameError(nameError));
    } else if (replaces) {
        ImGui::SameLine();
        ImGui::TextDisabled("Replaces your preset of this name.");
    }

    if (activeUserPreset.empty()) {
        ImGui::BeginDisabled();
        ImGui::Button("Delete preset");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled("Choose one of your presets above to delete it.");
    } else if (mPresetPendingDelete != activeUserPreset) {
        if (ImGui::Button("Delete preset")) mPresetPendingDelete = activeUserPreset;
        ImGui::SameLine();
        ImGui::TextDisabled("\"%s\"", activeUserPreset.c_str());
    } else {
        if (ImGui::Button("Confirm delete")) {
            const auto change = runtime.DeleteUserPreset(activeUserPreset);
            mPresetStatus = change.Message;
            mPresetStatusFailed = !change.Succeeded;
            mPresetPendingDelete.clear();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) mPresetPendingDelete.clear();
        ImGui::SameLine();
        ImGui::TextWrapped("Delete \"%s\"? The current settings stay as they are.", activeUserPreset.c_str());
    }
    if (!mPresetStatus.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, mPresetStatusFailed ? ImVec4(1.0F, 0.45F, 0.35F, 1.0F)
                                                                 : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", mPresetStatus.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::TreePop();
}

void GraphicsSettingsPanel::DrawSettingsPage(const char* id, std::initializer_list<Section> sections) {
    ImGui::BeginChild(id);
    DrawSettingsSections(sections);
    ImGui::EndChild();
}

void GraphicsSettingsPanel::DrawSettingsSections(std::initializer_list<Section> sections) {
    auto& runtime = GraphicsSettingsRuntime::Instance();
    auto settings = runtime.Snapshot();
    const auto capabilities = runtime.Capabilities();
    bool changed = false;
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.48F);
    for (const auto section : sections) changed |= (this->*section)(settings, capabilities);
    ImGui::PopItemWidth();
    if (changed) {
        settings.Preset = GraphicsPreset::Custom;
        mRendererStatus = SettingsUi::DescribeApply(
            runtime.Apply(settings, !ImGui::IsAnyItemActive()));
    }
}

void GraphicsSettingsPanel::DrawLightingTab(
    const std::vector<std::shared_ptr<GraphicsSettingsPanelTab>>& lightingTabs) {
    if (!ImGui::BeginTabBar("##LightingSections", ImGuiTabBarFlags_FittingPolicyScroll)) return;
    const auto section = [&](const char* label, Section draw) {
        if (ImGui::BeginTabItem(label)) {
            DrawSettingsPage(label, {draw});
            ImGui::EndTabItem();
        }
    };
    section("Lighting & GI", &GraphicsSettingsPanel::DrawLightingSettings);
    // Lights & Shadows: the application's scene lights (saved per scene) above
    // the renderer's shadows (every scene). Both act only in the Modern model,
    // so the section exists only while it is chosen.
    const bool preview = std::any_of(lightingTabs.begin(), lightingTabs.end(),
                                     [](const auto& tab) { return tab->HasUnsavedPreview(); });
    if (UsesFullSceneLighting(GraphicsSettingsRuntime::Instance().Snapshot().Effects.SurfaceLighting) &&
        ImGui::BeginTabItem("Lights & Shadows", nullptr,
                            preview ? ImGuiTabItemFlags_UnsavedDocument : ImGuiTabItemFlags_None)) {
        ImGui::BeginChild("##LightsAndShadows");
        if (preview) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0F, 0.78F, 0.25F, 1.0F));
            ImGui::TextUnformatted(kUnsavedPreviewMarker);
            ImGui::PopStyleColor();
        }
        for (const auto& tab : lightingTabs) {
            ImGui::PushID(tab->Label());
            tab->Draw();
            ImGui::PopID();
        }
        DrawSettingsSections({&GraphicsSettingsPanel::DrawShadowSettings});
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
    section("Ambient Occlusion", &GraphicsSettingsPanel::DrawAmbientOcclusionSettings);
    section("Reflections", &GraphicsSettingsPanel::DrawReflectionSettings);
    section("Toon", &GraphicsSettingsPanel::DrawToonSettings);
    ImGui::EndTabBar();
}

void GraphicsSettingsPanel::DrawMaterialsTab() {
    if (!ImGui::BeginTabBar("##MaterialSections", ImGuiTabBarFlags_FittingPolicyScroll)) return;
    if (ImGui::BeginTabItem("Texture packs")) {
        ImGui::BeginChild("##TextureContent");
        DrawTextureSettings();
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Material editor")) {
        ImGui::BeginChild("##MaterialEditorContent");
        DrawPbrMaterialEditor(mMaterialEditorState);
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Reflection materials")) {
        DrawSettingsPage("##ReflectionMaterialContent", {&GraphicsSettingsPanel::DrawReflectionMaterialSettings});
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}
} // namespace Fast::Extension
