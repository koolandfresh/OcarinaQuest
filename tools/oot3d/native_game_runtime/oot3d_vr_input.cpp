#include "oot3d_vr_input.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include <imgui.h>

#include "fast/vr/vr_head.h"
#include "oot3d_vr_camera.h"
#include "oot3d_vr_fishing.h"
#include "oot3d_vr_combat.h"
#include "oot3d_vr_pause.h"
#include "oot3d_vr_wheel.h"
#include "oot3d_vr_wrist_grid.h"
#include "oot3d_vr_wrist_pointer.h"

namespace Oot3dA32Window {
namespace {

using ThreeDsRecomp::Input::Button;
// When the program started (tests: TRIAEVUM_VR_TEST_LOCK)
const std::chrono::steady_clock::time_point gProcessStart = std::chrono::steady_clock::now();

// ---- The wrist screen: the right controller points at the left wrist's screen (its own pointing
// ray, as the headset's system pointer) and its trigger taps it (held and moved: a drag). A dot
// shows where it points (within 70 cm). Its tip on the screen (within 8 cm) points there instead,
// and touching the screen with it taps too. A tap (a light pulse) is a touch of the game's lower
// screen, or (the screen collapsed to its VIEW button) expands it; the VIEW button on the expanded
// screen collapses it (neither is the game's). Come to it with the trigger let go: held as it
// comes (a swing, a lift) it is not at the screen until let go. Off while the bow is out (its
// string is drawn right there).
bool gAtWrist = false;
bool gWheelContextBlocked = false;   // a pause page, text box, the Ocarina or a menu (ApplyVrControllers)
uint8_t gOcarinaOwned = 0U;          // SetVrOcarinaOwned
uint8_t gOcarinaNotes = 0x1FU;       // SetVrOcarinaNotes
uint8_t gOcarinaUse = 0xFFU;         // the Ocarina played at the mouth, for the frame to use
bool gBootsCycle = false;            // the boots gesture made, for the frame to do (VrTakeBootsCycle)
bool gBootsZone = false;             // both hands down at the feet (VrBootsGestureActive)

// The controller's tip from its grip (OpenXR's grip pose: -z out of the front of the fist)
constexpr float kTipOffset[3] = {0.0F, -0.01F, -0.075F};
constexpr float kHoverMetres = 0.08F, kBehindMetres = 0.05F, kEdgeMetres = 0.01F;
constexpr float kTouchMetres = 0.012F, kReleaseMetres = 0.02F;
// The pointer: how far it reaches, and how far off the screen's edges it still points at them
// The folded VIEW button, 3.6 cm, further
constexpr float kPointerMetres = 0.7F, kPointerEdgeMetres = 0.015F;
constexpr float kPointerPress = 0.65F, kPointerRelease = 0.25F;

// Tests: TRIAEVUM_VR_TEST_WRIST="<seconds>:<u>,<v>;..." touches the shown image's pixel (u, v)
// for a quarter second at each time (seconds since the controllers first drove the game)
struct WristTest {
  double At = 0.0;
  float U = 0.0F, V = 0.0F;
};

const std::vector<WristTest> &WristTests() {
  static const std::vector<WristTest> tests = [] {
    std::vector<WristTest> list;
    const char *text = std::getenv("TRIAEVUM_VR_TEST_WRIST");
    while (text != nullptr && *text != '\0') {
      WristTest test;
      int used = 0;
      if (std::sscanf(text, "%lf:%f,%f%n", &test.At, &test.U, &test.V, &used) != 3) break;
      list.push_back(test);
      text += used;
      if (*text != ';') break;
      ++text;
    }
    return list;
  }();
  return tests;
}

double InputSeconds() {
  static const auto start = std::chrono::steady_clock::now();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

void UpdateWristTouch(Oot3dNativeGame::NativeA32InputFrame &frame, const Fast::Vr::ControllerState &controls,
                      VrControlState &state, bool paused) {
  static const bool trace = std::getenv("TRIAEVUM_VR_WRIST_TRACE") != nullptr || !WristTests().empty();
  // What the pointer works: START's item grid in front while its Items page is open, else the wrist
  // panel (the HUD and the Ocarina's button).
  // The wrist itself takes no touches: it shows the hearts and the magic only, and the right hand
  // drawing the bow over it would press its buttons; only START's item grid, when it is on
  Fast::Vr::WristScreen wrist;
  const bool grid = Fast::Vr::LatestPauseGrid(&wrist);
  const bool shown = grid;
  bool atScreen = false, contact = false;
  float u = 0.0F, v = 0.0F;
  const double now = InputSeconds();
  bool tested = false;
  for (const auto &test : WristTests())
    if (now >= test.At && now < test.At + 0.25) tested = true, u = test.U, v = test.V;
  bool pointing = false;
  if (tested) {
    atScreen = contact = true;
  } else if (shown && wrist.Size[0] > 0.0F && wrist.Size[1] > 0.0F && (grid || !VrBowButton(nullptr, nullptr))) {
    Fast::Vr::HandSample hand;
    if (Fast::Vr::LatestHand(Fast::Vr::kRightHand, &hand) && hand.Valid) {
      // The tip at the panel (within 8 cm of its face): it points where it is
      float tip[3];
      Fast::Vr::Rotate(hand.Grip.Orientation, kTipOffset, tip);
      const float d[3] = {hand.Grip.Position[0] + tip[0] - wrist.Position[0],
                          hand.Grip.Position[1] + tip[1] - wrist.Position[1],
                          hand.Grip.Position[2] + tip[2] - wrist.Position[2]};
      const float inverse[4] = {-wrist.Orientation[0], -wrist.Orientation[1], -wrist.Orientation[2],
                                wrist.Orientation[3]};
      float local[3];
      Fast::Vr::Rotate(inverse, d, local);   // the panel's own axes: x, y on it, z out of its face
      const float halfWidth = 0.5F * wrist.Size[0], halfHeight = 0.5F * wrist.Size[1];
      atScreen = std::abs(local[0]) <= halfWidth + kEdgeMetres && std::abs(local[1]) <= halfHeight + kEdgeMetres &&
             local[2] < kHoverMetres && local[2] > -kBehindMetres;
      const bool tipTouch = atScreen && local[2] < (state.WristTouching ? kReleaseMetres : kTouchMetres);
      float x = std::clamp(local[0], -halfWidth, halfWidth), y = std::clamp(local[1], -halfHeight, halfHeight);
      // Otherwise its pointing ray: at most 70 cm to the wrist, 2.5 m to the grid in front
      float onFace[2];
      if (!atScreen && hand.AimValid &&
          WristPointerHit(wrist.Position, wrist.Orientation, wrist.Size, hand.Aim.Position, hand.Aim.Orientation,
                          grid ? 2.5F : kPointerMetres, kPointerEdgeMetres, onFace, nullptr)) {
        atScreen = pointing = true;
        x = onFace[0], y = onFace[1];
      }
      if (atScreen && !state.WristNear && controls.RightTrigger > 0.3F) atScreen = false;
      if (atScreen) {
        u = wrist.Rect[0] + (x / wrist.Size[0] + 0.5F) * wrist.Rect[2];
        v = wrist.Rect[1] + (0.5F - y / wrist.Size[1]) * wrist.Rect[3];
        // A tap: the trigger pulled (either way of pointing), or the tip on the panel
        const bool pulled = controls.RightTrigger > (state.WristTouching ? kPointerRelease : kPointerPress);
        contact = pulled || (!pointing && tipTouch);
        const float onScreen[3] = {x, y, 0.004F};
        float dot[3];
        Fast::Vr::Rotate(wrist.Orientation, onScreen, dot);
        for (int axis = 0; axis < 3; ++axis) dot[axis] += wrist.Position[axis];
        Fast::Vr::SetWristDot(true, dot);
      }
    }
  }
  if (!atScreen || tested) Fast::Vr::SetWristDot(false, nullptr);
  state.WristNear = atScreen;
  gAtWrist = atScreen;
  (void)paused;
  (void)frame;
  // Their touches are their own (canvas units), never the game's touch screen
  if (grid || VrWristGridOpen())   // START's Items page: the grid takes them all
    VrWristGridTouch(contact, u, v);
  else
    VrWristHudTouch(contact, u, v);
  if (!contact) {
    if (state.WristTouching && trace) std::fprintf(stderr, "TRIAEVUM_VR wrist touch let go\n");
    state.WristTouching = false;
    state.WristSwallow = false;
    return;
  }
  if (!state.WristTouching) {
    state.WristTouching = true;
    state.WristSwallow = true;
    Fast::Vr::HapticPulse(Fast::Vr::kRightHand, 0.1F);
    if (trace)
      std::fprintf(stderr, "TRIAEVUM_VR %s touch (%s) at (%.0f, %.0f)\n", grid ? "item grid" : "wrist",
                   tested ? "test" : pointing ? "pointer" : "tip", u, v);
  }
}

// The pause screens' pointer: the right controller's ray at the HUD panel (where the game's
// pause screens show), its trigger the touch. TRIAEVUM_VR_PANEL_TEST="at:u,v;..." touches the
// panel at (u, v) for a quarter second from `at` seconds (tests without a headset).
void UpdatePanelPointer(const Fast::Vr::ControllerState &controls, VrControlState &state, bool active) {
  static const std::vector<WristTest> tests = [] {
    std::vector<WristTest> list;
    const char *text = std::getenv("TRIAEVUM_VR_PANEL_TEST");
    while (text != nullptr && *text != '\0') {
      WristTest test;
      int used = 0;
      if (std::sscanf(text, "%lf:%f,%f%n", &test.At, &test.U, &test.V, &used) != 3) break;
      list.push_back(test);
      text += used;
      if (*text != ';') break;
      ++text;
    }
    return list;
  }();
  const bool wasPointing = state.PanelPointing;
  state.PanelPointing = false;
  bool pulled = false;
  // A point on the panel (0..1 across it) to the picture the top screen is drawn in there
  // (Vr::HudCanvas), in panel pixels. On the cinema's flat screen (SetMenuOnScreen: the file select's
  // cards in the flat title) the whole screen is that picture: `screenAspect` its width over its height.
  float screenAspect = 0.0F;
  const auto toPicture = [&state, &screenAspect](float u, float v) {
    if (screenAspect > 0.0F) {
      constexpr float kHeight = 960.0F;
      state.PanelX = u * kHeight * screenAspect;
      state.PanelY = v * kHeight;
      state.PictureWidth = kHeight * screenAspect;
      state.PictureHeight = kHeight;
      return;
    }
    uint32_t width = 0U, height = 0U;
    if (!Fast::Vr::HudExtent(false, &width, &height) || width == 0U || height == 0U) width = 1600U, height = 960U;
    float picture[4] = {0.0F, 0.0F, 1.0F, 1.0F};
    (void)Fast::Vr::HudCanvas(picture);
    state.PanelX = (u - picture[0]) * float(width);
    state.PanelY = (v - picture[1]) * float(height);
    state.PictureWidth = std::max(1.0F, picture[2] * float(width));
    state.PictureHeight = std::max(1.0F, picture[3] * float(height));
  };
  if (active) {
    const double now = InputSeconds();
    Fast::Vr::WristScreen panel;
    const bool havePanel = Fast::Vr::LatestHudPanel(&panel) && panel.Size[0] > 0.0F && panel.Size[1] > 0.0F;
    if (havePanel && panel.Screen) screenAspect = panel.Size[0] / panel.Size[1];
    // A test without a headset: no screen published, the game's own say, at 16:9
    else if (!havePanel && Fast::Vr::MenuOnScreen()) screenAspect = 16.0F / 9.0F;
    for (const auto &test : tests)
      if (now >= test.At && now < test.At + 0.25) {
        if (!wasPointing)
          std::fprintf(stderr, "TRIAEVUM_VR panel test at %.2f s: (%.3f, %.3f)%s\n", now, test.U, test.V,
                       screenAspect > 0.0F ? " on the cinema's screen" : "");
        state.PanelPointing = pulled = true;
        toPicture(test.U, test.V);
      }
    Fast::Vr::HandSample hand;
    float onFace[2];
    if (!state.PanelPointing && havePanel &&
        Fast::Vr::LatestHand(Fast::Vr::kRightHand, &hand) && hand.Valid && hand.AimValid &&
        WristPointerHit(panel.Position, panel.Orientation, panel.Size, hand.Aim.Position, hand.Aim.Orientation, 8.0F,
                        0.02F, onFace, nullptr)) {
      const float x = std::clamp(onFace[0], -0.5F * panel.Size[0], 0.5F * panel.Size[0]);
      const float y = std::clamp(onFace[1], -0.5F * panel.Size[1], 0.5F * panel.Size[1]);
      state.PanelPointing = true;
      // A hand's tremor is no move: the point moves once the aim leaves it by 6 panel pixels
      uint32_t panelWidth = 0U, panelHeight = 0U;
      if (!Fast::Vr::HudExtent(false, &panelWidth, &panelHeight) || panelWidth == 0U || panelHeight == 0U)
        panelWidth = 1600U, panelHeight = 960U;
      const float u = x / panel.Size[0] + 0.5F, v = 0.5F - y / panel.Size[1];
      if (!wasPointing || std::hypot((u - state.PanelAimU) * float(panelWidth), (v - state.PanelAimV) * float(panelHeight)) > 6.0F)
        state.PanelAimU = u, state.PanelAimV = v;
      toPicture(state.PanelAimU, state.PanelAimV);
      // Come to the panel with the trigger let go (a page turn's pull is not a touch)
      pulled = (wasPointing || controls.RightTrigger < kPointerRelease) &&
               controls.RightTrigger > (state.PanelTouching ? kPointerRelease : kPointerPress);
      const float onScreen[3] = {(state.PanelAimU - 0.5F) * panel.Size[0], (0.5F - state.PanelAimV) * panel.Size[1], 0.01F};
      float dot[3];
      Fast::Vr::Rotate(panel.Orientation, onScreen, dot);
      for (int axis = 0; axis < 3; ++axis) dot[axis] += panel.Position[axis];
      Fast::Vr::SetWristDot(true, dot, panel.Orientation);
    }
  }
  if (state.PanelPointing && pulled && !state.PanelTouching) Fast::Vr::HapticPulse(Fast::Vr::kRightHand, 0.1F);
  state.PanelTouching = state.PanelPointing && pulled;
}

// An analog press with a gap between press and release (Majora's Mask VR's TriggerHold).
bool Hold(float value, bool held) {
  if (value > 0.65F) return true;
  if (value < 0.25F) return false;
  return held;
}

// A stick to the native range: a round dead zone of 0.18 (MM VR's Axis), full range from 0.83 of a
// push (where Majora's Mask VR's chain - its Axis, the game's own caps - reaches full speed)
void StickToNative(const float stick[2], int16_t *x, int16_t *y) {
  const float length = std::sqrt(stick[0] * stick[0] + stick[1] * stick[1]);
  if (length <= 0.18F) {
    *x = 0;
    *y = 0;
    return;
  }
  const float scale = std::min(1.0F, (length - 0.18F) / 0.65F) / length;
  constexpr float kMaximum = static_cast<float>(ThreeDsRecomp::Input::kNativeStickMaximum);
  *x = static_cast<int16_t>(std::lround(std::clamp(stick[0] * scale, -1.0F, 1.0F) * kMaximum));
  *y = static_cast<int16_t>(std::lround(std::clamp(stick[1] * scale, -1.0F, 1.0F) * kMaximum));
}

void Press(Oot3dNativeGame::NativeA32InputFrame &frame, Button button, bool held) {
  if (held) ThreeDsRecomp::Input::SetButtonHeld(frame, button, true);
}

#include "oot3d_vr_fishing_controls.inc"

// The stick of the two pushed further, per axis.
float Axis(const Fast::Vr::ControllerState &controls, int index) {
  const float left = controls.LeftStick[index], right = controls.RightStick[index];
  return std::abs(left) >= std::abs(right) ? left : right;
}

void SendKey(ImGuiKey key, bool down, bool &held) {
  if (down == held) return;
  held = down;
  ImGui::GetIO().AddKeyEvent(key, down);
}

// The settings window through ImGui's keyboard navigation (its gamepad navigation needs a pad the
// platform backend reports): arrows move, Space activates, Escape backs out. Called with
// `controls` null, it lets go of every key and of the navigation.
void DriveSettingsWindow(const Fast::Vr::ControllerState *controls, VrControlState &state) {
  if (ImGui::GetCurrentContext() == nullptr) return;
  auto &io = ImGui::GetIO();
  if (controls == nullptr) {
    if (!state.NavOwned) return;
    SendKey(ImGuiKey_UpArrow, false, state.NavUp);
    SendKey(ImGuiKey_DownArrow, false, state.NavDown);
    SendKey(ImGuiKey_LeftArrow, false, state.NavLeft);
    SendKey(ImGuiKey_RightArrow, false, state.NavRight);
    SendKey(ImGuiKey_Space, false, state.NavActivate);
    SendKey(ImGuiKey_Escape, false, state.NavCancel);
    io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
    state.NavOwned = false;
    return;
  }
  state.NavOwned = true;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  const float x = Axis(*controls, 0), y = Axis(*controls, 1);
  SendKey(ImGuiKey_UpArrow, y > 0.5F, state.NavUp);
  SendKey(ImGuiKey_DownArrow, y < -0.5F, state.NavDown);
  SendKey(ImGuiKey_LeftArrow, x < -0.5F, state.NavLeft);
  SendKey(ImGuiKey_RightArrow, x > 0.5F, state.NavRight);
  SendKey(ImGuiKey_Space, (controls->Buttons & Fast::Vr::kControllerA) != 0U, state.NavActivate);
  SendKey(ImGuiKey_Escape, (controls->Buttons & Fast::Vr::kControllerB) != 0U, state.NavCancel);
}

} // namespace

bool ApplyVrControllers(Oot3dNativeGame::NativeA32InputFrame &frame,
                        Oot3dNativeGame::InGameMenuHostInput &menu, bool menuOpen, bool ocarina,
                        bool settingsOpen, bool textboxOpen, bool naviPrompting, int pausePage,
                        VrControlState &state) {
  gAtWrist = false;
  Fast::Vr::ControllerState controls;
  if (!Fast::Vr::LatestControllers(&controls)) {
    Fishing::Interrupt();
    DriveSettingsWindow(nullptr, state);
    const bool reported = state.Reported;
    state = VrControlState{};
    state.Reported = reported;
    return false;
  }
  if (!state.Reported) {
    state.Reported = true;
    std::fprintf(stderr, "TRIAEVUM_VR controllers: the Majora's Mask VR layout drives the game\n");
  }
  if (Fast::Vr::GameCinema()) state.TurnNeutral = false;
  uint32_t held = controls.Buttons;   // Masked below while the wheel's grip is down
  const uint32_t released = state.PreviousButtons & ~held;
  uint32_t pressed = held & ~state.PreviousButtons;
  state.PreviousButtons = held;
  state.LeftTrigger = Hold(controls.LeftTrigger, state.LeftTrigger);
  state.RightTrigger = Hold(controls.RightTrigger, state.RightTrigger);
  state.LeftGrip = Hold(controls.LeftGrip, state.LeftGrip);
  state.RightGrip = Hold(controls.RightGrip, state.RightGrip);

  // The pause button (vr.cfg pause_button, the PC's Controls page): both stick clicks together where the settings
  // say so - the PC's default, because a streaming app such as Virtual Desktop takes the Menu button for its own
  // menu - otherwise the left controller's Menu button, as on a Quest on its own. With the sticks chosen the Menu
  // button does nothing in the game. The chord is always taken, so that it is never also a single click. The left
  // click alone recentres, on release; the right one alone does nothing.
  constexpr uint32_t kBothSticks = Fast::Vr::kControllerLeftStick | Fast::Vr::kControllerRightStick;
  const bool pauseWithSticks = Fast::Vr::CurrentSettings().PauseWithSticks;
  bool chordPressed = false;
  if ((held & kBothSticks) == kBothSticks && !state.ChordUsed) {
    state.ChordUsed = true;
    chordPressed = true;
  }
  const bool pausePressed = pauseWithSticks ? chordPressed : (pressed & Fast::Vr::kControllerMenu) != 0U;
  const bool pauseHeld = pauseWithSticks ? (held & kBothSticks) == kBothSticks : (held & Fast::Vr::kControllerMenu) != 0U;
  if (!state.ChordUsed && !settingsOpen && !menuOpen) {
    if ((released & Fast::Vr::kControllerLeftStick) != 0U) Fast::Vr::RequestRecenter();
  }
  if ((held & kBothSticks) == 0U) state.ChordUsed = false;

  const bool fishing = Fishing::Active() && !menuOpen && !settingsOpen && pausePage < 0 &&
                       !textboxOpen && !ocarina && !VrStoryCutscene();
  if (Fishing::Active() && (!fishing || (released & Fast::Vr::kControllerLeftStick))) Fishing::Interrupt();

  if (settingsOpen) {
    // The settings window holds the game: the controllers are its.
    DriveSettingsWindow(&controls, state);
    return true;
  }
  DriveSettingsWindow(nullptr, state);

  // The menu is drawn on the HUD panel, its picture the panel's (its canvas takes that shape)
  uint32_t panelWidth = 0U, panelHeight = 0U;
  if (!Fast::Vr::HudExtent(false, &panelWidth, &panelHeight) || panelWidth == 0U || panelHeight == 0U)
    panelWidth = 1600U, panelHeight = 960U;
  menu.PictureX = 0U, menu.PictureY = 0U;
  menu.PictureWidth = panelWidth, menu.PictureHeight = panelHeight;
  menu.PictureHeightMillimetres = 0.0F;
  if (menuOpen) {
    // The menu is pointed at: the right controller's ray on its panel (fixed in the room while it
    // is open) is the pointer, a dot where it lands; the trigger (or A) clicks, the right stick
    // scrolls. Not pointing at it: the left stick moves through the rows, A confirms. B goes
    // back; the left trigger turns to the previous tab, the right one to the next while it is not
    // pointing at the menu.
    const double now = InputSeconds();
    const float dt = static_cast<float>(std::clamp(now - state.MenuPointerTime, 0.001, 0.1));
    state.MenuPointerTime = now;
    if (!state.MenuWasOpen) state.MenuPointerMode = false, state.MenuTriggerHeld = true;   // The opening chord's trigger
    state.MenuWasOpen = true;
    // The TimeSplitters 2 VR menu's controls: either hand points - the one whose trigger was pulled
    // last, the right one first - its trigger or A selects, the left stick moves through the rows and
    // changes values, the grips turn the pages, B closes
    Fast::Vr::WristScreen panel;
    Fast::Vr::HandSample hand;
    float onFace[2];
    if (controls.LeftTrigger > kPointerPress && controls.RightTrigger < kPointerRelease) state.MenuPointerHand = Fast::Vr::kLeftHand;
    if (controls.RightTrigger > kPointerPress && controls.LeftTrigger < kPointerRelease) state.MenuPointerHand = Fast::Vr::kRightHand;
    float hitSize[2] = {0.0F, 0.0F};
    const auto pointsAt = [&](int which) {
      return Fast::Vr::LatestHand(which, &hand) && hand.Valid && hand.AimValid &&
             WristPointerHit(panel.Position, panel.Orientation, hitSize, hand.Aim.Position, hand.Aim.Orientation, 8.0F,
                             0.02F, onFace, nullptr);
    };
    const bool havePanel = Fast::Vr::LatestHudPanel(&panel) && panel.Size[0] > 0.0F && panel.Size[1] > 0.0F;
    hitSize[0] = panel.Size[0], hitSize[1] = panel.Size[1];
    int pointer = state.MenuPointerHand;
    bool aiming = havePanel && pointsAt(pointer);
    if (havePanel && !aiming) {
      pointer = pointer == Fast::Vr::kRightHand ? Fast::Vr::kLeftHand : Fast::Vr::kRightHand;
      aiming = pointsAt(pointer);
    }
    const float pointerTrigger = pointer == Fast::Vr::kLeftHand ? controls.LeftTrigger : controls.RightTrigger;
    const bool a = (held & Fast::Vr::kControllerA) != 0U;
    // The trigger as a click: pressed past 0.65, let go under 0.25 (and let go once first)
    if (pointerTrigger < kPointerRelease) state.MenuTriggerHeld = false;
    const bool triggerClick = !state.MenuTriggerHeld && pointerTrigger > (state.MenuPointerPressed ? kPointerRelease : kPointerPress);
    menu.PointerWheel = 0.0F;
    const bool wasAiming = state.MenuPointerMode;
    state.MenuPointerMode = aiming;
    if (aiming) {
      const float x = std::clamp(onFace[0], -0.5F * hitSize[0], 0.5F * hitSize[0]);
      const float y = std::clamp(onFace[1], -0.5F * panel.Size[1], 0.5F * panel.Size[1]);
      // A hand's tremor is no move: the menu focuses the row under a moving pointer, which would
      // undo every scroll. The pointer moves once the aim has left it by 6 panel pixels.
      const float aimX = (x / panel.Size[0] + 0.5F) * float(panelWidth);
      const float aimY = (0.5F - y / panel.Size[1]) * float(panelHeight);
      if (!wasAiming || std::hypot(aimX - state.MenuPointerX, aimY - state.MenuPointerY) > 6.0F)
        state.MenuPointerX = aimX, state.MenuPointerY = aimY;
      const bool pressed = triggerClick || a;
      if (pressed && !state.MenuPointerPressed) Fast::Vr::HapticPulse(pointer, 0.1F);
      state.MenuPointerPressed = pressed;
      menu.PointerPresent = true;
      state.MenuHoverHand = pointer;
      menu.PointerX = state.MenuPointerX, menu.PointerY = state.MenuPointerY;
      menu.PointerPressed = pressed;
      // The right stick scrolls a row at a time (the menu takes any part of a notch as a whole
      // one): a row as it is pushed, then about four a second while it is held past 0.4 s
      const int direction = controls.RightStick[1] > 0.5F ? 1 : controls.RightStick[1] < -0.5F ? -1 : 0;
      if (direction == 0 || std::abs(controls.RightStick[1]) < 0.3F) {
        state.MenuScrollDirection = 0;
      } else if (direction != state.MenuScrollDirection) {
        state.MenuScrollDirection = direction;
        state.MenuScrollNext = now + 0.4;
        menu.PointerWheel = static_cast<float>(direction);
      } else if (now >= state.MenuScrollNext) {
        state.MenuScrollNext = now + 0.25;
        menu.PointerWheel = static_cast<float>(direction);
      }
      const float onPanel[3] = {x, y, 0.01F};
      float dot[3];
      Fast::Vr::Rotate(panel.Orientation, onPanel, dot);
      for (int axis = 0; axis < 3; ++axis) dot[axis] += panel.Position[axis];
      Fast::Vr::SetWristDot(true, dot, panel.Orientation);
    } else {
      state.MenuPointerPressed = false;
      // No pointer: the window's mouse is not the menu's in VR
      menu.PointerPresent = false;
      menu.PointerPressed = false;
      menu.Confirm = menu.Confirm || a;
    }
    // The left stick: the rows and their values, pointing or not
    menu.Up = menu.Up || controls.LeftStick[1] > 0.5F;
    menu.Down = menu.Down || controls.LeftStick[1] < -0.5F;
    menu.Left = menu.Left || controls.LeftStick[0] < -0.5F;
    menu.Right = menu.Right || controls.LeftStick[0] > 0.5F;
    menu.Back = menu.Back || (held & Fast::Vr::kControllerB) != 0U;
    menu.TabPrevious = menu.TabPrevious || state.LeftGrip;
    menu.TabNext = menu.TabNext || state.RightGrip;
    // The pause button again closes VR's pause panel
    if (pausePressed && VrPauseOpen()) RequestVrPause();
    return true;
  }
  state.MenuWasOpen = false;
  // Keep message advance, choices and the game's explicit song prompts. Do not route the same
  // buttons or movements into sword, item, locomotion, wrist touch or turn requests.
  if (VrStoryCutscene() && !ocarina && pausePage < 0) {
    gWheelContextBlocked = true;
    Press(frame, Button::A, (held & Fast::Vr::kControllerA) != 0U);
    if (textboxOpen) {
      Press(frame, Button::B, (held & Fast::Vr::kControllerB) != 0U);
      StickToNative(controls.LeftStick, &frame.Hid.CirclePadX, &frame.Hid.CirclePadY);
    }
    return true;
  }
  // The wrist screen's touches (the right hand there: its trigger does nothing else)
  if (fishing) Fast::Vr::SetWristDot(false, nullptr);
  else UpdateWristTouch(frame, controls, state, pausePage >= 0);
  if (gAtWrist) state.RightTrigger = false;
  // The pause screens' pointer (the HUD panel): the trigger touches there, it turns no page
  UpdatePanelPointer(controls, state, pausePage >= 0 && !gAtWrist);
  if (state.PanelPointing) state.RightTrigger = false;

  // First person (Majora's Mask VR): the left stick walks where the head looks, the right stick
  // turns (snap turns, or smooth ones), and the game's camera stick is not used.
  float firstPersonStick[4];
  const bool firstPerson = VrFirstPersonStick(firstPersonStick);
  if (!firstPerson) state.TurnNeutral = false;
  float leftStick[2] = {controls.LeftStick[0], controls.LeftStick[1]};
  if (firstPerson) {
    // Walking where the head looks; the pause screens, text boxes' choices and the Ocarina take
    // the stick as it is (up is up, whichever way the head turned). A message Link may walk on under
    // (Navi's, a token's: he neither talks nor is held, VrLinkInTalk) is no choice: he walks where
    // the head looks then too - the game turns its camera to the message's subject meanwhile, and the
    // stick as it is would walk him by that camera, not by the player's facing.
    const bool freeUnderText = textboxOpen && !VrLinkInTalk();
    if (pausePage < 0 && (!textboxOpen || freeUnderText) && !ocarina && !(fishing && Fishing::session.phase >= 3)) {
      const float sx = leftStick[0], sy = leftStick[1];
      leftStick[0] = firstPersonStick[0] * sx + firstPersonStick[1] * sy;
      leftStick[1] = firstPersonStick[2] * sx + firstPersonStick[3] * sy;
      // The Quest's log: a message Link walks under, and now and then while the stick is pushed under it, the
      // stick, the turn from the game camera's heading to the walk's, and what the game is given
      static bool lastFree = false;
      static auto nextLine = std::chrono::steady_clock::time_point{};
      const auto nowLine = std::chrono::steady_clock::now();
      if (freeUnderText != lastFree)
        std::fprintf(stderr, "TRIAEVUM_VR stick: %s\n", freeUnderText ? "a message is open and Link is free: he walks where the head looks"
                                                                       : "no message over Link's walk");
      lastFree = freeUnderText;
      if (freeUnderText && std::hypot(sx, sy) > 0.5F && nowLine >= nextLine) {
        nextLine = nowLine + std::chrono::seconds(1);
        std::fprintf(stderr, "TRIAEVUM_VR stick under a message: %.2f %.2f -> %.2f %.2f to the game (walk turned %.0f degrees from "
                             "the game camera's heading)\n",
                     sx, sy, leftStick[0], leftStick[1],
                     std::atan2(firstPersonStick[1], firstPersonStick[0]) * 57.2958F);
      }
    }
    const auto &settings = Fast::Vr::CurrentSettings();
    constexpr float kDegrees = 3.14159265358979F / 180.0F;
    // No turning while the dominant grip holds the item wheel, as in Majora's Mask VR, in the pause
    // menu, or while the Ocarina is played: its sticks are its notes
    const bool wheelGrip = !fishing && (settings.LeftHanded ? state.LeftGrip : state.RightGrip);
    // Nor while climbing by hand, as Majora's Mask VR
    float climbingX = 0.0F, climbingY = 0.0F;
    const bool climbing = VrClimbStick(&climbingX, &climbingY);
    // Before accepting either smooth or snap turns, see a real neutral
    // sample in play. A masked menu value must never arm the stick.
    const bool masked = wheelGrip || pausePage >= 0 || ocarina || climbing || Fast::Vr::GameCinema();
    const float deadZone = settings.SnapTurnDegrees > 0.0F ? 0.3F : settings.TurnDeadZonePercent / 100.0F;
    if (!masked && std::abs(controls.RightStick[0]) <= deadZone) state.TurnNeutral = true;
    const float turn = masked || !state.TurnNeutral ? 0.0F : controls.RightStick[0];
    // The time since the last poll: the turn's real rate
    static auto lastPoll = std::chrono::steady_clock::now();
    const auto nowPoll = std::chrono::steady_clock::now();
    const float dt = std::clamp(std::chrono::duration<float>(nowPoll - lastPoll).count(), 0.0F, 0.05F);
    lastPoll = nowPoll;
    if (settings.SnapTurnDegrees > 0.0F) {
      if (std::abs(turn) > 0.7F && state.TurnArmed) {
        AddVrBodyTurn((turn > 0.0F ? -1.0F : 1.0F) * settings.SnapTurnDegrees * kDegrees);
        state.TurnArmed = false;
      } else if (std::abs(turn) < 0.3F) {
        state.TurnArmed = true;
      }
    } else if (std::abs(turn) > deadZone) {
      // Rescale the remaining travel so a full tilt still reaches the chosen turn speed.
      const float axis = std::copysign((std::min(std::abs(turn), 1.0F) - deadZone) / (1.0F - deadZone), turn);
      AddVrBodyTurn(-axis * settings.SmoothTurnDegreesPerSecond * kDegrees * dt);
    }
  }
  // The left stick walks (the Circle Pad), unless the keyboard or a pad pushes further.
  int16_t x = 0, y = 0;
  StickToNative(leftStick, &x, &y);
  if (std::abs(x) + std::abs(y) > std::abs(frame.Hid.CirclePadX) + std::abs(frame.Hid.CirclePadY)) {
    frame.Hid.CirclePadX = x;
    frame.Hid.CirclePadY = y;
  }
  if (fishing) {
    gWheelContextBlocked = true;
    (void)VrTakeGripTap();
    if (pausePressed && VrPauseAvailable()) {
      Fishing::Interrupt();
      RequestVrPause();
    } else {
      FishingControls(frame, controls, held);
    }
    return true;
  }
  // Climbing by hand: the grabbing hands' pulls are the stick (the game climbs with it)
  float climbX = 0.0F, climbY = 0.0F;
  const bool climbGrab = VrClimbStick(&climbX, &climbY);
  if (climbGrab) {
    constexpr float kMaximum = static_cast<float>(ThreeDsRecomp::Input::kNativeStickMaximum);
    frame.Hid.CirclePadX = static_cast<int16_t>(std::lround(climbX * kMaximum));
    frame.Hid.CirclePadY = static_cast<int16_t>(std::lround(climbY * kMaximum));
  }
  StickToNative(controls.RightStick, &x, &y);
  if (!firstPerson && pausePage != kVrPauseItems &&
      std::abs(x) + std::abs(y) > std::abs(frame.CStick.X) + std::abs(frame.CStick.Y)) {
    frame.CStick.X = x;
    frame.CStick.Y = y;
    frame.CStick.Kind = ThreeDsRecomp::Input::AxisInputKind::Absolute;
  }

  // Majora's Mask VR (input.h): once the dominant grip is past 0.25 (the item wheel's grip) the
  // controller's own buttons press nothing - in first person, outside the pause menu, text boxes
  // and the Ocarina (the hand's lifting, diving and climbing presses below stay)
  const bool dominantGripDown =
      firstPerson && pausePage < 0 && !textboxOpen && !ocarina &&
      (Fast::Vr::CurrentSettings().LeftHanded ? controls.LeftGrip : controls.RightGrip) > 0.25F;
  if (dominantGripDown) {
    held &= ~(Fast::Vr::kControllerA | Fast::Vr::kControllerB | Fast::Vr::kControllerX | Fast::Vr::kControllerY);
    pressed &= ~(Fast::Vr::kControllerA | Fast::Vr::kControllerB | Fast::Vr::kControllerX | Fast::Vr::kControllerY);
  }
  // The item wheel waits while it could not be used: Majora's Mask VR's Menu.cpp gates
  gWheelContextBlocked = pausePage >= 0 || textboxOpen || ocarina || settingsOpen || menuOpen || VrDoorBusy();
  const bool a = (held & Fast::Vr::kControllerA) != 0U, b = (held & Fast::Vr::kControllerB) != 0U;
  const bool xButton = (held & Fast::Vr::kControllerX) != 0U, yButton = (held & Fast::Vr::kControllerY) != 0U;
  // Princess Ruto in Link's arms: A is the game's as ever - a door ahead opens with her carried through, otherwise A
  // throws or puts her down, as in the game (her being left behind after doors was her carried state, fixed in
  // oot3d_vr_combat.cpp UpdateCarry, not A).
  const bool aToGame = a;
  {
    static bool lastA = false;
    if (a && !lastA && firstPerson && VrRutoCarried())
      std::fprintf(stderr, "TRIAEVUM_VR Ruto: A to the game (%s)\n", VrDoorInFront() ? "a door ahead" : "throw or put down");
    lastA = a;
  }
  // Lifting by hand: the game's lift and throw; diving where you look
  Press(frame, Button::A, aToGame || VrCarryPressA() || VrDivePressA() || VrClimbPressA());
  // First person (after Majora's Mask VR's StowItem / Combat.cpp, with Y and B swapped so that lock-on is
  // on the right controller, away from the hand that moves the stick): B is lock-on, below. Y held opens
  // the gear wheel and does nothing else. A tap of the dominant grip, let go before its wheel opens, is
  // VrTakeGripTap: an item in hand is put away and the wheel's choice cleared - never the sword; with
  // nothing in hand it draws the sword only with vr.cfg sword_button, off by default (the sword comes
  // from over the shoulder). With a text box open (shops, dialogue) the buttons are the game's.
  const bool gripTap = VrTakeGripTap();
  if (firstPerson && !textboxOpen && pausePage < 0) {
    if (gripTap) {
      const bool chosen = VrWheel().Selected >= 0;
      const bool occupied = VrHandOccupied();
      // The bow from the wheel: its hand emptied, its button held while it is put away
      if (VrBowButton(nullptr, nullptr)) VrBowStow();
      ClearVrWheelSelection();
      if ((occupied && !VrSwordInHand()) || (!occupied && Fast::Vr::CurrentSettings().SwordButton && !chosen))
        VrRequestSwordToggle();   // Player_UseItem with nothing: what is in hand put away, or the sword drawn
    }
  } else {
    Press(frame, Button::B, b);
  }
  // The pause button (the Menu button, or both stick clicks: above): VR's own pause panel (oot3d_vr_pause.h) in
  // place of the 3DS pause pages, which VR never shows - in play it never reaches the game as START (a text box, a
  // transition: nothing); START only outside play (the title, the file select) and to close a 3DS page somehow open
  if (VrInPlay() && pausePage < 0) {
    if (pausePressed && !textboxOpen && VrPauseAvailable()) RequestVrPause();
  } else {
    Press(frame, Button::Start, pauseHeld);
  }
  // Majora's Mask VR's item assignment (its AssignmentState): on the pause menu's Items page the
  // right stick pushed towards one of the item wheel's slots (X up, I right, II down, Y left) and
  // let back to the middle puts the highlighted item on that slot (its own button, as the page
  // takes it); the left stick moves the highlight. A pulse in the hand when it is put.
  if (pausePage != kVrPauseItems) {
    state.AssignOpen = false;
    state.AssignArmed = false;
    state.AssignHover = -1;
  } else {
    const float sx = controls.RightStick[0], sy = controls.RightStick[1];
    const float push = std::max(std::abs(sx), std::abs(sy));
    const bool neutral = push < 0.25F;
    // StickSlot for four slots: the further axis; Majora's Mask VR's diagonals are slots 5-8
    const int direction = push < 0.55F ? -1 : std::abs(sx) > std::abs(sy) ? (sx > 0.0F ? 1 : 3) : (sy > 0.0F ? 0 : 2);
    if (neutral && !state.AssignOpen) {
      state.AssignArmed = true;
    } else {
      if (!state.AssignOpen && state.AssignArmed && direction >= 0) {
        state.AssignOpen = true;
        state.AssignArmed = false;
      }
      if (state.AssignOpen) {
        if (direction >= 0) state.AssignHover = direction;
        if (neutral) {
          state.AssignOpen = false;
          state.AssignArmed = true;
          if (state.AssignHover >= 0) {
            state.AssignSlot = state.AssignHover;
            state.AssignFrames = 3;
            Fast::Vr::HapticPulse(Fast::Vr::DominantHand(), 0.3F);
            static const bool trace = std::getenv("TRIAEVUM_VR_WHEEL_TRACE") != nullptr;
            if (trace) std::fprintf(stderr, "TRIAEVUM_VR item assigned to slot %d (the pause menu)\n", state.AssignSlot);
          }
          state.AssignHover = -1;
        }
      }
    }
  }
  if (state.AssignFrames > 0) {
    // Held a few input frames: the page reads a press
    Button slotButton = Button::A;
    if (VrWheelSlotButton(state.AssignSlot, &slotButton)) Press(frame, slotButton, true);
    --state.AssignFrames;
  }
  if (pausePage >= 0) {
    // The pause menu (Majora's Mask VR's pause triggers): the left and right triggers turn its
    // pages (L, R); X and Y put the highlighted item there too, A and B as ever. Nothing else.
    Press(frame, Button::L, state.LeftTrigger);
    Press(frame, Button::R, state.RightTrigger && !state.WristNear);   // Not while it points at the item grid
    Press(frame, Button::X, xButton);
    Press(frame, Button::Y, yButton);
    return true;
  }
  if (ocarina) {
    // The Ocarina as on the N64, the sticks as the C buttons: either stick pushed past 0.55 plays the
    // four C notes, A (or X) the A note, B or Y stops it; Link neither walks nor turns meanwhile. The
    // 3DS game's own buttons for those notes, by its songs (Zelda's Lullaby X A Y, the Song of Time
    // Y L R, Saria's Song R Y X): C-up its A, C-left its X, C-right its Y, C-down its R, the A note
    // its L.
    const auto direction = [](const float stick[2]) {
      if (std::hypot(stick[0], stick[1]) < 0.55F) return -1;
      return std::abs(stick[0]) > std::abs(stick[1]) ? (stick[0] > 0.0F ? 3 : 2) : (stick[1] > 0.0F ? 0 : 1);
    };
    int note = direction(controls.LeftStick);
    if (note < 0) note = direction(controls.RightStick);
    const auto plays = [](int bit) { return ((gOcarinaNotes >> bit) & 1U) != 0U; };
    if (note >= 0 && !plays(note + 1)) note = -1;
    frame.Hid.CirclePadX = 0;
    frame.Hid.CirclePadY = 0;
    Press(frame, Button::A, note == 0);            // up: C-up
    Press(frame, Button::R, note == 1);            // down: C-down
    Press(frame, Button::X, note == 2);            // left: C-left
    Press(frame, Button::Y, note == 3);            // right: C-right
    Press(frame, Button::L, (a || xButton) && plays(0)); // A: the A note
    Press(frame, Button::B, b || yButton);
    return true;
  }
  // Navi: her wedge on the gear wheel (the left hand's, Y held), greyed unless she has something to say. There
  // is no hand-to-head gesture for her: it conflicts with the Ocarina's. The game's first-person look (the
  // same View, with nothing to say) is never pressed in VR.
  const int offHand = Fast::Vr::DominantHand() == Fast::Vr::kRightHand ? Fast::Vr::kLeftHand : Fast::Vr::kRightHand;
  const bool offTrigger = offHand == Fast::Vr::kLeftHand ? state.LeftTrigger : state.RightTrigger;
  // The Ocarina: the off hand raised to your mouth (its grip within 15 cm of a point 7 cm below and
  // 10 cm in front of the eyes, let go of beyond 20 cm), a pulse when it is there, and its trigger
  // pulled (after a release) has Link play the Ocarina he owns. 
  bool handAtMouth = false;
  {
    Fast::Vr::HandSample hand;
    Fast::Vr::HeadState head;
    // A raised guard also passes the mouth. Require the off grip to be free
    // before arming the ocarina, including when the shield hand is the right.
    const bool offGrip = offHand == Fast::Vr::kLeftHand ? state.LeftGrip : state.RightGrip;
    if (firstPerson && !offGrip && gOcarinaOwned != 0U && !textboxOpen && Fast::Vr::LatestHand(offHand, &hand) && hand.Valid &&
        Fast::Vr::LatestHead(&head)) {
      const float d[3] = {hand.Grip.Position[0] - head.Head.Position[0], hand.Grip.Position[1] - head.Head.Position[1],
                          hand.Grip.Position[2] - head.Head.Position[2]};
      const float inverse[4] = {-head.Head.Orientation[0], -head.Head.Orientation[1], -head.Head.Orientation[2],
                                head.Head.Orientation[3]};
      float local[3];
      Fast::Vr::Rotate(inverse, d, local);
      const float fromMouth = std::sqrt(local[0] * local[0] + (local[1] + 0.07F) * (local[1] + 0.07F) +
                                        (local[2] + 0.10F) * (local[2] + 0.10F));
      handAtMouth = fromMouth < (state.OcarinaReady ? 0.20F : 0.15F);
    }
  }
  if (handAtMouth) {
    if (!state.OcarinaReady) {
      Fast::Vr::HapticPulse(offHand, 0.35F, 0.06F);   // Ready: pull the trigger
      state.OcarinaReady = true;
      state.OcarinaTriggerArmed = !offTrigger;
    } else if (!offTrigger) {
      state.OcarinaTriggerArmed = true;
    } else if (state.OcarinaTriggerArmed) {
      state.OcarinaTriggerArmed = false;
      gOcarinaUse = gOcarinaOwned;
      Fast::Vr::HapticPulse(offHand, 0.2F);
      static const bool trace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
      if (trace) std::fprintf(stderr, "TRIAEVUM_VR the Ocarina played at the mouth (item 0x%02X)\n", gOcarinaUse);
    }
  } else {
    state.OcarinaReady = false;
    state.OcarinaTriggerArmed = false;
  }
  // The boots gesture: both hands reached down to the feet - each grip at least 0.9 m below where
  // the head was at the recentre (standing or seated), the head bowed 0.2 m below it - a pulse in
  // each hand; both triggers pulled then (after both were let go) put on the next boots (the frame:
  // VrTakeBootsCycle). Up again past 0.75 m it ends.
  bool bootsZone = false;
  {
    Fast::Vr::HandSample left, right;
    Fast::Vr::HeadState head;
    // Not the child, who has only his own boots
    if (firstPerson && !textboxOpen && !VrRiding() && !VrLinkChild() && Fast::Vr::LatestHand(Fast::Vr::kLeftHand, &left) && left.Valid &&
        Fast::Vr::LatestHand(Fast::Vr::kRightHand, &right) && right.Valid && Fast::Vr::LatestHead(&head)) {
      const float centre = Fast::Vr::RecenterPose().Position[1];
      const float reach = state.BootsReady ? 0.75F : 0.9F;
      // Not while a hand is at a rock, a pot or a block to lift or grab (VrGrabNear): reached down to with both hands,
      // the triggers are the lift's or the grab's.
      const bool low = left.Grip.Position[1] < centre - reach && right.Grip.Position[1] < centre - reach &&
                       (state.BootsReady || head.Head.Position[1] < centre - 0.2F);
      bootsZone = low && !VrGrabNear();
      static bool told = false;
      if (low && !bootsZone && !told)
        std::fprintf(stderr, "TRIAEVUM_VR both hands down at something to lift or grab: the triggers stay the hands' (no boots gesture)\n");
      told = low && !bootsZone;
    }
  }
  gBootsZone = bootsZone;
  if (bootsZone) {
    if (!state.BootsReady) {
      Fast::Vr::HapticPulse(Fast::Vr::kLeftHand, 0.4F, 0.08F);
      Fast::Vr::HapticPulse(Fast::Vr::kRightHand, 0.4F, 0.08F);
      state.BootsReady = true;
      state.BootsTriggersArmed = !state.LeftTrigger && !state.RightTrigger;
    } else if (!state.LeftTrigger && !state.RightTrigger) {
      state.BootsTriggersArmed = true;
    } else if (state.LeftTrigger && state.RightTrigger && state.BootsTriggersArmed) {
      state.BootsTriggersArmed = false;
      gBootsCycle = true;
      Fast::Vr::HapticPulse(Fast::Vr::kLeftHand, 0.6F);
      Fast::Vr::HapticPulse(Fast::Vr::kRightHand, 0.6F);
    }
  } else {
    state.BootsReady = false;
    state.BootsTriggersArmed = false;
  }
  // And X, as Majora's Mask VR's Tatl: her View, only while she has something to say - the game's
  // first-person look otherwise, which locks Link in place, is never pressed in first person
  Press(frame, Button::DpadUp,
        naviPrompting && (VrWheelNaviCall() || (firstPerson && xButton)));
  if (firstPerson) {
    // Majora's Mask VR's first-person layout, B and Y swapped: X the fairy, B lock-on (the game's Z-Targeting
    // option Switch makes it a toggle, as there), the off hand's grip the shield. The dominant
    // hand's grip and trigger are the item wheel and the item (and the sword's spin charge, the
    // bow's string); until the wheel, its trigger uses Item II and its grip Item I.
    const bool left = Fast::Vr::CurrentSettings().LeftHanded;
    // The bow and the slingshot in hand: their button held so an arrow stays nocked (the string
    // drawn by hand shoots it: oot3d_vr_combat.cpp), even with the wheel open
    int bowSlot = -1;
    bool bowHold = false;
    Button bowButton = Button::A;
    const bool bow = VrBowButton(&bowSlot, &bowHold) && VrWheelSlotButton(bowSlot, &bowButton);
    // The aimed items (the hookshots, the boomerang) are readied as while Z-targeting, the game's Z
    // pressed for them (VrZPress); their button only once it targets, and only for a moment
    // (VrItemTrigger: a hookshot fires on the trigger's press, the boomerang as it lets go, Link
    // walking meanwhile); taken out by a press with no Z (the game readies nothing then)
    bool itemTakeOut = false;
    const bool walking = std::hypot(controls.LeftStick[0], controls.LeftStick[1]) > 0.25F;
    // An item chosen with the trigger held is used only once it has been let go: Majora's Mask VR
    // clears the pad on a choice and item_trigger.h re-arms on a release
    // The same hand's grip squeezed (the item wheel's, a grip tap's): the hand's squeeze often pulls
    // the trigger with it, which would fire a hookshot just chosen from the wheel. While it is
    // squeezed the trigger uses nothing, and as the squeeze starts and as it ends the trigger counts
    // only once let go (Majora's Mask VR's release-to-arm, item_trigger.h)
    const float gripValue = left ? controls.LeftGrip : controls.RightGrip;
    static bool gripSqueezed = false;
    const bool squeezed = gripValue > 0.4F || (gripSqueezed && gripValue >= 0.25F);
    if (squeezed != gripSqueezed) VrWheelTriggerRearm();
    gripSqueezed = squeezed;
    if (VrWheel().TriggerRearm && (left ? controls.LeftTrigger : controls.RightTrigger) < 0.25F) VrWheelTriggerLetGo();
    // A press begun with the hand over the shoulder is the sword's draw (oot3d_vr_combat.cpp): it uses no item
    // until it is let go, wherever the hand goes meanwhile (a hookshot in hand is not fired by it)
    // Nor while the item wheel's squeeze or pick holds it back (VrWheelHoldsTrigger): a choice only equips
    const bool itemTrigger = (left ? state.LeftTrigger : state.RightTrigger) && !VrWheelHoldsTrigger();
    static bool shoulderPress = false, itemTriggerBefore = false;
    if (!itemTrigger) shoulderPress = false;
    else if (!itemTriggerBefore && VrHandAtShoulder()) shoulderPress = true;
    itemTriggerBefore = itemTrigger;
    // The hammer strikes on a swing by default. The hammer_trigger option in vr.cfg
    // enables trigger strikes for seated play.
    const bool hammerHeld = VrHammerInHand() && !Fast::Vr::CurrentSettings().HammerTrigger;
    const bool triggerUse = VrItemTrigger(VrWheel().Selected,
                                          itemTrigger && !hammerHeld && !shoulderPress && !VrCombatClaimsTrigger() &&
                                              !VrWheel().TriggerRearm && !squeezed,
                                          walking, &itemTakeOut, squeezed);
    if (VrItemHoldsStill()) {   // A hookshot fired: Link stood still for that moment
      frame.Hid.CirclePadX = 0;
      frame.Hid.CirclePadY = 0;
    }
    const bool aimItem = VrAimItemSlot(VrWheel().Selected);
    const bool zPress = VrZPress(VrBowWantsZ(), !bow && aimItem && triggerUse && !itemTakeOut);
    // Z-targeting only with it on in the settings: off, nothing in first person presses the game's Z
    const bool lockOn = Fast::Vr::LockOnEnabled();
    Press(frame, Button::L, lockOn && zPress);
    if (bow) Press(frame, bowButton, bowHold);
    // Bombs, Deku Nuts and Bombchus thrown by hand: their button tapped by oot3d_vr_combat.cpp
    int throwSlot = -1;
    bool throwHold = false;
    Button throwButton = Button::A;
    const bool throwable = VrThrowButton(&throwSlot, &throwHold) && VrWheelSlotButton(throwSlot, &throwButton);
    if (throwable) Press(frame, throwButton, throwHold);
    // An empty bottle: its swing (oot3d_vr_combat.cpp)
    int bottleSlot = -1;
    bool bottleHold = false;
    Button bottleButton = Button::A;
    const bool bottle = VrBottleButton(&bottleSlot, &bottleHold) && VrWheelSlotButton(bottleSlot, &bottleButton);
    if (bottle) Press(frame, bottleButton, bottleHold);
    // B asks for a target for up to 250 ms. Another tap cancels the request
    // or releases the target, in both Switch and Hold. Keep an acquired Hold
    // lock alive while the wheel is open.
    using ZClock = std::chrono::steady_clock;
    static bool zOn = false;
    static ZClock::time_point zAttemptUntil{}, zLostFrom{}, zPolled{};
    static const bool zTrace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
    const auto nowZ = ZClock::now();
    const bool zLocked = VrTargetLocked();
    // Not come this way for a while - a pause, the Ocarina, a cutscene: nothing is carried over but
    // a lock the game still holds
    if (nowZ - zPolled > std::chrono::milliseconds(200)) {
      zAttemptUntil = zLostFrom = {};
      zOn = zOn && zLocked;
    }
    zPolled = nowZ;
    // Tests: TRIAEVUM_VR_TEST_LOCK=<seconds>: that long after the program started, B is tapped for Link whenever nothing is
    // locked, no ask is pending and the game's fairy is at something (one lock taken as soon as there is one)
    static const float testLockFrom = [] {
      const char *value = std::getenv("TRIAEVUM_VR_TEST_LOCK");
      return value != nullptr ? std::strtof(value, nullptr) : -1.0F;
    }();
    static const ZClock::time_point testStart = gProcessStart;
    const bool testTap = testLockFrom >= 0.0F && std::chrono::duration<float>(nowZ - testStart).count() >= testLockFrom &&
                         !zOn && !zLocked && zAttemptUntil == ZClock::time_point{} && VrTargetAvailable();
    // Use the physical press edge captured before the wheel masks buttons.
    // Unmasking a held B must never count as a fresh press.
    const bool lockTap = (!gWheelContextBlocked && (pressed & Fast::Vr::kControllerB) != 0U) || testTap;
    if (!lockOn) {
      if (zOn) VrReleaseTarget();
      zOn = false;
      zAttemptUntil = {};
    } else if (lockTap) {
      if (zOn || zLocked) {
        zOn = false;
        zAttemptUntil = {};
        VrReleaseTarget();
        if (zTrace) std::fprintf(stderr, "TRIAEVUM_VR Z: B - the lock off\n");
      } else if (nowZ < zAttemptUntil) {
        zAttemptUntil = {};
        if (zTrace) std::fprintf(stderr, "TRIAEVUM_VR Z: B - cancelled pending lock\n");
      } else {
        // The game is asked either way: a quarter second's press, and on only if the game then holds an
        // actor
        zAttemptUntil = nowZ + std::chrono::milliseconds(250);
        if (zTrace)
          std::fprintf(stderr, "TRIAEVUM_VR Z: B - asking the game for a lock (its fairy %s)\n",
                       VrTargetAvailable() ? "is at something" : "is at nothing");
      }
    }
    bool zAttempt = nowZ < zAttemptUntil;
    if (zAttempt && zLocked) {
      zOn = true;
      zAttempt = false;
      zAttemptUntil = zLostFrom = {};
      Fast::Vr::HapticPulse(Fast::Vr::kRightHand, 0.18F, 0.035F);
      if (zTrace) std::fprintf(stderr, "TRIAEVUM_VR Z: locked on\n");
    } else if (!zAttempt && zAttemptUntil != ZClock::time_point{}) {
      zAttemptUntil = {};
      if (zTrace) std::fprintf(stderr, "TRIAEVUM_VR Z: the game took no lock - not on\n");
    }
    if (zOn) {
      if (zLocked) {
        zLostFrom = {};
      } else {
        if (zLostFrom == ZClock::time_point{}) zLostFrom = nowZ;
        if (nowZ - zLostFrom > std::chrono::milliseconds(150)) {
          zOn = false;
          if (zTrace) std::fprintf(stderr, "TRIAEVUM_VR Z: the game's lock ended - off\n");
        }
      }
    }
    // A lock nobody asked for (after the hookshot, say, which would then fire at once): with the
    // game's Z-Targeting option Switch it stays until another press. Half a second of the game holding
    // an actor unasked - not by the player (B, with lock_on), nor by an aimed item - and it is let go.
    // Its targeting bits alone, with no actor held: one press of its Z, then at most one a second.
    bool strayOff = false;
    {
      static auto strayFrom = ZClock::time_point{};
      static auto nextStray = ZClock::time_point{};
      const bool asked = (lockOn && (zOn || zAttempt)) || zPress || VrZOurs() || VrBowWantsZ();
      if ((zLocked || VrTargeting()) && !asked && !VrZOptionHold()) {
        if (strayFrom == ZClock::time_point{}) strayFrom = nowZ;
        if (nowZ - strayFrom > std::chrono::milliseconds(500) && nowZ >= nextStray) {
          if (zLocked) {
            VrReleaseTarget();
            strayFrom = {};
            nextStray = nowZ + std::chrono::seconds(1);
            std::fprintf(stderr, "TRIAEVUM_VR Z: the game locked on unasked - let go\n");
          } else {
            strayOff = true;
            if (nowZ - strayFrom > std::chrono::milliseconds(600)) {   // Pressed 0.1 s, then wait
              strayFrom = {};
              nextStray = nowZ + std::chrono::seconds(1);
              std::fprintf(stderr, "TRIAEVUM_VR Z: the game targeted unasked - switched off again\n");
            }
          }
        }
      } else {
        strayFrom = {};
      }
    }
    Press(frame, Button::L, (lockOn && (zAttempt || (zOn && VrZOptionHold()))) || strayOff);
    // While the dominant grip is held (the item wheel) no button is pressed, as in Majora's Mask VR
    if (left ? state.LeftGrip : state.RightGrip) return true;
    // The off hand's grip holds the shield in the hand: oot3d_vr_combat.cpp, no guard stance
    // The dominant trigger uses the item the wheel put in hand (its item button)
    Button item = Button::A;
    if (!bow && !throwable && !bottle && !VrHandAtShoulder() && !climbGrab && !VrMaskSelected() && !bootsZone &&
        VrWheelSlotButton(VrWheel().Selected, &item)) {
      const bool use = triggerUse && (itemTakeOut || !aimItem || VrTargeting());
      Press(frame, item, use);
      static const bool trace = std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr;
      static bool traced = false;
      if (trace && use != traced) {
        traced = use;
        std::fprintf(stderr, "TRIAEVUM_VR item button %d %s by the trigger\n", static_cast<int>(item),
                     use ? "pressed" : "released");
      }
    }
    return true;
  }
  // The first-person view between its moments of first person - a cutscene, the third of a second
  // before first person comes back: no Z, shield or item buttons. Its left grip is the shield's, and
  // would press the game's Z there: with Switch, Z would stay on.
  if (Fast::Vr::CurrentSettings().View == Fast::Vr::ViewMode::FirstPerson) return true;
  Press(frame, Button::L, yButton || state.LeftGrip);    // MM VR's Z: Z-target
  Press(frame, Button::R, state.LeftTrigger);   // MM VR's R: the shield
  Press(frame, Button::Zl, state.RightTrigger);          // the item in hand (Item II)
  Press(frame, Button::Zr, state.RightGrip);             // Item I, until the item wheel
  return true;
}

bool VrHandAtWrist() { return gAtWrist; }

bool VrWheelContextBlocked() { return gWheelContextBlocked; }

void SetVrOcarinaOwned(uint8_t item) { gOcarinaOwned = item; }
void SetVrOcarinaNotes(uint8_t notes) { gOcarinaNotes = notes; }

bool VrTakeBootsCycle() {
  // Tests: TRIAEVUM_VR_TEST_BOOTS="t,t,...": a boots change at each of those fake-clock seconds
  if (static const char *const test = std::getenv("TRIAEVUM_VR_TEST_BOOTS"); test != nullptr) {
    static size_t done = 0U;
    Fast::Vr::HandSample clock;
    size_t index = 0U;
    for (const char *at = test; *at != '\0'; ++index) {
      const double when = std::strtod(at, nullptr);
      if (index == done && Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) && clock.Time >= when) {
        ++done;
        return true;
      }
      at = std::strchr(at, ',');
      if (at == nullptr) break;
      ++at;
    }
  }
  const bool cycle = gBootsCycle;
  gBootsCycle = false;
  return cycle;
}

bool VrBootsGestureActive() { return gBootsZone; }

bool VrTakeOcarinaUse(uint8_t *item) {
  if (gOcarinaUse == 0xFFU) return false;
  *item = gOcarinaUse;
  gOcarinaUse = 0xFFU;
  return true;
}

} // namespace Oot3dA32Window
