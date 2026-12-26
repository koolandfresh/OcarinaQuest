// VR first person's item wheel and gear wheel (oot3d_vr_wheel.h): opened as Majora's Mask VR's, drawn
// and picked as the TimeSplitters 2 VR hand wheel.
#include "oot3d_vr_wheel.h"
#include "oot3d_vr_combat.h"       // VrRequestEmptyHands, VrBowDrawing, kPlayerUseItem
#include "oot3d_vr_wrist_grid.h"   // VrPutInventorySlotOnButton

#include "fast/vr/vr_head.h"
#include "fast/vr/vr_ammo.h"
#include "oot3d_menu_font.h"
#include "oot3d_menu_font_atlas_data.h"
#include "oot3d_ui/ui_pause_atlas_regions.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>

namespace Oot3dA32Window {
namespace {

// The save (SaveContext 0x00587958; oot3d_vr_wrist_grid.cpp and the frame loop have the same)
constexpr uint32_t kSave = 0x00587958U;
constexpr uint32_t kLinkAge = kSave + 0x04U;            // 0 adult, 1 child
constexpr uint32_t kButtonItems = kSave + 0x80U;        // B, Y, X, I, II
constexpr uint32_t kButtonSlots = kSave + 0x85U;        // Y, X, I, II: their inventory slots
constexpr uint32_t kEquipment = kSave + 0x8AU;          // worn: sword, shield, tunic, boots nibbles (1..3)
constexpr uint32_t kInventoryItems = kSave + 0x8CU;     // 26
constexpr uint32_t kInventoryAmmo = kSave + 0xA6U;      // the counts (s8), by inventory slot
constexpr uint32_t kOwnedEquipment = kSave + 0xB6U;     // owned: 4 bits each, sword, shield, tunic, boots
constexpr uint32_t kUpgrades = kSave + 0xB8U;           // the bags' sizes, 3 bits each (kUpgradeShifts)
// The game's tables (as N64 OoT's gUpgradeCapacities and gUpgradeShifts): by upgrade - 0 the quiver,
// 1 the bomb bag, 5 the bullet bag, 6 Deku Sticks, 7 Deku Nuts - its four sizes (u16) and its bits' shift (u8)
constexpr uint32_t kUpgradeCapacities = 0x0053CBE4U, kUpgradeShifts = 0x0053CB1CU;
constexpr uint32_t kButtonStates = 0x00588EC8U;         // Y, X, I, II: 0xFF where the game has that button off
constexpr int kInventorySlots = 26;
constexpr uint8_t kNone = 0xFFU;
constexpr int kChildTradeSlot = 23;
constexpr uint32_t kCurrentMask = 0x1B7U;   // Player_GetMask, also read by UpdateMasks
bool IsMask(uint8_t item) { return item >= 0x24U && item <= 0x2BU; }
constexpr uint8_t kNavi = 0xFEU;   // The gear wheel's Navi wedge: no item, her own picture
// The game's own functions (between its frames): Inventory_ChangeEquipment(type, value) and
// Player_SetEquipmentData(play, player), as the pause screen's Equipment page uses them
constexpr uint32_t kChangeEquipment = 0x0033187CU, kSetEquipmentData = 0x0034913CU, kReturn = 0x60000000U;
constexpr uint32_t kPlayState = 0x005043E0U, kPlayKind = 0x100U, kPlayScene = 0x104U, kPlayPlayer = 0x20ACU;
// The area's item rules (the game's Interface_SetSceneRestrictions, 0x4517DC, unpacks its table at
// 0x539DC4 there for the scene): health gauge, B, A, bottles, trade items, hookshot, Ocarina, warp
// songs, Sun's Song, Farore's Wind, Din's Fire / Nayru's Love, all items
constexpr uint32_t kPlayRestrictions = 0x2E42U;
enum Restriction { kBottles = 3, kTrade = 4, kHookshot = 5, kOcarina = 6, kFarores = 9, kDinsNayrus = 10, kAll = 11 };
// The item wheel's slots are the item buttons (VrWheelSlotButton): 0 X, 1 I, 2 II, 3 Y; their save indices
constexpr int kSaveButton[4] = {2, 3, 4, 1};
// The item wheel's picks go on Item II (Majora's Mask VR's C-down), the dominant trigger's button
constexpr int kPickSlot = 2;

// The reach, metres in the wheel's plane from where it opened (the TimeSplitters 2 VR ring's): nothing
// within the middle, the inner ring out to kInnerReach, the outer ring beyond (a gear wheel's one ring:
// anything past the middle); the hand within kDepth of the plane. The wedge the hand is on keeps it a
// little past its edges.
constexpr float kMiddleReach = 0.045F, kInnerReach = 0.13F, kDepth = 0.12F;
constexpr float kKeepDegrees = 3.0F, kKeepMetres = 0.008F;
// Opening: the grip (the item wheel) or Y (the gear wheel) held, the wheel grows out over vr.cfg
// wheel_hold seconds (0: open at once) and opens; let go before, it shrinks back as fast and nothing
// changes. The grip let go within kTapSeconds, before its wheel opened, is a tap: what is in hand put away.
constexpr double kTapSeconds = 0.3, kGrowFrom = 0.12;
double HoldSeconds() { return std::clamp(static_cast<double>(Fast::Vr::CurrentSettings().WheelHold), 0.0, 0.5); }

// The picture: a 240 x 240 canvas for the quad's 0.46 m, the rings where the hand picks them
constexpr float kCentre = 120.0F;
constexpr float kUnits = 240.0F / Fast::Vr::kWheelQuadMetres;   // canvas units a metre
constexpr float kMidR = kMiddleReach * kUnits;                  // the middle (23.5)
constexpr float kIn0 = kMidR + 3.3F, kIn1 = kInnerReach * kUnits - 0.8F;
constexpr float kOut0 = kInnerReach * kUnits + 1.4F, kOut1 = 106.9F;
constexpr float kWhole1 = 92.0F;                                 // the gear wheel's one ring
constexpr float kInnerGap = 1.4F, kOuterGap = 0.9F;              // degrees off each side of a wedge

enum class Ring : uint8_t { Inner, Outer, Whole };
enum class Act : uint8_t { OnItemTwo, Use, Boots, Equip, Navi };

struct Wedge {
    int Slot = -1;             // its inventory slot (the item wheel, a gear wheel's Ocarina and trade item)
    uint8_t Item = kNone;      // its icon's item (kNone: not found yet, an empty wedge)
    Ring Where = Ring::Inner;
    float Mid = 0.0F;          // degrees clockwise from the top
    float Spacing = 45.0F;     // the angle it owns
    bool Held = false;         // in hand (the item wheel) or worn (the gear wheel)
    bool Off = false;          // not usable here (the area's rules, or its button off): greyed, not picked
    Act Action = Act::OnItemTwo;
    int EquipType = -1, EquipValue = 0;   // Equip: Inventory_ChangeEquipment's (0 sword, 1 shield, 2 tunic)
    int Ammo = -1;             // its count (the items with one), -1 none
    int Capacity = 0;          // its bag's size (0 unknown)
};

struct Wheel {
    bool Open = false;         // picking
    float Progress = 0.0F;     // growing towards open (1); shrinking back when let go early
    int Hover = -1;
    Fast::Vr::Pose Anchor;
    std::vector<Wedge> Wedges;
    float HandX = kCentre, HandY = kCentre;   // the hand on the canvas
};

// A hold opening a wheel: the grip or Y
struct Hold {
    bool Down = false;
    bool Ignore = false;       // held through a time the wheels could not open: nothing until let go
    std::chrono::steady_clock::time_point Since{};
};

Wheel gItems, gGear;
Hold gGrip, gGearHold;
VrWheelState gPublic;
bool gArmed = false;          // the grip let go since it last opened or grew the item wheel
bool gWheelTap = false;       // a short squeeze with the bow out (VrTakeWheelTap)
int gPendingSlot = -1;        // an inventory slot to put on Item II (ApplyVrWheelPick)
bool gPendingGearValid = false;
Wedge gPendingGear;           // a gear wheel pick to do (ApplyVrWheelPick)
std::chrono::steady_clock::time_point gNaviCallUntil{};   // Navi picked on the gear wheel: her View held (VrWheelNaviCall)
bool gGripTap = false;     // a tap of the grip, let go before its wheel opened (VrTakeGripTap)
std::chrono::steady_clock::time_point gLastUpdate{};

float Yaw(const float q[4]) {
    const float forwardX = -2.0F * (q[0] * q[2] + q[3] * q[1]);
    const float forwardZ = -(1.0F - 2.0F * (q[0] * q[0] + q[1] * q[1]));
    return std::atan2(-forwardX, -forwardZ);
}

bool Tracing() {
    static const bool trace =
        std::getenv("TRIAEVUM_VR_COMBAT_TRACE") != nullptr || std::getenv("TRIAEVUM_VR_WHEEL_TRACE") != nullptr;
    return trace;
}

void Trace(const char* text, int value) {
    if (Tracing()) std::fprintf(stderr, "TRIAEVUM_VR wheel: %s %d\n", text, value);
}

// The dominant trigger held back from every item (VrWheelHoldsTrigger): from a squeeze of the item wheel's grip, through
// the wheel and its pick, until the trigger has been let go (below 0.25, the grip not squeezed) for kLetGoWait. A
// press begun with the grip open counts only after kPressWait: a squeeze of the whole hand often pulls the trigger a
// moment ahead of the grip.
struct TriggerHold {
    bool Held = false;
    bool Allowed = false;          // the item wheel could open (UpdateVrWheel's `allowed`)
    bool Pressing = false;         // the trigger at 0.25 or more when last seen
    double PressFrom = 0.0;        // when that press began
    double LetGoFrom = -1.0;       // trigger and grip let go since (-1: not)
};
TriggerHold gTriggerHold;
constexpr double kPressWait = 0.06, kLetGoWait = 0.15;

double HoldClock() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void HoldTrigger(const char* why) {
    auto& h = gTriggerHold;
    h.LetGoFrom = -1.0;
    if (h.Held) return;
    h.Held = true;
    if (Tracing()) {
        Fast::Vr::HandSample clock;
        const double at = Fast::Vr::LatestHand(Fast::Vr::DominantHand(), &clock) ? clock.Time : 0.0;
        std::fprintf(stderr, "TRIAEVUM_VR wheel: the trigger held back from the items (%s) at %.2f s\n", why, at);
    }
}

float Radians(float degrees) { return degrees * 3.14159265F / 180.0F; }

// Signed difference of two angles in degrees, -180 .. 180
float AngleDelta(float a, float b) { return std::fmod(a - b + 540.0F, 360.0F) - 180.0F; }

struct SaveView {
    bool Valid = false, Child = false;
    std::array<uint8_t, kInventorySlots> Inventory{};
    uint16_t Worn = 0U, Owned = 0U;
    uint8_t Mask = 0U;
    std::array<uint8_t, 4> ButtonItem{}, ButtonState{};   // Y, X, I, II
    std::array<uint8_t, 12> Rules{};                      // the area's (Restriction)
    int Scene = -1;
    bool NaviWaiting = false;                             // Navi has something to say (play +0x2DD4, her text)
    std::array<int, kInventorySlots> Ammo{}, Capacity{};  // by inventory slot: -1 / 0 for those without a count
};

// The items with a count, as the game's buttons show one (OoT's Interface_DrawAmmoCount): by inventory
// slot, the upgrade that sets its bag's size, or a fixed size (Bombchus 50, Magic Beans 10)
struct Stock {
    int Slot;
    int Upgrade;
    int Fixed;
};
constexpr Stock kStock[] = {{0, 6, 0}, {1, 7, 0}, {2, 1, 0}, {3, 0, 0}, {6, 5, 0}, {8, -1, 50}, {14, -1, 10}};

void ReadStock(oot3d::recomp::a32::MemoryBus& memory, SaveView* s) {
    s->Ammo.fill(-1);
    s->Capacity.fill(0);
    uint32_t upgrades = 0U;
    const bool haveUpgrades = memory.Read32(kUpgrades, &upgrades);
    for (const auto& stock : kStock) {
        uint8_t count = 0U, shift = 0U;
        uint16_t size = 0U;
        if (!memory.Read8(kInventoryAmmo + static_cast<uint32_t>(stock.Slot), &count)) continue;
        const auto slot = static_cast<size_t>(stock.Slot);
        s->Ammo[slot] = std::max(0, static_cast<int>(static_cast<int8_t>(count)));
        s->Capacity[slot] = stock.Fixed;
        if (stock.Upgrade >= 0 && haveUpgrades && memory.Read8(kUpgradeShifts + static_cast<uint32_t>(stock.Upgrade), &shift) &&
            shift < 30U) {
            const uint32_t level = std::min((upgrades >> shift) & 7U, 3U);
            if (memory.Read16(kUpgradeCapacities + (static_cast<uint32_t>(stock.Upgrade) * 4U + level) * 2U, &size))
                s->Capacity[slot] = size;
        }
    }
}

SaveView ReadSave(oot3d::recomp::a32::MemoryBus& memory) {
    SaveView s;
    uint8_t age = 0U;
    s.Inventory.fill(kNone);
    s.ButtonItem.fill(kNone);
    if (!memory.Read8(kLinkAge, &age) || !memory.Read16(kEquipment, &s.Worn) || !memory.Read16(kOwnedEquipment, &s.Owned))
        return s;
    for (int slot = 0; slot < kInventorySlots; ++slot)
        if (!memory.Read8(kInventoryItems + static_cast<uint32_t>(slot), &s.Inventory[static_cast<size_t>(slot)]))
            s.Inventory[static_cast<size_t>(slot)] = kNone;
    for (uint32_t button = 0; button < 4U; ++button) {
        (void)memory.Read8(kButtonItems + 1U + button, &s.ButtonItem[button]);
        (void)memory.Read8(kButtonStates + button, &s.ButtonState[button]);
    }
    uint32_t play = 0U;
    uint8_t kind = 0U;
    uint16_t scene = 0U;
    if (memory.Read32(kPlayState, &play) && play != 0U && memory.Read8(play + kPlayKind, &kind) && kind == 3U &&
        memory.Read16(play + kPlayScene, &scene)) {
        s.Scene = scene & 0xFF;
        uint32_t player = 0U;
        if (age != 0U && IsMask(s.Inventory[kChildTradeSlot]) &&
            memory.Read32(play + kPlayPlayer, &player) && player != 0U)
            (void)memory.Read8(player + kCurrentMask, &s.Mask);
        uint16_t naviText = 0U;
        s.NaviWaiting = memory.Read16(play + 0x2DD4U, &naviText) && naviText != 0U;
        for (uint32_t rule = 0; rule < s.Rules.size(); ++rule) (void)memory.Read8(play + kPlayRestrictions + rule, &s.Rules[rule]);
    }
    ReadStock(memory, &s);
    s.Child = age != 0U;
    s.Valid = true;
    return s;
}

// The game's own rule for an item on a button (its Interface update, 0x476388..0x476B28): each kind of
// item has its own restriction, and "all items" turns off everything else but the Ocarina, bottles and
// trade items (the Lens of Truth too, but not in the Treasure Chest Shop, scene 0x10); and an item on a
// button the game has off now (riding, swimming...) is off
bool ItemOff(const SaveView& s, uint8_t item) {
    if (item == kNone) return false;
    const auto& r = s.Rules;
    bool off;
    if (item == 0x07U || item == 0x08U) off = r[kOcarina] != 0U;
    else if (item >= 0x14U && item <= 0x20U) off = r[kBottles] != 0U;
    else if (item >= 0x21U && item <= 0x37U) off = r[kTrade] != 0U;
    else if (item == 0x0AU || item == 0x0BU) off = r[kHookshot] != 0U || r[kAll] != 0U;
    else if (item == 0x0DU) off = r[kFarores] != 0U || r[kAll] != 0U;
    else if (item == 0x05U || item == 0x13U) off = r[kDinsNayrus] != 0U || r[kAll] != 0U;
    else if (item == 0x0FU) off = r[kAll] != 0U && s.Scene != 0x10;
    else off = r[kAll] != 0U;
    for (size_t button = 0; button < 4U; ++button)
        if (s.ButtonItem[button] == item && s.ButtonState[button] == 0xFFU) off = true;
    return off;
}

// The item wheel, by inventory slot (OoT's: 0 Deku Sticks, 1 Nuts, 2 Bombs, 3 Bow, 5 Din's Fire,
// 6 Slingshot, 8 Bombchus, 9 Hookshot, 11 Farore's Wind, 12 Boomerang, 14 Beans, 15 Hammer,
// 17 Nayru's Love, 18-21 bottles). Only what that age can use; no arrows (the bow's arrow is changed
// while drawing). The inner ring clockwise from the top: the same jobs in about the same places for
// both ages (bow / slingshot, longshot / boomerang, hammer / Deku Stick); the outer ring the spells
// (top right) and the bottles.
constexpr int kAdultInner[] = {2, 3, 9, 15, 1, 8};
constexpr int kChildInner[] = {2, 6, 12, 0, 1, 8, 14};
constexpr int kOuter[] = {5, 11, 17, 18, 19, 20, 21};

void ReadItemWedges(const SaveView& s) {
    auto& w = gItems;
    w.Wedges.clear();
    if (!s.Valid) return;
    const auto ring = [&](const int* slots, int count, Ring where, float start) {
        const float spacing = 360.0F / static_cast<float>(count);
        for (int index = 0; index < count; ++index) {
            Wedge e;
            e.Slot = slots[index];
            e.Item = s.Inventory[static_cast<size_t>(e.Slot)];
            e.Off = ItemOff(s, e.Item);
            if (e.Item != kNone) e.Ammo = s.Ammo[static_cast<size_t>(e.Slot)], e.Capacity = s.Capacity[static_cast<size_t>(e.Slot)];
            e.Where = where, e.Mid = start + static_cast<float>(index) * spacing, e.Spacing = spacing;
            w.Wedges.push_back(e);
        }
    };
    if (s.Child) ring(kChildInner, static_cast<int>(std::size(kChildInner)), Ring::Inner, 0.0F);
    else ring(kAdultInner, static_cast<int>(std::size(kAdultInner)), Ring::Inner, 0.0F);
    ring(kOuter, 7, Ring::Outer, 0.0F);
}

// The gear wheel, one ring clockwise from the top: the Ocarina, the Lens of Truth, the trade item or mask, the swords,
// shields, tunics and boots this age can wear (owned or not: each keeps its place; the child, who
// wears only his own tunic and boots, has no choice of them). Equipment changes anywhere, as on the
// pause screen's Equipment page; the Ocarina, the Lens and the trade item follow the area's rules.
struct GearSlot {
    Act Action;
    int Type;           // Equip: 0 sword, 1 shield, 2 tunic; Boots: 3
    int Value;          // 1..3, as the save's nibble (Use: the inventory slot)
    uint8_t Item;       // its item (icon; Boots: what is used)
};
constexpr GearSlot kAdultGear[] = {
    {Act::Use, -1, 7, 0}, {Act::Use, -1, 13, 0}, {Act::Use, -1, 22, 0},             // Ocarina, Lens, trade item (by slot)
    {Act::Equip, 0, 2, 0x3CU}, {Act::Equip, 0, 3, 0x3DU},                           // Master, Biggoron Sword
    {Act::Equip, 1, 2, 0x3FU}, {Act::Equip, 1, 3, 0x40U},                           // Hylian, Mirror Shield
    {Act::Equip, 2, 1, 0x41U}, {Act::Equip, 2, 2, 0x42U}, {Act::Equip, 2, 3, 0x43U}, // Kokiri, Goron, Zora Tunic
    {Act::Boots, 3, 1, 0x44U}, {Act::Boots, 3, 2, 0x45U}, {Act::Boots, 3, 3, 0x46U}, // Kokiri, Iron, Hover Boots
};
constexpr GearSlot kChildGear[] = {
    {Act::Use, -1, 7, 0}, {Act::Use, -1, 13, 0}, {Act::Use, -1, kChildTradeSlot, 0}, // Ocarina, Lens, trade item or mask
    {Act::Equip, 0, 1, 0x3BU},                                                      // Kokiri Sword
    {Act::Equip, 1, 1, 0x3EU}, {Act::Equip, 1, 2, 0x3FU},                           // Deku, Hylian Shield
};

void ReadGearWedges(const SaveView& s) {
    auto& w = gGear;
    w.Wedges.clear();
    if (!s.Valid) return;
    const GearSlot* slots = s.Child ? kChildGear : kAdultGear;
    const int count = s.Child ? static_cast<int>(std::size(kChildGear)) : static_cast<int>(std::size(kAdultGear));
    // And Navi, the last wedge - left of the top - greyed unless she has something to say
    const float spacing = 360.0F / static_cast<float>(count + 1);
    for (int index = 0; index < count; ++index) {
        const GearSlot& g = slots[index];
        Wedge e;
        e.Where = Ring::Whole, e.Mid = static_cast<float>(index) * spacing, e.Spacing = spacing;
        e.Action = g.Action, e.EquipType = g.Type, e.EquipValue = g.Value;
        if (g.Action == Act::Use) {
            e.Slot = g.Value;
            const uint8_t item = s.Inventory[static_cast<size_t>(e.Slot)];
            // Sold out, 0x2C: nothing to use
            e.Item = item == 0x2CU ? kNone : item;
            e.Held = e.Slot == kChildTradeSlot && IsMask(item) && s.Mask == item - 0x23U;
            e.Off = ItemOff(s, e.Item);
        } else {
            const unsigned owned = (s.Owned >> (static_cast<unsigned>(g.Type) * 4U)) & 0xFU;
            const unsigned worn = (s.Worn >> (static_cast<unsigned>(g.Type) * 4U)) & 0xFU;
            const bool has = (owned & (1U << static_cast<unsigned>(g.Value - 1))) != 0U;
            e.Item = has ? g.Item : kNone;
            e.Held = has && worn == static_cast<unsigned>(g.Value);
        }
        w.Wedges.push_back(e);
    }
    Wedge navi;
    navi.Where = Ring::Whole, navi.Mid = static_cast<float>(count) * spacing, navi.Spacing = spacing;
    navi.Action = Act::Navi, navi.Item = kNavi, navi.Off = !s.NaviWaiting;
    w.Wedges.push_back(navi);
}

// In hand on the item wheel: the item button the trigger uses, by the inventory slot the save has on it
void MarkItemHeld(oot3d::recomp::a32::MemoryBus& memory) {
    const int selected = gPublic.Selected;
    uint8_t heldSlot = kNone;
    if (selected < 0 || selected >= 4 ||
        !memory.Read8(kButtonSlots + static_cast<uint32_t>(kSaveButton[selected] - 1), &heldSlot))
        return;
    for (auto& e : gItems.Wedges) e.Held = e.Item != kNone && e.Slot == heldSlot;
}

bool Pickable(const Wedge& e) { return e.Item != kNone && !e.Off; }

bool InWedge(const Wedge& e, float r, float angle, float keepDegrees, float keepMetres) {
    const float r0 = e.Where == Ring::Outer ? kInnerReach : kMiddleReach;
    const float r1 = e.Where == Ring::Inner ? kInnerReach : 1.0e9F;
    return r >= r0 - keepMetres && r < r1 + keepMetres &&
           std::fabs(AngleDelta(angle, e.Mid)) <= e.Spacing * 0.5F + keepDegrees;
}

// The wedge with a usable item under the hand (x right, y up, metres from the middle)
int HitWedge(const Wheel& w, float x, float y) {
    const float r = std::hypot(x, y);
    float angle = std::atan2(x, y) * 180.0F / 3.14159265F;
    if (angle < 0.0F) angle += 360.0F;
    const int current = w.Hover;
    if (current >= 0 && current < static_cast<int>(w.Wedges.size()) && Pickable(w.Wedges[static_cast<size_t>(current)]) &&
        InWedge(w.Wedges[static_cast<size_t>(current)], r, angle, kKeepDegrees, kKeepMetres))
        return current;
    if (r < kMiddleReach) return -1;
    for (size_t index = 0; index < w.Wedges.size(); ++index)
        if (Pickable(w.Wedges[index]) && InWedge(w.Wedges[index], r, angle, 0.0F, 0.0F)) return static_cast<int>(index);
    return -1;
}

// The hand in a wheel's frame (x right, y up, z back), its place on the canvas, and the wedge it is on
int Track(Wheel& w, const Fast::Vr::HandSample& sample) {
    const float relative[3] = {sample.Grip.Position[0] - w.Anchor.Position[0],
                               sample.Grip.Position[1] - w.Anchor.Position[1],
                               sample.Grip.Position[2] - w.Anchor.Position[2]};
    const float inverse[4] = {-w.Anchor.Orientation[0], -w.Anchor.Orientation[1], -w.Anchor.Orientation[2],
                              w.Anchor.Orientation[3]};
    float local[3];
    Fast::Vr::Rotate(inverse, relative, local);
    // Tests: TRIAEVUM_VR_TEST_WHEEL_REACH="x,y" metres added to the hand in the wheel's plane, as a reach
    if (static const char* const reach = std::getenv("TRIAEVUM_VR_TEST_WHEEL_REACH"); reach != nullptr) {
        float rx = 0.0F, ry = 0.0F;
        if (std::sscanf(reach, "%f , %f", &rx, &ry) == 2) local[0] += rx, local[1] += ry;
    }
    w.HandX = std::clamp(kCentre + local[0] * kUnits, 6.0F, 234.0F);
    w.HandY = std::clamp(kCentre - local[1] * kUnits, 6.0F, 234.0F);
    return std::fabs(local[2]) < kDepth ? HitWedge(w, local[0], local[1]) : -1;
}

// Where the hand is, facing the head's heading (level)
void Anchor(Wheel& w, const Fast::Vr::HandSample& sample, const Fast::Vr::HeadState& head) {
    const float yaw = Yaw(head.Head.Orientation);
    w.Anchor.Orientation[0] = 0.0F, w.Anchor.Orientation[1] = std::sin(yaw * 0.5F);
    w.Anchor.Orientation[2] = 0.0F, w.Anchor.Orientation[3] = std::cos(yaw * 0.5F);
    for (int axis = 0; axis < 3; ++axis) w.Anchor.Position[axis] = sample.Grip.Position[axis];
}

void ListWedges(const char* name, const Wheel& w) {
    static const bool listing = std::getenv("TRIAEVUM_VR_WHEEL_TRACE") != nullptr;
    if (!listing) return;
    for (const auto& e : w.Wedges)
        std::fprintf(stderr, "TRIAEVUM_VR %s: %s wedge at %.1f deg, slot %d, item %02X%s%s%s\n", name,
                     e.Where == Ring::Inner ? "inner" : e.Where == Ring::Outer ? "outer" : "ring", static_cast<double>(e.Mid),
                     e.Slot, e.Item, e.Held ? " (in hand / worn)" : "", e.Off ? " (off here)" : "",
                     e.Ammo >= 0 ? (", count " + std::to_string(e.Ammo) + " of " + std::to_string(e.Capacity)).c_str() : "");
}

// The item wheel let go: on a wedge, its item goes on Item II (ApplyVrWheelPick) and is in hand; on
// nothing, an empty hand. As Majora's Mask VR: what is in hand (the sword too) is put away when another
// item is chosen (the new one is then taken out by the trigger); let go on nothing, an item in hand is
// put away but not the sword
void PickItem(int wedge, const char* how) {
    auto& w = gItems;
    if (wedge >= 0 && wedge < static_cast<int>(w.Wedges.size()) && Pickable(w.Wedges[static_cast<size_t>(wedge)])) {
        const bool same = gPublic.Selected == kPickSlot && w.Wedges[static_cast<size_t>(wedge)].Held;
        gPendingSlot = w.Wedges[static_cast<size_t>(wedge)].Slot;
        gPublic.Selected = kPickSlot;
        if (!same) VrRequestEmptyHands();
        Trace(how, gPendingSlot);
    } else {
        gPublic.Selected = -1;
        if (!VrSwordInHand()) VrRequestEmptyHands();
        Trace(how, -1);
    }
    // The trigger then uses it only once let go and pressed again: item_trigger.h's re-arm
    gPublic.TriggerRearm = true;
    HoldTrigger("a pick");
}

// A worn mask can be taken off by selecting it again. Other worn gear stays put.
void PickGear(int wedge) {
    auto& w = gGear;
    if (wedge < 0 || wedge >= static_cast<int>(w.Wedges.size())) {
        Trace("gear wheel let go on nothing", -1);
        return;
    }
    const auto& e = w.Wedges[static_cast<size_t>(wedge)];
    if (!Pickable(e) || (e.Held && !IsMask(e.Item))) {
        Trace("gear wheel: worn already or not usable, item", e.Item);
        return;
    }
    gPendingGear = e;
    gPendingGearValid = true;
    Trace("gear wheel picked, item", e.Item);
}

// Player clears a worn mask on the next update unless it is on an item button.
// Reuse an assignment or make a normal Items-page swap, keeping the trigger free.
bool PrepareMask(Oot3dNativeGame::NativeA32Process& process, uint8_t item) {
    auto& memory = process.Memory();
    const auto s = ReadSave(memory);
    if (!s.Valid || !s.Child || s.Inventory[kChildTradeSlot] != item || ItemOff(s, item)) return false;
    for (uint8_t assigned : s.ButtonItem)
        if (assigned == item) return true;
    const int selected = gPublic.Selected;
    const int active = selected >= 0 && selected < 4 ? kSaveButton[selected] : -1;
    int target = -1;
    for (int button : {3, 2, 1}) {   // Item I, X, Y. Item II belongs to the dominant trigger.
        if (button == active) continue;
        if (s.ButtonItem[button - 1] == kNone) {
            target = button;
            break;
        }
        if (target < 0) target = button;
    }
    uint8_t assigned = kNone;
    return target > 0 && VrPutInventorySlotOnButton(process, kChildTradeSlot, target) &&
           memory.Read8(kButtonItems + static_cast<uint32_t>(target), &assigned) && assigned == item;
}

// Tests (fake clock seconds): "seconds:value,..." entries, each taken once when its time comes
template <typename Take>
void TestSchedule(const char* test, double now, size_t* done, Take take) {
    size_t index = 0U;
    for (const char* at = test; at != nullptr && *at != '\0'; ++index) {
        char* end = nullptr;
        const double when = std::strtod(at, &end);
        const int value = (end != nullptr && *end == ':') ? static_cast<int>(std::strtol(end + 1, &end, 10)) : -1;
        if (index == *done && now >= when) {
            ++*done;
            take(value);
            return;
        }
        at = end != nullptr ? std::strchr(end, ',') : nullptr;
        if (at != nullptr) ++at;
    }
}

void CloseWheel(Wheel& w) {
    if (w.Open || w.Progress > 0.0F) Fast::Vr::SetWheel(false, w.Anchor);
    w.Open = false;
    w.Progress = 0.0F;
    w.Hover = -1;
    if (&w == &gItems) gPublic.Open = false, gPublic.Hover = -1;
}

bool Shown(const Wheel& w) { return w.Open || w.Progress > 0.0F; }

// A wheel held towards open: it grows from where the hand was when the hold began; at full it opens.
// True the first frame it is open
bool Grow(Wheel& w, double heldFor, const Fast::Vr::HandSample& hand, const Fast::Vr::HeadState& head,
          const std::function<void()>& read) {
    const double hold = HoldSeconds();
    const double from = std::min(kGrowFrom, hold * 0.3);
    if (w.Open || heldFor < from) return false;
    if (w.Progress <= 0.0F) {
        Anchor(w, hand, head);
        Fast::Vr::SetWheel(true, w.Anchor);
        read();
    }
    w.Progress = hold <= 0.001 ? 1.0F
                               : std::max(0.001F, std::min(1.0F, static_cast<float>((heldFor - from) / (hold - from))));
    if (w.Progress < 1.0F) return false;
    w.Open = true;
    w.Hover = -1;
    return true;
}

} // namespace

double VrWheelGrowSeconds() {
    const double hold = HoldSeconds();
    return std::max(0.05, hold - std::min(kGrowFrom, hold * 0.3));
}

namespace {

// Let go before it opened: it shrinks back as fast as it grew
void Shrink(Wheel& w, float dt) {
    if (w.Open || w.Progress <= 0.0F) return;
    const float left = w.Progress - dt / static_cast<float>(VrWheelGrowSeconds());
    if (left > 0.0F)
        w.Progress = left;
    else
        CloseWheel(w);   // With its progress as it was: a wheel no longer shown is not taken off the headset
}

} // namespace

void UpdateVrWheel(bool allowed, oot3d::recomp::a32::MemoryBus& memory) {
    const auto now = std::chrono::steady_clock::now();
    gTriggerHold.Allowed = allowed;
    // Tests: TRIAEVUM_VR_TEST_DUMP_PLAY="<dir>:<seconds>,<seconds>...": the play state's first 0x20000 bytes
    // and the save's 0x2000 written to <dir>/play_<n>.bin and save_<n>.bin at those seconds after the start
    if (static const char* const dump = std::getenv("TRIAEVUM_VR_TEST_DUMP_PLAY"); dump != nullptr) {
        static const auto start = now;
        static size_t done = 0U;
        const std::string spec(dump);
        const size_t colon = spec.rfind(':');
        if (colon != std::string::npos) {
            const std::string dir = spec.substr(0, colon);
            size_t index = 0U;
            for (const char* at = spec.c_str() + colon + 1; at != nullptr && *at != '\0'; ++index) {
                char* end = nullptr;
                const double when = std::strtod(at, &end);
                if (index == done && std::chrono::duration<double>(now - start).count() >= when) {
                    ++done;
                    uint32_t play = 0U;
                    (void)memory.Read32(kPlayState, &play);
                    const auto write = [&](const char* name, uint32_t from, uint32_t size) {
                        std::vector<uint8_t> bytes(size, 0U);
                        for (uint32_t offset = 0; offset < size; ++offset) (void)memory.Read8(from + offset, &bytes[offset]);
                        const std::string path = dir + "/" + name + "_" + std::to_string(done) + ".bin";
                        if (std::FILE* file = std::fopen(path.c_str(), "wb")) {
                            std::fwrite(bytes.data(), 1, bytes.size(), file);
                            std::fclose(file);
                        }
                    };
                    if (play != 0U) write("play", play, 0x20000U);
                    write("save", kSave, 0x2000U);
                    std::fprintf(stderr, "TRIAEVUM_VR test dump %zu: play state at 0x%08X\n", done, play);
                    break;
                }
                at = end != nullptr ? std::strchr(end, ',') : nullptr;
                if (at != nullptr) ++at;
            }
        }
    }
    const float dt = gLastUpdate == std::chrono::steady_clock::time_point{}
                         ? 0.0F
                         : std::min(0.1F, std::chrono::duration<float>(now - gLastUpdate).count());
    gLastUpdate = now;
    const int hand = Fast::Vr::DominantHand();
    Fast::Vr::HandSample sample, gearSample;
    Fast::Vr::ControllerState controls;
    Fast::Vr::HeadState head;
    const bool haveControls = Fast::Vr::LatestControllers(&controls);
    const int gearHand = 1 - hand;
    const bool gearDown = haveControls && (controls.Buttons & Fast::Vr::kControllerY) != 0U;
    static int previousHand = hand;
    const bool changedHands = std::exchange(previousHand, hand) != hand;
    const bool valid = allowed && haveControls && Fast::Vr::LatestHand(hand, &sample) && Fast::Vr::LatestHead(&head);
    // Majora's Mask VR's SelectorState::Update
    if (!valid || changedHands) {
        CloseWheel(gItems);
        CloseWheel(gGear);
        gArmed = false;
        gGrip.Down = false;
        // Gear button still held when the wheels can open again: nothing until let go
        gGearHold.Down = gearDown;
        gGearHold.Ignore = gearDown;
        return;
    }
    const float grip = hand == Fast::Vr::kRightHand ? controls.RightGrip : controls.LeftGrip;
    // Tests: TRIAEVUM_VR_TEST_WHEEL="seconds:slot,...": that item button in hand at that fake-clock time,
    // as a grip let go over it - 0 X, 1 I, 2 II, 3 Y, -1 none; TRIAEVUM_VR_TEST_WHEEL_ITEM="seconds:
    // inventory slot,...": that slot's item picked from the item wheel, -1 let go on nothing
    if (static const char* const test = std::getenv("TRIAEVUM_VR_TEST_WHEEL"); test != nullptr) {
        static size_t done = 0U;
        TestSchedule(test, sample.Time, &done, [&](int slot) {
            const int previous = gPublic.Selected;
            gPublic.Selected = slot;
            if (slot < 0 || slot != previous) VrRequestEmptyHands();
            gPublic.TriggerRearm = true;
            HoldTrigger("a pick (test)");
            gPublic.PickedItem = 0xFEU;
            ++gPublic.PickSerial;
            Trace("selected (test)", slot);
        });
    }
    if (static const char* const test = std::getenv("TRIAEVUM_VR_TEST_WHEEL_ITEM"); test != nullptr) {
        static size_t done = 0U;
        TestSchedule(test, sample.Time, &done, [&](int slot) {
            ReadItemWedges(ReadSave(memory));
            MarkItemHeld(memory);
            int wedge = -1;
            for (size_t index = 0; index < gItems.Wedges.size(); ++index)
                if (slot >= 0 && gItems.Wedges[index].Slot == slot) wedge = static_cast<int>(index);
            PickItem(wedge, "picked (test), inventory slot");
        });
    }
    // Tests: TRIAEVUM_VR_TEST_GEAR_USE="seconds:item (decimal),...": that item used as the gear wheel uses it
    // (Player_UseItem), e.g. 15 the Lens of Truth on, then again off
    if (static const char* const test = std::getenv("TRIAEVUM_VR_TEST_GEAR_USE"); test != nullptr) {
        static size_t done = 0U;
        TestSchedule(test, sample.Time, &done, [&](int item) {
            Wedge e;
            e.Action = Act::Use, e.Item = static_cast<uint8_t>(item);
            if (IsMask(e.Item)) e.Slot = kChildTradeSlot;
            gPendingGear = e;
            gPendingGearValid = true;
            Trace("used (test), item", item);
        });
    }
    // Tests: TRIAEVUM_VR_TEST_LENS_SHOW=1 - the room's Lens of Truth byte (play +0x4C35) held at 0, the rooms
    // whose lens-reactive actors show only through the lens (Actor_DrawAll), whatever room this is
    if (static const bool lensShow = std::getenv("TRIAEVUM_VR_TEST_LENS_SHOW") != nullptr; lensShow) {
        uint32_t play = 0U;
        uint8_t kind = 0U;
        if (memory.Read32(kPlayState, &play) && play != 0U && memory.Read8(play + kPlayKind, &kind) && kind == 3U)
            (void)memory.Write8(play + 0x4C35U, 0U);
    }
    const auto readItems = [&] {
        ReadItemWedges(ReadSave(memory));
        MarkItemHeld(memory);
    };
    const auto readGear = [&] { ReadGearWedges(ReadSave(memory)); };

    // The gear wheel: Y held, tracked at the shield hand (not while the item wheel shows)
    if (gearDown && !gGearHold.Down) {
        gGearHold.Down = true;
        gGearHold.Since = now;
    }
    const double gearFor = gGearHold.Down ? std::chrono::duration<double>(now - gGearHold.Since).count() : 0.0;
    const bool gearTracked = Fast::Vr::LatestHand(gearHand, &gearSample);
    if (gGearHold.Down && gearDown && !gGearHold.Ignore && !Shown(gItems) && gearTracked && Grow(gGear, gearFor, gearSample, head, readGear)) {
        Fast::Vr::HapticPulse(gearHand, 0.3F);
        Trace("gear wheel open", static_cast<int>(gGear.Wedges.size()));
        ListWedges("gear wheel", gGear);
    }
    if (gGear.Open) {
        readGear();   // Kept current: what is worn, the area's rules
        const int hover = gearTracked ? Track(gGear, gearSample) : -1;
        if (hover != gGear.Hover && hover >= 0) Fast::Vr::HapticPulse(gearHand, 0.15F);
        gGear.Hover = hover;
    }
    if (!gearDown && gGearHold.Down) {   // gear button released
        gGearHold.Down = false;
        if (gGear.Open) {
            PickGear(gGear.Hover);
            Fast::Vr::HapticPulse(gearHand, 0.3F);
            CloseWheel(gGear);
        }
        gGearHold.Ignore = false;
    }
    if (!gGearHold.Down) Shrink(gGear, dt);

    // The item wheel: the dominant grip held (not while the gear wheel shows)
    if (grip < 0.25F && !gGrip.Down) gArmed = true;
    if (grip > 0.7F && gArmed && !gGrip.Down) {
        gArmed = false;
        // With an arrow on the string the grip belongs to the bow, where it steps through the arrow types,
        // so the wheel does not open. The grip's press is
        // handed to the bow (VrTakeWheelTap) and the wheel stays shut until the grip is let go.
        if (VrBowDrawing()) {
            gWheelTap = true;
        } else if (!Shown(gGear)) {
            gGrip.Down = true;
            gGrip.Since = now;
        }
    }
    const double gripFor = gGrip.Down ? std::chrono::duration<double>(now - gGrip.Since).count() : 0.0;
    if (gGrip.Down && Grow(gItems, gripFor, sample, head, readItems)) {
        gPublic.Open = true;
        Fast::Vr::HapticPulse(hand, 0.2F);
        Trace("open, in hand", gPublic.Selected);
        ListWedges("item wheel", gItems);
    }
    if (gItems.Open) {
        readItems();   // Kept current: a bottle filled, an item found, the area's rules
        const int hover = Track(gItems, sample);
        if (hover != gItems.Hover && hover >= 0) Fast::Vr::HapticPulse(hand, 0.15F);
        gItems.Hover = hover;
        gPublic.Hover = hover;
    }
    if (gGrip.Down && grip < 0.25F) {   // the grip let go: open, the pick; before, nothing changes
        gGrip.Down = false;
        gArmed = true;
        if (gItems.Open) {
            PickItem(gItems.Hover, "picked, inventory slot");
            CloseWheel(gItems);
            Fast::Vr::HapticPulse(hand, 0.3F);
        } else if (gripFor < kTapSeconds) {
            // A tap: what is in hand put away - input.cpp, VrTakeGripTap
            CloseWheel(gItems);
            gGripTap = true;
            Trace("grip tapped: put away", gPublic.Selected);
        }
    }
    if (!gGrip.Down) Shrink(gItems, dt);
}

void ApplyVrWheelPick(Oot3dNativeGame::NativeA32Process& process) {
    if (gPendingSlot >= 0) {
        const int slot = std::exchange(gPendingSlot, -1);
        if (VrPutInventorySlotOnButton(process, static_cast<uint8_t>(slot), kSaveButton[kPickSlot])) {
            uint8_t given = 0xFFU;
            (void)process.Memory().Read8(0x00587958U + 0x8CU + static_cast<uint32_t>(slot), &given);
            gPublic.PickedItem = given;
            ++gPublic.PickSerial;   // Given: a hookshot or the boomerang is taken out on this, once
            std::fprintf(stderr, "TRIAEVUM_VR item pick %u: %02X, waiting for grip and trigger release\n",
                         gPublic.PickSerial, given);
            Trace("on Item II: inventory slot", slot);
        } else {
            // Not this age's layout's: the hand stays empty rather than use another item
            Trace("NOT put on Item II (hand emptied): inventory slot", slot);
            if (gPublic.Selected == kPickSlot) gPublic.Selected = -1;
        }
    }
    if (!gPendingGearValid) return;
    gPendingGearValid = false;
    if (VrDoorBusy()) return;   // A door being opened: nothing used
    const Wedge e = gPendingGear;
    auto& guest = process.Memory();
    uint32_t game = 0U, player = 0U;
    uint8_t kind = 0U;
    if (!guest.Read32(kPlayState, &game) || game == 0U || !guest.Read8(game + kPlayKind, &kind) || kind != 3U ||
        !guest.Read32(game + kPlayPlayer, &player) || player == 0U)
        return;
    std::string error;
    bool done = false;
    if (e.Action == Act::Navi) {
        // Her View button, pressed by oot3d_vr_input.cpp for a fifth of a second: the game's own call
        gNaviCallUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
        Fast::Vr::HapticPulse(1 - Fast::Vr::DominantHand(), 0.2F);
        if (Tracing()) std::fprintf(stderr, "TRIAEVUM_VR gear wheel: Navi called\n");
        return;
    }
    if (e.Action == Act::Use || e.Action == Act::Boots) {
        if (e.Slot == kChildTradeSlot && IsMask(e.Item) && !PrepareMask(process, e.Item)) return;
        // The game's own use of it (Player_UseItem): the Ocarina played, a mask worn, a trade item taken
        // out, boots put on (0x44 the Kokiri Boots, 0x45 Iron, 0x46 Hover; as the boots gesture)
        const std::array<uint32_t, 3> arguments{game, player, e.Item};
        done = process.InvokeFunction(kPlayerUseItem, arguments, kReturn, &error);
    } else if (e.Action == Act::Equip) {
        // As the Equipment page: the sword is also the B button's item (0x3B Kokiri, 0x3C Master, 0x3D Biggoron)
        if (e.EquipType == 0) (void)guest.Write8(kButtonItems, static_cast<uint8_t>(0x3AU + static_cast<unsigned>(e.EquipValue)));
        const std::array<uint32_t, 2> change{static_cast<uint32_t>(e.EquipType), static_cast<uint32_t>(e.EquipValue)};
        const std::array<uint32_t, 2> data{game, player};
        done = process.InvokeFunction(kChangeEquipment, change, kReturn, &error) &&
               process.InvokeFunction(kSetEquipmentData, data, kReturn, &error);
    }
    if (Tracing()) {
        uint16_t worn = 0U;
        (void)guest.Read16(kEquipment, &worn);
        std::fprintf(stderr, "TRIAEVUM_VR gear wheel: item %02X %s, equipment now 0x%04X\n", e.Item,
                     done ? "done" : ("failed: " + error).c_str(), worn);
    }
}

VrWheelState VrWheel() { return gPublic; }

bool VrWheelNaviCall() { return std::chrono::steady_clock::now() < gNaviCallUntil; }

bool VrWheelShown() { return Shown(gItems) || Shown(gGear); }

bool VrTakeGripTap() { return std::exchange(gGripTap, false); }

bool VrTakeWheelTap() { return std::exchange(gWheelTap, false); }

void ClearVrWheelSelection() { gPublic.Selected = -1; }

void VrWheelTriggerLetGo() { gPublic.TriggerRearm = false; }

void VrWheelTriggerRearm() { gPublic.TriggerRearm = true; }

bool VrWheelHoldsTrigger() {
    auto& h = gTriggerHold;
    Fast::Vr::ControllerState controls;
    if (!Fast::Vr::LatestControllers(&controls)) {
        // Tracking loss is not a release. Start the neutral interval over.
        h.Pressing = false;
        h.LetGoFrom = -1.0;
        return true;
    }
    const bool right = Fast::Vr::DominantHand() == Fast::Vr::kRightHand;
    const float grip = right ? controls.RightGrip : controls.LeftGrip;
    const float trigger = right ? controls.RightTrigger : controls.LeftTrigger;
    const double now = HoldClock();
    // The grip squeezed where the item wheel could open (not with an arrow being drawn: the grip is then the arrows'
    // change), or the wheel up
    if ((gGrip.Down || (grip > 0.25F && h.Allowed && !VrWheelBlockedByPlayer())) && !VrBowDrawing())
        HoldTrigger("the grip squeezed");
    if (Shown(gItems)) HoldTrigger("the wheel up");
    if (h.Held) {
        if (trigger < 0.25F && grip < 0.25F) {
            if (h.LetGoFrom < 0.0) h.LetGoFrom = now;
            if (now - h.LetGoFrom >= kLetGoWait) {
                h.Held = false;
                h.LetGoFrom = -1.0;
                if (Tracing()) {
                    Fast::Vr::HandSample clock;
                    const double at = Fast::Vr::LatestHand(Fast::Vr::DominantHand(), &clock) ? clock.Time : 0.0;
                    std::fprintf(stderr, "TRIAEVUM_VR wheel: the trigger let go - its next press uses the item, at %.2f s\n", at);
                }
            }
        } else {
            h.LetGoFrom = -1.0;
        }
    }
    if (trigger >= 0.25F) {
        if (!h.Pressing) h.Pressing = true, h.PressFrom = now;
    } else {
        h.Pressing = false;
    }
    if (h.Held) return true;
    return h.Pressing && h.Allowed && now - h.PressFrom < kPressWait;
}

bool VrWheelSlotButton(int slot, ThreeDsRecomp::Input::Button* button) {
    using ThreeDsRecomp::Input::Button;
    switch (slot) {
    case 0: *button = Button::X; return true;
    case 1: *button = Button::Zr; return true;   // Item I
    case 2: *button = Button::Zl; return true;   // Item II
    case 3: *button = Button::Y; return true;
    default: return false;
    }
}

namespace {

using oot3d::ui::UiColor;
using oot3d::ui::UiPrimitive;

UiPrimitive Solid(UiColor color, uint32_t layer) {
    UiPrimitive primitive;
    primitive.subsystem = oot3d::ui::UiSubsystem::GameplayHud;
    primitive.destination = {0.0F, 0.0F, 240.0F, 240.0F};   // Only bounds a quad given by its corners
    primitive.uv = {0.0F, 0.0F, 1.0F, 1.0F};
    primitive.color = color;
    primitive.layer = layer;
    return primitive;
}

float PX(float cx, float r, float degrees) { return cx + r * std::sin(Radians(degrees)); }
float PY(float cy, float r, float degrees) { return cy - r * std::cos(Radians(degrees)); }

// A ring's piece between radii r0 and r1, degrees a0 to a1 clockwise from the top, as quads (the
// renderer's strip order: outer a, outer b, inner a, inner b)
void Sector(std::vector<UiPrimitive>* out, float cx, float cy, float r0, float r1, float a0, float a1, UiColor color,
            uint32_t layer, int segments) {
    for (int index = 0; index < segments; ++index) {
        const float s0 = a0 + (a1 - a0) * static_cast<float>(index) / static_cast<float>(segments);
        const float s1 = a0 + (a1 - a0) * static_cast<float>(index + 1) / static_cast<float>(segments);
        auto primitive = Solid(color, layer);
        primitive.corners = std::array<oot3d::ui::UiVertex, 4>{{{PX(cx, r1, s0), PY(cy, r1, s0), 0.0F, 0.0F},
                                                                {PX(cx, r1, s1), PY(cy, r1, s1), 0.0F, 0.0F},
                                                                {PX(cx, r0, s0), PY(cy, r0, s0), 0.0F, 0.0F},
                                                                {PX(cx, r0, s1), PY(cy, r0, s1), 0.0F, 0.0F}}};
        out->push_back(std::move(primitive));
    }
}

// An item's icon from the pause screens' atlas (the bow with whatever arrow is set: the bow's own);
// greyed (off here): darkened and partly see-through, still recognisable
void Icon(std::vector<UiPrimitive>* out, const std::optional<oot3d::ui::UiTextureIdentity>& icons, uint8_t item, float cx,
          float cy, float side, uint32_t layer, bool greyed = false) {
    if (item == kNavi) {
        // Navi, drawn (she has no item icon): four wings behind a glowing ball
        const float u = side / 24.0F;
        const UiColor wing = greyed ? UiColor{0.42F, 0.43F, 0.46F, 0.45F} : UiColor{0.80F, 0.93F, 1.0F, 0.80F};
        const UiColor glow = greyed ? UiColor{0.36F, 0.37F, 0.40F, 0.35F} : UiColor{0.45F, 0.78F, 1.0F, 0.45F};
        const UiColor ball = greyed ? UiColor{0.50F, 0.51F, 0.54F, 0.7F} : UiColor{0.93F, 0.98F, 1.0F, 1.0F};
        const auto wingAt = [&](float degrees, float length, float width) {
            // A leaf: from the ball out to a point, widest a third of the way
            const float rad = Radians(degrees), dx = std::sin(rad), dy = -std::cos(rad);
            const float px = -dy, py = dx;
            auto primitive = Solid(wing, layer);
            const float bx = cx + dx * 2.0F * u, by = cy + dy * 2.0F * u;
            const float mx = cx + dx * length * 0.4F * u, my = cy + dy * length * 0.4F * u;
            const float tx = cx + dx * length * u, ty = cy + dy * length * u;
            primitive.corners = std::array<oot3d::ui::UiVertex, 4>{{{mx + px * width * u, my + py * width * u, 0.0F, 0.0F},
                                                                    {tx, ty, 0.0F, 0.0F},
                                                                    {bx, by, 0.0F, 0.0F},
                                                                    {mx - px * width * u, my - py * width * u, 0.0F, 0.0F}}};
            out->push_back(std::move(primitive));
        };
        wingAt(-52.0F, 11.5F, 2.6F), wingAt(52.0F, 11.5F, 2.6F);      // the upper pair, long
        wingAt(-128.0F, 7.5F, 2.0F), wingAt(128.0F, 7.5F, 2.0F);      // the lower pair, short
        Sector(out, cx, cy, 0.0F, 6.2F * u, 0.0F, 360.0F, glow, layer, 20);
        Sector(out, cx, cy, 0.0F, 3.9F * u, 0.0F, 360.0F, ball, layer, 20);
        return;
    }
    if (!icons.has_value() || item == kNone) return;
    const uint8_t shown = item >= 0x38U && item <= 0x3AU ? 0x03U : item;
    const auto* region = oot3d::ui::Oot3dItemIconAtlasRegion(static_cast<oot3d::ui::ItemId>(shown));
    if (region == nullptr || !region->IsDrawable()) return;
    auto primitive = Solid(greyed ? UiColor{0.36F, 0.37F, 0.40F, 0.6F} : UiColor{1.0F, 1.0F, 1.0F, 1.0F}, layer);
    primitive.role = oot3d::ui::UiPrimitiveRole::AssignedItem;
    primitive.texture = *icons;
    primitive.destination = {cx - side * 0.5F, cy - side * 0.5F, side, side};
    constexpr float kWidth = oot3d::ui::kOot3dItemIconAtlasWidth, kHeight = oot3d::ui::kOot3dItemIconAtlasHeight;
    primitive.uv = {region->rect.x / kWidth, region->rect.y / kHeight, region->rect.width / kWidth,
                    region->rect.height / kHeight};
    out->push_back(std::move(primitive));
}

// A straight bar from (x0, y0) to (x1, y1)
void Bar(std::vector<UiPrimitive>* out, float x0, float y0, float x1, float y1, float width, UiColor color, uint32_t layer) {
    const float length = std::hypot(x1 - x0, y1 - y0);
    if (length < 0.5F) return;
    const float nx = -(y1 - y0) / length * width * 0.5F, ny = (x1 - x0) / length * width * 0.5F;
    auto primitive = Solid(color, layer);
    primitive.corners = std::array<oot3d::ui::UiVertex, 4>{{{x0 + nx, y0 + ny, 0.0F, 0.0F},
                                                            {x1 + nx, y1 + ny, 0.0F, 0.0F},
                                                            {x0 - nx, y0 - ny, 0.0F, 0.0F},
                                                            {x1 - nx, y1 - ny, 0.0F, 0.0F}}};
    out->push_back(std::move(primitive));
}

void WedgeRadii(const Wedge& e, float* r0, float* r1) {
    *r0 = e.Where == Ring::Outer ? kOut0 : kIn0;
    *r1 = e.Where == Ring::Inner ? kIn1 : e.Where == Ring::Outer ? kOut1 : kWhole1;
}

float IconSide(const Wedge& e) {
    if (e.Where == Ring::Inner) return 24.0F;
    if (e.Where == Ring::Outer) return 21.0F;
    return e.Spacing >= 45.0F ? 30.0F : 26.0F;
}

// Fira Sans Condensed Bold, in the same fixed cells as the aim count.
using Fast::Vr::AmmoAtlas;
constexpr char kAmmoTexture[] = "triaevum/host/vr/ammo";
constexpr float kInkWidth = 15.8F, kInkHeight = AmmoAtlas::InkHeight, kStep = AmmoAtlas::Advance, kSpace = 8.0F;
constexpr UiColor kCream{1.0F, 0.97F, 0.88F, 1.0F};   // the reticle's ink
constexpr UiColor kEdge{0.12F, 0.09F, 0.06F, 0.8F};
constexpr UiColor kFull{0.47F, 1.0F, 0.0F, 1.0F};     // the game's: a full bag green, none grey
constexpr UiColor kNoneLeft{0.545F, 0.584F, 0.631F, 1.0F};
constexpr UiColor kBagSize{0.718F, 0.757F, 0.80F, 1.0F};   // the middle's " / 30"

float TextWidth(const std::string& text, float height) {
    const float k = height / kInkHeight;
    float width = 0.0F;
    for (size_t index = 0; index < text.size(); ++index)
        width += text[index] == ' ' ? kSpace : index + 1U < text.size() ? kStep : kInkWidth;
    return width * k;
}

void Figures(std::vector<UiPrimitive>* out, const std::string& text, float left, float bottom, float height, UiColor ink,
             float alpha, uint32_t layer) {
    const float k = height / kInkHeight, side = AmmoAtlas::Cell * k;
    for (int pass = 0; pass < 2; ++pass) {
        const auto colour = pass == 0 ? kEdge : ink;
        float x = left + (kInkWidth * k - side) * 0.5F;
        for (char c : text) {
            if (c == ' ') {
                x += kSpace * k;
                continue;
            }
            const int cell = c == '/' ? 10 : c - '0';
            auto quad = Solid({colour.red, colour.green, colour.blue, colour.alpha * alpha}, layer);
            quad.texture.semantic_name = kAmmoTexture;
            quad.role = oot3d::ui::UiPrimitiveRole::CounterDigit;
            quad.texture_alpha_only = true;
            quad.destination = {x, bottom - (side + height) * 0.5F, side, side};
            quad.uv = {cell / 11.0F, pass * 0.5F, 1.0F / 11.0F, 0.5F};
            out->push_back(std::move(quad));
            x += kStep * k;
        }
    }
}

// A count's colour, as the game's buttons: green with the bag full, grey at none, else the reticle's cream
UiColor CountInk(int ammo, int capacity) {
    if (ammo <= 0) return kNoneLeft;
    if (capacity > 0 && ammo >= capacity) return kFull;
    return kCream;
}

// A wedge's count at its icon's lower right corner, over its edge (as the game's buttons show it);
// an item not usable here: faded with its icon
void WedgeCount(std::vector<UiPrimitive>* out, const Wedge& e, float cx, float cy, float side, uint32_t layer) {
    if (e.Item == kNone || e.Ammo < 0) return;
    const float scale = side / 24.0F, height = 6.8F * scale;
    const std::string text = std::to_string(std::min(e.Ammo, 99));
    const float right = cx + side * 0.5F - 0.55F * scale, bottom = cy + side * 0.5F + 0.55F * scale;
    Figures(out, text, right - TextWidth(text, height), bottom, height, CountInk(e.Ammo, e.Capacity), e.Off ? 0.5F : 1.0F, layer);
}

} // namespace

void InitVrAmmoGlyphs(const Oot3dNativeGame::Menu::MenuFontTextureProvider& provider) {
    using namespace Oot3dNativeGame;
    oot3d::ui::UiTextureIdentity face;
    face.semantic_name = std::string(Menu::kHeadingFontTexture);
    oot3d::ui::UiTexturePixels pixels;
    std::string error;
    if (!provider.Resolve(face, pixels, &error)) throw std::runtime_error(error);
    AmmoAtlas atlas;
    constexpr int cell = AmmoAtlas::Cell, stride = AmmoAtlas::Width;
    // Downsample each digit into a padded square once at startup. Centre by advance and
    // keep a common baseline. Fit the taller slash to the same line as the capacity.
    for (const auto& g : MenuFontData::kHeadingAtlas.Glyphs) {
        if (g.Codepoint < '/' || g.Codepoint > '9') continue;
        const bool slash = g.Codepoint == '/';
        const int origin = (slash ? 10 : int(g.Codepoint) - '0') * cell;
        const float sy = kInkHeight / (slash ? float(g.Height) : 52.0F);
        const float sx = std::min(sy, kInkWidth / g.Advance);
        const float centreY = slash ? g.Height * 0.5F : -g.Top - 24.0F;
        // 2x2 samples per pixel. Dilate the outline before reducing coverage to
        // preserve small counters such as the two openings in an 8.
        const auto sample = [&](float x, float y) -> int {
            const int u = int(std::floor((x - cell * 0.5F) / sx + g.Advance * 0.5F - g.Left));
            const int v = int(std::floor((y - cell * 0.5F) / sy + centreY));
            if (u < 0 || u >= g.Width || v < 0 || v >= g.Height) return 0;
            return pixels.rgba8[((g.Y + v) * pixels.width + g.X + u) * 4 + 3];
        };
        for (int y = 0; y < cell; ++y) {
            for (int x = 0; x < cell; ++x) {
                int ink = 0, edge = 0;
                for (float dy : {0.25F, 0.75F}) for (float dx : {0.25F, 0.75F}) {
                    const int fill = sample(x + dx, y + dy);
                    int border = fill;
                    for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
                        const float r = i && j ? 1.15F : 1.65F;
                        border = std::max(border, sample(x + dx + i * r, y + dy + j * r));
                    }
                    ink += fill;
                    edge += border;
                }
                atlas.alpha[y * stride + origin + x] = (edge + 2) / 4;
                atlas.alpha[(cell + y) * stride + origin + x] = (ink + 2) / 4;
            }
        }
    }
    std::vector<uint8_t> rgba(atlas.alpha.size() * 4, 255);
    for (size_t i = 0; i < atlas.alpha.size(); ++i) rgba[i * 4 + 3] = atlas.alpha[i];
    Menu::RegisterHostUiTexture(kAmmoTexture, stride, AmmoAtlas::Height, std::move(rgba));
    Fast::Vr::SetAimGlyphs(atlas);
}

// A picture growing out (0 .. 1) or shrinking back: scaled about the middle, eased
static void Grown(std::vector<UiPrimitive>* out, float progress) {
    const float p = std::clamp(progress, 0.0F, 1.0F);
    const float s = 0.25F + 0.75F * (1.0F - (1.0F - p) * (1.0F - p) * (1.0F - p));
    const auto scale = [s](float v) { return kCentre + (v - kCentre) * s; };
    for (auto& primitive : *out) {
        auto& d = primitive.destination;
        for (auto& vertex : primitive.triangles) vertex.x = scale(vertex.x), vertex.y = scale(vertex.y);
        if (primitive.corners.has_value()) {
            for (auto& corner : *primitive.corners) corner.x = scale(corner.x), corner.y = scale(corner.y);
        } else {
            d = {scale(d.x), scale(d.y), d.width * s, d.height * s};
        }
    }
}

std::vector<UiPrimitive> BuildVrWheelPresentation(const std::optional<oot3d::ui::UiTextureIdentity>& icons, float opacity) {
    std::vector<UiPrimitive> out;
    const Wheel* shown = Shown(gItems) ? &gItems : Shown(gGear) ? &gGear : nullptr;
    if (shown == nullptr) return out;
    const auto& w = *shown;
    // The colours (the TimeSplitters 2 VR menu's): the segments' shading at `opacity` (no
    // outlines), the pick's darker and more solid; the icons, the in-hand bar, the line to the hand
    // and its pointer solid
    const float op = std::clamp(opacity, 0.1F, 1.0F);
    const UiColor fill{0.094F, 0.125F, 0.169F, op};
    const UiColor heldFill{0.141F, 0.200F, 0.267F, op};
    const UiColor emptyFill{0.059F, 0.082F, 0.114F, 0.55F * op};
    const UiColor pickFill{0.025F, 0.035F, 0.050F, std::min(1.0F, op + 0.45F)};
    const UiColor accent{0.298F, 0.765F, 1.0F, 1.0F};
    const UiColor bar{0.780F, 0.816F, 0.859F, 0.85F};
    const UiColor middleFill{0.059F, 0.082F, 0.114F, op};
    const int pick = w.Open ? w.Hover : -1;
    // The wedges (the picked one last, over its neighbours): shading, in-hand bar, icon
    for (size_t index = 0; index < w.Wedges.size(); ++index) {
        const auto& e = w.Wedges[index];
        if (static_cast<int>(index) == pick) continue;
        float r0, r1;
        WedgeRadii(e, &r0, &r1);
        const float half = e.Spacing * 0.5F - (e.Where == Ring::Inner ? kInnerGap : kOuterGap);
        const int segments = std::max(4, static_cast<int>(e.Spacing / 6.0F));
        const bool empty = e.Item == kNone;
        Sector(&out, kCentre, kCentre, r0, r1, e.Mid - half, e.Mid + half,
               empty || e.Off ? emptyFill : e.Held ? heldFill : fill, 1U, segments);
        if (e.Held) Sector(&out, kCentre, kCentre, r1 - 3.0F, r1 - 1.6F, e.Mid - half * 0.7F, e.Mid + half * 0.7F, bar, 2U, segments);
        const float rm = (r0 + r1) * 0.5F;
        Icon(&out, icons, e.Item, PX(kCentre, rm, e.Mid), PY(kCentre, rm, e.Mid), IconSide(e), 3U, e.Off);
        if (&w == &gItems && icons.has_value()) WedgeCount(&out, e, PX(kCentre, rm, e.Mid), PY(kCentre, rm, e.Mid), IconSide(e), 3U);
    }
    if (pick >= 0 && pick < static_cast<int>(w.Wedges.size())) {
        // The pick: lifted outwards, its background darker, its icon larger
        const auto& e = w.Wedges[static_cast<size_t>(pick)];
        float r0, r1;
        WedgeRadii(e, &r0, &r1);
        const float half = e.Spacing * 0.5F - (e.Where == Ring::Inner ? kInnerGap : kOuterGap);
        const float lift = e.Where == Ring::Outer ? 2.2F : 3.3F;
        const float cx = PX(kCentre, lift, e.Mid), cy = PY(kCentre, lift, e.Mid);
        const int segments = std::max(4, static_cast<int>(e.Spacing / 6.0F));
        Sector(&out, cx, cy, r0, r1, e.Mid - half, e.Mid + half, pickFill, 4U, segments);
        if (e.Held) Sector(&out, cx, cy, r1 - 3.0F, r1 - 1.6F, e.Mid - half * 0.7F, e.Mid + half * 0.7F, bar, 4U, segments);
        const float rm = (r0 + r1) * 0.5F;
        Icon(&out, icons, e.Item, PX(cx, rm, e.Mid), PY(cy, rm, e.Mid), IconSide(e) * 1.18F, 5U);
        if (&w == &gItems && icons.has_value()) WedgeCount(&out, e, PX(cx, rm, e.Mid), PY(cy, rm, e.Mid), IconSide(e) * 1.18F, 5U);
    }
    // The middle: with a pick, what letting go takes - with a count, raised over it and its bag's size
    // ("12 / 30"); the hand where it is (the line to it and its pointer)
    const bool picked = pick >= 0 && pick < static_cast<int>(w.Wedges.size());
    Sector(&out, kCentre, kCentre, 0.0F, kMidR, 0.0F, 360.0F, middleFill, 6U, 36);
    if (picked) {
        const auto& e = w.Wedges[static_cast<size_t>(pick)];
        if (&w == &gItems && e.Ammo >= 0 && icons.has_value()) {
            Icon(&out, icons, e.Item, kCentre, kCentre - 6.8F, 24.5F, 7U);
            const std::string count = std::to_string(std::min(e.Ammo, 99));
            const std::string size = e.Capacity > 0 ? " / " + std::to_string(e.Capacity) : "";
            constexpr float kCountHeight = 6.9F, kSizeHeight = 4.6F, kBottom = kCentre + 18.3F;
            const float countWidth = TextWidth(count, kCountHeight);
            const float sizeWidth = size.empty() ? 0.0F : TextWidth(size, kSizeHeight);
            const float left = kCentre - (countWidth + sizeWidth) * 0.5F;
            Figures(&out, count, left, kBottom, kCountHeight, CountInk(e.Ammo, e.Capacity), 1.0F, 7U);
            // After the count's own step, as a space
            if (!size.empty())
                Figures(&out, size, left + countWidth, kBottom, kSizeHeight, kBagSize, 1.0F, 7U);
        } else {
            Icon(&out, icons, e.Item, kCentre, kCentre, 28.0F, 7U);
        }
    }
    if (w.Open) {
        const float dx = w.HandX - kCentre, dy = w.HandY - kCentre, distance = std::hypot(dx, dy);
        if (picked && distance > kMidR + 6.0F)
            Bar(&out, kCentre + dx / distance * (kMidR + 1.5F), kCentre + dy / distance * (kMidR + 1.5F),
                w.HandX - dx / distance * 4.4F, w.HandY - dy / distance * 4.4F, 0.8F, {accent.red, accent.green, accent.blue, 0.6F}, 8U);
        Sector(&out, w.HandX, w.HandY, 3.7F, 4.4F, 0.0F, 360.0F, accent, 8U, 20);
        Sector(&out, w.HandX, w.HandY, 0.0F, 1.5F, 0.0F, 360.0F, accent, 8U, 12);
    }
    // Growing (held) or shrinking back (let go early)
    if (!w.Open) Grown(&out, w.Progress);
    return out;
}

std::vector<UiPrimitive> BuildVrArrowPicker(const std::optional<oot3d::ui::UiTextureIdentity>& icons, const VrArrowPickerState& arrows) {
    using namespace Oot3dNativeGame;
    std::vector<UiPrimitive> out;
    // The arc: its middle by the bow hand, off the canvas on the bow's side
    constexpr float kMiddleX = 293.0F, kMiddleY = 146.0F, kArc = 151.0F, kStepDegrees = 23.4F, kLean = -11.7F;
    constexpr float kDisc = 21.5F, kPicked = 26.5F;
    constexpr UiColor kGold{1.0F, 0.82F, 0.28F, 1.0F}, kDark{0.12F, 0.09F, 0.06F, 0.85F}, kShade{0.03F, 0.03F, 0.04F, 0.55F};
    const auto mirrored = [&](float x) { return arrows.RightHand ? x : 240.0F - x; };
    for (int index = 0; index < arrows.Count; ++index) {
        const float angle = Radians((static_cast<float>(index) - static_cast<float>(arrows.Count - 1) * 0.5F) * kStepDegrees + kLean);
        const float x = mirrored(kMiddleX - kArc * std::cos(angle)), y = kMiddleY + kArc * std::sin(angle);
        const uint8_t item = arrows.Items[static_cast<size_t>(index)];
        const bool off = arrows.Short[static_cast<size_t>(index)];
        if (index != arrows.Selected) {
            Sector(&out, x, y, 0.0F, kDisc, 0.0F, 360.0F, kShade, 1U, 40);
            Icon(&out, icons, item, x, y, 33.0F, 3U, off);
            continue;
        }
        const UiColor tint = item == 0x04U ? UiColor{1.0F, 0.36F, 0.20F, 1.0F} : item == 0x0CU ? UiColor{0.36F, 0.67F, 1.0F, 1.0F}
                             : item == 0x12U ? UiColor{1.0F, 0.86F, 0.27F, 1.0F} : UiColor{1.0F, 0.97F, 0.88F, 1.0F};
        for (int ring = 0; ring < 5; ++ring)
            Sector(&out, x, y, kPicked + 1.8F * static_cast<float>(ring), kPicked + 1.8F * static_cast<float>(ring + 1), 0.0F, 360.0F,
                   {tint.red, tint.green, tint.blue, 0.30F - 0.06F * static_cast<float>(ring)}, 1U, 40);
        Sector(&out, x, y, 0.0F, kPicked - 2.0F, 0.0F, 360.0F, {tint.red * 0.30F, tint.green * 0.30F, tint.blue * 0.30F, 0.75F}, 1U, 40);
        Sector(&out, x, y, kPicked - 2.8F, kPicked + 0.8F, 0.0F, 360.0F, kDark, 2U, 48);
        Sector(&out, x, y, kPicked - 2.0F, kPicked, 0.0F, 360.0F, kGold, 3U, 48);
        Icon(&out, icons, item, x, y, 41.0F, 4U);
    }
    // In and out as the wheels are, and faded with it
    if (arrows.Progress < 1.0F) {
        Grown(&out, arrows.Progress);
        for (auto& primitive : out) primitive.color.alpha *= std::clamp(arrows.Progress * 1.5F, 0.0F, 1.0F);
    }
    return out;
}

} // namespace Oot3dA32Window
