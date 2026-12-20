#include "oot3d_top_screen_gameplay_runtime.h"

#include <bit>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {
using namespace Oot3dNativeGame;
using GuestState = oot3d::recomp::a32::GuestState;
using ExecutionResult = oot3d::recomp::a32::ExecutionResult;

constexpr std::uint32_t kPlay = 0x01000000U;
constexpr std::uint32_t kPlayer = 0x01100000U;
constexpr std::uint32_t kWeb = 0x01200000U;
constexpr std::uint32_t kRollTable = 0x0053A790U;
constexpr std::uint32_t kRollAction = 0x1234U;
constexpr std::uint32_t kNavi = 0x01400000U; // the fairy, then the run's r6 and r7
constexpr std::uint32_t kRun = kNavi + 0x1000U;
constexpr std::uint32_t kTuning = kNavi + 0x1800U;
constexpr std::uint32_t kDashRollTable = 0x0053A7C0U;
constexpr std::uint32_t kDashQuery = 0x0037577CU;
constexpr std::uint32_t kSave = 0x00587958U;

void Require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

struct Fixture {
  NativeA32Memory Memory;
  TopScreenGameplayRuntime Runtime{Memory};
  TopScreenUiConfig Config{};
  ExecutionResult Result{};
  std::uint32_t Blocks = 0;
  Fixture() {
    std::string error;
    Require(Memory.MapRegion({"globals", 0x00504000U, 0x1000U, true, false, {}}, &error) &&
                Memory.MapRegion({"tuning", 0x0051B000U, 0x1000U, true, false, {}}, &error) &&
                Memory.MapRegion({"save", 0x00587000U, 0x1000U, true, false, {}}, &error) &&
                Memory.MapRegion({"actors", kNavi, 0x2000U, true, false, {}}, &error) &&
                Memory.MapRegion({"roll table", 0x0053A000U, 0x1000U, true, false, {}}, &error) &&
                Memory.MapRegion({"play", kPlay, 0x10000U, true, false, {}}, &error) &&
                Memory.MapRegion({"player", kPlayer, 0x3000U, true, false, {}}, &error) &&
                Memory.MapRegion({"web", kWeb, 0x1000U, true, false, {}}, &error),
            "cannot map the fixture");
    W32(kPlay + 0x20ACU, kPlayer);
    W32(kRollTable + 4U, kRollAction); // child landing roll
    W8(kPlayer + 0x1B3U, 1U);
  }
  void W8(std::uint32_t address, std::uint8_t value) {
    Require(Memory.Write8(address, value), "fixture byte write failed");
  }
  void W16(std::uint32_t address, std::uint16_t value) {
    Require(Memory.Write16(address, value), "fixture halfword write failed");
  }
  void W32(std::uint32_t address, std::uint32_t value) {
    Require(Memory.Write32(address, value), "fixture word write failed");
  }
  void Configure(bool landingRoll, bool rollDash = false) {
    Config.LandingRollFix = landingRoll;
    Config.RollDash = rollDash;
    Runtime.SetConfig(Config);
  }
  bool Execute(std::uint32_t pc, GuestState &state) {
    Blocks = 0U;
    if (!Runtime.ShouldObserve(pc)) return false;
    const bool handled = Runtime.Execute(pc, state, &Result, &Blocks);
    if (handled)
      Require(Blocks == 1U && Result.kind == oot3d::recomp::a32::ExitKind::Branch,
              "a handled hook did not branch once");
    return handled;
  }
};

GuestState WebCaller() {
  GuestState state;
  for (unsigned i = 0; i < state.r.size(); ++i) state.r[i] = 0xAB000000U + i;
  state.r[4] = kWeb;
  state.r[8] = kPlay + 0x2000U;
  state.r[13] = 0x02000000U;
  state.r[15] = kTopScreenLandingRollWebSite;
  state.cpsr = 0x10U;
  return state;
}

void FloorWebAcceptsTheLandingRoll() {
  Fixture f;
  auto state = WebCaller();
  const auto caller = state;
  f.W8(kWeb + 0x2C9U, 1U);
  f.W32(kPlayer + 0x284U, kRollAction);
  f.Configure(false);
  Require(!f.Execute(kTopScreenLandingRollWebSite, state), "the web hook ran without the option");

  f.Configure(true);
  Require(f.Execute(kTopScreenLandingRollWebSite, state) &&
              state.r[15] == kTopScreenLandingRollWebBreak && state.r[0] == kPlayer &&
              state.r[1] == kRollAction && f.Runtime.LandingRollWebBreaks() == 1U,
          "the landing roll did not break the web");
  // cmp r1, #0x95 on the roll action: C set, Z and N clear.
  Require((state.cpsr & 0xF0000000U) == 0x20000000U && state.r[4] == caller.r[4] &&
              state.r[8] == caller.r[8],
          "the web hook did not leave the native block's flags and registers");

  // The native landings, Link on the ground, Link not above the web and
  // other actions all keep the native block.
  for (const std::uint32_t action : {0x6BU, 0x95U, 0x77U}) {
    state = caller;
    f.W32(kPlayer + 0x284U, action);
    Require(!f.Execute(kTopScreenLandingRollWebSite, state), "a native action left the block");
  }
  f.W32(kPlayer + 0x284U, kRollAction);
  f.W16(kPlayer + 0x90U, 1U);
  state = caller;
  Require(!f.Execute(kTopScreenLandingRollWebSite, state), "a grounded roll broke the web");
  f.W16(kPlayer + 0x90U, 0U);
  f.W8(kWeb + 0x2C9U, 0U);
  state = caller;
  Require(!f.Execute(kTopScreenLandingRollWebSite, state), "a roll beside the web broke it");
  Require(f.Runtime.LandingRollWebBreaks() == 1U, "a refused roll was counted");
}

// A world in which Roll Dash can be asked for: gameplay running, Link alive
// on the ground, A held.
void PrepareDash(Fixture &f) {
  f.W32(0x005043D4U + 0x0CU, kPlay);
  f.W8(kPlay + 0x100U, 3U);
  f.W8(kPlay + 0x101U, 2U);
  f.W32(kPlay + 0x14U, 1U);
  f.W16(kSave + 0x44U, 0x30U);
  f.W32(kSave + 0x04U, 0U);
  f.W32(kDashRollTable + 4U, kRollAction);
  f.W16(kPlayer + 0x90U, 1U);
  f.W32(0x0051B2F4U, kTuning);
  f.W16(kTuning + 0x60U, 0x1B2U);
  f.W32(kRun + 0x21CU, std::bit_cast<std::uint32_t>(6.0F));
  f.W16(kRun + 0x20U, 0x1000U);
  f.W16(kPlayer + 0x36U, 0x1000U);
}

// One Player_Update entry with the game's query answering `refused`.
// Returns whether the query was made.
bool UpdatePlayer(Fixture &f, bool refused = false) {
  GuestState entry;
  entry.r[0] = kPlayer;
  entry.r[1] = kPlay;
  entry.r[13] = 0x02000000U;
  entry.r[14] = 0x00111111U;
  entry.r[15] = kTopScreenRollDashUpdate;
  if (!f.Execute(kTopScreenRollDashUpdate, entry)) {
    Require(!f.Runtime.RollDashQueryInFlight() && entry.r[0] == kPlayer && entry.r[1] == kPlay,
            "an update without a query changed the title's registers");
    return false;
  }
  Require(entry.r[15] == kDashQuery && entry.r[14] == kTopScreenRollDashUpdate &&
              entry.r[0] == kPlay && f.Runtime.RollDashQueryInFlight(),
          "the dash did not ask the game's query");
  // The query returns to the entry with its own registers.
  entry.r[0] = refused ? 1U : 0U;
  entry.r[1] = kPlayer + 0x1000U;
  entry.r[15] = kTopScreenRollDashUpdate;
  Require(!f.Execute(kTopScreenRollDashUpdate, entry) && !f.Runtime.RollDashQueryInFlight() &&
              entry.r[0] == kPlayer && entry.r[1] == kPlay && entry.r[14] == 0x00111111U,
          "the title's registers were not restored after the query");
  return true;
}

// The run's move block: returns the factor on the target speed, 1 when the
// block stays native.
float MoveFactor(Fixture &f) {
  GuestState state;
  state.r[4] = kPlayer;
  state.r[6] = kRun;
  state.r[7] = kRun;
  state.r[15] = kTopScreenRollDashMoveBlock;
  f.W32(kPlayer + 0x6CU, 0U);
  if (!f.Execute(kTopScreenRollDashMoveBlock, state)) return 1.0F;
  std::uint32_t speed = 0U;
  std::uint16_t facing = 0U;
  Require(f.Memory.Read32(kPlayer + 0x6CU, &speed) && f.Memory.Read16(kPlayer + 0x36U, &facing) &&
              speed == state.vfp[0] && facing == 0x1000U && state.r[0] == kPlayer &&
              state.r[15] == 0x0035FB14U && state.r[14] == 0x00251D4CU,
          "the move block did not run as the game's block");
  return std::bit_cast<float>(speed) / 6.0F;
}

bool Near(float value, float expected) { return value > expected - 1.0e-4F && value < expected + 1.0e-4F; }

void RollThenHeldActionDashes() {
  Fixture f;
  PrepareDash(f);
  // Option off: nothing leaves compiled code.
  f.Configure(false, false);
  f.W32(kPlayer + 0x284U, kRollAction);
  Require(!UpdatePlayer(f) && !f.Runtime.RollDashActive() && MoveFactor(f) == 1.0F,
          "Roll Dash ran with its option off");

  // Running with A held but no roll before it: no dash.
  f.Configure(false, true);
  f.W32(kPlayer + 0x284U, 0x5678U);
  Require(UpdatePlayer(f) && !f.Runtime.RollDashActive() && MoveFactor(f) == 1.0F,
          "a run without a roll dashed");

  // The roll starts the dash; the roll itself keeps its speed.
  f.W32(kPlayer + 0x284U, kRollAction);
  Require(UpdatePlayer(f) && f.Runtime.RollDashActive() && MoveFactor(f) == 1.0F,
          "the roll did not start the dash at its own speed");
  std::uint16_t word = 0U;
  Require(f.Memory.Read16(kTuning + 0x60U, &word) && word == 0x1C9U, "the tuning word was not raised");

  // After the roll, with A still held: the adult factor.
  f.W32(kPlayer + 0x284U, 0x5678U);
  Require(UpdatePlayer(f) && Near(MoveFactor(f), 1.425F), "the adult dash factor is not 1.425");
  f.W8(kPlayer + 0x1A7U, 1U);
  Require(UpdatePlayer(f) && Near(MoveFactor(f), 1.25F), "the Iron Boots dash factor is not 1.25");
  f.W8(kPlayer + 0x1A7U, 2U);
  Require(UpdatePlayer(f) && Near(MoveFactor(f), 1.425F), "the Hover Boots dash factor is not 1.425");
  f.W32(kSave + 0x04U, 1U);
  Require(UpdatePlayer(f) && Near(MoveFactor(f), 1.35F), "the child dash factor is not 1.35");
  // Off the ground the factor drops from the third update on.
  f.W16(kPlayer + 0x90U, 0U);
  Require(UpdatePlayer(f) && Near(MoveFactor(f), 1.35F) && UpdatePlayer(f) &&
              Near(MoveFactor(f), 1.35F) && UpdatePlayer(f) && Near(MoveFactor(f), 1.18F),
          "the airborne dash factor did not start at the third update");
  f.W16(kPlayer + 0x90U, 1U);
  Require(UpdatePlayer(f) && Near(MoveFactor(f), 1.35F), "landing did not restore the dash factor");

  // The turn block compares against the same scaled speed.
  GuestState turn;
  turn.r[4] = kPlayer;
  turn.r[6] = kRun;
  turn.r[7] = kRun;
  turn.r[15] = kTopScreenRollDashTurnBlock;
  Require(f.Execute(kTopScreenRollDashTurnBlock, turn) && turn.r[15] == 0x00251B80U &&
              turn.r[9] == 0x1000U && turn.r[0] == 0U &&
              Near(std::bit_cast<float>(turn.vfp[23]), 6.0F * 1.35F),
          "the turn block did not take the dash speed");
  f.W16(kPlayer + 0x36U, 0x9000U);
  turn.r[15] = kTopScreenRollDashTurnBlock;
  Require(f.Execute(kTopScreenRollDashTurnBlock, turn) && turn.r[15] == 0x00251B64U &&
              turn.r[0] == 0x8000U,
          "a turn beyond the limit did not take the far branch");
  f.W16(kPlayer + 0x36U, 0x1000U);

  // The animation step runs faster while the dash lasts.
  GuestState step;
  step.r[4] = kPlayer;
  step.r[9] = kPlay;
  step.r[15] = kTopScreenRollDashAnimationBlock;
  step.vfp[0] = std::bit_cast<std::uint32_t>(2.0F);
  Require(f.Execute(kTopScreenRollDashAnimationBlock, step) && step.r[15] == 0x002DD8B0U &&
              step.r[14] == 0x002BE8BCU && step.r[0] == kPlayer && step.r[1] == kPlay &&
              Near(std::bit_cast<float>(step.vfp[0]), 2.0F * 1.425F),
          "the animation step did not take the dash rate");

  // Releasing A ends the dash without a query and restores the tuning word.
  f.W32(kPlay + 0x14U, 0U);
  Require(!UpdatePlayer(f) && !f.Runtime.RollDashActive() && MoveFactor(f) == 1.0F &&
              f.Memory.Read16(kTuning + 0x60U, &word) && word == 0x1B2U,
          "releasing A did not end the dash");
  // Pressing A again without a roll does not bring it back.
  f.W32(kPlay + 0x14U, 1U);
  Require(UpdatePlayer(f) && !f.Runtime.RollDashActive(), "the dash came back without a roll");
}

void TheGameEndsTheDash() {
  const auto dashing = [](Fixture &f) {
    PrepareDash(f);
    f.Configure(false, true);
    f.W32(kPlayer + 0x284U, kRollAction);
    UpdatePlayer(f);
    f.W32(kPlayer + 0x284U, 0x5678U);
    Require(UpdatePlayer(f) && Near(MoveFactor(f), 1.425F), "the fixture is not dashing");
  };
  {
    // The game's query refuses it.
    Fixture f;
    dashing(f);
    Require(UpdatePlayer(f, true) && !f.Runtime.RollDashActive() && MoveFactor(f) == 1.0F,
            "a refused query did not end the dash");
  }
  for (const std::uint32_t flag : {0x00002000U, 0x00200000U, 0x00800000U, 0x08000000U}) {
    // Ledge, climbing, riding, swimming.
    Fixture f;
    dashing(f);
    f.W32(kPlayer + 0x1710U, flag);
    Require(UpdatePlayer(f) && !f.Runtime.RollDashActive() && MoveFactor(f) == 1.0F,
            "an ending state did not end the dash");
  }
  {
    // Link's health at zero.
    Fixture f;
    dashing(f);
    f.W16(kSave + 0x44U, 0U);
    Require(!UpdatePlayer(f) && !f.Runtime.RollDashActive(), "the dash went on without health");
  }
  {
    // The option turned off during a dash.
    Fixture f;
    dashing(f);
    f.Configure(false, false);
    Require(MoveFactor(f) == 1.0F, "the dash speed outlived its option");
    std::uint16_t word = 0U;
    Require(!UpdatePlayer(f) && !f.Runtime.RollDashActive() &&
                f.Memory.Read16(kTuning + 0x60U, &word) && word == 0x1B2U,
            "turning the option off left the tuning word raised");
    Require(!f.Runtime.ShouldObserve(kTopScreenRollDashUpdate) || std::getenv("TRIAEVUM_DASH_TRACE") != nullptr,
            "the update is still observed with the option off");
  }
}

void NaviEntersTheHatWhileDashing() {
  Fixture f;
  PrepareDash(f);
  const auto naviCaller = [] {
    GuestState state;
    state.r[4] = kNavi + 0x900U;
    state.r[5] = kNavi;
    state.r[7] = kPlayer + 0x1000U;
    state.r[15] = kTopScreenRollDashNaviBlock;
    return state;
  };
  auto state = naviCaller();
  f.Configure(false, true);
  Require(!f.Execute(kTopScreenRollDashNaviBlock, state), "Navi's block left the game's code without a dash");
  f.W32(kPlayer + 0x284U, kRollAction);
  UpdatePlayer(f);
  Require(f.Execute(kTopScreenRollDashNaviBlock, state) && state.r[15] == kTopScreenRollDashNaviInHat &&
              state.r[4] == kNavi + 0x900U && state.r[5] == kNavi && state.r[7] == kPlayer + 0x1000U &&
              f.Runtime.RollDashNaviHides() == 1U,
          "Navi did not go into the hat while dashing");
  f.Configure(false, false);
  state = naviCaller();
  Require(!f.Execute(kTopScreenRollDashNaviBlock, state), "Navi's block was taken with the option off");
}
} // namespace

int main() {
  FloorWebAcceptsTheLandingRoll();
  RollThenHeldActionDashes();
  TheGameEndsTheDash();
  NaviEntersTheHatWhileDashing();
  std::cout << "SingleScreen gameplay runtime tests passed\n";
}
