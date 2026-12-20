# Option B · Control flow and returns

**All 162,766 blocks of the prepared European input translate.** The desktop startup test matches the original code up to the first guest service call. The physical Quest 3 passed both synthetic runs. A complete game boot and PC-free installation remain untested.

## Evidence

| Check | Result |
|---|---|
| [Translation coverage](coverage.json) | 924,535 unique instruction sites. Windows x64 and the emulated Android ARM64 translator emitted identical bytes for all 162,766 blocks. The previous 145,441 accepted blocks retained byte-identical output. |
| [Reference graph](frontend.json) | All 265,517 statically specified destinations resolved to entries, including 4,672 switch cases. The [raw branch audit](routes.json) also found ten complementary branch pairs whose second fallthrough would otherwise appear to enter data. The front end excludes these paths. Runtime targets still require checks. |
| [Desktop tests](tests.json) | 4,336 differential cases including all 98 newly observed branch encodings, 1,664 system and service cases, 17 rejected forms and two precise fault cases. |
| [Startup](startup.json) | The original A32 code and the translated path reached SVC 0x21 at 0x41A4CC. The translated path dispatched 110,863 blocks across 21 distinct entries. All 55 bank words and 2,318,336 writable bytes matched. The large count includes the startup clearing loop. |
| [First Quest run](quest.txt) and [fresh process](restart.txt) | Each passed 24,583 checks and executed 43,013 blocks, including an 8,192-block loop. Process IDs 16700 and 16762. SDK 34, 4 KiB pages. |
| [Runtime adapter test](runtime_test.cpp) | Passed on Windows and compiled to an ARM64 object with NDK r29. Host functions were test doubles. This adapter was separate from the device probe. |
| [Before](before.txt) and [after](after.txt) | All six SHA-256 values match. The installed game APK, two local game APKs, installer, verifier and installer ZIP were unchanged. The temporary test package was removed and absence verified. |

## Implementation

The isolated OPTIONB_CONTROL build adds 17,325 complete blocks. Of the 17,457 newly accepted sites, 10,240 load multiple registers including PC, 888 load PC directly, 3,872 use BX and 1,845 use BLX. The remaining 610 cover 326 service exits, 221 guest thread pointer reads, 61 barriers, two status operations and two optional prefetch hints.

[Lowering](lower.h) captures a branch target before replacing LR, including BLX LR. [Memory transfers](../memory/lower.h) use the existing checked bus. A failed multiple load preserves all prior registers and SP. A fault at zero still reports an explicit fault. The [dispatcher](dispatch.h) accepts only exact matches in a validated sorted array and passes a slot index to the caller. It rejects unknown, Thumb and misaligned addresses and supports bounded execution. It never treats a guest value as a native function pointer.

The [runtime adapter](runtime.h) uses the existing block callback filter, skip-first handling, stop PC, resumable exit and observable state snapshot. It keeps guest VFP, thread, flags and exclusive reservation state across boundaries. It recognises the three host helper entries and hands them to an explicitly supplied callback. Service instructions yield their ID and resume PC without invoking a host syscall. The adapter reports the original SVC instruction address to the title runtime.

[Startup](startup.py) uses an isolated, synthetic flat memory layout with a test stack and nonzero padding, the verified private European input, a desktop block list and two Unicorn CPU modes. The [Quest probe](probe.cpp) uses 13 fixed synthetic fragments only. All 396 bytes are compared against independently assembled [expected output](oracle.S) before execution. The temporary package org.ocarinaquest.lab.flow requested no permissions. Its SHA-256 was 4ac95e79f0b9cccc021af9aa278faa3d88406075d7e41fe442c63f97a6010d40.

## Remaining standalone work

1. Connect the existing [guest service host](../../tools/oot3d/native_game_runtime/oot3d_native_a32_ctr_host.cpp) in an isolated runtime. Start with CreateAddressArbiter at 0x21. Verify service state and resumption against the existing runtime. Exercise the real external helpers, write observers, VR callbacks, scheduling and exception paths.
2. Replace the desktop block discovery dependency, validate supported input revisions and build a bounded on-device preparation and cache pipeline. The 21,899,440 emitted fragment bytes exclude wrappers, dispatch metadata, runtime memory and assets.
3. Verify a full clean setup, title boot, play, suspend, resume, update and frame times on Quest before considering integration. No timing or installer readiness claim follows from static coverage.

## Reproduction

Run in this directory with the previous private inventory and lab DLLs available. On Windows run build.cmd and runtime_test.cmd. In the existing WSL environment run bash fixtures.sh, bash assemble.sh and bash runtime_test.sh. Back on Windows run each of scan_control.py, check.py, compare.py, routes.py, audit_frontend.py and startup.py with python -B and assertions enabled. The reference graph rebuild takes several minutes. All private inputs stay local.

The optional WSL build.sh produces a separate probe with a disposable signing key. Confirm the test namespace is empty before installation and verify its hash before removal. No game deployment is part of this study.
