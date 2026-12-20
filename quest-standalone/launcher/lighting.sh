#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
lab="$PWD"
r="$PWD/../../runtime/three_ds_recomp"
tools=/root/triaevum-android-tools/android-ndk-r29/shader-tools/linux-x86_64
python3 recover_lighting.py
cd skip-analysis.private
for file in *.frag; do
    "$tools/glslc" -O --target-env=vulkan1.1 "$file" -o "$file.spv"
done
for file in *.spv; do "$tools/spirv-val" --target-env vulkan1.1 "$file"; done
check=/root/oq-standalone-lab/check-artifacts
g++ -std=c++20 -I"$r/include" -I/root/triaevum-android-build-cine/runtime/_deps/nlohmann_json-src/single_include \
    "$lab/verify_lighting.cpp" "$r/src/fast/extension/pica_aot_shader_pack.cpp" \
    "$r/src/fast/renderer3ds/pica_nri_shader_contract.cpp" -o "$check"
"$check"
echo '6caf8832999a01882aec16844a14b5ba1dde2f87c939e1a84cc87199587defc2  proof.o3ps' | sha256sum -c -
