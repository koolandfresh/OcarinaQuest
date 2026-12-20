#!/bin/bash
set -euo pipefail
N=/root/triaevum-android-tools/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/bin
"$N/clang" --target=armv7a-linux-androideabi29 -march=armv7-a -marm -c examples.s -o examples.o
"$N/clang" --target=aarch64-linux-android29 -c oracle.S -o oracle.o
for f in examples oracle; do
    "$N/llvm-readelf" -r "$f.o" | grep 'no relocations'
    "$N/llvm-objcopy" -O binary -j .text "$f.o" "$f.bin"
done
