#!/bin/bash
# Run in integer/. Only the test APK is signed with the temporary key.
set -euo pipefail
T=/root/triaevum-android-tools
N=$T/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/bin
B=$T/sdk/build-tools/35.0.0
ANDROID=$T/sdk/platforms/android-35/android.jar
export JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64
export PATH="$JAVA_HOME/bin:$PATH"
ROOT="$PWD"
tools="$ROOT/../../tools"
runtime="$tools/oot3d/native_game_runtime"
work=$(mktemp -d /tmp/oq-alu.XXXXXXXX)
cd "$work"
mkdir -p classes lib/arm64-v8a
python3 "$ROOT/../memory/prepare.py"
"$N/clang" --target=armv7a-linux-androideabi29 -march=armv7-a -marm -c "$ROOT/examples.s" -o examples.o
"$N/llvm-objcopy" -O binary -j .text examples.o examples.bin
python3 - <<'PY'
import struct,pathlib
v=struct.unpack('<22I',pathlib.Path('examples.bin').read_bytes())
pathlib.Path('examples.h').write_text('static constexpr uint32_t sample[22]={'+','.join(hex(x)+'u' for x in v)+'};\n')
PY
# Compile the pinned upstream source separately with its existing unused declarations.
"$N/aarch64-linux-android29-clang++" -std=c++20 -O2 -fPIC -fvisibility=hidden -c \
    "$tools/oot3d/native_a32_runtime/upstream/recomp/a32_vfp_binary64.cpp" -o binary64.o
"$N/aarch64-linux-android29-clang++" -std=c++20 -O2 -fPIC -fvisibility=hidden -Wall -Wextra -Werror \
    -static-libstdc++ -shared -Wl,-z,defs -Wl,-z,noexecstack -Wl,-z,relro,-z,now -DOPTIONB_MEMORY -DOPTIONB_FLOAT -DOPTIONB_INTEGER \
    -I. -I"$runtime" -I"$tools/oot3d/native_a32_runtime" -I"$tools/oot3d/native_a32_runtime/upstream" -I"$tools/triaevum_release/vendor/include" \
    "$ROOT/../translate.cpp" "$ROOT/probe.cpp" "$ROOT/oracle.S" "$ROOT/../memory/bridge.S" "$ROOT/../memory/bus.cpp" \
    "$tools/oot3d/native_a32_runtime/oot3d_native_a32_vfp_ops.cpp" \
    "$tools/oot3d/native_a32_runtime/upstream/recomp/a32_core_alu.cpp" binary64.o \
    "$runtime/oot3d_native_a32_memory_bus_defaults.cpp" bus_runtime.cpp -o lib/arm64-v8a/libalulab.so
javac --release 8 -classpath "$ANDROID" -d classes "$ROOT/Check.java"
"$B/d8" --lib "$ANDROID" --min-api 29 --output . classes/org/ocarinaquest/lab/alu/*.class
export OQ_LAB_PASS=$(openssl rand -hex 20)
trap 'unlink "$work/lab.p12"' EXIT
keytool -genkeypair -alias oqtest -keystore lab.p12 -keyalg RSA -keysize 2048 -validity 10 -dname "CN=OQ integer test" -storepass:env OQ_LAB_PASS -keypass:env OQ_LAB_PASS -noprompt
dest="$ROOT/integer-test.apk"
"$B/aapt2" link -I "$ANDROID" --manifest "$ROOT/AndroidManifest.xml" -o raw.apk
zip -q raw.apk classes.dex lib/arm64-v8a/libalulab.so
"$B/zipalign" -f 4 raw.apk aligned.apk
"$B/apksigner" sign --ks lab.p12 --ks-pass env:OQ_LAB_PASS --out "$dest" aligned.apk
"$B/apksigner" verify "$dest"
"$B/aapt2" dump badging "$dest" | sed -n '1p'
"$B/aapt2" dump permissions "$dest"
sha256sum "$dest"
