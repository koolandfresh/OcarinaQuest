import json
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from topscreen_assets import (IMPORT_VERSION, RETIRED_FONT_FILES, TITLE, checked_ui_atlas_hd,
                              prepare_topscreen_assets, topscreen_ui_atlas_hd)
from tools.oot3d.decomp_support.scripts.build_topscreen_texture_override_pack import (
    build_texture_pack,
)

EMPTY_PACK = b"O3TU" + struct.pack("<III", 2, 0, 0)


class TopScreenAssetsTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.data = self.root / "data"
        self.recipe = {"title": TITLE, "inputs": {"romfs": {"sha256": "a" * 64}}}

    def prepare(self, ui_atlas_hd=None, report=lambda *_: None):
        return prepare_topscreen_assets(data_root=self.data, recipe=self.recipe, ui_atlas_hd=ui_atlas_hd,
                                        report=report)

    @staticmethod
    def png_header(width, height):
        return (b"\x89PNG\r\n\x1a\n" + struct.pack(">I", 13) + b"IHDR" +
                struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0) + b"fixture")

    def hd_atlas(self, width=4096, height=2048):
        path = self.root / "pack" / "tex1_512x256_1FAF9B5B2ADF6038_13_mip0.png"
        path.parent.mkdir(exist_ok=True)
        path.write_bytes(self.png_header(width, height))
        return path

    def test_empty_pack_installs_without_network_or_font(self):
        with patch("verified_download.urllib.request.urlopen") as network:
            pack = self.prepare()
            network.assert_not_called()
        # The pack carries no texture, and nothing else is installed beside it: the runtime draws
        # its sharper font from the RomFS font, so no font file is prepared.
        self.assertEqual(pack.read_bytes(), EMPTY_PACK)
        self.assertEqual(sorted(path.name for path in pack.parent.iterdir()), ["atlas_overrides.o3tu", "import.json"])
        # The HD UI atlas needs the user's HD UI texture pack.
        self.assertIsNone(topscreen_ui_atlas_hd(pack))
        receipt = json.loads((pack.parent / "import.json").read_text())
        self.assertEqual(receipt["source"], {"import_version": IMPORT_VERSION, "ui_atlas_hd_sha256": None,
                                             "romfs_sha256": "a" * 64})
        self.assertEqual(sorted(receipt), ["pack_sha256", "source"])
        with patch("topscreen_assets.build_texture_pack") as build:
            self.assertEqual(self.prepare(), pack)
            build.assert_not_called()

    def test_font_files_of_an_earlier_preparation_are_removed(self):
        pack = self.prepare()
        for name in RETIRED_FONT_FILES:
            (pack.parent / name).write_bytes(b"earlier font fixture")
        self.assertEqual(self.prepare(), pack)
        self.assertEqual(sorted(path.name for path in pack.parent.iterdir()), ["atlas_overrides.o3tu", "import.json"])

    def test_tampered_installed_pack_is_written_again(self):
        pack = self.prepare()
        pack.write_bytes(b"O3TU tampered")
        self.assertEqual(self.prepare(), pack)
        self.assertEqual(pack.read_bytes(), EMPTY_PACK)

    def test_texture_pack_atlas_becomes_the_hd_ui_atlas(self):
        messages = []
        native = self.prepare()
        pack = self.prepare(ui_atlas_hd=self.hd_atlas(), report=lambda _, text: messages.append(text))
        self.assertNotEqual(native, pack)
        self.assertEqual(topscreen_ui_atlas_hd(pack).read_bytes(), self.png_header(4096, 2048))
        self.assertTrue(any("HD UI texture pack" in text for text in messages))
        # A changed atlas in the pack is installed again.
        changed = self.prepare(ui_atlas_hd=self.hd_atlas(2048, 1024))
        self.assertEqual(topscreen_ui_atlas_hd(changed).read_bytes(), self.png_header(2048, 1024))

    def test_new_import_version_is_reprepared(self):
        with patch("topscreen_assets.build_texture_pack", return_value=b"O3TU fixture") as build:
            self.prepare()
            with patch("topscreen_assets.IMPORT_VERSION", 99):
                self.prepare()
            self.assertEqual(build.call_count, 2)

    def test_hd_ui_atlas_must_be_a_two_to_one_png(self):
        for name, atlas in (("square", self.png_header(2048, 2048)), ("odd", self.png_header(4000, 2000)),
                            ("text", b"not a png at all, padded to the IHDR length")):
            path = self.root / f"{name}.png"
            path.write_bytes(atlas)
            with self.subTest(name), self.assertRaises(ValueError):
                checked_ui_atlas_hd(path)
        path = self.root / "native.png"
        path.write_bytes(self.png_header(512, 256))
        self.assertEqual(checked_ui_atlas_hd(path), self.png_header(512, 256))

    def test_other_title_does_not_install_oot3d_assets(self):
        self.assertIsNone(prepare_topscreen_assets(data_root=self.data, recipe={"title": "Another title"}))
        self.assertFalse(self.data.exists())

    def test_builder_writes_the_empty_pack(self):
        # Forge's install, Switch staging and Android staging: the same 16 bytes.
        self.assertEqual(build_texture_pack(), EMPTY_PACK)
        self.assertEqual(len(EMPTY_PACK), 16)


if __name__ == "__main__":
    unittest.main()
