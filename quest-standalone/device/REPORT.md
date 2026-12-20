# Option B · Quest 3 compatibility test

**Passed for two synthetic programs on the tested Quest 3, Android API 34.** A standalone APK generated ARM64 code locally, checked the bytes against an independent assembly reference and ran the verified fragments in its own process. This clears one technical uncertainty for a future PC-free installer. The test APK itself was deployed via ADB. A complete on-headset install and game launch remain unproven.

## Physical device results

| Run | Version | PID | Cache | Matched states | Emit and check | Execution and comparison | Process peak |
|---|---:|---:|---|---:|---:|---:|---:|
| [Fresh install](cold.txt) | 1 | 7571 | New | 32,768 | 1.042 µs | 1.171 ms | 57,844 KiB |
| [Force-stop and restart](warm.txt) | 1 | 7655 | Matched | 32,768 | 1.146 µs | 1.253 ms | 57,868 KiB |
| [Update in place](update.txt) | 2 | 7791 | Matched | 32,768 | 0.885 µs | 1.193 ms | 57,844 KiB |
| [Activity launch](activity.txt) | 2 | 7873 | Matched | 32,768 | 1.041 µs | 1.173 ms | 66,400 KiB |
| [Repeat activity launch](activity.txt) | 2 | 7873 | Matched | 32,768 | 1.406 µs | 1.187 ms | 70,700 KiB |

All five runs used the same deterministic inputs, giving **32,768 distinct cases and 163,840 total comparisons**. Each run also correctly rejected an unsupported load, an undersized output buffer and a multiply requiring flag updates. The last two runs used a no-display activity outside Android instrumentation. Both used the same process. The activity finished between launches, so a retained mapping across headset sleep remains untested.

The [input](examples.s) covers arithmetic with carry and overflow, rotation, multiply-accumulate, conditional execution, immediate construction, forward and backward branches and the link register. Each block ran against 16,384 initial states covering all 16 NZCV combinations and boundary values. The [probe](probe.cpp) compared all 16 registers including the next PC, plus NZCV, with separate C++ calculations. It checked all 144 bytes including the two test returns against the [assembled reference](oracle.S) before use. It used a single private 4,096-byte page, writable during preparation and read-execute during testing, then released it.

Version 2 changed the package version only. The private 576-byte cache included padding. Each run regenerated both fragments and checked the cache byte for byte before accepting it. This tests persistence, not faster startup or compatibility after a translator change. Timings cover two tiny examples. Process peak includes Android overhead. Neither measure predicts whole-game preparation time, memory, frame rate or store eligibility.

## Isolation and cleanup

The [manifest](AndroidManifest.xml) requests no permissions. The probe had its own package, org.ocarinaquest.lab.optionb, and a disposable test key. No game image, save, production key, shader cache or installer files were packaged. The lab package was absent before testing. Its installed APK hash was checked before update and removal. Uninstall succeeded and the package was confirmed absent. All six SHA-256 entries match in the [before](before.txt) and [after](after.txt) records, covering the installed game, two local game APKs and three Windows installer artifacts.

## Separate desktop regression check

The multiply decoder had checked the accumulation bit instead of the flag-update bit. The [experimental translator](../translate.cpp) now accepts MLA with flags unchanged and rejects MULS. After rebuilding both lab targets, the [full emulator comparison](../results.json) passed 486,080 cases across 30,380 complete blocks out of 162,766 (18.7%). This measures static block coverage. The headset exercised only the two synthetic programs.

**Next experiment** — implement bounds-checked guest loads and stores in the isolated lab and compare memory, registers and fault behaviour with the reference. [Analysis](../next_steps.json) identifies 102,461 rejected blocks involving memory, of which 62,187 have only that missing family. Floating point, control flow, runtime hooks, on-device block discovery, asset preparation and end-to-end testing remain separate work.

## Reproduction

Run bash build.sh from this directory in the local WSL environment. The [build script](build.sh) creates two test APKs with the same temporary key in a single invocation and removes that key. Confirm the test package is absent before using a fresh pair. Target only the intended test headset. Run Android instrumentation with org.ocarinaquest.lab.optionb/.Check on first install, after stopping the lab process and after updating to version 2. Start org.ocarinaquest.lab.optionb/.Probe twice and inspect the OQOptionBTest log tag. Verify the test package identity before removal. Do not distribute either lab build.
