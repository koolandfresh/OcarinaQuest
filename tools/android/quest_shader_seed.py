"""Record OcarinaQuest renderer data and stage first-launch shader files outside the source tree."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

DATA = "/sdcard/Android/data/org.ocarinaquest.vr/files/data"
CACHE = Path("cache/renderer")
LEARNED = CACHE / "pipelines-learned.json"
RECIPE = "pipelines-quest.json"
DRIVER_FILES = ("pipeline_cache.bin", "nri_pipeline_cache.bin")
MOTION = "vr-motion-pipelines.bin"


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def external(path):
    if path.resolve().is_relative_to(Path(__file__).resolve().parents[2]):
        raise ValueError("Keep private game data outside the source tree")


def capture(adb, serial, destination, pack):
    """Read only. Publish a recording only if the remote files stayed stable."""
    external(destination)
    cmd = [adb, "-s", serial]
    if not re.fullmatch("[a-f0-9]{64}", pack.parent.name) or pack.name != "portable.o3ps":
        raise ValueError("Expected a prepared shader-seeds/<key>/portable.o3ps")
    remote = f"shader-seeds/{pack.parent.name}/portable.o3ps"

    def hashes():
        script = (f"cd {DATA} && sha256sum {remote} && "
                  "find cache/renderer -type f -exec sha256sum {} +")
        lines = subprocess.check_output(cmd + ["shell", script], text=True).splitlines()
        return {name: h for h, name in (line.split(None, 1) for line in lines)
                if name == remote or selected(Path(name))}

    if destination.exists():
        raise FileExistsError(destination)
    before = hashes()
    if before.get(remote) != digest(pack):
        raise ValueError("Quest and staging installation use different shader packs")
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as tmp:
        stage = Path(tmp) / "recording"
        (stage / CACHE.parent).mkdir(parents=True)
        subprocess.run(cmd + ["pull", "-a", f"{DATA}/cache/renderer", str(stage / CACHE)], check=True)
        if hashes() != before:
            raise RuntimeError("Renderer files changed during capture. Retry after play ends.")
        local = {p.relative_to(stage).as_posix(): digest(p) for p in (stage / CACHE).rglob("*")
                 if p.is_file() and selected(p.relative_to(stage))}
        if local != {name: h for name, h in before.items() if name != remote} or LEARNED.as_posix() not in local:
            raise ValueError("Incomplete capture of renderer files")
        (stage / "shader-pack.sha256").write_text(before[remote], encoding="ascii")
        stage.rename(destination)


def selected(path):
    return ((path.parent == CACHE and path.name in (*DRIVER_FILES, MOTION, LEARNED.name)) or
            (path.parent == CACHE / "spirv-v2" and re.fullmatch(r"[a-f0-9]+_[a-f0-9]+\.spvc", path.name)))


def stage_recording(recording, pack, pack_dir, data_dir, *, portable_only=False):
    """Write into a fresh stage only. The runtime validates the cache again on the target GPU."""
    external(pack_dir)
    external(data_dir)
    if (recording / "shader-pack.sha256").read_text(encoding="ascii").strip() != digest(pack):
        raise ValueError("Recording belongs to another shader pack")
    manifest = json.loads((recording / LEARNED).read_text(encoding="utf-8"))
    if not isinstance(manifest, dict):
        raise ValueError("Invalid pipeline recording")
    entries = manifest.get("pipelines", [])
    if (manifest.get("format") != "oot3d_pica_pipeline_manifest_v2" or
            manifest.get("schema_version") != 2 or manifest.get("descriptor_schema_version") != 3 or
            not isinstance(entries, list) or not entries or manifest.get("pipeline_count") != len(entries) or
            not all(isinstance(entry, dict) and entry.get("pipeline_id") for entry in entries)):
        raise ValueError("Invalid pipeline recording")
    files = [(recording / LEARNED, pack_dir / RECIPE)]
    if not portable_only:
        identity = None
        for name in DRIVER_FILES:
            path = recording / CACHE / name
            with path.open("rb") as f:
                header = f.read(56)
            if len(header) != 56:
                raise ValueError(f"Truncated Quest cache {name}")
            magic, version, abi, vendor, device, driver, uuid, size, _ = struct.unpack("<6I16sQQ", header)
            if ((magic, version, abi, vendor) != (0x4F335650, 2, 1, 0x5143) or
                    not size or path.stat().st_size != 56 + size or
                    (identity is not None and identity != (device, driver, uuid))):
                raise ValueError(f"Incompatible Quest cache {name}")
            identity = device, driver, uuid
            files.append((path, data_dir / CACHE / name))
        motion = recording / CACHE / MOTION
        if motion.exists():
            with motion.open("rb") as f:
                if f.read(8) != b"OQMOTN01":
                    raise ValueError("Invalid motion pipeline recording")
            files.append((motion, data_dir / CACHE / MOTION))
        for shader in sorted((recording / CACHE / "spirv-v2").glob("*.spvc")):
            if selected(shader.relative_to(recording)):
                files.append((shader, data_dir / shader.relative_to(recording)))
    # Do not import the player's vertex-programs-used.txt. Its 'done' flag would skip
    # unvisited vertex programs on a fresh installation. Keep learned data writable and separate.
    for src, dst in files:
        if not src.resolve().is_relative_to(recording.resolve()) or dst.exists():
            raise ValueError(f"Unsafe source or existing target {dst}")
    for src, dst in files:
        dst.parent.mkdir(parents=True, exist_ok=True)
        with src.open("rb") as f, dst.open("xb") as out:
            shutil.copyfileobj(f, out)
    print(f"Staged {len(entries)} pipeline recipes and {len(files)-1} cache files")
    return len(entries)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pack", type=Path, required=True)
    parser.add_argument("--recording", type=Path, required=True)
    parser.add_argument("--capture-serial", help="Read a new recording from this Quest after play")
    parser.add_argument("--adb", default="adb")
    parser.add_argument("--output", type=Path, required=True, help="New folder for a fresh installation")
    parser.add_argument("--portable-only", action="store_true", help="For PC, stage just the recipe list")
    args = parser.parse_args()
    external(args.output)
    if args.output.exists():
        raise FileExistsError(args.output)
    if args.capture_serial:
        capture(args.adb, args.capture_serial, args.recording, args.pack)
    data = args.output / "data"
    stage_recording(args.recording, args.pack, data / "shader-seeds" / args.pack.parent.name,
                    data, portable_only=args.portable_only)


if __name__ == "__main__":
    main()
