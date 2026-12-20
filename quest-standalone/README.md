# OcarinaQuest standalone installation · Option B feasibility study

**Latest milestone** — the [standalone launcher](launcher/README.md) imports and verifies the European game on Quest 3, translates it on the headset and runs the existing VR runtime under a separate package name. The headset reached live system services, native game helpers and rendered frames. See the launcher notes for the supported inputs, setup timings and test limits.

## Historical experiments

The [control-flow build](control/REPORT.md) accepts every block in the prepared European inventory. Desktop emulation matched startup through the first service boundary and the Quest 3 passed two synthetic runs.

The [integer build](integer/REPORT.md) reached 89.4% static block coverage, the [floating-point build](float/REPORT.md) reached 74.7% and the [memory build](memory/REPORT.md) reached 52.7%. The sections below document the earlier register-only baseline.

**Decision — keep the Windows installer. Continue the standalone route as a separate experiment.** A small Android ARM64 translator can emit correct register operations for real game blocks. It cannot yet run the game. The [isolated Quest 3 test](device/REPORT.md) passed for two fixed synthetic blocks. The game APK, PC installer, live project source and saves were left alone.

## Test and evidence

The existing [front end](../tools/oot3d/native_a32_runtime/whole_aot_program.py) already identifies instructions, excludes data and recovers block boundaries. The study used the local prepared European image matching the code hash in [the product manifest](../tools/oot3d/native_a32_runtime/whole_aot_product_manifest.json). It reproduced 12,442 functions, 162,766 blocks and 924,535 unique instruction addresses, with zero unclaimed blocks. The reference front end ran on Windows and took 140 seconds here. This is separate from the new translator. The prototype does not yet provide Android-native block discovery.

| Test | Result |
|---|---:|
| Individual instruction addresses accepted in isolation | 433,473 / 924,535 (46.9%) |
| Entire blocks accepted | 30,380 / 162,766 (18.7%) |
| Accepted blocks consisting of a branch alone | 4,061 |
| Guest instructions in the accepted blocks | 74,335 |
| Fragment bytes generated for those blocks | 949,516 |
| Complete blocks tested under emulation | 30,380 |
| Initial states per block | 16 |
| Matching final states | 486,080 / 486,080 |

The same C++ source was compiled for Windows x64 and Android ARM64 using the installed NDK r29. The Android test object's 1,296-byte text section had no relocations. That is the size of this small subset translator only. For each accepted block Unicorn ran the ARM64 translator and its output was compared byte for byte with the Windows translator's output. Unicorn then executed both the original A32 block and the emitted A64 fragment, comparing R0–R14, next PC and NZCV. Each block received all 16 initial NZCV combinations, with alternating seeded random and boundary-value inputs. The two CPU modes use the same emulator. Real game blocks were tested only in emulation.

The accepted subset includes common immediate and register integer operations, predication, selected shifts, multiply and direct branches. A fragment supplies the next guest PC to a hypothetical dispatcher. It is neither a runnable title module nor an ABI-callable function. The hardware probe uses its own wrapper for two synthetic fragments only. No guest load, store or service instruction is supported. The translation pass discards the entire block on rejection. The production contract forbids a packed-op fallback.

These figures describe static instruction sites and blocks, not the percentage of a working port. The 0.265-second host scan in [the results](results.json) excluded discovery, compilation of the translator, full integration and verification. It is not a headset installation estimate. The eight historical title-intro profiles in [the gap analysis](next_steps.json) had 16.2–23.8% of their listed block-entry samples at accepted PCs. These are not gameplay timings or performance predictions.

## Next engineering decisions

1. **Continue device validation.** Initial generation, native execution, repeated activity launch, process restart and a version-only package update passed on one Quest 3. Still test a retained mapping across a true suspend and resume, eviction, changed translator versions, other firmware and the intended distribution channel. Android [restricts execution from writable app storage](https://developer.android.com/about/versions/10/behavior-changes-10) and documents [dynamic code loading risks](https://developer.android.com/privacy-and-security/risks/dynamic-code-loading). A generated file must not be assumed loadable or trusted. If the intended release channel cannot support a native backend, reconsider a packaged interpreter for a different runtime profile and retain PC preparation as the dependable route.
2. **Measure the cost of checked memory.** 102,461 of 132,386 rejected blocks contain at least one missing core memory operation. 62,187 were classified as missing only that family. This is a prioritisation estimate. Some loads also change control flow. Prototype ordinary loads and stores first with checked [NativeA32Memory](../tools/oot3d/native_game_runtime/oot3d_native_a32_memory.h) helpers, never direct guest-to-host pointer substitution. Test aliases, width, sign extension, indexing, unaligned and page-edge operations, invalid access, watch callbacks, write generations and fault order. Compare memory deltas as well as registers and flags. Then handle stack transfers, PC loads and indirect calls.
3. **Preserve game semantics.** Use the existing floating-point helpers as the reference for VFP movement, arithmetic, rounding, NaNs and exceptions. Cover remaining integer flag semantics, services, special registers and three native host boundaries. Match the [whole-title ABI](../tools/oot3d/native_game_runtime/triaevum_title_whole_aot_abi.h), including block budgets, callback filtering, external calls, observable exits, stop PC and write observation. Test the VR camera, controls, graphics and randomizer callbacks. Never skip an unsupported operation to reach a boot screen.
4. **Replace desktop dependencies.** Investigate a compact, versioned description of block boundaries for each validated revision, generated only from permitted inputs, or a native Android front end. Compare discovery with the reference. Reuse the existing revision verifier, and validate the US conversion separately. Budget for scenery and shader generation as well. This experiment covers only the CPU translation component of setup.
5. **Set a release gate.** Require complete coverage of every selected reachable block or an explicitly designed and tested alternative, repeatable game-state comparisons and physical Quest measurements. Compare cold preparation time, peak memory, temporary storage, thermal behaviour and gameplay frame times with the existing PC-built title on the same headset. Verify that 60 fps gameplay at 120 Hz remains viable. No device timing, release size or compatibility estimate follows from these emulator tests.

## Reproduce locally

Keep this directory private. The lab reads the user's prepared European game input. Do not distribute the block index or outputs with the installer. The test scripts expect the local sibling source and test libraries on this workstation.

In a Visual Studio x64 Developer shell, in this folder, run

```powershell
python -B inventory.py
cl /nologo /LD /O2 /W4 /std:c++17 translate.cpp
```

In the project's WSL shell use the local NDK to prepare a freestanding, relocation-free emulator fixture. Check for no relocations and a single translate entry at offset zero before continuing.

```sh
set -eu
cd quest-standalone
t=/root/triaevum-android-tools/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/bin
"$t/clang++" --target=aarch64-linux-android29 -O2 -std=c++17 -Wall -Wextra -fPIC -ffreestanding -fno-jump-tables -fno-exceptions -fno-rtti -fno-stack-protector -c translate.cpp -o arm64.o
"$t/llvm-readelf" -r arm64.o
"$t/llvm-nm" -S arm64.o | head
"$t/llvm-objcopy" -O binary -j .text arm64.o translator.test
wc -c translator.test
```

Then run in the same lab folder on Windows

```powershell
python -B verify.py 16
python -B next_steps.py
```

The test scripts write [inventory statistics](inventory.json), [differential results](results.json) and [missing operation groups](next_steps.json). Inputs are never patched. The test executable code, DLL and private inventory stay out of the production tree.
