# Option B · Floating-point milestone

**The isolated build accepts 121,602 of 162,766 complete blocks (74.7%).** All 213,806 floating-point instruction sites identified in the local European inventory were accepted. The Quest ran five synthetic programs. No game code or assets were loaded on the headset for this test.

| Static coverage | Memory build | Floating-point build |
|---|---:|---:|
| Accepted instruction sites | 663,498 (71.8%) | 877,304 (94.9%) |
| Complete blocks | 85,817 (52.7%) | 121,602 (74.7%) |
| Additional complete blocks | | 35,785 |

[Inventory comparison](coverage.json) covers all 162,766 blocks. The Windows and emulated Android ARM64 translators produced identical bytes or both rejected the block. All previously accepted blocks retained the same output. These counts describe what the translator accepts. They do not estimate installation time, performance, or the proportion of the game that is playable.

## Implementation

The standalone lab opts into both OPTIONB_MEMORY and OPTIONB_FLOAT. [Translation](lower.h) emits ARM64 register moves directly and calls the existing typed bridge for arithmetic and memory. The [register layout](abi.h) keeps D0–D15 paired with S0–S31 and stores FPSCR separately from the guest condition flags. [Operations](ops.h) use the title's binary32 software helpers and approved binary64 operations. They cover arithmetic, non-fused multiply-accumulate variants, comparisons, conversions, status register transfers and checked transfers through the memory bus. Unsupported trap and vector modes stop at the affected arithmetic instruction. The caller initializes the exit field for each new invocation.

The lab prioritises compatibility. It does not yet use the production fast paths for common normal values. The helper bridge saves and restores registers, and the double-precision path copies the floating-point bank. Real frame-time costs remain unmeasured.

## Test evidence

* [Desktop execution](differential.json) passed 20,036 distinct operand encodings drawn from the inventory with conditions normalised to always execute. Synthetic register and memory values were used. The [test](check.py) also passed 2,432 targeted scalar cases, 240 predicate cases, eight unsupported mode stops, five memory faults and 15 invalid encodings. It checks the title's fault ordering for stack and list transfers. The [reference](reference.cpp) uses a zero source for the single-precision compare-with-zero operation absent from the scalar snapshot.
* [Independent comparison](independent.json) checked 12,288 synthetic sequences against both the pinned game runtime and Unicorn's ARM32 engine. The lab matched the game runtime in all cases. Unicorn differed in 317 cases, including 313 with flush-to-zero enabled. Examples include signed zero and comparison flags for subnormal values. In the other four cases Unicorn additionally set the underflow flag at a rounding boundary. The game runtime was the compatibility target. Original-console behaviour remains unverified.
* Quest 3, Android API 34, passed [first launch](quest.txt) and [process restart](restart.txt). Each run repeated the same 32,770 cases, including 256 operand pairs under 16 combinations of rounding, flush-to-zero and default-NaN settings, seeded values, and two expected stops. The [probe](probe.cpp) checks all 580 emitted bytes against [independent assembly](oracle.S) before executing the five fixed [examples](examples.s). The arithmetic reference shares the production software primitives. This is a hardware integration check, not an independent mathematics oracle.
* The temporary APK requested no permissions. It was installed under org.ocarinaquest.lab.fp, verified by SHA-256 and removed after testing. Package absence was confirmed. [Before](before.txt) and [after](after.txt) hashes match across the installed game, both local game APKs and all three PC installer artifacts.

## Remaining work

The [gap analysis](gaps.json) leaves 41,164 rejected blocks. The largest single group is 23,839 blocks requiring only missing integer operations. Next, implement those operations and check carry, overflow and shifts. Control-flow exits, register-list returns, PC loads, services, system instructions, runtime hooks, on-headset preparation, save isolation and whole-game testing still need work. Keep PC preparation available until the standalone route passes end-to-end verification.

## Reproduction

Use the local private inventory and previous lab builds. In this directory run build.cmd on Windows and bash fixtures.sh and bash assemble.sh in WSL. On Windows run the following commands with assertions enabled.

```powershell
python -B scan.py
python -B gaps.py
python -B compare.py
python -B check.py
python -B independent.py
```

The optional WSL build.sh produces only float-test.apk with a disposable test key. Check the package is absent before installing, use org.ocarinaquest.lab.fp/.Check for instrumentation, and verify its installed hash before removing it. The production APK and Windows installer do not use this lab.
