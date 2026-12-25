#!/bin/bash
set -euo pipefail
root="$PWD"
variant=${1:-preview}
case "$variant" in
    preview) task=assembleDevDebug; apkName=debug/app-dev-debug.apk; output=OcarinaQuest-Standalone.apk ;;
    device|seeded) task=assembleDevRelease; apkName=release/app-dev-release-unsigned.apk; output="OcarinaQuest-$variant-unsigned.apk" ;;
    *) echo "Use preview, device or seeded" >&2; exit 2 ;;
esac
T=/root/triaevum-android-tools
export ANDROID_HOME=$T/sdk ANDROID_NDK_HOME=$T/android-ndk-r29 JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64
unset ANDROID_SDK_ROOT
cd /root/oq-standalone-lab
Z=/root/triaevum-android-build/dep-cache/zstd-src
if [[ ! -f "$Z/LICENSE" ]]; then Z=/root/triaevum-android-build/runtime/_deps/zstd-src; fi
ZLIB=/root/triaevum-android-build/runtime/_deps/zstd-build/lib/libzstd.a
"$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android29-clang++" \
    -std=c++20 -O2 -shared -fPIC -fvisibility=hidden \
    -Wl,-z,defs,-z,relro,-z,now,--gc-sections,--exclude-libs,ALL,-s,-soname,liboqseed.so \
    -I"$Z/lib" "$root/seed_decoder.cpp" "$ZLIB" -o libs/arm64-v8a/liboqseed.so
cp "$Z/LICENSE" Zstandard-LICENSE.txt
# The same packer for this computer: the files are packed and checked here, and restored on the headset.
cc -O3 -DNDEBUG -DZSTD_DISABLE_ASM -fPIC -shared -I"$Z/lib" "$Z"/lib/common/*.c "$Z"/lib/decompress/*.c -o libseed-zstd.so
c++ -std=c++20 -O3 -DNDEBUG -fPIC -shared -I"$Z/lib" "$root/../../tools/ocarinaquest_installer/pack_streams.cpp" \
    ./libseed-zstd.so -Wl,-rpath,'$ORIGIN' -o seed-codec.so
if [[ "$variant" != device ]]; then python3 -B "$root/shader.py"; fi
grep -aFq 'OQ_SHADER_CAPTURE' libs/arm64-v8a/libTriAevum.so || { echo 'Rebuild the standalone capture library first'; exit 1; }
python3 "$root/make_stone.py"
python3 "$root/stage.py" "$variant"
port=$(cat android-project.path)
stage="$PWD/libs"
flags=()
if [[ "${OQ_ONLINE:-0}" != 1 ]]; then flags+=(--offline); fi
if [[ "$variant" != preview ]]; then
    stage="$(dirname "$(dirname "$port")")/libs"
    "$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip" --strip-all \
        "$stage/arm64-v8a/libtriaevum_title_aot.so"
    python3 -B "$root/../../tools/android/android_elf_checks.py" "$PWD/libs/arm64-v8a"
    # The compiler's programs. Android only starts programs from an app's library folder.
    if [[ -n "${OQ_TITLE_KIT:-}" ]]; then cp "$OQ_TITLE_KIT"/libs/arm64-v8a/lib{zig,python3.14,capstone,pyexec}.so "$stage/arm64-v8a/"; fi
    flags+=(-PtriaevumUnsignedReleaseCandidate=true)
fi
"$T/gradle-8.13/bin/gradle" -p "$port" :app:clean ":app:$task" "${flags[@]}" --no-daemon --max-workers=4 -q \
    -PtriaevumSdlSource=/root/triaevum-android-build/runtime/_deps/sdl2-src -PtriaevumNativeStage="$stage"
apk="$port/app/build/outputs/apk/dev/$apkName"
if [[ "$variant" == preview ]]; then
    "$T/sdk/build-tools/35.0.0/apksigner" verify "$apk"
else
    badging=$("$T/sdk/build-tools/35.0.0/aapt2" dump badging "$apk")
    grep -q "^package: name='org.ocarinaquest.release'" <<<"$badging"
    if grep -q 'application-debuggable' <<<"$badging"; then exit 1; fi
fi
"$T/sdk/build-tools/35.0.0/aapt2" dump badging "$apk" | grep -E '^package:|^launchable-activity:'
python3 - "$apk" "$variant" <<'PY'
import sys
from pathlib import Path, PurePosixPath
from zipfile import ZipFile

if Path(sys.argv[1]).stat().st_size >= 300_000_000:
    raise SystemExit('Quest APK must stay below 300 MB')
with ZipFile(sys.argv[1]) as apk:
    bundled = {n for n in apk.namelist() if n.endswith('.seed') or '/shaders/' in n}
    if sys.argv[2] == 'device':
        if bundled or b'--pica-aot-shader-pack' in apk.read('assets/setup/TriAevum.android.vr.launch.json'):
            raise SystemExit('Unexpected shader inputs in device build')
    elif not {'assets/renderer.seed','assets/quest.seed','assets/setup/data/shaders/pipelines-quest.json'} <= bundled:
        raise SystemExit('Missing shader inputs')
    if sys.argv[2] != 'device':
        renderer = Path('libs/arm64-v8a/libTriAevum.so').read_bytes()
        if b'OQ_SHADER_CAPTURE' not in renderer or b'Standalone eye skip' not in renderer:
            raise SystemExit('Missing standalone shader capture or lighting support')
    if sys.argv[2] == 'seeded':
        if not {'assets/library.seed', 'assets/title.kit', 'lib/arm64-v8a/libzig.so', 'lib/arm64-v8a/libpython3.14.so',
                'lib/arm64-v8a/libcapstone.so', 'lib/arm64-v8a/libpyexec.so'} <= set(apk.namelist()):
            raise SystemExit('Missing the compiler')
        if 'assets/vr-scenes.txt' not in apk.namelist() or not any(
                n.endswith('.twn.recipe') for n in apk.namelist()):
            raise SystemExit('Missing VR scene data')
    for name in ('LICENSE.txt', 'NOTICE', 'THIRD_PARTY_NOTICES.md', 'LICENSE_SCOPE.md', 'SOURCE_OFFER.md',
                 'LICENSES/SDL2-zlib.txt', 'LICENSES/OpenXR-SDK-Apache-2.0.txt',
                 'LICENSES/FiraSans-OFL.txt', 'Zstandard-LICENSE.txt'):
        if not apk.getinfo('assets/' + name).file_size:
            raise SystemExit('Empty notice: ' + name)
    for name in apk.namelist():
        if name.startswith('res/drawable') and PurePosixPath(name).name.startswith('button_'):
            raise SystemExit('Unexpected touch graphic: ' + name)
        if name.endswith('.dex') and b'org/triaevum/android/controls/' in apk.read(name):
            raise SystemExit('Unexpected phone controls in ' + name)
PY
cp "$apk" "$root/$output"
sha256sum "$root/$output"
