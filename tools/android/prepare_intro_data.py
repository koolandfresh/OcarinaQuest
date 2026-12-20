#!/usr/bin/env python3
"""Private developer staging from a Forge installation, not an APK/release payload."""
import argparse
import json
from pathlib import Path
import shutil


# Prepared inputs that a current Forge installation names in its launch profile.
CARRIED_INPUTS = ("--topscreen-config", "--water-texture-catalog", "--scene-light-catalog",
                  "--pica-aot-shader-pack")
# The TopScreen texture pack is written, never copied: the runtime composes the HUD sheet and draws its
# sharper font from the RomFS font itself, and an installation made by an older Forge holds third-party
# SingleScreen files (a UI atlas inside its pack, Link animations and a font pack beside it, an HD font in
# its resources) that must not reach a staged folder. The staged pack is the empty O3TU v2 pack: magic,
# version 2, no native override, no profile texture.
TEXTURE_PACK = "--topscreen-texture-overrides"
EMPTY_TEXTURE_PACK = b"O3TU" + (2).to_bytes(4, "little") + bytes(8)
# The older package directory of those files, under the resource root.
RETIRED_RESOURCES = ("topscreen",)


def contained(root: Path, path: Path) -> Path:
    resolved = path.resolve()
    if not resolved.is_relative_to(root.resolve()):
        raise ValueError(f"Input escapes the prepared installation: {path}")
    return resolved


def prepare(installation: Path, launch_profile: Path, output: Path, *, capture: bool = False,
            quest_recording: Path | None = None) -> None:
    root = installation.resolve()
    output = output.resolve()
    repository = Path(__file__).resolve().parents[2]
    if output == repository or output.is_relative_to(repository):
        raise ValueError("Private game data must remain outside the source repository")
    if output == root or output.is_relative_to(root) or root.is_relative_to(output):
        raise ValueError("Use a separate staging directory outside the installation")
    profile = json.loads(launch_profile.read_text(encoding="utf-8"))
    args = profile["arguments"]
    if args and args[-1] == "--vr":
        args = args[:-1]
    if len(args) % 2:
        raise ValueError("This developer staging tool expects key/value launch arguments")
    options = dict(zip(args[::2], args[1::2]))

    def input_path(option: str) -> Path:
        # The runtime resolves ${runtime_dir}/${executable_dir} to the directory of
        # its executable: for a Forge installation that is the installation root.
        value = options[option]
        for placeholder, directory in (("${profile_dir}", launch_profile.parent.resolve()),
                                       ("${runtime_dir}", root), ("${executable_dir}", root)):
            value = value.replace(placeholder, str(directory))
        return contained(root, Path(value))

    manifest_path = input_path("--a32-process-manifest")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    inputs = [manifest_path, input_path("--resource-root")]
    for key in ("code_bin_path", "exheader_path", "romfs_image_path"):
        inputs.append(contained(root, manifest_path.parent / manifest["source"][key]))
    for key in CARRIED_INPUTS:
        if key in options:
            inputs.append(input_path(key))
    # Nothing of the TopScreen texture pack's directory is staged.
    texture_pack = input_path(TEXTURE_PACK) if TEXTURE_PACK in options else None
    # The pipeline recipes (the installer's shader corpus) go beside the pack, where the runtime looks for
    # them in VR to make every pipeline ahead of play (StartPicaPipelineWarm): a headset has no installer
    # to compile them, so without the file each pipeline is first made when it is drawn (a stop of ~0.4 s).
    # Every list (pipelines-*.json), not the first alone: the installer ships one per recorded session, and a
    # session's pipelines are in the list recorded with its settings - VR's are all in the second. With the
    # first alone, pipelines no draw asks for are made and every one of play is compiled as it comes.
    # A manifest the profile names goes with them.
    recipes = []
    if quest_recording is not None and "--pica-aot-shader-pack" not in options:
        raise ValueError("Quest recording requires a shader pack")
    if "--pica-aot-shader-pack" in options:
        pack = input_path("--pica-aot-shader-pack")
        staged = output / pack.parent.relative_to(root)
        # The corpus's lists and those beside the pack together (one beside the pack wins over the corpus's of
        # the same name): an installation may hold only some of them beside the pack.
        lists = {path.name: path for path in sorted((root / "forge/shader-corpus").glob("pipelines-*.json"))}
        lists.update((path.name, path) for path in sorted(pack.parent.glob("pipelines-*.json")))
        if quest_recording is not None:
            from quest_shader_seed import RECIPE, stage_recording
            lists.pop(RECIPE, None)  # Replace the staging installation's previous capture.
        recipes = [(contained(root, path), staged / name) for name, path in sorted(lists.items()) if path.is_file()]
        if "--pica-pipeline-manifest" in options and input_path("--pica-pipeline-manifest").is_file():
            named = contained(root, input_path("--pica-pipeline-manifest"))
            if all(named != source for source, _ in recipes):
                recipes.append((named, staged / "pipelines-named.json"))
    if any(not path.exists() for path in inputs):
        raise FileNotFoundError("Prepared installation is missing a required input")
    output.mkdir(parents=True, exist_ok=False)
    retired = input_path("--resource-root").joinpath(*RETIRED_RESOURCES[:-1])

    def without_retired(directory: str, names: list[str]) -> list[str]:
        return [RETIRED_RESOURCES[-1]] if Path(directory).resolve() == retired else []

    for source in inputs:
        destination = output / source.relative_to(root)
        destination.parent.mkdir(parents=True, exist_ok=True)
        if source.is_dir():
            shutil.copytree(source, destination, ignore=without_retired)
        else:
            shutil.copy2(source, destination)
    if texture_pack is not None:
        destination = output / texture_pack.relative_to(root)
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_bytes(EMPTY_TEXTURE_PACK)
    for source, destination in recipes:
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination)
    if quest_recording is not None:
        stage_recording(quest_recording, pack, staged, output / "data")
    if not recipes and quest_recording is None and "--pica-aot-shader-pack" in options:
        print("No pipeline recipes (forge/shader-corpus/pipelines-*.json) found: "
              "the headset will make each pipeline when it is first drawn")

    def relocated(key: str) -> str:
        return "${profile_dir}/" + input_path(key).relative_to(root).as_posix()

    target = {
        "--a32-process-manifest": relocated("--a32-process-manifest"),
        "--resource-root": relocated("--resource-root"),
        "--renderer": "nri",
        "--ui-profile": options.get("--ui-profile", "topscreen"),
        "--config": "${profile_dir}/data/config/TriAevum.android.json",
        "--save-data": "${profile_dir}/data/savedata",
        "--renderer-cache-directory": "${profile_dir}/data/cache/renderer",
        "--output": "${profile_dir}/data/runtime-state.json",
        # The product presentation: 30 Hz guest, interpolated 60 Hz output.
        # Auto admission keeps the guest refresh from being serialized with
        # presentation when the phone cannot fit both in one 60 Hz period.
        "--gameplay-timing": "native30_interpolated",
        "--presentation-rate": "60",
        "--input-admission": "auto",
        # No Forge on the phone: the runtime writes the product defaults
        # (Enhanced for Mobile, Free aspect) on first start.
        "--initialize-config": "product",
        "--width": "640", "--height": "360",
        "--max-seconds": "120",
    }
    if capture:
        target.update({"--screenshot": "${profile_dir}/data/intro-frame.bmp",
                       "--screenshot-start-frame": "30", "--screenshot-interval": "150"})
    for key in (*CARRIED_INPUTS, TEXTURE_PACK):
        if key in options:
            target[key] = relocated(key)
    (output / "data/config").mkdir(parents=True, exist_ok=True)
    (output / "TriAevum.android.launch.json").write_text(json.dumps({
        "format": "oot3d_native_game_launch_profile_v1",
        "arguments": [item for pair in target.items() for item in pair] + (["--screenshot-sequence"] if capture else []),
        "path_scopes": {key: "relative" for key, value in target.items()
                        if value.startswith("${profile_dir}/")},
    }, indent=2) + "\n", encoding="utf-8")
    print(f"Private intro inputs staged at {output}; do not publish or put in APK assets.")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--installation", type=Path, required=True)
    parser.add_argument("--launch-profile", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--capture", action="store_true",
                        help="Enable synchronous framebuffer captures; do not use this run for pacing measurements")
    parser.add_argument("--quest-recording", type=Path,
                        help="Seed a fresh Quest installation with a captured renderer directory and pack identity")
    args = parser.parse_args()
    prepare(args.installation, args.launch_profile, args.output, capture=args.capture,
            quest_recording=args.quest_recording)


if __name__ == "__main__":
    main()
