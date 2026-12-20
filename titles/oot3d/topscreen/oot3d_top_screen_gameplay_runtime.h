#pragma once

#include "oot3d_native_a32_memory.h"
#include "oot3d_top_screen_config.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace Oot3dNativeGame {

// SingleScreen 3.0 gameplay options at EUR block entries. Each policy issues
// only native OoT3D calls or register/memory changes the 3.0 payload makes;
// no payload code runs. A disabled option never leaves compiled execution.

// FUN_003c45f4 0x003C49CC `mov r0, #0x1E`, the 30-update wait before an item
// can be put away, then `b 0x003C4B00`. 3.0 (0x005F399C) loads 1 instead.
inline constexpr std::uint32_t kTopScreenQuickPutAwayDelay = 0x003C49CCU;
inline constexpr std::uint32_t kTopScreenQuickPutAwayContinue = 0x003C4B00U;
// FUN_004bba4c 0x004BBE10 `mvn r0, #0; strh r0, [r6, #0x38]; b 0x004BBCFC`,
// the end of a landing. 3.0 (0x005F48EC) first replays the landing as a roll.
inline constexpr std::uint32_t kTopScreenLandingRollSite = 0x004BBE10U;
inline constexpr std::uint32_t kTopScreenLandingRollContinue = 0x004BBCFCU;
// BgYdanSp_FloorWebIdle 0x0019AB08 `ldr r0, [r8, #0xAC]; ldr r1, [r0, #0x284];
// cmp r1, #0x6B; cmpne r1, #0x95; bne 0x0019AD1C`: the Deku Tree floor web
// gives way only under a landing action. With the landing roll, SingleScreen
// 3.1 (0x0019AB18 -> 0x005F4DA0) also lets the roll's action break it.
inline constexpr std::uint32_t kTopScreenLandingRollWebSite = 0x0019AB08U;
inline constexpr std::uint32_t kTopScreenLandingRollWebBreak = 0x0019AB1CU;

// Roll Dash: while A stays held after a roll, Link keeps running faster than
// his run until A is released or the game refuses the move. The design
// follows SingleScreen's Roll Dash; the implementation is this runtime's own
// and Link keeps his own animations.
// Player_Update's entry, where the dash is decided once per player update.
inline constexpr std::uint32_t kTopScreenRollDashUpdate = 0x001E1B54U;
// Navi's follow action (FUN_00129474: r5 the fairy, r4 fairy + 0x900, r7 the
// player + 0x1000). On her way back to the hat a reach timer (+0x9AE, 45
// frames) runs; when it expires the game gives up, leaving her out (state 0,
// player +0x1714 |= 0x100000). She cannot catch a dashing Link, so during a
// dash the expiry continues at the "in the hat" block instead.
inline constexpr std::uint32_t kTopScreenRollDashNaviBlock = 0x0012966CU;
inline constexpr std::uint32_t kTopScreenRollDashNaviInHat = 0x00129680U;
// The run action's two blocks that load the run's target speed from
// [r6, #0x21C]: 0x00251B40 compares the turn against it, 0x00251D34 makes it
// Link's speed.
inline constexpr std::uint32_t kTopScreenRollDashTurnBlock = 0x00251B40U;
inline constexpr std::uint32_t kTopScreenRollDashMoveBlock = 0x00251D34U;
// FUN_002be660's block `mov r1, r9; mov r0, r4; bl 0x002DD8B0`: the run and
// roll animation step, its rate in s0.
inline constexpr std::uint32_t kTopScreenRollDashAnimationBlock = 0x002BE8B0U;

// Aiming Reticle. 3.0 runs 0x005D8BA8's tail at FUN_0047b144's entry (the
// hookshot reticle draw): bow and slingshot first-person aim cast a 6000-unit
// line and drive the native hookshot dot; the dot scale is applied in the
// block 0x0047B814 (3.0 0x0047B83C -> 0x005F3FA4).
inline constexpr std::uint32_t kTopScreenReticleEntry = 0x0047B144U;
inline constexpr std::uint32_t kTopScreenReticleScaleBlock = 0x0047B814U;

class TopScreenGameplayRuntime final {
public:
  explicit TopScreenGameplayRuntime(NativeA32Memory &memory) : mMemory(memory) {}

  void SetConfig(const TopScreenUiConfig &config) noexcept { mConfig = config; }
  // Block entries owned by this runtime (developer and product hook lists).
  static std::span<const std::uint32_t> HookPcs() noexcept;
  // Whether compiled execution must leave at `pc` for an enabled option or a
  // native call in flight.
  [[nodiscard]] bool ShouldObserve(std::uint32_t pc) const noexcept;
  bool Execute(std::uint32_t pc, oot3d::recomp::a32::GuestState &state,
               oot3d::recomp::a32::ExecutionResult *result,
               std::uint32_t *blocksConsumed);
  void Reset() noexcept;

  std::uint64_t QuickPutAways() const noexcept { return mQuickPutAways; }
  std::uint64_t LandingRolls() const noexcept { return mLandingRolls; }
  std::uint64_t LandingRollReturns() const noexcept { return mLandingRollReturns; }
  std::uint64_t LandingRollWebBreaks() const noexcept { return mLandingRollWebBreaks; }
  // The dash's native query is in flight: the next Player_Update entry is
  // its return and carries the query's registers, not the title's call.
  [[nodiscard]] bool RollDashQueryInFlight() const noexcept { return mDashQueryInFlight; }
  [[nodiscard]] bool RollDashActive() const noexcept { return mDashing; }
  std::uint64_t RollDashQueries() const noexcept { return mDashQueries; }
  std::uint64_t RollDashUpdates() const noexcept { return mDashUpdates; }
  std::uint64_t RollDashSpeedChanges() const noexcept { return mDashSpeedChanges; }
  std::uint64_t RollDashNaviHides() const noexcept { return mDashNaviHides; }
  std::uint64_t ReticleCasts() const noexcept { return mReticleCasts; }
  std::uint64_t ReticleHits() const noexcept { return mReticleHits; }

private:
  bool LandingRoll(oot3d::recomp::a32::GuestState &state,
                   oot3d::recomp::a32::ExecutionResult *result,
                   std::uint32_t *blocksConsumed);
  bool LandingRollWeb(oot3d::recomp::a32::GuestState &state,
                      oot3d::recomp::a32::ExecutionResult *result,
                      std::uint32_t *blocksConsumed);
  bool RollDashUpdate(oot3d::recomp::a32::GuestState &state,
                      oot3d::recomp::a32::ExecutionResult *result,
                      std::uint32_t *blocksConsumed);
  // Whether the dash may be asked for at all: gameplay running, Link alive,
  // A held.
  bool RollDashRequested(std::uint32_t play) const;
  // Decides this update's dash and its speed factors. `allowed`: the dash
  // was requested and the game's query did not refuse it.
  void RollDashDecide(std::uint32_t play, bool allowed);
  bool RollDashBlock(std::uint32_t pc, oot3d::recomp::a32::GuestState &state,
                     oot3d::recomp::a32::ExecutionResult *result,
                     std::uint32_t *blocksConsumed);
  void RollDashTrace(std::uint32_t play) const;
  bool ReticleEntry(oot3d::recomp::a32::GuestState &state,
                    oot3d::recomp::a32::ExecutionResult *result,
                    std::uint32_t *blocksConsumed);
  // Issues the next MaterialAnimation_Init of the dot, or finishes.
  bool ReticleNextMaterial(oot3d::recomp::a32::GuestState &state,
                           oot3d::recomp::a32::ExecutionResult *result,
                           std::uint32_t *blocksConsumed);
  void ReticleFinish(std::uint32_t play);
  bool ReticleScaleBlock(oot3d::recomp::a32::GuestState &state,
                         oot3d::recomp::a32::ExecutionResult *result,
                         std::uint32_t *blocksConsumed);
  std::uint32_t Read32(std::uint32_t address) const;

  NativeA32Memory &mMemory;
  TopScreenUiConfig mConfig{};
  // The landing roll's native call returns to its site with this state.
  bool mLandingPending = false;
  oot3d::recomp::a32::GuestState mLandingCaller{};
  // Roll Dash. The game's query returns to Player_Update's entry with the
  // title's registers kept here.
  bool mDashQueryInFlight = false;
  oot3d::recomp::a32::GuestState mDashCaller{};
  // Set by a roll, kept while the dash stays allowed.
  bool mDashing = false;
  std::uint8_t mDashAirUpdates = 0;
  bool mDashTuningRaised = false;
  // Factors on the run's target speed and on the animation rate.
  float mDashRunFactor = 1.0F;
  float mDashAnimationFactor = 1.0F;
  // Aiming Reticle: 3.0 0x0060FCB0 (call counter), 0x0060D2C8 (last counter
  // that reached the aim), 0x0060FCBC (held arrow), 0x0060FCC0 (stable frames),
  // 0x0060FCC2 (last yaw), 0x0060FCC4 (pulse) and 0x0060D2BC (dot scale).
  enum class ReticleStep : std::uint8_t { None, LineTest, DotAnimation, DotMaterial };
  ReticleStep mReticleStep = ReticleStep::None;
  oot3d::recomp::a32::GuestState mReticleCaller{};
  std::uint8_t mReticleCalls = 0;
  std::uint8_t mReticleLastCall = 0;
  std::uint32_t mReticleArrow = 0;
  std::uint8_t mReticleStableFrames = 0;
  std::uint16_t mReticleYaw = 0;
  std::uint8_t mReticlePulse = 0;
  float mReticleScale = 1.0F;
  std::array<float, 3> mReticleOrigin{};
  std::uint32_t mReticleDot = 0;
  std::uint32_t mReticleMaterial = 0; // next of 24 attachment slots
  std::uint64_t mReticleCasts = 0;
  std::uint64_t mReticleHits = 0;
  std::uint64_t mQuickPutAways = 0;
  std::uint64_t mLandingRolls = 0;
  std::uint64_t mLandingRollReturns = 0;
  std::uint64_t mLandingRollWebBreaks = 0;
  std::uint64_t mDashQueries = 0;
  std::uint64_t mDashUpdates = 0;
  std::uint64_t mDashSpeedChanges = 0;
  std::uint64_t mDashNaviHides = 0;
};

} // namespace Oot3dNativeGame
