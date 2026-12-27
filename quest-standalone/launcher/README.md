# OcarinaQuest Standalone for Quest 3

The release uses `org.ocarinaquest.release`. It keeps its own settings,
saves and cache. Older debug previews use `org.ocarinaquest.standalone`.
Existing apps and their saves remain separate.

The release build (version 1.3.12, build 150) has the shared VR scenes and recorded
shader combinations. It compiles the game's code on the headset, and always prepares its shaders before play.
As the game starts it asks GitHub for the latest release. If there is a newer one, the file select offers it,
and the headset asks to confirm the installation. Updating needs the permissions for the internet and for
installing updates. Compiling with the headset off needs a foreground service and a wake lock. The release
can upgrade build 110 in place and keeps its renderer cache. Android normally blocks downgrades.

## Using the launcher

1. Install the signed APK using a supported APK installation method. Keep at least 4 GiB free after installation for setup, plus room for caches and saves. Part of that is only needed while the game is compiled.
2. Open **OcarinaQuest**. Choose **Choose file** for your own already-decrypted European .3ds or .cci, or **Choose folder** for the directory containing code.bin, exheader.bin and romfs.bin. The Android system picker needs access to the chosen file or folder. No game data download is provided.
3. Wait for verification. The launcher then compiles the game, once, in about 40 minutes. Put the headset on charge; it can be taken off. **Stop for now** keeps the finished part for the next time. After an update that needs it, choose **Compile game** on the first screen.
4. Select **Play in VR**. The release build always prepares its shaders before play; there is no setting for it. The first start takes the longest.
5. **Verify files** checks all three installed files and any bundled portable shader pack. **Replace** stages and verifies a fresh copy before switching the game directory. It leaves saves and settings in place. Uninstalling the standalone application can remove its local data.

Setup checks the headset first. Quest 2 and Quest Pro are turned away with the reason: the renderer needs Vulkan 1.2, and their graphics driver offers 1.1. `HeadsetTest.java` covers which models are turned away.

Only the catalogue code and filesystem hashes and two corresponding European header hashes in Cartridge.java are accepted. Other regions, modified game files and encrypted images are unsupported.

## Runtime

The launcher streams the selected input into an incoming directory, checks file sizes and SHA-256 digests and prepares a relative-path process manifest. Setup and VR share an exclusive file lock. On a launch after an interrupted replacement, the previous game directory is recovered if needed.

After the import, `TitleBuild.java` compiles the game's code on the headset, from the player's own copy. `assets/title.kit` has the translator, its address tables and the support sources and headers. The compiler and Python are in the app's library folder. [The module build](../title/README.md) describes them. The finished library stays in the app's internal storage until an update changes the kit. An interrupted build continues from its finished parts, and `TitleBuildService` keeps it going while the screen is off.

If compiling fails, the game starts with a translating module instead and runs slower. For that module the APK includes a block boundary table for the supported revision. It contains offsets and lengths only. The actual instructions come from the player's verified copy at launch. The ARM64 module translates 162,766 blocks into 22,552,576 bytes of page-aligned memory on the tested Quest. It changes writable pages to executable and dispatches only to registered entries. System calls exit through the existing runtime ABI. Native helper callbacks can handle a call or return control to the original function. Memory faults, execution budgets and unsupported destinations return to the host.

The release build uses
the portable pack, matching driver cache and recorded recipes in a separate
cache directory. The renderer checks compatibility before loading driver data.

## Rebuilding

See the [build guide](../../BUILDING.md). For the release build, set
`OQ_VR_PACK` to the Quest VR input ZIP and supply the Quest renderer
recording in `quest-standalone/launcher/quest-cache.private/`. Set
`OQ_TITLE_KIT` to the folder with `title.kit`, `title.id`, `licenses` and
`libs/arm64-v8a` from [the module build](../title/README.md). The build
checks the portable pack and four recipe lists against `QuestVrData.json`.
The launcher rebuilds edited geometry from the selected game's RomFS and
checks each output against the same manifest before replacing a file.

For an offline test, compile `Cartridge.java`, `VrScenes.java` and
`VrScenesTest.java` with `javac --release 8 -d <classes>`. Run
`java -cp <classes> org.triaevum.android.VrScenesTest <apk> <cartridge> <private-test-directory>`.
The test checks a clean import, reuse, malformed recipes, repair and save preservation.
Its output directory contains extracted game data. Keep it outside Git.

For legacy preview builds without the shared pack, keep the prepared corpus
in `OcarinaQuest-inputs/forge/shader-corpus` beside the checkout and the Quest
recording in `quest-standalone/launcher/quest-cache.private/`. Run `bash lighting.sh`
to reconstruct the lighting supplement when its matching recording inputs
are available. The supplement digest in `merge.py` is specific to this snapshot.
Revalidate the recorded data, program IDs and manifest counts before updating it.

- For host import tests compile Cartridge.java and ImportTest.java with `javac -d <classes>` and run `java -cp <classes> org.triaevum.android.ImportTest <image> <folder>`. Tests cover valid file and folder imports, verification, invalid and truncated input, cancellation and incomplete files.
- Optional QA only. `bash qa.sh` builds separate Android instrumentation. Run.java exercises the launcher with a test copy called probe.3ds in its own external files directory, or verifies an existing installation. Its Play result records the button invocation and waiting period. Check the QuestStandalone logs and native-stderr.log for actual runtime progress. Do not distribute the test runner.

## Packed files

Three files travel packed in the APK's assets: the portable shader pack, a deterministic uncompressed ZIP of the Quest cache files and the game's own library. The format is the Windows installer's ([compress_pc.py](../../tools/ocarinaquest_installer/compress_pc.py)): a reversible SPIR-V filter, then Zstandard level 19. The build names packed files by the SHA-256 of their contents, reuses them and checks the restored bytes every time. A first pack takes a few minutes on the build machine. On the headset `Packed.java` and `seed_decoder.cpp` restore each file and compare its SHA-256 before it is put in place. The library goes to the app's internal storage, once for each version. An existing verified portable pack can be reused on upgrade.

QA mode `shaders` restores the bundled portable pack and hashes it on the device, including when setup has reused an existing pack.

## Refreshing the Quest shader snapshot

With the main game closed, use the existing [quest_shader_seed.py](../../tools/android/quest_shader_seed.py) capture function on a matching shader-seeds/<key>/portable.o3ps. Use a new private recording directory. Its cache/renderer folder supplies the two Vulkan cache files, vr-motion-pipelines.bin, pipelines-learned.json and spirv-v2 for launcher/quest-cache.private. Keep that recording outside Git. The build uses a separate copy of the learned recipes alongside the three original manifests.

merge.py looks up missing portable entries by stage, both source hashes and source length, and checks each recorded SPIR-V cache entry. It builds an expanded copy in WSL without modifying the source pack. shader.py checks the driver cache headers against each other and prepares the installation archive. The runtime checks the current device, driver, renderer ABI, Vulkan UUID and file checksum before accepting the driver caches. If those checks fail, local compilation can take several minutes.

For a second pass, collect just pipeline_cache.bin and nri_pipeline_cache.bin from the standalone renderer after full preparation and clean shutdown. Put them in warm.private/<expanded pack SHA-256>/ before rebuilding. A larger matching cache is preferred. Do not bring over vertex-programs-used.txt, which can mark preparation as already complete. Test with a fresh cache directory. The installer leaves the player's existing writable cache alone. The QA mode `warm` waits for the preparation phase to finish and scene 107 to appear, then samples another 30 seconds.

## Lighting recovery and targeted capture

The 87 lighting recipes share one vertex program and 41 fragment pairs. Each recipe makes two jobs. `lighting.sh` reads the native vertex pack and the workspace recording in `../cache/data/cache/renderer/spirv-v2`. It reconstructs the exact matching eye sources from the recorded game variants, compiles them and validates the SPIR-V. The native validator regenerates the game variants, verifies 261 lookups, tests the capture writer on a known pair and checks the supplement digest. Keep `skip-analysis.private/proof.o3ps` private. Once verified it can be reused for packaging.

The original preparation path rejected 77 point-shadow eye jobs on this Quest with Vulkan result -13. The corresponding shaders use combined image samplers outside the current live eye layout. For precompilation only, `lighting_layout.h` extends the base layout with slots 11, 27 and 29 for the older shadow atlas, point shadow atlas and contact shadows. This does not enable those effects in gameplay. An entry prepared with that layout may have no corresponding live draw at the current settings. Since 1.3.7 the shared renderer leaves these jobs out of preparation by itself, because the eyes never draw with them.

`capture_build.py` compiles copies of the draw, scene reader and pipeline units using the matching Ninja commands, substitutes them in private copies of the archives and links the standalone library. Only this app watches for the remaining fragment pair. Play in **OcarinaQuest Standalone** to encounter it. Nothing is uploaded. Once both source identities match by length and two hashes, the app writes one file atomically at

`/sdcard/Android/data/org.ocarinaquest.standalone/files/data/shader-capture/a03b981ac11f14b7.pair`

The header is `OQPAIR1 <scene> <room> 5440 5872` followed by a newline and both GLSL sources. The location is for diagnosis and may be unknown. A missing file means there is no verified capture yet. Copy a completed file to `launcher/quest-cache.private/` under the same filename. On the next build `merge.py` checks both identities, compiles and validates the pair. Repeat the headset preparation and snapshot steps with a fresh writable cache directory for that revision.

See the [clean installation test](fresh-install/README.md) for the timing procedure.
