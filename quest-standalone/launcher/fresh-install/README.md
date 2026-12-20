# Quest 3 fresh-install timing · standalone 106

One clean run reached the title state **19.065 seconds** after the file selection result. Play was pressed automatically as soon as verification finished. No game import, settings, save files or shader caches were present in the test package beforehand. The game image was already on the device. This test excludes downloading and installing the APK, choosing the file in the picker, creating a save, watching the intro and controlling the player.

| Milestone | Seconds since file selection |
| --- | ---: |
| Verified game manifest observed | 2.293 |
| Installed 959 renderer cache files | 4.209 |
| Installed portable shader pack | 7.883 |
| Launcher reported setup complete | 7.886 |
| Pressed Play in VR | 7.914 |
| First headset picture | 12.667 |
| Shader preparation screen started | 12.768 |
| Shader preparation screen finished | 18.863 |
| Title state, game kind 3 and mode 1 | 19.065 |
| Periodic scene 107 confirmation | 22.593 |

The renderer selected 2,250 recipes and prepared 2,249 eye and 2,249 game pipelines in 5.3 seconds. It reported zero driver compilations and two skipped jobs. The first ten-second sample including startup measured 50.4 fps. The next measured 60.0 fps at 120 Hz.

The timing runner uses the Android monotonic clock. It polls setup at 30 ms and the runtime log at 50 ms. The scene log is periodic and can lag the title-state change. The run used a separate app ID. The assets and native libraries matched the signed standalone build 106 APK byte for byte.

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
