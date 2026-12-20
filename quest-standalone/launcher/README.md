# OcarinaQuest Standalone for Quest 3

Release candidates use `org.ocarinaquest.release`. They keep their own settings,
saves and cache. Older debug previews use `org.ocarinaquest.standalone`.
Existing apps and their saves remain separate. Both release variants share the
same identity and signing certificate. Install one variant at a time.

- **Device (109)** generates a cache as you play. Initial encounters with new effects may stutter.
- **Seeded (110)** is an internal comparison build with a partial playthrough snapshot.
  It retains the preparation option. It can upgrade 109 in place. Android normally blocks downgrades.

## Using the launcher

1. Install the signed APK using a supported APK installation method. Keep at least 1.5 GiB free after installation for setup, plus room for caches and saves. The installer distributed here is a local development build.
2. Open **OcarinaQuest**. Choose **Choose file** for your own already-decrypted European .3ds or .cci, or **Choose folder** for the directory containing code.bin, exheader.bin and romfs.bin. The Android system picker needs access to the chosen file or folder. No game data download is provided.
3. Wait for verification, then select **Play in VR**. In the seeded build **Prepare shaders before play** is enabled by default. Keep it enabled to reduce first-use pauses. Unticking it allows a quicker start with possible stutter and disables the renderer’s recipe collection. The choice persists.
4. **Verify files** checks all three installed files and any bundled portable shader pack. **Replace** stages and verifies a fresh copy before switching the game directory. It leaves saves and settings in place. Uninstalling the standalone application can remove its local data.

Only the catalogue code and filesystem hashes and two corresponding European header hashes in Cartridge.java are accepted. Other regions, modified game files and encrypted images are unsupported.

## Runtime

The launcher streams the selected input into an incoming directory, checks file sizes and SHA-256 digests and prepares a relative-path process manifest. Setup and VR share an exclusive file lock. On a launch after an interrupted replacement, the previous game directory is recovered if needed.

The APK includes a block boundary table for the supported revision. It contains offsets and lengths only. The actual instructions come from the player's verified copy at launch. The ARM64 module translates 162,766 blocks into 22,552,576 bytes of page-aligned memory on the tested Quest. It changes writable pages to executable and dispatches only to registered entries. System calls exit through the existing runtime ABI. Native helper callbacks can handle a call or return control to the original function. Memory faults, execution budgets and unsupported destinations return to the host.

The device build uses a persistent local renderer cache. The seeded build uses
the portable pack, matching driver cache and recorded recipes in a separate
cache directory. The renderer checks compatibility before loading driver data.

## Rebuilding

See the [build guide](../../BUILDING.md). Only seeded and preview packaging
require the additional recordings described below. Keep the prepared corpus
in `OcarinaQuest-inputs/forge/shader-corpus` beside the checkout and the Quest
recording in `quest-standalone/launcher/quest-cache.private/`. Run `bash lighting.sh`
to reconstruct the lighting supplement when its matching recording inputs
are available. The supplement digest in `merge.py` is specific to this snapshot.
Revalidate the recorded data, program IDs and manifest counts before updating it.

- For host import tests compile Cartridge.java and ImportTest.java with `javac -d <classes>` and run `java -cp <classes> org.triaevum.android.ImportTest <image> <folder>`. Tests cover valid file and folder imports, verification, invalid and truncated input, cancellation and incomplete files.
- Optional QA only. `bash qa.sh` builds separate Android instrumentation. Run.java exercises the launcher with a test copy called probe.3ds in its own external files directory, or verifies an existing installation. Its Play result records the button invocation and waiting period. Check the QuestStandalone logs and native-stderr.log for actual runtime progress. Do not distribute the test runner.

## Compressed shader installation

The offline build encodes the portable pack and a deterministic uncompressed ZIP of the cache files as two level-19 Zstandard frames. The build reuses compressed frames by SHA-256 and checks the decoded bytes on every build. A first encode can take several minutes on the build machine. The APK includes the ARM64 decoder and its licence. Setup streams each asset into staging, verifies SHA-256, sizes and file counts and then publishes the files. The installed shader formats and sizes are unchanged. An existing verified portable pack can be reused on upgrade.

After packaging, run `bash test_decoder.sh` in WSL with the host libzstd.so.1. Run `python3 compare_seeds.py standalone-105.private/OcarinaQuest-Standalone.apk OcarinaQuest-Standalone.apk` to compare the two package formats, manifests, native libraries and each cache file. Keep the reference APK outside source control. QA mode `shaders` decodes the entire bundled portable pack and hashes it on the device, including when setup has reused an existing pack.

## Refreshing the Quest shader snapshot

With the main game closed, use the existing [quest_shader_seed.py](../../tools/android/quest_shader_seed.py) capture function on a matching shader-seeds/<key>/portable.o3ps. Use a new private recording directory. Its cache/renderer folder supplies the two Vulkan cache files, vr-motion-pipelines.bin, pipelines-learned.json and spirv-v2 for launcher/quest-cache.private. Keep that recording outside Git. The build uses a separate copy of the learned recipes alongside the three original manifests.

merge.py looks up missing portable entries by stage, both source hashes and source length, and checks each recorded SPIR-V cache entry. It builds an expanded copy in WSL without modifying the source pack. shader.py checks the driver cache headers against each other and prepares the installation archive. The runtime checks the current device, driver, renderer ABI, Vulkan UUID and file checksum before accepting the driver caches. If those checks fail, local compilation can take several minutes.

For a second pass, collect just pipeline_cache.bin and nri_pipeline_cache.bin from the standalone renderer after full preparation and clean shutdown. Put them in warm.private/<expanded pack SHA-256>/ before rebuilding. A larger matching cache is preferred. Do not bring over vertex-programs-used.txt, which can mark preparation as already complete. Test with a fresh cache directory. The installer leaves the player's existing writable cache alone. The QA mode `warm` waits for the preparation phase to finish and scene 107 to appear, then samples another 30 seconds.

## Lighting recovery and targeted capture

The 87 lighting recipes share one vertex program and 41 fragment pairs. Each recipe makes two jobs. `lighting.sh` reads the native vertex pack and the workspace recording in `../cache/data/cache/renderer/spirv-v2`. It reconstructs the exact matching eye sources from the recorded game variants, compiles them and validates the SPIR-V. The native validator regenerates the game variants, verifies 261 lookups, tests the capture writer on a known pair and checks the supplement digest. Keep `skip-analysis.private/proof.o3ps` private. Once verified it can be reused for packaging.

The original preparation path rejected 77 point-shadow eye jobs on this Quest with Vulkan result -13. The corresponding shaders use combined image samplers outside the current live eye layout. For precompilation only, `lighting_layout.h` extends the base layout with slots 11, 27 and 29 for the older shadow atlas, point shadow atlas and contact shadows. This does not enable those effects in gameplay. An entry prepared with that layout may have no corresponding live draw at the current settings.

`capture_build.py` compiles copies of the draw, scene reader and pipeline units using the matching Ninja commands, substitutes them in private copies of the archives and links the standalone library. Only this app watches for the remaining fragment pair. Play in **OcarinaQuest Standalone** to encounter it. Nothing is uploaded. Once both source identities match by length and two hashes, the app writes one file atomically at

`/sdcard/Android/data/org.ocarinaquest.standalone/files/data/shader-capture/a03b981ac11f14b7.pair`

The header is `OQPAIR1 <scene> <room> 5440 5872` followed by a newline and both GLSL sources. The location is for diagnosis and may be unknown. A missing file means there is no verified capture yet. Copy a completed file to `launcher/quest-cache.private/` under the same filename. On the next build `merge.py` checks both identities, compiles and validates the pair. Repeat the headset preparation and snapshot steps with a fresh writable cache directory for that revision.

## Quest 3 evidence for build 106

The [fresh-install timing run](fresh-install/README.md) reached **Play in VR** in 7.914 seconds and entered the title state in 19.065 seconds from the local file selection result. The later scene log confirmed the title at 22.593 seconds. These measurements exclude creating a save and starting the adventure.

The 247,514,674-byte signed APK matched the installed package (SHA-256 `77ae902eab0f8ea193f2dd4e942b6818facb19b296a0044c27db164c7670a33f`). This saves 223,178,682 bytes (47.4%) compared with build 105. The portable and cache assets were 87,690,311 and 75,919,537 bytes. All 959 extracted cache files, the portable pack, shader manifests and original native libraries matched build 105 exactly.

On Quest 3, verification and fresh cache installation took 2.894 seconds with the existing game and portable pack in place. A separate test decoded and hashed the bundled portable pack in 1.590 seconds, excluding disk writes. This was an upgrade test. First-time game file import was not timed. Preparation took 6.8 seconds, the shader screen lasted 7.6 seconds and Play to scene 107 took 20.05 seconds. Of 4,500 jobs, 2,249 eye and 2,249 game pipelines completed with zero driver compilations reported. The same two missing jobs remain eligible for capture. After startup the three ten-second title samples were 59.6, 59.9 and 60.0 fps at 120 Hz.

## Quest 3 evidence for build 105 (historical)

The installed 470,693,356-byte APK matched SHA-256 `5812e1dfed966086424eed70dbc0e9c4f2babf9e2b97a15be1f412526b2e4fcc`. The 566,625,012-byte portable pack matched `8242d1cece7aabba2d1b54dd5a1c162602cd6447df9cdc5c7f1e9eb574fe8a58`. The two driver caches measured 112,986,810 and 68,170,558 bytes. The test verified all 959 cache files and the capture hook in the APK. No game image, test capture or previous first-run marker was included.

Build 104 populated the missing driver entries with the extended lighting layout. Build 105 installed those snapshots into a fresh cache directory alongside an existing verified game import. At one sample the renderer selected 2,250 recipes from 2,948 and prepared 2,249 eye and 2,249 game pipelines in 6.3 seconds. The renderer reported zero driver compilations using its 4 ms timing heuristic. The screen was visible for 7.2 seconds. Play to scene 107 took 20.05 seconds. Ten-second samples at 120 Hz measured 48.8 fps including startup, then 60.0, 59.8 and 60.0 fps.

The two skipped jobs are the two passes of one recipe observed once in the recorded manifest. The title test did not encounter that pair. The host tests exercised a known pair, duplicate writes and mismatch rejection. Coverage depends on graphics settings, the driver and the recorded playthrough. This test does not measure a full game run. The original installed game, local APKs and Windows installer files retained all six checksums.

## Quest 3 evidence for build 101 (historical)

Build 101 was installed beside the main app and matched the 450,428,732-byte signed APK (SHA-256 `67ff45f8702a333e45718368597e66d759d39efff5e4ca386ab0898a907d63b9`). The APK archive contained no cartridge image, code.bin, exheader.bin or romfs.bin. Its title translation module was 828,072 bytes.

The first launch with the warmed snapshot in a new cache directory reached the rendered title in 16.06 seconds from Play. This includes 6.4 seconds under the shader screen. The renderer prepared 2,162 eye pipelines and 2,162 game pipelines from cache, with zero driver compilations reported in this pass and 176 jobs skipped. The first ten-second sample including startup averaged 52.3 fps, then 60.0 fps at 120 Hz. A fresh import with this build took 10.33 seconds when the portable pack was already installed, including extraction of 959 new cache files. For a first installation, budget roughly 30–60 seconds from local file selection to the title screen on a matching Quest 3. This estimate combines the earlier full import with the new startup test. APK download, installation and time in the system picker are extra. The test used wireless ADB to install the APK.

- The runtime dispatched services 0x21, 0x38, 0x3a and 0x23. Native helpers at 0x372224, 0x36c174 and 0x307bd8 returned to translated code. The first rendering experiment reached scene 107 and sustained 60 frames per second at 120 Hz after cold compilation stutters. This is a startup sample only.
- In the quick-start comparison without a driver snapshot, ten-second samples were 2.9, 35.9, 47.2, 53.7, 60.0 and 60.0 fps. This was the reason to prepare shaders before play.
- The captured main installation contained 1,089 learned pipeline recipes and 956 SPIR-V files. The renderer combined four recipe lists into 2,948 distinct recipes. At the tested settings 2,250 qualified, creating 4,500 jobs across the eye and game passes. That count depends on settings and the captured snapshot.
- The first snapshot alone left 636 jobs out. Matching two vertex shaders and 114 pairs of fragment shaders from the recording recovered 460 jobs. The expanded pack measured 552,569,548 bytes. Importing the image and both packs took 14.82 seconds on this Quest. The first run with the expanded pack took 125.6 seconds in preparation, including 292 jobs classified by the runtime as driver compilations. Both resulting caches were captured for the next build.
- Of the 88 remaining unmatched recipes, 87 need vertex source 0x6e2030a8fd825756 from the older pipelines-played.json list. The other one is learned pipeline 0xa03b981ac11f14b7, for which the portable sources 0xd66d36b769beea1d and 0xfef59a980fee5b56 were absent. Revisit these after a later capture. The progress counter includes skipped jobs. It cannot establish complete game coverage.
- The instrumentation supplied the file selection result. Manual picker interaction, tracked controller play, save and resume, and a complete playthrough remain physical headset checks. A Guardian boundary prompt can hold the launch until the wearer confirms the play area.
- The installed original game, both local game APKs, Windows installer, verifier and installer archive retained their original SHA-256 values. Generated APKs, private input and test logs are excluded from Git.
