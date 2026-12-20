#!/bin/bash
# Cross-compile the adapter test independently of the device probe.
set -euo pipefail
T=/root/triaevum-android-tools
N=$T/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/bin
ROOT="$PWD"
tools="$ROOT/../../tools"
runtime="$tools/oot3d/native_game_runtime"
"$N/aarch64-linux-android29-clang++" -std=c++20 -O2 -Wall -Wextra -Werror -DOPTIONB_MEMORY -DOPTIONB_FLOAT -DOPTIONB_INTEGER -DOPTIONB_CONTROL \
    -I. -isystem "$runtime" -isystem "$tools/oot3d/native_a32_runtime" -isystem "$tools/oot3d/native_a32_runtime/upstream" -isystem "$tools/triaevum_release/vendor/include" \
    -c runtime_test.cpp -o runtime_test_android.o
"$N/llvm-readelf" -h runtime_test_android.o | grep AArch64
