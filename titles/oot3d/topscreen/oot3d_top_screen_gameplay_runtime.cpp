#include "oot3d_top_screen_gameplay_runtime.h"
#include "oot3d_native_trigonometry.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace Oot3dNativeGame {
namespace {
// FUN_00360190 (r0 skeleton, r1 animation, r2 end animation, r3 mode,
// s0 speed, s1 start frame, s2 end frame, s3 morph frames).
constexpr std::uint32_t kAnimationChange = 0x00360190U;
constexpr std::uint32_t kPlayerSkeleton = 0x254U;
constexpr std::uint32_t kPlayerAnimationAge = 0x1B3U;
constexpr std::uint32_t kLandingAnimationTable = 0x198U;
constexpr std::uint32_t kLandingAnimationStack = 0x30U;
constexpr std::uint32_t kLandingTimer = 0x38U;
// The floor web (3.1 0x005F4DA0): its "Link above" byte, Link's action, the
// landing actions it accepts natively and the roll action per age (3.1
// literal 0x005F4DE8, the table the landing roll's animations come from).
constexpr std::uint32_t kPlayStatePlayerFromWeb = 0xACU; // r8 = play + 0x2000
constexpr std::uint32_t kWebLinkAbove = 0x2C9U;
constexpr std::uint32_t kWebLandingAction = 0x6BU;
constexpr std::uint32_t kWebLandingActionHeavy = 0x95U;
constexpr std::uint32_t kLandingRollActionTable = 0x0053A790U;

// The play state and the player, as 3.0 0x005D8BA8 reads them.
constexpr std::uint32_t kPlayStatePointer = 0x005043D4U + 0x0CU;
constexpr std::uint32_t kPlayStateMode = 0x100U;    // 3 = gameplay
constexpr std::uint32_t kPlayStateSubMode = 0x101U; // 2 = running
constexpr std::uint32_t kPlayStatePlayer = 0x20ACU;
constexpr std::uint32_t kPlayerRollAction = 0x284U;
constexpr std::uint32_t kPlayerStateFlags = 0x1710U;
constexpr std::uint32_t kPlayerGroundFlags = 0x90U; // bit 0: on ground

// Roll Dash.
constexpr std::uint32_t kSaveContext = 0x00587958U;
constexpr std::uint32_t kSaveLinkAge = kSaveContext + 0x04U; // 0 adult, 1 child
constexpr std::uint32_t kSaveHealth = kSaveContext + 0x44U;  // s16
constexpr std::uint32_t kPlayStateButtons = 0x14U;           // held buttons, bit 0 is A
// FUN_0037577c(play): non-zero while the game takes control from the player.
constexpr std::uint32_t kDashRefusedQuery = 0x0037577CU;
// The roll's animation for each value of player +0x1B3 (below 6); Link is
// rolling while his animation (+0x284) is that one.
constexpr std::uint32_t kRollActionTable = 0x0053A7C0U;
// Player state flags (+0x1710) that end a dash: hanging from a ledge,
// climbing, riding and swimming.
constexpr std::uint32_t kDashEndingStates = 0x08A02000U;
constexpr std::uint32_t kPlayerBoots = 0x1A7U; // 1 = Iron Boots
constexpr std::uint32_t kPlayerSpeed = 0x6CU;
constexpr std::uint32_t kPlayerFacing = 0x36U;
constexpr std::uint32_t kRunTargetSpeed = 0x21CU; // from r6
constexpr std::uint32_t kRunTargetYaw = 0x20U;    // from r7
// Factors on the run's target speed, and on the animation rate so that
// Link's steps keep up with it.
constexpr float kDashRunAdult = 1.425F, kDashRunChild = 1.35F, kDashRunIronBoots = 1.25F,
                kDashRunAirborne = 1.18F, kDashAnimation = 1.425F;
// Link counts as airborne after this many updates off the ground.
constexpr std::uint8_t kDashAirUpdates = 2U;
// The game's tuning table (pointer at 0x0051B2F4): its word +0x60 is held at
// 0x1C9 instead of 0x1B2 while the dash lasts.
constexpr std::uint32_t kTuningTablePointer = 0x0051B2F4U;
constexpr std::uint32_t kTuningDashWord = 0x60U;
constexpr std::uint16_t kTuningDashNormal = 0x1B2U, kTuningDashRaised = 0x1C9U;
// Continuations of the hooked blocks.
constexpr std::uint32_t kTurnWithinLimit = 0x00251B80U;
constexpr std::uint32_t kTurnBeyondLimit = 0x00251B64U;
constexpr std::uint32_t kTurnLimit = 0x6000U;
constexpr std::uint32_t kMoveSpeedCall = 0x0035FB14U; // Actor_UpdateVelocityXZGravity
constexpr std::uint32_t kMoveSpeedReturn = 0x00251D4CU;
constexpr std::uint32_t kAnimationStepCall = 0x002DD8B0U;
constexpr std::uint32_t kAnimationStepReturn = 0x002BE8BCU;

// Aiming Reticle (3.0 0x005D8C60..0x005D9844).
constexpr std::uint32_t kPlayStateReticleBusy = 0x2134U;
constexpr std::uint32_t kPlayStateCollision = 0xA98U;
constexpr std::uint32_t kPlayerItemAction = 0x1A9U;       // 8..11 bow, 15 slingshot
constexpr std::uint32_t kPlayerAimBlocked = 0x00800000U;  // +0x1710
// The nocked projectile (heldActor), an En_Arrow (actor id 0x16).
constexpr std::uint32_t kPlayerHeldActor = 0x1224U;
constexpr std::uint32_t kPlayerPitch = 0x48U;
constexpr std::uint32_t kPlayerYaw = 0x4AU;
constexpr std::int16_t kActorEnArrow = 0x16;
constexpr std::uint32_t kArrowPosition = 0x28U;
constexpr std::uint32_t kArrowYaw = 0x36U;
constexpr std::uint32_t kLineTest = 0x00369F9CU;  // BgCheck_EntityLineTest1
constexpr std::uint32_t kZarGetCmab = 0x00372F0CU;
constexpr std::uint32_t kMaterialAnimationInit = 0x00372D94U;
constexpr std::uint32_t kReticleScratch = 0x220U;
constexpr std::uint32_t kReticleHit = 0x2104U;
constexpr std::uint32_t kReticleSize = 0x213CU;
constexpr std::uint32_t kReticleColor = 0x2144U;
constexpr std::uint32_t kReticleDotFlag = 0x2146U;
constexpr std::uint32_t kReticleAlpha = 0x2149U;
constexpr std::uint32_t kReticleMaterials = 0x21ACU; // 12 slots, second set at +0x34
constexpr std::uint32_t kReticleDot = 0x2218U;
constexpr std::uint32_t kReticleDotState = 0x221CU;
constexpr std::uint32_t kReticleDotScale = 0x2224U;
constexpr std::uint32_t kReticleDotAnimation = 0x29U;
// FUN_0047b144 0x0047B814..0x0047B8B8, then `bl 0x003721E0`.
constexpr std::uint32_t kReticleScaleGlobal = 0x0050C8E8U;
constexpr std::uint32_t kReticleScaleCall = 0x003721E0U;
constexpr std::uint32_t kReticleScaleReturn = 0x0047B8BCU;

// Sorted: the dispatcher's hook lists keep their order with binary_search.
constexpr std::array<std::uint32_t, 10> kHookPcs{
    kTopScreenRollDashNaviBlock,      kTopScreenLandingRollWebSite, kTopScreenRollDashUpdate,
    kTopScreenRollDashTurnBlock,      kTopScreenRollDashMoveBlock,
    kTopScreenRollDashAnimationBlock, kTopScreenQuickPutAwayDelay,  kTopScreenReticleEntry,
    kTopScreenReticleScaleBlock,      kTopScreenLandingRollSite};

void Branch(oot3d::recomp::a32::GuestState &state, std::uint32_t pc, std::uint32_t target,
            oot3d::recomp::a32::ExecutionResult *result, std::uint32_t *blocksConsumed) {
  state.r[15] = target;
  *result = {oot3d::recomp::a32::ExitKind::Branch, target,
             oot3d::recomp::a32::FallbackReason::None, pc};
  if (blocksConsumed != nullptr) *blocksConsumed = 1U;
}

// TRIAEVUM_DASH_TRACE=1: one line per Player_Update with the dash decided by
// the previous update, Link's position, speed, action and age.
bool RollDashTraceEnabled() noexcept {
  static const bool enabled = std::getenv("TRIAEVUM_DASH_TRACE") != nullptr;
  return enabled;
}

float Float(std::uint32_t bits) noexcept { return std::bit_cast<float>(bits); }
std::uint32_t Bits(float value) noexcept { return std::bit_cast<std::uint32_t>(value); }

std::uint32_t SubtractFlags(std::uint32_t left, std::uint32_t right) noexcept {
  const std::uint32_t value = left - right;
  std::uint32_t flags = value & 0x80000000U;
  if (value == 0U) flags |= 0x40000000U;
  if (left >= right) flags |= 0x20000000U;
  if (((left ^ right) & (left ^ value) & 0x80000000U) != 0U) flags |= 0x10000000U;
  return flags;
}

// |sxth(a - b)| as 0x005D8CF8..0x005D8D0C computes it (-0x8000 stays negative).
std::int32_t AngleDistance(std::int32_t a, std::int32_t b) noexcept {
  std::int32_t value = static_cast<std::int16_t>(static_cast<std::uint16_t>(a - b));
  if (value < 0) value = static_cast<std::int16_t>(static_cast<std::uint16_t>(b - a));
  return value;
}
} // namespace

std::span<const std::uint32_t> TopScreenGameplayRuntime::HookPcs() noexcept {
  static_assert(std::is_sorted(kHookPcs.begin(), kHookPcs.end()));
  return kHookPcs;
}

bool TopScreenGameplayRuntime::ShouldObserve(std::uint32_t pc) const noexcept {
  switch (pc) {
  case kTopScreenQuickPutAwayDelay:
    return mConfig.QuickPutAway;
  case kTopScreenLandingRollSite:
    return mConfig.LandingRollFix || mLandingPending;
  case kTopScreenLandingRollWebSite:
    return mConfig.LandingRollFix;
  case kTopScreenRollDashUpdate:
    // Also with the option off until a query in flight has returned and the
    // tuning word is back.
    return mConfig.RollDash || mDashQueryInFlight || mDashTuningRaised || RollDashTraceEnabled();
  case kTopScreenRollDashTurnBlock:
  case kTopScreenRollDashMoveBlock:
    return mConfig.RollDash && mDashRunFactor != 1.0F;
  case kTopScreenRollDashAnimationBlock:
    return mConfig.RollDash && mDashAnimationFactor != 1.0F;
  case kTopScreenRollDashNaviBlock:
    return mConfig.RollDash && mDashing;
  case kTopScreenReticleEntry:
    return mConfig.AimingReticle || mReticleStep != ReticleStep::None;
  case kTopScreenReticleScaleBlock:
    return mConfig.AimingReticle && mReticleScale != 1.0F;
  default:
    return false;
  }
}

void TopScreenGameplayRuntime::Reset() noexcept {
  mLandingPending = false;
  mLandingCaller = {};
  // The tuning word is not forgotten: loaded memory may hold it raised, and
  // the next update puts it back.
  mDashQueryInFlight = false;
  mDashCaller = {};
  mDashing = false;
  mDashAirUpdates = 0;
  mDashRunFactor = 1.0F;
  mDashAnimationFactor = 1.0F;
  mReticleStep = ReticleStep::None;
  mReticleCaller = {};
  mReticleStableFrames = 0;
  mReticleScale = 1.0F;
}

std::uint32_t TopScreenGameplayRuntime::Read32(std::uint32_t address) const {
  std::uint32_t value = 0U;
  if (!const_cast<NativeA32Memory &>(mMemory).Read32(address, &value))
    throw std::runtime_error("TopScreen gameplay cannot read guest memory");
  return value;
}

bool TopScreenGameplayRuntime::Execute(std::uint32_t pc, oot3d::recomp::a32::GuestState &state,
                                       oot3d::recomp::a32::ExecutionResult *result,
                                       std::uint32_t *blocksConsumed) {
  // Developer candidate dispatch reaches every hook; disabled ones stay native.
  if (!ShouldObserve(pc)) return false;
  switch (pc) {
  case kTopScreenQuickPutAwayDelay:
    if (!mConfig.QuickPutAway) return false;
    state.r[0] = 1U;
    ++mQuickPutAways;
    Branch(state, pc, kTopScreenQuickPutAwayContinue, result, blocksConsumed);
    return true;
  case kTopScreenLandingRollSite:
    return LandingRoll(state, result, blocksConsumed);
  case kTopScreenLandingRollWebSite:
    return LandingRollWeb(state, result, blocksConsumed);
  case kTopScreenRollDashUpdate:
    return RollDashUpdate(state, result, blocksConsumed);
  case kTopScreenRollDashTurnBlock:
  case kTopScreenRollDashMoveBlock:
  case kTopScreenRollDashAnimationBlock:
  case kTopScreenRollDashNaviBlock:
    return RollDashBlock(pc, state, result, blocksConsumed);
  case kTopScreenReticleEntry:
    return ReticleEntry(state, result, blocksConsumed);
  case kTopScreenReticleScaleBlock:
    return ReticleScaleBlock(state, result, blocksConsumed);
  default:
    return false;
  }
}

bool TopScreenGameplayRuntime::LandingRoll(oot3d::recomp::a32::GuestState &state,
                                           oot3d::recomp::a32::ExecutionResult *result,
                                           std::uint32_t *blocksConsumed) {
  if (mLandingPending) {
    // The animation change returned: the landing ends as the native block
    // does, with the caller's registers.
    state = mLandingCaller;
    mLandingPending = false;
    ++mLandingRollReturns;
    state.r[0] = 0xFFFFFFFFU;
    if (!mMemory.Write16(state.r[6] + kLandingTimer, 0xFFFFU))
      throw std::runtime_error("TopScreen landing roll cannot end the landing");
    Branch(state, kTopScreenLandingRollSite, kTopScreenLandingRollContinue, result,
           blocksConsumed);
    return true;
  }
  if (!mConfig.LandingRollFix) return false;
  // 0x005F48FC..0x005F4924: the age's landing animation from the table at
  // r11 + 0x198 ends the animation the caller's frame holds at sp + 0x30.
  std::uint8_t age = 0U;
  std::uint32_t animation = 0U, endAnimation = 0U;
  if (!mMemory.Read8(state.r[4] + kPlayerAnimationAge, &age) ||
      !mMemory.Read32(state.r[13] + kLandingAnimationStack, &animation) ||
      !mMemory.Read32(state.r[11] + age * 4U + kLandingAnimationTable, &endAnimation))
    throw std::runtime_error("TopScreen landing roll cannot read the landing animation");
  mLandingCaller = state;
  mLandingPending = true;
  state.r[0] = state.r[4] + kPlayerSkeleton;
  state.r[1] = animation;
  state.r[2] = endAnimation;
  state.r[3] = 2U;
  state.vfp[0] = Bits(1.0F);
  state.vfp[1] = 0U;
  state.vfp[2] = 0U;
  state.vfp[3] = Bits(8.0F);
  state.r[14] = kTopScreenLandingRollSite;
  ++mLandingRolls;
  Branch(state, kTopScreenLandingRollSite, kAnimationChange, result, blocksConsumed);
  return true;
}

bool TopScreenGameplayRuntime::LandingRollWeb(oot3d::recomp::a32::GuestState &state,
                                              oot3d::recomp::a32::ExecutionResult *result,
                                              std::uint32_t *blocksConsumed) {
  if (!mConfig.LandingRollFix) return false;
  // 3.1 0x005F4DA0: Link is above the web, in the air, and in the roll the
  // landing roll plays for his age. Any other action keeps the native block.
  const auto player = Read32(state.r[8] + kPlayStatePlayerFromWeb);
  const auto action = Read32(player + kPlayerRollAction);
  if (action == kWebLandingAction || action == kWebLandingActionHeavy) return false;
  std::uint8_t linkAbove = 0U, age = 0U;
  std::uint16_t ground = 0U;
  if (!mMemory.Read8(state.r[4] + kWebLinkAbove, &linkAbove) ||
      !mMemory.Read16(player + kPlayerGroundFlags, &ground) ||
      !mMemory.Read8(player + kPlayerAnimationAge, &age))
    throw std::runtime_error("TopScreen landing roll cannot read the floor web");
  if (linkAbove != 1U || (ground & 1U) != 0U ||
      action != Read32(kLandingRollActionTable + age * 4U))
    return false;
  // The native block's registers and flags at its landing continuation.
  state.r[0] = player;
  state.r[1] = action;
  state.cpsr = (state.cpsr & 0x0FFFFFFFU) | SubtractFlags(action, kWebLandingActionHeavy);
  ++mLandingRollWebBreaks;
  Branch(state, kTopScreenLandingRollWebSite, kTopScreenLandingRollWebBreak, result,
         blocksConsumed);
  return true;
}

bool TopScreenGameplayRuntime::RollDashUpdate(oot3d::recomp::a32::GuestState &state,
                                              oot3d::recomp::a32::ExecutionResult *result,
                                              std::uint32_t *blocksConsumed) {
  const std::uint32_t play = Read32(kPlayStatePointer);
  if (mDashQueryInFlight) {
    // The query returned here: decide the dash from its answer, then
    // Player_Update runs with the title's registers.
    const bool refused = state.r[0] != 0U;
    state = mDashCaller;
    mDashQueryInFlight = false;
    ++mDashQueries;
    RollDashDecide(play, !refused);
    return false;
  }
  RollDashTrace(play);
  if (!RollDashRequested(play)) {
    RollDashDecide(play, false);
    return false;
  }
  // Ask the game whether the player is in control; it returns to this entry.
  mDashCaller = state;
  mDashQueryInFlight = true;
  state.r[0] = play;
  state.r[14] = kTopScreenRollDashUpdate;
  Branch(state, kTopScreenRollDashUpdate, kDashRefusedQuery, result, blocksConsumed);
  return true;
}

bool TopScreenGameplayRuntime::RollDashRequested(std::uint32_t play) const {
  if (!mConfig.RollDash || play == 0U) return false;
  std::uint8_t mode = 0U, subMode = 0U;
  std::uint16_t health = 0U;
  return mMemory.Read8(play + kPlayStateMode, &mode) && mode == 3U &&
         mMemory.Read8(play + kPlayStateSubMode, &subMode) && subMode == 2U &&
         Read32(play + kPlayStatePlayer) != 0U &&
         mMemory.Read16(kSaveHealth, &health) && health != 0U &&
         (Read32(play + kPlayStateButtons) & 1U) != 0U;
}

void TopScreenGameplayRuntime::RollDashDecide(std::uint32_t play, bool allowed) {
  mDashRunFactor = 1.0F;
  mDashAnimationFactor = 1.0F;
  if (!allowed) {
    mDashing = false;
  } else {
    const std::uint32_t player = Read32(play + kPlayStatePlayer);
    std::uint8_t actionSet = 0U, boots = 0U;
    std::uint16_t ground = 0U;
    if (!mMemory.Read8(player + kPlayerAnimationAge, &actionSet) ||
        !mMemory.Read8(player + kPlayerBoots, &boots) ||
        !mMemory.Read16(player + kPlayerGroundFlags, &ground))
      throw std::runtime_error("TopScreen roll dash cannot read the player");
    // A roll starts the dash; it then lasts while it stays allowed and Link
    // is in none of the states that end it.
    const bool rolling = actionSet < 6U && Read32(player + kPlayerRollAction) ==
                                               Read32(kRollActionTable + actionSet * 4U);
    if (rolling) mDashing = true;
    if ((Read32(player + kPlayerStateFlags) & kDashEndingStates) != 0U) mDashing = false;
    if (mDashing) {
      mDashAnimationFactor = kDashAnimation;
      // The roll keeps its own speed; the run after it is the dash.
      if (!rolling) {
        if ((ground & 1U) != 0U)
          mDashAirUpdates = 0U;
        else if (mDashAirUpdates != 0xFFU)
          ++mDashAirUpdates;
        mDashRunFactor = mDashAirUpdates > kDashAirUpdates ? kDashRunAirborne
                         : Read32(kSaveLinkAge) != 0U      ? kDashRunChild
                         : boots == 1U                     ? kDashRunIronBoots
                                                           : kDashRunAdult;
      }
    }
  }
  if (mDashing) ++mDashUpdates;

  if (mDashing == mDashTuningRaised) return;
  const std::uint32_t tuning = Read32(kTuningTablePointer);
  if (tuning == 0U) return;
  std::uint16_t word = 0U;
  mMemory.Read16(tuning + kTuningDashWord, &word);
  if (mDashing) {
    if (word != kTuningDashNormal) return;
    mMemory.Write16(tuning + kTuningDashWord, kTuningDashRaised);
  } else if (word == kTuningDashRaised) {
    mMemory.Write16(tuning + kTuningDashWord, kTuningDashNormal);
  }
  mDashTuningRaised = mDashing;
}

bool TopScreenGameplayRuntime::RollDashBlock(std::uint32_t pc,
                                             oot3d::recomp::a32::GuestState &state,
                                             oot3d::recomp::a32::ExecutionResult *result,
                                             std::uint32_t *blocksConsumed) {
  // Each case runs its block as the game does, with the dash's factor on the
  // speed or the rate, and continues where the block does.
  switch (pc) {
  case kTopScreenRollDashTurnBlock: {
    // ldrsh r9, [r7, #0x20]; ldrh r0, [r4, #0x36]; vldr s23, [r6, #0x21C];
    // r0 = |sxth(r0 - r9)|; cmp r0, #0x6000; ble 0x00251B80.
    std::uint16_t targetYaw = 0U, facing = 0U;
    if (!mMemory.Read16(state.r[7] + kRunTargetYaw, &targetYaw) ||
        !mMemory.Read16(state.r[4] + kPlayerFacing, &facing))
      throw std::runtime_error("TopScreen roll dash cannot read the turn");
    const std::int32_t target = std::bit_cast<std::int16_t>(targetYaw);
    const std::int32_t turn = std::abs(static_cast<std::int32_t>(
        static_cast<std::int16_t>(static_cast<std::uint16_t>(facing - target))));
    state.r[9] = static_cast<std::uint32_t>(target);
    state.r[0] = static_cast<std::uint32_t>(turn);
    state.vfp[23] = Bits(Float(Read32(state.r[6] + kRunTargetSpeed)) * mDashRunFactor);
    state.cpsr = (state.cpsr & 0x0FFFFFFFU) | SubtractFlags(state.r[0], kTurnLimit);
    ++mDashSpeedChanges;
    Branch(state, pc, state.r[0] <= kTurnLimit ? kTurnWithinLimit : kTurnBeyondLimit, result,
           blocksConsumed);
    return true;
  }
  case kTopScreenRollDashMoveBlock: {
    // vldr s0, [r6, #0x21C]; vstr s0, [r4, #0x6C]; ldrh r0, [r7, #0x20];
    // strh r0, [r4, #0x36]; mov r0, r4; bl 0x0035FB14.
    const std::uint32_t speed = Bits(Float(Read32(state.r[6] + kRunTargetSpeed)) * mDashRunFactor);
    std::uint16_t targetYaw = 0U;
    if (!mMemory.Write32(state.r[4] + kPlayerSpeed, speed) ||
        !mMemory.Read16(state.r[7] + kRunTargetYaw, &targetYaw) ||
        !mMemory.Write16(state.r[4] + kPlayerFacing, targetYaw))
      throw std::runtime_error("TopScreen roll dash cannot move the player");
    state.vfp[0] = speed;
    state.r[0] = state.r[4];
    state.r[14] = kMoveSpeedReturn;
    ++mDashSpeedChanges;
    Branch(state, pc, kMoveSpeedCall, result, blocksConsumed);
    return true;
  }
  case kTopScreenRollDashAnimationBlock:
    // mov r1, r9; mov r0, r4; bl 0x002DD8B0, the rate in s0.
    state.vfp[0] = Bits(Float(state.vfp[0]) * mDashAnimationFactor);
    state.r[1] = state.r[9];
    state.r[0] = state.r[4];
    state.r[14] = kAnimationStepReturn;
    Branch(state, pc, kAnimationStepCall, result, blocksConsumed);
    return true;
  case kTopScreenRollDashNaviBlock:
    ++mDashNaviHides;
    Branch(state, pc, kTopScreenRollDashNaviInHat, result, blocksConsumed);
    return true;
  default:
    return false;
  }
}

void TopScreenGameplayRuntime::RollDashTrace(std::uint32_t play) const {
  if (!RollDashTraceEnabled() || play == 0U) return;
  const std::uint32_t player = Read32(play + kPlayStatePlayer);
  if (player == 0U) return;
  static unsigned long updates = 0;
  std::fprintf(stderr,
               "TRIAEVUM_DASH update=%lu option=%d dash=%d run_factor=%.3f animation_factor=%.3f "
               "pos=%.1f,%.1f,%.1f speed=%.3f action=%08x child=%u navi_flags=%08x\n",
               ++updates, mConfig.RollDash ? 1 : 0, mDashing ? 1 : 0, mDashRunFactor,
               mDashAnimationFactor, Float(Read32(player + 0x28U)), Float(Read32(player + 0x2CU)),
               Float(Read32(player + 0x30U)), Float(Read32(player + kPlayerSpeed)),
               Read32(player + kPlayerRollAction), Read32(kSaveLinkAge) != 0U ? 1U : 0U,
               Read32(player + 0x1714U));
}

bool TopScreenGameplayRuntime::ReticleEntry(oot3d::recomp::a32::GuestState &state,
                                            oot3d::recomp::a32::ExecutionResult *result,
                                            std::uint32_t *blocksConsumed) {
  const std::uint32_t play = Read32(kPlayStatePointer);
  switch (mReticleStep) {
  case ReticleStep::LineTest: {
    // BgCheck_EntityLineTest1 returned; FUN_0047b144 then runs natively.
    const bool hit = state.r[0] != 0U;
    state = mReticleCaller;
    mReticleStep = ReticleStep::None;
    if (!hit) return false;
    ++mReticleHits;
    const std::uint32_t frame = (state.r[13] - kReticleScratch) & ~7U;
    std::array<float, 3> point{};
    for (std::uint32_t axis = 0; axis < 3U; ++axis) {
      const std::uint32_t word = Read32(frame + 0x188U + axis * 4U);
      mMemory.Write32(play + kReticleHit + axis * 4U, word);
      point[axis] = Float(word);
    }
    // 0x005D96E4..0x005D9844: distance x (1/700) sizes the dot.
    const float dx = point[0] - mReticleOrigin[0];
    const float dy = point[1] - mReticleOrigin[1];
    const float dz = point[2] - mReticleOrigin[2];
    float sum = dy * dy;
    const float xx = dx * dx;
    sum = sum + xx;
    const float zz = dz * dz;
    sum = sum + zz;
    const float distance = std::sqrt(sum) * Float(0x3ABB3EE7U);
    float dotScale = 0.25F;
    mReticleScale = 0.25F;
    if (!(distance < 0.25F)) {
      dotScale = !(distance > 3.0F) ? distance : 3.0F;
      mReticleScale = !(distance > 1.6F) ? distance : Float(0x3FCCCCCDU);
    }
    mMemory.Write32(play + kReticleDotScale, Bits(dotScale));
    const std::uint32_t dot = Read32(play + kReticleDot);
    if (dot == 0U || Read32(play + kReticleDotState) == 2U) {
      ReticleFinish(play);
      return false;
    }
    mReticleCaller = state;
    mReticleStep = ReticleStep::DotAnimation;
    state.r[0] = dot;
    state.r[1] = kReticleDotAnimation;
    state.r[14] = kTopScreenReticleEntry;
    Branch(state, kTopScreenReticleEntry, kZarGetCmab, result, blocksConsumed);
    return true;
  }
  case ReticleStep::DotAnimation: {
    // ZAR_GetCMABByIndex(dot, 0x29): the hookshot dot's colour animation.
    const std::uint32_t handle = state.r[0];
    state = mReticleCaller;
    mReticleStep = ReticleStep::None;
    const std::uint32_t animation = handle != 0U ? Read32(handle) : 0U;
    if (animation == 0U) {
      ReticleFinish(play);
      return false;
    }
    for (const std::uint32_t row : {0x6CU, 0x7CU, 0x8CU}) {
      mMemory.Write32(animation + row, Bits(1.0F));
      mMemory.Write32(animation + row + 0x40U, 0x3D4CCCCDU);
      mMemory.Write32(animation + row + 0x80U, 0x3D4CCCCDU);
    }
    mReticleDot = handle;
    mReticleMaterial = 0U;
    return ReticleNextMaterial(state, result, blocksConsumed);
  }
  case ReticleStep::DotMaterial:
    state = mReticleCaller;
    mReticleStep = ReticleStep::None;
    return ReticleNextMaterial(state, result, blocksConsumed);
  case ReticleStep::None:
    break;
  }

  // 0x005D8BC8: the scale is 1 unless this frame's aim sets it.
  mReticleScale = 1.0F;
  ++mReticleCalls;
  if (!mConfig.AimingReticle || play == 0U) return false;
  std::uint8_t mode = 0, subMode = 0, itemAction = 0;
  if (!mMemory.Read8(play + kPlayStateMode, &mode) || mode != 3U ||
      !mMemory.Read8(play + kPlayStateSubMode, &subMode) || subMode != 2U ||
      Read32(play + kPlayStateReticleBusy) != 0U)
    return false;
  const std::uint32_t player = Read32(play + kPlayStatePlayer);
  if (player == 0U || !mMemory.Read8(player + kPlayerItemAction, &itemAction) ||
      (itemAction != 0xFU && static_cast<std::uint8_t>(itemAction - 8U) > 3U) ||
      (Read32(player + kPlayerStateFlags) & kPlayerAimBlocked) != 0U)
    return false;
  const std::uint32_t arrow = Read32(player + kPlayerHeldActor);
  std::uint16_t actorId = 0, arrowYaw = 0, playerYaw = 0, playerPitch = 0;
  if (arrow == 0U || !mMemory.Read16(arrow, &actorId) ||
      static_cast<std::int16_t>(actorId) != kActorEnArrow ||
      !mMemory.Read16(player + kPlayerYaw, &playerYaw) ||
      !mMemory.Read16(arrow + kArrowYaw, &arrowYaw) ||
      !mMemory.Read16(player + kPlayerPitch, &playerPitch))
    return false;
  std::int32_t yaw = static_cast<std::int16_t>(arrowYaw);
  if (AngleDistance(yaw, static_cast<std::int16_t>(playerYaw)) >= 0x1800)
    yaw = static_cast<std::int16_t>(playerYaw);
  // 0x005D8D14..0x005D95FC: four steady aim frames before the first cast.
  if (mReticleArrow == arrow &&
      mReticleLastCall == static_cast<std::uint8_t>(mReticleCalls - 1U)) {
    if (AngleDistance(yaw, static_cast<std::int16_t>(mReticleYaw)) >= 0x300)
      mReticleStableFrames = 0U;
    else if (mReticleStableFrames <= 0xF9U)
      ++mReticleStableFrames;
  } else {
    mReticleArrow = arrow;
    mReticleStableFrames = 0U;
  }
  mReticleYaw = static_cast<std::uint16_t>(yaw);
  mReticleLastCall = mReticleCalls;
  if (mReticleStableFrames <= 3U) return false;

  // 0x005D960C..0x005D96C0: a 6000-unit line from the eye along the aim.
  const std::uint32_t frame = (state.r[13] - kReticleScratch) & ~7U;
  if (state.r[13] < kReticleScratch || !mMemory.IsWritable(frame, kReticleScratch))
    throw std::runtime_error("TopScreen aiming reticle has no caller stack");
  const std::int32_t pitch = static_cast<std::int16_t>(
      static_cast<std::uint16_t>(static_cast<std::int16_t>(playerPitch) - 0x82));
  const float horizontal = NativeTrigonometry(mMemory, pitch, true);
  for (std::uint32_t axis = 0; axis < 3U; ++axis)
    mReticleOrigin[axis] = Float(Read32(arrow + kArrowPosition + axis * 4U));
  constexpr float kReach = 6000.0F;
  std::array<float, 3> end{};
  float along = NativeTrigonometry(mMemory, yaw, false) * horizontal;
  float offset = along * kReach;
  end[0] = mReticleOrigin[0] + offset;
  offset = NativeTrigonometry(mMemory, pitch, false) * kReach;
  end[1] = mReticleOrigin[1] - offset;
  along = NativeTrigonometry(mMemory, yaw, true) * horizontal;
  offset = along * kReach;
  end[2] = mReticleOrigin[2] + offset;
  const std::array<std::uint32_t, 6> arguments{frame + 0x44U, 1U, 1U, 1U, 0U, frame + 0x48U};
  for (std::uint32_t index = 0; index < arguments.size(); ++index)
    mMemory.Write32(frame + index * 4U, arguments[index]);
  for (std::uint32_t axis = 0; axis < 3U; ++axis) {
    mMemory.Write32(frame + 0x88U + axis * 4U, Bits(mReticleOrigin[axis]));
    mMemory.Write32(frame + 0x108U + axis * 4U, Bits(end[axis]));
  }
  mReticleCaller = state;
  mReticleStep = ReticleStep::LineTest;
  ++mReticleCasts;
  state.r[0] = play + kPlayStateCollision;
  state.r[1] = frame + 0x88U;
  state.r[2] = frame + 0x108U;
  state.r[3] = frame + 0x188U;
  state.r[13] = frame;
  state.r[14] = kTopScreenReticleEntry;
  Branch(state, kTopScreenReticleEntry, kLineTest, result, blocksConsumed);
  return true;
}

bool TopScreenGameplayRuntime::ReticleNextMaterial(oot3d::recomp::a32::GuestState &state,
                                                   oot3d::recomp::a32::ExecutionResult *result,
                                                   std::uint32_t *blocksConsumed) {
  // 0x005D97A8..0x005D97E8: attach the animation to both slot sets.
  const std::uint32_t play = Read32(kPlayStatePointer);
  while (mReticleMaterial < 24U) {
    const std::uint32_t index = mReticleMaterial++;
    const std::uint32_t slot =
        play + kReticleMaterials + (index / 2U) * 4U + ((index & 1U) != 0U ? 0x34U : 0U);
    const std::uint32_t material = Read32(slot);
    if (material == 0U) continue;
    mReticleCaller = state;
    mReticleStep = ReticleStep::DotMaterial;
    state.r[0] = Read32(material + 0xCU);
    state.r[1] = mReticleDot;
    state.r[14] = kTopScreenReticleEntry;
    Branch(state, kTopScreenReticleEntry, kMaterialAnimationInit, result, blocksConsumed);
    return true;
  }
  mMemory.Write8(play + kReticleDotFlag, 2U);
  mMemory.Write32(play + kReticleDotState, 2U);
  ReticleFinish(play);
  return false;
}

void TopScreenGameplayRuntime::ReticleFinish(std::uint32_t play) {
  // 0x005D97EC..0x005D9810: dot size 90, colour 0x177, pulsing alpha.
  mMemory.Write32(play + kReticleSize, 0x42F00000U);
  mMemory.Write16(play + kReticleColor, 0x177U);
  mReticlePulse = static_cast<std::uint8_t>(mReticlePulse + 2U);
  mMemory.Write8(play + kReticleAlpha, static_cast<std::uint8_t>(mReticlePulse & 0x7FU));
}

bool TopScreenGameplayRuntime::ReticleScaleBlock(oot3d::recomp::a32::GuestState &state,
                                                 oot3d::recomp::a32::ExecutionResult *result,
                                                 std::uint32_t *blocksConsumed) {
  if (!mConfig.AimingReticle || mReticleScale == 1.0F) return false;
  // FUN_0047b144 0x0047B814..0x0047B8B8 with 3.0's `x 0x0060D2BC` after
  // 0x0047B83C; the block's call to 0x003721E0 returns to a block start.
  float s0 = Float(Read32(state.r[6] + 0x12CU)) * Float(Read32(state.r[4] + 0x50U));
  state.r[7] = state.r[6] + state.r[5] * 4U;
  state.r[1] = state.r[13] + 0x90U;
  state.r[0] = Bits(s0);
  const std::uint32_t flags = SubtractFlags(state.r[0], 0x3F800000U);
  state.cpsr = (state.cpsr & 0x0FFFFFFFU) | flags;
  const bool negative = (flags & 0x80000000U) != 0U, overflow = (flags & 0x10000000U) != 0U;
  if (negative != overflow) s0 = Float(state.vfp[20]);
  float s1 = Float(Read32(kReticleScaleGlobal + 0x38U));
  s0 = s1 * s0;
  s0 = s0 * mReticleScale;
  for (const std::uint32_t offset : {0x90U, 0xA0U, 0xB0U, 0x94U, 0xA4U, 0xB4U, 0x98U, 0xA8U}) {
    s1 = Float(Read32(state.r[13] + offset));
    const float scaled = s1 * s0;
    mMemory.Write32(state.r[13] + offset, Bits(scaled));
    s1 = scaled;
  }
  s1 = Float(Read32(state.r[13] + 0xB8U));
  s0 = s1 * s0;
  mMemory.Write32(state.r[13] + 0xB8U, Bits(s0));
  state.vfp[0] = Bits(s0);
  state.vfp[1] = Bits(s1);
  const std::uint32_t model = Read32(state.r[7] + 0xB4U);
  mMemory.Write8(model + 0xACU, static_cast<std::uint8_t>(state.r[10]));
  state.r[0] = Read32(state.r[7] + 0xB4U);
  state.r[14] = kReticleScaleReturn;
  Branch(state, kTopScreenReticleScaleBlock, kReticleScaleCall, result, blocksConsumed);
  return true;
}

} // namespace Oot3dNativeGame
