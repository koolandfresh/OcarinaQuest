#pragma once

// VR mode's Touch controllers (fast/vr/vr_head.h, synced by the headset thread) in the Majora's
// Mask VR layout (its third-person controls), on OoT3D's 3DS controls as TriAevum's TopScreen
// profile has them:
//
//   left stick         Circle Pad              right stick        C-Stick (the camera)
//   A                  A                       B                  B
//   X                  D-pad Up (View, Navi)   Y                  L (Z-target; pause pages)
//   menu (left)        START                   left trigger       R (shield)
//   left grip          L (Z-target)            right trigger      ZL (Item II, the item in hand)
//   right grip         ZR (Item I), until the item wheel takes the grip
//   left stick click   recentre the view       right stick click  nothing
//   both stick clicks  nothing (the Menu button opens the pause panel)
//
// A stick click alone acts when it is released, so pressing both is never also one of them.
// While the ocarina is played the face buttons and the left hand play its five notes on OoT3D's
// note buttons: A, X, Y, the left grip (L) and the left trigger (R); B puts it away. With the menu
// open either stick moves, A confirms, B goes back and the triggers change tabs. With the
// settings window open the sticks move between its controls, A activates (presses, ticks, holds
// a slider for the sticks to move), B backs out (ImGui's keyboard navigation).

#include <cstdint>

#include "oot3d_in_game_menu.h"
#include "oot3d_native_a32_input.h"

namespace Oot3dA32Window {

struct VrControlState {
  uint32_t PreviousButtons = 0;
  bool LeftTrigger = false, RightTrigger = false, LeftGrip = false, RightGrip = false;
  bool Reported = false;
  // Both stick clicks: the chord was pressed (its clicks are not single clicks)
  bool ChordUsed = false;
  bool SlowMotionPressed = false;
  // The settings window's navigation keys held (ImGui key events sent on changes).
  bool NavOwned = false, NavUp = false, NavDown = false, NavLeft = false, NavRight = false;
  bool NavActivate = false, NavCancel = false;
  bool NaviPulsed = false;   // the off hand at the head with Navi waiting was felt
  // The Ocarina at the mouth: the off hand there with an Ocarina owned (felt as a pulse), and its
  // trigger let go since (a pull then plays it)
  bool OcarinaReady = false, OcarinaTriggerArmed = false;
  // The boots: both hands down at the feet (felt as a pulse in each) and both triggers let go since
  // Both pulled then put on the next boots
  bool BootsReady = false, BootsTriggersArmed = false;
  // The pause menu's Items page: Majora's Mask VR's item assignment with the right stick (armed in
  // the middle, open once pushed to a slot, put when let back), then the slot's button held
  bool AssignArmed = false, AssignOpen = false;
  int AssignHover = -1, AssignSlot = -1, AssignFrames = 0;
  // First person: the right stick's snap turn is armed (the stick came back to the middle)
  bool TurnArmed = true;
  // The wrist screen pointed at by the right controller (its ray or its tip): at it (come with
  // the trigger let go), touching (the trigger pulled, or the tip on it), and a touch the wrist
  // took (expanding or collapsing it, not the game's)
  bool WristNear = false, WristTouching = false, WristSwallow = false;
  // The pause screens (the 3DS touch screen, on the top screen in this port, shown on the HUD
  // panel): the right controller's ray at the panel and the trigger pulled (a touch, mapped by the
  // caller to the game's as the flat game maps the mouse): the point in panel pixels from the
  // corner of the picture the top screen is drawn in (PictureWidth x PictureHeight pixels; the
  // 400 x 240 canvas is fitted inside it as in the window)
  bool PanelPointing = false, PanelTouching = false;
  float PanelX = 0.0F, PanelY = 0.0F, PictureWidth = 1.0F, PictureHeight = 1.0F;
  float PanelAimU = 0.5F, PanelAimV = 0.5F;   // where the point rests on the panel (0..1), held against tremor
  // The in-game menu on the HUD panel, pointed at with the right controller (MenuPointerX,
  // MenuPointerY: panel pixels where its ray lands); the trigger (or A) clicks: pressed now, and
  // held since before it reached the menu (not a click until let go)
  bool MenuWasOpen = false, MenuPointerMode = false, MenuPointerPressed = false, MenuTriggerHeld = false;
  int MenuHoverHand = 1;     // Actual pointing hand, including aim fallback
  int MenuPointerHand = 1;   // The hand that points at the menu: Fast::Vr::kRightHand first
  float MenuPointerX = 0.0F, MenuPointerY = 0.0F;
  double MenuPointerTime = 0.0;
  // The right stick's scrolling: the direction held (1 up, -1 down, 0 none) and when it next steps
  int MenuScrollDirection = 0;
  double MenuScrollNext = 0.0;
};

// Adds the controllers to the frame's input and the menu's, or with the settings window open
// to ImGui's. False: no controllers this frame.
bool ApplyVrControllers(Oot3dNativeGame::NativeA32InputFrame &frame,
                        Oot3dNativeGame::InGameMenuHostInput &menu, bool menuOpen, bool ocarina,
                        bool settingsOpen, bool textboxOpen, bool naviPrompting, int pausePage,
                        VrControlState &state);
// The right hand at the wrist screen (its touches): its trigger does nothing else meanwhile
bool VrHandAtWrist();
// The item wheel would not be used now (Majora's Mask VR's gates): a pause page, a text box, the
// Ocarina or a menu is up (ApplyVrControllers' latest)
bool VrWheelContextBlocked();
// The Ocarina Link owns (0x07 Fairy, 0x08 of Time, 0 none), for ApplyVrControllers' mouth gesture:
// the off hand raised to your mouth (a pulse says it is ready) and its trigger pulled has him play
// it - taken by the frame as the game's own use of the item (Player_UseItem)
void SetVrOcarinaOwned(uint8_t item);
// The notes Link can play on it: bit 0 the A note, then up, down, left and right of the C notes. All, unless a
// randomized game has them as items.
void SetVrOcarinaNotes(uint8_t notes);
bool VrTakeOcarinaUse(uint8_t *item);
// The boots gesture: both hands reached down to the feet (a pulse in each when
// there) and both triggers pulled puts on the next boots Link owns - normal, Iron, Hover, normal
// (the frame does it: VrTakeBootsCycle, then the game's own use of the boots item). While both
// hands are down there the triggers do nothing else (VrBootsGestureActive).
bool VrTakeBootsCycle();
bool VrBootsGestureActive();
// The pause menu's page open (its pages' own states), for ApplyVrControllers: -1 none, 0 Gear,
// 1 Items, 2 the map, 3 Quest Status
inline constexpr int kVrPauseItems = 1;

} // namespace Oot3dA32Window
