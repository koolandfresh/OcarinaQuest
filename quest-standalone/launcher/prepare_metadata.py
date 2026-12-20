"""Build standalone metadata from a private, verified European game folder."""
import hashlib
import json
from pathlib import Path
import re
import sys

HERE = Path(__file__).resolve().parent
SRC = HERE.parents[1]
sys.path.insert(0, str(SRC / "tools/oot3d/native_a32_runtime"))
sys.path.insert(0, str(SRC / "tools/triaevum_release"))
from build_process_manifest import build_manifest
import scene_lights
import water_textures


def prepare(game, output):
    hashes = dict(re.findall(r'static final String (\w+)="([a-f0-9]{64})";',
                             (HERE / "Cartridge.java").read_text(encoding="utf-8")))
    for name, keys in (("code.bin", ["CODE"]), ("exheader.bin", ["HEADER", "OTHER"]),
                       ("romfs.bin", ["FS"])):
        with (game / name).open("rb") as stream:
            digest = hashlib.file_digest(stream, "sha256").hexdigest()
        if digest not in [hashes[k] for k in keys]:
            raise ValueError("Unsupported " + name)
    romfs = game / "romfs.bin"
    doc = build_manifest(game / "exheader.bin", game / "code.bin", romfs)
    doc["source_path_scopes"] = {}
    for field, name in (("code_bin_path", "code.bin"), ("exheader_path", "exheader.bin"),
                        ("romfs_image_path", "romfs.bin")):
        doc["source"][field] = name
        doc["source_path_scopes"][field] = "relative"
    output.mkdir(parents=True, exist_ok=False)
    for filename, generator in (("water_textures.txt", water_textures), ("scene_lights.json", scene_lights)):
        data, _ = generator.build_catalog(romfs)
        (output / filename).write_bytes(data)
    (output / "process-manifest.json").write_text(json.dumps(doc, sort_keys=True), encoding="utf-8")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("Usage: prepare_metadata.py GAME_DIRECTORY NEW_OUTPUT_DIRECTORY")
    prepare(Path(sys.argv[1]), Path(sys.argv[2]))
