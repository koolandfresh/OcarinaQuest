// The VR file select (oot3d_vr_file_select.h)
#include "oot3d_vr_file_select.h"

#include "fast/vr/vr_head.h"

#include "oot3d_menu_font.h"
#include "oot3d_top_screen_reframed_file_select.h"
#include "oot3d_vr_about.h"
#include "oot3d_vr_file_settings.h"
#include "oot3d_vr_randomizer_code.h"
#include "oot3d_vr_randomizer_files.h"
#include "oot3d_vr_randomizer_locations.h"
#include "oot3d_vr_randomizer_menu.h"
#include "oot3d_vr_randomizer_presets.h"
#include "oot3d_vr_randomizer_spoiler.h"
#include "oot3d_vr_sound.h"
#include "oot3d_vr_stone.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <future>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace Oot3dA32Window {
namespace {

using oot3d::ui::UiColor;
using oot3d::ui::UiPrimitive;
using oot3d::ui::UiVertex;
namespace Menu = Oot3dNativeGame::Menu;

// ---- the game's state (EUR code.bin) -----------------------------------------------------------
constexpr uint32_t kGamePointer = 0x005043E0U;   // The game state: +0x100 its kind (5 the file select, 3 play)
constexpr uint32_t kGameMode = 0x00588E3CU;      // SaveContext +0x14E4: 2 in the file select, 1 the title
// The file select's owner (0x1758 bytes): +0x10 its state (0..47, 0 inactive; FileSelect_Update's jump table at
// 0x42FA04), +0x0C the question button pressed (-1 none), +0x14 the slot chosen, +0x18 the action page's cursor
// (0 Start, 1 Copy, 2 Erase), +0x1C the copy's target row, +0x20 the copy questions' cursor, +0x24 the erase
// questions', +0x48 / +0x4C / +0x50 the sliding prompt's target y, y and speed (floats), +0x54 a countdown
constexpr uint32_t kOwner = 0x00504FA0U;
constexpr uint32_t kValid = 0x0055BEA8U;   // A u32 per file (FileSelect_IsSlotValid 0x2EEEC4): 6, Master Quest's + 3
// The slots' buffers, a SaveContext each (FileSelect_GetSlotBuffer 0x2EEE84): +0x04 age (0 adult), +0x1C the name
// (UTF-16, 8 units), +0x42 / +0x44 hearts' capacity / health (16 a heart), +0x51 Double Defense, +0x7E the saved
// scene, +0xBC the quest items, +0x13BC..+0x13CC the save's year, month, day, hour, minute (u32 each). No word in
// the save counts the time played: +0x13D0 (non-zero in some files) is left unchanged by a save after play
constexpr uint32_t kSlots = 0x0055BEC0U, kSlotSize = 0x15C4U;
// The bank: Master Quest's while 0x587934 holds 0xBE and 0x587953 0xEF (0x2E63C8)
constexpr uint32_t kBankMark = 0x00587934U;
constexpr uint8_t kQuestAvailable = 0xBEU;
bool gTemporaryQuestAccess = false;

void RestoreQuestAccess(oot3d::recomp::a32::MemoryBus& memory) {
    if (gTemporaryQuestAccess && memory.Write8(kBankMark, 0U)) gTemporaryQuestAccess = false;
}

// The name entry's owner (0x834): +0x04 its state (0 inactive; 1, 2 opening, 4 shown, 5, 6 to the question, 9, 10
// after it), +0x08 its page (2 the letters, 3 the accented letters, 4 "Is this name OK?", 5 the save, 6 closing),
// +0x24 the name's length (7 with the eighth unit set: 8), +0x28 OK / Cancel, +0x30 the key touched
constexpr uint32_t kNameEntry = 0x005077F0U;
constexpr uint32_t kNameBuffer = 0x0055BE4CU;     // The name being edited: 8 UTF-16 units
constexpr uint32_t kAlphabets = 0x0055B64CU;      // The keyboard's 4 alphabets, 0x100 units each (a BOM first)
// The board's three cards' places now (x[3] then y[3], floats; FileSelect's draw moves each by its speed a frame
// to its target), and the layout's elements: Start's, Copy's and Erase's parts slid as one (122..133, the first's
// offset), the buttons' faces that go down 2 when pressed (Start 125, Copy 129, Erase 133, Back 120), the question
// box's (117..121, 117's)
constexpr uint32_t kCardNowX = 0x0055B5F8U, kCardNowY = 0x0055B604U;
constexpr uint32_t kButtonsElement = 122U, kPressElements[4] = {125U, 129U, 133U, 120U}, kPromptElement = 117U;
constexpr uint32_t kVersionOwner = 0x0050BB50U;   // The version choice's owner: +0x04 phase, +0x05 card, +0x06 variant
constexpr uint32_t kBusy = 0x005C58B1U;           // The save system's busy byte
constexpr uint32_t kWriteHandle = 0x0050BB58U;    // The pending write's handle (0 none)

struct SlotInfo {
    bool Used = false;
    std::string Name;
    std::array<uint16_t, 8> Units{};   // The name as saved (UTF-16)
    bool Child = false, DoubleDefence = false, Fresh = false;
    int Health = 0, Capacity = 0, Scene = -1;
    uint32_t Quest = 0U;
    uint32_t Year = 0U, Month = 0U, Day = 0U, Hour = 0U, Minute = 0U;
};

struct GameRead {
    bool Active = false;   // The file select's game state, its mode 2
    uint8_t Kind = 0xFFU;
    uint32_t Mode = 0U;
    uint32_t State = 0U, Selected = 0U, Choice = 0U, CopyRow = 0U, Answer20 = 0U, Answer24 = 0U, Latch = 0U;
    uint32_t PromptTarget = 0U, PromptY = 0U, PromptSpeed = 0U;   // As read (bits)
    bool Mq = false;
    uint32_t Valid[6] = {};
    uint32_t NameState = 0U;
    bool Naming = false;     // The name entry up (the file select's game state, its mode 2)
    uint32_t NamePage = 0U;
    int32_t NameLength = 0;
    uint16_t NameUnits[8] = {};
    // The alphabets as the game filled them: 0 lower case, 1 capitals, 2 shifted (symbols, capitals), 3 accented
    uint16_t Alphabet[4][56] = {};
    bool Choosing = false;   // The title's two-version choice (variant 1)
    uint32_t Version = 0U;
    uint8_t VersionPhase = 0U, VersionCard = 0U, VersionVariant = 0U;
    uint8_t VersionInput = 0U;   // +0x07: the cards take a touch or a button (set a second into the choice)
    uint8_t Busy = 0U;
    uint32_t Handle = 0U;
    SlotInfo Slots[3];
    // The board's layout as the game moves it (FileSelect's draw, linear steps a frame): its three cards' places on
    // the lower screen (the file list's slots; the chosen file's card; the copy's two target rows), and its layout
    // elements' offsets - the action page's buttons slid in or out across (Start, Copy, Erase as one), each button's
    // press (down 2), the question box sliding up as the board comes in
    float CardX[3] = {16.0F, 16.0F, 16.0F}, CardY[3] = {48.0F, 100.0F, 152.0F};
    float ButtonsX = 0.0F;
    float PressY[4] = {};   // Start, Copy, Erase, Back
    float PromptOffset = 0.0F;
};

float AsFloat(uint32_t bits) {
    float value = 0.0F;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

std::string Utf8(const uint16_t* units, size_t count) {
    std::string out;
    for (size_t at = 0; at < count && units[at] != 0U; ++at) {
        const uint32_t c = units[at];
        if (c < 0x80U) {
            out.push_back(static_cast<char>(c));
        } else if (c < 0x800U) {
            out.push_back(static_cast<char>(0xC0U | (c >> 6U)));
            out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
        } else {
            out.push_back(static_cast<char>(0xE0U | (c >> 12U)));
            out.push_back(static_cast<char>(0x80U | ((c >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

GameRead ReadGame(oot3d::recomp::a32::MemoryBus& memory) {
    GameRead r;
    uint32_t game = 0U;
    if (memory.Read32(kGamePointer, &game) && game != 0U) (void)memory.Read8(game + 0x100U, &r.Kind);
    (void)memory.Read32(kGameMode, &r.Mode);
    (void)memory.Read32(kOwner + 0x10U, &r.State);
    (void)memory.Read32(kOwner + 0x14U, &r.Selected);
    (void)memory.Read32(kOwner + 0x18U, &r.Choice);
    (void)memory.Read32(kOwner + 0x1CU, &r.CopyRow);
    (void)memory.Read32(kOwner + 0x20U, &r.Answer20);
    (void)memory.Read32(kOwner + 0x24U, &r.Answer24);
    (void)memory.Read32(kOwner + 0x48U, &r.PromptTarget);
    (void)memory.Read32(kOwner + 0x4CU, &r.PromptY);
    (void)memory.Read32(kOwner + 0x50U, &r.PromptSpeed);
    (void)memory.Read32(kOwner + 0x54U, &r.Latch);
    uint8_t mark0 = 0U, mark1 = 0U;
    (void)memory.Read8(kBankMark, &mark0);
    (void)memory.Read8(kBankMark + 0x1FU, &mark1);
    r.Mq = mark0 == kQuestAvailable && mark1 == 0xEFU;
    for (uint32_t file = 0; file < 6U; ++file) (void)memory.Read32(kValid + file * 4U, &r.Valid[file]);
    (void)memory.Read32(kNameEntry + 0x04U, &r.NameState);
    if (memory.Read32(kVersionOwner, &r.Version) && r.Version != 0U) {
        (void)memory.Read8(r.Version + 0x04U, &r.VersionPhase);
        (void)memory.Read8(r.Version + 0x05U, &r.VersionCard);
        (void)memory.Read8(r.Version + 0x06U, &r.VersionVariant);
        (void)memory.Read8(r.Version + 0x07U, &r.VersionInput);
    }
    (void)memory.Read8(kBusy, &r.Busy);
    (void)memory.Read32(kWriteHandle, &r.Handle);
    r.Naming = r.Kind == 5U && r.Mode == 2U && r.NameState != 0U;
    if (r.Naming) {
        uint32_t length = 0U;
        (void)memory.Read32(kNameEntry + 0x08U, &r.NamePage);
        (void)memory.Read32(kNameEntry + 0x24U, &length);
        r.NameLength = static_cast<int32_t>(length);
        for (uint32_t unit = 0; unit < 8U; ++unit) (void)memory.Read16(kNameBuffer + unit * 2U, &r.NameUnits[unit]);
        for (uint32_t page = 0; page < 4U; ++page)
            for (uint32_t unit = 0; unit < 56U; ++unit)
                (void)memory.Read16(kAlphabets + page * 0x200U + unit * 2U, &r.Alphabet[page][unit]);
    }
    // Its mode 1; 2 once the chosen card leaves (phase 6 on, the file select being prepared)
    r.Choosing = r.Kind != 5U && (r.Mode == 1U || r.Mode == 2U) && r.Version != 0U && r.VersionVariant == 1U;
    r.Active = r.Kind == 5U && r.Mode == 2U && r.State != 0U;
    if (!r.Active) return r;
    for (uint32_t card = 0; card < 3U; ++card) {
        uint32_t x = 0U, y = 0U;
        (void)memory.Read32(kCardNowX + card * 4U, &x);
        (void)memory.Read32(kCardNowY + card * 4U, &y);
        r.CardX[card] = std::isfinite(AsFloat(x)) ? AsFloat(x) : 0.0F;
        r.CardY[card] = std::isfinite(AsFloat(y)) ? AsFloat(y) : 0.0F;
    }
    if (uint32_t layout = 0U, offsets = 0U; memory.Read32(kOwner + 0x30U, &layout) && layout != 0U &&
                                             memory.Read32(layout + 0x1CU, &offsets) && offsets != 0U) {
        const auto element = [&](uint32_t at, bool down) {
            uint32_t bits = 0U;
            (void)memory.Read32(offsets + at * 8U + (down ? 4U : 0U), &bits);
            const float value = AsFloat(bits);
            return std::isfinite(value) ? value : 0.0F;
        };
        r.ButtonsX = element(kButtonsElement, false);
        for (int button = 0; button < 4; ++button) r.PressY[button] = element(kPressElements[button], true);
        r.PromptOffset = element(kPromptElement, true);
    }
    const uint32_t bank = r.Mq ? 3U : 0U;
    for (uint32_t slot = 0; slot < 3U; ++slot) {
        auto& s = r.Slots[slot];
        s.Used = r.Valid[bank + slot] != 0U;
        if (!s.Used) continue;
        const uint32_t at = kSlots + (bank + slot) * kSlotSize;
        uint16_t name[8] = {};
        for (uint32_t unit = 0; unit < 8U; ++unit) (void)memory.Read16(at + 0x1CU + unit * 2U, &name[unit]);
        s.Name = Utf8(name, 8U);
        std::copy(std::begin(name), std::end(name), s.Units.begin());
        uint32_t age = 0U;
        uint16_t cap = 0U, health = 0U, scene = 0xFFFFU;
        uint8_t defence = 0U;
        (void)memory.Read32(at + 0x04U, &age);
        (void)memory.Read16(at + 0x42U, &cap);
        (void)memory.Read16(at + 0x44U, &health);
        (void)memory.Read8(at + 0x51U, &defence);
        (void)memory.Read16(at + 0x7EU, &scene);
        (void)memory.Read32(at + 0xBCU, &s.Quest);
        (void)memory.Read32(at + 0x13BCU, &s.Year);
        (void)memory.Read32(at + 0x13C0U, &s.Month);
        (void)memory.Read32(at + 0x13C4U, &s.Day);
        (void)memory.Read32(at + 0x13C8U, &s.Hour);
        (void)memory.Read32(at + 0x13CCU, &s.Minute);
        s.Child = age != 0U;
        uint32_t entrance = 0, movie = 0;
        s.Fresh = memory.Read32(at, &entrance) && memory.Read32(at + 8U, &movie) &&
                  Randomizer::FreshOpening(entrance, age, movie);
        s.Capacity = static_cast<int16_t>(cap), s.Health = static_cast<int16_t>(health);
        s.DoubleDefence = defence != 0U;
        s.Scene = static_cast<int16_t>(scene);
    }
    return r;
}

// ---- the panel's screens -------------------------------------------------------------------------------------
enum class Screen : uint8_t { None, Files, Actions, CopyTarget, Working, Result, Display, Content, Cover, Question, Name, Version };
const char* ScreenName(Screen screen) {
    switch (screen) {
    case Screen::Files: return "files";
    case Screen::Actions: return "actions";
    case Screen::CopyTarget: return "copy";
    case Screen::Working: return "working";
    case Screen::Result: return "result";
    case Screen::Display: return "display";
    case Screen::Content: return "content";
    case Screen::Cover: return "cover";
    case Screen::Question: return "confirm";
    case Screen::Name: return "name";
    case Screen::Version: return "version";
    default: return "none";
    }
}

struct Hit {
    float X, Y, W, H;
    int Id;
};
enum : int { kHitSlot = 10, kHitBack = 20, kHitStart = 21, kHitCopy = 22, kHitErase = 23, kHitKeep = 24, kHitDo = 25,
             kHitOk = 26, kHitOptions = 27, kHitDetails = 28, kHitSpoiler = 29, kHitTarget = 30, kHitDetailsPage = 33, kHitNotesBefore = 34, kHitNotesAfter = 35,
             // The name entry: its keys (+ the key's place in the page's list), backspace, Caps, Shift, the two
             // pages' tabs, OK, Cancel; the version choice's cards (+ 0 normal, + 1 Master Quest)
             kHitBackspace = 40, kHitCaps, kHitShift, kHitTabLetters, kHitTabAccents, kHitNameOk, kHitNameCancel,
             kHitCard = 50, kHitUpdate = 52, kHitTheatre, kHitCinematics,
             kHitStandard, kHitRandom, kHitRoll, kHitValidate, kHitQuit, kHitDigit = 60, kHitOptionsPool = 70,
             kHitShareCode, kHitVrRules, kHitClearCode, kHitKey = 100,
             kHitIntro = 308, kHitEnemies, kHitMaxRupees, kHitOriginal = 312, kHitExpanded, kHitNextList = 320, kHitNextLines = 322, kHitNextPick, kHitPoolTab = 340,
             kHitMainSection = 350, kHitExclude = 370, kHitStarter = 500, kHitRemoveStarter = 600, kHitHeartsDown = 700, kHitHeartsUp,
             kHitRandomGrants, kHitTypes, kHitAmountDown, kHitAmountUp, kHitOmit = 710,
             kHitPresets = 430, kHitPresetLoad, kHitPresetSave, kHitPresetDelete, kHitPresetNew, kHitPresetPage,
             kHitPresetSlot = 440,
             // A line of the settings, its number's minus, and an entry of the list being picked from
             kHitLine = 800, kHitLineLess = 830, kHitPick = 1100,
             // An area of the location picker, its next page, all of one area, and a location
             kHitArea = 1200, kHitAreaPage = 1290, kHitAreaAll, kHitPlace = 1300 };

// The game's lower screen as Reframed lays it on the upper picture: 70% of its size, its left edge 12 top-screen
// pixels in from the 400-wide top screen's, its top 44 down; the canvas (W x 240) holds the top screen centred
struct Rect {
    float X, Y, W, H;
};
// The game's own controls on its lower screen (x, y, w, h): the touch rectangles its states test (0x33F428(x, y, w,
// h, mode): mode 1 a press on it, mode 2 its release there) and, for the drawn stones, the sizes the game draws at
constexpr Rect kListHeading{75.0F, 13.0F, 172.0F, 22.0F}, kWideHeading{16.0F, 13.0F, 288.0F, 22.0F};
constexpr Rect kSlotRects[3] = {{16.0F, 48.0F, 288.0F, 44.0F}, {16.0F, 100.0F, 288.0F, 44.0F}, {16.0F, 152.0F, 288.0F, 44.0F}};
constexpr Rect kBack{4.0F, 204.0F, 52.0F, 32.0F};
constexpr Rect kFileCard{16.0F, 56.0F, 288.0F, 44.0F};   // The chosen file on the action page and the questions
constexpr Rect kTargetRows[2] = {{16.0F, 56.0F, 288.0F, 44.0F}, {16.0F, 116.0F, 288.0F, 44.0F}};
constexpr Rect kStartTouch{98.0F, 106.0F, 124.0F, 52.0F}, kCopyTouch{70.0F, 162.0F, 84.0F, 36.0F},
    kEraseTouch{166.0F, 162.0F, 84.0F, 36.0F};
constexpr Rect kStartDrawn{122.0F, 117.0F, 76.0F, 30.0F}, kCopyDrawn{80.0F, 167.0F, 66.0F, 26.0F},
    kEraseDrawn{174.0F, 167.0F, 66.0F, 26.0F};
constexpr Rect kDetailsDrawn{110.0F, 203.0F, 100.0F, 26.0F};    // Not one of the game's: a randomizer file's own page
// The questions' two buttons (states 17, 22, 37, 41): touched at (36, 120) and (164, 120), 120 x 52; drawn 74 x 30
constexpr Rect kAnswerLeft{36.0F, 120.0F, 120.0F, 52.0F}, kAnswerRight{164.0F, 120.0F, 120.0F, 52.0F};
constexpr Rect kAnswerLeftDrawn{60.0F, 127.0F, 74.0F, 30.0F}, kAnswerRightDrawn{187.0F, 127.0F, 74.0F, 30.0F};
constexpr Rect kNote{16.0F, 170.0F, 288.0F, 28.0F};
// Centre this row under the three file cards. Other screens keep their original Back position.
constexpr float kFileRowX = (320.0F - (kBack.W + 6.0F + 78.0F + 6.0F + 88.0F)) * 0.5F;
constexpr Rect kFileBack{kFileRowX, kBack.Y, kBack.W, kBack.H};
constexpr Rect kOptionsDrawn{kFileBack.X + kFileBack.W + 6.0F, kBack.Y, 78.0F, kBack.H};
constexpr Rect kQuitDrawn{kOptionsDrawn.X + kOptionsDrawn.W + 6.0F, kBack.Y, 88.0F, kBack.H};
// The name entry's own (NameEntry_UpdateTouchSelection 0x2E83EC): Cancel and OK under the keyboard, and its
// question's Yes (as drawn: the right of the two, No on the left)
constexpr Rect kNameCancelTouch{4.0F, 204.0F, 96.0F, 32.0F}, kNameOkTouch{220.0F, 204.0F, 96.0F, 32.0F};
constexpr Rect kNameYesTouch{162.0F, 89.0F, 116.0F, 46.0F};
// The version choice's cards (OmoteUraSelector 0x44C300: a press highlights, the release there chooses)
constexpr Rect kVersionTouch[2] = {{14.0F, 46.0F, 138.0F, 184.0F}, {168.0F, 46.0F, 138.0F, 184.0F}};

// The driver: one input given to the game, held kHoldFrames host frames, then let go; done when the game's state
// moves on from `From`. A choice is a script of such inputs, each given once the game is in its state (and its
// prompt has stopped sliding); a step not reached in kStepTimeout, or an input not taken in kDriveTimeout,
// abandons the script (logged) and the panel follows the game from there.
enum class Input : uint8_t { None, Touch, A, B, Left, Right, Start };
struct Drive {
    Input Kind = Input::None;
    uint16_t X = 0U, Y = 0U;   // The touch, lower-screen pixels
    uint32_t From = 0U;
    int Frames = 0;
    std::chrono::steady_clock::time_point Since{};
    const char* What = "";
};
struct Step {
    uint32_t At = 0U;   // Where the game is for the input (Where below)
    Input Kind = Input::None;
    Rect Touch{};
    const char* What = "";
    bool WriteName = false;   // The panel's name into the name entry's buffer first
};
constexpr int kHoldFrames = 8, kSettleFrames = 6;
constexpr auto kDriveTimeout = std::chrono::milliseconds(2000);
constexpr auto kStepTimeout = std::chrono::milliseconds(4000);

// The panel's own question, before anything is given to the game
enum class Ask : uint8_t { None, CopyTo, Overwrite, Erase, Name, Update, Quit, Adventure, Seed, Pool, Code, PresetName, Details };

struct TestStep {
    std::string Screen;
    int Frames = 0;
    float X = 0.0F, Y = 0.0F;
    bool Back = false, Hover = false, Done = false;
    int Visit = -1;   // The screen's visit it was used on
};

struct State {
    GameRead Game;
    uint32_t LastState = 0U;
    int StateFrames = 0;   // Since the game's state (or its prompt's settling) last changed
    Screen Shown = Screen::None, Last = Screen::None;
    int ScreenFrames = 0, Visit = 0;   // Since the screen came up; its count
    std::vector<Hit> Hits;
    int Hover = 0;
    bool WasPressed = true, WasBack = true;
    Drive Driving;
    std::vector<Step> Script;
    size_t ScriptAt = 0U;
    std::chrono::steady_clock::time_point StepSince{};
    Ask Asking = Ask::None;
    int AskTarget = -1;   // The slot the question is about (0..2)
    int AskRow = -1;      // Copy: the target's row on the game's list
    int DisplayFile = -1;   // The newly created file (including its bank) awaiting its cutscene and content choices
    bool ContentAsked = false;   // The cutscene choice is made, the content's is next
    bool DisplayFailed = false;
    std::string SeedText;
    std::string CodeText;
    const char* CodeError = nullptr;
    uint32_t Seed = 0;
    Randomizer::Layout Rule = Randomizer::Pages::NewGame(false);
    Randomizer::Layout Made;    // The rules of the seed which was made, its random ones drawn
    bool PickingTypes = false;
    int PoolTab = 0, StartSection = 0;
    // The section shown on each tab and its page of lines. Then the list being
    // picked from, if any, and its page.
    std::array<int, 4> Section{};
    unsigned LinePage = 0;
    int Picking = -1;
    unsigned PickPage = 0;
    std::array<unsigned, 2> ListPage{};
    // The area of the location picker which is open, or none, and the areas' page
    int Area = -1;
    unsigned AreaPage = 0;
    Randomizer::Placement Placed;   // The full item pool of Seed and Rule
    unsigned DetailsPage = 0;       // Of the settings of an existing file
    std::string DetailsNotice;
    unsigned NotesPage = 0;         // Of the newer release's notes
    int PresetIndex = -1, PresetAction = 0;
    unsigned PresetPage = 0;
    std::string PresetNotice;
    std::vector<uint16_t> PresetName;
    bool SeedError = false;
    bool Writing = false;
    bool QuitWanted = false;
    bool OptionsWanted = false;   // Options chosen (TakeVrFileSelectOptions)
    // The name entry's panel: the name typed (UTF-16), as read from the game's buffer when it opened; the
    // letters' alphabet (0 lower case, 1 Caps), Shift (the next key from the shifted alphabet), the accents' page
    std::vector<uint16_t> Name;
    bool NameLoaded = false, Caps = false, Shift = false, Accents = false;
    std::vector<TestStep> Tests;
    bool TestsRead = false;
    int TestStartFrames = 0;    // Tests: START held for the game this many more frames
    int VersionReadyFrames = 0; // Tests: frames since the version cards began to take a touch
} g;

// Where the game is, one number for the driver's steps: the file select's state; the name entry's 1000 + state * 10
// + page; the version choice's 2000 + phase * 10 + the card it has chosen
uint32_t Where(const GameRead& r) {
    if (r.Naming) return 1000U + std::min(r.NameState, 99U) * 10U + std::min(r.NamePage, 9U);
    if (r.Choosing) return 2000U + std::min<uint32_t>(r.VersionPhase, 99U) * 10U + (r.VersionCard != 0U ? 1U : 0U);
    return r.State;
}
constexpr uint32_t kAnyKeyboard = 0xFFFFFFFFU;   // A step for either keyboard page (1042, 1043)
bool AtStep(const GameRead& r, uint32_t at) {
    const uint32_t where = Where(r);
    return at == kAnyKeyboard ? where == 1042U || where == 1043U : where == at;
}

// The version choice takes the cards' touches and the buttons only once its cards are in and it has let them (as the
// game: the choice's phase 8 with its +0x07 set); while they come in or go, nothing is given to it
bool VersionTakesInput(const GameRead& r) { return r.Choosing && r.VersionPhase == 8U && r.VersionInput != 0U; }

bool Settled(const GameRead& r) { return r.Naming || r.Choosing || r.PromptY == r.PromptTarget; }
bool Scripted() { return g.ScriptAt < g.Script.size() || g.Driving.Kind != Input::None; }

// The copy's targets, in the game's order on its list (state 14): the bank's other two slots
int CopyTarget(const GameRead& r, int row) {
    const int from = static_cast<int>(std::min(r.Selected, 2U));
    int seen = 0;
    for (int slot = 0; slot < 3; ++slot) {
        if (slot == from) continue;
        if (seen++ == row) return slot;
    }
    return -1;
}

// What the game is doing, as the panel shows it. FileSelect_Update's states:
//  1, 2       the slots read (again after a copy or an erase), the board coming in
//  3          the file list: a used slot chosen 4 -> 7 -> 8, an empty one 5 (the name entry), B 11 (the title)
//  8          the action page (7 coming in): Start 10 (the game begins), Copy 12 -> 13 -> 14, Erase 34.. -> 37, B 3
//  14         the copy's target list: an empty target 25 -> 26 (the write) -> 28 -> 32; a used one 16 -> 17
//  17         "overwrite?" (Cancel left, Overwrite right): 20 -> 21 -> 22; Cancel 18 -> 14
//  22         "are you sure?" (Overwrite left, Cancel right): 24 -> 25 -> 26 -> 28 -> 32; Cancel 19 -> 7
//  32         copied (Back, or A): 1
//  37         "erase?" (No left, Yes right): 38.. -> 41; 41 "are you sure?" (Yes left, No right): 42.. -> 44 (the
//             erase) -> 47 erased (Back, or A): 1
// A question state is the panel's only while it answers it (its script); reached otherwise (a keyboard on the
// PC), it is the game's own screen.
Screen ScreenFor(const GameRead& r, Screen last) {
    const bool ours = last != Screen::None;
    // The version choice: from the cards' coming in (phase 3) until they have left (6)
    if (r.Choosing) return r.VersionPhase >= 3U && r.VersionPhase <= 8U ? Screen::Version : Screen::None;
    // The name entry: its keyboard pages the panel's; its "Is this name OK?" only while the panel's script answers it; the save
    if (r.Naming) {
        if (r.NameState == 4U && (r.NamePage == 2U || r.NamePage == 3U)) return Screen::Name;
        if (r.NameState == 4U && r.NamePage == 4U) return ours && Scripted() ? Screen::Cover : Screen::None;
        // The save made (its file valid, nothing written): the game's "Save completed." waits for a press
        if (r.NameState == 4U && r.NamePage == 6U && r.Busy == 0U && r.Handle == 0U)
            return ours ? Screen::Result : Screen::None;
        if ((r.NameState == 4U && r.NamePage >= 5U) || r.NameState == 9U || r.NameState == 10U)
            return ours ? Screen::Working : Screen::None;
        return ours ? Screen::Cover : Screen::None;
    }
    // Between the file select's states (the name entry closing, the board coming back)
    if (r.Kind == 5U && r.Mode == 2U && r.State == 0U) return ours ? Screen::Cover : Screen::None;
    if (!r.Active) return Screen::None;
    switch (r.State) {
    case 3: return Screen::Files;
    case 8: return Screen::Actions;
    case 14: return Screen::CopyTarget;
    case 25: case 26: case 27: case 28: case 42: case 43: case 44: return Screen::Working;
    case 32: case 47: return Screen::Result;
    case 2: return Screen::Cover;
    case 10: case 11: return ours ? Screen::Cover : Screen::None;   // Start taken: the game's board fades out unseen
    case 1: case 4: case 7: case 9: case 12: case 13: case 15: case 19:
    case 24:   // Both copy questions answered; the write follows
        return ours ? Screen::Cover : Screen::None;
    case 16: case 17: case 18: case 20: case 21: case 22:
    case 34: case 36: case 37: case 38: case 39: case 40: case 41:
        return ours && Scripted() ? Screen::Cover : Screen::None;
    default: return Screen::None;
    }
}

// ---- the trace (TRIAEVUM_VR_FILESELECT_TRACE) ---------------------------------------------------------------
void Trace(const GameRead& r) {
    static const bool trace = std::getenv("TRIAEVUM_VR_FILESELECT_TRACE") != nullptr;
    if (!trace) return;
    char text[640];
    std::snprintf(text, sizeof text,
                  "kind %u mode %u state %u sel %u choice %u row %u answer %u/%u latch %u mq %d valid %u%u%u/%u%u%u "
                  "name %u/%u version %08X phase %u card %u variant %u busy %u handle %08X settled %d",
                  unsigned(r.Kind), unsigned(r.Mode), unsigned(r.State), unsigned(r.Selected), unsigned(r.Choice),
                  unsigned(r.CopyRow), unsigned(r.Answer20), unsigned(r.Answer24), unsigned(r.Latch), int(r.Mq),
                  unsigned(r.Valid[0] != 0U), unsigned(r.Valid[1] != 0U), unsigned(r.Valid[2] != 0U),
                  unsigned(r.Valid[3] != 0U), unsigned(r.Valid[4] != 0U), unsigned(r.Valid[5] != 0U),
                  unsigned(r.NameState), unsigned(r.NamePage), unsigned(r.Version), unsigned(r.VersionPhase), unsigned(r.VersionCard),
                  unsigned(r.VersionVariant), unsigned(r.Busy), unsigned(r.Handle), int(Settled(r)));
    static std::string last;
    if (last != text) {
        last = text;
        std::fprintf(stderr, "TRIAEVUM_VR file select trace: %s | prompt %.2f -> %.2f speed %.2f (%08X %08X)\n", text,
                     AsFloat(r.PromptY), AsFloat(r.PromptTarget), AsFloat(r.PromptSpeed), unsigned(r.PromptY),
                     unsigned(r.PromptTarget));
    }
}

// ---- probe (TRIAEVUM_VR_FILESELECT_PROBE): the name entry's and the version choice's words, raw test touches ----
struct Probe {
    bool Read = false, Dumped = false;
    uint32_t Frames = 0U;          // Since the name entry or the version choice began (the probe's clock)
    struct Touch { uint32_t At; uint16_t X, Y; };
    std::vector<Touch> Touches;    // "<frame>:<x>,<y>;..." held 8 frames from <frame>
    std::string Last;
} gProbe;

void ProbeUpdate(oot3d::recomp::a32::MemoryBus& memory, const GameRead& r) {
    static const char* probe = std::getenv("TRIAEVUM_VR_FILESELECT_PROBE");
    if (probe == nullptr) return;
    if (!gProbe.Read) {
        gProbe.Read = true;
        for (const char* p = probe; *p != '\0';) {
            unsigned at = 0U, x = 0U, y = 0U;
            if (std::sscanf(p, "%u:%u,%u", &at, &x, &y) == 3)
                gProbe.Touches.push_back({at, static_cast<uint16_t>(x), static_cast<uint16_t>(y)});
            const char* end = std::strchr(p, ';');
            if (end == nullptr) break;
            p = end + 1;
        }
    }
    const bool naming = r.NameState != 0U;
    const bool choosing = r.Version != 0U && r.VersionPhase >= 3U && r.VersionPhase <= 8U;
    // TRIAEVUM_VR_FILESELECT_PROBE_VERSION: the version choice's clock (else the name entry's)
    static const bool version = std::getenv("TRIAEVUM_VR_FILESELECT_PROBE_VERSION") != nullptr;
    if (version ? !choosing : !naming) return;
    ++gProbe.Frames;
    uint32_t w[16] = {};
    for (uint32_t i = 0; i < 16U; ++i) (void)memory.Read32(kNameEntry + i * 4U, &w[i]);
    uint16_t name[8] = {};
    for (uint32_t i = 0; i < 8U; ++i) (void)memory.Read16(0x0055BE4CU + i * 2U, &name[i]);
    char text[512];
    std::snprintf(text, sizeof text,
                  "state %u page %u w0C %d col %d row %d w18 %d w1C %d w20 %d len %d action %d confirm %d touch %d "
                  "w34 %d w38 %d timer %d | name %04X %04X %04X %04X %04X %04X %04X %04X | version phase %u card %u",
                  unsigned(w[1]), unsigned(w[2]), int(w[3]), int(w[4]), int(w[5]), int(w[6]), int(w[7]), int(w[8]),
                  int(w[9]), int(w[10]), int(w[11]), int(w[12]), int(w[13]), int(w[14]), int(w[15]), name[0], name[1],
                  name[2], name[3], name[4], name[5], name[6], name[7], unsigned(r.VersionPhase), unsigned(r.VersionCard));
    if (gProbe.Last != text) {
        gProbe.Last = text;
        std::fprintf(stderr, "TRIAEVUM_VR file select probe @%u: %s\n", gProbe.Frames, text);
    }
    if (choosing && !gProbe.Dumped && r.VersionPhase == 8U && gProbe.Frames > 60U) {
        gProbe.Dumped = true;
        // The version choice's owner and what it points at: each word, and for heap pointers their first words
        uint32_t owner = 0U;
        (void)memory.Read32(0x0050BB50U, &owner);
        for (uint32_t off = 0; off < 0x800U; off += 4U) {
            uint32_t v = 0U;
            (void)memory.Read32(owner + off, &v);
            std::string line;
            char cell[64];
            std::snprintf(cell, sizeof cell, "+%03X %08X", off, v);
            line = cell;
            if (v >= 0x08000000U && v < 0x10000000U) {
                for (uint32_t k = 0; k < 12U; ++k) {
                    uint32_t u = 0U;
                    (void)memory.Read32(v + k * 4U, &u);
                    std::snprintf(cell, sizeof cell, " %08X", u);
                    line += cell;
                }
            }
            std::fprintf(stderr, "TRIAEVUM_VR file select probe: owner %s\n", line.c_str());
        }
    }
    if (naming && !gProbe.Dumped && gProbe.Frames > 60U) {
        gProbe.Dumped = true;
        // The keyboard's four alphabets (0x55B64C, 0x200 bytes each), as the game filled them
        for (uint32_t page = 0; page < 4U; ++page) {
            std::string line;
            for (uint32_t unit = 0; unit < 0x100U; ++unit) {
                uint16_t c = 0U;
                (void)memory.Read16(0x0055B64CU + page * 0x200U + unit * 2U, &c);
                char cell[16];
                if (c >= 0x20U && c < 0x7FU) std::snprintf(cell, sizeof cell, "%c", char(c));
                else std::snprintf(cell, sizeof cell, "<%X>", unsigned(c));
                line += cell;
            }
            std::fprintf(stderr, "TRIAEVUM_VR file select probe: alphabet %u: %s\n", page, line.c_str());
        }
    }
}

// ---- the animation trace (TRIAEVUM_VR_TITLE_ANIM_TRACE): the game's own moving parts, each change with its time ----
// The version choice's owner (phase, input flag, timer, speed, the cards' and shadows' x/y/alpha, the banner's) and
// the file select's (its state and counters, the three slots' current place and speed, every layout element's
// translation), so the panel's animations can be checked against the game's frame by frame.
void AnimTrace(oot3d::recomp::a32::MemoryBus& memory, const GameRead& r) {
    static const bool trace = std::getenv("TRIAEVUM_VR_TITLE_ANIM_TRACE") != nullptr;
    if (!trace) return;
    static const auto start = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    char text[1024];
    if (r.Version != 0U) {
        const auto f = [&](uint32_t at) { uint32_t v = 0U; (void)memory.Read32(r.Version + at, &v); return AsFloat(v); };
        uint8_t input = 0U, links = 0U;
        uint32_t timer = 0U;
        (void)memory.Read8(r.Version + 0x07U, &input);
        (void)memory.Read8(r.Version + 0x0FU, &links);
        (void)memory.Read32(r.Version + 0x470U, &timer);
        std::snprintf(text, sizeof text,
                      "phase %u card %u input %u links %u timer %d speed %.3f blink %.3f | card0 %.1f,%.1f a%.3f card1 %.1f,%.1f "
                      "a%.3f shadow0 %.1f,%.1f shadow1 %.1f,%.1f | banner a%.3f sx%.3f press a%.3f | strip %.1f,%.1f a%.3f",
                      unsigned(r.VersionPhase), unsigned(r.VersionCard), unsigned(input), unsigned(links), int(timer),
                      f(0x10U), f(0x14U), f(0x58U), f(0x5CU), f(0x58U + 0x38U), f(0x94U), f(0x98U), f(0x94U + 0x38U),
                      f(0x1FCU), f(0x200U), f(0x238U), f(0x23CU), f(0xD0U + 0x38U), f(0xF8U), f(0x10CU + 0x38U),
                      f(0x148U), f(0x14CU), f(0x148U + 0x38U));
        static std::string last;
        if (last != text) {
            last = text;
            std::fprintf(stderr, "TRIAEVUM_VR anim trace @%.1f version: %s\n", ms, text);
        }
    }
    if (r.Kind != 5U) return;
    // The slots' place (0x55B5E0 target x[3], target y[3], current x[3], current y[3], speed x[3], speed y[3])
    float slot[18];
    for (uint32_t i = 0; i < 18U; ++i) {
        uint32_t v = 0U;
        (void)memory.Read32(0x0055B5E0U + i * 4U, &v);
        slot[i] = AsFloat(v);
    }
    uint32_t counter = 0U, direction = 0U;
    (void)memory.Read32(kOwner + 0x28U, &counter);
    (void)memory.Read32(kOwner + 0x2CU, &direction);
    std::snprintf(text, sizeof text,
                  "state %u sel %u counter %d dir %d prompt %.1f->%.1f v%.1f | slot cur %.0f,%.0f %.0f,%.0f %.0f,%.0f "
                  "target %.0f,%.0f %.0f,%.0f %.0f,%.0f speed %.0f,%.0f %.0f,%.0f %.0f,%.0f",
                  unsigned(r.State), unsigned(r.Selected), int(counter), int(direction), AsFloat(r.PromptY),
                  AsFloat(r.PromptTarget), AsFloat(r.PromptSpeed), slot[6], slot[9], slot[7], slot[10], slot[8], slot[11],
                  slot[0], slot[3], slot[1], slot[4], slot[2], slot[5], slot[12], slot[15], slot[13], slot[16], slot[14],
                  slot[17]);
    static std::string lastBoard;
    if (lastBoard != text) {
        lastBoard = text;
        std::fprintf(stderr, "TRIAEVUM_VR anim trace @%.1f board: %s\n", ms, text);
    }
    // The layout's elements (owner +0x30; +0x1C an x, y per element): each one that moved
    uint32_t layout = 0U, places = 0U;
    if (!memory.Read32(kOwner + 0x30U, &layout) || layout == 0U || !memory.Read32(layout + 0x1CU, &places) || places == 0U)
        return;
    static float seen[184][2];
    static bool seenAny = false;
    std::string moved;
    for (uint32_t e = 0; e < 184U; ++e) {
        uint32_t x = 0U, y = 0U;
        (void)memory.Read32(places + e * 8U, &x);
        (void)memory.Read32(places + e * 8U + 4U, &y);
        const float fx = AsFloat(x), fy = AsFloat(y);
        if (!seenAny || fx != seen[e][0] || fy != seen[e][1]) {
            char cell[48];
            std::snprintf(cell, sizeof cell, " %u:%.0f,%.0f", unsigned(e), fx, fy);
            moved += cell;
            seen[e][0] = fx, seen[e][1] = fy;
        }
    }
    seenAny = true;
    if (!moved.empty()) std::fprintf(stderr, "TRIAEVUM_VR anim trace @%.1f elements:%s\n", ms, moved.c_str());
}

// The probe's raw touch for this frame, if any
bool ProbeTouch(uint16_t* x, uint16_t* y) {
    for (const auto& touch : gProbe.Touches)
        if (gProbe.Frames >= touch.At && gProbe.Frames < touch.At + 8U) return *x = touch.X, *y = touch.Y, true;
    return false;
}

// ---- tests (TRIAEVUM_VR_TEST_FILESELECT) -----------------------------------------------------------------------
void ReadTests() {
    if (g.TestsRead) return;
    g.TestsRead = true;
    const char* text = std::getenv("TRIAEVUM_VR_TEST_FILESELECT");
    while (text != nullptr && *text != '\0') {
        const char* end = std::strchr(text, ';');
        std::string entry = end != nullptr ? std::string(text, end) : std::string(text);
        text = end != nullptr ? end + 1 : text + std::strlen(text);
        const size_t plus = entry.find('+'), colon = entry.find(':');
        if (plus == std::string::npos || colon == std::string::npos || colon < plus) continue;
        TestStep step;
        step.Screen = entry.substr(0, plus);
        step.Frames = std::atoi(entry.c_str() + plus + 1);
        const std::string rest = entry.substr(colon + 1);
        if (rest == "B") {
            step.Back = true;
        } else {
            char hover = 0;
            if (std::sscanf(rest.c_str(), "%f,%f:%c", &step.X, &step.Y, &hover) < 2) continue;
            step.Hover = hover == 'h';
        }
        g.Tests.push_back(step);
    }
    if (!g.Tests.empty()) std::fprintf(stderr, "TRIAEVUM_VR file select: %zu test steps\n", g.Tests.size());
}

void ApplyTests(VrPauseInput& input) {
    ReadTests();
    const char* screen = ScreenName(g.Asking != Ask::None ? Screen::Question : g.Shown);
    for (auto& step : g.Tests) {
        if (step.Done || step.Screen != screen) continue;
        // The first step not yet used for this screen (a step begun on an earlier visit of it is over)
        if (step.Visit >= 0 && step.Visit != g.Visit) {
            step.Done = true;   // Its screen left before it ended
            continue;
        }
        // Pointing only: long enough for a picture; a click held for 10 frames (the panel's updates come at the
        // pictures' pace, which a slow PC run spaces out)
        const int span = step.Hover ? 90 : 20;
        // The version choice's steps count from when its cards take a touch (their coming in and the game's wait
        // before it lets them vary with the run)
        const int frames = g.Shown == Screen::Version ? g.VersionReadyFrames : g.ScreenFrames;
        if (frames >= step.Frames && frames < step.Frames + span) {
            if (step.Visit < 0) {
                std::fprintf(stderr, "TRIAEVUM_VR file select test: %s +%d %s (%.1f, %.1f)\n", screen, step.Frames,
                             step.Back ? "B" : "pointer", step.X, step.Y);
                // TRIAEVUM_VR_FILESELECT_TEST_DUMP=<step>[:<seconds>]: the numbered picture dumps begin as that step
                // (counted from 0) begins, plus the seconds - a transition's frames wherever the run's loading put it
                static const char* dumpAt = std::getenv("TRIAEVUM_VR_FILESELECT_TEST_DUMP");
                if (dumpAt != nullptr && std::isdigit(static_cast<unsigned char>(dumpAt[0])) &&
                    std::atoi(dumpAt) == static_cast<int>(&step - g.Tests.data())) {
                    const char* colon = std::strchr(dumpAt, ':');
                    Fast::Vr::HandSample clock;
                    const double now = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : 0.0;
                    Fast::Vr::DumpPicturesFrom(static_cast<float>(now + (colon != nullptr ? std::atof(colon + 1) : 0.0)));
                }
            }
            step.Visit = g.Visit;
            if (step.Back) {
                input.Back = frames >= step.Frames + 4;
            } else {
                input.PointerPresent = true, input.X = step.X, input.Y = step.Y;
                input.Pressed = !step.Hover && frames >= step.Frames + 4 && frames < step.Frames + 14;
            }
        }
        if (step.Visit == g.Visit && frames >= step.Frames + span) step.Done = true;
        return;
    }
}

// ---- drawing (the pause panel's stone and fonts) ---------------------------------------------------------------
enum : uint32_t { kLPanel = 0, kLCard = 2, kLRaise = 4, kLHover = 6, kLIcon = 8, kLText = 10 };
constexpr uint32_t kText = 0x3D2A14, kMute = 0x6D5330, kOutline = 0x1A2436, kLight = 0xEFE2C4;

UiColor Hex(uint32_t rgb, float alpha = 1.0F) {
    return {static_cast<float>((rgb >> 16) & 255U) / 255.0F, static_cast<float>((rgb >> 8) & 255U) / 255.0F,
            static_cast<float>(rgb & 255U) / 255.0F, alpha};
}

UiPrimitive Solid(UiColor color, uint32_t layer) {
    UiPrimitive p;
    p.subsystem = oot3d::ui::UiSubsystem::GameplayHud;
    p.role = oot3d::ui::UiPrimitiveRole::PauseBackground;
    p.color = color;
    p.layer = layer;
    return p;
}

void Fill(std::vector<UiPrimitive>& out, float x, float y, float w, float h, UiColor color, uint32_t layer) {
    if (w <= 0.0F || h <= 0.0F || color.alpha <= 0.0F) return;
    auto p = Solid(color, layer);
    p.destination = {x, y, w, h};
    out.push_back(std::move(p));
}

void Arc(std::vector<UiPrimitive>& out, float cx, float cy, float r, float from, UiColor color, uint32_t layer) {
    constexpr int kSegments = 6;
    constexpr float kQuarter = 1.5707963F;
    for (int i = 0; i < kSegments; ++i) {
        const float a0 = from + kQuarter * static_cast<float>(i) / kSegments;
        const float a1 = from + kQuarter * static_cast<float>(i + 1) / kSegments;
        const UiVertex c{cx, cy, 0.0F, 0.0F}, p0{cx + r * std::cos(a0), cy + r * std::sin(a0), 0.0F, 0.0F},
            p1{cx + r * std::cos(a1), cy + r * std::sin(a1), 0.0F, 0.0F};
        auto p = Solid(color, layer);
        p.destination = {cx - r, cy - r, 2.0F * r, 2.0F * r};
        p.corners = std::array<UiVertex, 4>{c, p0, p1, p1};
        out.push_back(std::move(p));
    }
}

void Round(std::vector<UiPrimitive>& out, float x, float y, float w, float h, float r, UiColor color, uint32_t layer) {
    if (w <= 0.0F || h <= 0.0F || color.alpha <= 0.0F) return;
    r = std::max(0.0F, std::min({r, w * 0.5F, h * 0.5F}));
    constexpr float kPi = 3.14159265F;
    Fill(out, x + r, y, w - 2.0F * r, h, color, layer);
    Fill(out, x, y + r, r, h - 2.0F * r, color, layer);
    Fill(out, x + w - r, y + r, r, h - 2.0F * r, color, layer);
    Arc(out, x + r, y + r, r, kPi, color, layer);
    Arc(out, x + w - r, y + r, r, 1.5F * kPi, color, layer);
    Arc(out, x + w - r, y + h - r, r, 0.0F, color, layer);
    Arc(out, x + r, y + h - r, r, 0.5F * kPi, color, layer);
}

// A stone (oot3d_vr_stone.h), 9-slice: corners kept, edges stretched along, the middle cut at the corners' scale
void Stone(std::vector<UiPrimitive>& out, VrStone stone, float x, float y, float w, float h, uint32_t layer,
           float edge = 0.0F) {
    const auto& t = VrStoneTextureOf(stone);
    const float tw = static_cast<float>(t.Width), th = static_cast<float>(t.Height), s = t.Slice;
    if (edge <= 0.0F) edge = std::min(h * 0.28F, t.Height == t.Width ? 9.0F : 11.0F);
    edge = std::min({edge, w * 0.5F, h * 0.5F});
    const float xs[4] = {x, x + edge, x + w - edge, x + w}, ys[4] = {y, y + edge, y + h - edge, y + h};
    const float perUnit = s / edge;
    const float midU = std::min(tw - 2.0F * s, (w - 2.0F * edge) * perUnit), midV = std::min(th - 2.0F * s, (h - 2.0F * edge) * perUnit);
    const float u0 = (tw - midU) * 0.5F, v0 = (th - midV) * 0.5F;
    const float uSpan[3][2] = {{0.0F, s}, {u0, u0 + midU}, {tw - s, tw}};
    const float vSpan[3][2] = {{0.0F, s}, {v0, v0 + midV}, {th - s, th}};
    oot3d::ui::UiTextureIdentity identity{0U, 0U, t.Name};
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) {
            if (xs[col + 1] <= xs[col] || ys[row + 1] <= ys[row]) continue;
            UiPrimitive p;
            p.subsystem = oot3d::ui::UiSubsystem::GameplayHud;
            p.role = oot3d::ui::UiPrimitiveRole::AssignedItem;
            p.color = {1.0F, 1.0F, 1.0F, 1.0F};
            p.layer = layer;
            p.texture = identity;
            p.destination = {xs[col], ys[row], xs[col + 1] - xs[col], ys[row + 1] - ys[row]};
            p.uv = {uSpan[col][0] / tw, vSpan[row][0] / th, (uSpan[col][1] - uSpan[col][0]) / tw,
                    (vSpan[row][1] - vSpan[row][0]) / th};
            out.push_back(std::move(p));
        }
}

float Text(std::vector<UiPrimitive>& out, float x, float mid, float size, uint32_t rgb, const std::string& text,
           Menu::TextAlign align = Menu::TextAlign::Left, bool heading = false, float alpha = 1.0F) {
    Menu::TextStyle style{heading ? Menu::FontStyle::Heading : Menu::FontStyle::Body, size, Hex(rgb, alpha), align, false,
                          kLText};
    return Menu::AppendText(out, style, x, mid + size * 0.36F, text);
}

float Measure(float size, const std::string& text, bool heading = false) {
    return Menu::MeasureText(heading ? Menu::FontStyle::Heading : Menu::FontStyle::Body, size, text);
}

float Fitted(float size, const std::string& text, float width, bool heading = true) {
    return std::min(size, size * width / std::max(1.0F, Measure(size, text, heading)));
}

void OutlinedText(std::vector<UiPrimitive>& out, float x, float mid, float size, const std::string& text,
                  Menu::TextAlign align = Menu::TextAlign::Center, bool heading = true) {
    const float o = std::max(0.35F, size * 0.07F);
    for (const auto [dx, dy] : {std::pair{-o, 0.0F}, std::pair{o, 0.0F}, std::pair{0.0F, -o}, std::pair{0.0F, o},
                                std::pair{o, o * 1.6F}})
        Text(out, x + dx, mid + dy, size, kOutline, text, align, heading);
    Text(out, x, mid, size, 0xFFFFFF, text, align, heading);
}

// Text straight on the new game pages' grey slab
void SlabText(std::vector<UiPrimitive>& out, float x, float mid, float size, const std::string& text,
              Menu::TextAlign align = Menu::TextAlign::Center, bool heading = true) {
    Text(out, x, mid, size, kOutline, text, align, heading);
}

// One atlas shared by all file cards. Each row is a quarter turn, so the
// animation still clips, scrolls and fades as a single ordinary card icon.
constexpr int kDieSteps = 16, kDieCell = 48;
constexpr char kDieTexture[] = "triaevum/host/vr/seed-die";

std::vector<uint8_t> DiePixels() {
    constexpr int width = kDieSteps * kDieCell;
    std::vector<uint8_t> pixels(width * 4 * kDieCell * 4);
    struct Face {
        float x, y, ux, uy, vx, vy;
        uint32_t colour;
        int pips;
    };
    for (int frame = 0; frame < 4 * kDieSteps; ++frame) {
        // Rotate the two horizontal edges of the three-quarter view.
        // The top is always one. Opposite side faces sum to seven.
        const float angle = frame * 1.57079633F / kDieSteps;
        const float c = std::cos(angle), s = std::sin(angle);
        const float ux = 35*c + 23*s, uy = 9*c - 12*s;
        const float vx = 23*c - 35*s, vy = -12*c - 9*s;
        const auto side = [](float x, float y, float dx, float dy, int pips) {
            const float light = std::clamp((std::abs(dx) - 23.0F) / 12.0F, 0.0F, 1.0F);
            const uint32_t gold = (uint32_t(213 + 42*light) << 16) | (uint32_t(134 + 71*light) << 8) |
                                  uint32_t(48 + 49*light);
            return Face{x, y, dx, dy, 0, 36, gold, pips};
        };
        const float x = 32 - (ux + vx) * 0.5F, y = 13.5F - (uy + vy) * 0.5F;
        const Face faces[] = {
            {x, y, ux, uy, vx, vy, 0xFFF4CB, 1},
            ux > 0 ? side(x, y, ux, uy, 5) : side(x + vx, y + vy, ux, uy, 2),
            vx > 0 ? side(x + ux, y + uy, vx, vy, 3) : side(x, y, vx, vy, 4),
        };
        const auto sample = [&](float px, float py) -> uint32_t {
            uint32_t colour = 0;
            for (const auto& f : faces) {
                const float det = f.ux * f.vy - f.uy * f.vx;
                if (std::abs(det) < 1.0F) continue;
                const float u = ((px - f.x) * f.vy - (py - f.y) * f.vx) / det - 0.5F;
                const float v = ((py - f.y) * f.ux - (px - f.x) * f.uy) / det - 0.5F;
                const float du = std::max(0.0F, std::abs(u) - 0.37F), dv = std::max(0.0F, std::abs(v) - 0.37F);
                const float d2 = du * du + dv * dv;
                if (d2 > 0.13F * 0.13F) {
                    if (d2 < 0.20F * 0.20F) colour = 0x39201B;
                    continue;
                }
                if (f.pips == 1) return u*u + v*v < 0.036F ? 0xBA2520 : f.colour;
                const float a = std::abs(u) - 0.25F, b = std::abs(v) - 0.25F;
                if (((f.pips & 1) && u*u + v*v < 0.0135F) ||
                    ((f.pips >= 4 || u*v < 0) && a*a + b*b < 0.0135F)) return 0x341822;
                return f.colour;
            }
            return colour;
        };
        for (int j = 0; j < kDieCell; ++j) for (int i = 0; i < kDieCell; ++i) {
            unsigned r = 0, g = 0, b = 0, n = 0;
            for (float dy : {0.25F, 0.75F}) for (float dx : {0.25F, 0.75F}) {
                // Leave a transparent gutter to keep adjacent frames out of the linear filter.
                constexpr float scale = 68.0F / kDieCell;
                const uint32_t rgb = sample((i + dx) * scale - 2, (j + dy) * scale - 2);
                if (!rgb) continue;
                r += rgb >> 16;
                g += (rgb >> 8) & 255;
                b += rgb & 255;
                ++n;
            }
            if (!n) continue;
            const int col = (frame % kDieSteps) * kDieCell + i, row = (frame / kDieSteps) * kDieCell + j;
            auto* p = pixels.data() + (row * width + col) * 4;
            p[0] = static_cast<uint8_t>(r / n);
            p[1] = static_cast<uint8_t>(g / n);
            p[2] = static_cast<uint8_t>(b / n);
            p[3] = static_cast<uint8_t>((n * 255 + 2) / 4);
        }
    }
    return pixels;
}

void SeedDie(std::vector<UiPrimitive>& out, float x, float y, float side) {
    static const auto texture = [] {
        Menu::RegisterHostUiTexture(kDieTexture, kDieSteps * kDieCell, 4 * kDieCell, DiePixels());
        return oot3d::ui::UiTextureIdentity{0U, 0U, kDieTexture};
    }();
    // A brief, low hop every 3 seconds. Keep neighbouring files in sync.
    using Clock = std::chrono::steady_clock;
    static const auto start = Clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count() % 12000;
    const float t = std::clamp((float(ms % 3000) - 2520.0F) / 480.0F, 0.0F, 1.0F);
    const float turn = t * t * (3.0F - 2.0F * t);
    const int frame = (int(ms / 3000) * kDieSteps + int(std::lround(turn * kDieSteps))) % (4 * kDieSteps);
    const float lift = side * 0.10F * (4.0F * t * (1.0F - t));
    auto p = Solid(Hex(0xFFFFFF), kLIcon);
    p.role = oot3d::ui::UiPrimitiveRole::AssignedItem;
    p.texture = texture;
    p.destination = {x, y - lift, side, side};
    p.uv = {float(frame % kDieSteps) / kDieSteps, float(frame / kDieSteps) / 4, 1.0F / kDieSteps, 0.25F};
    out.push_back(std::move(p));
}

// A piece of the file select's parts (kVrFileSelectParts, 512 x 256, y from the top)
void Part(std::vector<UiPrimitive>& out, float sx, float sy, float sw, float sh, float x, float y, float w, float h,
          float alpha = 1.0F) {
    if (!VrFileSelectPartsLoaded()) return;
    auto p = Solid({1.0F, 1.0F, 1.0F, alpha}, kLIcon);
    p.role = oot3d::ui::UiPrimitiveRole::AssignedItem;
    p.texture = oot3d::ui::UiTextureIdentity{0U, 0U, kVrFileSelectParts};
    p.destination = {x, y, w, h};
    p.uv = {sx / 512.0F, sy / 256.0F, sw / 512.0F, sh / 256.0F};
    out.push_back(std::move(p));
}

constexpr float kBoardScale = 0.7F, kBoardLeft = 12.0F, kBoardTop = 44.0F;
float gCanvasW = 426.0F;
Rect Board(const Rect& r) {
    return {(gCanvasW - 400.0F) * 0.5F + kBoardLeft + r.X * kBoardScale, kBoardTop + r.Y * kBoardScale, r.W * kBoardScale,
            r.H * kBoardScale};
}

// ---- moving the panel's parts as the game moves its own (its layout animations) --------------------------------
// The primitives from `from` on moved by (dx, dy) canvas units and their opacity scaled
void Shift(std::vector<UiPrimitive>& out, size_t from, float dx, float dy, float alpha = 1.0F) {
    for (size_t at = from; at < out.size(); ++at) {
        auto& p = out[at];
        p.destination.x += dx, p.destination.y += dy;
        if (p.corners)
            for (auto& v : *p.corners) v.x += dx, v.y += dy;
        for (auto& v : p.triangles) v.x += dx, v.y += dy;
        p.color.alpha *= alpha;
    }
}

// The primitives from `from` on cut to a canvas rectangle (the game's lower screen as the board shows it: what slides
// past its edge is not seen, as on the game's): a quad's part outside is cut away with its texture; a shape that is
// not a plain quad is kept whole when it is inside, left out when it reaches outside
void Clip(std::vector<UiPrimitive>& out, size_t from, const Rect& keep) {
    size_t to = from;
    for (size_t at = from; at < out.size(); ++at) {
        auto p = std::move(out[at]);
        const auto& d = p.destination;
        const float x0 = std::max(d.x, keep.X), y0 = std::max(d.y, keep.Y);
        const float x1 = std::min(d.x + d.width, keep.X + keep.W), y1 = std::min(d.y + d.height, keep.Y + keep.H);
        if (x1 <= x0 || y1 <= y0) continue;   // Wholly outside
        const bool whole = x0 == d.x && y0 == d.y && x1 == d.x + d.width && y1 == d.y + d.height;
        if (!whole) {
            if (p.corners || !p.triangles.empty() || d.width <= 0.0F || d.height <= 0.0F) continue;
            const float l = (x0 - d.x) / d.width, r = (x1 - d.x) / d.width;   // Shares across and down
            const float t = (y0 - d.y) / d.height, b = (y1 - d.y) / d.height;
            auto& uv = p.uv;
            if (!p.uv_quarter_turn) {
                uv = {uv.x + l * uv.width, uv.y + t * uv.height, (r - l) * uv.width, (b - t) * uv.height};
            } else {   // Across samples v from its end back, down samples u
                uv = {uv.x + t * uv.width, uv.y + (1.0F - r) * uv.height, (b - t) * uv.width, (r - l) * uv.height};
            }
            p.destination = {x0, y0, x1 - x0, y1 - y0};
        }
        out[to++] = std::move(p);
    }
    out.resize(to);
}

bool Hovered(int id) { return g.Hover == id; }

void Ring(std::vector<UiPrimitive>& out, const Rect& r, int id, float alpha = 0.85F) {
    if (Hovered(id)) Round(out, r.X - 1.6F, r.Y - 1.6F, r.W + 3.2F, r.H + 3.2F, 5.0F, Hex(0xFFF2B0, alpha), kLCard - 1U);
}

// A stone button: its label in the outlined white; `active` false: drawn, not pointed at
void PanelButton(std::vector<UiPrimitive>& out, const Rect& r, int id, VrStone stone, const std::string& label, float size,
            bool active) {
    if (active) Ring(out, r, id);
    Stone(out, stone, r.X, r.Y, r.W, r.H, kLRaise, std::min(6.0F, r.H * 0.3F));
    OutlinedText(out, r.X + r.W * 0.5F, r.Y + r.H * 0.5F, Fitted(size, label, r.W - 8.0F), label);
    if (active) g.Hits.push_back({r.X, r.Y, r.W, r.H, id});
}

void Button(std::vector<UiPrimitive>& out, const Rect& at, int id, VrStone stone, const std::string& label, float size,
            bool active) {
    PanelButton(out, Board(at), id, stone, label, size, active);
}

void PanelHeading(std::vector<UiPrimitive>& out, const Rect& r, const std::string& text, float size = 10.0F) {
    Stone(out, VrStone::Blue, r.X, r.Y, r.W, r.H, kLRaise, 5.0F);
    OutlinedText(out, r.X + r.W * 0.5F, r.Y + r.H * 0.5F, Fitted(size, text, r.W - 10.0F), text);
}

void Heading(std::vector<UiPrimitive>& out, const Rect& at, const std::string& text) {
    PanelHeading(out, Board(at), text, 8.0F);
}

// Where a file restarts: the game's own rule (its loader, EUR code.bin 0x44FBF4, on the saved scene): a dungeon or
// its boss's lair its entrance; Ganon's Tower's and Castle's collapses, Ganondorf's lair and Ganon's arena Ganon's
// Tower; Link's House itself; anywhere else Link's House as a child, the Temple of Time as an adult
std::string RestartPlace(int scene, bool child) {
    static constexpr const char* kDungeons[14] = {"Deku Tree", "Dodongo's Cavern", "Jabu-Jabu's Belly", "Forest Temple",
                                                  "Fire Temple", "Water Temple", "Spirit Temple", "Shadow Temple",
                                                  "Bottom of the Well", "Ice Cavern", "Ganon's Tower",
                                                  "Gerudo Training Ground", "Thieves' Hideout", "Ganon's Castle"};
    if (scene >= 0x00 && scene <= 0x0D) return kDungeons[scene];
    if (scene >= 0x11 && scene <= 0x18) return kDungeons[scene - 0x11];
    if (scene == 0x0E || scene == 0x0F || scene == 0x19 || scene == 0x1A || scene == 0x4F) return "Ganon's Tower";
    return child || scene == 0x34 ? "Link's House" : "Temple of Time";
}

// A file's card: its number and name, the spiritual stones and medallions, hearts, the save's date; under them
// Link's age and where the file restarts. `id` 0: not pointed at.
// ---- the play time: counted here, per file (normal files 0..2, Master Quest's 3..5), in seconds -------------------
// Kept in ocarinaquest_playtime.txt beside the saves (one "file seconds" line each counted file), never in the game's
// save. Only play counts: from a file's Start until the game is back at the title or the file select, not while the
// pause panel is open. A copy carries the count to its target, an erase or a new file clears it.
struct PlayTime {
    std::filesystem::path Path;
    std::array<int64_t, 6> Seconds{-1, -1, -1, -1, -1, -1};
    int Starting = -1, Playing = -1;
    double Pending = 0.0;   // Counted, not yet whole seconds
    std::chrono::steady_clock::time_point Last{}, Saved{};
    bool Dirty = false;
};
PlayTime gPlay;

void SavePlayTime() {
    if (gPlay.Path.empty() || !gPlay.Dirty) return;
    gPlay.Dirty = false;
    gPlay.Saved = std::chrono::steady_clock::now();
    std::string text;
    for (size_t file = 0; file < gPlay.Seconds.size(); ++file)
        if (gPlay.Seconds[file] >= 0) text += std::to_string(file) + " " + std::to_string(gPlay.Seconds[file]) + "\n";
    auto temporary = gPlay.Path;
    temporary += ".tmp";
    if (FILE* out = std::fopen(temporary.string().c_str(), "wb")) {
        const bool written = std::fwrite(text.data(), 1U, text.size(), out) == text.size();
        if (std::fclose(out) == 0 && written) {
            std::error_code error;
            std::filesystem::rename(temporary, gPlay.Path, error);
            if (!error) return;
        }
    }
    std::fprintf(stderr, "TRIAEVUM_VR play time: %s not written\n", gPlay.Path.string().c_str());
}

void SetPlayTime(int file, int64_t seconds) {
    if (file < 0 || file >= 6 || gPlay.Seconds[static_cast<size_t>(file)] == seconds) return;
    gPlay.Seconds[static_cast<size_t>(file)] = seconds;
    gPlay.Dirty = true;
    SavePlayTime();
}

// "Time Played 4:32" (hours and minutes); empty for a file not yet counted
std::string PlayTimeText(int file) {
    static const bool longest = std::getenv("TRIAEVUM_VR_FILESELECT_TEST_LONG") != nullptr;
    const int64_t seconds = file >= 0 && file < 6 ? gPlay.Seconds[static_cast<size_t>(file)] : -1;
    if (seconds < 0 && !longest) return {};
    const int64_t minutes = longest && seconds < 0 ? 999 * 60 + 59 : seconds / 60;
    char text[48];
    std::snprintf(text, sizeof text, "Time Played %lld:%02lld", static_cast<long long>(minutes / 60),
                  static_cast<long long>(minutes % 60));
    return text;
}

// Each frame: the file being played counted while the game plays (not the title, not the file select, not paused)
void CountPlayTime(const GameRead& r, bool paused) {
    const auto now = std::chrono::steady_clock::now();
    const double step = gPlay.Last == std::chrono::steady_clock::time_point{}
                            ? 0.0 : std::chrono::duration<double>(now - gPlay.Last).count();
    gPlay.Last = now;
    // Play: the game's play state (kind 3) in its own mode, not the title's (1) or the file select's (2)
    const bool menus = r.Kind != 3U || r.Mode == 1U || r.Mode == 2U;
    static uint32_t lastKind = 0xFFFFFFFEU;
    if ((r.Kind | r.Mode << 8) != lastKind) {
        std::fprintf(stderr, "TRIAEVUM_VR play time: game kind %u mode %u (file %d starting, %d playing)\n",
                     unsigned(r.Kind), unsigned(r.Mode), gPlay.Starting, gPlay.Playing);
        lastKind = r.Kind | r.Mode << 8;
    }
    if (gPlay.Starting >= 0 && !menus) gPlay.Playing = gPlay.Starting, gPlay.Starting = -1;
    if (gPlay.Playing < 0) return;
    if (menus) {   // Back at the title or the file select
        gPlay.Playing = -1, gPlay.Pending = 0.0;
        SavePlayTime();
        return;
    }
    if (paused) return;
    gPlay.Pending += std::min(step, 0.25);
    if (gPlay.Pending >= 1.0) {
        const auto whole = static_cast<int64_t>(gPlay.Pending);
        gPlay.Pending -= static_cast<double>(whole);
        auto& seconds = gPlay.Seconds[static_cast<size_t>(gPlay.Playing)];
        seconds = std::max<int64_t>(seconds, 0) + whole;
        gPlay.Dirty = true;
    }
    if (gPlay.Dirty && now - gPlay.Saved > std::chrono::seconds(10)) SavePlayTime();
}

} // namespace

void SetVrPlayTimeDirectory(const std::filesystem::path& directory) {
    if (!gPlay.Path.empty() || directory.empty()) return;
    if constexpr (Randomizer::Enabled) Randomizer::Adventures.Open(directory);
    gPlay.Path = directory / "ocarinaquest_playtime.txt";
    std::atexit([] { SavePlayTime(); });   // The last seconds counted, as the app closes
    if (FILE* in = std::fopen(gPlay.Path.string().c_str(), "rb")) {
        int file = 0;
        long long seconds = 0;
        while (std::fscanf(in, "%d %lld", &file, &seconds) == 2)
            if (file >= 0 && file < 6 && seconds >= 0) gPlay.Seconds[static_cast<size_t>(file)] = seconds;
        std::fclose(in);
    }
}

namespace {

void Glyph(std::vector<UiPrimitive>& out, float cx, float cy, float size, uint32_t rgb, uint16_t unit);
std::string Unit8(uint16_t unit);

// A saved name from x (left, middle at y), at most `width` wide: the font's letters as text, Œ, œ and € (not in the
// font) drawn as the name entry's keys draw them
void NameText(std::vector<UiPrimitive>& out, float x, float y, float size, float width, uint32_t rgb,
              const SlotInfo& s) {
    const bool special = std::any_of(s.Units.begin(), s.Units.end(),
                                     [](uint16_t u) { return u == 0x0152U || u == 0x0153U || u == 0x20ACU; });
    const std::string name = s.Name.empty() ? "?" : s.Name;
    if (!special) {
        Text(out, x, y, Fitted(size, name, width), rgb, name, Menu::TextAlign::Left, true);
        return;
    }
    const auto advance = [&](uint16_t u, float at) {
        if (u == 0x0152U || u == 0x0153U) return Measure(at, u == 0x0152U ? "OE" : "oe", true) * 0.9F;
        if (u == 0x20ACU) return Measure(at, "C", true) * 1.1F;
        return Measure(at, Unit8(u), true);
    };
    float total = 0.0F;
    for (const uint16_t u : s.Units) if (u != 0U) total += advance(u, size);
    const float fitted = std::min(size, size * width / std::max(1.0F, total));
    for (const uint16_t u : s.Units) {
        if (u == 0U) break;
        const float w = advance(u, fitted);
        if (u == 0x0152U || u == 0x0153U || u == 0x20ACU) Glyph(out, x + w * 0.5F, y, fitted, rgb, u);
        else Text(out, x, y, fitted, rgb, Unit8(u), Menu::TextAlign::Left, true);
        x += w;
    }
}

void FileCard(std::vector<UiPrimitive>& out, const Rect& at, int slot, const SlotInfo& shown, bool mq, int id,
              bool dim = false) {
    const Rect r = Board(at);
    // TRIAEVUM_VR_FILESELECT_TEST_LONG: every used card at its longest (8 wide letters, the longest restart place,
    // every stone and medallion, 20 hearts), for the layout's pictures; nothing is written
    static const bool longest = std::getenv("TRIAEVUM_VR_FILESELECT_TEST_LONG") != nullptr;
    SlotInfo s = shown;
    if (longest && s.Used) s.Units = {}, s.Name = "WWWWWWWW", s.Scene = 0x0B, s.Child = false, s.Quest = 0x1C003FU, s.Capacity = 320, s.Health = 300;
    if (id != 0) Ring(out, r, id);
    Stone(out, mq ? VrStone::Violet : VrStone::Cream, r.X, r.Y, r.W, r.H, kLCard, 6.0F);
    const uint32_t ink = mq ? 0xFFFFFF : kText, soft = mq ? 0xE8DDF6 : kMute;
    const float k = r.H / 30.8F;   // The game's card is 30.8 canvas units high
    Part(out, 152.0F + 24.0F * static_cast<float>(slot), 0.0F, 20.0F, 20.0F, r.X + 3.5F * k, r.Y + 3.0F * k, 9.0F * k, 9.0F * k);
    if (!s.Used) {
        Text(out, r.X + r.W * 0.5F, r.Y + r.H * 0.42F, 8.5F * k, ink, "New game", Menu::TextAlign::Center, true);
        Text(out, r.X + r.W * 0.5F, r.Y + r.H * 0.72F, 4.6F * k, soft, "An empty file", Menu::TextAlign::Center);
    } else {
        if (Randomizer::Enabled && Randomizer::Adventures[(mq ? 3 : 0) + slot].Unreadable(s.Units)) {
            const auto& file = Randomizer::Adventures[(mq ? 3 : 0) + slot];
            const char* issue = !file.Broken ? "Seed name mismatch" :
                                (file.Pool & ~Randomizer::PlayableOptions) ? "Unsupported rules" : "Unreadable seed";
            Text(out, r.X + r.W * 0.5F, r.Y + r.H * 0.5F, 6.0F * k, ink, issue, Menu::TextAlign::Center);
            return;
        }
        const bool random = Randomizer::Enabled && Randomizer::Adventures[(mq ? 3 : 0) + slot].Matches(s.Units);
        NameText(out, r.X + 14.5F * k, r.Y + 7.5F * k, 7.2F * k, (random ? 50.0F : 60.0F) * k, ink, s);
        if (random) SeedDie(out, r.X + 65.0F * k, r.Y + 3.5F * k, 8.0F * k);
        // The spiritual stones then the medallions, as the game's card (quest bits 18..20, then 0..5)
        static constexpr int kQuestBits[9] = {18, 19, 20, 0, 1, 2, 3, 4, 5};
        for (int icon = 0; icon < 9; ++icon) {
            if ((s.Quest >> kQuestBits[icon] & 1U) == 0U) continue;
            Part(out, 16.0F * static_cast<float>(icon), 0.0F, 14.0F, 14.0F, r.X + (5.0F + 8.6F * static_cast<float>(icon)) * k,
                 r.Y + 12.2F * k, 7.6F * k, 7.6F * k);
        }
        // Hearts: ten a row, right-aligned; the last one's quarters as its picture
        const int hearts = std::clamp(s.Capacity / 16, 0, 20);
        for (int heart = 0; heart < hearts; ++heart) {
            const int row = heart / 10, column = heart % 10;
            const int fill = std::clamp(s.Health - heart * 16, 0, 16);
            const int picture = fill >= 16 ? 0 : fill >= 12 ? 1 : fill >= 8 ? 2 : fill >= 4 ? 3 : 4;
            Part(out, 12.0F * static_cast<float>(picture), s.DoubleDefence ? 32.0F : 44.0F, 10.0F, s.DoubleDefence ? 10.0F : 9.0F,
                 r.X + r.W - (5.0F + 6.0F * static_cast<float>(10 - column)) * k, r.Y + (3.4F + 6.2F * static_cast<float>(row)) * k,
                 5.6F * k, 5.6F * k);
        }
        char date[48];
        std::snprintf(date, sizeof date, "%02u/%02u/%04u  %02u:%02u", unsigned(s.Day), unsigned(s.Month), unsigned(s.Year),
                      unsigned(s.Hour), unsigned(s.Minute));
        Text(out, r.X + r.W - 5.0F * k, r.Y + 17.4F * k, 4.4F * k, soft, date, Menu::TextAlign::Right);
        std::string line;
        if (random && s.Fresh) {
            const auto &file = Randomizer::Adventures[(mq ? 3 : 0) + slot];
            const auto pool = file.ForPlay(mq).Pool;
            line = Randomizer::StartsAdult(file.Seed, pool) ? "Adult Link" : "Young Link";
            const auto start = Randomizer::StartPoint(file.Seed, pool);
            if (Randomizer::FirstSpawn(file, start.entrance) != start.entrance || start.scene != 52)
                line += "  \xC2\xB7  Randomized start";
            else
                line += "  \xC2\xB7  Starts at Link's House";
        } else {
            line = std::string(s.Child ? "Young Link" : "Adult Link") + "  \xC2\xB7  Restarts at " +
                   RestartPlace(s.Scene, s.Child);
        }
        // The play time at the line's right end, the line fitted to what is left
        const std::string played = PlayTimeText((mq ? 3 : 0) + slot);
        const float playedW = played.empty() ? 0.0F : 40.0F * k;
        if (!played.empty())
            Text(out, r.X + r.W - 5.0F * k, r.Y + 23.6F * k, Fitted(4.4F * k, played, playedW - 2.0F * k, false), soft,
                 played, Menu::TextAlign::Right);
        Text(out, r.X + 5.5F * k, r.Y + 23.6F * k, Fitted(4.4F * k, line, r.W - 11.0F * k - playedW, false), ink, line);
    }
    if (dim) Round(out, r.X + 0.8F, r.Y + 0.8F, r.W - 1.6F, r.H - 1.6F, 4.0F, Hex(0x18120C, 0.55F), kLText + 1U);
    if (id != 0) g.Hits.push_back({r.X, r.Y, r.W, r.H, id});
}

int Chosen() { return static_cast<int>(std::min(g.Game.Selected, 2U)); }
std::string FileWord(int slot) { return "file " + std::to_string(slot + 1); }

void DrawAboutBar(std::vector<UiPrimitive>& out, bool active);

// ---- the board's parts where the game has them now (its layout animations, Vr side: GameRead's CardX..) -------
// What slides past the lower screen's edge is cut there, as on the game's board
constexpr Rect kLowerScreen{0.0F, 0.0F, 320.0F, 240.0F};

// A board card's place now: the game's card `card` (its slot's on the file list, the chosen file's on the action
// page, a target row's on the copy's list)
Rect CardNow(const Rect& at, int card) { return {g.Game.CardX[card], g.Game.CardY[card], at.W, at.H}; }

// A button where the game has it now: slid with the action page's buttons, down 2 while pressed
Rect Pressed(const Rect& at, int button, float across = 0.0F) {
    return {at.X + across, at.Y + g.Game.PressY[button], at.W, at.H};
}

bool CanQuitFromFiles() {
    return g.Shown == Screen::Files && !g.Writing && !g.Game.Busy && !g.Game.Handle && !Scripted();
}

void DrawFiles(std::vector<UiPrimitive>& out, bool active) {
    const auto& r = g.Game;
    // The question box slides up into place as the board comes in (the game's prompt; the panel's heading)
    const size_t heading = out.size();
    Heading(out, kListHeading, r.Mq ? "Master Quest" : "Choose a file");
    Shift(out, heading, 0.0F, r.PromptOffset * kBoardScale);
    // The cards slide in from the right one after another (from the left back from the action page), the chosen one
    // goes to the action page's place and the others leave to the left; before the game has placed them (its state 1)
    // none is shown
    const size_t cards = out.size();
    if (r.State != 1U)
        for (int slot = 0; slot < 3; ++slot)
            FileCard(out, CardNow(kSlotRects[slot], slot), slot, r.Slots[slot], r.Mq, active ? kHitSlot + slot : 0);
    Clip(out, cards, Board(kLowerScreen));
    Button(out, Pressed(kFileBack, 3), kHitBack, VrStone::Red, "Back", 8.0F, active);
    Button(out, kOptionsDrawn, kHitOptions, VrStone::Amber, "Options", 8.0F, active);
    Button(out, kQuitDrawn, kHitQuit, VrStone::Red, "Quit Game", 8.0F, active && CanQuitFromFiles());
    DrawAboutBar(out, active);
}

// The randomizer's record of a file which can be played
const Randomizer::Adventure* DetailsOf(int slot) {
    if constexpr (!Randomizer::Enabled) return nullptr;
    if (slot < 0 || slot >= 3 || !g.Game.Slots[slot].Used) return nullptr;
    const auto& record = Randomizer::Adventures[(g.Game.Mq ? 3 : 0) + slot];
    return record.Matches(g.Game.Slots[slot].Units) ? &record : nullptr;
}

void DrawActions(std::vector<UiPrimitive>& out, bool active) {
    const auto& r = g.Game;
    // The chosen file's card and the three buttons slide in and out as the game's (from the right after the list, from
    // the left back from the copy's list; to the right back to the list, to the left to the copy's list)
    const size_t moving = out.size();
    FileCard(out, CardNow(kFileCard, Chosen()), Chosen(), r.Slots[Chosen()], r.Mq, 0);
    const bool usable = active && !(Randomizer::Enabled &&
        Randomizer::Adventures[(r.Mq ? 3 : 0) + Chosen()].Unreadable(r.Slots[Chosen()].Units));
    Button(out, Pressed(kStartDrawn, 0, r.ButtonsX), kHitStart, VrStone::Green, "Start", 10.0F, usable);
    Button(out, Pressed(kCopyDrawn, 1, r.ButtonsX), kHitCopy, VrStone::Blue, "Copy", 8.0F, usable);
    Button(out, Pressed(kEraseDrawn, 2, r.ButtonsX), kHitErase, VrStone::Red, "Erase", 8.0F, active);
    if (DetailsOf(Chosen())) Button(out, kDetailsDrawn, kHitDetails, VrStone::Violet, "Randomizer", 8.0F, usable);
    Clip(out, moving, Board(kLowerScreen));
    Button(out, Pressed(kBack, 3), kHitBack, VrStone::Red, "Back", 8.0F, active);
}

void DrawCopyTarget(std::vector<UiPrimitive>& out, bool active) {
    const auto& r = g.Game;
    Heading(out, kWideHeading, "Copy " + FileWord(Chosen()) + " to which file?");
    for (int row = 0; row < 2; ++row) {
        const int slot = CopyTarget(r, row);
        // The rows slide in from the right and back out to the right as the game's (its cards of the other two files)
        const size_t moving = out.size();
        if (slot >= 0) FileCard(out, CardNow(kTargetRows[row], slot), slot, r.Slots[slot], r.Mq, active ? kHitTarget + row : 0);
        Clip(out, moving, Board(kLowerScreen));
    }
    Button(out, Pressed(kBack, 3), kHitBack, VrStone::Red, "Back", 8.0F, active);
}

void Begin(std::vector<Step> script);

// ---- the name entry (the game's own keyboard, its pages and its alphabets, on the panel) -------------------------
// Laid out on the 400 x 240 upper picture (the canvas holds it centred), as the game's keyboard is: the name's eight
// boxes, the two pages' tabs, the keys, Cancel and OK
float Ox() { return (gCanvasW - 400.0F) * 0.5F; }

// One unit as UTF-8
std::string Unit8(uint16_t unit) {
    const uint16_t units[2] = {unit, 0U};
    std::string text = Utf8(units, 1U);
    return text.empty() ? std::string(" ") : text;
}

// A key's or a box's letter: the panel's fonts have no Œ, œ or €, so those are built - Œ and œ from O and E
// (o and e) drawn closer together, € from a C with its two bars
void Glyph(std::vector<UiPrimitive>& out, float cx, float cy, float size, uint32_t rgb, uint16_t unit) {
    if (unit == 0x0152U || unit == 0x0153U) {
        const std::string a = unit == 0x0152U ? "O" : "o", b = unit == 0x0152U ? "E" : "e";
        const float wa = Measure(size, a), wb = Measure(size, b), overlap = size * (unit == 0x0152U ? 0.16F : 0.12F);
        const float left = cx - (wa + wb - overlap) * 0.5F;
        Text(out, left, cy, size, rgb, a);
        Text(out, left + wa - overlap, cy, size, rgb, b);
        return;
    }
    if (unit == 0x20ACU) {
        const float w = Measure(size, "C");
        Text(out, cx + size * 0.08F, cy, size, rgb, "C", Menu::TextAlign::Center);
        for (const float dy : {-0.11F, 0.07F})
            Fill(out, cx - w * 0.62F, cy + dy * size, w * 0.86F, std::max(0.45F, size * 0.075F), Hex(rgb), kLText);
        return;
    }
    Text(out, cx, cy, size, rgb, Unit8(unit), Menu::TextAlign::Center);
}

// The name's eight boxes from (x, y), `scale` 1 = 22 x 22 at a 24 pitch; the next box to fill marked
void NameBoxes(std::vector<UiPrimitive>& out, float x, float y, float scale, bool cursor) {
    for (int box = 0; box < 8; ++box) {
        const float bx = x + static_cast<float>(box) * 24.0F * scale, size = 22.0F * scale;
        const bool next = cursor && box == static_cast<int>(g.Name.size());
        Round(out, bx, y, size, size, 3.0F * scale, Hex(next ? 0xE8D46A : 0x2B3A4A, next ? 0.95F : 0.85F), kLIcon);
        if (box < static_cast<int>(g.Name.size()))
            Glyph(out, bx + size * 0.5F, y + size * 0.5F, 13.0F * scale, 0xFFFFFF, g.Name[static_cast<size_t>(box)]);
    }
}

struct Key {
    Rect At;   // Upper-picture units
    int Id;
    uint16_t Unit;   // 0: a function key
    const char* Label;
};

// The page's keys: the letters' page (the game's ABC/123: its digits, QWERTY rows and punctuation from the alphabet
// in use - Shift's for one key, else Caps' or the lower case - with Caps, Shift, backspace and Space where the game
// has them), or the accented letters' page (its 54 in 11 columns, backspace and Space at the right)
std::vector<Key> Keys() {
    std::vector<Key> keys;
    const auto& r = g.Game;
    constexpr float kPitch = 24.0F, kSize = 22.0F, kTop = 62.0F;
    const auto key = [&](float x, int row, int index, const uint16_t* alphabet) {
        const uint16_t unit = alphabet[index];
        if (unit == 0U) return;
        keys.push_back({{x, kTop + kPitch * static_cast<float>(row), kSize, kSize - 1.0F}, kHitKey + index, unit, ""});
    };
    if (!g.Accents) {
        const uint16_t* alphabet = r.Alphabet[g.Shift ? 2 : g.Caps ? 1 : 0];
        // Rows: 12, 10, 9, 10 keys (the alphabet's 1..41), then ; ' Space [ ] (42..46)
        static constexpr int kCounts[4] = {12, 10, 9, 10};
        static constexpr float kStarts[4] = {56.0F, 68.0F, 80.0F, 80.0F};
        int index = 1;
        for (int row = 0; row < 4; ++row)
            for (int column = 0; column < kCounts[row]; ++column, ++index)
                key(kStarts[row] + kPitch * static_cast<float>(column), row, index, alphabet);
        key(104.0F, 4, 42, alphabet);
        key(128.0F, 4, 43, alphabet);
        keys.push_back({{152.0F, kTop + kPitch * 4.0F, 94.0F, kSize - 1.0F}, kHitKey + 44, 0x20U, "Space"});
        key(250.0F, 4, 45, alphabet);
        key(274.0F, 4, 46, alphabet);
        keys.push_back({{44.0F, kTop + kPitch * 2.0F, 32.0F, kSize - 1.0F}, kHitCaps, 0U, "Caps"});
        keys.push_back({{44.0F, kTop + kPitch * 3.0F, 32.0F, kSize - 1.0F}, kHitShift, 0U, "Shift"});
        keys.push_back({{318.0F, kTop + kPitch, kSize + 2.0F, kPitch + kSize - 1.0F}, kHitBackspace, 0U, "\xE2\x86\x90"});
    } else {
        const uint16_t* alphabet = r.Alphabet[3];
        int placed = 0;
        for (int index = 1; index < 56 && placed < 55; ++index) {
            if (alphabet[index] == 0U || alphabet[index] == 0x20U) continue;
            key(56.0F + kPitch * static_cast<float>(placed % 11), placed / 11, index, alphabet);
            ++placed;
        }
        keys.push_back({{324.0F, kTop + kPitch, kSize + 2.0F, kPitch + kSize - 1.0F}, kHitBackspace, 0U, "\xE2\x86\x90"});
        keys.push_back({{324.0F, kTop + kPitch * 3.0F, kSize + 2.0F, kPitch + kSize - 1.0F}, kHitKey + 99, 0x20U, "Space"});
    }
    return keys;
}

// What the keyboard is typing: the file's name, or a randomizer preset's
bool NamingPreset() { return g.Asking == Ask::PresetName; }
std::vector<uint16_t>& Typed() { return NamingPreset() ? g.PresetName : g.Name; }
size_t MostTyped() { return NamingPreset() ? Randomizer::Presets::LongestName : 8U; }
bool NameVisible() {
    return std::any_of(Typed().begin(), Typed().end(), [](uint16_t unit) { return unit != 0x20U; });
}
std::string PresetNameText() {
    std::string text;
    for (const auto unit : g.PresetName) text += Unit8(unit);
    return std::string(Randomizer::PresetText::Trim(text));
}

void DrawName(std::vector<UiPrimitive>& out, bool active) {
    const float ox = Ox();
    const auto& r = g.Game;
    const auto hit = [&](float x, float y, float w, float h, int id) {
        if (!active) return;
        if (Hovered(id)) Round(out, ox + x - 1.4F, y - 1.4F, w + 2.8F, h + 2.8F, 4.0F, Hex(0xFFF2B0, 0.9F), kLCard - 1U);
        g.Hits.push_back({ox + x, y, w, h, id});
    };
    // The name: its file, its boxes
    Stone(out, VrStone::Blue, ox + 56.0F, 5.0F, 288.0F, 28.0F, kLRaise, 6.0F);
    OutlinedText(out, ox + 64.0F, 19.0F, 8.0F, NamingPreset() ? "Preset" : FileWord(Chosen()), Menu::TextAlign::Left);
    if (NamingPreset()) {
        Round(out, ox + 106.0F, 8.5F, 232.0F, 21.0F, 3.0F, Hex(0x2B3A4A, 0.85F), kLIcon);
        constexpr float size = 12.0F;
        float width = 0.0F, x = ox + 112.0F;
        for (const auto unit : g.PresetName) width += unit == 0x20U ? size * 0.3F : Measure(size, Unit8(unit));
        const float fit = std::min(1.0F, 214.0F / std::max(1.0F, width));
        for (const auto unit : g.PresetName) {
            const float w = fit * (unit == 0x20U ? size * 0.3F : Measure(size, Unit8(unit)));
            if (unit != 0x20U) Glyph(out, x + w * 0.5F, 19.0F, size * fit, 0xFFFFFF, unit);
            x += w;
        }
        if (g.PresetName.size() < MostTyped()) Fill(out, x + 1.0F, 12.5F, 1.5F, 13.0F, Hex(0xE8D46A), kLText);
    } else NameBoxes(out, ox + 118.0F, 8.0F, 0.95F, true);
    // The pages' tabs
    const struct { float X; const char* Label; int Id; bool Open; } tabs[2] = {
        {60.0F, "ABC/123", kHitTabLetters, !g.Accents}, {204.0F, "\xC3\xA0 / \xC3\x80", kHitTabAccents, g.Accents}};
    for (const auto& tab : tabs) {
        hit(tab.X, 38.0F, 136.0F, 19.0F, tab.Id);
        Stone(out, tab.Open ? VrStone::Green : VrStone::Blue, ox + tab.X, 38.0F, 136.0F, 19.0F, kLRaise, 5.0F);
        OutlinedText(out, ox + tab.X + 68.0F, 47.5F, 9.0F, tab.Label);
    }
    // The keys
    for (const auto& key : Keys()) {
        const auto& a = key.At;
        hit(a.X, a.Y, a.W, a.H, key.Id);
        const bool on = (key.Id == kHitCaps && g.Caps) || (key.Id == kHitShift && g.Shift);
        const VrStone stone = key.Id == kHitBackspace ? VrStone::Red : key.Id == kHitCaps || key.Id == kHitShift
                                                                           ? (on ? VrStone::Green : VrStone::Violet)
                                                                           : VrStone::Cream;
        Stone(out, stone, ox + a.X, a.Y, a.W, a.H, kLRaise, 4.0F);
        if (key.Unit != 0U && key.Label[0] == '\0') Glyph(out, ox + a.X + a.W * 0.5F, a.Y + a.H * 0.5F, 11.0F, kText, key.Unit);
        else if (stone == VrStone::Cream) Text(out, ox + a.X + a.W * 0.5F, a.Y + a.H * 0.5F, Fitted(9.0F, key.Label, a.W - 4.0F, false), kText, key.Label, Menu::TextAlign::Center);
        else OutlinedText(out, ox + a.X + a.W * 0.5F, a.Y + a.H * 0.5F, Fitted(9.0F, key.Label, a.W - 4.0F), key.Label);
    }
    // Cancel and OK (OK only with a letter in the name, as the game refuses an empty one)
    hit(30.0F, 196.0F, 90.0F, 26.0F, kHitNameCancel);
    Stone(out, VrStone::Red, ox + 30.0F, 196.0F, 90.0F, 26.0F, kLRaise, 6.0F);
    OutlinedText(out, ox + 75.0F, 209.0F, 10.0F, "Cancel");
    const bool okay = NameVisible();
    if (okay) hit(280.0F, 196.0F, 90.0F, 26.0F, kHitNameOk);
    Stone(out, okay ? VrStone::Green : VrStone::Cream, ox + 280.0F, 196.0F, 90.0F, 26.0F, kLRaise, 6.0F);
    OutlinedText(out, ox + 325.0F, 209.0F, 10.0F, NamingPreset() ? "Save" : "OK");
    (void)r;
}

void FinishPresetName(bool save);

// A key chosen on the name entry's panel (the panel's own name; the game is given it with OK)
void NameKey(int id) {
    if (id == kHitTabLetters || id == kHitTabAccents) {
        g.Accents = id == kHitTabAccents;
    } else if (id == kHitCaps) {
        g.Caps = !g.Caps, g.Shift = false;
    } else if (id == kHitShift) {
        g.Shift = !g.Shift;
    } else if (id == kHitBackspace) {
        if (!Typed().empty()) Typed().pop_back();
    } else if (NamingPreset() && (id == kHitNameCancel || id == kHitNameOk)) {
        if (id == kHitNameOk && !NameVisible()) return;
        FinishPresetName(id == kHitNameOk);
    } else if (id == kHitNameCancel) {
        Begin({{kAnyKeyboard, Input::Touch, kNameCancelTouch, "the name entry's Cancel"}});
    } else if (id == kHitNameOk) {
        if (NameVisible()) {
            g.Seed = 0;
            g.SeedText.clear();
            g.CodeText.clear();
            g.CodeError = nullptr;
            g.Rule = Randomizer::Pages::NewGame(g.Game.Mq);
            g.Placed = {};
            g.Area = -1;
            g.AreaPage = 0;
            g.PickingTypes = false;
            g.PoolTab = g.StartSection = 0;
            g.Section = {};
            g.LinePage = 0;
            g.Picking = -1;
            g.ListPage = {};
            g.SeedError = false;
            g.Asking = Randomizer::Enabled ? Ask::Adventure : Ask::Name;
            g.AskTarget = Chosen();
            g.ScreenFrames = 0;
            ++g.Visit;
        }
    } else if (id >= kHitKey) {
        for (const auto& key : Keys())
            if (key.Id == id && key.Unit != 0U && Typed().size() < MostTyped()) {
                Typed().push_back(key.Unit);
                g.Shift = false;
                break;
            }
    }
}

// The panel's name into the name entry's buffer and length, as its keyboard leaves them (the game's OK then
// checks and saves it: NameEntry_UpdateSaveCommit copies the buffer into the file)
void WriteName(oot3d::recomp::a32::MemoryBus& memory) {
    const size_t length = std::min<size_t>(g.Name.size(), 8U);
    for (uint32_t unit = 0; unit < 8U; ++unit)
        (void)memory.Write16(kNameBuffer + unit * 2U, unit < length ? g.Name[unit] : 0U);
    (void)memory.Write32(kNameEntry + 0x24U, static_cast<uint32_t>(length >= 8U ? 7U : length));
    std::string text;
    for (size_t unit = 0; unit < length; ++unit) text += Unit8(g.Name[unit]);
    std::fprintf(stderr, "TRIAEVUM_VR file select: the name \"%s\" (%zu) into the name entry\n", text.c_str(), length);
}

// ---- the about bar (the file list's foot): the build, the project, the disclaimer, the update line --------------
// Two columns on a blue stone along the bottom of the 400 x 240 upper picture, under Back, Options and the game's
// description box; the update line is pointed at and pressed when a newer release is out: its page opens
constexpr float kAboutX = 8.0F, kAboutY = 212.0F, kAboutW = 384.0F, kAboutH = 26.0F;

void DrawAboutBar(std::vector<UiPrimitive>& out, bool active) {
    const float ox = Ox();
    const auto status = VrUpdate();
    Stone(out, VrStone::Blue, ox + kAboutX, kAboutY, kAboutW, kAboutH, kLRaise, 5.0F);
    const float half = kAboutW * 0.5F, pad = 6.0F;
    const float leftX = ox + kAboutX + pad, rightX = ox + kAboutX + half + pad * 0.5F, columnW = half - pad * 1.5F;
    const float line1 = kAboutY + 7.5F, line2 = kAboutY + 18.5F;
    const std::string name = std::string("OcarinaQuest v") + OcarinaQuestVersion();
    const std::string by = std::string("By koolandfresh \xE2\x80\x93 ") + OcarinaQuestRepoUrl();
    const std::string fan = "A fan project, not affiliated with Nintendo";
    OutlinedText(out, leftX, line1, Fitted(7.0F, name, columnW), name, Menu::TextAlign::Left);
    Text(out, leftX, line2, Fitted(5.6F, by, columnW, false), kLight, by);
    Text(out, rightX, line1, Fitted(5.6F, fan, columnW, false), kLight, fan);
    const std::string update = VrUpdateLine(status);
    if (update.empty()) return;
    const bool newer = status.State == VrUpdateState::Available;
    const float size = Fitted(5.8F, update, columnW - 4.0F, false);
    if (newer && active) {
        const float w = Measure(size, update) + 6.0F;
        if (Hovered(kHitUpdate)) Round(out, rightX - 3.0F, line2 - 5.5F, w, 11.0F, 3.0F, Hex(0xFFF2B0, 0.9F), kLCard - 1U);
        Round(out, rightX - 2.0F, line2 - 4.8F, w - 2.0F, 9.6F, 3.0F, Hex(0xC98A2E, 0.95F), kLIcon);
        g.Hits.push_back({rightX - 3.0F, line2 - 5.5F, w, 11.0F, kHitUpdate});
    }
    Text(out, rightX, line2, size, newer ? 0xFFFFFF : kLight, update);
}

// ---- the version choice's cards on panels of their own (Vr::SideCards) ------------------------------------------
// The game's two cards, whole, at 75%, on panels over the cinema picture either side of the logo, at equal distances
// from it and at its height; on the game's own picture they are not drawn (their sprites' alpha or sizes cleared each
// frame), nor their shadows and corner marks. They move as the game's own cards do, from the game's live values:
// they come in from the right as the game's slide in, a touched card goes down as the game's does, the chosen one
// leaves upwards as the game's leaves its screen and the other fades as the game's (each frame's place and
// opacity the game's, so the timing and the easing are the game's). The chosen card as the game shows it (the
// other dimmed), and a warm frame round the one pointed at, kept on the chosen card once it is chosen (the game's
// highlight).
constexpr float kSideScale = 0.75F;
constexpr uint32_t kCardW = 138U, kCardH = 184U;
constexpr uint32_t kCardSource[2][2] = {{8U, 8U}, {160U, 8U}};   // In VrVersionCardsAtlas
// The logo on the cinema picture (its glow included, the shield's to the "3D"; measured on the picture: x from its
// middle, y from its top, in its units, the height 240), and the cards' distance from it
constexpr float kLogoLeft = -91.5F, kLogoRight = 100.4F, kLogoTop = 41.0F, kLogoBottom = 185.0F;
constexpr float kSideGap = 6.0F;
// The game's cards at rest on the lower screen (their sprites' x, y) and the height they leave it by going up: the
// lower screen's 230 below their top (the game's y 46 to above 0 less their 184)
constexpr float kGameCardX[2] = {14.0F, 168.0F}, kGameCardY = 46.0F, kGameLeaveUp = 230.0F, kGameWidth = 320.0F;

// A card's centre at rest (x from the picture's middle, y from its top)
void SideCardHome(int card, float* x, float* y) {
    const float w = kCardW * kSideScale;
    *x = card == 0 ? kLogoLeft - kSideGap - 0.5F * w : kLogoRight + kSideGap + 0.5F * w;
    *y = 0.5F * (kLogoTop + kLogoBottom);
}

struct SidePlace {
    float X[2] = {}, Y[2] = {};      // Centres (x from the picture's middle)
    float Alpha[2] = {1.0F, 1.0F};
    bool Dim = false;                // The other card dimmed (the game's, from the choice on)
    int Framed = -1;                 // The card with the warm frame
};
SidePlace gSide;

// The cards' places now, from the game's: a game card's move on its lower screen becomes the same share of the
// picture's width (across: from just past its right edge, as the game's from just past its screen's) or of the
// height the panel card needs to leave the picture (up); the other card's fade is the game's (it fades with the
// banner, the same steps)
void PlaceSideCards(oot3d::recomp::a32::MemoryBus& memory) {
    const auto& r = g.Game;
    uint32_t owner = 0U;
    (void)memory.Read32(kVersionOwner, &owner);
    const float h = kCardH * kSideScale;
    SidePlace place;
    for (int card = 0; card < 2; ++card) {
        SideCardHome(card, &place.X[card], &place.Y[card]);
        float x = kGameCardX[card], y = kGameCardY;
        if (owner != 0U) {
            uint32_t bits[2] = {};
            (void)memory.Read32(owner + (card == 0 ? 0x58U : 0x94U), &bits[0]);
            (void)memory.Read32(owner + (card == 0 ? 0x5CU : 0x98U), &bits[1]);
            std::memcpy(&x, &bits[0], 4U), std::memcpy(&y, &bits[1], 4U);
            if (!std::isfinite(x) || !std::isfinite(y)) x = kGameCardX[card], y = kGameCardY;
        }
        place.X[card] += (x - kGameCardX[card]) * (gCanvasW / kGameWidth);
        place.Y[card] += (y - kGameCardY) * ((place.Y[card] + 0.5F * h) / kGameLeaveUp);
    }
    const int chosen = r.VersionCard != 0U ? 1 : 0;
    if (r.VersionPhase == 6U && owner != 0U) {
        uint32_t bits = 0U;
        float banner = 1.0F;
        (void)memory.Read32(owner + 0x108U, &bits);
        std::memcpy(&banner, &bits, 4U);
        place.Alpha[1 - chosen] = std::isfinite(banner) ? std::clamp(banner, 0.0F, 1.0F) : 0.0F;
    }
    place.Dim = r.VersionPhase >= 4U && r.VersionPhase <= 8U;
    const int pointed = g.Hover == kHitCard ? 0 : g.Hover == kHitCard + 1 ? 1 : -1;
    place.Framed = r.VersionPhase == 8U ? pointed : r.VersionPhase >= 4U && r.VersionPhase <= 6U ? chosen : -1;
    gSide = place;
}

// A card's place on the panel's canvas (W x 240)
Rect SideCardRect(int card) {
    const float w = kCardW * kSideScale, h = kCardH * kSideScale;
    return {0.5F * gCanvasW + gSide.X[card] - 0.5F * w, gSide.Y[card] - 0.5F * h, w, h};
}

// The version choice's sprites (COmoteUraSelector, owner [0x0050BB50]; 0x3C each: the destination x, y, w, h on
// the lower screen, the atlas source, the colour and alpha): the two cards (+0x58, +0x94), the highlight's three strips
// (+0x148..+0x1C0), the cards' shadows (+0x1FC, +0x238) and the eight corner marks (+0x274..+0x418). Cleared sizes
// (alpha for the cards) leave them undrawn; the banner (+0xD0) and PRESS START's (+0x10C) are kept
constexpr uint32_t kVersionCleared[] = {0x58U, 0x94U};   // Their alpha cleared: their places stay the game's touch areas
constexpr uint32_t kVersionHidden[] = {0x148U, 0x184U, 0x1C0U, 0x1FCU, 0x238U, 0x274U, 0x2B0U,
                                       0x2ECU, 0x328U, 0x364U, 0x3A0U, 0x3DCU, 0x418U};

// The game's own cards, their shadows and corner marks kept off its picture for the whole choice (coming in, chosen,
// leaving), while the cards' panels can be read
void HideVersionSprites(oot3d::recomp::a32::MemoryBus& memory) {
    uint32_t owner = 0U;
    (void)memory.Read32(kVersionOwner, &owner);
    if (VrVersionCardsAtlas() == nullptr || owner == 0U) return;
    for (const uint32_t at : kVersionCleared) {
        (void)memory.Write32(owner + at + 0x38U, 0U);   // a 0.0
        // Once a card is chosen nothing touches them: their sizes cleared too (the game's fade of the other card counts
        // down from the cleared alpha, below 0, which it would draw)
        uint8_t phase = 0U;
        (void)memory.Read8(owner + 0x04U, &phase);
        if (phase >= 4U && phase <= 9U && phase != 8U) (void)memory.Write32(owner + at + 8U, 0U), (void)memory.Write32(owner + at + 12U, 0U);
    }
    for (const uint32_t at : kVersionHidden) {
        (void)memory.Write32(owner + at + 8U, 0U);   // w 0.0
        (void)memory.Write32(owner + at + 12U, 0U);  // h 0.0
    }
}

void ShowSideCards(oot3d::recomp::a32::MemoryBus& memory) {
    const auto* atlas = VrVersionCardsAtlas();
    if (atlas == nullptr) return;
    PlaceSideCards(memory);
    const int chosen = g.Game.VersionCard != 0U ? 1 : 0;
    const int framed = gSide.Framed;
    static Fast::Vr::SideCards cards;
    const uint64_t hash = 0x51DEC0DE00ULL + static_cast<uint64_t>(chosen) * 4U + static_cast<uint64_t>(framed + 1) +
                          (gSide.Dim ? 16U : 0U);
    if (cards.Hash != hash) {
        cards.Hash = hash;
        cards.Width = kCardW, cards.Height = kCardH;
        cards.Pixels.assign(size_t(kCardW) * 2U * kCardH * 4U, 0U);
        for (int card = 0; card < 2; ++card) {
            const float light = card == chosen || !gSide.Dim ? 1.0F : 0.5F;   // The game's own dimming of the other card
            for (uint32_t y = 0; y < kCardH; ++y)
                for (uint32_t x = 0; x < kCardW; ++x) {
                    const size_t from = (size_t(kCardSource[card][1] + y) * 512U + kCardSource[card][0] + x) * 4U;
                    const size_t to = (size_t(y) * kCardW * 2U + card * kCardW + x) * 4U;
                    const bool frame = card == framed && (x < 4U || y < 4U || x >= kCardW - 4U || y >= kCardH - 4U);
                    const float a = frame ? 1.0F : (*atlas)[from + 3U] / 255.0F;
                    for (int c = 0; c < 3; ++c) {
                        const float value = frame ? (c == 0 ? 255.0F : c == 1 ? 242.0F : 176.0F) : (*atlas)[from + c] * light;
                        cards.Pixels[to + c] = static_cast<uint8_t>(std::clamp(value * a, 0.0F, 255.0F));   // Premultiplied
                    }
                    cards.Pixels[to + 3U] = static_cast<uint8_t>(a * 255.0F);
                }
        }
        // TRIAEVUM_VR_SIDE_CARDS_DUMP=<folder>: the panels' picture as painted (the PC's stand-in headset shows no
        // layers), once a change
        if (const char* dump = std::getenv("TRIAEVUM_VR_SIDE_CARDS_DUMP"); dump != nullptr) {
            const std::string path = std::string(dump) + "/side_cards_" + std::to_string(hash & 0xFFU) + ".rgba";
            if (FILE* file = std::fopen(path.c_str(), "wb")) {
                std::fwrite(cards.Pixels.data(), 1U, cards.Pixels.size(), file);
                std::fclose(file);
            }
        }
    }
    cards.Size[0] = kCardW * kSideScale, cards.Size[1] = kCardH * kSideScale;
    for (int card = 0; card < 2; ++card) {
        cards.Centre[card][0] = gSide.X[card], cards.Centre[card][1] = gSide.Y[card];
        cards.Alpha[card] = gSide.Alpha[card];
    }
    Fast::Vr::SetSideCards(cards);
    // TRIAEVUM_VR_SIDE_CARDS_TRACE: each frame's places and opacities, on the fake headset's clock (the picture
    // dumps' clock), to lay the panels over the dumps
    static const bool trace = std::getenv("TRIAEVUM_VR_SIDE_CARDS_TRACE") != nullptr;
    if (trace) {
        Fast::Vr::HandSample clock;
        const double now = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : 0.0;
        std::fprintf(stderr,
                     "TRIAEVUM_VR side cards @%.4f phase %u hash %02x: 0 %.2f,%.2f a%.3f 1 %.2f,%.2f a%.3f input %d\n", now,
                     unsigned(g.Game.VersionPhase), unsigned(hash & 0xFFU), gSide.X[0], gSide.Y[0], gSide.Alpha[0], gSide.X[1],
                     gSide.Y[1], gSide.Alpha[1], int(VersionTakesInput(g.Game)));
    }
}

// ---- the version choice: the game's two cards beside the logo (Reframed's replay), picked with the pointer ------
// Nothing of the panel's is drawn over the game's screen; the cards are the pointer's targets
void DrawVersion(std::vector<UiPrimitive>& out, bool active) {
    for (int card = 0; card < 2 && active; ++card) {
        const Rect at = SideCardRect(card);
        g.Hits.push_back({at.X, at.Y, at.W, at.H, kHitCard + card});
    }
    (void)out;
}

// Settings match the OoTR v9.1 game tabs. Keep VR-only rules outside them.
enum PoolPage { MainPage, LogicPage, InventoryPage, OtherPage, VrPage, PresetsPage };
constexpr const char* kPoolTabs[] = {"Main Rules", "Detailed Logic", "Starting Inventory", "Other"};
constexpr const char* kStartingSections[] = {"Starting Equipment", "Starting Items", "Starting Songs", "Other"};
namespace Start = Randomizer::Starting;
struct StartingChoice {
    unsigned bit;
    int section;
    const char* name;
    Start::Field field{};
    unsigned variant = 0;
};
constexpr StartingChoice kStarters[] = {
    {0, 0, "Kokiri Sword", Start::Sword}, {0, 0, "Giants Knife", Start::TwoHanded, 1},
    {0, 0, "Biggoron Sword", Start::TwoHanded, 2}, {0, 0, "Deku Shield"},
    {1U << 12, 0, "Hylian Shield"}, {1U << 13, 0, "Mirror Shield"},
    {1U << 14, 0, "Goron Tunic"}, {1U << 15, 0, "Zora Tunic"},
    {0, 0, "Iron Boots", Start::Boots}, {1U << 16, 0, "Hover Boots"},
    {0, 0, "Magic Meter", Start::Magic}, {0, 0, "Progressive Strength", Start::Strength},
    {0, 0, "Progressive Scale", Start::Scale}, {0, 0, "Progressive Wallet", Start::Wallet},
    {Randomizer::Agony, 0, "Stone of Agony"}, {0, 0, "Double Defense", Start::Defense},
    {0, 1, "Deku Stick Capacity", Start::Sticks}, {0, 1, "Deku Nut Capacity", Start::Nuts},
    {0, 1, "Bomb Bag", Start::Bombs}, {0, 1, "Bow", Start::Bow},
    {1U << 18, 1, "Fire Arrows"}, {1U << 19, 1, "Din's Fire"},
    {0, 1, "Slingshot", Start::Sling}, {0, 1, "Ocarina", Start::Ocarina},
    {0, 1, "Bombchus", Start::Chus}, {0, 1, "Progressive Hookshot", Start::Hook},
    {1U << 20, 1, "Ice Arrows"}, {1U << 21, 1, "Farore's Wind"},
    {0, 1, "Boomerang", Start::Boom}, {0, 1, "Lens of Truth", Start::Lens},
    {0, 1, "Magic Bean", Start::Beans}, {0, 1, "Megaton Hammer", Start::Hammer},
    {1U << 22, 1, "Light Arrows"}, {1U << 23, 1, "Nayru's Love"},
    {1U << 6, 2, "Zelda's Lullaby"}, {1U << 7, 2, "Epona's Song"}, {1U << 8, 2, "Saria's Song"},
    {1U << 9, 2, "Sun's Song"}, {1U << 10, 2, "Song of Time"}, {1U << 11, 2, "Song of Storms"},
    {1U, 2, "Minuet of Forest"}, {2U, 2, "Bolero of Fire"}, {4U, 2, "Serenade of Water"},
    {8U, 2, "Requiem of Spirit"}, {16U, 2, "Nocturne of Shadow"}, {32U, 2, "Prelude of Light"},
    {Randomizer::Consumables, 3, "Start with Consumables"}
};
static_assert([] {
    unsigned covered = 0;
    for (const auto& item : kStarters) {
        if (!item.bit) continue; // Separate equipment fields or the legacy Deku Shield bit.
        if ((covered & item.bit) || !std::has_single_bit(item.bit)) return false;
        covered |= item.bit;
    }
    return covered == Randomizer::StarterMask;
}());

// The rules being chosen, for the quest of the open bank
Randomizer::Layout Rules() {
    auto rules = g.Rule;
    rules.Mq = g.Game.Mq;
    return rules;
}

// The places which the full item pool of these rules shuffles. Kept, since they only
// change with the rules.
const std::vector<uint16_t>& OpenPlaces(const Randomizer::Layout& rules) {
    static Randomizer::Layout of{};
    static std::vector<uint16_t> places;
    if (places.empty() || of.Mq != rules.Mq || of.Pool != rules.Pool || of.Starter != rules.Starter || of.Extras != rules.Extras ||
        !(of.Rules == rules.Rules)) {
        of = rules;
        places = Randomizer::Logic::Shuffled(rules);
    }
    return places;
}
unsigned ExcludedCount(const Randomizer::Layout& rules) {
    return rules.Rules.Full() ? rules.Shut.Count() : unsigned(std::popcount(rules.Excluded));
}
std::string PoolSummary(const Randomizer::Layout& rules) {
    std::string summary = rules.Rules.Full() ? std::to_string(OpenPlaces(rules).size()) + " locations" :
                                               std::to_string(Randomizer::PoolSize({rules.Mq, rules.Pool})) + " chests";
    if (rules.Pool & Randomizer::TravelRules) summary += " + interiors";
    if (rules.Pool & Randomizer::EnemyMask) summary += " + enemies";
    return summary;
}

// Placing a full item pool takes the headset a moment, so it is done beside the picture.
struct Made {
    Randomizer::Layout Rules{};
    uint32_t Seed = 0;
    Randomizer::Placement Items;
    const char* Error = nullptr;
    bool Good = false;
    int Visit = 0;
};
std::future<Made> gMaking;
void MakeSeed(std::string code) {
    Made job;
    job.Rules = Rules();
    job.Seed = uint32_t(std::strtoul(g.SeedText.c_str(), nullptr, 10));
    job.Visit = g.Visit;
    gMaking = std::async(std::launch::async, [job, code = std::move(code)]() mutable {
        if (code.empty()) {
            // Not every drawing of random rules can be played. The seed then draws again.
            const auto asked = job.Rules;
            const unsigned tries = asked.Rules.Full() && asked.Rules[Randomizer::Settings::RandomRules] ? 12 : 1;
            for (unsigned i = 0; i < tries && !job.Good; ++i) {
                job.Rules = Randomizer::Pages::Draw(asked, job.Seed + i * 0x9e3779b1U);
                job.Good = Randomizer::Logic::Accept(job.Rules, job.Seed, job.Items);
            }
        }
        else {
            job.Rules = Randomizer::Layout{job.Rules.Mq};
            job.Error = Randomizer::ImportCode(code, job.Seed, job.Rules, job.Items);
            job.Good = !job.Error;
        }
        return std::move(job);
    });
}

// One two-column selector. Page each side independently, keeping selection
// keyed to the original item or location even when the visible rows move.
void DrawTransferList(std::vector<UiPrimitive>& out, float mid, bool ready, bool locations) {
    struct Row { std::string label; int hit; };
    constexpr unsigned perPage = 5;
    std::array<std::vector<Row>, 2> rows{};
    if (locations && g.Rule.Rules.Full()) {
        const auto world = Rules();
        const auto& map = world.Mq ? Randomizer::Logic::MqMap : Randomizer::Logic::NormalMap;
        for (const auto i : OpenPlaces(world)) {
            const auto& place = map.Places[i];
            if (Randomizer::Logic::UsualAreas(world.Mq)[place.Region] != g.Area) continue;
            rows[g.Rule.Shut.Has(place.Code)].push_back({Randomizer::Logic::Names[place.Name], kHitPlace + int(i)});
        }
    } else if (locations) {
        const auto world = Rules();
        const auto allowed = Randomizer::Excludable(world);
        for (unsigned i = 0; i < world.MainSize(); ++i) {
            if (!(allowed & (1U << i))) continue;
            const bool right = (g.Rule.Excluded & (1U << i)) != 0;
            const auto* label = Randomizer::FindLocation(world.Mq, world[i])->Name;
            rows[right].push_back({label, kHitExclude + int(i)});
        }
    } else {
        for (int i = 0; i < int(std::size(kStarters)); ++i) {
            const auto& item = kStarters[i];
            if (item.section != g.StartSection) continue;
            const auto amount = item.field.Get(g.Rule.Extras);
            const unsigned selected = item.variant ? unsigned(amount == item.variant) : item.field.maximum ? amount :
                item.bit ? unsigned(bool(g.Rule.Starter & item.bit)) : unsigned(bool(g.Rule.Pool & Randomizer::StartShield));
            const unsigned max = item.variant ? 1 : std::max(1U, item.field.maximum);
            auto label = [&](unsigned count) {
                return std::string(item.name) + (max > 1 ? "  x" + std::to_string(count) : "");
            };
            if (selected < max) rows[0].push_back({label(max - selected), kHitStarter + i});
            if (selected) rows[1].push_back({label(selected), kHitRemoveStarter + i});
        }
    }
    for (int side = 0; side < 2; ++side) {
        const float x = mid - 162 + 164*side;
        const unsigned count = unsigned(rows[side].size()), pages = std::max(1U, (count+perPage-1)/perPage);
        auto& page = g.ListPage[side];
        page %= pages;
        std::string title = side ? (locations ? "Excluded" : "Selected") : (locations ? "Included" : "Available");
        title += " (" + std::to_string(count) + ")";
        if (pages > 1) {
            title += "      " + std::to_string(page+1) + " / " + std::to_string(pages) + "  >";
            PanelButton(out, {x, 86, 160, 18}, kHitNextList + side, VrStone::Blue, title, 8, ready);
        } else PanelHeading(out, {x, 86, 160, 18}, title, 8);
        for (unsigned i = 0; i < perPage && page*perPage+i < count; ++i) {
            const auto& row = rows[side][page*perPage+i];
            const float y = 105 + 17*i;
            if (Hovered(row.hit)) Round(out, x, y, 160, 16, 3, Hex(0xFAD98A, 0.42F), kLRaise);
            SlabText(out, x + 5, y + 8, Fitted(8, row.label, 150, false), row.label, Menu::TextAlign::Left, false);
            if (ready) g.Hits.push_back({x, y, 160, 16, row.hit});
        }
    }
}

// The areas of the full item pool's locations, each with its excluded ones
void DrawAreas(std::vector<UiPrimitive>& out, float mid, bool ready) {
    namespace Logic = Randomizer::Logic;
    constexpr unsigned perPage = 15;
    const auto world = Rules();
    const auto& map = world.Mq ? Logic::MqMap : Logic::NormalMap;
    std::array<unsigned, std::size(Logic::AreaNames)> total{}, shut{};
    for (const auto i : OpenPlaces(world)) {
        const auto area = Logic::UsualAreas(world.Mq)[map.Places[i].Region];
        ++total[area];
        shut[area] += world.Shut.Has(map.Places[i].Code);
    }
    const unsigned count = unsigned(std::count_if(total.begin(), total.end(), [](unsigned n) { return n != 0; }));
    const unsigned pages = std::max(1U, (count + perPage - 1) / perPage), first = g.AreaPage % pages * perPage;
    for (unsigned area = 0, n = 0; area < total.size(); ++area) {
        if (!total[area]) continue;
        const unsigned at = n++;
        if (at < first || at >= first + perPage) continue;
        const std::string name = shut[area] ? std::string(Logic::AreaNames[area]) + " (" + std::to_string(shut[area]) + ")" : Logic::AreaNames[area];
        PanelButton(out, {mid - 162 + 109.5F * ((at - first) % 3), 85 + 18.5F * ((at - first) / 3), 105, 17}, kHitArea + int(area),
                    shut[area] ? VrStone::Amber : VrStone::Blue, name, Fitted(7.5F, name, 98), ready);
    }
    const std::string note = std::to_string(ExcludedCount(world)) + " excluded. They never hold anything important.";
    SlabText(out, mid - (pages > 1 ? 30 : 0), 185, 7, note, Menu::TextAlign::Center, false);
    if (pages > 1) PanelButton(out, {mid + 106, 177, 56, 16}, kHitAreaPage, VrStone::Violet,
                               std::to_string(g.AreaPage % pages + 1) + " / " + std::to_string(pages) + "  >", 7.5F, ready);
}

Randomizer::Presets gPresets;
constexpr unsigned kPresetsPerPage = 10;

void DrawPresets(std::vector<UiPrimitive>& out, float mid, bool ready) {
    using namespace Randomizer;
    const auto& list = gPresets.List();
    const auto* chosen = g.PresetIndex >= 0 && g.PresetIndex < int(list.size()) ? &list[unsigned(g.PresetIndex)] : nullptr;
    const bool confirming = g.PresetAction != 0;
    const unsigned pages = std::max(1U, unsigned(list.size() + kPresetsPerPage - 1) / kPresetsPerPage), first = g.PresetPage % pages * kPresetsPerPage;
    PanelHeading(out, {mid - 162, 8, pages > 1 ? 264.0F : 324.0F, 24}, g.Game.Mq ? "Settings Presets   /   Master Quest" :
                                                                                "Settings Presets   /   Normal", 10);
    if (pages > 1) PanelButton(out, {mid + 106, 9, 56, 22}, kHitPresetPage, VrStone::Blue,
                               std::to_string(g.PresetPage % pages + 1) + " / " + std::to_string(pages) + "  >", 9, ready && !confirming);
    for (unsigned i = first; i < std::min<size_t>(list.size(), first + kPresetsPerPage); ++i) {
        const unsigned at = i - first;
        PanelButton(out, {mid - 162 + 164.0F * (at % 2), 38 + 22.0F * (at / 2), 160, 20}, kHitPresetSlot + int(at),
                    int(i) == g.PresetIndex ? VrStone::Amber : list[i].Readable ? VrStone::Violet : VrStone::Cream, list[i].Name,
                    Fitted(9, list[i].Name, 148), ready && !confirming);
    }
    const auto line = [&](float y, const std::string& label) {
        SlabText(out, mid, y, Fitted(8, label, 315, false), label, Menu::TextAlign::Center, false);
    };
    if (list.empty()) line(82, "No presets yet. Save New keeps your current settings under a name.");
    if (chosen && chosen->Readable) {
        const auto& rules = chosen->Rules;
        const auto items = Start::Count(rules.Extras) + Start::RandomCount.Get(rules.Extras) + std::popcount(rules.Starter & StarterMask) + bool(rules.Pool & StartShield);
        line(155, PoolSummary(rules) + "   /   " + std::to_string(items) + " starting items   /   " + std::to_string(ExcludedCount(rules)) +
                  " excluded   /   Enemies " + EnemyLabel(rules.Pool));
    } else if (chosen) line(155, "This file is not a preset for this version of the game.");
    if (confirming && chosen) {
        const bool erase = g.PresetAction == kHitPresetDelete;
        line(169, std::string(erase ? "Delete " : "Replace ") + chosen->Name + (erase ? "?" : " with your current settings?"));
        PanelButton(out, {mid - 110, 179, 106, 23}, kHitKeep, VrStone::Blue, "Cancel", 9, ready);
        PanelButton(out, {mid + 4, 179, 106, 23}, kHitDo, VrStone::Amber, erase ? "Delete" : "Overwrite", 9, ready);
        return;
    }
    line(169, !g.PresetNotice.empty() ? g.PresetNotice : "Includes VR options. Loading keeps your seed number.");
    const auto button = [&](int at, int id, VrStone stone, const char* label, bool on) {
        PanelButton(out, {mid - 162 + 82.0F * at, 179, 78, 22}, id, on ? stone : VrStone::Violet, label, 9, ready && on);
    };
    button(0, kHitPresetLoad, VrStone::Green, "Load", chosen && chosen->Readable);
    button(1, kHitPresetNew, VrStone::Blue, "Save New", true);
    button(2, kHitPresetSave, VrStone::Blue, "Overwrite", chosen != nullptr);
    button(3, kHitPresetDelete, VrStone::Blue, "Delete", chosen != nullptr);
    PanelButton(out, {mid - 55, 205, 110, 21}, kHitKeep, VrStone::Blue, "Back", 9, ready);
}

void HandlePreset(int chosen) {
    const auto& list = gPresets.List();
    const bool some = g.PresetIndex >= 0 && g.PresetIndex < int(list.size());
    g.PresetNotice.clear();
    if (g.PresetAction) {
        if (chosen == kHitDo && some) {
            if (g.PresetAction == kHitPresetDelete) {
                const bool gone = gPresets.Erase(unsigned(g.PresetIndex));
                g.PresetNotice = gone ? "Preset deleted." : "Could not delete preset.";
                if (gone) g.PresetIndex = -1;
            } else {
                const auto name = list[unsigned(g.PresetIndex)].Name;
                g.PresetNotice = gPresets.Replace(unsigned(g.PresetIndex), Rules()) ? "Preset saved." : "Could not save preset.";
                for (unsigned i = 0; i < gPresets.List().size(); ++i) if (gPresets.List()[i].Name == name) g.PresetIndex = int(i);
            }
        }
        g.PresetAction = 0;
    } else if (chosen == kHitPresetPage) {
        ++g.PresetPage;
        g.PresetIndex = -1;
    } else if (chosen >= kHitPresetSlot && chosen < kHitPresetSlot + int(kPresetsPerPage)) {
        const unsigned pages = std::max(1U, unsigned(list.size() + kPresetsPerPage - 1) / kPresetsPerPage);
        g.PresetIndex = int(g.PresetPage % pages * kPresetsPerPage) + chosen - kHitPresetSlot;
    } else if (some && (chosen == kHitPresetSave || chosen == kHitPresetDelete)) {
        g.PresetAction = chosen;
    } else if (chosen == kHitPresetNew) {
        g.PresetName.clear();
        g.Caps = g.Shift = g.Accents = false;
        g.Asking = Ask::PresetName;
        g.ScreenFrames = 0;
        ++g.Visit;
    } else if (chosen == kHitPresetLoad && some && list[unsigned(g.PresetIndex)].Readable) {
        const auto& preset = list[unsigned(g.PresetIndex)];
        g.Rule = preset.Rules;
        g.ListPage = {};
        g.Area = -1;
        g.Seed = 0;
        g.PresetNotice = preset.Skipped ? preset.Name + " loaded, but " + std::to_string(preset.Skipped) + " of its lines mean nothing here." :
                                          preset.Name + " loaded. You can still change its settings.";
    }
}

// The keyboard's Save or Cancel for a preset's name
void FinishPresetName(bool save) {
    const auto name = PresetNameText();
    g.Asking = Ask::Pool;
    g.ScreenFrames = 0;
    ++g.Visit;
    if (!save) return;
    for (unsigned i = 0; i < gPresets.List().size(); ++i)
        if (Randomizer::PresetText::Same(gPresets.List()[i].Name, name)) {
            // The same name again asks first.
            g.PresetIndex = int(i);
            g.PresetPage = i / kPresetsPerPage;
            g.PresetAction = kHitPresetSave;
            return;
        }
    const int at = gPresets.Taken(name) ? -1 : gPresets.Save(name, Rules());
    g.PresetIndex = at;
    if (at >= 0) g.PresetPage = unsigned(at) / kPresetsPerPage;
    g.PresetNotice = at >= 0 ? name + " saved." : "Could not save it. Try another name.";
    std::fprintf(stderr, "TRIAEVUM_VR randomizer: preset %s\n", at >= 0 ? "saved" : "not saved");
}

// The settings lines of a tab. The starting inventory and the pages outside the
// tabs have none.
const Randomizer::Pages::Section* OpenSection() {
    if (g.PoolTab < 0 || g.PoolTab >= int(g.Section.size())) return nullptr;
    return Randomizer::Pages::SectionOf(unsigned(g.PoolTab), unsigned(g.Section[g.PoolTab]));
}
constexpr unsigned kLinesPerPage = 5, kPicksPerPage = 12;
constexpr unsigned PagesOf(unsigned rows, unsigned perPage) { return std::max(1U, (rows + perPage - 1) / perPage); }

std::vector<const Randomizer::Pages::Line*> LinesOf(const Randomizer::Pages::Section& section) {
    return Randomizer::Pages::Shown(section, Rules());
}

void DrawSections(std::vector<UiPrimitive>& out, float mid, bool ready) {
    const unsigned tab = unsigned(g.PoolTab), count = Randomizer::Pages::SectionCount(tab);
    unsigned pages = 1;
    float weights = 0;
    const auto weight = [](const char* name) { return float(std::strlen(name)) + 5.0F; };
    for (unsigned i = 0; i < count; ++i) {
        const auto& section = *Randomizer::Pages::SectionOf(tab, i);
        pages = std::max(pages, PagesOf(unsigned(LinesOf(section).size()), kLinesPerPage));
        weights += weight(section.Name);
    }
    // Keep the page button's place while any section of the tab needs it.
    constexpr float pager = 50;
    const float room = pages > 1 ? 324 - pager : 324;
    float x = mid - 162;
    for (unsigned i = 0; i < count; ++i) {
        const auto& section = *Randomizer::Pages::SectionOf(tab, i);
        const float w = room * weight(section.Name) / weights;
        PanelButton(out, {x, 61, w - 4, 20}, kHitMainSection + int(i), int(i) == g.Section[tab] ? VrStone::Amber : VrStone::Violet,
                    section.Name, 8, ready);
        x += w;
    }
    const unsigned own = PagesOf(unsigned(LinesOf(*OpenSection()).size()), kLinesPerPage);
    if (own > 1)
        PanelButton(out, {mid + 162 - pager, 61, pager, 20}, kHitNextLines, VrStone::Blue,
                    std::to_string(g.LinePage % own + 1) + " / " + std::to_string(own) + "  >", 8, ready);
}

void DrawLines(std::vector<UiPrimitive>& out, float mid, bool ready, const Randomizer::Pages::Section& section) {
    using namespace Randomizer;
    const auto rules = Rules();
    const auto lines = LinesOf(section);
    const unsigned first = g.LinePage % PagesOf(unsigned(lines.size()), kLinesPerPage) * kLinesPerPage;
    const char* help = nullptr;
    if (lines.empty()) help = "The early chests have no settings here. Restore defaults uses the full item pool.";
    for (unsigned i = 0; i < kLinesPerPage && first + i < lines.size(); ++i) {
        const auto& row = *lines[first + i];
        const bool active = Pages::Active(row, rules);
        const bool number = row.Rule == Pages::Own::None && Settings::Rows[row.Field].What == Settings::Kind::Number;
        const float y = 85 + 19.0F * i;
        const int hit = kHitLine + int(first + i), less = kHitLineLess + int(first + i);
        const auto value = Pages::Value(row, rules);
        SlabText(out, mid - 160, y + 9, Fitted(8, row.Label, 148), row.Label, Menu::TextAlign::Left);
        if (number) {
            PanelButton(out, {mid - 6, y, 30, 18}, less, active ? VrStone::Blue : VrStone::Violet, "-", 9, ready && active);
            SlabText(out, mid + 78, y + 9, 9, value);
            PanelButton(out, {mid + 132, y, 30, 18}, hit, active ? VrStone::Blue : VrStone::Violet, "+", 9, ready && active);
        } else PanelButton(out, {mid - 6, y, 168, 18}, hit, active ? VrStone::Blue : VrStone::Violet, value,
                           Fitted(8, value, 158), ready && active);
        if (Hovered(hit) || Hovered(less)) help = row.Help;
    }
    if (help) SlabText(out, mid, 187, Fitted(7, help, 320, false), help, Menu::TextAlign::Center, false);
}

// A setting with several entries, each of them on or off
void DrawPick(std::vector<UiPrimitive>& out, float mid, bool ready) {
    using namespace Randomizer;
    const auto field = Settings::Field(g.Picking);
    const auto& row = Settings::Rows[field];
    const unsigned pages = PagesOf(row.Count, kPicksPerPage), first = g.PickPage % pages * kPicksPerPage;
    PanelHeading(out, {mid - 162, 8, 324, 24}, std::string(row.Label) + " (" + std::to_string(g.Rule.Rules.Chosen(field)) + ")", 10);
    for (unsigned i = 0; i < kPicksPerPage && first + i < row.Count; ++i)
        PanelButton(out, {mid - 162 + 164.0F * (i % 2), 42 + 24.0F * (i / 2), 160, 21}, kHitPick + int(first + i),
                    g.Rule.Rules.Has(field, first + i) ? VrStone::Amber : VrStone::Blue, row.Choices[first + i],
                    Fitted(8, row.Choices[first + i], 150), ready);
    if (pages > 1)
        PanelButton(out, {mid - 162, 192, 92, 27}, kHitNextPick, VrStone::Blue,
                    std::to_string(g.PickPage % pages + 1) + " / " + std::to_string(pages) + "  >", 9, ready);
    PanelButton(out, {mid - 65, 192, 130, 27}, kHitKeep, VrStone::Green, "Done", 9, ready);
}

// An area of the location picker is open
bool PickingPlaces() {
    const auto* section = OpenSection();
    return section && !section->Count && g.Rule.Rules.Full() && g.Area >= 0;
}
template<class Act>
void EachPlace(Act&& act) {
    const auto world = Rules();
    const auto& map = world.Mq ? Randomizer::Logic::MqMap : Randomizer::Logic::NormalMap;
    for (const auto i : OpenPlaces(world)) if (Randomizer::Logic::UsualAreas(world.Mq)[map.Places[i].Region] == g.Area) act(map.Places[i].Code);
}
bool AreaShut() {
    bool all = true;
    EachPlace([&](unsigned code) { all &= g.Rule.Shut.Has(code); });
    return all;
}

void DrawPoolSettings(std::vector<UiPrimitive>& out) {
    using namespace Randomizer;
    const float mid = gCanvasW * 0.5F;
    const bool ready = g.ScreenFrames >= 12;
    if (g.PoolTab == PresetsPage) return DrawPresets(out, mid, ready);
    if (g.Picking >= 0) return DrawPick(out, mid, ready);
    if (g.PickingTypes) {
        PanelHeading(out, {mid-162, 8, 324, 24}, "Exclude Item Types", 10);
        SlabText(out, mid, 49, 8, "Selected types are excluded from random starting items.");
        for (int i = 0; i < int(std::size(Start::Types)); ++i) {
            const bool selected = g.Rule.Extras & (1ULL << (Start::TypeShift+i));
            PanelButton(out, {mid-162+(i%2)*164, 68.0F+(i/2)*37, 160, 31}, kHitOmit+i,
                        selected ? VrStone::Amber : VrStone::Blue, Start::Types[i], 9, ready);
        }
        PanelButton(out, {mid-65, 192, 130, 27}, kHitKeep, VrStone::Green, "Done", 9, ready);
        return;
    }
    const bool vr = g.PoolTab == VrPage, area = PickingPlaces();
    PanelHeading(out, {mid - 162, 8, 324, 24}, vr ? std::string("VR options") : area ? std::string("Exclude Locations   /   ") + Logic::AreaNames[g.Area] :
                 std::string("Randomizer"), 10);
    auto tabs = [&](const auto& labels, int selected, int first, float y, const float* edges) {
        for (int i = 0; i < int(std::size(labels)); ++i)
            PanelButton(out, {mid - 162 + edges[i], y, edges[i+1]-edges[i]-4, 22}, first+i,
                        i == selected ? VrStone::Amber : VrStone::Violet, labels[i], 8, ready);
    };
    constexpr float top[] = {0, 78, 165, 275, 328}, start[] = {0, 104, 193, 282, 328};
    if (!vr) tabs(kPoolTabs, g.PoolTab, kHitPoolTab, 36, top);
    auto line = [&](float y, const std::string& label) {
        SlabText(out, mid, y, Fitted(8, label, 320, false), label, Menu::TextAlign::Center, false);
    };
    auto field = [&](float y, const char* label, int hit, const char* value, bool active = true) {
        SlabText(out, mid - 155, y+12, Fitted(9, label, 155), label, Menu::TextAlign::Left);
        PanelButton(out, {mid + 6, y, 156, 24}, hit, active ? VrStone::Blue : VrStone::Violet, value, 9, ready && active);
    };
    auto toggle = [&](float y, const char* label, int hit, bool on) {
        field(y, label, hit, on ? "On" : "Off");
    };
    if (const auto* section = OpenSection()) {
        DrawSections(out, mid, ready);
        if (section->Count) DrawLines(out, mid, ready, *section);
        else if (g.Rule.Rules.Full() && g.Area < 0) DrawAreas(out, mid, ready);
        else DrawTransferList(out, mid, ready, true);
    } else if (g.PoolTab == InventoryPage) {
        tabs(kStartingSections, g.StartSection, kHitMainSection, 61, start);
        if (g.StartSection == 3) {
            const bool extra = Start::RandomEnabled.Get(g.Rule.Extras);
            auto setting = [&](float y, const char* label, int hit, bool on) {
                SlabText(out, mid-155, y+10, Fitted(8, label, 185), label, Menu::TextAlign::Left);
                PanelButton(out, {mid+35,y,127,20}, hit, on ? VrStone::Green : VrStone::Blue,
                            on ? "On" : "Off", 8, ready);
            };
            auto adjust = [&](float x, float y, const char* label, unsigned value, unsigned low, unsigned high, int hit) {
                SlabText(out, x, y+10, Fitted(8, label, mid+62-x), label, Menu::TextAlign::Left);
                PanelButton(out, {mid+63,y,32,20}, hit, VrStone::Blue, "-", 10, ready && value > low);
                SlabText(out, mid+112, y+10, 9, std::to_string(value));
                PanelButton(out, {mid+130,y,32,20}, hit+1, VrStone::Blue, "+", 10, ready && value < high);
            };
            setting(85, "Additional Random Starting Items", kHitRandomGrants, extra);
            if (extra) {
                const auto omitted = std::popcount(g.Rule.Extras & Start::TypeMask);
                PanelButton(out, {mid-162,107,144,20}, kHitTypes, VrStone::Violet,
                            "Exclude Item Types (" + std::to_string(omitted) + ")", 8, ready);
                adjust(mid-12, 107, "Amount of Items", Start::RandomCount.Get(g.Rule.Extras), 0, 10, kHitAmountDown);
            }
            setting(129, "Start with Consumables", kHitStarter + int(std::size(kStarters))-1, g.Rule.Starter & Consumables);
            setting(151, "Start with Max Rupees", kHitMaxRupees, g.Rule.Starter & MaxRupees);
            adjust(mid-155, 173, "Starting Hearts", Start::HeartCount(g.Rule.Extras), 3, 20, kHitHeartsDown);
        } else DrawTransferList(out, mid, ready, false);
    } else {
        toggle(52, "Skip opening cutscene", kHitIntro, g.Rule.Pool & SkipIntro);
        field(86, "Enemy shuffle", kHitEnemies, EnemyLabel(g.Rule.Pool));
        line(134, "Only compatible encounters change. Bosses stay in place.");
        line(151, "Variants keeps enemy families together.");
    }
    if (area) {
        PanelButton(out, {mid - 162, 195, 160, 27}, kHitAreaAll, VrStone::Blue, AreaShut() ? "Include all" : "Exclude all", 9, ready);
        PanelButton(out, {mid + 2, 195, 160, 27}, kHitKeep, VrStone::Green, "All areas", 9, ready);
        return;
    }
    PanelButton(out, {mid - 162, 195, 160, 27}, kHitOptionsPool, VrStone::Blue, "Restore defaults", 9, ready);
    PanelButton(out, {mid + 2, 195, 160, 27}, kHitKeep, VrStone::Green, "Done", 9, ready);
}

// A long share code in whole groups of four digits, centred on y
void CodeLines(std::vector<UiPrimitive>& out, float mid, float y, const std::string& code) {
    const std::size_t groups = (code.size() + 2) / 6, lines = (groups + 7) / 8, each = (groups + lines - 1) / lines;
    const float step = lines > 4 ? 7.0F : lines > 2 ? 9.0F : 13.0F;
    for (std::size_t i = 0; i < lines; ++i) {
        const auto row = code.substr(std::min(code.size(), 6 * each * i), 6 * each - 2);
        SlabText(out, mid, y + step * (float(i) - float(lines - 1) / 2), Fitted(lines > 2 ? 7 : 8, row, 320), row);
    }
}

// The seed and rules of an existing file, and its spoiler log for who asks for one
std::future<std::string> gSpoiling;
constexpr unsigned kDetailsPerPage = 7;
void DrawDetails(std::vector<UiPrimitive>& out) {
    const float mid = gCanvasW * 0.5F;
    const auto* record = DetailsOf(g.AskTarget);
    const bool busy = gSpoiling.valid(), ready = g.ScreenFrames >= 12 && !busy;
    PanelHeading(out, {mid - 162, 8, 324, 24}, "Randomizer   /   " + FileWord(g.AskTarget), 10);
    PanelButton(out, {mid - 162, 192, 76, 27}, kHitKeep, VrStone::Blue, "Back", 9, ready);
    if (!record) return;
    const auto rules = record->Chosen(g.Game.Mq);
    const std::string summary = (g.Game.Mq ? "Master Quest   /   Seed " : "Normal   /   Seed ") + std::to_string(record->Seed) + "   /   " +
        PoolSummary(rules) + "   /   " + std::to_string(ExcludedCount(rules)) + " excluded";
    SlabText(out, mid, 42, Fitted(8, summary, 320), summary);
    const auto digits = Randomizer::ShareCode(rules, record->Seed);
    const auto code = Randomizer::GroupCode(digits);
    if (digits.empty()) SlabText(out, mid, 55, 7, "Too many excluded locations for a share code");
    else if (code.size() > 60) CodeLines(out, mid, 62, code);
    else SlabText(out, mid, 58, Fitted(8, "Share code   " + code, 320), "Share code   " + code);
    const auto changes = Randomizer::Spoiler::Changes(rules);
    const unsigned pages = std::max(1U, unsigned(changes.size() + kDetailsPerPage - 1) / kDetailsPerPage), page = g.DetailsPage % pages;
    SlabText(out, mid, 84, 8, changes.empty() ? "Every setting is at its default." : "Settings which are not at their default");
    for (unsigned i = 0; i < kDetailsPerPage && page * kDetailsPerPage + i < changes.size(); ++i) {
        const auto& change = changes[page * kDetailsPerPage + i];
        const float y = 97 + 12.5F * float(i);
        SlabText(out, mid - 160, y, Fitted(8, change.Label, 170, false), change.Label, Menu::TextAlign::Left, false);
        SlabText(out, mid + 160, y, Fitted(8, change.Value, 140, false), change.Value, Menu::TextAlign::Right, false);
    }
    if (pages > 1)
        PanelButton(out, {mid + 86, 192, 76, 27}, kHitDetailsPage, VrStone::Blue, std::to_string(page + 1) + " / " + std::to_string(pages) + "  >", 9, ready);
    if (rules.Rules.Full())
        PanelButton(out, {mid - 78, 192, 156, 27}, kHitSpoiler, VrStone::Violet, busy ? "Saving..." : "Save Spoiler Log", 9, ready);
    const std::string note = !g.DetailsNotice.empty() ? g.DetailsNotice : rules.Rules.Full() ? "The spoiler log is a JSON file which tells where everything is." : "";
    if (!note.empty()) SlabText(out, mid, 186, Fitted(7, note, 320, false), note, Menu::TextAlign::Center, false);
}

// The newer release's page, over the whole picture: its notes from the project's page on GitHub, a page at a time, and
// Install where the release can be installed from here (Android)
constexpr float kNotesTop = 36.0F, kNotesH = 150.0F, kNotesW = 372.0F;

struct NotesRow {
    VrNoteLine::Kind What;
    bool First;         // Of its line: a bullet has its dot there
    std::string Text;
    float Y;            // From the page's top, the row's middle
};

// The notes in rows as wide as the page, by page; made once for each release's notes
const std::vector<std::vector<NotesRow>>& NotesPages(const std::shared_ptr<const VrNotes>& notes) {
    static std::shared_ptr<const VrNotes> made;
    static std::vector<std::vector<NotesRow>> pages;
    if (made == notes && !pages.empty()) return pages;
    made = notes;
    pages.assign(1, {});
    float y = 0.0F;
    constexpr float kRoom = kNotesH - 12.0F;
    const auto height = [](VrNoteLine::Kind what) { return what == VrNoteLine::Kind::Heading ? 11.5F : 9.4F; };
    for (size_t at = 0; notes != nullptr && at < notes->size(); ++at) {
        const auto& note = (*notes)[at];
        const bool heading = note.What == VrNoteLine::Kind::Heading;
        const float size = heading ? 8.2F : 7.0F, step = height(note.What);
        const float width = kNotesW - 20.0F - (note.What == VrNoteLine::Kind::Bullet ? 9.0F : 0.0F);
        std::vector<std::string> rows(1);
        for (size_t from = 0; from < note.Text.size();) {
            const size_t end = std::min(note.Text.find(' ', from), note.Text.size());
            std::string word = note.Text.substr(from, end - from);
            from = end + 1;
            if (word.empty()) continue;
            const std::string longer = rows.back().empty() ? word : rows.back() + " " + word;
            if (rows.back().empty() || Measure(size, longer, heading) <= width) rows.back() = longer;
            else rows.push_back(std::move(word));
        }
        if (y > 0.0F) y += heading ? 5.0F : 1.8F;
        // A heading stays with the first row of what follows it
        const float needed = step * static_cast<float>(heading ? rows.size() : 1) + (heading && at + 1 < notes->size() ? 11.2F : 0.0F);
        if (y > 0.0F && y + needed > kRoom) pages.emplace_back(), y = 0.0F;
        for (size_t row = 0; row < rows.size(); ++row) {
            if (y + step > kRoom) pages.emplace_back(), y = 0.0F;
            pages.back().push_back({note.What, row == 0U, std::move(rows[row]), y + step * 0.5F});
            y += step;
        }
    }
    return pages;
}

void DrawUpdateNotes(std::vector<UiPrimitive>& out) {
    const auto status = VrUpdate();
    const auto notes = VrUpdateNotes();
    const bool installable = VrUpdateInstallable(status), ready = g.ScreenFrames >= 18;
    const float mid = gCanvasW * 0.5F, left = mid - kNotesW * 0.5F;
    PanelHeading(out, {left, 7.0F, kNotesW, 24.0F}, "What's new in OcarinaQuest v" + status.Version, 10.0F);
    Stone(out, VrStone::Cream, left, kNotesTop, kNotesW, kNotesH, kLCard, 5.0F);
    if (notes == nullptr || notes->empty())
        Text(out, mid, kNotesTop + kNotesH * 0.5F, 7.5F, kText, "The release notes could not be read.", Menu::TextAlign::Center);
    const auto& pages = NotesPages(notes);
    const unsigned count = static_cast<unsigned>(pages.size()), page = std::min(g.NotesPage, count - 1U);
    for (const auto& row : pages[page]) {
        const bool heading = row.What == VrNoteLine::Kind::Heading, bullet = row.What == VrNoteLine::Kind::Bullet;
        const float y = kNotesTop + 6.0F + row.Y, size = heading ? 8.2F : 7.0F;
        if (bullet && row.First) Round(out, left + 11.5F, y - 1.1F, 2.6F, 2.6F, 1.3F, Hex(kText), kLIcon);
        // One word wider than the page (an address) is made to fit
        Text(out, left + 10.0F + (bullet ? 9.0F : 0.0F), y,
             Fitted(size, row.Text, kNotesW - 20.0F - (bullet ? 9.0F : 0.0F), heading), kText, row.Text, Menu::TextAlign::Left, heading);
    }
    const std::string foot = installable ? "Your saves and settings stay. The headset asks to confirm the install."
                                         : std::string("Download it from ") + OcarinaQuestRepoUrl();
    SlabText(out, mid, 194.0F, Fitted(7.0F, foot, kNotesW, false), foot, Menu::TextAlign::Center, false);
    PanelButton(out, {left, 204.0F, 92.0F, 27.0F}, kHitKeep, VrStone::Blue, installable ? "Not now" : "Back", 9.0F, ready);
    if (count > 1U) {
        PanelButton(out, {mid - 72.0F, 204.0F, 36.0F, 27.0F}, kHitNotesBefore, page > 0U ? VrStone::Violet : VrStone::Cream, "<", 10.0F, ready && page > 0U);
        SlabText(out, mid, 217.5F, 8.0F, std::to_string(page + 1U) + " / " + std::to_string(count));
        PanelButton(out, {mid + 36.0F, 204.0F, 36.0F, 27.0F}, kHitNotesAfter, page + 1U < count ? VrStone::Violet : VrStone::Cream, ">", 10.0F, ready && page + 1U < count);
    }
    if (installable) PanelButton(out, {left + kNotesW - 92.0F, 204.0F, 92.0F, 27.0F}, kHitDo, VrStone::Green, "Install", 9.0F, ready);
}

// The panel's question (its own, before the game is given anything): the file it is about, Keep on the left, the
// action on the right, at the game's own questions' places
void DrawAsk(std::vector<UiPrimitive>& out) {
    const auto& r = g.Game;
    const int from = Chosen(), to = g.AskTarget;
    std::string question, action, note;
    VrStone stone = VrStone::Red;
    switch (g.Asking) {
    case Ask::Quit: {
        Heading(out, kWideHeading, "Quit OcarinaQuest?");
        const Rect n = Board({16.0F, 62.0F, 288.0F, 45.0F});
        Stone(out, VrStone::Cream, n.X, n.Y, n.W, n.H, kLCard, 5.0F);
        Text(out, n.X + n.W * 0.5F, n.Y + n.H * 0.5F, 7.0F, kText, "The application will close.", Menu::TextAlign::Center);
        const bool ready = g.ScreenFrames >= 18;
        Button(out, kAnswerLeftDrawn, kHitKeep, VrStone::Blue, "Cancel", 9.0F, ready);
        Button(out, kAnswerRightDrawn, kHitDo, VrStone::Red, "Quit Game", 9.0F, ready && CanQuitFromFiles());
        return;
    }
    case Ask::CopyTo:
        question = "Copy " + FileWord(from) + " to " + FileWord(to) + "?", action = "Copy", stone = VrStone::Green;
        break;
    case Ask::Overwrite:
        question = "Replace " + FileWord(to) + " with a copy of " + FileWord(from) + "?", action = "Overwrite";
        note = "The file now in " + FileWord(to) + " cannot be restored.";
        break;
    case Ask::Erase:
        question = "Erase " + FileWord(to) + "?", action = "Erase";
        note = "An erased file cannot be restored.";
        break;
    case Ask::Adventure: {
        const float mid = gCanvasW * 0.5F;
        const bool ready = g.ScreenFrames >= 18;
        PanelHeading(out, {mid - 120, 22, 240, 27}, "Choose Your Adventure");
        PanelButton(out, {mid - 110, 62, 220, 33}, kHitStandard, VrStone::Green, "Standard", 11, ready);
        PanelButton(out, {mid - 110, 110, 220, 33}, kHitRandom, VrStone::Violet, "Randomizer", 10, ready);
        SlabText(out, mid, 155, 7, "Shuffle items, house entrances and enemies.");
        SlabText(out, mid, 169, 6, "Keep this file on a Randomizer build.");
        PanelButton(out, {mid - 42, 184, 84, 25}, kHitKeep, VrStone::Blue, "Back", 9, ready);
        return;
    }
    case Ask::Pool:
        DrawPoolSettings(out);
        return;
    case Ask::PresetName:
        DrawName(out, g.ScreenFrames >= 6);
        return;
    case Ask::Details:
        DrawDetails(out);
        return;
    case Ask::Code:
    case Ask::Seed: {
        const float mid = gCanvasW * 0.5F;
        const bool making = gMaking.valid();
        const bool ready = g.ScreenFrames >= 12 && !making;
        const bool code = g.Asking == Ask::Code;
        const std::string title = code ? "Enter share code" : "Randomizer";
        PanelHeading(out, {mid - 126, 10, 252, 25}, title + (r.Mq ? "   /   Master Quest" : "   /   Normal"));
        const auto display = code ? Randomizer::GroupCode(g.CodeText) :
                             g.SeedText.empty() ? "Enter or roll a seed" : "Seed  " + g.SeedText;
        if (display.size() > 48) CodeLines(out, mid, 50, display);
        else SlabText(out, mid, 50, Fitted(10, display, 315), display);
        for (int i = 0; i < 10; ++i)
            PanelButton(out, {mid - 108 + 44.0F*(i%5), 66 + 30.0F*(i/5), 40, 26}, kHitDigit + i,
                        VrStone::Blue, std::to_string(i), 10, ready);
        PanelButton(out, {mid - 108, 126, 104, 24}, kHitBackspace, VrStone::Blue, "Delete", 8, ready);
        if (code) {
            const bool complete = g.CodeText.size() == Randomizer::CodeLength(g.CodeText);
            PanelButton(out, {mid + 4, 126, 104, 24}, kHitClearCode, VrStone::Blue, "Clear", 8, ready);
            const std::string notice = making ? "Placing the items..." : g.CodeError ? g.CodeError : "Enter your Ocarina Quest code. The length adjusts automatically.";
            SlabText(out, mid, 163, Fitted(8, notice, 315), notice);
            SlabText(out, mid, 180, 7, "Review the settings before creating a file.");
            PanelButton(out, {mid - 108, 192, 76, 26}, kHitKeep, VrStone::Blue, "Back", 9, ready);
            PanelButton(out, {mid - 27, 192, 135, 26}, kHitValidate, complete ? VrStone::Green : VrStone::Blue,
                        "Load code", 9, ready && complete);
            return;
        }
        PanelButton(out, {mid + 4, 126, 104, 24}, kHitRoll, VrStone::Violet, "Roll seed", 8, ready);
        const bool hasShuffle = g.Rule.Starter || !g.Rule.Rules.Empty() || (g.Rule.Pool & (Randomizer::OQ4Options | Randomizer::EnemyMask | Randomizer::ExtraChests |
                                          Randomizer::ForestStart | Randomizer::AgeMask | Randomizer::MixedDoors | Randomizer::TimeMask));
        PanelButton(out, {mid - 162, 154, 70, 23}, kHitOptionsPool, VrStone::Violet, "Settings", 8, ready);
        PanelButton(out, {mid - 88, 154, 97, 23}, kHitPresets, VrStone::Violet, "Settings Presets", 8, ready);
        PanelButton(out, {mid + 13, 154, 70, 23}, kHitVrRules, VrStone::Violet, "VR options", 8, ready);
        PanelButton(out, {mid + 87, 154, 75, 23}, kHitShareCode, VrStone::Blue, "Enter code", 8, ready);
        const char* hint = making ? "Placing the items..." : (!g.Rule.Pool && !hasShuffle) ? "Choose a shuffle in Settings." :
                           !hasShuffle ? "Choose a shuffle or change your starting age." :
                           g.SeedError && ExcludedCount(g.Rule) ? "No valid shuffle. Allow more locations in Detailed Logic." :
                           g.SeedError ? "No valid shuffle. Try different settings or another seed." :
                           "A share code includes the seed and all settings.";
        SlabText(out, mid, 184, Fitted(7, hint, 310, false), hint, Menu::TextAlign::Center, false);
        PanelButton(out, {mid - 108, 192, 76, 26}, kHitKeep, VrStone::Blue, "Back", 9, ready);
        const bool canValidate = !g.SeedText.empty() && hasShuffle;
        PanelButton(out, {mid - 27, 192, 135, 26}, kHitValidate, canValidate ? VrStone::Green : VrStone::Blue,
                    "Validate seed", 9, ready && canValidate);
        return;
    }
    case Ask::Name: {
        question = "Start a new game in " + FileWord(to) + "?", action = "Create", stone = VrStone::Green;
        const float mid = gCanvasW * 0.5F;
        if (g.Seed) {
            question = "Create " + FileWord(to) + " with seed " + std::to_string(g.Seed) + "?";
            const std::string summary = (r.Mq ? "Master Quest   /   " : "Normal   /   ") + PoolSummary(g.Made);
            SlabText(out, mid, 18, Fitted(9, summary, 310), summary);
            const std::string groups = std::string(Randomizer::StartsAdult(g.Seed, g.Made.Pool) ? "Adult" : "Child") +
                "   /   " + Randomizer::OpeningTime(g.Seed, g.Made.Pool).label +
                "   /   " + std::to_string(ExcludedCount(g.Made)) + " excluded";
            SlabText(out, mid, 34, Fitted(8, groups, 310), groups);
            const auto inventory = Start::Count(g.Rule.Extras) + Start::RandomCount.Get(g.Rule.Extras) + std::popcount(g.Rule.Starter & Randomizer::StarterMask) + bool(g.Rule.Pool & Randomizer::StartShield);
            const auto extras = std::to_string(inventory) + " starting items   /   Enemy shuffle " + Randomizer::EnemyLabel(g.Rule.Pool);
            SlabText(out, mid, 49, Fitted(8, extras, 310), extras);
            const auto digits = Randomizer::ShareCode(g.Made, g.Seed);
            const auto display = digits.empty() ? std::string("Too many excluded locations for a share code") :
                                                  "Share code   " + Randomizer::GroupCode(digits);
            if (display.size() > 60) CodeLines(out, mid, 198, Randomizer::GroupCode(digits));
            else SlabText(out, mid, 201, Fitted(9, display, 320), display);
            SlabText(out, mid, 218, 7, Randomizer::StartsAdult(g.Seed, g.Made.Pool) ?
                         "Return as a child outdoors via Pause > Game > Randomizer." :
                         "Use this code to replay the same quest, seed and rules.");
        }
        if (g.SeedError) question = "Could not save seed. Try again.";
        PanelHeading(out, {mid - 110.0F, 62.0F, 220.0F, 26.0F}, question);
        Stone(out, r.Mq ? VrStone::Violet : VrStone::Cream, mid - 110.0F, 101.0F, 220.0F, 38.0F, kLCard, 6.0F);
        constexpr float scale = 0.85F;
        NameBoxes(out, mid - 95.0F * scale, 120.0F - 11.0F * scale, scale, false);
        const bool ready = g.ScreenFrames >= 18;
        PanelButton(out, {mid - 86.0F, 152.0F, 78.0F, 26.0F}, kHitKeep, VrStone::Blue, "Change", 9.0F, ready);
        PanelButton(out, {mid + 8.0F, 152.0F, 78.0F, 26.0F}, kHitDo, stone, action, 9.0F, ready);
        return;
    }
    default: return;
    }
    Heading(out, kWideHeading, question);
    const int shown = g.Asking == Ask::CopyTo ? from : to;
    if (shown >= 0 && shown < 3) FileCard(out, kFileCard, shown, r.Slots[shown], r.Mq, 0);
    const bool ready = g.ScreenFrames >= 18;
    Button(out, kAnswerLeftDrawn, kHitKeep, VrStone::Blue, "Keep", 9.0F, ready);
    Button(out, kAnswerRightDrawn, kHitDo, stone, action, 9.0F, ready);
    if (!note.empty()) {
        const Rect n = Board(kNote);
        Stone(out, VrStone::Cream, n.X, n.Y, n.W, n.H, kLCard, 5.0F);
        Text(out, n.X + n.W * 0.5F, n.Y + n.H * 0.5F, Fitted(6.0F, note, n.W - 10.0F, false), kText, note,
             Menu::TextAlign::Center);
    }
}

bool CopyState(uint32_t state) { return (state >= 25U && state <= 28U) || state == 32U; }

void DrawWorking(std::vector<UiPrimitive>& out) {
    const auto& r = g.Game;
    if (r.Naming) {
        PanelHeading(out, {gCanvasW * 0.5F - 110.0F, 107.0F, 220.0F, 26.0F}, "Creating " + FileWord(Chosen()) + "...");
        return;
    }
    const bool copy = CopyState(r.State);
    const int target = copy ? CopyTarget(r, static_cast<int>(std::min(r.CopyRow, 1U))) : Chosen();
    Heading(out, kWideHeading, copy ? "Copying " + FileWord(Chosen()) + " to " + FileWord(target) + "..."
                                    : "Erasing " + FileWord(target) + "...");
    if (copy) FileCard(out, kFileCard, Chosen(), r.Slots[Chosen()], r.Mq, 0);
}

// The game waits for its save acknowledgement. Keep it there while the player chooses how to
// view cutscenes and which content to play, without advancing the introduction under the panel.
int CreatedFile(const GameRead& r) {
    if (!r.Naming || r.NameState != 4U || r.NamePage != 6U || r.Busy || r.Handle || r.Selected >= 3U) return -1;
    const int file = (r.Mq ? 3 : 0) + static_cast<int>(r.Selected);
    return r.Valid[file] != 0U ? file : -1;
}

struct NewFileChoice {
    int Id;
    const char *Title, *Description;
};
void DrawNewFileChoices(std::vector<UiPrimitive>& out, bool active, const char* heading, const NewFileChoice& first,
                        const NewFileChoice& second, const char* where) {
    const float mid = gCanvasW * 0.5F;
    OutlinedText(out, mid, 36.0F, 14.0F, heading);
    const auto choice = [&](float y, VrStone stone, const NewFileChoice& c) {
        const auto [id, title, description] = c;
        const Rect r{mid - 135.0F, y - 22.0F, 270.0F, 44.0F};
        if (active) Ring(out, r, id);
        Stone(out, stone, r.X, r.Y, r.W, r.H, kLRaise, 6.0F);
        OutlinedText(out, mid, y - 6.0F, Fitted(10.5F, title, r.W - 16.0F), title);
        OutlinedText(out, mid, y + 8.0F, Fitted(7.5F, description, r.W - 16.0F, false), description,
                     Menu::TextAlign::Center, false);
        if (active) g.Hits.push_back({r.X, r.Y, r.W, r.H, id});
    };
    choice(92.0F, VrStone::Blue, first);
    choice(144.0F, VrStone::Green, second);
    const char* note = g.DisplayFailed ? "Could not save. Try again or press B to continue." : where;
    OutlinedText(out, mid, 201.0F, Fitted(7.5F, note, 320.0F, false), note, Menu::TextAlign::Center, false);
}

void DrawCutsceneDisplay(std::vector<UiPrimitive>& out, bool active) {
    DrawNewFileChoices(out, active, "Cutscene Display", {kHitTheatre, "2D Theatre", "Watch on a screen in front of you."},
                       {kHitCinematics, "First Person Cinematics", "Watch from inside the world."},
                       "You can change this in the pause menu under Screens.");
}

void DrawContentChoice(std::vector<UiPrimitive>& out, bool active) {
    DrawNewFileChoices(out, active, "Game Content", {kHitOriginal, "Original Content", "No added enemies or areas."},
                       {kHitExpanded, "Expanded Content", "Adds new enemies and the Cave of Trials to Hyrule Field."},
                       "You can change this in the pause menu under Gameplay.");
}

// The outcome, shown only on the game's evidence: its result state, and the target's validity word (set after a
// copy, cleared after an erase)
void DrawResult(std::vector<UiPrimitive>& out, bool active) {
    const auto& r = g.Game;
    if (r.Naming) {   // A new file's save
        const int file = Chosen();
        const bool made = CreatedFile(r) >= 0;
        std::string text = made ? FileWord(file) + " created." : "The save could not be confirmed.";
        text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
        // In the middle of the picture (the board's places are the file list's, on its left)
        const float mid = gCanvasW * 0.5F;
        PanelHeading(out, {mid - 110.0F, 87.0F, 220.0F, 26.0F}, text);
        PanelButton(out, {mid - 32.0F, 127.0F, 64.0F, 26.0F}, kHitOk, made ? VrStone::Green : VrStone::Amber,
                    "OK", 10.0F, active);
        return;
    }
    const bool copy = r.State == 32U;
    const int target = copy ? CopyTarget(r, static_cast<int>(std::min(r.CopyRow, 1U))) : Chosen();
    const uint32_t valid = target >= 0 ? r.Valid[(r.Mq ? 3 : 0) + target] : 0U;
    const bool done = copy ? valid != 0U : valid == 0U;
    std::string text = copy ? (done ? "Copied to " + FileWord(target) + "." : "The copy could not be confirmed.")
                            : (done ? FileWord(target) + " erased." : "The erase could not be confirmed.");
    if (!text.empty()) text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    Heading(out, kWideHeading, text);
    if (copy && target >= 0) FileCard(out, kFileCard, target, r.Slots[target], r.Mq, 0);
    Button(out, kStartDrawn, kHitOk, done ? VrStone::Green : VrStone::Amber, "OK", 10.0F, active);
}

void Begin(std::vector<Step> script) {
    g.Script = std::move(script);
    g.ScriptAt = 0U;
    g.StepSince = std::chrono::steady_clock::now();
}

void Give(const Step& step) {
    auto& d = g.Driving;
    d = Drive{};
    d.Kind = step.Kind;
    if (step.Kind == Input::Touch) {
        d.X = static_cast<uint16_t>(step.Touch.X + step.Touch.W * 0.5F);
        d.Y = static_cast<uint16_t>(step.Touch.Y + step.Touch.H * 0.5F);
    }
    d.From = Where(g.Game);
    d.Since = std::chrono::steady_clock::now();
    d.What = step.What;
    std::fprintf(stderr, "TRIAEVUM_VR file select: %s - %s given to the game at %u\n", step.What,
                 step.Kind == Input::Touch ? "a touch" : step.Kind == Input::A ? "A" : step.Kind == Input::B ? "B"
                 : step.Kind == Input::Left ? "left" : step.Kind == Input::Start ? "START" : "right", unsigned(d.From));
}

void Abandon(const char* why) {
    std::fprintf(stderr, "TRIAEVUM_VR file select: script abandoned at step %zu of %zu (%s, the game at %u)\n",
                 g.ScriptAt + 1U, g.Script.size(), why, unsigned(Where(g.Game)));
    g.Script.clear();
    g.ScriptAt = 0U;
    g.Driving = Drive{};
}

enum class FileFade { None, ToBoard, FromBoard };
FileFade gFileFade = FileFade::None;
} // namespace

// The source is still a valid cinema picture while the game prepares its destination.
// Exclude it from the curtain's settled-frame count, retaining the normal timeout.
bool VrFileFadeWaiting() {
    if (gFileFade == FileFade::ToBoard) return !g.Game.Active || g.Game.State < 2U;
    if (gFileFade == FileFade::FromBoard) return g.Game.Kind != 3U;
    return false;
}

// The title, version cards and Start all query the same flag. The native save
// bank lookup checks it again alongside the selected card, so returning true
// from the title query alone would route a new MQ file to the Normal bank.
void ApplyVrQuestAvailability(uint32_t pc, uint32_t owner, uint32_t caller,
                              oot3d::recomp::a32::MemoryBus& memory) {
    if (pc == kVrSystemDataLoad) {
        gTemporaryQuestAccess = false;
        return;
    }
    if (owner != kBankMark) return;
    if (caller == 0x00457828U) {
        // A real clear must still unlock and save system.dat in the game.
        RestoreQuestAccess(memory);
        return;
    }
    if (caller != 0x0018CD34U && caller != 0x00348104U && caller != 0x001DAAF4U) return;
    uint8_t mark = 0U;
    if (memory.Read8(kBankMark, &mark) && mark == 0U)
        gTemporaryQuestAccess = memory.Write8(kBankMark, kQuestAvailable);
}

void UpdateVrFileSelect(oot3d::recomp::a32::MemoryBus& memory, bool vrActive, bool cinema, bool blocked) {
    const bool wasSettled = Settled(g.Game);
    const bool leavingVersion = g.Game.Choosing && g.Game.VersionPhase == 6U;
    const auto previous = Where(g.Game);
    g.Game = ReadGame(memory);
    if (gTemporaryQuestAccess && g.Game.Kind == 3U && g.Game.Mode == 0U && !g.Game.Mq)
        RestoreQuestAccess(memory);
    // Music starts before the board becomes active. Waiting for kind 5 lets the
    // first attack through at full level before the gain adjustment.
    const bool cardsGone = leavingVersion && (!g.Game.Choosing || g.Game.VersionPhase != 6U);
    if (vrActive && cardsGone && g.Game.Mode == 2U) BeginVrFileMusic();
    Trace(g.Game);
    ProbeUpdate(memory, g.Game);
    AnimTrace(memory, g.Game);
    CountPlayTime(g.Game, blocked);
    // A copy's or an erase's outcome, a new file's save: the play time follows the file
    {
        const auto& r = g.Game;
        static uint32_t handledState = 0U;
        static int handledFile = -1;
        const int bank = r.Mq ? 3 : 0;
        if (r.Active && r.State == 32U) {
            const int target = CopyTarget(r, static_cast<int>(std::min(r.CopyRow, 1U)));
            if (target >= 0 && r.Valid[static_cast<size_t>(bank + target)] != 0U && (handledState != 32U || handledFile != target)) {
                handledState = 32U, handledFile = target;
                SetPlayTime(bank + target, gPlay.Seconds[static_cast<size_t>(bank + Chosen())]);
                if constexpr (Randomizer::Enabled) {
                    const auto& source = Randomizer::Adventures[bank + Chosen()];
                    // Everything of its own: the rules, the exclusions and where the items are
                    if (!Randomizer::Adventures.Store(bank + target, source.Matches(r.Slots[Chosen()].Units) ? source : Randomizer::Adventure{}))
                        std::fprintf(stderr, "TRIAEVUM_VR randomizer: copy failed\n");
                }
                NoteVrFileSettingsCopied(bank + Chosen(), bank + target);   // Its settings too (oot3d_vr_file_settings.h)
            }
        } else if (r.Active && r.State == 47U) {
            const int target = Chosen();
            if (r.Valid[static_cast<size_t>(bank + target)] == 0U && (handledState != 47U || handledFile != target)) {
                handledState = 47U, handledFile = target;
                SetPlayTime(bank + target, -1);
                if constexpr (Randomizer::Enabled) Randomizer::Adventures.Store(bank + target, 0, {});
                NoteVrFileSettingsErased(bank + target);
            }
        } else if (r.Naming && r.NameState == 4U && r.NamePage == 5U) {
            if (handledState != 5U)
                handledState = 5U, handledFile = Chosen(), SetPlayTime(bank + Chosen(), -1), NoteVrFileSettingsErased(bank + Chosen());
        } else {
            handledState = 0U, handledFile = -1;
        }
    }
    if (Where(g.Game) != g.LastState || Settled(g.Game) != wasSettled) g.StateFrames = 0;
    else ++g.StateFrames;
    g.LastState = Where(g.Game);
    const Screen before = g.Shown;
    // TRIAEVUM_VR_FILESELECT_GAME: the game's own screens only (the trace still runs)
    static const bool gameOnly = std::getenv("TRIAEVUM_VR_FILESELECT_GAME") != nullptr;
    const bool panelOn = vrActive && cinema && !blocked && !gameOnly;
    if (!Fast::Vr::CurtainClosed()) gFileFade = FileFade::None;
    if (panelOn && Fast::Vr::SmoothTransitions()) {
        // Phase 6 moves the selected card upwards. Wait until its trailing edge has cleared
        // the screen, or the animation ends should its final frames be missed.
        if (leavingVersion && gFileFade == FileFade::None &&
            (cardsGone || gSide.Y[g.Game.VersionCard != 0U ? 1 : 0] + 0.5F * kCardH * kSideScale <= 0.0F)) {
            gFileFade = FileFade::ToBoard;
            Fast::Vr::SetCurtain(true, 0.17F);
        } else if (previous != Where(g.Game) && g.Game.Active && (g.Game.State == 10U || g.Game.State == 11U)) {
            gFileFade = FileFade::FromBoard;
            Fast::Vr::SetCurtain(true, 0.32F);
        }
    }
    Screen next = panelOn ? ScreenFor(g.Game, g.Shown) : Screen::None;
    if (g.DisplayFile >= 0) {
        if (next == Screen::Result && CreatedFile(g.Game) == g.DisplayFile)
            next = g.ContentAsked ? Screen::Content : Screen::Display;
        else g.DisplayFile = -1;
    }
    g.Shown = next;
    if (next != Screen::None && next != Screen::Cover) g.Last = next;
    if (next == Screen::None) {
        g.Last = Screen::None;
        // A last input the game took (Start, Back to the title) closes the panel itself: that is no abandon
        const bool tookLast = g.Driving.Kind != Input::None && Where(g.Game) != g.Driving.From && g.ScriptAt + 1U >= g.Script.size();
        if (Scripted() && !tookLast) Abandon("the panel closed");
        if (tookLast)
            std::fprintf(stderr, "TRIAEVUM_VR file select: %s taken (state %u -> %u), the panel closed\n", g.Driving.What,
                         unsigned(g.Driving.From), unsigned(Where(g.Game)));
        g.Script.clear(), g.ScriptAt = 0U, g.Driving = Drive{};
        g.Asking = Ask::None;
    }
    if (next != before) {
        g.ScreenFrames = 0;
        ++g.Visit;
        g.Hover = 0;
        std::fprintf(stderr, "TRIAEVUM_VR file select panel: %s -> %s (state %u)\n", ScreenName(before), ScreenName(next),
                     unsigned(g.Game.State));
    } else {
        ++g.ScreenFrames;
    }
    // The panel's own question belongs to the screen it was asked on
    if (g.Asking != Ask::None && next != Screen::CopyTarget && next != Screen::Actions && next != Screen::Name &&
        next != Screen::Files)
        g.Asking = Ask::None;
    StartVrUpdateCheck();   // Once per start, on its own thread
    // Tests. TRIAEVUM_VR_FILESELECT_TEST_START=<frames>: START given to the game once the title's prompt has been up
    // that long (the run's loading time does not matter). TRIAEVUM_VR_FILESELECT_TEST_DUMP=p<phase>[:<seconds>] or
    // s<state>[:<seconds>]: the numbered picture dumps begin when the version choice reaches that phase, or the file
    // select that state
    {
        static const char* start = std::getenv("TRIAEVUM_VR_FILESELECT_TEST_START");
        static bool started = false;
        const auto& r = g.Game;
        if (start != nullptr && !started && r.Choosing && (r.VersionPhase == 1U || r.VersionPhase == 2U) &&
            g.StateFrames >= std::atoi(start) && !Scripted() && !Fast::Vr::PreparationCover()) {
            started = true;
            g.TestStartFrames = 3;
            std::fprintf(stderr, "TRIAEVUM_VR file select test: START\n");
        }
        static const char* dumpAt = std::getenv("TRIAEVUM_VR_FILESELECT_TEST_DUMP");
        static uint32_t lastPhase = 0U, lastState = 0U;
        static bool dumped = false;   // The first time only
        if (dumpAt != nullptr && !dumped && (dumpAt[0] == 'p' || dumpAt[0] == 's')) {
            const uint32_t want = static_cast<uint32_t>(std::atoi(dumpAt + 1));
            const bool hit = dumpAt[0] == 'p' ? r.Choosing && r.VersionPhase == want && lastPhase != want
                                              : r.Active && r.State == want && lastState != want;
            if (hit) {
                dumped = true;
                const char* colon = std::strchr(dumpAt, ':');
                Fast::Vr::HandSample clock;
                const double now = Fast::Vr::LatestHand(Fast::Vr::kRightHand, &clock) ? clock.Time : 0.0;
                Fast::Vr::DumpPicturesFrom(static_cast<float>(now + (colon != nullptr ? std::atof(colon + 1) : 0.0)));
                std::fprintf(stderr, "TRIAEVUM_VR file select test: picture dumps from %s\n", dumpAt);
            }
        }
        lastPhase = r.Choosing ? r.VersionPhase : 0U;
        lastState = r.Active ? r.State : 0U;
    }

    // The name entry's panel: the game's prefilled name when it opens
    if (!g.Game.Naming) g.NameLoaded = false;
    if (next == Screen::Name && !g.NameLoaded) {
        g.NameLoaded = true;
        g.Caps = g.Shift = g.Accents = false;
        g.Name.clear();
        const int length = std::clamp(g.Game.NameLength, 0, 8);
        for (int unit = 0; unit < 8 && g.Game.NameUnits[unit] != 0U && (unit < length || length == 7); ++unit)
            g.Name.push_back(g.Game.NameUnits[unit]);
        while (!g.Name.empty() && g.Name.back() == 0x20U) g.Name.pop_back();
    }
    const uint32_t s = g.Game.State;
    const bool naming = g.Game.Naming && ((g.Game.NameState == 4U && g.Game.NamePage >= 5U) || g.Game.NameState >= 9U);
    g.Writing = naming || (g.Game.Active && ((s >= 25U && s <= 28U) || (s >= 42U && s <= 44U))) ||
                ((g.Game.Active || g.Game.Naming) && (g.Game.Busy != 0U || g.Game.Handle != 0U));
    // TRIAEVUM_VR_FILESELECT_GHOST (tests): the panel's pointer and driver work but nothing of it is drawn, and the
    // game's own screens stay as the game draws them - its animations as the 3DS shows them, driven by the panel's
    // test steps
    static const bool ghost = std::getenv("TRIAEVUM_VR_FILESELECT_GHOST") != nullptr;
    Oot3dNativeGame::SetReframedFileInterfaceHidden(!ghost && g.Shown != Screen::None && g.Shown != Screen::Version);
    if (panelOn && g.Game.Choosing && !ghost) HideVersionSprites(memory);
    g.VersionReadyFrames = g.Shown == Screen::Version && VersionTakesInput(g.Game) ? g.VersionReadyFrames + 1 : 0;
    if (g.Shown == Screen::Version) {
        if (ghost) PlaceSideCards(memory);   // Their places only: the pointer's targets
        else ShowSideCards(memory);
    }
}

bool VrFileSelectShown() { return g.Shown != Screen::None; }
bool VrVersionChoiceShown() { return g.Shown == Screen::Version; }
bool VrFileSelectHidesBoard() { return g.Shown != Screen::None; }
bool VrFileSelectWriting() { return g.Writing; }
bool VrFileSelectOwnsOptions() { return g.Shown != Screen::None || (g.Game.Kind == 5U && g.Game.Mode == 2U); }
bool TakeVrFileSelectQuit() { return std::exchange(g.QuitWanted, false); }
bool TakeVrFileSelectOptions() { return std::exchange(g.OptionsWanted, false); }

void UpdateVrFileSelectPanel(const VrPauseInput& realInput, float canvasWidth) {
    if (g.Shown == Screen::None) return;
    gCanvasW = canvasWidth;
    VrPauseInput input = realInput;
    ApplyTests(input);
    if (gMaking.valid() && gMaking.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto made = gMaking.get();
        if (made.Visit == g.Visit && (g.Asking == Ask::Seed || g.Asking == Ask::Code)) {
            g.CodeError = made.Error;
            g.SeedError = !made.Good && g.Asking == Ask::Seed;
            if (made.Good) {
                if (g.Asking == Ask::Code) g.Rule = made.Rules, g.SeedText = std::to_string(made.Seed), g.PoolTab = 0;
                g.Seed = made.Seed;
                g.Placed = std::move(made.Items);
                g.Made = made.Rules;
                g.Asking = Ask::Name;
                g.ScreenFrames = 0;
                ++g.Visit;
            }
        }
    }
    if (gSpoiling.valid() && gSpoiling.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const auto name = gSpoiling.get();
        g.DetailsNotice = name.empty() ? "Could not save the spoiler log." : "Saved beside your saves: randomizer_spoilers/" + name;
        std::fprintf(stderr, "TRIAEVUM_VR randomizer: spoiler log %s\n", name.empty() ? "could not be written" : "written");
    }
    const int hoverBefore = g.Hover;
    g.Hover = 0;
    if (input.PointerPresent)
        for (const auto& hit : g.Hits)
            if (input.X >= hit.X && input.X <= hit.X + hit.W && input.Y >= hit.Y && input.Y <= hit.Y + hit.H) g.Hover = hit.Id;
    if (g.Hover != 0 && g.Hover != hoverBefore && !input.Pressed)
        Fast::Vr::HapticPulse(input.PointerHand, 0.10F);
    const bool click = input.Pressed && !g.WasPressed;
    const bool back = input.Back && !g.WasBack;
    static const bool trace = std::getenv("TRIAEVUM_VR_FILESELECT_TRACE") != nullptr;
    if (trace && (click || back))
        std::fprintf(stderr, "TRIAEVUM_VR file select: %s at %.1f, %.1f on %s - %zu targets, %d pointed at (frame %d%s)\n",
                     click ? "a click" : "back", input.X, input.Y, ScreenName(g.Shown), g.Hits.size(), g.Hover, g.ScreenFrames,
                     Scripted() ? ", a script running" : "");
    g.WasPressed = input.Pressed, g.WasBack = input.Back;
    // Nothing new while a script runs, or before the screen has been up a moment
    if (Scripted() || g.ScreenFrames < 6 || (!click && !back)) return;
    const int chosen = back ? (NamingPreset() ? (g.PresetName.empty() ? kHitNameCancel : kHitBackspace) : g.Asking != Ask::None ? kHitKeep : g.Shown == Screen::Name ? kHitBackspace : kHitBack)
                            : g.Hover;
    const auto& r = g.Game;
    if constexpr (Randomizer::Enabled) {
        const auto page = [](Ask next) {
            g.Asking = next;
            g.ScreenFrames = 0;
            g.SeedError = false;
            ++g.Visit;
        };
        if (gMaking.valid()) return;   // The items are being placed.
        if (NamingPreset()) { NameKey(chosen); return; }
        if (g.Asking == Ask::Adventure) {
            if (chosen == kHitKeep) page(Ask::None);
            else if (chosen == kHitStandard) { g.Seed = 0; page(Ask::Name); }
            else if (chosen == kHitRandom) page(Ask::Seed);
            return;
        }
        if (g.Asking == Ask::Pool) {
            using namespace Randomizer;
            if (g.PickingTypes) {
                if (chosen >= kHitOmit && chosen < kHitOmit + int(std::size(Start::Types)))
                    g.Rule.Extras ^= 1ULL << (Start::TypeShift + chosen - kHitOmit);
                if (chosen == kHitKeep) { g.PickingTypes = false; page(Ask::Pool); }
                return;
            }
            if (g.Picking >= 0) {
                const auto field = Settings::Field(g.Picking);
                if (chosen == kHitNextPick) ++g.PickPage;
                else if (chosen >= kHitPick && chosen < kHitPick + int(Settings::Rows[field].Count))
                    g.Rule.Rules.Switch(field, unsigned(chosen - kHitPick), !g.Rule.Rules.Has(field, unsigned(chosen - kHitPick)));
                else if (chosen == kHitKeep) { g.Picking = -1; page(Ask::Pool); }
                return;
            }
            if (g.PoolTab == PresetsPage) {
                if (!chosen) return;
                if (chosen == kHitKeep && !g.PresetAction) page(Ask::Seed);
                else {
                    HandlePreset(chosen);
                    if (!NamingPreset() && (g.PresetAction || chosen == kHitDo || chosen == kHitKeep)) page(Ask::Pool);
                }
                return;
            }
            if (PickingPlaces() && (chosen == kHitKeep || chosen == kHitAreaAll)) {
                if (chosen == kHitKeep) g.Area = -1;
                else {
                    const bool open = AreaShut();
                    EachPlace([&](unsigned code) { g.Rule.Shut.Set(code, !open); });
                }
                g.ListPage = {};
            } else if (chosen == kHitKeep) page(Ask::Seed);
            else if (chosen == kHitOptionsPool) {
                if (g.PoolTab == VrPage) g.Rule.Pool &= ~(SkipIntro | EnemyMask);
                else {
                    g.Rule = Pages::NewGame(r.Mq, g.Rule.Pool);
                    g.ListPage = {};
                }
            } else if (chosen >= kHitPoolTab && chosen < kHitPoolTab + int(std::size(kPoolTabs))) {
                g.PoolTab = chosen - kHitPoolTab;
                g.ListPage = {};
                g.LinePage = 0;
                g.Area = -1;
            } else if (chosen >= kHitMainSection && chosen < kHitMainSection + 10) {
                const int section = chosen - kHitMainSection;
                if (OpenSection() && section < int(Pages::SectionCount(unsigned(g.PoolTab)))) g.Section[g.PoolTab] = section;
                if (g.PoolTab == InventoryPage && section < int(std::size(kStartingSections))) g.StartSection = section;
                g.ListPage = {};
                g.LinePage = 0;
                g.Area = -1;
            } else if (chosen == kHitAreaPage) {
                ++g.AreaPage;
            } else if (chosen >= kHitArea && chosen < kHitArea + int(std::size(Logic::AreaNames))) {
                g.Area = chosen - kHitArea;
                g.ListPage = {};
            } else if (chosen >= kHitPlace && PickingPlaces()) {
                const auto& places = OpenPlaces(Rules());
                const auto at = std::find(places.begin(), places.end(), uint16_t(chosen - kHitPlace));
                if (at == places.end()) return;
                const unsigned code = (r.Mq ? Logic::MqMap : Logic::NormalMap).Places[*at].Code;
                g.Rule.Shut.Set(code, !g.Rule.Shut.Has(code));
            } else if (chosen == kHitNextLines) {
                ++g.LinePage;
            } else if (chosen >= kHitLine && chosen < kHitLineLess + (kHitLineLess - kHitLine)) {
                const bool less = chosen >= kHitLineLess;
                const unsigned index = unsigned(chosen - (less ? kHitLineLess : kHitLine));
                const auto* section = OpenSection();
                if (!section) return;
                const auto lines = LinesOf(*section);
                if (index >= lines.size()) return;
                const auto& row = *lines[index];
                auto rules = Rules();
                if (!Pages::Active(row, rules)) return;
                if (row.Rule == Pages::Own::None && Settings::Rows[row.Field].List()) {
                    g.Picking = int(row.Field);
                    g.PickPage = 0;
                    page(Ask::Pool);
                } else {
                    Pages::Change(row, rules, less ? -1 : 1);
                    g.Rule = rules;
                }
            } else if (chosen == kHitNextList || chosen == kHitNextList + 1) {
                ++g.ListPage[chosen-kHitNextList];
            } else if (g.PoolTab == LogicPage && chosen >= kHitExclude && chosen < kHitExclude + 16) {
                const unsigned bit = 1U << (chosen - kHitExclude);
                if (Excludable(Rules()) & bit) g.Rule.Excluded ^= bit;
            } else if (chosen == kHitRandomGrants) {
                if (Start::RandomEnabled.Get(g.Rule.Extras)) g.Rule.Extras &= ~Start::RandomMask;
                else g.Rule.Extras = Start::RandomEnabled.Set(g.Rule.Extras, 1);
            } else if (chosen == kHitTypes) {
                g.PickingTypes = true;
                page(Ask::Pool);
            } else if (chosen == kHitAmountDown || chosen == kHitAmountUp) {
                const int amount = int(Start::RandomCount.Get(g.Rule.Extras)) + (chosen == kHitAmountUp ? 1 : -1);
                g.Rule.Extras = Start::RandomCount.Set(g.Rule.Extras, unsigned(std::clamp(amount, 0, 10)));
            } else if (chosen == kHitHeartsDown || chosen == kHitHeartsUp) {
                const int offset = int(Start::Hearts.Get(g.Rule.Extras)) + (chosen == kHitHeartsUp ? 1 : -1);
                g.Rule.Extras = Start::Hearts.Set(g.Rule.Extras, unsigned(std::clamp(offset, 0, 17)));
            } else if (g.PoolTab == InventoryPage && chosen >= kHitStarter && chosen < kHitHeartsDown) {
                const bool remove = chosen >= kHitRemoveStarter;
                const unsigned index = chosen - (remove ? kHitRemoveStarter : kHitStarter);
                if (index >= std::size(kStarters)) return;
                const auto& item = kStarters[index];
                if (g.StartSection == item.section) {
                    if (item.field.maximum) {
                        const unsigned value = item.field.Get(g.Rule.Extras);
                        const unsigned next = item.variant ? (remove ? 0 : item.variant) :
                                              remove ? (value ? value-1 : 0) : std::min(value+1, item.field.maximum);
                        g.Rule.Extras = item.field.Set(g.Rule.Extras, next);
                    } else if (item.bit) g.Rule.Starter ^= item.bit;
                    else g.Rule.Pool ^= StartShield;
                }
            } else if (chosen == kHitMaxRupees) {
                g.Rule.Pool &= ~StartRupees;
                g.Rule.Starter ^= MaxRupees;
            } else if (chosen == kHitEnemies) g.Rule.Pool = NextEnemies(g.Rule.Pool);
            else if (chosen == kHitIntro) g.Rule.Pool ^= SkipIntro;
            return;
        }
        if (g.Asking == Ask::Code) {
            if (chosen == kHitKeep) page(Ask::Seed);
            else if (chosen == kHitValidate) {
                g.CodeError = nullptr;
                MakeSeed(g.CodeText);
            } else if (chosen == kHitClearCode || chosen == kHitBackspace) {
                g.CodeError = nullptr;
                if (chosen == kHitClearCode) g.CodeText.clear();
                else if (!g.CodeText.empty()) g.CodeText.pop_back();
            } else if (chosen >= kHitDigit && chosen < kHitDigit + 10 && g.CodeText.size() < Randomizer::CodeLength(g.CodeText)) {
                g.CodeError = nullptr;
                g.CodeText += char('0' + chosen - kHitDigit);
            }
            return;
        }
        if (g.Asking == Ask::Seed) {
            if (!chosen) return;
            g.SeedError = false;
            if (chosen == kHitKeep) page(Ask::Adventure);
            else if (chosen == kHitPresets) {
                gPresets.Open(gPlay.Path.parent_path(), r.Mq);
                g.PresetAction = 0;
                g.PresetIndex = -1;
                g.PresetNotice.clear();
                g.PoolTab = PresetsPage;
                page(Ask::Pool);
            }
            else if (chosen == kHitOptionsPool || chosen == kHitVrRules) {
                if (chosen == kHitVrRules) g.PoolTab = VrPage;
                else if (g.PoolTab == VrPage || g.PoolTab == PresetsPage) g.PoolTab = MainPage;
                page(Ask::Pool);
            }
            else if (chosen == kHitShareCode) page(Ask::Code);
            else if (chosen == kHitBackspace && !g.SeedText.empty()) g.SeedText.pop_back();
            else if (chosen >= kHitDigit && chosen < kHitDigit + 10 && g.SeedText.size() < 6) {
                if (chosen != kHitDigit || !g.SeedText.empty()) g.SeedText += char('0' + chosen - kHitDigit);
            } else if (chosen == kHitRoll) {
                const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
                const auto rolled = uint32_t(uint64_t(now) % Randomizer::MaxSeed + 1);
                // Rules which no seed satisfies keep the roll, and Validate says so. The full item
                // pool finds an arrangement for nearly every seed, so that is left to Validate.
                const auto seed = g.Rule.Rules.Full() ? rolled : Randomizer::Logic::NextSeed(Rules(), rolled);
                g.SeedText = std::to_string(seed ? seed : rolled);
            } else if (chosen == kHitValidate) {
                MakeSeed({});
            }
            return;
        }
        if (g.Asking == Ask::Details) {
            const auto* record = DetailsOf(g.AskTarget);
            if (chosen == kHitKeep) page(Ask::None);
            else if (chosen == kHitDetailsPage) ++g.DetailsPage;
            else if (chosen == kHitSpoiler && record && record->Full() && !gSpoiling.valid())
                gSpoiling = std::async(std::launch::async, [folder = gPlay.Path.parent_path(), file = unsigned(g.AskTarget), rules = record->Chosen(r.Mq),
                                                            seed = record->Seed, items = record->Placed] {
                    return Randomizer::Spoiler::Write(folder, file, rules, seed, items);
                });
            return;
        }
        if (g.Asking == Ask::Name) {
            if (chosen == kHitKeep) { page(g.Seed ? Ask::Seed : Ask::Adventure); return; }
            if (chosen == kHitDo && g.ScreenFrames >= 18) {
                Randomizer::Name name{};
                std::copy_n(g.Name.begin(), std::min(g.Name.size(), name.size()), name.begin());
                Randomizer::Adventure made{g.Seed, name, g.Made.Pool};
                made.Excluded = g.Made.Excluded, made.Starter = g.Made.Starter, made.Extras = g.Made.Extras;
                made.Rules = g.Made.Rules, made.Shut = g.Made.Shut, made.Placed = g.Placed;
                if (!g.Seed) made = {};   // A standard game
                if (Chosen() != g.AskTarget || r.Slots[Chosen()].Used ||
                    !Randomizer::Adventures.Store((r.Mq ? 3 : 0) + Chosen(), std::move(made))) {
                    g.SeedError = true;
                    return;
                }
            }
        }
    }
    if (g.Asking == Ask::Update && (chosen == kHitNotesBefore || chosen == kHitNotesAfter)) {
        const unsigned last = static_cast<unsigned>(NotesPages(VrUpdateNotes()).size()) - 1U;
        g.NotesPage = chosen == kHitNotesAfter ? std::min(g.NotesPage + 1U, last) : g.NotesPage - std::min(g.NotesPage, 1U);
        return;
    }
    // The panel's own question
    if (g.Asking != Ask::None) {
        if (chosen == kHitKeep) {
            std::fprintf(stderr, "TRIAEVUM_VR file select: question answered Keep\n");
            g.Asking = Ask::None;
            g.ScreenFrames = 0, ++g.Visit;
        } else if (chosen == kHitDo && g.ScreenFrames >= 18) {
            const Ask asked = g.Asking;
            g.Asking = Ask::None;
            ++g.Visit;
            if (asked == Ask::Quit) {
                g.QuitWanted = CanQuitFromFiles();
                return;
            }
            std::fprintf(stderr, "TRIAEVUM_VR file select: question answered %s (file %d)\n",
                         asked == Ask::Erase ? "Erase" : asked == Ask::Overwrite ? "Overwrite" : asked == Ask::Name ? "Create" : asked == Ask::Update ? "Install" : "Copy",
                         g.AskTarget + 1);
            if (asked == Ask::Update) {
                // Nothing of the game's is being written (the title: no file open; its save flag and handle clear)
                if (g.Writing || g.Game.Busy != 0U || g.Game.Handle != 0U)
                    std::fprintf(stderr, "TRIAEVUM_VR file select: the update waits - the game is writing\n");
                else if (!StartVrUpdateInstall())
                    std::fprintf(stderr, "TRIAEVUM_VR file select: the update could not start\n");
                return;
            }
            if (asked == Ask::Name) {
                Step ok{kAnyKeyboard, Input::Touch, kNameOkTouch, "the name's OK"};
                ok.WriteName = true;
                Begin({ok, {1044U, Input::Touch, kNameYesTouch, "is this name OK? - Yes"}});
            } else if (asked == Ask::CopyTo) {
                Begin({{14U, Input::Touch, kTargetRows[g.AskRow], "copy to an empty file"}});
            } else if (asked == Ask::Overwrite) {
                Begin({{14U, Input::Touch, kTargetRows[g.AskRow], "copy to a used file"},
                       {17U, Input::Touch, kAnswerRight, "overwrite? - Overwrite"},
                       {22U, Input::Touch, kAnswerLeft, "are you sure? - Overwrite"}});
            } else if (asked == Ask::Erase) {
                Begin({{8U, Input::Touch, kEraseTouch, "Erase"},
                       {37U, Input::Touch, kAnswerRight, "erase? - Yes"},
                       {41U, Input::Touch, kAnswerLeft, "are you sure? - Yes"}});
            }
        }
        return;
    }
    switch (g.Shown) {
    case Screen::Files:
        if (chosen >= kHitSlot && chosen < kHitSlot + 3)
            Begin({{3U, Input::Touch, kSlotRects[chosen - kHitSlot], r.Slots[chosen - kHitSlot].Used ? "a file chosen" : "a new file"}});
        else if (chosen == kHitBack)
            Begin({{3U, Input::B, {}, "back to the title"}});
        else if (chosen == kHitQuit && CanQuitFromFiles())
            g.Asking = Ask::Quit, g.ScreenFrames = 0, ++g.Visit;
        else if (chosen == kHitUpdate && VrUpdate().State == VrUpdateState::Available)
            g.Asking = Ask::Update, g.NotesPage = 0, g.ScreenFrames = 0, ++g.Visit;
        break;
    case Screen::Actions:
        if (Randomizer::Enabled && (chosen == kHitStart || chosen == kHitCopy) &&
            Randomizer::Adventures[(r.Mq ? 3 : 0) + Chosen()].Unreadable(r.Slots[Chosen()].Units)) break;
        if (chosen == kHitStart) {
            gPlay.Starting = (r.Mq ? 3 : 0) + Chosen();
            Begin({{8U, Input::Touch, kStartTouch, "Start"}});
        }
        else if (chosen == kHitCopy) Begin({{8U, Input::Touch, kCopyTouch, "Copy"}});
        else if (chosen == kHitDetails && DetailsOf(Chosen()))
            g.Asking = Ask::Details, g.AskTarget = Chosen(), g.DetailsPage = 0, g.DetailsNotice.clear(), g.ScreenFrames = 0, ++g.Visit;
        else if (chosen == kHitErase) g.Asking = Ask::Erase, g.AskTarget = Chosen(), g.ScreenFrames = 0, ++g.Visit;
        else if (chosen == kHitBack) Begin({{8U, Input::B, {}, "back to the files"}});
        break;
    case Screen::CopyTarget:
        if (chosen == kHitTarget || chosen == kHitTarget + 1) {
            g.AskRow = chosen - kHitTarget;
            g.AskTarget = CopyTarget(r, g.AskRow);
            g.Asking = g.AskTarget >= 0 && r.Slots[g.AskTarget].Used ? Ask::Overwrite : Ask::CopyTo;
            g.ScreenFrames = 0, ++g.Visit;
        } else if (chosen == kHitBack) {
            Begin({{14U, Input::B, {}, "back to the action page"}});
        }
        break;
    case Screen::Result:
        if (chosen == kHitOk || chosen == kHitBack) {
            g.DisplayFile = CreatedFile(r);
            g.DisplayFailed = g.ContentAsked = false;
            if (g.DisplayFile < 0) Begin({{Where(r), Input::A, {}, "result seen"}});
        }
        break;
    case Screen::Display:
        if (g.DisplayFile < 0 || g.DisplayFile != CreatedFile(r)) break;
        if (chosen == kHitBack) {
            g.DisplayFile = -1;
            if (g.DisplayFailed) Begin({{Where(r), Input::A, {}, "result seen"}});
        } else if (chosen == kHitTheatre || chosen == kHitCinematics) {
            if (!SetVrNewFileCutscenes(g.DisplayFile, chosen == kHitCinematics)) {
                g.DisplayFailed = true;
                break;
            }
            std::fprintf(stderr, "TRIAEVUM_VR file select: cutscene display for slot %d: %s\n", g.DisplayFile,
                         chosen == kHitCinematics ? "First Person Cinematics" : "2D Theatre");
            g.DisplayFailed = false;
            g.ContentAsked = true;
        }
        break;
    case Screen::Content:
        if (g.DisplayFile < 0 || g.DisplayFile != CreatedFile(r)) break;
        if (chosen == kHitBack) {
            if (g.DisplayFailed) Begin({{Where(r), Input::A, {}, "result seen"}});
            else g.ContentAsked = false;   // The cutscene choice again
        } else if (chosen == kHitOriginal || chosen == kHitExpanded) {
            if (!SetVrNewFileContent(g.DisplayFile, chosen == kHitExpanded)) {
                g.DisplayFailed = true;
                break;
            }
            std::fprintf(stderr, "TRIAEVUM_VR file select: game content for slot %d: %s\n", g.DisplayFile,
                         chosen == kHitExpanded ? "expanded" : "original");
            Begin({{Where(r), Input::A, {}, "game content chosen"}});
        }
        break;
    case Screen::Name: NameKey(chosen); break;
    case Screen::Version:
        if (!VersionTakesInput(r)) break;
        if (chosen == kHitCard || chosen == kHitCard + 1)
            Begin({{2080U + (r.VersionCard != 0U ? 1U : 0U), Input::Touch, kVersionTouch[chosen - kHitCard],
                    chosen == kHitCard ? "the normal game" : "Master Quest"}});
        break;
    default: break;
    }
    if (g.Shown == Screen::Files && chosen == kHitOptions) {
        g.OptionsWanted = true;
        std::fprintf(stderr, "TRIAEVUM_VR file select: Options chosen\n");
    }
}

void DriveVrFileSelect(Oot3dNativeGame::NativeA32InputFrame& frame, oot3d::recomp::a32::MemoryBus& memory) {
    auto& d = g.Driving;
    if (uint16_t x = 0U, y = 0U; ProbeTouch(&x, &y)) {
        frame.Hid.TouchX = x, frame.Hid.TouchY = y;
        frame.Hid.TouchPressed = true;
        return;
    }
    if (g.TestStartFrames > 0) {
        --g.TestStartFrames;
        ThreeDsRecomp::Input::SetButtonHeld(frame, ThreeDsRecomp::Input::Button::Start, true);
        return;
    }
    if (g.Shown == Screen::None && !Scripted()) return;
    // The player's own input does not reach the game under the panel
    frame.Hid.Buttons = 0U;
    frame.Hid.CirclePadX = frame.Hid.CirclePadY = 0;
    frame.Hid.TouchPressed = false;
    const auto now = std::chrono::steady_clock::now();
    if (d.Kind == Input::None) {
        if (g.ScriptAt >= g.Script.size()) return;
        const auto& step = g.Script[g.ScriptAt];
        if (AtStep(g.Game, step.At) && Settled(g.Game) &&
            (g.Game.Choosing ? VersionTakesInput(g.Game) : g.StateFrames >= kSettleFrames)) {
            if (step.WriteName) WriteName(memory);
            Give(step);
        } else {
            if (now - g.StepSince > kStepTimeout) Abandon("its state not reached");
            return;
        }
    }
    const bool moved = Where(g.Game) != d.From;
    if (moved || now - d.Since > kDriveTimeout) {
        std::fprintf(stderr, "TRIAEVUM_VR file select: %s %s (state %u -> %u after %d frames)\n", d.What,
                     moved ? "taken" : "not taken", unsigned(d.From), unsigned(Where(g.Game)), d.Frames);
        d = Drive{};
        if (!moved) {
            Abandon("an input not taken");
        } else if (++g.ScriptAt >= g.Script.size()) {
            g.Script.clear();
            g.ScriptAt = 0U;
        } else {
            g.StepSince = now;
        }
        return;
    }
    if (d.Frames++ >= kHoldFrames) return;   // Let go: the touch's release, the button's
    switch (d.Kind) {
    case Input::Touch:
        frame.Hid.TouchX = d.X, frame.Hid.TouchY = d.Y;
        frame.Hid.TouchPressed = true;
        break;
    case Input::A: ThreeDsRecomp::Input::SetButtonHeld(frame, ThreeDsRecomp::Input::Button::A, true); break;
    case Input::B: ThreeDsRecomp::Input::SetButtonHeld(frame, ThreeDsRecomp::Input::Button::B, true); break;
    case Input::Left: ThreeDsRecomp::Input::SetButtonHeld(frame, ThreeDsRecomp::Input::Button::DpadLeft, true); break;
    case Input::Right: ThreeDsRecomp::Input::SetButtonHeld(frame, ThreeDsRecomp::Input::Button::DpadRight, true); break;
    case Input::Start: ThreeDsRecomp::Input::SetButtonHeld(frame, ThreeDsRecomp::Input::Button::Start, true); break;
    default: break;
    }
}

std::vector<UiPrimitive> BuildVrFileSelectPresentation(float canvasWidth) {
    std::vector<UiPrimitive> out;
    g.Hits.clear();
    if (g.Shown == Screen::None) return out;
    gCanvasW = canvasWidth;
    out.reserve(800);
    const bool active = !Scripted() && g.Shown != Screen::Cover;
    Screen screen = g.Shown == Screen::Cover ? g.Last : g.Shown;
    if (screen == Screen::None) screen = Screen::Files;
    // While the game accepts the name and confirms it, keep the centred
    // progress message in place instead of flashing the inactive keyboard.
    if (screen == Screen::Name && g.Game.Naming && !g.Script.empty() && g.Script.front().WriteName)
        screen = Screen::Working;
    // Between the board's pages the page the game is moving (its own animation, followed part by part), not taking
    // the pointer (the game takes nothing then either)
    if (g.Shown == Screen::Cover && g.Game.Active && !g.Game.Naming) {
        switch (g.Game.State) {
        case 1: case 2: case 4: screen = Screen::Files; break;
        case 7: case 9: case 12: screen = Screen::Actions; break;
        case 13: case 15: screen = Screen::CopyTarget; break;
        default: break;
        }
    }
    // The name entry: the game's upper picture there is the sky with Link's figure close up; the panel's own sits on
    // a slab of its own over him, the sky around it. A randomizer file's own page
    // has a wider one, which covers the game's description of the file as well.
    if (g.Game.Naming) Stone(out, VrStone::Grey, Ox() + 20.0F, 1.0F, 360.0F, 238.0F, kLPanel, 7.0F);
    else if ((g.Asking == Ask::Details || g.Asking == Ask::Update) && active) Stone(out, VrStone::Grey, Ox() + 4.0F, 1.0F, 392.0F, 238.0F, kLPanel, 7.0F);
    static const bool ghost = std::getenv("TRIAEVUM_VR_FILESELECT_GHOST") != nullptr;
    if (g.Asking == Ask::Update && active) {
        DrawUpdateNotes(out);
        if (ghost) out.clear();
        return out;
    }
    if (g.Asking != Ask::None && active) {
        DrawAsk(out);
        if (ghost) out.clear();
        return out;
    }
    switch (screen) {
    case Screen::Files: DrawFiles(out, active); break;
    case Screen::Actions: DrawActions(out, active); break;
    case Screen::CopyTarget: DrawCopyTarget(out, active); break;
    case Screen::Working: DrawWorking(out); break;
    case Screen::Result: DrawResult(out, active); break;
    case Screen::Display: DrawCutsceneDisplay(out, active); break;
    case Screen::Content: DrawContentChoice(out, active); break;
    case Screen::Name: DrawName(out, active); break;
    case Screen::Version: DrawVersion(out, active && VersionTakesInput(g.Game)); break;
    default: break;
    }
    if (ghost) out.clear();   // The hits stay: the pointer and the test steps still work
    return out;
}

} // namespace Oot3dA32Window
