// VR first person: what people say, in a bubble in the room (oot3d_vr_dialogue_bubble.h)
#include "oot3d_vr_dialogue_bubble.h"

#include "oot3d_native_a32_window_shared.h"
#include "oot3d_vr_camera.h"
#include "oot3d_vr_item_get.h"
#include "oot3d_vr_pause.h"
#include "oot3d_vr_speaker_head.h"

#include "fast/vr/vr_dialogue.h"
#include "fast/vr/vr_head.h"
#include "oot3d/actor.h"
#include "oot3d/actor_spawn.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace Oot3dA32Window {
namespace {

using oot3d::recomp::a32::MemoryBus;

constexpr uint32_t kPlayPointer = 0x005043E0U;
constexpr uint32_t kPlayPlayer = 0x20ACU;
constexpr uint16_t kNavi = 0x18U;              // Her actor id, any fairy's
constexpr uint16_t kShopkeeper = 0x3DU, kPotionLady = 0x149U, kSignpost = 0x141U;
constexpr uint16_t kGameHosts[3] = {0xC1U, 0x14BU, 0x17CU};   // Archery, bowling, the treasure chests
constexpr uint32_t kActorLookAt = 0x3CU;
constexpr uint32_t kActorTargetable = 0x1U, kActorFriendly = 0x8U;   // Its flags. A shopkeeper has the second alone
constexpr uint32_t kSignText = 1U;             // The message's kind
constexpr uint32_t kStartTextbox = 0x00367C7CU;   // (play, text id, actor)

// The message manager
constexpr uint32_t kMessages = 0x005C1878U;
constexpr uint32_t kMessageOpen = 0x0CU, kMessageShown = 0x0DU, kMessageVisible = 0x0EU;
constexpr uint32_t kMessageWindow = 0x44U;
constexpr uint32_t kMessageGlyphs = 0xC6CU;      // The page's letters
constexpr uint32_t kMessageChoices = 0xD80U;     // Its lines to choose from, moved right for the arrow
constexpr uint32_t kMessageState = 0xF38U;       // 0 none, 1 .. 3 opening, 4 typing, 14 and 15 closing
constexpr uint32_t kMessageText = 0xF40U;
constexpr uint32_t kMessageKind = 0xF48U;        // 0 speech, 1 a sign, 2 a thing's or the game's own, 4 and 5 no box
constexpr uint32_t kMessageSpeaker = 0xFA0U;

// Its window: 256 entries. 1 the box, 2 the mark that waits for A, 3 the choice's arrow, 100 on the buttons between the
// letters, 255 the letters; the others are the Ocarina's staff.
constexpr uint32_t kWindowButtons = 0x11CU, kWindowText = 0x520U, kWindowItem = 0x934U;
constexpr uint32_t kEntryBox = 1U, kEntryMark = 2U, kEntryArrow = 3U, kEntryButtons = 100U, kEntryLetters = 255U;
constexpr uint32_t kEntryRenderers[2] = {0x64U, 0x68U};
constexpr uint32_t kRendererMatrix = 0x0CU;      // 3 x 4, the top screen's pixels, y down

constexpr float kPadding[2] = {13.0F, 8.0F};     // Round the letters
constexpr float kWoodPadding[2] = {20.0F, 10.0F};   // The same on a sign's boards, whose ends are ragged
constexpr float kBoards[2] = {159.2F, 38.8F};    // Half of the game's box, about its place
constexpr float kMarkReach = 9.0F;               // The mark, half over the bubble's lower edge

struct Talk {
    uint32_t Number = 0U;
    bool Open = false;
    bool GameBox = false;       // This text stays in the game's box: an item is being received with it
    uint32_t Text = 0U;
    bool Used = false;          // The bubble may be used now
    bool Wood = false;          // A sign's text
    uint32_t Beside = 0U;       // The speaker it stands by
    std::optional<std::array<float, 8>> Page;   // As last laid out
};
Talk gTalk;

struct Restore {
    uint32_t Address = 0U, Value = 0U;
    bool Word = false;
};
std::vector<Restore> gRestore;

bool Trace() {
    static const bool on = std::getenv("TRIAEVUM_VR_DIALOGUE_TRACE") != nullptr;
    return on;
}

bool ReadFloat(MemoryBus &memory, uint32_t address, float *out) {
    uint32_t bits = 0U;
    if (!memory.Read32(address, &bits)) return false;
    *out = std::bit_cast<float>(bits);
    return std::isfinite(*out);
}

bool ReadPoint(MemoryBus &memory, uint32_t address, float out[3]) {
    return ReadFloat(memory, address, &out[0]) && ReadFloat(memory, address + 4U, &out[1]) &&
           ReadFloat(memory, address + 8U, &out[2]);
}

uint32_t Entry(MemoryBus &memory, uint32_t window, uint32_t index) {
    uint32_t entry = 0U;
    return memory.Read32(window + kMessageWindowEntries + index * 4U, &entry) ? entry : 0U;
}

bool EntryVisible(MemoryBus &memory, uint32_t entry) {
    uint8_t visible = 0U;
    return entry != 0U && memory.Read8(entry + kMessageWindowEntryVisible, &visible) && visible != 0U;
}

// Where an entry is drawn on the top screen, and its scale
bool EntryPlace(MemoryBus &memory, uint32_t entry, float place[2], float scale[2] = nullptr) {
    uint32_t renderer = 0U;
    if (entry == 0U || !memory.Read32(entry + kEntryRenderers[0], &renderer) || renderer == 0U) return false;
    float across = 1.0F, down = 1.0F;
    if (!ReadFloat(memory, renderer + kRendererMatrix + 3U * 4U, &place[0]) ||
        !ReadFloat(memory, renderer + kRendererMatrix + 7U * 4U, &place[1]) ||
        !ReadFloat(memory, renderer + kRendererMatrix, &across) || !ReadFloat(memory, renderer + kRendererMatrix + 5U * 4U, &down))
        return false;
    if (scale != nullptr) scale[0] = across, scale[1] = down;
    return true;
}

struct Bounds {
    float Left = 1.0e9F, Top = 1.0e9F, Right = -1.0e9F, Bottom = -1.0e9F;
    void Add(float left, float top, float right, float bottom) {
        Left = std::min(Left, left), Top = std::min(Top, top);
        Right = std::max(Right, right), Bottom = std::max(Bottom, bottom);
    }
};

// The whole page's letters, typed or not: four corners each, 16 x 16 round a letter that starts 3 in
bool LetterBounds(MemoryBus &memory, uint32_t window, uint32_t letters, Bounds *bounds) {
    uint32_t text = 0U, shape = 0U, corners = 0U, count = 0U;
    float place[2], scale[2];
    if (!memory.Read32(window + kWindowText, &text) || text == 0U || !memory.Read32(text + 4U, &shape) || shape == 0U ||
        !memory.Read32(shape, &corners) || corners == 0U || !memory.Read32(shape + 0x0CU, &count) ||
        !EntryPlace(memory, Entry(memory, window, kEntryLetters), place, scale))
        return false;
    count = std::min({count / 4U, letters, 1024U});
    if (count == 0U) return false;
    Bounds own;
    for (uint32_t letter = 0U; letter < count; ++letter) {
        // x, y, z of each corner: the first and the last are opposite ones
        const uint32_t corner = corners + letter * 48U;
        float left = 0.0F, top = 0.0F, right = 0.0F, bottom = 0.0F;
        if (!ReadFloat(memory, corner, &left) || !ReadFloat(memory, corner + 4U, &top) || !ReadFloat(memory, corner + 36U, &right) ||
            !ReadFloat(memory, corner + 40U, &bottom))
            continue;
        if (left > right) std::swap(left, right);
        if (top > bottom) std::swap(top, bottom);
        if (right - left < 8.0F || bottom - top < 8.0F) continue;
        own.Add(left + 3.0F, top + 2.0F, right - 5.0F, bottom - 2.0F);
    }
    if (own.Right <= own.Left) return false;
    bounds->Add(place[0] + own.Left * scale[0], place[1] + own.Top * scale[1], place[0] + own.Right * scale[0],
                place[1] + own.Bottom * scale[1]);
    return true;
}

// The actor that speaks, while it is one of the area's: not Link, whose own view this is, nor Navi, who flies about
// his head - her place in the game is by the player's eyes, wherever she is drawn
uint32_t Speaker(MemoryBus &memory) {
    uint32_t speaker = 0U, play = 0U, player = 0U;
    uint16_t id = 0U;
    if (!memory.Read32(kMessages + kMessageSpeaker, &speaker) || speaker == 0U || !memory.Read32(kPlayPointer, &play) || play == 0U ||
        !memory.Read32(play + kPlayPlayer, &player) || speaker == player || !memory.Read16(speaker, &id) || id == kNavi)
        return 0U;
    for (uint32_t category = 0U; category < OOT3D_ACTOR_CATEGORY_COUNT; ++category) {
        uint32_t actor = 0U;
        (void)memory.Read32(play + OOT3D_ACTOR_CONTEXT_PLAY_OFFSET + offsetof(Oot3dActorContext, lists) +
                                category * sizeof(Oot3dActorListEntry) + offsetof(Oot3dActorListEntry, head),
                            &actor);
        for (int guard = 0; actor != 0U && guard < 400; ++guard) {
            if (actor == speaker) return speaker;
            if (!memory.Read32(actor + 0x130U, &actor)) break;
        }
    }
    return 0U;
}

// Whether the text stands by its speaker: one who can be targeted is near enough to read it there. In a cutscene the
// speaker may be anywhere, or not be told by the game: there, and with nobody to target, it has one place ahead
bool BesideSpeaker(MemoryBus &memory, uint32_t speaker) {
    if (speaker == 0U || VrStoryCutscene()) return false;
    if (gTalk.Beside == speaker) return true;   // As it began: some cannot be targeted while they talk
    uint32_t flags = 0U;
    if (!memory.Read32(speaker + offsetof(Oot3dActor, flags), &flags) || (flags & (kActorTargetable | kActorFriendly)) == 0U) return false;
    gTalk.Beside = speaker;
    return true;
}

// A shopkeeper's text is always in front, over the counter, and a sign's always above it, clear of what is painted there
Fast::Vr::DialogueSide SideOf(MemoryBus &memory, uint32_t speaker, uint32_t kind) {
    uint16_t id = 0U;
    if (speaker == 0U || !memory.Read16(speaker, &id)) return Fast::Vr::DialogueSide::Chosen;
    if (id == kShopkeeper || id == kPotionLady) return Fast::Vr::DialogueSide::InFront;
    if (id == kSignpost || kind == kSignText) return Fast::Vr::DialogueSide::Above;
    return Fast::Vr::DialogueSide::Chosen;
}

// Shopkeepers and the hosts of the games
bool BehindCounter(MemoryBus &memory, uint32_t speaker) {
    uint16_t id = 0U;
    return speaker != 0U && memory.Read16(speaker, &id) &&
           (id == kShopkeeper || id == kPotionLady || std::find(std::begin(kGameHosts), std::end(kGameHosts), id) != std::end(kGameHosts));
}

// Its head in the room: from its model where that has one, else about the point the game looks at
bool SpeakerFace(MemoryBus &memory, uint32_t speaker, Fast::Vr::DialogueSpeaker *told) {
    float at[3], look[3];
    if (!ReadPoint(memory, speaker + offsetof(Oot3dActor, worldPos), at)) return false;
    if (!ReadPoint(memory, speaker + kActorLookAt, look) || std::hypot(look[0] - at[0], look[2] - at[2]) > 600.0F ||
        std::fabs(look[1] - at[1]) > 1500.0F)
        look[0] = at[0], look[1] = at[1] + 40.0F, look[2] = at[2];
    const float units = Fast::Vr::UnitsPerMetre();
    if (!(units > 0.0F)) return false;
    const auto grown = [&](float height) { return std::clamp((height - at[1]) / units / 1.5F, 0.6F, 8.0F); };
    told->Size = grown(look[1]);
    float middle[3] = {look[0], look[1], look[2]};
    float top = look[1] + 0.30F * told->Size * units, brow = look[1] + 0.10F * told->Size * units, chin = look[1] - 0.28F * told->Size * units;
    if (const auto head = ReadVrActorHead(memory, speaker)) {
        std::copy(head->Middle, head->Middle + 3, middle);
        const float tall = head->Top - head->Bottom;
        told->Size = grown(middle[1]);
        top = head->Top, brow = middle[1] + 0.25F * tall;
        // The hair may hang low, or the face be another piece than the hat: no lower than a face about the point looked at
        const float face = look[1] - 0.28F * told->Size * units, lowest = middle[1] - 0.28F * told->Size * units;
        chin = std::max(head->Bottom, lowest);
        if (look[1] < head->Top && look[1] > head->Bottom - tall) chin = std::min(chin, face);
    }
    const auto across = [&](float height, float out[3]) {
        const float point[3] = {middle[0], height, middle[2]};
        return VrWorldPointToTracking(point, out);
    };
    float upper[3], over[3], under[3];
    if (!across(middle[1], told->Face) || !across(top, upper) || !across(brow, over) || !across(chin, under)) return false;
    told->Crown = upper[1] - told->Face[1], told->Brow = over[1] - told->Face[1], told->Chin = told->Face[1] - under[1];
    return true;
}

// Tests: TRIAEVUM_VR_TEST_MESSAGE="<text id>@<seconds>[:<actor id>],..." (hex ids): those messages started then, said
// by the nearest actor of that id in the area, or by nobody
void TestMessages(Oot3dNativeGame::NativeA32Process &process) {
    struct One { unsigned Text = 0U, Actor = 0U; float At = 0.0F; bool Done = false; };
    static std::vector<One> list = [] {
        std::vector<One> out;
        for (const char *text = std::getenv("TRIAEVUM_VR_TEST_MESSAGE"); text != nullptr && *text != '\0';) {
            One one;
            if (std::sscanf(text, "%x@%f:%x", &one.Text, &one.At, &one.Actor) >= 2) out.push_back(one);
            text = std::strchr(text, ',');
            if (text != nullptr) ++text;
        }
        return out;
    }();
    Fast::Vr::HandSample clock;
    if (list.empty() || !Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock)) return;
    auto &memory = process.Memory();
    for (auto &one : list) {
        if (one.Done || clock.Time < one.At) continue;
        one.Done = true;
        uint32_t play = 0U, player = 0U, speaker = 0U;
        float link[3];
        if (!memory.Read32(kPlayPointer, &play) || play == 0U || !memory.Read32(play + kPlayPlayer, &player) || player == 0U ||
            !ReadPoint(memory, player + 0x28U, link))
            return;
        float nearest = 1.0e9F;
        for (uint32_t category = 0U; one.Actor != 0U && category < OOT3D_ACTOR_CATEGORY_COUNT; ++category) {
            uint32_t actor = 0U;
            (void)memory.Read32(play + OOT3D_ACTOR_CONTEXT_PLAY_OFFSET + offsetof(Oot3dActorContext, lists) +
                                    category * sizeof(Oot3dActorListEntry) + offsetof(Oot3dActorListEntry, head),
                                &actor);
            for (int guard = 0; actor != 0U && guard < 400; ++guard) {
                uint16_t id = 0U;
                float at[3];
                if (memory.Read16(actor, &id) && id == one.Actor && ReadPoint(memory, actor + 0x28U, at)) {
                    const float away = std::hypot(at[0] - link[0], at[2] - link[2]);
                    if (away < nearest) nearest = away, speaker = actor;
                }
                if (!memory.Read32(actor + 0x130U, &actor)) break;
            }
        }
        auto state = process.PrimaryThreadState();
        state.r[13] = (state.r[13] - 0x200U) & ~7U;
        state.r[0] = play, state.r[1] = one.Text, state.r[2] = speaker;
        std::string error;
        const bool started = process.InvokeFunctionWithState(kStartTextbox, state, 0x60000000U, &error);
        std::fprintf(stderr, "TRIAEVUM_VR test message %04X by %08X (%.0f units): %s\n", one.Text, speaker, nearest,
                     started ? "started" : error.c_str());
    }
}

void TraceDialogue(MemoryBus &memory, uint32_t state, uint32_t speaker, const Fast::Vr::DialogueSpeaker &told) {
    static std::string last;
    uint32_t text = 0U, letters = 0U, choices = 0U, item = 0U;
    uint16_t id = 0U;
    (void)memory.Read32(kMessages + kMessageText, &text);
    (void)memory.Read32(kMessages + kMessageGlyphs, &letters);
    (void)memory.Read32(kMessages + kMessageChoices, &choices);
    (void)memory.Read32(kMessages + kMessageWindow + kWindowItem, &item);
    if (speaker != 0U) (void)memory.Read16(speaker, &id);
    std::string entries;
    uint8_t open = 0U, shown = 0U, visible = 0U, drawn = 0U;
    (void)memory.Read8(kMessages + kMessageOpen, &open), (void)memory.Read8(kMessages + kMessageShown, &shown);
    (void)memory.Read8(kMessages + kMessageVisible, &visible), (void)memory.Read8(kMessages + kMessageWindow + 4U, &drawn);
    for (uint32_t index = 1U; index < 256U; ++index) {
        const uint32_t entry = Entry(memory, kMessages + kMessageWindow, index);
        float place[2] = {};
        if (!EntryVisible(memory, entry) || !EntryPlace(memory, entry, place)) continue;
        char one[48];
        std::snprintf(one, sizeof(one), " %u(%.0f,%.0f)", index, place[0], place[1]);
        if (entries.size() < 400U) entries += one;
    }
    const auto page = ReadVrDialoguePage(memory);
    char line[700];
    uint32_t kind = 0U;
    (void)memory.Read32(kMessages + kMessageKind, &kind);
    std::snprintf(line, sizeof(line), "state %u (%u%u%u%u) text %04X kind %u letters %u choices %u item %d speaker %08X id %03X %s, talk %u, page %d "
                  "%.1f %.1f %.1f %.1f image %.1f %.1f %.1f %.1f; entries%s",
                  state, open, shown, visible, drawn, text, kind, letters, choices, static_cast<int32_t>(item), speaker, id,
                  !gTalk.Used ? "the game's box" : told.Known ? "at the speaker" : "ahead", gTalk.Number, page ? 1 : 0,
                  page ? (*page)[0] : 0.0F, page ? (*page)[1] : 0.0F, page ? (*page)[2] : 0.0F, page ? (*page)[3] : 0.0F,
                  page ? (*page)[4] : 0.0F, page ? (*page)[5] : 0.0F, page ? (*page)[6] : 0.0F, page ? (*page)[7] : 0.0F, entries.c_str());
    static unsigned frame = 0U;
    ++frame;
    if (last != line) std::fprintf(stderr, "TRIAEVUM_VR dialogue: frame %u: %s\n", frame, line);
    last = line;
    // Where the headset would show it now
    static Fast::Vr::DialoguePlacer placer;
    static auto then = std::chrono::steady_clock::now();
    static unsigned count = 0U;
    Fast::Vr::HeadState head;
    if (!page || !Fast::Vr::LatestHead(&head)) return;
    const auto now = std::chrono::steady_clock::now();
    const auto &settings = Fast::Vr::CurrentSettings();
    float corner[2], pixel = 0.0F;
    Fast::Vr::TopScreenOnPanel(0.0F, 0.0F, 400.0F / 240.0F, corner, &pixel);
    const float unit = pixel * settings.HudWidth / std::max(0.1F, settings.HudDistance) * settings.DialogueSize;
    const float half[2] = {0.5F * (*page)[2] * unit, 0.5F * (*page)[3] * unit};
    const auto placed = placer.Update(told, head.Head.Position, head.Head.Orientation, half, settings.DialogueInFront,
                                      std::chrono::duration<float>(now - then).count());
    then = now;
    if ((count++ % 3U) != 0U) return;
    const float *p = placed.Position, *q = placed.Orientation, *e = head.Head.Position, *o = head.Head.Orientation, *f = told.Face;
    static const auto began = std::chrono::steady_clock::now();
    std::fprintf(stderr, "TRIAEVUM_VR dialogue pose: %.4f %.4f %.4f %.5f %.5f %.5f %.5f away %.3f unit %.6f pixel %.6f corner %.5f %.5f head %.4f %.4f %.4f "
                 "%.5f %.5f %.5f %.5f face %.4f %.4f %.4f known %d side %d pitch %.1f yaw %.1f size %.2f crown %.3f brow %.3f chin %.3f at %.3f background %.2f\n", p[0], p[1], p[2], q[0], q[1], q[2], q[3],
                 placed.Distance, unit, pixel, corner[0], corner[1], e[0], e[1], e[2], o[0], o[1], o[2], o[3], f[0], f[1], f[2],
                 told.Known ? 1 : 0, static_cast<int>(told.Side), placed.Pitch / Fast::Vr::DialoguePlacer::kDegree, placed.Yaw / Fast::Vr::DialoguePlacer::kDegree, told.Size,
                 told.Crown, told.Brow, told.Chin, std::chrono::duration<float>(now - began).count(),
                 Fast::Vr::DialogueBackground(settings.DialogueOpacity));
}

} // namespace

std::optional<std::array<float, 8>> ReadVrDialoguePage(MemoryBus &memory) {
    if (!gTalk.Used) return std::nullopt;
    const uint32_t window = kMessages + kMessageWindow;
    uint8_t open = 0U, shown = 0U, visible = 0U, drawn = 0U, state = 0U;
    if (!memory.Read8(kMessages + kMessageOpen, &open) || !memory.Read8(kMessages + kMessageShown, &shown) ||
        !memory.Read8(kMessages + kMessageVisible, &visible) || !memory.Read8(window + 4U, &drawn) ||
        !memory.Read8(kMessages + kMessageState, &state) || open == 0U || shown == 0U || visible == 0U || drawn == 0U ||
        state <= 1U || state >= 14U)
        return std::nullopt;
    // Between two pages, or a text and the next one of the same talk, the bubble stays as it was
    if (state <= 3U || !EntryVisible(memory, Entry(memory, window, kEntryLetters))) return gTalk.Page;
    // The Ocarina's staff keeps the game's box
    for (uint32_t index = kEntryArrow + 1U; index < kEntryButtons; ++index)
        if (EntryVisible(memory, Entry(memory, window, index))) return std::nullopt;
    uint32_t letters = 0U, choices = 0U, buttons = 0U, item = 0U;
    Bounds bounds;
    if (!memory.Read32(kMessages + kMessageGlyphs, &letters) || !LetterBounds(memory, window, letters, &bounds)) return std::nullopt;
    if (memory.Read32(window + kWindowButtons, &buttons))
        for (uint32_t index = 0U; index < std::min(buttons, 16U); ++index)
            if (float at[2]; EntryPlace(memory, Entry(memory, window, kEntryButtons + index), at))
                bounds.Add(at[0] - 8.0F, at[1] - 8.0F, at[0] + 8.0F, at[1] + 8.0F);
    if (float at[2]; memory.Read32(kMessages + kMessageChoices, &choices) && choices != 0U &&
                     EntryPlace(memory, Entry(memory, window, kEntryLetters), at))
        bounds.Left = std::min(bounds.Left, at[0] + 4.0F);
    if (float at[2]; memory.Read32(window + kWindowItem, &item) && item != 0xFFFFFFFFU && EntryPlace(memory, Entry(memory, window, kEntryBox), at))
        bounds.Add(at[0] - 146.0F, at[1] - 21.0F, at[0] - 104.0F, at[1] + 21.0F);
    const float (&padding)[2] = gTalk.Wood ? kWoodPadding : kPadding;
    const float left = std::max(1.0F, std::floor(bounds.Left - padding[0])), right = std::min(399.0F, std::ceil(bounds.Right + padding[0]));
    const float top = std::max(1.0F, std::floor(bounds.Top - padding[1])), bottom = std::min(239.0F, std::ceil(bounds.Bottom + padding[1]));
    if (right - left < 24.0F || bottom - top < 20.0F) return std::nullopt;
    gTalk.Page = std::array<float, 8>{left, top, right - left, bottom - top,
                                      left - 1.0F, top - 1.0F, right - left + 2.0F, std::min(240.0F, bottom + kMarkReach) - top + 1.0F};
    return gTalk.Page;
}

std::optional<std::array<float, 4>> ReadVrMessageBox(MemoryBus &memory) {
    const uint32_t window = kMessages + kMessageWindow;
    uint8_t open = 0U, shown = 0U, visible = 0U, drawn = 0U, state = 0U;
    if (!memory.Read8(kMessages + kMessageOpen, &open) || !memory.Read8(kMessages + kMessageShown, &shown) ||
        !memory.Read8(kMessages + kMessageVisible, &visible) || !memory.Read8(window + 4U, &drawn) ||
        !memory.Read8(kMessages + kMessageState, &state) || open == 0U || shown == 0U || visible == 0U || drawn == 0U || state == 0U)
        return std::nullopt;
    Bounds bounds;
    float at[2], scale[2];
    if (const uint32_t box = Entry(memory, window, kEntryBox); EntryVisible(memory, box) && EntryPlace(memory, box, at, scale))
        bounds.Add(at[0] - kBoards[0] * scale[0], at[1] - kBoards[1] * scale[1], at[0] + kBoards[0] * scale[0], at[1] + kBoards[1] * scale[1]);
    // The mark that waits for A is beside the box, not in it
    if (const uint32_t mark = Entry(memory, window, kEntryMark); EntryPlace(memory, mark, at))
        bounds.Add(at[0] - kMarkReach, at[1] - kMarkReach, at[0] + kMarkReach, at[1] + kMarkReach);
    // (some messages have no box, only letters)
    if (uint32_t letters = 0U; EntryVisible(memory, Entry(memory, window, kEntryLetters)) && memory.Read32(kMessages + kMessageGlyphs, &letters))
        (void)LetterBounds(memory, window, letters, &bounds);
    if (bounds.Right - bounds.Left <= 2.0F * kMarkReach) return std::nullopt;   // No box and no letters
    constexpr float kAround = 5.0F;   // (the box's soft edge)
    const float left = std::max(0.0F, std::floor(bounds.Left - kAround)), right = std::min(400.0F, std::ceil(bounds.Right + kAround));
    const float top = std::max(0.0F, std::floor(bounds.Top - kAround)), bottom = std::min(240.0F, std::ceil(bounds.Bottom + kAround));
    if (!(right - left >= 24.0F) || !(bottom - top >= 20.0F)) return std::nullopt;
    return std::array<float, 4>{left, top, right - left, bottom - top};
}

bool VrDialogueOnWood() { return gTalk.Used && gTalk.Wood; }

void BeginVrDialogueDraw(MemoryBus &memory, uint32_t window) {
    EndVrDialogueDraw(memory);   // What a draw that did not reach its end left
    uint8_t active = 0U;
    if (!gTalk.Used || window != kMessages + kMessageWindow || !memory.Read8(window + 4U, &active) || active == 0U) return;
    const auto page = ReadVrDialoguePage(memory);
    const auto hide = [&](uint32_t index) {
        const uint32_t entry = Entry(memory, window, index);
        if (EntryVisible(memory, entry) && memory.Write8(entry + kMessageWindowEntryVisible, 0U))
            gRestore.push_back({entry + kMessageWindowEntryVisible, 1U, false});
    };
    uint8_t state = 0U;
    if (!page) {
        if (!memory.Read8(kMessages + kMessageState, &state) ||
            (state > 3U && state < 13U && EntryVisible(memory, Entry(memory, window, kEntryLetters))))
            return;
        // Opening or closing, with no page to show: nothing of the window on the panel either
        for (uint32_t index = kEntryBox; index <= kEntryLetters; ++index) hide(index);
        return;
    }
    // An entry elsewhere on the screen, and of another size (against the game's own, 0: as it is)
    const auto move = [&](uint32_t index, float x, float y, float across = 0.0F, float down = 0.0F) {
        const uint32_t entry = Entry(memory, window, index);
        if (!EntryVisible(memory, entry)) return;
        const float place[2] = {x, y}, size[2] = {across, down};
        for (const uint32_t slot : kEntryRenderers) {
            uint32_t renderer = 0U;
            if (!memory.Read32(entry + slot, &renderer) || renderer == 0U) continue;
            for (uint32_t axis = 0U; axis < 2U; ++axis) {
                const uint32_t address = renderer + kRendererMatrix + (3U + axis * 4U) * 4U;
                uint32_t was = 0U;
                if (!memory.Read32(address, &was) || !memory.Write32(address, std::bit_cast<uint32_t>(place[axis]))) continue;
                gRestore.push_back({address, was, true});
                const uint32_t scale = renderer + kRendererMatrix + axis * 5U * 4U;
                if (size[axis] > 0.0F && memory.Read32(scale, &was) && memory.Write32(scale, std::bit_cast<uint32_t>(size[axis])))
                    gRestore.push_back({scale, was, true});
            }
        }
    };
    // A sign's boards go round its words. Any other box goes far off the screen rather than undrawn: the presentation knows a page being turned by the box
    // without letters, and keeps the last readable picture over it
    const float half[2] = {0.5F * (*page)[2], 0.5F * (*page)[3]};
    if (gTalk.Wood) move(kEntryBox, (*page)[0] + half[0], (*page)[1] + half[1], half[0] / kBoards[0], half[1] / kBoards[1]);
    else move(kEntryBox, -4000.0F, -4000.0F);
    move(kEntryMark, (*page)[0] + 0.5F * (*page)[2], (*page)[1] + (*page)[3]);
}

void EndVrDialogueDraw(MemoryBus &memory) {
    // The last first: two entries may share a renderer
    for (auto one = gRestore.rbegin(); one != gRestore.rend(); ++one) {
        if (one->Word) (void)memory.Write32(one->Address, one->Value);
        else (void)memory.Write8(one->Address, static_cast<uint8_t>(one->Value));
    }
    gRestore.clear();
}

void UpdateVrDialogue(Oot3dNativeGame::NativeA32Process &process) {
    if (!Fast::Vr::Requested()) return;
    auto &memory = process.Memory();
    TestMessages(process);
    uint8_t state = 0U;
    float stick[4];
    if (!memory.Read8(kMessages + kMessageState, &state) || state == 0U) {
        gTalk.Open = gTalk.Used = gTalk.GameBox = false;
        gTalk.Page.reset();
        return;
    }
    if (!std::exchange(gTalk.Open, true)) ++gTalk.Number, gTalk.Beside = 0U;
    uint32_t text = 0U, kind = 0U;
    (void)memory.Read32(kMessages + kMessageText, &text);
    if (std::exchange(gTalk.Text, text) != text) gTalk.GameBox = false;
    if (state <= 2U) gTalk.Page.reset();   // Opening
    if (VrReceivedItemShown()) gTalk.GameBox = true;
    // The Ocarina's staff (3), the credits and the menus' texts (6 on) are laid out for the screen
    const bool spoken = memory.Read32(kMessages + kMessageKind, &kind) && kind <= 5U && kind != 3U;
    const auto &settings = Fast::Vr::CurrentSettings();
    gTalk.Used = spoken && !gTalk.GameBox && !settings.DialogueOnPanel && Fast::Vr::Running() && settings.HudLayer && !Fast::Vr::GameCinema() &&
                 VrGamePausePage() < 0 && (VrFirstPersonStick(stick) || VrCutsceneCamera());
    gTalk.Wood = kind == kSignText;
    Fast::Vr::DialogueSpeaker told;
    told.Talk = gTalk.Number;
    const uint32_t speaker = Speaker(memory);
    told.Known = BesideSpeaker(memory, speaker) && SpeakerFace(memory, speaker, &told);
    told.Side = SideOf(memory, speaker, kind);
    told.Counter = BehindCounter(memory, speaker);
    Fast::Vr::SetDialogueSpeaker(told);
    if (Trace()) TraceDialogue(memory, state, speaker, told);
}

} // namespace Oot3dA32Window
