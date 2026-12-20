# Preparing VR shaders from a Quest playthrough

After the player exits normally, take a read-only capture. Keep the recording and
all generated data outside the repository. Use the portable shader pack from
the same prepared installation. The tool checks its digest against the headset
and checks the renderer files before and after the pull.

Run from the repository root with Python 3.10 or later. Set the variables to
the connected device serial, the path to `shader-seeds/<key>/portable.o3ps`,
and new directories on the host.

```powershell
python tools/android/quest_shader_seed.py --capture-serial $serial --pack $pack --recording $recording --output $questStage
python tools/android/quest_shader_seed.py --pack $pack --recording $recording --output $pcStage --portable-only
```

Use `--adb` to specify an adb executable. Omit `--capture-serial` to reuse a
recording. Each output is an overlay for a **fresh private installation**.
Merge its data directory into the prepared installation before first launch.
Keep the original pack and the other pipeline manifests alongside the new
`pipelines-quest.json`. For Android developer staging, passing
`--quest-recording $recording` to `prepare_intro_data.py` includes the Quest
overlay directly. Never push a recording or overwrite a live renderer cache.

The VR renderer reads the manifests and prepares compatible pipelines at
startup. The Quest overlay also contains local driver caches and keyed shader
data. A driver update can invalidate the binaries. The runtime checks device,
driver, UUID and checksum before loading the Vulkan cache. The PC overlay
contains only pipeline recipes so the local GPU can compile its own pipelines.
The output excludes the player's learned manifest path and the
`vertex-programs-used.txt` completion marker so the first run can prepare all
eligible programs.

Verify on clean data and a repeat launch with the same settings. Check the
preparation logs, newly learned pipeline types and presentation intervals
separately. A playthrough covers only the scenes, effects and modes visited.
New pipeline types can still be learned during play. The capture and staging
commands do not install an APK or change a save.
