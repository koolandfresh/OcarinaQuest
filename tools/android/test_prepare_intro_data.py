import json
from pathlib import Path
import tempfile
import unittest
from prepare_intro_data import contained, prepare


class IntroDataTests(unittest.TestCase):
    def fixture(self, root):
        source = root / "install"
        source.mkdir()
        (source / "resources").mkdir()
        (source / "resources/test.txt").write_text("synthetic test resource")
        for name in ("code.bin", "exheader.bin", "romfs.bin", "do-not-copy.sav"):
            (source / name).write_bytes(b"test fixture, not game data")
        (source / "manifest.json").write_text(json.dumps({"source": {
            "code_bin_path": "code.bin", "exheader_path": "exheader.bin",
            "romfs_image_path": "romfs.bin"}}))
        profile = source / "launch.json"
        profile.write_text(json.dumps({"arguments": [
            "--title-plugin", "/old/desktop/title.so",
            "--a32-process-manifest", "${profile_dir}/manifest.json",
            "--resource-root", "${profile_dir}/resources"]}))
        return source, profile

    def test_only_required_inputs_and_fresh_boot(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, profile = self.fixture(root)
            output = root / "stage"
            prepare(source, profile, output)
            result = json.loads((output / "TriAevum.android.launch.json").read_text())
            self.assertNotIn("--title-plugin", result["arguments"])
            self.assertNotIn("--load-state", result["arguments"])
            arguments = result["arguments"]
            self.assertEqual(arguments[arguments.index("--gameplay-timing") + 1], "native30_interpolated")
            self.assertEqual(arguments[arguments.index("--presentation-rate") + 1], "60")
            self.assertEqual(arguments[arguments.index("--input-admission") + 1], "auto")
            self.assertEqual(arguments[arguments.index("--initialize-config") + 1], "product")
            # The runtime writes the product defaults; staging leaves no config.
            self.assertFalse((output / "data/config/TriAevum.android.json").exists())
            self.assertIn("--renderer-cache-directory", result["arguments"])
            self.assertFalse(any(arg.startswith("--screenshot") for arg in result["arguments"]))
            self.assertFalse((output / "do-not-copy.sav").exists())
            self.assertEqual((output / "code.bin").read_bytes(), (source / "code.bin").read_bytes())
            with self.assertRaises(FileExistsError):
                prepare(source, profile, output)

    def test_portable_shaders_relocate_but_desktop_driver_cache_does_not(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, profile = self.fixture(root)
            (source / "portable.o3ps").write_bytes(b"opaque pack fixture")
            cache = source / "desktop-cache"
            cache.mkdir()
            (cache / "nri_pipeline_cache.bin").write_bytes(b"wrong GPU")
            data = json.loads(profile.read_text())
            data["arguments"] += ["--pica-aot-shader-pack", "${profile_dir}/portable.o3ps",
                                  "--renderer-cache-directory", "${profile_dir}/desktop-cache"]
            profile.write_text(json.dumps(data))
            output = root / "stage"
            prepare(source, profile, output, capture=True)
            args = json.loads((output / "TriAevum.android.launch.json").read_text())["arguments"]
            self.assertEqual(args[args.index("--pica-aot-shader-pack") + 1], "${profile_dir}/portable.o3ps")
            self.assertEqual(args[args.index("--renderer-cache-directory") + 1], "${profile_dir}/data/cache/renderer")
            self.assertEqual((output / "portable.o3ps").read_bytes(), b"opaque pack fixture")
            self.assertFalse((output / "desktop-cache").exists())
            self.assertIn("--screenshot-sequence", args)

    def test_older_installation_topscreen_files_are_not_staged(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, profile = self.fixture(root)
            folder = source / "data/mods/topscreen/key"
            folder.mkdir(parents=True)
            (folder / "atlas_overrides.o3tu").write_bytes(b"O3TU older pack with a texture")
            (folder / "font_coverage.zip").write_bytes(b"font fixture")
            (folder / "animations.zar").write_bytes(b"older animations")
            (folder / "import.json").write_text("{}")
            retired = source / "resources/topscreen/singlescreen-3.0"
            retired.mkdir(parents=True)
            (retired / "atlas.ctxb").write_bytes(b"older atlas")
            retired_font = source / "resources/topscreen/singlescreen-3.1"
            retired_font.mkdir()
            (retired_font / "ltn16.qbf").write_bytes(b"older font")
            data = json.loads(profile.read_text())
            data["arguments"] += ["--topscreen-texture-overrides",
                                  "${profile_dir}/data/mods/topscreen/key/atlas_overrides.o3tu",
                                  "--topscreen-link-animations",
                                  "${profile_dir}/data/mods/topscreen/key/animations.zar"]
            profile.write_text(json.dumps(data))
            output = root / "stage"
            prepare(source, profile, output)
            args = json.loads((output / "TriAevum.android.launch.json").read_text())["arguments"]
            self.assertNotIn("--topscreen-link-animations", args)
            self.assertEqual(args[args.index("--topscreen-texture-overrides") + 1],
                             "${profile_dir}/data/mods/topscreen/key/atlas_overrides.o3tu")
            # The staged pack is the empty O3TU v2 pack, not the installation's.
            self.assertEqual((output / "data/mods/topscreen/key/atlas_overrides.o3tu").read_bytes(),
                             b"O3TU\x02\0\0\0\0\0\0\0\0\0\0\0")
            self.assertEqual(sorted(path.name for path in (output / "data/mods/topscreen/key").iterdir()),
                             ["atlas_overrides.o3tu"])
            self.assertFalse((output / "resources/topscreen").exists())
            self.assertFalse([path for path in output.rglob("*") if path.suffix in (".zar", ".ctxb", ".qbf", ".zip")])

    def pack_fixture(self, root, extra=()):
        source, profile = self.fixture(root)
        seed = source / "data/shader-seeds/key"
        seed.mkdir(parents=True)
        (seed / "portable.o3ps").write_bytes(b"opaque pack fixture")
        data = json.loads(profile.read_text())
        data["arguments"] += ["--pica-aot-shader-pack", "${profile_dir}/data/shader-seeds/key/portable.o3ps", *extra]
        profile.write_text(json.dumps(data))
        return source, profile

    def test_quest_recording_replaces_stale_recipes_only_in_stage(self):
        from test_quest_shader_seed import recording_fixture
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, profile = self.pack_fixture(root, ["--vr"])
            folder = Path("data/shader-seeds/key")
            recipe = folder / "pipelines-quest.json"
            (source / recipe).write_text("stale")
            recording = recording_fixture(root, source / folder / "portable.o3ps")
            output = root / "stage"
            prepare(source, profile, output, quest_recording=recording)
            self.assertEqual((source / recipe).read_text(), "stale")
            self.assertEqual(json.loads((output / recipe).read_text())["pipeline_count"], 1)
            self.assertTrue((output / "data/cache/renderer/pipeline_cache.bin").exists())
            self.assertFalse((output / "data/cache/renderer/vertex-programs-used.txt").exists())

    def test_pipeline_recipes_go_beside_the_staged_pack(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, profile = self.pack_fixture(root)
            (source / "forge/shader-corpus").mkdir(parents=True)
            (source / "forge/shader-corpus/pipelines-0.json").write_text('{"pipelines": []}')
            (source / "forge/shader-corpus/pipelines-1.json").write_text("other profile")
            prepare(source, profile, root / "stage")
            staged = root / "stage/data/shader-seeds/key"
            self.assertEqual((staged / "pipelines-0.json").read_text(), '{"pipelines": []}')
            # Every list: VR's pipelines are in the second
            self.assertEqual((staged / "pipelines-1.json").read_text(), "other profile")
            self.assertFalse((root / "stage/forge").exists())
            args = json.loads((root / "stage/TriAevum.android.launch.json").read_text())["arguments"]
            self.assertNotIn("--pica-pipeline-manifest", args)

    def test_named_pipeline_manifest_goes_with_the_lists(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, profile = self.pack_fixture(root, ["--pica-pipeline-manifest", "${profile_dir}/chosen.json"])
            (source / "chosen.json").write_text("chosen")
            (source / "data/shader-seeds/key/pipelines-0.json").write_text("beside")
            prepare(source, profile, root / "stage")
            self.assertEqual((root / "stage/data/shader-seeds/key/pipelines-0.json").read_text(), "beside")
            self.assertEqual((root / "stage/data/shader-seeds/key/pipelines-named.json").read_text(), "chosen")

    def test_lists_beside_the_pack_win_and_the_corpus_fills_the_rest(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, profile = self.pack_fixture(root)
            (source / "data/shader-seeds/key/pipelines-0.json").write_text("beside")
            (source / "forge/shader-corpus").mkdir(parents=True)
            (source / "forge/shader-corpus/pipelines-0.json").write_text("corpus")
            (source / "forge/shader-corpus/pipelines-1.json").write_text("corpus too")
            prepare(source, profile, root / "stage")
            self.assertEqual((root / "stage/data/shader-seeds/key/pipelines-0.json").read_text(), "beside")
            # With list 0 alone beside the pack, VR's list 1 must still come from the corpus
            self.assertEqual((root / "stage/data/shader-seeds/key/pipelines-1.json").read_text(), "corpus too")

    def test_no_recipes_stages_the_pack_alone(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, profile = self.pack_fixture(root)
            prepare(source, profile, root / "stage")
            self.assertTrue((root / "stage/data/shader-seeds/key/portable.o3ps").is_file())
            self.assertFalse((root / "stage/data/shader-seeds/key/pipelines-0.json").exists())

    def test_runtime_dir_placeholders_resolve_to_the_installation_root(self):
        with tempfile.TemporaryDirectory() as temp:
            install, profile = self.fixture(Path(temp))
            data = json.loads(profile.read_text(encoding="utf-8"))
            data["arguments"] = [a.replace("${profile_dir}", "${runtime_dir}") for a in data["arguments"]]
            profile.write_text(json.dumps(data), encoding="utf-8")
            out = Path(temp) / "stage"
            prepare(install, profile, out)
            args = json.loads((out / "TriAevum.android.launch.json").read_text(encoding="utf-8"))["arguments"]
            self.assertEqual(args[args.index("--a32-process-manifest") + 1], "${profile_dir}/manifest.json")

    def test_portable_pack_must_remain_inside_installation(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, profile = self.fixture(root)
            data = json.loads(profile.read_text())
            data["arguments"] += ["--pica-aot-shader-pack", "${profile_dir}/../outside.o3ps"]
            profile.write_text(json.dumps(data))
            with self.assertRaises(ValueError):
                prepare(source, profile, root / "stage")
            self.assertFalse((root / "stage").exists())

    def test_rejects_manifest_escape_before_creating_output(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source, profile = self.fixture(root)
            manifest = source / "manifest.json"
            data = json.loads(manifest.read_text())
            data["source"]["romfs_image_path"] = "../external.bin"
            manifest.write_text(json.dumps(data))
            with self.assertRaises(ValueError):
                prepare(source, profile, root / "stage")
            self.assertFalse((root / "stage").exists())

    def test_refuses_staging_inside_installation(self):
        with tempfile.TemporaryDirectory() as temporary:
            source, profile = self.fixture(Path(temporary))
            with self.assertRaises(ValueError):
                prepare(source, profile, source / "stage")

    def test_containment(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self.assertEqual(contained(root, root / "child"), (root / "child").resolve())
            with self.assertRaises(ValueError):
                contained(root, root / ".." / "outside")


if __name__ == "__main__":
    unittest.main()
