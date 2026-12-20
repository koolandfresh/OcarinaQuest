#!/bin/bash
set -euo pipefail
N=/root/triaevum-android-tools/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/bin
"$N/clang" --target=aarch64-linux-android29 -DLAB_EMULATE -c ../memory/bridge.S -o bridge.o
"$N/clang++" --target=aarch64-linux-android29 -O2 -std=c++20 -DOPTIONB_MEMORY -DOPTIONB_FLOAT -DOPTIONB_INTEGER -DOPTIONB_CONTROL -Wall -Wextra -fPIC -ffreestanding -fno-jump-tables -fno-exceptions -fno-rtti -fno-stack-protector -c ../translate.cpp -o arm64.o
"$N/ld.lld" -z max-page-size=4096 -Ttext=0x10000 --entry=translate arm64.o -o linked.o
"$N/llvm-nm" linked.o | grep '^0000000000010000 T translate$'
for f in bridge linked; do
    "$N/llvm-readelf" -r "$f.o" | grep 'no relocations'
    "$N/llvm-nm" -S "$f.o"
    "$N/llvm-objcopy" -O binary -j .text -j .rodata "$f.o" "$f.bin"
done
test "$(stat -c%s linked.bin)" -lt 65532
