"""Pack only runtime support files. Never bundle a pretranslated title or a game."""
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED
import sys
import json

root = Path(__file__).resolve().parents[1].parent
metadata, library, support, output = map(Path, sys.argv[1:])
if library.stat().st_size > 4_000_000 or b"code.bin" not in library.read_bytes():
    raise ValueError("Expected the local-input Windows adapter")
resources = root / "runtime/triaevum_resources"
paths = {
    "--title-plugin": "game/ocarinaquest_cpu.dll",
    "--a32-process-manifest": "game/process-manifest.json",
    "--resource-root": "resources",
    "--config": "data/config/OcarinaQuest.json",
    "--topscreen-config": "data/config/topscreen_ui.json",
    "--save-data": "data/savedata",
    "--output": "data/runtime-state.json",
    "--topscreen-texture-overrides": "resources/empty.o3tu",
    "--water-texture-catalog": "resources/water_textures.txt",
    "--scene-light-catalog": "resources/scene_lights.json",
    "--renderer-cache-directory": "data/cache/renderer",
    "--log-directory": "data/logs",
    "--crash-directory": "data/logs/crashes",
    "--savestate-directory": "data/savestates",
    "--texture-load-directory": "data/textures/load/0004000000033600",
    "--texture-dump-directory": "data/textures/dump/0004000000033600",
}
args = [x for key, path in paths.items() for x in (key, "${runtime_dir}/" + path)]
args.extend(["--renderer", "nri", "--ui-profile", "topscreen", "--gameplay-timing",
             "native30_interpolated", "--presentation-rate", "60", "--width", "1280",
             "--height", "720", "--title-id", "0004000000033600", "--input-admission",
             "auto", "--initialize-config", "product", "--vr"])
profile = dict(format="oot3d_native_game_launch_profile_v1", arguments=args,
               path_scopes={k: "relative" for k in paths})
with ZipFile(output, "w", ZIP_DEFLATED) as z:
    z.write(library, paths["--title-plugin"])
    for name in ("libc++.dll", "libunwind.dll", "shaderc_shared.dll"):
        z.write(support / name, name)
    for file in sorted((resources / "environments").rglob("*.environment.json")):
        z.write(file, "resources/" + file.relative_to(resources).as_posix())
    z.write(resources / "gamecontrollerdb.txt", "resources/gamecontrollerdb.txt")
    for name in ("water_textures.txt", "scene_lights.json"):
        z.write(metadata / name, "resources/" + name)
    z.write(metadata / "process-manifest.json", paths["--a32-process-manifest"])
    defaults = json.loads((root / "config/topscreen_ui.example.json").read_text())
    defaults.update(hud_scale=0.7, touch_layout=False)
    z.writestr(paths["--topscreen-config"], json.dumps(defaults))
    z.writestr(paths["--topscreen-texture-overrides"], b"O3TU" + bytes([2]) + bytes(11))
    z.writestr("data/OcarinaQuest-VR.launch.json", json.dumps(profile))
