#!/bin/bash
set -euo pipefail
root="$PWD"
tools="$root/../../tools"
runtime="$tools/oot3d/native_game_runtime"
cpu="$tools/oot3d/native_a32_runtime"
T=/root/triaevum-android-tools
N=$T/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/bin
work=/root/oq-standalone-lab
mkdir -p "$work/libs/arm64-v8a"
cd "$work"
python3 "$root/map.py"
python3 "$root/../memory/prepare.py"
# The standalone installer uses its own translation library and file picker.
# Stage the linked dependencies directly from the matching native build.
build=/root/triaevum-android-build/runtime
for lib in "$build/_deps/sdl2-build/libSDL2.so" \
           "$build/product/libtriaevum_title_bootstrap.so" \
           "$build/_deps/openxr-build/src/loader/libopenxr_loader.so" \
           "$N/../sysroot/usr/lib/aarch64-linux-android/libc++_shared.so"; do
    "$N/llvm-strip" --strip-all "$lib" -o "libs/arm64-v8a/$(basename "$lib")"
done
"$N/aarch64-linux-android29-clang++" -std=c++20 -O3 -DNDEBUG -fPIC -fvisibility=hidden -Wall -Wextra \
    -shared -Wl,-z,defs -Wl,-z,noexecstack -Wl,-z,relro,-z,now -Wl,-soname,libtriaevum_title_aot.so \
    -DOPTIONB_MEMORY -DOPTIONB_FLOAT -DOPTIONB_INTEGER -DOPTIONB_CONTROL -DOPTIONB_PLUGIN \
    -isystem "$runtime" -isystem "$cpu" -isystem "$cpu/upstream" -isystem "$tools/triaevum_release/vendor/include" \
    "$root/../translate.cpp" "$root/plugin.cpp" "$root/../memory/bridge.S" "$root/../memory/bus.cpp" \
    "$cpu/oot3d_native_a32_vfp_ops.cpp" "$cpu/upstream/recomp/a32_vfp_binary64.cpp" \
    "$runtime/oot3d_native_a32_memory_bus_defaults.cpp" bus_runtime.cpp -llog -o libs/arm64-v8a/libtriaevum_title_aot.so
"$N/llvm-nm" -D --defined-only libs/arm64-v8a/libtriaevum_title_aot.so |grep -E 'Java_org|triaevum_title'
python3 "$root/capture_build.py"
