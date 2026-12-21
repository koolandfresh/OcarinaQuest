"""Compare an installed PC seed folder and a seeded APK against a private recording."""
import argparse
from compression import zstd
import hashlib
import io
import json
from pathlib import Path
import struct
from zipfile import ZipFile

from quest_shader_seed import CACHE, LEARNED, RECIPE, digest, selected


SHADERS = "assets/setup/data/shaders/"
ENTRY = struct.Struct("<IIQQQIIQQ")
STAGES = ("vertex_source", "fragment_source", "nri_fragment_source")
# These are the two exact identities watched by launcher/capture.h.
PENDING = {
    (0xA03B981AC11F14B7, 2, 0xD66D36B769BEEA1D, 0xD7E7EF5CAB4F85CD, 5440),
    (0xA03B981AC11F14B7, 3, 0xFEF59A980FEE5B56, 0x404F1F5D45319B96, 5872),
}


def module_keys(pack):
    size = pack.stat().st_size
    with pack.open("rb") as f:
        magic, version, schema, count, _ = struct.unpack("<8sIIII", f.read(24))
        end = 24 + count * ENTRY.size
        if (magic, version, schema) != (b"O3PSAOT\0", 1, 3) or not count or end > size:
            raise ValueError("Invalid portable pack header")
        keys = set()
        for _ in range(count):
            stage, _, source, secondary, length, words, _, offset, _ = ENTRY.unpack(f.read(ENTRY.size))
            key = (stage, source, secondary, length)
            if key in keys or stage not in (1, 2, 3) or words < 5 or offset < end or offset + words * 4 > size:
                raise ValueError(f"Invalid portable module {key}")
            keys.add(key)
    return keys


def read_recipes(paths):
    recipes = {}
    for path in paths:
        data = json.loads(path.read_bytes())
        if (data["format"] != "oot3d_pica_pipeline_manifest_v2" or data["descriptor_schema_version"] != 3
                or data["pipeline_count"] != len(data["pipelines"]) or not data["pipelines"]):
            raise ValueError(f"Invalid pipeline list in {path.name}")
        for row in data["pipelines"]:
            key = int(row["pipeline_id"], 16)
            if not row["nri_fragment_available"]:
                raise ValueError(f"No NRI fragment for {key:#018x}")
            stages = tuple((s, int(row[n]["source_id"], 16), int(row[n]["secondary_hash"], 16),
                            row[n]["source_size"]) for s, n in enumerate(STAGES, 1))
            if recipes.setdefault(key, stages) != stages:
                raise ValueError(f"Conflicting shader identities for {key:#018x}")
    return recipes


def check_cache(apk, recording):
    # Allow only the driver's cache files, motion data and keyed SPIR-V files.
    # The writable learned list and the completion marker must never be seeded.
    root = recording / CACHE
    files = {p.relative_to(root).as_posix(): p for p in root.rglob("*")
             if p.is_file() and selected(p.relative_to(recording)) and p != recording / LEARNED}
    with ZipFile(io.BytesIO(zstd.decompress(apk.read("assets/quest.seed")))) as cache:
        if sorted(cache.namelist()) != sorted(files) or not files:
            raise ValueError("Quest cache inventory differs from the recording")
        for name, path in files.items():
            with cache.open(name) as f:
                if hashlib.file_digest(f, "sha256").hexdigest() != digest(path):
                    raise ValueError(f"Quest cache mismatch in {name}")
    print(f"Verified {len(files)} Quest renderer files")


def check(pc, apk_path, recording, allow_known_pair=False):
    pack = pc / "portable.o3ps"
    names = {p.name for p in pc.glob("pipelines-*.json")}
    if not {"pipelines-0.json", "pipelines-1.json", "pipelines-played.json", RECIPE} <= names:
        raise ValueError("Incomplete PC manifests")
    if (pc / RECIPE).read_bytes() != (recording / LEARNED).read_bytes():
        raise ValueError("PC pipeline recording is stale")
    with ZipFile(apk_path) as apk:
        if sorted(n for n in apk.namelist() if n.startswith(SHADERS) and n.endswith(".json")) != sorted(
                SHADERS + name for name in names):
            raise ValueError("Different pipeline lists on PC and Quest")
        for name in names:
            if apk.read(SHADERS + name) != (pc / name).read_bytes():
                raise ValueError(f"Different pipeline data in {name}")
        with zstd.open(apk.open("assets/renderer.seed")) as f:
            if hashlib.file_digest(f, "sha256").hexdigest() != digest(pack):
                raise ValueError("Different portable packs on PC and Quest")
        check_cache(apk, recording)
    modules = module_keys(pack)
    recipes = read_recipes(pc / name for name in sorted(names))
    missing = {(key, *stage) for key, stages in recipes.items() for stage in stages if stage not in modules}
    incomplete = {item[0] for item in missing}
    print(f"{len(modules)} portable modules, {len(recipes)-len(incomplete)}/{len(recipes)} complete recipes")
    for key, stage, source, secondary, length in sorted(missing):
        print(f"Missing {key:#018x} {STAGES[stage-1]} {source:#018x} {secondary:#018x} {length}")
    if missing and not (allow_known_pair and missing <= PENDING):
        raise ValueError("Incomplete recorded shader coverage")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pc", type=Path, help="Folder containing the installed portable.o3ps")
    parser.add_argument("apk", type=Path)
    parser.add_argument("recording", type=Path, help="Verified recording from quest_shader_seed.py")
    parser.add_argument("--allow-known-pair", action="store_true", help="Tolerate only the targeted capture gap")
    args = parser.parse_args()
    check(args.pc, args.apk, args.recording, args.allow_known_pair)
