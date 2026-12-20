import json
from pathlib import Path
import shutil
import struct
import tempfile
import unittest
from unittest.mock import patch

import quest_shader_seed as seed


def recording_fixture(root, pack):
    recording = root / "recording"
    cache = recording / seed.CACHE
    cache.mkdir(parents=True)
    (recording / "shader-pack.sha256").write_text(seed.digest(pack))
    (recording / seed.LEARNED).write_text(json.dumps({
        "format": "oot3d_pica_pipeline_manifest_v2", "schema_version": 2,
        "descriptor_schema_version": 3, "pipeline_count": 1,
        "pipelines": [{"pipeline_id": "0x01"}],
    }))
    for name in seed.DRIVER_FILES:
        # Staging checks the header. The renderer validates the payload at load time.
        (cache / name).write_bytes(struct.pack("<6I16sQQ", 0x4F335650, 2, 1, 0x5143,
                                              123, 456, b"Q" * 16, 4, 0) + b"test")
    (cache / seed.MOTION).write_bytes(b"OQMOTN01")
    (cache / "vertex-programs-used.txt").write_text("done")
    (cache / "spirv-v2").mkdir()
    (cache / "spirv-v2/123_abc.spvc").write_bytes(b"test")
    (cache / "spirv-v2/unrelated.spvc").write_bytes(b"test")
    (recording / "save.sav").write_bytes(b"private")
    return recording


class SeedTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.pack = self.root / ("a" * 64) / "portable.o3ps"
        self.pack.parent.mkdir()
        self.pack.write_bytes(b"test pack")
        self.recording = recording_fixture(self.root, self.pack)
        self.data = self.root / "data"
        self.recipes = self.data / "shader-seeds" / self.pack.parent.name

    def stage(self, **kwargs):
        return seed.stage_recording(self.recording, self.pack, self.recipes, self.data, **kwargs)

    def test_fresh_stage_whitelist_and_no_overwrite(self):
        self.assertEqual(self.stage(), 1)
        self.assertEqual({p.relative_to(self.data) for p in self.data.rglob("*") if p.is_file()},
                         {self.recipes.relative_to(self.data) / seed.RECIPE,
                          *(seed.CACHE / name for name in seed.DRIVER_FILES),
                          seed.CACHE / seed.MOTION, seed.CACHE / "spirv-v2/123_abc.spvc"})
        with self.assertRaises(ValueError):
            self.stage()

    def test_pc_needs_only_recipes(self):
        for name in seed.DRIVER_FILES:
            (self.recording / seed.CACHE / name).unlink()
        self.assertEqual(self.stage(portable_only=True), 1)
        self.assertFalse((self.data / seed.CACHE).exists())
        self.assertEqual((self.recipes / seed.RECIPE).read_bytes(), (self.recording / seed.LEARNED).read_bytes())

    def test_different_pack(self):
        self.pack.write_bytes(b"new pack")
        with self.assertRaisesRegex(ValueError, "shader pack"):
            self.stage(portable_only=True)
        self.assertFalse(self.data.exists())

    def test_mixed_driver(self):
        cache = self.recording / seed.CACHE / seed.DRIVER_FILES[1]
        blob = bytearray(cache.read_bytes())
        blob[20] ^= 1
        cache.write_bytes(blob)
        with self.assertRaisesRegex(ValueError, "Incompatible"):
            self.stage()
        self.assertFalse(self.data.exists())

    def test_bad_manifest(self):
        (self.recording / seed.LEARNED).write_text("{}")
        with self.assertRaisesRegex(ValueError, "pipeline recording"):
            self.stage()
        self.assertFalse(self.data.exists())

    def test_only_stable_capture_is_published(self):
        files = [p for p in self.recording.rglob("*") if p.is_file()]
        listing = f"{seed.digest(self.pack)}  shader-seeds/{self.pack.parent.name}/portable.o3ps\n"
        listing += "".join(f"{seed.digest(p)}  {p.relative_to(self.recording).as_posix()}\n" for p in files)
        dest = self.root / "captured"

        def pull(cmd, check):
            self.assertEqual(cmd[3], "pull")
            shutil.copytree(self.recording / seed.CACHE, cmd[-1])

        with patch.object(seed.subprocess, "run", side_effect=pull), patch.object(
                seed.subprocess, "check_output", side_effect=[listing, listing.replace("123_abc", "000_abc"),
                                                            listing, listing]):
            with self.assertRaisesRegex(RuntimeError, "changed"):
                seed.capture("adb", "device", dest, self.pack)
            self.assertFalse(dest.exists())
            seed.capture("adb", "device", dest, self.pack)
            self.assertEqual((dest / "shader-pack.sha256").read_text(), seed.digest(self.pack))
