#!/bin/bash
# Run from this folder with the local lab toolchain. No game inputs or signing keys.
set -euo pipefail
T=/root/triaevum-android-tools
N=$T/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/bin
B=$T/sdk/build-tools/35.0.0
ANDROID=$T/sdk/platforms/android-35/android.jar
export JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64
export PATH="$JAVA_HOME/bin:$PATH"
ROOT="$PWD"
work=$(mktemp -d /tmp/oq-optionb.XXXXXXXX)
cd "$work"
mkdir -p classes lib/arm64-v8a
"$N/clang" --target=armv7a-linux-androideabi29 -march=armv7-a -marm -c "$ROOT/examples.s" -o examples.o
"$N/llvm-objcopy" -O binary -j .text examples.o examples.bin
"$N/llvm-objdump" -d examples.o
python3 - <<'PY'
import struct,pathlib
v=struct.unpack('<16I',pathlib.Path('examples.bin').read_bytes())
assert v[6]==0x6a000004 and v[15]==0xabfffffa
pathlib.Path('examples.h').write_text('static constexpr uint32_t sample[16]={'+','.join(hex(x)+'u' for x in v)+'};\n')
PY
"$N/aarch64-linux-android29-clang++" -std=c++17 -O2 -fPIC -fvisibility=hidden -fno-exceptions -fno-rtti -Wall -Wextra -Werror -nostdlib++ -shared -Wl,-z,defs -Wl,-z,noexecstack -Wl,-z,relro,-z,now -I. "$ROOT/../translate.cpp" "$ROOT/probe.cpp" "$ROOT/oracle.S" -o lib/arm64-v8a/liboptionb.so
javac --release 8 -classpath "$ANDROID" -d classes "$ROOT/Check.java" "$ROOT/Probe.java"
"$B/d8" --lib "$ANDROID" --min-api 29 --output . classes/org/ocarinaquest/lab/optionb/*.class
export OQ_LAB_PASS=$(openssl rand -hex 20)
trap 'unlink "$work/lab.p12"' EXIT
keytool -genkeypair -alias oqtest -keystore lab.p12 -keyalg RSA -keysize 2048 -validity 10 -dname "CN=OQ isolated test" -storepass:env OQ_LAB_PASS -keypass:env OQ_LAB_PASS -noprompt
for v in 1 2; do
    dest="$ROOT/optionb-$v.apk"
    "$B/aapt2" link -I "$ANDROID" --manifest "$ROOT/AndroidManifest.xml" --version-code "$v" --version-name "probe.$v" -o raw$v.apk
    zip -q raw$v.apk classes.dex lib/arm64-v8a/liboptionb.so
    "$B/zipalign" -f 4 raw$v.apk aligned$v.apk
    "$B/apksigner" sign --ks lab.p12 --ks-pass env:OQ_LAB_PASS --out "$dest" aligned$v.apk
    "$B/apksigner" verify "$dest"
    "$B/aapt2" dump badging "$dest" | sed -n '1p'
    "$B/aapt2" dump permissions "$dest"
    sha256sum "$dest"
done
