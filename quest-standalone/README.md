# OcarinaQuest standalone installer

The [Quest launcher](launcher/README.md) imports the supported European game, prepares it locally and starts the VR runtime on the headset. See the [build guide](../BUILDING.md) for prerequisites and build targets.

The device, memory, integer, float and control directories contain focused tests for the ARM64 translator. Keep game data, generated inventories and test binaries outside the source tree.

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
