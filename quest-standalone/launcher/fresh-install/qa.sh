#!/bin/bash
set -eu
sourceDir="$PWD"
T=/root/triaevum-android-tools
B=$T/sdk/build-tools/35.0.0
ANDROID=$T/sdk/platforms/android-35/android.jar
w=$(mktemp -d /tmp/oq-test.XXXXXXXX)
cd "$w"
mkdir classes
cat >AndroidManifest.xml <<'END'
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="org.ocarinaquest.lab.timing106" android:versionCode="1">
<uses-sdk android:minSdkVersion="29" android:targetSdkVersion="35"/>
<application android:allowBackup="false" android:label="OQ Setup test"/>
<instrumentation android:name=".Run" android:targetPackage="org.ocarinaquest.fresh106"/>
</manifest>
END
javac --release 8 -classpath "$ANDROID" -d classes "$sourceDir/Run.java"
"$B/d8" --lib "$ANDROID" --min-api 29 --output . classes/org/ocarinaquest/lab/timing106/*.class
"$B/aapt2" link -I "$ANDROID" --manifest AndroidManifest.xml -o test.apk
zip -q test.apk classes.dex
"$B/apksigner" sign --ks "$HOME/.android/debug.keystore" --ks-pass pass:android --out "$sourceDir/test.apk" test.apk
sha256sum "$sourceDir/test.apk"
