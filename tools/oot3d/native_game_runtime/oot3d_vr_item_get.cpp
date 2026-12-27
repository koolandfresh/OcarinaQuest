// VR first person: the received item in front of the head, a trade item above the dominant hand, and the Gold
// Skulltula token's message
// (oot3d_vr_item_get.h)
#include "oot3d_vr_item_get.h"

#include "oot3d_vr_camera.h"
#include "oot3d_vr_combat.h"
#include "oot3d_vr_input.h"
#include "oot3d_vr_pause.h"
#include "oot3d_vr_wheel.h"

#include "fast/vr/vr_head.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>

namespace Oot3dA32Window {
namespace {

constexpr uint32_t kPlayPointer = 0x005043E0U;      // The play state
constexpr uint32_t kPlayScene = 0x104U;             // play + : the scene number (s16)
constexpr uint32_t kPlayPlayer = 0x20ACU;           // play + : the player
constexpr uint32_t kActorFreezeTimer = 0x118U;      // actor + : updates left frozen (s16)
constexpr uint32_t kActorShapeYaw = 0xBEU;          // actor + : facing (s16, 0 faces +z)
constexpr uint32_t kPlayerExchangeItem = 0x172BU;   // player + : the item shown to someone (u8, 0: none)
constexpr uint32_t kPlayerGetItemDraw = 0x224EU;    // player + : the get-item model drawn (s16, sign aside; 0: none)
constexpr uint32_t kPlayerGetItemModels = 0x244U;   // player + : the two get-item model handles (renderer at +0x14)

// The message manager and its loaded message file (QM): +0x20 the file, +0x24 its 96-byte entries (u32 id, then per
// language slot at +0x10 + 8 x slot: u32 offset from the file's start, u32 length with the 7F 00 end)
constexpr uint32_t kMessageManager = 0x005C1878U;
constexpr uint32_t kQmMagic = 0x00004D51U;   // "QM\0\0"
constexpr uint32_t kQmEntrySize = 96U, kQmSlots = 9U;
constexpr uint16_t kTokenMessages[2] = {0x00B4U, 0x00B5U};
// Navi's hot-room message (0x3040) ends with 7F 0A 5A: the text closes by itself 90 frames after it has shown
constexpr uint8_t kSelfClosingFrames = 0x5AU;

// Where the item is held: 1.1 m ahead, a little above eye level, a comfortable distance to read it and its text at.
// Size rule: one scale for every received item, kGetItemSize times the game's own (0.175), and twice that for the
// long weapons and tools (kLargeModels below). The game draws all its get-item models at one scale over Link's head;
// At 0.735 a small item (rupee, heart, key, map, heart container) reads as large as the
// game's own size would about 1.5 m away. The long weapons and tools at 1.47 read clearly larger than the small items
// and still stay whole above the text box.
constexpr float kAheadMetres = 1.1F;
constexpr float kAboveEyesMetres = 0.10F;
constexpr float kGetItemSize = 0.735F;
// Tests: TRIAEVUM_VR_ITEM_GET_SIZE=<times the game's size> - every received item at that one size instead
float TestItemSize() {
    static const float size = [] {
        const char *value = std::getenv("TRIAEVUM_VR_ITEM_GET_SIZE");
        return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
    }();
    return size;
}
// The get-item text box, placed with the item (Fast::Vr::SetItemGetPanel): its top centre on the HUD panel's 400x240
// canvas (the game's box spans about x 110..290, y 141..186), and how far below the item's centre its top edge is -
// below the largest models, with room to spare
constexpr float kTextBoxTop[2] = {200.0F, 141.0F};
constexpr float kTextBoxBelowItem = 0.30F;   // Vertical offset below the item, in radians.
// Where a trade item is shown: above the dominant hand's grip, sized in metres against the hand (about a hand's
// width across) rather than as a share of the game's size, which follows the world's scale
constexpr float kAboveHandMetres = 0.10F;
constexpr float kTradeItemMetres = 0.095F;
// The models' largest extent at the game's size (0.175), game units, by the exchange item (player +0x172B), measured
// in the eyes' pictures; the others take kTradeModelUnits
struct TradeModel {
    uint8_t Exchange;
    float Units;
};
constexpr TradeModel kTradeModels[] = {
    {0x01U, 10.0F},   // Zelda's Letter
    {0x02U, 14.5F},   // the Weird Egg in its nest
    {0x03U, 11.5F},   // the Chicken
};
constexpr float kTradeModelUnits = 12.0F;

constexpr float kPi = 3.14159265358979F;

// TRIAEVUM_VR_TOKEN_GAME=1: the token's message as the game has it (Link frozen, A to close), for comparisons.
// By default the message closes automatically and Link can move.
// While messages allow movement, oot3d_vr_input.cpp interprets stick input
// relative to the player's facing direction.
bool TokenAsGame() {
    static const bool game = [] {
        const bool asGame = std::getenv("TRIAEVUM_VR_TOKEN_GAME") != nullptr;
        std::fprintf(stderr, "TRIAEVUM_VR gold skulltula token: %s\n",
                     asGame ? "the game's message (Link frozen, A to close)" : "the message closes by itself, Link walks on");
        return asGame;
    }();
    return game;
}

bool Trace() {
    static const bool trace = std::getenv("TRIAEVUM_VR_ITEM_GET_TRACE") != nullptr;
    return trace;
}

// The heading the item is held along: captured as it first shows (the way the head faces, level) and kept while
// the head looks round, as Majora's Mask VR keeps its reward's; the eyes' movement is still followed.
// The heading is kept in the room's (LOCAL) frame, so that the item and the text box placed from it stay together.
struct HeldView {
    bool Anchored = false;
    int16_t Item = 0, Scene = -1;
    uint32_t Player = 0U;
    float X = 0.0F, Z = -1.0F;   // LOCAL, level
};
HeldView gView;
bool gModelsShown = false;
// A received item placed ahead this frame: its models drawn at ReceivedItemSize() times the game's size (kGetItemDrawModel)
bool gReceivedShown = false;
// Large items: the long weapons and tools, by the get-item model drawn (player +0x224E, the game's draw id), are
// drawn kLargeItemFactor times the size rule's scale so they read larger than the small pickups. A list rather than the
// models' bounds: the CMB vertex bounds do not follow the size on screen (the green rupee's box, 79 units, is longer
// than the Megaton Hammer's, 66; the Dungeon Map's 56 and the Kokiri Sword's 54 sit between).
constexpr float kLargeItemFactor = 2.0F;
constexpr int16_t kLargeModels[] = {
    45,    // Hookshot
    46,    // Longshot
    53,    // Fairy Bow
    65,    // Megaton Hammer
    67,    // Giant's Knife (get item 0x28)
    116,   // Kokiri Sword
    140,   // Biggoron's Sword
};
bool gLargeItem = false;   // The item held now is one of kLargeModels
// The received item's scale against the game's size: the size rule's, doubled for a large item
float ReceivedItemSize() {
    if (TestItemSize() > 0.0F) return TestItemSize();
    return kGetItemSize * (gLargeItem ? kLargeItemFactor : 1.0F);
}
bool gPanelPlaced = false;   // The HUD panel placed with it (Fast::Vr::SetItemGetPanel)

void PlacePanel(bool on, float pitch = 0.0F) {
    if (!on && !gPanelPlaced) return;
    Fast::Vr::ItemGetPanelAnchor anchor;
    anchor.On = on;
    anchor.Heading[0] = gView.X, anchor.Heading[1] = gView.Z;
    anchor.Pitch = pitch;
    anchor.Distance = kAheadMetres;
    anchor.Box[0] = kTextBoxTop[0], anchor.Box[1] = kTextBoxTop[1];
    Fast::Vr::SetItemGetPanel(anchor);
    gPanelPlaced = on;
}
// A trade item placed above the hand this frame: its models drawn smaller (kGetItemDrawModel)
bool gTradeShown = false;

// The freeze timer En_Si gives Link with its message, put back as it was before the action ran
struct FreezeKeep {
    uint32_t Player = 0U;
    int16_t Before = 0;
    bool Valid = false;
};
FreezeKeep gFreeze;

// The get-item models' renderers, kept in the eyes' pictures
void KeepModelsShown(uint32_t player, oot3d::recomp::a32::MemoryBus &memory, uint64_t renderers[2]) {
    for (uint32_t slot = 0U; slot < 2U; ++slot) {
        uint32_t handle = 0U, renderer = 0U;
        renderers[slot] = 0U;
        if (memory.Read32(player + kPlayerGetItemModels + slot * 4U, &handle) && handle != 0U &&
            memory.Read32(handle + 0x14U, &renderer))
            renderers[slot] = renderer;
    }
    Fast::Vr::SetPlayerGetItemModels(renderers[0], renderers[1]);
    gModelsShown = true;
}

// The trade item shown this frame (player +0x172B)
uint8_t gTradeExchange = 0U;

// A trade item's scale against the game's size: kTradeItemMetres across at the world's scale.
// Tests: TRIAEVUM_VR_TRADE_ITEM_SIZE=<share> - a fixed share of the game's size instead
float TradeItemSize() {
    static const float fixed = [] {
        const char *value = std::getenv("TRIAEVUM_VR_TRADE_ITEM_SIZE");
        return value != nullptr ? std::strtof(value, nullptr) : 0.0F;
    }();
    if (fixed > 0.0F) return fixed;
    float units = kTradeModelUnits;
    for (const TradeModel &model : kTradeModels)
        if (model.Exchange == gTradeExchange) units = model.Units;
    return kTradeItemMetres * std::max(1.0F, Fast::Vr::UnitsPerMetre()) / units;
}

// The spell in hand's crystal (oot3d_vr_item_get.h). The place the game keeps for the one item it shows, in the player:
// its file's size (0: none), the request reading it (0: none), where it is read to, and whether it is still to be made
// into models; and the game's functions for it, as Player's own code uses them for an item to receive.
constexpr uint32_t kShownFile = 0x1CCU, kShownRequest = 0x1D0U, kShownBuffer = 0x24CU, kShownLoading = 0x250U;
constexpr uint32_t kReleaseShown = 0x00346FB0U;   // (its place): what was there let go
constexpr uint32_t kFileSize = 0x00324FD0U;       // (its name) -> its size
constexpr uint32_t kFilePath = 0x00324F44U;       // (out, its name, characters at most): the name in 16-bit characters
constexpr uint32_t kFileRequest = 0x00324EACU;    // (path, to, size, 0; 0 on the stack) -> the request, 0 when refused
constexpr uint32_t kFilePathCharacters = 0x106U;
constexpr uint32_t kObjectFiles = 0x0053CCF4U, kObjectFileStep = 0x44U, kObjectFileSize = 0x40U;   // name, then size
constexpr uint32_t kSpellObject = 349U;   // zelda_gi_goddess: the three crystals
constexpr float kSpellModelHeight = 76.0F;   // from tip to tip, the model's units
constexpr uint32_t kSaveLinkAge = 0x00587958U + 0x04U;   // 0 an adult, else a child
struct SpellModel {
    uint8_t Item;
    int16_t Draw;   // the get-item model drawn (player +0x224E)
};
constexpr SpellModel kSpellModels[] = {
    {0x05U, 100},   // Din's Fire
    {0x0DU, 101},   // Farore's Wind
    {0x13U, 102},   // Nayru's Love
};
struct SpellCrystal {
    uint8_t Item = 0xFFU;       // the spell whose crystal the game's place holds (0xFF: not ours)
    int16_t Draw = 0;
    uint32_t Player = 0U, Size = 0U, Request = 0U;
    uint32_t Models[2] = {};    // their handles once made
    bool Made = false;
    bool Told = false;          // the game told to draw it (player +0x224E) and not come to it yet
    float Matrix[12] = {};      // where it is held
    std::chrono::steady_clock::time_point Drawn{}, Next{};
};
SpellCrystal gSpell;
bool gSpellShown = false;   // The item placed this frame is the crystal (kGetItemDrawModel)

bool SpellTrace() {
    static const bool trace = std::getenv("TRIAEVUM_VR_SPELL_TRACE") != nullptr;
    return trace;
}

// How the crystal is held: along the fist as a sword's hilt is (the hand bone's x, toward the thumb), its lower end in the
// closed hand and the rest standing out of it. The place of its middle and its height, in the bone's own units: it is as
// large as the hand is, whatever size the hands are set to. The fist's upper side is at x 299 of a child's, 313 of an adult's,
// and a child's is the narrower, nearer its fingers (the lower z).
struct SpellHold {
    float At[2][3] = {{385.0F, 290.0F, -115.0F}, {400.0F, 420.0F, -40.0F}};   // a child's hand, an adult's
    float Height[2] = {420.0F, 460.0F};
};
const SpellHold &SpellHeld() {
    // Tests: TRIAEVUM_VR_SPELL_HOLD="x,y,z,height" - for both
    static const SpellHold hold = [] {
        SpellHold out;
        float v[4];
        if (const char *value = std::getenv("TRIAEVUM_VR_SPELL_HOLD");
            value != nullptr && std::sscanf(value, "%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3]) == 4) {
            for (auto &at : out.At)
                for (int axis = 0; axis < 3; ++axis) at[axis] = v[axis];
            out.Height[0] = out.Height[1] = v[3];
        }
        return out;
    }();
    return hold;
}

// The crystal's whole matrix from the hand's: its length along the fist, turned with it (never mirrored, as a hand is that
// holds with the other controller)
bool HoldSpellCrystal(const float hand[12], bool child, float out[12]) {
    const SpellHold &hold = SpellHeld();
    const float *at = hold.At[child ? 0 : 1];
    float along[3], ahead[3];
    float x = 0.0F, y = 0.0F;
    for (int row = 0; row < 3; ++row) along[row] = hand[row * 4], ahead[row] = hand[row * 4 + 1], x += along[row] * along[row], y += ahead[row] * ahead[row];
    x = std::sqrt(x), y = std::sqrt(y);
    if (!(x > 1.0e-6F) || !(y > 1.0e-6F)) return false;
    for (int row = 0; row < 3; ++row) along[row] /= x, ahead[row] /= y;
    const float side[3] = {ahead[1] * along[2] - ahead[2] * along[1], ahead[2] * along[0] - ahead[0] * along[2],
                           ahead[0] * along[1] - ahead[1] * along[0]};
    const float scale = hold.Height[child ? 0 : 1] * x / kSpellModelHeight;
    for (int row = 0; row < 3; ++row) {
        out[row * 4] = ahead[row] * scale, out[row * 4 + 1] = along[row] * scale, out[row * 4 + 2] = side[row] * scale;
        out[row * 4 + 3] = hand[row * 4 + 3] + hand[row * 4] * at[0] + hand[row * 4 + 1] * at[1] + hand[row * 4 + 2] * at[2];
        if (!std::isfinite(out[row * 4 + 3])) return false;
    }
    return true;
}

// The game about to draw the crystal
void PlaceSpellCrystal(oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory, uint32_t player) {
    gSpell.Told = false;
    (void)memory.Write16(player + kPlayerGetItemDraw, 0U);   // Read by now: nothing else of the game's is to meet it
    state.vfp[18] = std::bit_cast<uint32_t>(gSpell.Matrix[3]);   // (the light it is drawn in is taken from here)
    state.vfp[20] = std::bit_cast<uint32_t>(gSpell.Matrix[7]);
    state.vfp[19] = std::bit_cast<uint32_t>(gSpell.Matrix[11]);
    gSpellShown = true;
    gSpell.Drawn = std::chrono::steady_clock::now();
    uint64_t renderers[2];
    KeepModelsShown(player, memory, renderers);
    if (static uint32_t placed = 0U; SpellTrace() && (placed++ % 30U) == 0U)
        std::fprintf(stderr, "TRIAEVUM_VR spell 0x%02X: crystal %d in the hand at %.1f %.1f %.1f, %.3f m tall (renderers %08llX %08llX)\n", gSpell.Item,
                     gSpell.Draw, gSpell.Matrix[3], gSpell.Matrix[7], gSpell.Matrix[11],
                     kSpellModelHeight * std::hypot(gSpell.Matrix[1], gSpell.Matrix[5], gSpell.Matrix[9]) /
                         std::max(1.0F, Fast::Vr::UnitsPerMetre()),
                     static_cast<unsigned long long>(renderers[0]), static_cast<unsigned long long>(renderers[1]));
}

// A trade item: just above the dominant hand's grip (world up), following it. False: the hand is not tracked.
bool PlaceTradeItem(oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory, uint32_t player,
                    uint8_t exchange) {
    const int hand = Fast::Vr::DominantHand();
    Fast::Vr::HandSample sample;
    float palm[3];
    if (!Fast::Vr::LatestHand(hand, &sample) || !sample.Valid || !VrTrackingPointToWorld(sample.Grip.Position, palm))
        return false;
    const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
    const float at[3] = {palm[0], palm[1] + kAboveHandMetres * units, palm[2]};
    state.vfp[18] = std::bit_cast<uint32_t>(at[0]);
    state.vfp[20] = std::bit_cast<uint32_t>(at[1]);
    state.vfp[19] = std::bit_cast<uint32_t>(at[2]);
    gView.Anchored = false;
    gTradeShown = true;
    gTradeExchange = exchange;
    uint64_t renderers[2];
    KeepModelsShown(player, memory, renderers);
    if (Trace()) {
        static uint32_t placed = 0U;
        Fast::Vr::HeadState head;
        float eye[3] = {at[0], at[1], at[2]};
        if (Fast::Vr::LatestHead(&head)) (void)VrTrackingPointToWorld(head.Head.Position, eye);
        if ((placed++ % 30U) == 0U)
            std::fprintf(stderr, "TRIAEVUM_VR trade item 0x%02X: above the %s hand at %.0f %.0f %.0f, %.2f m from the eyes, "
                                 "x%.3f of the game's size (%.1f units a metre) (renderers %08llX %08llX)\n",
                         exchange, hand == Fast::Vr::kLeftHand ? "left" : "right", at[0], at[1], at[2],
                         std::hypot(at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]) / units, TradeItemSize(),
                         static_cast<double>(units), static_cast<unsigned long long>(renderers[0]),
                         static_cast<unsigned long long>(renderers[1]));
    }
    return true;
}

void PlaceGetItem(oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    const uint32_t play = state.r[5], player = state.r[7];
    gTradeShown = false;
    gReceivedShown = false;
    gSpellShown = false;
    if (gSpell.Told && player == gSpell.Player) {
        PlaceSpellCrystal(state, memory, player);
        return;
    }
    float stick[4];
    if (play == 0U || player == 0U || !VrFirstPersonStick(stick) || Fast::Vr::GameCinema() || VrCutsceneCamera()) {
        gView.Anchored = false;
        PlacePanel(false);
        return;
    }
    uint8_t exchange = 0U;
    uint16_t item = 0U, scene = 0xFFFFU;
    if (!memory.Read8(player + kPlayerExchangeItem, &exchange) || !memory.Read16(player + kPlayerGetItemDraw, &item) ||
        item == 0U)
        return;
    // An item shown to someone: above the hand (untracked: ahead of the eyes, as a received item)
    if (exchange != 0U && PlaceTradeItem(state, memory, player, exchange)) {
        PlacePanel(false);
        return;
    }
    (void)memory.Read16(play + kPlayScene, &scene);
    Fast::Vr::HeadState head;
    float eye[3];
    if (!Fast::Vr::LatestHead(&head) || !VrTrackingPointToWorld(head.Head.Position, eye)) return;
    const auto drawn = static_cast<int16_t>(item);
    if (!gView.Anchored || gView.Item != drawn || gView.Scene != static_cast<int16_t>(scene) || gView.Player != player) {
        const float back[3] = {0.0F, 0.0F, -1.0F};
        float look[3];
        Fast::Vr::Rotate(head.Head.Orientation, back, look);
        float x = look[0], z = look[2];
        float level = std::hypot(x, z);
        if (!(level > 1.0e-3F)) {   // Looking straight up or down: Link's facing, taken into the room's frame
            uint16_t yaw = 0U;
            (void)memory.Read16(player + kActorShapeYaw, &yaw);
            const float angle = static_cast<float>(static_cast<int16_t>(yaw)) * (kPi / 32768.0F);
            const float ahead[3] = {eye[0] + std::sin(angle) * 100.0F, eye[1], eye[2] + std::cos(angle) * 100.0F};
            float from[3], to[3];
            x = 0.0F, z = -1.0F;
            if (VrWorldPointToTracking(eye, from) && VrWorldPointToTracking(ahead, to)) x = to[0] - from[0], z = to[2] - from[2];
            level = std::hypot(x, z);
            if (!(level > 1.0e-6F)) x = 0.0F, z = -1.0F, level = 1.0F;
        }
        gView = {true, drawn, static_cast<int16_t>(scene), player, x / level, z / level};
        gLargeItem = std::find(std::begin(kLargeModels), std::end(kLargeModels), drawn) != std::end(kLargeModels);
        std::fprintf(stderr, "TRIAEVUM_VR item get: model %d, %s item, x%.3f of the game's size\n", drawn,
                     gLargeItem ? "a large" : "a small", ReceivedItemSize());
        // Tests: TRIAEVUM_VR_TEST_DUMP_ITEM_GET=<seconds> - the numbered picture dumps begin that long after the
        // first item get shows
        static bool dumpsSet = false;
        if (const char *after = std::getenv("TRIAEVUM_VR_TEST_DUMP_ITEM_GET"); after != nullptr && !dumpsSet) {
            Fast::Vr::HandSample clock;
            if (Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock)) {
                dumpsSet = true;
                Fast::Vr::DumpPicturesFrom(static_cast<float>(clock.Time) + std::strtof(after, nullptr));
            }
        }
        if (Trace())
            std::fprintf(stderr, "TRIAEVUM_VR item get: model %d held ahead of the eyes (room heading %.2f %.2f), was at %.0f %.0f %.0f\n",
                         drawn, gView.X, gView.Z, std::bit_cast<float>(state.vfp[18]), std::bit_cast<float>(state.vfp[20]),
                         std::bit_cast<float>(state.vfp[19]));
    }
    // The room's heading in the world, level
    const float roomHeading[3] = {gView.X, 0.0F, gView.Z};
    float heading[3] = {0.0F, 0.0F, 0.0F};
    if (!VrTrackingDirectionToWorld(roomHeading, heading)) return;
    const float level = std::hypot(heading[0], heading[2]);
    if (!(level > 1.0e-4F)) return;
    heading[0] /= level, heading[2] /= level;
    const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
    const float at[3] = {eye[0] + heading[0] * kAheadMetres * units, eye[1] + kAboveEyesMetres * units,
                         eye[2] + heading[2] * kAheadMetres * units};
    gReceivedShown = true;
    // The text box's top edge below the item, from the same heading
    const float boxPitch = kTextBoxBelowItem - std::atan2(kAboveEyesMetres, kAheadMetres);
    PlacePanel(true, boxPitch);
    state.vfp[18] = std::bit_cast<uint32_t>(at[0]);
    state.vfp[20] = std::bit_cast<uint32_t>(at[1]);
    state.vfp[19] = std::bit_cast<uint32_t>(at[2]);
    // Its draws kept in the eyes' pictures
    uint64_t renderers[2];
    KeepModelsShown(player, memory, renderers);
    if (Trace()) {
        static uint32_t placed = 0U;
        if ((placed++ % 30U) == 0U) {
            // The text box's top centre as the panel is placed for the eyes now (room frame), against the item's
            // direction: both from the same heading
            Fast::Vr::ItemGetPanelAnchor anchor;
            (void)Fast::Vr::ItemGetPanel(&anchor);
            const auto &settings = Fast::Vr::CurrentSettings();
            const float hudSize[2] = {settings.HudWidth, settings.HudWidth * 0.6F};
            Fast::Vr::Pose pose;
            float size[2];
            Fast::Vr::ItemGetPanelPose(anchor, head.Head.Position, hudSize, &pose, size);
            const float boxOnQuad[3] = {(anchor.Box[0] / 400.0F - 0.5F) * size[0], (0.5F - anchor.Box[1] / 240.0F) * size[1], 0.0F};
            float boxAt[3];
            Fast::Vr::Rotate(pose.Orientation, boxOnQuad, boxAt);
            float toBox[3];
            for (int axis = 0; axis < 3; ++axis) toBox[axis] = pose.Position[axis] + boxAt[axis] - head.Head.Position[axis];
            const float boxDown = std::atan2(-toBox[1], std::hypot(toBox[0], toBox[2])) * 180.0F / kPi;
            const float boxYaw = std::atan2(toBox[0], -toBox[2]) * 180.0F / kPi, itemYaw = std::atan2(gView.X, -gView.Z) * 180.0F / kPi;
            std::fprintf(stderr, "TRIAEVUM_VR item get: model %d at %.0f %.0f %.0f, eyes at %.0f %.0f %.0f, %.2f m ahead at x%.2f "
                         "(renderers %08llX %08llX); item %.1f deg above level, room heading %.1f deg; text box top %.1f deg "
                         "below, %.1f deg, %.2f m away, the panel %.2f x %.2f m\n",
                         drawn, at[0], at[1], at[2], eye[0], eye[1], eye[2], kAheadMetres, ReceivedItemSize(),
                         static_cast<unsigned long long>(renderers[0]), static_cast<unsigned long long>(renderers[1]),
                         std::atan2(kAboveEyesMetres, kAheadMetres) * 180.0F / kPi, itemYaw, boxDown, boxYaw,
                         std::sqrt(toBox[0] * toBox[0] + toBox[1] * toBox[1] + toBox[2] * toBox[2]), size[0], size[1]);
        }
    }
}

void NoteFreeze(uint32_t play, oot3d::recomp::a32::MemoryBus &memory) {
    gFreeze = {};
    uint32_t player = 0U;
    uint16_t timer = 0U;
    if (play != 0U && memory.Read32(play + kPlayPlayer, &player) && player != 0U &&
        memory.Read16(player + kActorFreezeTimer, &timer))
        gFreeze = {player, static_cast<int16_t>(timer), true};
}

void RestoreFreeze(uint32_t player, oot3d::recomp::a32::MemoryBus &memory) {
    if (!gFreeze.Valid || player == 0U || player != gFreeze.Player) return;
    gFreeze.Valid = false;
    uint16_t timer = 0U;
    if (!memory.Read16(player + kActorFreezeTimer, &timer) || static_cast<int16_t>(timer) == gFreeze.Before) return;
    (void)memory.Write16(player + kActorFreezeTimer, static_cast<uint16_t>(gFreeze.Before));
    static int reported = 0;
    if (reported++ == 0 || (Trace() && reported % 30 == 0)) {
        std::fprintf(stderr, "TRIAEVUM_VR gold skulltula token: Link not frozen by its message (timer %d kept at %d)\n",
                     static_cast<int16_t>(timer), gFreeze.Before);
    }
}

// The token's message given Navi's closing code: its last bytes 7F 05 7F 00 become 7F 0A 5A 7F 00 (the end of the
// quick-text run gives way to the closing code, which ends the text), in the string's alignment padding, and its
// length is raised by one. Each language's string is changed only when it ends as expected and has the room; the
// file is loaded once, and is checked again every second in case it is loaded anew.
void PatchTokenMessage(oot3d::recomp::a32::MemoryBus &memory) {
    static uint32_t checkedFile = 0U;
    static int wait = 0;
    uint32_t file = 0U, entries = 0U, magic = 0U, count = 0U;
    if (!memory.Read32(kMessageManager + 0x20U, &file) || !memory.Read32(kMessageManager + 0x24U, &entries) ||
        file == 0U || entries == 0U)
        return;
    if (file == checkedFile && --wait > 0) return;
    checkedFile = file;
    wait = 30;
    if (!memory.Read32(file, &magic) || magic != kQmMagic || !memory.Read32(file + 8U, &count) || count == 0U ||
        count > 0x10000U)
        return;
    for (const uint16_t id : kTokenMessages) {
        // The entries are sorted by id
        uint32_t low = 0U, high = count, entry = 0U;
        while (low < high) {
            const uint32_t middle = (low + high) / 2U;
            uint32_t at = 0U;
            if (!memory.Read32(entries + middle * kQmEntrySize, &at)) return;
            if (at == id) {
                entry = entries + middle * kQmEntrySize;
                break;
            }
            if (at < id) low = middle + 1U;
            else high = middle;
        }
        if (entry == 0U) continue;
        for (uint32_t slot = 0U; slot < kQmSlots; ++slot) {
            uint32_t offset = 0U, length = 0U;
            if (!memory.Read32(entry + 0x10U + slot * 8U, &offset) || !memory.Read32(entry + 0x14U + slot * 8U, &length) ||
                offset == 0U || length < 6U)
                continue;
            const uint32_t text = file + offset;
            uint8_t tail[6] = {};
            for (uint32_t i = 0U; i < 6U; ++i) (void)memory.Read8(text + length - 5U + i, &tail[i]);
            // Already closing by itself: 7F 0A 5A 7F 00
            if (tail[0] == 0x7FU && tail[1] == 0x0AU && tail[3] == 0x7FU && tail[4] == 0x00U) continue;
            const bool expected = tail[1] == 0x7FU && tail[2] == 0x05U && tail[3] == 0x7FU && tail[4] == 0x00U &&
                                  tail[5] == 0x00U && ((offset + length) & 3U) != 0U;
            if (!expected) {
                static int reported = 0;
                if (reported++ < 4)
                    std::fprintf(stderr, "TRIAEVUM_VR gold skulltula token: message 0x%X slot %u left as it is (it does not "
                                 "end as expected)\n", id, slot);
                continue;
            }
            const uint8_t ending[5] = {0x7FU, 0x0AU, kSelfClosingFrames, 0x7FU, 0x00U};
            for (uint32_t i = 0U; i < 5U; ++i) (void)memory.Write8(text + length - 4U + i, ending[i]);
            (void)memory.Write32(entry + 0x14U + slot * 8U, length + 1U);
            if (Trace() || slot == 2U)
                std::fprintf(stderr, "TRIAEVUM_VR gold skulltula token: message 0x%X slot %u closes by itself after %u frames\n",
                             id, slot, kSelfClosingFrames);
        }
    }
}

// Only contribute contact to the game's existing checks. Never give items, change a save flag or set actor.parent:
// EnItem00 checks the real parent again to tell an accepted get-item offer from a pending one.
constexpr uint32_t kDropRangeReturn = 0x0022B958U; // EnItem00_Update: failed body range, after Actor_HasParent
constexpr uint32_t kDropOffer = 0x003724DCU;       // OfferGetItem: only EnItem00's call via 0x346778
constexpr uint32_t kTokenReady = 0x003ADD30U;      // En_Si: after the grappling and busy checks, before OC

constexpr uint32_t kRefillDraw = 0x0022B6FCU;  // EnItem00_Draw, after copying the actor matrix to the model
constexpr uint32_t kRefillCollected = 0x002B175CU;
constexpr uint32_t kKingZoraOnScreen = 0x001B6904U;      // En_Kz's update (r4): his place on the top screen worked out (s16 x sp +8, y sp +4)
constexpr uint32_t kSilverRupeeDraw = 0x002692D8U;       // En_G_Switch's draw, after copying its matrix (sp +4)
constexpr uint32_t kSilverRupeeCollected = 0x001745ACU;  // its action from the touch until it goes

bool RefillType(uint16_t type) {
    return type <= 5U || (type >= 8U && type <= 0x10U) || type == 0x13U || type == 0x14U;
}

// Where a refill rises as it is collected: above the dominant hand, the same world-up offset as a trade item's,
// independent of wrist roll. Never a stale pose or the other controller if tracking drops.
bool AboveDominantHand(float target[3]) {
    float stick[4];
    if (!VrFirstPersonStick(stick) || Fast::Vr::GameCinema() || VrCutsceneCamera()) return false;
    Fast::Vr::HandSample hand;
    if (!Fast::Vr::LatestHand(Fast::Vr::DominantHand(), &hand) || !hand.Valid ||
        !VrTrackingPointToWorld(hand.Grip.Position, target)) return false;
    target[1] += kAboveHandMetres * std::max(1.0F, Fast::Vr::UnitsPerMetre());
    return true;
}

// A rupee's share of its matrix's size there: the large ones use the same mesh at up to three times the usual scale.
float RupeeScale(const float m[12]) {
    const float height = std::hypot(m[1], m[5], m[9]);
    return Fast::Vr::UnitsPerMetre() * 0.005F * (height > 0.018F ? 0.018F / height : 1.0F);
}

// King Zora speaks to Link, and takes the letter, only while he is on the top screen (x -30 to 360, y -10 to 240): the game's
// view from behind Link always has him there. In first person he counts as on it for as long as the head is turned to him, 45
// degrees to either side as that screen shows, however far up or down it looks. How near and where Link stands stay his own test.
void SeeKingZora(oot3d::recomp::a32::MemoryBus &memory, uint32_t actor, uint32_t place) {
    uint16_t x = 0U, y = 0U;
    uint32_t at[2] = {};
    Fast::Vr::HeadState head;
    float eye[3], ahead[3], look[3], crown[3], toward[3];
    if (!memory.Read16(place + 4U, &x) || !memory.Read16(place, &y)) return;
    const int screenX = static_cast<int16_t>(x), screenY = static_cast<int16_t>(y);
    if ((screenX >= -30 && screenX <= 360 && screenY >= -10 && screenY <= 240) || Fast::Vr::GameCinema() || VrCutsceneCamera() ||
        !memory.Read32(actor + 0x28U, &at[0]) || !memory.Read32(actor + 0x30U, &at[1]) || !Fast::Vr::LatestHead(&head) ||
        !VrTrackingPointToWorld(head.Head.Position, eye))
        return;
    // Which way the head is turned, level: the way it looks and, the further it tips over, the way its crown points
    constexpr float kLook[3] = {0.0F, 0.0F, -1.0F}, kCrown[3] = {0.0F, 1.0F, 0.0F};
    Fast::Vr::Rotate(head.Head.Orientation, kLook, look);
    Fast::Vr::Rotate(head.Head.Orientation, kCrown, crown);
    for (int axis = 0; axis < 3; ++axis)
        ahead[axis] = head.Head.Position[axis] + (axis == 1 ? 0.0F : look[axis] - look[1] * crown[axis]);
    if (!VrTrackingPointToWorld(ahead, toward)) return;
    const float turnX = toward[0] - eye[0], turnZ = toward[2] - eye[2];
    const float toX = std::bit_cast<float>(at[0]) - eye[0], toZ = std::bit_cast<float>(at[1]) - eye[2];
    const bool turned = turnX * toX + turnZ * toZ > std::fabs(turnX * toZ - turnZ * toX);
    if (static int told = -1; Trace() && told != static_cast<int>(turned)) {
        told = static_cast<int>(turned);
        std::fprintf(stderr, "TRIAEVUM_VR King Zora off the screen at %d %d, the head %s him\n", screenX, screenY,
                     turned ? "turned to" : "turned away from");
    }
    if (!turned) return;
    (void)memory.Write16(place + 4U, 200U);
    (void)memory.Write16(place, 120U);
}

// A silver rupee just collected (a switch's, not a drop: En_G_Switch, type 1): the game shows it above Link for its last
// frames. Only the matrix it is about to be drawn with is changed.
void PlaceSilverRupee(oot3d::recomp::a32::MemoryBus &memory, uint32_t actor, uint32_t matrix) {
    uint32_t action = 0U;
    uint16_t type = 0U, timer = 0U;
    float target[3], m[12];
    if (!memory.Read32(actor + 0x1A4U, &action) || action != kSilverRupeeCollected || !memory.Read16(actor + 0x1A8U, &type) ||
        type != 1U || !memory.Read16(actor + 0x1AEU, &timer) || timer == 0U || !AboveDominantHand(target))
        return;
    for (uint32_t i = 0U; i < 12U; ++i) {
        uint32_t bits = 0U;
        if (!memory.Read32(matrix + i * 4U, &bits)) return;
        m[i] = std::bit_cast<float>(bits);
        if (!std::isfinite(m[i])) return;
    }
    const float scale = RupeeScale(m);
    if (Trace())
        std::fprintf(stderr, "TRIAEVUM_VR silver rupee timer %u size %.4f scale %.3f pos %.1f %.1f %.1f target %.1f %.1f %.1f\n", timer,
                     std::hypot(m[1], m[5], m[9]), scale, m[3], m[7], m[11], target[0], target[1], target[2]);
    for (uint32_t i = 0U; i < 12U; ++i)
        (void)memory.Write32(matrix + i * 4U, std::bit_cast<uint32_t>(i % 4U == 3U ? target[i / 4U] : m[i] * scale));
}

// Only change the model copy. The native pickup position, lifetime, award
// and collision stay intact, and the next draw starts from a fresh matrix.
void PlaceRefill(oot3d::recomp::a32::MemoryBus &memory, uint32_t actor) {
    uint32_t action, model;
    uint16_t type, pending, timer;
    if (!memory.Read32(actor + 0x1A4U, &action) || action != kRefillCollected ||
        !memory.Read16(actor + 0x1CU, &type) || !RefillType(type) ||
        !memory.Read16(actor + 0x1AAU, &pending) || pending ||
        !memory.Read16(actor + 0x1B2U, &timer) || !timer ||
        !memory.Read32(actor + 0x210U, &model) || !model) return;

    float target[3];
    if (!AboveDominantHand(target)) return;

    float m[12];
    for (uint32_t i = 0; i < 12; ++i) {
        uint32_t bits;
        if (!memory.Read32(model + 0x7CU + i * 4U, &bits)) return;
        m[i] = std::bit_cast<float>(bits);
        if (!std::isfinite(m[i])) return;
    }
    const bool rupee = type <= 2U || type == 0x13U || type == 0x14U;
    const float scale = rupee ? RupeeScale(m) : Fast::Vr::UnitsPerMetre() * 0.005F;
    if (Trace() && timer == 15U) std::fprintf(stderr, "TRIAEVUM_VR refill %02X timer %u scale %.3f original %.3f %.3f %.3f pos %.1f %.1f %.1f target %.1f %.1f %.1f\n",
                               type, timer, scale, m[0], m[5], m[10], m[3], m[7], m[11], target[0], target[1], target[2]);
    for (uint32_t i = 0; i < 12; ++i) {
        const float value = i % 4 == 3 ? target[i / 4] : m[i] * scale;
        (void)memory.Write32(model + 0x7CU + i * 4U, std::bit_cast<uint32_t>(value));
    }
}

bool LooseRefill(oot3d::recomp::a32::MemoryBus &memory, uint32_t actor, uint16_t type, uint32_t action) {
    // Rupees (including the trials' 0x13), hearts, bombs, arrows, nuts, sticks, magic and seeds.
    // No keys, heart pieces, containers or equipment. Init already separated the scene flag from the type.
    if (!RefillType(type)) return false;
    // The resting, falling and bouncing actions only. Excludes scripted rewards and the pickup animation.
    if (action != 0x004C02E8U && action != 0x004BD9E8U && action != 0x004C2B14U) return false;
    uint32_t model = 0U;
    uint16_t timer = 0U;
    uint8_t hidden = 0U;
    return memory.Read16(actor + 0x1ACU, &timer) && static_cast<int16_t>(timer) <= 0 &&
           memory.Read32(actor + 0x210U, &model) && model != 0U && memory.Read8(actor + 0x214U, &hidden) && hidden == 0U;
}

void TouchPickup(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    const bool token = pc == kTokenReady, offer = pc == kDropOffer;
    // The return values here are "player busy" for En_Si and "has parent" for EnItem00. Leave both alone.
    if (offer ? state.r[14] != 0x0022BB68U : state.r[0] != 0U) return;
    const uint32_t actor = offer ? state.r[0] : state.r[token ? 4 : 5];
    const uint32_t play = offer ? state.r[1] : state.r[token ? 5 : 4];
    if (!actor || !play || !Fast::Vr::Running()) return;

    uint32_t xzBits = 0U, yBits = 0U;
    if (!memory.Read32(actor + 0x98U, &xzBits) || !memory.Read32(actor + 0x9CU, &yBits)) return;
    const float xz = std::bit_cast<float>(xzBits), dy = std::abs(std::bit_cast<float>(yBits));
    const float units = std::max(1.0F, Fast::Vr::UnitsPerMetre());
    const float reach = 0.14F * units + 8.0F;
    const float limit = 2.0F * units + reach;
    if (!(xz >= 0.0F && xz <= limit && dy <= limit)) return;

    float stick[4];
    if (!VrFirstPersonStick(stick) || Fast::Vr::GameCinema() || VrStoryCutscene() || VrWheelContextBlocked() ||
        VrWheel().Open || VrPauseOpen() || VrGamePausePage() >= 0 || VrHandAtWrist()) return;
    uint32_t current = 0U, player = 0U, flags = 0U, held = 0U, textbox = 0U;
    uint8_t pending = 0U;
    if (!memory.Read32(kPlayPointer, &current) || current != play ||
        !memory.Read32(play + kPlayPlayer, &player) || !player || (token && player != state.r[6]) ||
        !memory.Read32(player + 0x1710U, &flags) || (flags & 0x20000CC0U) != 0U ||
        !memory.Read32(player + 0x1224U, &held) || held != 0U ||
        !memory.Read8(player + 0x12ACU, &pending) || pending != 0U ||
        !memory.Read32(kMessageManager + 0xF38U, &textbox) || textbox != 0U) return;

    uint32_t parent = 0U, update = 0U, draw = 0U, action = 0U;
    uint16_t id = 0U, params = 0U;
    if (!memory.Read16(actor, &id) || id != (token ? 0x19CU : 0x15U) ||
        !memory.Read16(actor + 0x1CU, &params) || !memory.Read32(actor + 4U, &flags) || (flags & 0x2000U) != 0U ||
        !memory.Read32(actor + 0x124U, &parent) || parent != 0U ||
        !memory.Read32(actor + 0x13CU, &update) || update != (token ? 0x001BA0C8U : 0x0022B71CU) ||
        !memory.Read32(actor + 0x140U, &draw) || draw != (token ? 0x001BA050U : 0x0022B6C0U) ||
        !memory.Read32(actor + 0x1A4U, &action)) return;
    uint8_t oc = 0U;
    if (token) {
        uint8_t collected = 0U;
        const uint32_t flag = 0x00587958U + 0xEB4U + ((params >> 8U) & 31U);
        if (action != kEnSiTouch || !memory.Read8(actor + 0x1BBU, &oc) || (oc & 1U) != 0U ||
            (params & 0xFFU) == 0U || !memory.Read8(flag, &collected) || (collected & params) != 0U) return;
    } else if (!LooseRefill(memory, actor, params, action) || (offer && (params < 0x0CU || params > 0x10U))) {
        return;
    }

    float centre[3];
    for (uint32_t i = 0U; i < 3U; ++i) {
        uint32_t bits = 0U;
        if (!memory.Read32(actor + 0x28U + i * 4U, &bits)) return;
        centre[i] = std::bit_cast<float>(bits);
    }
    centre[1] += 5.0F;
    for (int side = 0; side < 2; ++side) {
        Fast::Vr::HandSample hand;
        float at[3];
        if (!Fast::Vr::LatestHand(side, &hand) || !hand.Valid || !VrTrackingPointToWorld(hand.Grip.Position, at)) continue;
        const float dx = at[0] - centre[0], y = at[1] - centre[1], dz = at[2] - centre[2];
        if (!(dx * dx + y * y + dz * dz <= reach * reach)) continue;
        if (!VrPickupPathClear(memory, play, actor, centre)) return;
        if (token) {
            // Native En_Si consumes and clears this player-contact bit immediately, before its Item_Give(0x71).
            if (!memory.Write8(actor + 0x1BBU, static_cast<uint8_t>(oc | 1U))) return;
        } else if (offer) {
            // Nuts, sticks, magic and seeds have a second, narrower range check. Cover this contact only.
            state.vfp[0] = std::bit_cast<uint32_t>(std::max(50.0F, xz + 1.0F));
            state.vfp[1] = std::bit_cast<uint32_t>(std::max(10.0F, dy + 1.0F));
        } else {
            state.r[0] = 1U;  // Only the first range branch. The later parent tests see the real actor.
        }
        if (Trace())
            std::fprintf(stderr, "TRIAEVUM_VR hand pickup %s %s actor=%08X params=%04X xz=%.1f dy=%.1f\n",
                         token ? "token" : (offer ? "offer" : "range"), side == Fast::Vr::kRightHand ? "right" : "left",
                         actor, static_cast<unsigned>(params), xz, dy);
        return;
    }
}

} // namespace

std::vector<uint32_t> VrItemGetHooks() {
    if (!Fast::Vr::Requested()) return {};
    std::vector<uint32_t> hooks{kRefillDraw, kKingZoraOnScreen, kSilverRupeeDraw, kGetItemDrawPlace, kGetItemDrawModel, kGetItemDrawPosed,
                                kDropRangeReturn, kDropOffer, kTokenReady};
    if (!TokenAsGame())
        hooks.insert(hooks.end(), {kEnSiTouch, kEnSiTouchTextReturn, kEnSiBrought, kEnSiBroughtTextReturn, kEnSiWaitText,
                                   kEnSiWaitTextEnd});
    return hooks;
}

bool IsVrItemGetHook(uint32_t pc) {
    return pc == kRefillDraw || pc == kKingZoraOnScreen || pc == kSilverRupeeDraw || pc == kGetItemDrawPosed || pc == kDropRangeReturn || pc == kDropOffer || pc == kTokenReady ||
           pc == kGetItemDrawPlace || pc == kGetItemDrawModel || pc == kEnSiTouch || pc == kEnSiTouchTextReturn || pc == kEnSiBrought ||
           pc == kEnSiBroughtTextReturn || pc == kEnSiWaitText || pc == kEnSiWaitTextEnd;
}

void ApplyVrItemGetHook(uint32_t pc, oot3d::recomp::a32::GuestState &state, oot3d::recomp::a32::MemoryBus &memory) {
    switch (pc) {
    case kRefillDraw:
        PlaceRefill(memory, state.r[4]);
        return;
    case kDropRangeReturn:
    case kDropOffer:
    case kTokenReady:
        TouchPickup(pc, state, memory);
        return;
    case kGetItemDrawPlace:
        PlaceGetItem(state, memory);
        return;
    case kGetItemDrawModel:   // Its models' scale (s20): a trade item above the hand smaller, a received item larger
        if (gTradeShown) state.vfp[20] = std::bit_cast<uint32_t>(0.175F * TradeItemSize());
        else if (gReceivedShown) state.vfp[20] = std::bit_cast<uint32_t>(0.175F * ReceivedItemSize());
        return;
    case kGetItemDrawPosed:   // The crystal in the hand: its own turn left out
        for (uint32_t i = 0U; gSpellShown && i < 12U; ++i)
            (void)memory.Write32(state.r[13] + 0x60U + i * 4U, std::bit_cast<uint32_t>(gSpell.Matrix[i]));
        return;
    case kKingZoraOnScreen:
        SeeKingZora(memory, state.r[4], state.r[13] + 4U);
        return;
    case kSilverRupeeDraw:
        PlaceSilverRupee(memory, state.r[4], state.r[13] + 4U);
        return;
    // En_Si's actions set Link's freeze timer (actor +0x118) as they show the message and each update until it
    // closes: the value from before is put back after the write (r6 the player at the text returns, r4 at the wait's
    // end). The token, its count and its sound are the game's own.
    case kEnSiTouch:
    case kEnSiBrought:
    case kEnSiWaitText:
        NoteFreeze(state.r[1], memory);
        return;
    case kEnSiTouchTextReturn:
    case kEnSiBroughtTextReturn:
        RestoreFreeze(state.r[6], memory);
        return;
    case kEnSiWaitTextEnd:
        RestoreFreeze(state.r[4], memory);
        return;
    default:
        return;
    }
}

void UpdateVrItemGet(oot3d::recomp::a32::MemoryBus &memory) {
    if (!Fast::Vr::Requested()) return;
    if (!TokenAsGame()) PatchTokenMessage(memory);
    uint32_t play = 0U, player = 0U;
    uint16_t item = 0U;
    float stick[4];
    const bool held = VrFirstPersonStick(stick) && memory.Read32(kPlayPointer, &play) && play != 0U &&
                      memory.Read32(play + kPlayPlayer, &player) && player != 0U &&
                      memory.Read16(player + kPlayerGetItemDraw, &item) && item != 0U;
    if (held) return;
    if ((gView.Anchored || gTradeShown) && Trace()) std::fprintf(stderr, "TRIAEVUM_VR item get: over%s\n", "");
    gView.Anchored = false;
    gTradeShown = false;
    gReceivedShown = false;
    PlacePanel(false);
    // The crystal's models stay in the eyes' pictures between the game's draws of them
    if (gModelsShown && std::chrono::steady_clock::now() - gSpell.Drawn > std::chrono::milliseconds(200)) {
        gModelsShown = false;
        Fast::Vr::SetPlayerGetItemModels(0U, 0U);
    }
}

void SettleVrSpellCrystal(oot3d::recomp::a32::MemoryBus &memory, uint32_t player) {
    if (!std::exchange(gSpell.Told, false)) return;
    // Not come to in the last frame (its file still being read)
    uint16_t shown = 0U;
    if (player == gSpell.Player && memory.Read16(player + kPlayerGetItemDraw, &shown) &&
        (shown & 0x7FFFU) == static_cast<uint16_t>(gSpell.Draw))
        (void)memory.Write16(player + kPlayerGetItemDraw, 0U);
}

bool VrReceivedItemShown() { return gReceivedShown; }

bool VrSpellCrystalHeld() { return gSpell.Told && gSpell.Made; }

void ShowVrSpellCrystal(oot3d::recomp::a32::MemoryBus &memory, uint32_t player, const float hand[12], uint64_t renderers[2]) {
    auto &c = gSpell;
    float stick[4];
    uint16_t shown = 0U;
    uint32_t request = 0U, size = 0U;
    if (c.Item == 0xFFU || player != c.Player || VrSpellInHand() != c.Item || !VrFirstPersonStick(stick) ||
        Fast::Vr::GameCinema() || VrCutsceneCamera() || !memory.Read16(player + kPlayerGetItemDraw, &shown) || shown != 0U ||
        !memory.Read32(player + kShownRequest, &request) || !(request == 0U || request == c.Request) ||
        !memory.Read32(player + kShownFile, &size) || size != c.Size)
        return;
    uint32_t age = 0U;
    if (!memory.Read32(kSaveLinkAge, &age) || !HoldSpellCrystal(hand, age != 0U, c.Matrix) ||
        !memory.Write16(player + kPlayerGetItemDraw, static_cast<uint16_t>(c.Draw)))
        return;
    c.Told = true;
    for (uint32_t slot = 0U; c.Made && slot < 2U; ++slot) {
        uint32_t renderer = 0U;
        if (c.Models[slot] != 0U && memory.Read32(c.Models[slot] + 0x14U, &renderer)) renderers[slot] = renderer;
    }
}

void UpdateVrSpellCrystal(Oot3dNativeGame::NativeA32Process &process) {
    if (!Fast::Vr::Requested()) return;
    auto &memory = process.Memory();
    auto &c = gSpell;
    uint32_t play = 0U, player = 0U, size = 0U, request = 0U, models[2] = {};
    uint16_t shown = 0U;
    uint8_t kind = 0U, loading = 0U;
    if (!memory.Read32(kPlayPointer, &play) || play == 0U || !memory.Read8(play + 0x100U, &kind) || kind != 3U ||
        !memory.Read32(play + kPlayPlayer, &player) || player == 0U || !memory.Read32(player + kShownFile, &size) ||
        !memory.Read32(player + kShownRequest, &request) || !memory.Read32(player + kPlayerGetItemModels, &models[0]) ||
        !memory.Read32(player + kPlayerGetItemModels + 4U, &models[1]) || !memory.Read8(player + kShownLoading, &loading) ||
        !memory.Read16(player + kPlayerGetItemDraw, &shown)) {
        c = {};
        return;
    }
    // Still the crystal's: the same file, its request or the models made of it, and no item of the game's shown since
    if (c.Item != 0xFFU) {
        bool ours = player == c.Player && size == c.Size && (request == 0U || request == c.Request) &&
                    (shown == 0U || (c.Told && (shown & 0x7FFFU) == static_cast<uint16_t>(c.Draw)));
        if (ours && c.Made) ours = models[0] == c.Models[0] && models[1] == c.Models[1];
        if (ours && !c.Made && request == 0U && loading == 0U && models[0] != 0U) {
            c.Made = true;
            c.Request = 0U;
            c.Models[0] = models[0], c.Models[1] = models[1];
            if (SpellTrace()) std::fprintf(stderr, "TRIAEVUM_VR spell 0x%02X: its crystal made\n", c.Item);
        }
        if (!ours) {
            if (SpellTrace())
                std::fprintf(stderr, "TRIAEVUM_VR spell 0x%02X: its crystal's place taken by the game (size %u, request %08X, item %d)\n",
                             c.Item, size, request, static_cast<int16_t>(shown));
            // Its number is not left behind for the models of another file
            if (c.Told && player == c.Player && (shown & 0x7FFFU) == static_cast<uint16_t>(c.Draw)) {
                (void)memory.Write16(player + kPlayerGetItemDraw, 0U);
                shown = 0U;
            }
            const auto next = c.Next;
            c = {};
            c.Next = next;
        }
    }
    const uint8_t item = VrSpellInHand();
    if (SpellTrace()) {
        static uint8_t last = 0xFFU;
        if (item != last) std::fprintf(stderr, "TRIAEVUM_VR spell in hand: 0x%02X (was 0x%02X)\n", item, last);
        last = item;
    }
    // (player +0x172B is no sign of an item on show: it is also set by whoever near him would take one)
    if (item == 0xFFU || item == c.Item || shown != 0U || std::chrono::steady_clock::now() < c.Next ||
        VrModelFactoryBusy(memory))
        return;
    // A request still being read is the game's to finish (its status, +8: 1 once done)
    uint8_t done = 0U;
    if (request != 0U && !(request == c.Request && memory.Read8(request + 8U, &done) && done == 1U)) return;
    const auto *model = std::find_if(std::begin(kSpellModels), std::end(kSpellModels),
                                     [item](const SpellModel &entry) { return entry.Item == item; });
    uint32_t buffer = 0U, bytes = 0U;
    const uint32_t file = kObjectFiles + kSpellObject * kObjectFileStep;
    if (model == std::end(kSpellModels) || !memory.Read32(player + kShownBuffer, &buffer) || buffer == 0U ||
        !memory.Read32(file + kObjectFileSize, &bytes))
        return;
    c = {};
    c.Next = std::chrono::steady_clock::now() + std::chrono::seconds(2);   // (a refusal is not asked again at once)
    std::string error;
    const auto call = [&process, &error](uint32_t function, std::array<uint32_t, 4> arguments, uint32_t *result) {
        auto state = process.PrimaryThreadState();
        const uint32_t path = (state.r[13] - 0x400U) & ~7U;
        state.r[13] = path - 0x40U;
        for (uint32_t index = 0U; index < 4U; ++index) state.r[index] = arguments[index];
        if (function == kFilePath || function == kFileRequest) state.r[0] = path;
        if (!process.Memory().Write32(state.r[13], 0U) ||
            !process.InvokeFunctionWithState(function, state, 0x60000000U, &error))
            return false;
        if (result != nullptr) *result = state.r[0];
        return true;
    };
    const char *step = "its size";
    bool ok = bytes != 0U || (call(kFileSize, {file}, &bytes) && bytes != 0U && memory.Write32(file + kObjectFileSize, bytes));
    if (ok) step = "its place", ok = call(kReleaseShown, {player + kShownFile}, nullptr);
    if (ok) step = "its name", ok = call(kFilePath, {0U, file, kFilePathCharacters}, nullptr);
    if (ok) step = "its request", ok = call(kFileRequest, {0U, buffer, bytes, 0U}, &request) && request != 0U;
    if (!ok) {
        std::fprintf(stderr, "TRIAEVUM_VR spell 0x%02X: no crystal, %s refused %s\n", item, step, error.c_str());
        return;
    }
    (void)memory.Write32(player + kShownFile, bytes);
    (void)memory.Write8(player + kShownLoading, 1U);
    (void)memory.Write32(player + kShownRequest, request);
    c.Item = item;
    c.Draw = model->Draw;
    c.Player = player;
    c.Size = bytes;
    c.Request = request;
    if (SpellTrace())
        std::fprintf(stderr, "TRIAEVUM_VR spell 0x%02X: its crystal asked for (%u bytes to %08X, request %08X)\n", item, bytes, buffer,
                     request);
}

} // namespace Oot3dA32Window
