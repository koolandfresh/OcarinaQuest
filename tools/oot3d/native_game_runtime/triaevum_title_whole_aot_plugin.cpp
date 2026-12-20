// Declared before the ABI headers so their prototypes share this linkage.
#if defined(_WIN32)
#define TRIAEVUM_TITLE_AOT_EXPORT __declspec(dllexport)
#else
#define TRIAEVUM_TITLE_AOT_EXPORT __attribute__((visibility("default")))
#endif

#include "triaevum_title_aot_abi.h"
#include "triaevum_title_whole_aot_abi.h"

#include "oot3d_native_a32_memory.h"
#include "oot3d_whole_aot_generated.h"

namespace Oot3dNativeGame {

namespace {

bool PluginExecutionActive() noexcept {
  return Oot3dWholeAotExecutionActive();
}

void PluginObservableExit(
    uint32_t pc, const oot3d::recomp::a32::GuestState *state) {
  if (state == nullptr) {
    Oot3dWholeAotExitAt(pc);
  }
  Oot3dWholeAotExitAt(pc, *state);
}

} // namespace

#if defined(TRIAEVUM_TITLE_PGO_GENERATE)
// A profile-generating build (TRIAEVUM_ANDROID_TITLE_PGO=generate): the counts so far written to `path`.
// The runtime calls it now and then - a headset never lets the app exit, so the exit-time write never
// comes. Returns 0 when written.
extern "C" int __llvm_profile_write_file(void);
extern "C" void __llvm_profile_set_filename(const char *);
extern "C" TRIAEVUM_TITLE_AOT_EXPORT int triaevum_title_write_profile(const char *path) noexcept {
  if (path != nullptr) __llvm_profile_set_filename(path);
  return __llvm_profile_write_file();
}
#endif

extern "C" TRIAEVUM_TITLE_AOT_EXPORT const Oot3dDirectAotProgramV1 *
triaevum_title_aot_query(uint32_t) noexcept {
  return nullptr;
}

extern "C" TRIAEVUM_TITLE_AOT_EXPORT const Oot3dWholeAotProgramV2 *
triaevum_title_whole_aot_query(uint32_t requestedAbi) noexcept {
  if (requestedAbi != kOot3dWholeAotPluginAbiV2) {
    return nullptr;
  }
  static const Oot3dWholeAotProgramV2 program = [] {
    const auto entries = Oot3dWholeAotEntryPoints();
    return Oot3dWholeAotProgramV2{
        kOot3dWholeAotPluginAbiV2, sizeof(Oot3dWholeAotProgramV2),
        entries.data(), entries.size(), ExecuteOot3dWholeAotFunction,
        PluginExecutionActive, PluginObservableExit,
        NativeA32Memory::WriteObservationAbiVersion(),
        kOot3dWholeAotCapabilityExitRequest};
  }();
  return &program;
}

} // namespace Oot3dNativeGame
