#include "oot3d_vr_wrist_grid.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <string>

#include "fast/vr/vr_head.h"
#include "oot3d_ui/ui_pause_atlas_regions.h"

namespace Oot3dA32Window {
namespace {

// The save (SaveContext 0x00587958; oot3d_ui/guest_ui_layout.h)
constexpr uint32_t kSave = 0x00587958U;
constexpr uint32_t kLinkAge = kSave + 0x04U;                 // 0 adult, 1 child
constexpr uint32_t kButtonItems = kSave + 0x80U;             // B, Y, X, I, II
constexpr uint32_t kButtonSlots = kSave + 0x85U;             // Y, X, I, II: their inventory slots
constexpr uint32_t kInventoryItems = kSave + 0x8CU;          // 26
constexpr uint32_t kInventoryAmmo = kSave + 0x8CU + 0x1AU;   // 16, by inventory slot
constexpr uint32_t kChildMenu = kSave + 0x138AU, kAdultMenu = kSave + 0x13A2U;   // 24 inventory slots
constexpr uint8_t kInventorySlots = 26, kAmmoSlots = 16, kNone = 0xFF;
// The save's 6 x 4 layout (one per age): its last column is the four item buttons' cells, top to
// bottom I, X, Y, II (as the Items page and the bottom screen have them); an item goes on a button
// by changing places with what is in its cell, as on the Items page
constexpr int kCells = 24, kColumns = 6, kSlots = 4;
constexpr int kSlotButtons[kSlots] = {3, 2, 1, 4};   // their save button indices

// The layout (canvas units, 320 x 240): the five item columns, the button column beside them
constexpr float kCell = 44.0F, kGap = 4.0F, kGridX = 6.0F, kGridY = 6.0F, kSlotX = 260.0F;
constexpr float kBackX = 6.0F, kBackY = 200.0F, kBackWidth = 96.0F, kBackHeight = 36.0F;

bool IsSlotCell(int cell) { return cell % kColumns == kColumns - 1; }

struct SaveItems {
  bool Valid = false, Child = false;
  uint8_t Slot[kCells] = {}, Item[kCells] = {};
  int Ammo[kCells] = {};                 // -1: none shown
  uint8_t Buttons[5] = {};
};

struct GridState {
  bool Open = false;
  SaveItems Save;
  int Selected = -1;                     // the picked cell
  bool Contact = false, Ignore = false;  // Ignore: the touch that opened the grid, until let go
  bool Dragging = false, Moved = false;
  float TouchX = 0.0F, TouchY = 0.0F, PressX = 0.0F, PressY = 0.0F;
  int HoverSlot = -1;
  int PendingFrom = -1, PendingTo = -1;
  int Flash = -1, FlashFrames = 0;       // the slot just given an item
};
GridState gGrid;

bool Trace() {
  static const bool trace =
      std::getenv("TRIAEVUM_VR_WRIST_TRACE") != nullptr || std::getenv("TRIAEVUM_VR_TEST_WRIST") != nullptr;
  return trace;
}

// OoT's item ages (gItemAgeReqs): what the other age cannot use is shown dimmed and not picked
bool UsableAtAge(uint8_t item, bool child) {
  switch (item) {
  case 0x00: case 0x06: case 0x0E: return child;    // Deku Stick, Fairy Slingshot, Boomerang
  case 0x03: case 0x04: case 0x0A: case 0x0B: case 0x0C: case 0x11: case 0x12:
    return !child;                                    // the bow and arrows, the hookshots, the hammer
  default: break;
  }
  if (item >= 0x21 && item <= 0x2C) return child;    // the child trade items and masks
  if (item >= 0x2D && item <= 0x3A) return !child;   // the adult trade items, the bow's arrows
  if (item == 0x45 || item == 0x46) return !child;   // the Iron and Hover Boots
  return true;
}

// The items whose count shows (by their inventory slot's ammo)
bool ShowsAmmo(uint8_t item) {
  switch (item) {
  case 0x00: case 0x01: case 0x02: case 0x03: case 0x06: case 0x09: case 0x10: case 0x38: case 0x39: case 0x3A:
    return true;
  default: return false;
  }
}

void CellRect(int cell, float *x, float *y) {
  const int column = cell % kColumns;
  *x = IsSlotCell(cell) ? kSlotX : kGridX + static_cast<float>(column) * (kCell + kGap);
  *y = kGridY + static_cast<float>(cell / kColumns) * (kCell + kGap);
}

// The cell (item or button) under a point (the gaps shared by their neighbours)
int HitCell(float x, float y) {
  for (int cell = 0; cell < kCells; ++cell) {
    float cx, cy;
    CellRect(cell, &cx, &cy);
    const float margin = IsSlotCell(cell) ? 6.0F : kGap * 0.5F;
    if (x >= cx - margin && x < cx + kCell + margin && y >= cy - kGap * 0.5F && y < cy + kCell + kGap * 0.5F)
      return cell;
  }
  return -1;
}

bool HitBack(float x, float y) {
  return x >= kBackX && x < kBackX + kBackWidth && y >= kBackY && y < kBackY + kBackHeight;
}

bool Pickable(int cell) {
  const auto &s = gGrid.Save;
  return s.Valid && cell >= 0 && cell < kCells && s.Item[cell] != kNone && UsableAtAge(s.Item[cell], s.Child);
}

// The Items page's rule: a button cell takes only what this age can use
bool CanSwap(int from, int to) {
  const auto &s = gGrid.Save;
  if (!s.Valid || from < 0 || to < 0 || from >= kCells || to >= kCells || from == to || !Pickable(from)) return false;
  return !IsSlotCell(from) || s.Item[to] == kNone || UsableAtAge(s.Item[to], s.Child);
}

void ReadSave(oot3d::recomp::a32::MemoryBus &memory) {
  SaveItems s;
  uint8_t age = 0;
  if (!memory.Read8(kLinkAge, &age)) {
    gGrid.Save.Valid = false;
    return;
  }
  s.Child = age != 0;
  for (uint32_t button = 0; button < 5U; ++button)
    if (!memory.Read8(kButtonItems + button, &s.Buttons[button])) return;
  const uint32_t menu = s.Child ? kChildMenu : kAdultMenu;
  for (int cell = 0; cell < kCells; ++cell) {
    uint8_t slot = kNone, item = kNone;
    if (!memory.Read8(menu + static_cast<uint32_t>(cell), &slot)) return;
    if (slot < kInventorySlots && !memory.Read8(kInventoryItems + slot, &item)) return;
    s.Slot[cell] = slot < kInventorySlots ? slot : kNone;
    s.Item[cell] = slot < kInventorySlots ? item : kNone;
    s.Ammo[cell] = -1;
    uint8_t ammo = 0;
    if (s.Item[cell] != kNone && ShowsAmmo(s.Item[cell]) && slot < kAmmoSlots &&
        memory.Read8(kInventoryAmmo + slot, &ammo))
      s.Ammo[cell] = static_cast<int8_t>(ammo);
  }
  s.Valid = true;
  gGrid.Save = s;
}

// The Items page's move: two cells of this age's layout change places (Inventory.items is not
// touched), by the game's own PauseInventory_SwapSlots (0x0033C1B8), which then runs
// PauseInventory_SyncAndRefresh: the buttons, the equipment and the item icons (the bottom
// screen's too). The four buttons are then checked against the layout's button column.
constexpr uint32_t kPauseInventorySwapSlots = 0x0033C1B8U, kReturnAddress = 0x60000000U;

void Swap(Oot3dNativeGame::NativeA32Process &process, int from, int to, bool feedback = true) {
  const auto &s = gGrid.Save;
  if (!CanSwap(from, to)) return;
  auto &memory = process.Memory();
  const uint32_t menu = s.Child ? kChildMenu : kAdultMenu;
  uint8_t before[kCells] = {};
  for (int cell = 0; cell < kCells; ++cell)
    if (!memory.Read8(menu + static_cast<uint32_t>(cell), &before[cell])) return;
  auto state = process.PrimaryThreadState();
  const uint32_t sp = (state.r[13] - 0x100U) & ~7U;
  state.r[13] = sp;
  state.r[0] = static_cast<uint32_t>(from), state.r[1] = static_cast<uint32_t>(to);
  std::string error;
  const bool native = process.InvokeFunctionWithState(kPauseInventorySwapSlots, state, kReturnAddress, &error);
  uint8_t layout[kCells] = {};
  bool written = true;
  for (int cell = 0; cell < kCells; ++cell) written = memory.Read8(menu + static_cast<uint32_t>(cell), &layout[cell]) && written;
  if (written && (layout[from] != before[to] || layout[to] != before[from])) {   // The game's did not run
    std::copy(std::begin(before), std::end(before), std::begin(layout));
    std::swap(layout[from], layout[to]);
    written = memory.Write8(menu + static_cast<uint32_t>(from), layout[from]) &&
              memory.Write8(menu + static_cast<uint32_t>(to), layout[to]);
  }
  int fixed = 0;
  for (int slot = 0; slot < kSlots && written; ++slot) {
    const uint8_t inventorySlot = layout[slot * kColumns + kColumns - 1];
    uint8_t item = kNone, haveItem = kNone, haveSlot = kNone;
    if (inventorySlot < kInventorySlots && !memory.Read8(kInventoryItems + inventorySlot, &item)) item = kNone;
    const uint32_t button = static_cast<uint32_t>(kSlotButtons[slot]);
    const uint8_t wantSlot = item == kNone ? kNone : inventorySlot;
    if (!memory.Read8(kButtonItems + button, &haveItem) || !memory.Read8(kButtonSlots + button - 1U, &haveSlot)) {
      written = false;
      break;
    }
    if (haveItem == item && haveSlot == wantSlot) continue;
    ++fixed;
    written = memory.Write8(kButtonItems + button, item) && memory.Write8(kButtonSlots + button - 1U, wantSlot);
  }
  if (Trace())
    std::fprintf(stderr, "TRIAEVUM_VR wrist grid: cells %d and %d change places (item %02X to %s): %s, %d button(s) set here%s\n",
                 from, to, s.Item[from], IsSlotCell(to) ? "a button" : "the grid",
                 native ? "the game's swap" : ("not the game's swap: " + error).c_str(), fixed,
                 written ? "" : " (not written)");
  if (written && feedback) {
    Fast::Vr::HapticPulse(Fast::Vr::kRightHand, 0.3F);
    gGrid.Flash = to;
    gGrid.FlashFrames = 20;
  }
}

oot3d::ui::UiPrimitive Square(float x, float y, float width, float height, oot3d::ui::UiColor color,
                              uint32_t layer) {
  oot3d::ui::UiPrimitive primitive;
  primitive.subsystem = oot3d::ui::UiSubsystem::GameplayHud;
  primitive.destination = {x, y, width, height};
  primitive.uv = {0.0F, 0.0F, 1.0F, 1.0F};
  primitive.color = color;
  primitive.layer = layer;
  return primitive;
}

bool Icon(const std::optional<oot3d::ui::UiTextureIdentity> &icons, uint8_t item, float x, float y, float side,
          float alpha, uint32_t layer, std::vector<oot3d::ui::UiPrimitive> *out) {
  if (!icons.has_value() || item == kNone) return false;
  const auto *region = oot3d::ui::Oot3dItemIconAtlasRegion(static_cast<oot3d::ui::ItemId>(item));
  if (region == nullptr || !region->IsDrawable()) return false;
  auto primitive = Square(x, y, side, side, {1.0F, 1.0F, 1.0F, alpha}, layer);
  primitive.role = oot3d::ui::UiPrimitiveRole::AssignedItem;
  primitive.texture = *icons;
  constexpr float kWidth = oot3d::ui::kOot3dItemIconAtlasWidth, kHeight = oot3d::ui::kOot3dItemIconAtlasHeight;
  primitive.uv = {region->rect.x / kWidth, region->rect.y / kHeight, region->rect.width / kWidth,
                  region->rect.height / kHeight};
  out->push_back(std::move(primitive));
  return true;
}

void Digits(const std::optional<oot3d::ui::UiTextureIdentity> &glyphs, int value, float right, float y,
            uint32_t layer, std::vector<oot3d::ui::UiPrimitive> *out) {
  if (!glyphs.has_value() || value < 0) return;
  const auto &regions = oot3d::ui::Oot3dNumberGlyphAtlasRegions();
  const auto glyph = [&](int digit) -> const oot3d::ui::UiNumberGlyphAtlasRegionDescriptor * {
    for (const auto &region : regions)
      if (region.counter_style == 0U && region.selection_variant == 0U && region.digit == digit && region.IsDrawable())
        return &region;
    return nullptr;
  };
  constexpr float kWidth = oot3d::ui::kOot3dNumberGlyphAtlasWidth, kHeight = oot3d::ui::kOot3dNumberGlyphAtlasHeight;
  constexpr float kDigitWidth = 7.0F, kDigitHeight = 9.0F;
  const int digits[2] = {value / 10 % 10, value % 10};
  const int first = value >= 10 ? 0 : 1;
  float x = right - kDigitWidth * static_cast<float>(2 - first);
  for (int index = first; index < 2; ++index, x += kDigitWidth) {
    const auto *region = glyph(digits[index]);
    if (region == nullptr) continue;
    auto primitive = Square(x, y, kDigitWidth, kDigitHeight, {1.0F, 1.0F, 1.0F, 1.0F}, layer);
    primitive.role = oot3d::ui::UiPrimitiveRole::CounterDigit;
    primitive.texture = *glyphs;
    primitive.uv = {region->rect.x / kWidth, region->rect.y / kHeight, region->rect.width / kWidth,
                    region->rect.height / kHeight};
    out->push_back(std::move(primitive));
  }
}

} // namespace

bool VrWristGridOpen() { return gGrid.Open; }

void SetVrWristGridOpen(bool open) {
  auto &g = gGrid;
  if (g.Open == open) return;
  g.Open = open;
  g.Selected = -1;
  g.Dragging = false;
  g.HoverSlot = -1;
  // A touch going on when it opens - the ITEMS tab's - is not one of its own
  g.Ignore = open;
  if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR wrist grid %s\n", open ? "opened (the game runs on)" : "closed");
}

void VrWristGridTouch(bool contact, float x, float y) {
  auto &g = gGrid;
  if (!g.Open) {
    g.Contact = false;
    return;
  }
  if (g.Ignore) {
    if (!contact) g.Ignore = false;
    g.Contact = contact;
    return;
  }
  if (contact && !g.Contact) {   // a touch
    g.PressX = x, g.PressY = y;
    g.TouchX = x, g.TouchY = y;
    g.Moved = false;
    const int cell = HitCell(x, y);
    if (HitBack(x, y)) {
      SetVrWristGridOpen(false);
      g.Contact = contact;
      return;
    }
    if (g.Selected >= 0 && cell >= 0 && cell != g.Selected) {   // a picked item, then where it goes
      if (CanSwap(g.Selected, cell)) g.PendingFrom = g.Selected, g.PendingTo = cell;
      g.Selected = -1;
    } else if (Pickable(cell)) {
      g.Selected = cell;
      g.Dragging = true;
    } else {
      g.Selected = -1;
    }
    if (Trace())
      std::fprintf(stderr, "TRIAEVUM_VR wrist grid touch (%.0f, %.0f): cell %d, picked %d\n", x, y, cell, g.Selected);
  }
  if (contact) {
    g.TouchX = x, g.TouchY = y;
    if (std::hypot(x - g.PressX, y - g.PressY) > 8.0F) g.Moved = true;
    g.HoverSlot = g.Dragging && g.Moved ? HitCell(x, y) : -1;
  } else if (g.Contact) {        // let go: a drag onto a slot puts it there
    if (g.Dragging && g.Moved && g.Selected >= 0) {
      const int cell = HitCell(g.TouchX, g.TouchY);
      if (cell >= 0 && cell != g.Selected) {
        if (CanSwap(g.Selected, cell)) g.PendingFrom = g.Selected, g.PendingTo = cell;
        g.Selected = -1;
      }
    }
    g.Dragging = false;
    g.HoverSlot = -1;
  }
  g.Contact = contact;
}

void UpdateVrWristGrid(oot3d::recomp::a32::MemoryBus &memory) {
  auto &g = gGrid;
  if (!g.Open) {
    g.PendingFrom = g.PendingTo = -1;
    return;
  }
  ReadSave(memory);
  if (g.FlashFrames > 0 && --g.FlashFrames == 0) g.Flash = -1;
}

void ApplyVrWristGridMove(Oot3dNativeGame::NativeA32Process &process) {
  auto &g = gGrid;
  if (g.Open && g.PendingFrom >= 0 && g.PendingTo >= 0) {
    Swap(process, g.PendingFrom, g.PendingTo);
    ReadSave(process.Memory());
  }
  g.PendingFrom = g.PendingTo = -1;
}

bool VrPutInventorySlotOnButton(Oot3dNativeGame::NativeA32Process &process, uint8_t inventorySlot, int saveButton) {
  int row = -1;
  for (int index = 0; index < kSlots; ++index)
    if (kSlotButtons[index] == saveButton) row = index;
  if (row < 0) return false;
  ReadSave(process.Memory());
  const auto &s = gGrid.Save;
  if (!s.Valid) return false;
  const int to = row * kColumns + kColumns - 1;
  int from = -1;
  for (int cell = 0; cell < kCells && from < 0; ++cell)
    if (s.Slot[cell] == inventorySlot) from = cell;
  if (from == to) return true;   // Already on that button
  if (from < 0 || !CanSwap(from, to)) {
    if (Trace())
      std::fprintf(stderr, "TRIAEVUM_VR wrist grid: inventory slot %u not put on button %d (%s)\n", inventorySlot,
                   saveButton, from < 0 ? "not in this age's layout" : "not this age's");
    return false;
  }
  Swap(process, from, to, false);
  ReadSave(process.Memory());
  return true;
}

std::vector<oot3d::ui::UiPrimitive> BuildVrWristGridPresentation(
    const std::optional<oot3d::ui::UiTextureIdentity> &icons,
    const std::optional<oot3d::ui::UiTextureIdentity> &digits) {
  std::vector<oot3d::ui::UiPrimitive> out;
  const auto &g = gGrid;
  const auto &s = g.Save;
  out.push_back(Square(0.0F, 0.0F, kVrWristGridWidth, kVrWristGridHeight, {0.07F, 0.09F, 0.12F, 1.0F}, 0U));
  // The items in the game's own order for this age, the button cells (I, X, Y, II) beside them
  for (int cell = 0; cell < kCells; ++cell) {
    float x, y;
    CellRect(cell, &x, &y);
    const bool slot = IsSlotCell(cell);
    const bool picked = cell == g.Selected;
    const oot3d::ui::UiColor colour = picked                    ? oot3d::ui::UiColor{0.85F, 0.68F, 0.15F, 1.0F}
                                      : cell == g.Flash         ? oot3d::ui::UiColor{0.30F, 0.75F, 0.35F, 1.0F}
                                      : cell == g.HoverSlot     ? oot3d::ui::UiColor{0.30F, 0.55F, 0.95F, 1.0F}
                                      : slot && g.Selected >= 0 ? oot3d::ui::UiColor{0.34F, 0.38F, 0.48F, 1.0F}
                                      : slot                    ? oot3d::ui::UiColor{0.26F, 0.29F, 0.35F, 1.0F}
                                                                : oot3d::ui::UiColor{0.16F, 0.20F, 0.26F, 1.0F};
    out.push_back(Square(x, y, kCell, kCell, colour, 1U));
    if (!s.Valid || s.Item[cell] == kNone) continue;
    const bool usable = UsableAtAge(s.Item[cell], s.Child);
    const bool lifted = picked && g.Dragging && g.Moved;
    (void)Icon(icons, s.Item[cell], x + 3.0F, y + 3.0F, kCell - 6.0F, !usable ? 0.3F : lifted ? 0.45F : 1.0F, 2U, &out);
    Digits(digits, s.Ammo[cell], x + kCell - 2.0F, y + kCell - 11.0F, 3U, &out);
  }
  // Back (to the bottom screen): a bar with an arrow pointing left
  out.push_back(Square(kBackX, kBackY, kBackWidth, kBackHeight, {0.30F, 0.32F, 0.36F, 1.0F}, 1U));
  {
    auto arrow = Square(kBackX + 34.0F, kBackY + 6.0F, 28.0F, 24.0F, {0.95F, 0.95F, 0.95F, 1.0F}, 2U);
    arrow.corners = std::array<oot3d::ui::UiVertex, 4>{{{kBackX + 34.0F, kBackY + 18.0F, 0.0F, 0.0F},
                                                         {kBackX + 62.0F, kBackY + 6.0F, 0.0F, 0.0F},
                                                         {kBackX + 62.0F, kBackY + 30.0F, 0.0F, 0.0F},
                                                         {kBackX + 62.0F, kBackY + 30.0F, 0.0F, 0.0F}}};
    out.push_back(std::move(arrow));
  }
  // The item being dragged, under the fingertip
  if (g.Dragging && g.Moved && g.Selected >= 0 && s.Valid)
    (void)Icon(icons, s.Item[g.Selected], g.TouchX - 19.0F, g.TouchY - 19.0F, 38.0F, 1.0F, 4U, &out);
  return out;
}

namespace {
// The wrist panel's canvas (240 x 240): the Ocarina button's square
constexpr float kOcarinaX = 138.0F, kOcarinaY = 78.0F, kOcarinaSide = 92.0F;
uint8_t gWristOcarina = 0U;       // the Ocarina owned (0x07 Fairy, 0x08 of Time; 0: none)
bool gWristContact = false;
bool gWristOcarinaPressed = false;  // Drawn lit while touched
uint8_t gWristUseItem = 0xFFU;

// A HUD primitive moved from its top-screen place (400 x 240) onto the wrist canvas
oot3d::ui::UiPrimitive Moved(oot3d::ui::UiPrimitive primitive, float fromX, float fromY, float scale, float toX,
                             float toY) {
  auto &d = primitive.destination;
  d = {(d.x - fromX) * scale + toX, (d.y - fromY) * scale + toY, d.width * scale, d.height * scale};
  if (primitive.corners.has_value())
    for (auto &corner : *primitive.corners) {
      corner.x = (corner.x - fromX) * scale + toX;
      corner.y = (corner.y - fromY) * scale + toY;
    }
  return primitive;
}
} // namespace

std::vector<oot3d::ui::UiPrimitive> BuildVrWristHudPresentation(const std::vector<oot3d::ui::UiPrimitive> &hud,
                                                                 const std::optional<oot3d::ui::UiTextureIdentity> &icons,
                                                                 uint8_t ocarina, const VrWristHudPlacement &placement) {
  using oot3d::ui::UiPrimitiveRole;
  // The wrist shows the hearts and the magic only, nothing around them, and takes no touches (the
  // right hand drawing the bow over it would press its buttons): no Ocarina button, A or keys
  (void)icons;
  (void)ocarina;
  gWristOcarina = 0U;
  std::vector<oot3d::ui::UiPrimitive> out;
  // The HUD's own pieces by what they are and where the top screen has them, for its scale (the
  // sizes below were measured at the desktop's 0.7; `k` is the HUD's size against that): the
  // hearts and the magic (top left), the A (its ring, letter and action, beside B at the top
  // right), the small keys (their icon and the digits on its row)
  const float scale = placement.HudScale > 0.0F ? placement.HudScale : 1.0F;
  const float k = scale / 0.7F;
  float keyX = 0.0F, keyY = 0.0F;
  bool key = false;
  for (const auto &primitive : hud)
    if (primitive.role == UiPrimitiveRole::SmallKeyIcon && primitive.visible) {
      keyX = primitive.destination.x, keyY = primitive.destination.y, key = true;
      break;
    }
  // The hearts: their native corner (4.3, 4.3) through the HUD's scale and margins, sized so a
  // whole row of ten (the most, twenty in two rows) fits across the wrist: 1.55 of a native unit
  const float heartX = 4.2857F * scale + placement.MarginX, heartY = 4.2857F * scale + placement.MarginY;
  const float heartScale = 1.55F / scale;
  (void)k, (void)key, (void)keyX, (void)keyY;
  // The hearts and the magic meter, in the middle of the wrist's square
  for (const auto &primitive : hud) {
    if (!primitive.visible) continue;
    switch (primitive.role) {
    case UiPrimitiveRole::Heart: case UiPrimitiveRole::MagicFrame: case UiPrimitiveRole::MagicFill:
      out.push_back(Moved(primitive, heartX, heartY, heartScale, 10.0F, 90.0F));
      continue;
    default:
      continue;
    }
  }
  // Below them, the rupees and (in dungeons) the small keys: the HUD's bottom-left group (their
  // icons, which the top screen draws as touch-layer pieces, and their digits), at the hearts' size
  const auto counterGroup = [](const oot3d::ui::UiPrimitive &primitive) {
    switch (primitive.role) {
    case UiPrimitiveRole::RupeeIcon: case UiPrimitiveRole::SmallKeyIcon: case UiPrimitiveRole::CounterDigit:
    case UiPrimitiveRole::TouchControl:
      return primitive.visible && primitive.destination.x < 110.0F && primitive.destination.y > 180.0F;
    default:
      return false;
    }
  };
  float groupX = 1.0e9F, groupY = 1.0e9F;
  for (const auto &primitive : hud)
    if (counterGroup(primitive)) {
      groupX = std::min(groupX, primitive.destination.x);
      groupY = std::min(groupY, primitive.destination.y);
    }
  if (groupX < 1.0e9F)
    for (const auto &primitive : hud)
      if (counterGroup(primitive)) out.push_back(Moved(primitive, groupX, groupY, heartScale, 10.0F, 148.0F));
  // The wrist's opacity (vr.cfg wrist_opacity): the HUD image's colour is weighted by its alpha
  const float opacity = std::clamp(placement.Opacity, 0.0F, 1.0F);
  if (opacity < 1.0F)
    for (auto &primitive : out) primitive.color.alpha *= opacity;
  return out;
}

void VrWristHudTouch(bool contact, float x, float y) {
  const bool inside = x >= kOcarinaX && x < kOcarinaX + kOcarinaSide && y >= kOcarinaY && y < kOcarinaY + kOcarinaSide;
  if (contact && !gWristContact && inside && gWristOcarina != 0U) {
    gWristUseItem = gWristOcarina;   // The game's own use of the Ocarina: Link plays it
    if (Trace()) std::fprintf(stderr, "TRIAEVUM_VR wrist: the Ocarina button (item 0x%02X)\n", gWristOcarina);
  }
  gWristOcarinaPressed = contact && inside;
  gWristContact = contact;
}

bool VrTakeWristUseItem(uint8_t *item) {
  if (gWristUseItem == 0xFFU) return false;
  *item = gWristUseItem;
  gWristUseItem = 0xFFU;
  return true;
}

} // namespace Oot3dA32Window
