#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
mkdir -p "${1:?Supply a private output directory}"
cd "$1"
python3 "$root/quest-standalone/launcher/map.py"
tools=$root/tools
runtime=$tools/oot3d/native_game_runtime
cpu=$tools/oot3d/native_a32_runtime
python3 "$root/quest-standalone/memory/prepare.py"
CXX=x86_64-w64-mingw32-clang++
"$CXX" -std=c++20 -ffunction-sections -Wl,--gc-sections -O3 -DNDEBUG -DOPTIONB_PLUGIN -D_WIN32_WINNT=0x0A00 \
    -shared -s -isystem "$runtime" -isystem "$cpu" -isystem "$cpu/upstream" \
    -isystem "$tools/triaevum_release/vendor/include" "$tools/ocarinaquest_installer/desktop.cpp" \
    "$cpu"/upstream/recomp/a32_{core*,vfp*}.cpp "$runtime/oot3d_native_a32_memory_bus_defaults.cpp" \
    bus_runtime.cpp -lbcrypt -o ocarinaquest_cpu.dll
