#!/bin/bash
set -eu
cd "$(dirname "$0")"
bash qa.sh
dest="$PWD"
mkdir -p "$dest"
cd /root/oq-standalone-lab
T=/root/triaevum-android-tools
export ANDROID_HOME=$T/sdk ANDROID_NDK_HOME=$T/android-ndk-r29 JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64
unset ANDROID_SDK_ROOT
D=$(mktemp -d /root/oq-standalone-lab/fresh106.XXXXXXXX)
echo "Private timing project: $D"
python3 - "$D" <<'PY'
import pathlib,sys,shutil
d=pathlib.Path(sys.argv[1])
shutil.copytree("project",d/"project",ignore=shutil.ignore_patterns("build",".gradle",".cxx"))
g=d/"project/ports/android/app/build.gradle.kts"
s=g.read_text()
assert 'versionCode = 106' in s, 'Expected a staged build 106'
assert s.count('applicationId = "org.ocarinaquest.standalone"')==1
g.write_text(s.replace('applicationId = "org.ocarinaquest.standalone"','applicationId = "org.ocarinaquest.fresh106"'))
PY
"$T/gradle-8.13/bin/gradle" -p "$D/project/ports/android" :app:assembleDevDebug --offline --no-daemon --max-workers=4 -q -PtriaevumSdlSource=/root/triaevum-android-build/runtime/_deps/sdl2-src -PtriaevumNativeStage="$PWD/libs" > "$dest/build.log" 2>&1 || { tail -20 "$dest/build.log"; exit 1; }
apk="$D/project/ports/android/app/build/outputs/apk/dev/debug/app-dev-debug.apk"
"$T/sdk/build-tools/35.0.0/apksigner" verify "$apk"
"$T/sdk/build-tools/35.0.0/aapt2" dump badging "$apk" | grep -E '^package:|^launchable-activity:'
cp "$apk" "$dest/fresh.apk"
sha256sum "$dest/fresh.apk"
python3 - "$dest/../OcarinaQuest-Standalone.apk" "$dest/fresh.apk" <<'PY'
import sys, zipfile, hashlib
def payload(path):
    with zipfile.ZipFile(path) as package:
        return {n:hashlib.sha256(package.read(n)).digest() for n in package.namelist()
                if n.startswith(('assets/','lib/'))}
original=payload(sys.argv[1])
if not original or payload(sys.argv[2])!=original:
    raise SystemExit("Test assets or native libraries differ from the reference APK")
print("All test assets and native libraries match the reference APK")
PY
