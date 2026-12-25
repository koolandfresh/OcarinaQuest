# On-device module build

The Quest app builds the ARM64 game module on the headset from the player's own program file. `title.kit` holds what that build needs. It contains no game program or assets.

| File | Purpose |
| --- | --- |
| `make_kit.py` | Packs `title.kit` and writes `title.id`, a hash of the translator, tables, support sources, headers, flags, optional profile and compiler version |
| `title_build.py` | Runs on the headset: translates, compiles and links, and reports progress as JSON lines |
| `pyexec.c` | Starts the bundled Python library as a program (`libpyexec.so`) |
| `headers.txt` | The headers the build reads, as paths inside the kit |

## Tools

| Part | Version | Origin |
| --- | --- | --- |
| zig | 0.17.0 (clang 22.1.8) | ziglang.org, `zig-aarch64-linux-0.17.0.tar.xz`; its `zig` program is shipped as `libzig.so` |
| CPython | 3.14.8 | python.org, `python-3.14.8-aarch64-linux-android.tar.gz`; provides `libpython3.14.so` and the standard library |
| Capstone | 5.0.7 | github.com/capstone-engine/capstone, ARM decoder only, built with the NDK as `libcapstone.so` |
| nlohmann/json | 3.12.0 | github.com/nlohmann/json |
| Android headers and link stubs | NDK r29, API 29 | developer.android.com |

The four libraries go in the app's `lib/arm64-v8a` folder, because Android starts programs only from there. The licence texts are in the kit's `LICENSES` folder.

## Making the kit

Unpack the tools, then run on Linux

```sh
python3 make_kit.py --tree <repository> --python <CPython prefix> --capstone <Capstone source> \
    --zig <unpacked aarch64 zig> --ndk <NDK r29> --nlohmann <nlohmann/json source> \
    --stage <new folder> --out <output folder>
```

`--profile` adds a clang profile, so that the compiler spends its effort on the code that runs most. It holds execution counts for the generated functions, and no game program or assets. It must match the compiler version of the bundled zig: a function whose control flow differs is compiled without its counts. Functions local to a source file are named `<file name>;<function>`. `--profile-sources` names a text file with the sources to compile with the profile, one per line and without `.cpp`. The others are compiled without it, because the profile makes a source take about twice as long to compile. The profile of a release is `build/title.profdata` in the `title.kit` inside its APK, and its sources are listed under `profile_sources` in `build/flags.json`.

`title_build.py` also runs on a desktop with `--zig` and `--python`. It then leaves out the final load of the module.
