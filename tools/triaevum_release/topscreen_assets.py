"""Prepare the TopScreen data folder: the texture override pack and the
optional HD UI atlas. Never executable patches.

The texture override pack carries no texture: the runtime composes the HUD
sheet from the game's own RomFS textures and its own drawings. No font pack is
installed: the runtime draws its sharper font from the RomFS font itself. The
HD UI atlas (by chubbycubby) is not in the package: it comes from the user's
prepared HD UI texture pack (ui_texture_pack.py), when the user has obtained
it.
"""

from __future__ import annotations

import hashlib
import struct
import sys
from pathlib import Path
from typing import Callable

try:
    from .bundle_paths import distribution_root
    from .common import atomic_write_bytes, atomic_write_json, load_json_object, sha256_file
except ImportError:
    from bundle_paths import distribution_root
    from common import atomic_write_bytes, atomic_write_json, load_json_object, sha256_file

# The pack builders live under tools/oot3d; the release tools also run as plain
# modules from their own directory (the unittest suite), without the repository
# root on the path.
if str(distribution_root()) not in sys.path:
    sys.path.insert(0, str(distribution_root()))

from tools.oot3d.decomp_support.scripts.build_topscreen_texture_override_pack import build_texture_pack  # noqa: E402


# 2: SingleScreen 3.0 UI atlas, native localized labels (2.1.1 ones retired).
# 3: SingleScreen 3.0 HD UI atlas.
# 4: SingleScreen 3.0 is the only source; TopScreen 2.1.1 is retired.
# 5: the low-resolution assets come from the package.
# 6: the HD UI atlas comes from the HD UI texture pack.
# 7: the runtime composes the HUD sheet; no SingleScreen atlas or Link animations are installed.
IMPORT_VERSION = 7
TITLE = "The Legend of Zelda: Ocarina of Time 3D"
# Font files of earlier preparations beside the texture pack. The runtime does
# not read them; a preparation removes them.
RETIRED_FONT_FILES = ("font_coverage.zip", "fonts_import.json")
# The HD UI sheet of the texture pack's author, an emulator texture
# replacement. It also draws elements the composed sheet lacks (SELECT/START,
# ZL/ZR labels). The runtime uses it in place of the sheet it composes.
UI_ATLAS_HD = "ui_atlas_hd.png"


def checked_ui_atlas_hd(path: Path) -> bytes:
    """The HD UI atlas: a PNG with the HUD sheet's 2:1 aspect, data only."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n" or data[12:16] != b"IHDR":
        raise ValueError(f"The HD UI atlas is not a PNG: {path}")
    width, height = struct.unpack(">II", data[16:24])
    if width < 512 or width % 512 != 0 or width != height * 2:
        raise ValueError(f"The HD UI atlas has unexpected dimensions {width}x{height}")
    return data


def topscreen_ui_atlas_hd(pack: Path | None) -> Path | None:
    """The imported HD UI atlas beside a prepared texture pack."""
    if pack is None:
        return None
    candidate = pack.parent / UI_ATLAS_HD
    return candidate if candidate.is_file() else None


def prepare_topscreen_assets(*, data_root: Path, recipe: dict,
                             ui_atlas_hd: Path | None = None,
                             report: Callable[[str, str], None] = lambda *_: None) -> Path | None:
    """The TopScreen texture override pack (empty: the runtime composes the HUD
    sheet) and, from the prepared HD UI texture pack, the HD UI atlas beside
    it."""
    if recipe.get("title") != TITLE:
        return None  # Other titles do not inherit OOT3D UI assets.
    hd_atlas_sha256 = sha256_file(ui_atlas_hd) if ui_atlas_hd is not None else None
    identity = {"import_version": IMPORT_VERSION,
                "ui_atlas_hd_sha256": hd_atlas_sha256,
                "romfs_sha256": recipe["inputs"]["romfs"]["sha256"]}
    key = hashlib.sha256(repr(sorted(identity.items())).encode("ascii")).hexdigest()
    directory = data_root / "mods" / "topscreen" / key
    pack = directory / "atlas_overrides.o3tu"
    atlas_hd = directory / UI_ATLAS_HD
    receipt_path = directory / "import.json"
    textures_valid = False
    if pack.is_file() and receipt_path.is_file():
        receipt = load_json_object(receipt_path)
        textures_valid = (receipt.get("source") == identity and
                          receipt.get("pack_sha256") == sha256_file(pack) and
                          (hd_atlas_sha256 is None or
                           (atlas_hd.is_file() and sha256_file(atlas_hd) == hd_atlas_sha256)))
    for name in RETIRED_FONT_FILES:
        (directory / name).unlink(missing_ok=True)
    if textures_valid:
        return pack

    directory.mkdir(parents=True, exist_ok=True)
    report("topscreen", "Preparing the TopScreen data folder...")
    atomic_write_bytes(pack, build_texture_pack())
    receipt = {"source": identity, "pack_sha256": sha256_file(pack)}
    if ui_atlas_hd is not None:
        report("topscreen", "Installing the HD UI atlas from the HD UI texture pack...")
        atomic_write_bytes(atlas_hd, checked_ui_atlas_hd(ui_atlas_hd))
        receipt["ui_atlas_hd_attribution"] = "chubbycubby, OoT3D Vanilla UI/HUD"
    else:
        atlas_hd.unlink(missing_ok=True)
    atomic_write_json(receipt_path, receipt)
    return pack
