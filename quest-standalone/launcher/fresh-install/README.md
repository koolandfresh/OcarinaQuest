# Quest installation timing test

## Repeat the test

1. In the launcher's WSL environment, stage and package build 106 as described in the [build instructions](../README.md). From this folder run `bash build.sh`. It copies the staged Android project, changes the application ID, builds the timing runner and test app, and compares their game payload with the reference APK. It does not install anything.
2. Use a Quest with both test packages absent. The test app uses `org.ocarinaquest.fresh106` and the timing runner uses `org.ocarinaquest.lab.timing106`. Keep shader preparation enabled. Make sure the headset is ready for VR and the play area has been confirmed.
3. From this folder, with one Quest connected, use the commands below. Set `GAME_IMAGE` to the path of the same supported 487,512,576-byte European image supplied by the player. The timing runner delivers the local URI to the launcher's normal file selection callback.

```sh
adb install fresh.apk
adb install test.apk
files=/sdcard/Android/data/org.ocarinaquest.fresh106/files
adb shell mkdir -p "$files"
adb push "$GAME_IMAGE" "$files/probe.3ds"
adb shell am instrument -w org.ocarinaquest.lab.timing106/.Run
adb shell cat "$files/data/logs/oot3d_native_game.log" | grep 'Pipelines ahead of play: done'
```

4. Check the instrumentation result for `PASS`, `titleState` and `titleConfirmed`. After recording results, uninstall only the two temporary packages created by this test. This removes their test data, including the staged copy of the game image. Keep the generated APKs and all game files outside Git.
