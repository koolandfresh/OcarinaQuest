#!/usr/bin/env python3
"""Packs title.kit: what the headset needs to build the game module, without any game data.

    python3 make_kit.py --tree <repository> --python <CPython for Android, prefix folder>
        --capstone <Capstone source> --zig <zig for aarch64-linux> --ndk <Android NDK r29>
        --nlohmann <nlohmann/json source> --stage <folder to create> --out <folder for title.kit>
        [--profile <title.profdata> [--profile-sources <list>]]

Contents: python/ (standard library and the Capstone binding), translator/ (scripts and address tables),
project/ (support sources and headers), sysroot/ (Android headers and link stubs), zig/lib/,
build/ (title_build.py, flags.json, optional title.profdata) and LICENSES/.

Writes title.kit and title.id. The id covers everything that changes the built module; title_build.py is
not part of it. The id is also printed.
"""
import argparse
import hashlib
import json
import os
import shutil
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
API = 29
ZIG_VERSION = "0.17.0"
PYTHON_SKIP_DIRS = {"test", "idlelib", "tkinter", "turtledemo", "ensurepip", "__pycache__", "site-packages",
                    "sqlite3"}
PYTHON_SKIP_PREFIX = ("_test", "_ctypes_test", "_xxtestfuzz", "xxlimited", "xxsubtype", "_ssl.", "_hashlib.",
                      "_sqlite3.", "config-3.14")
# The C libraries of other platforms are left out; libunwind is built from its source at the first link.
ZIG_KEEP = {"c", "compiler", "compiler_rt", "include", "std", "zig.h", "c.zig", "compiler_rt.zig", "ubsan_rt.zig",
            "fuzzer.zig", "libunwind"}
RUNTIME = "tools/oot3d/native_a32_runtime"
HOST = "tools/oot3d/native_game_runtime"
TRANSLATOR = [f"{RUNTIME}/{name}" for name in (
    "generate_aot.py", "generate_whole_aot.py", "generate_whole_aot_cpp.py", "whole_aot_cpp.py",
    "whole_aot_memory_regions.py", "whole_aot_optimization_ir.py", "whole_aot_program.py", "whole_aot_thumb.py",
    "upstream/src/oot3d_pack/a32_cpp_aot.py", "upstream/src/oot3d_pack/arm_decode.py",
    "upstream/src/oot3d_pack/arm_ir.py", "upstream/src/oot3d_pack/arm_lift.py",
    "upstream/src/oot3d_pack/arm_softfloat.py", "upstream/src/oot3d_pack/arm_softfloat64.py",
    # Address tables.
    "runtime_discovered_entries.csv", "whole_aot_functions.json", "whole_aot_observed_sites.json",
    "upstream/analysis/codebin_callable_boundary_residue_audit_166.csv",
    "upstream/analysis/codebin_function_inventory.csv")] + ["tools/oot3d/operational_inputs.json"]
# The wrapper takes the flags of the generated sources; the support library is built without their defines.
SUPPORT = [
    {"src": f"{HOST}/triaevum_title_whole_aot_plugin.cpp", "flags": "shard_flags"},
    {"src": f"{HOST}/oot3d_native_a32_memory.cpp", "flags": "support_flags"},
    {"src": f"{HOST}/oot3d_native_a32_memory_bus_defaults.cpp", "flags": "support_flags"},
    {"src": f"{RUNTIME}/upstream/recomp/a32_vfp_binary64.cpp", "flags": "support_flags"},
    {"src": f"{RUNTIME}/oot3d_native_a32_vfp_ops.cpp", "flags": "support_flags"},
    {"src": f"{RUNTIME}/upstream/recomp/a32_vfp_transport.cpp", "flags": "support_flags"},
]
INCLUDE_DIRS = [HOST, f"{RUNTIME}/upstream", f"{RUNTIME}/upstream/recomp", RUNTIME, f"{RUNTIME}/mass_cpp"]


def flags(profile, sources=None):
    spec = {
        "target": f"aarch64-linux-android.{API}",
        "api": API,
        "zig": ZIG_VERSION,
        "module_name": "libtriaevum_title_aot.so",
        "memory_scale": 1.4 if profile else 1.0,
        # The libc++ headers are given with -I so that they are searched before the C library's.
        "common_flags": ["-mcpu=cortex_a78c", "-nostdinc++", "-I{kit}/sysroot/usr/include/c++/v1", "-DANDROID",
                         "-fdata-sections", "-ffunction-sections", "-funwind-tables", "-fstack-protector-strong",
                         "-D_FORTIFY_SOURCE=2", "-Wformat", "-Werror=format-security", "-DNDEBUG", "-std=gnu++20",
                         "-fPIC", "-fvisibility=hidden", "-fvisibility-inlines-hidden", "-O2", "-ffp-model=strict",
                         "-g0"],
        "shard_flags": ["-DOOT3D_NATIVE_GENERATED_WHOLE_AOT=1", "-Dtriaevum_android_title_EXPORTS"],
        "support_flags": [],
        "include_flags": ["-I{gen}"] + [f"-I{{kit}}/project/{d}" for d in INCLUDE_DIRS]
                         + ["-I{kit}/project/nlohmann_json/include"],
        "support_sources": SUPPORT,
        "common_link_flags": ["-mcpu=cortex_a78c"],
        "link_flags": ["-Wl,--no-undefined", "-Wl,--gc-sections", "-Wl,-z,max-page-size=16384",
                       "-Wl,--build-id=sha1", "-lc++_shared", "-lunwind", "-lm", "-ldl"],
    }
    if profile:
        # Functions local to a file are named by the file alone, because the kit's folder differs on every device.
        spec["profile_flags"] = ["-fprofile-use={kit}/build/title.profdata", "-mllvm", "-pgso=false",
                                 "-mllvm", "-static-func-full-module-prefix=false",
                                 "-Wno-profile-instr-unprofiled", "-Wno-profile-instr-out-of-date",
                                 "-Wno-profile-instr-missing"]
        # The sources compiled with the profile; without a list, all of them.
        spec["profile_sources"] = sources
    return spec


class Kit:
    def __init__(self, stage):
        self.stage = Path(stage)
        if self.stage.exists():
            raise SystemExit(f"make_kit: {self.stage} already exists; name a new folder")
        self.stage.mkdir(parents=True)

    def write(self, name, data):
        path = self.stage / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def text(self, src, name):
        self.write(name, Path(src).read_bytes().replace(b"\r\n", b"\n"))

    def copy(self, src, name):
        self.write(name, Path(src).read_bytes())

    def tree(self, root, name, skip=lambda rel: False):
        for folder, dirs, files in os.walk(root):
            rel = Path(folder).relative_to(root)
            dirs[:] = sorted(d for d in dirs if not skip(rel / d))
            for f in sorted(files):
                if not skip(rel / f):
                    self.copy(Path(folder) / f, f"{name}/{(rel / f).as_posix()}")

    def files(self):
        return sorted((p.relative_to(self.stage).as_posix(), p) for p in self.stage.rglob("*") if p.is_file())


def kit_id(kit):
    h = hashlib.sha256(f"zig {ZIG_VERSION}\n".encode())
    for name, path in kit.files():
        if name.startswith(("translator/", "project/", "sysroot/")) or name in ("build/flags.json",
                                                                              "build/title.profdata"):
            h.update(f"{name}\0{hashlib.sha256(path.read_bytes()).hexdigest()}\n".encode())
    return h.hexdigest()[:16]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    for name in ("tree", "python", "capstone", "zig", "ndk", "nlohmann", "stage", "out"):
        ap.add_argument("--" + name, required=True, type=Path)
    ap.add_argument("--profile", type=Path)
    ap.add_argument("--profile-sources", type=Path)
    a = ap.parse_args()
    toolchain = next(Path(a.ndk, "toolchains", "llvm", "prebuilt").glob("*"))
    sysroot = toolchain / "sysroot"
    kit = Kit(a.stage)

    library = a.python / "lib" / "python3.14"
    kit.tree(library, "python/lib/python3.14",
             lambda rel: bool(set(rel.parts) & PYTHON_SKIP_DIRS) or rel.name.startswith(PYTHON_SKIP_PREFIX))
    kit.tree(a.capstone / "bindings" / "python" / "capstone", "python/lib/python3.14/site-packages/capstone",
             lambda rel: rel.parts[0] in ("lib", "include") or "__pycache__" in rel.parts
             or rel.suffix in (".so", ".dylib", ".dll"))

    for name in TRANSLATOR:
        kit.text(a.tree / name, f"translator/{name}")
    for item in SUPPORT:
        kit.text(a.tree / item["src"], f"project/{item['src']}")
    # headers.txt lists kit paths; each prefix has its own origin.
    for line in (HERE / "headers.txt").read_text().split():
        if line.startswith("sysroot/"):
            kit.copy(sysroot / line[len("sysroot/"):], line)
        elif line.startswith("project/nlohmann_json/"):
            kit.copy(a.nlohmann / line[len("project/nlohmann_json/"):], line)
        else:
            kit.text(a.tree / line[len("project/"):], line)
    stubs = f"usr/lib/aarch64-linux-android/{API}"
    for name in ("crtbegin_so.o", "crtend_so.o", "libc.so", "libm.so", "libdl.so"):
        kit.copy(sysroot / stubs / name, f"sysroot/{stubs}/{name}")

    for entry in sorted((a.zig / "lib").iterdir()):
        if entry.name in ZIG_KEEP:
            (kit.tree if entry.is_dir() else kit.copy)(entry, f"zig/lib/{entry.name}")

    kit.text(HERE / "title_build.py", "build/title_build.py")
    sources = sorted(a.profile_sources.read_text().split()) if a.profile_sources else None
    kit.write("build/flags.json", (json.dumps(flags(a.profile, sources), indent=1) + "\n").encode())
    if a.profile:
        kit.copy(a.profile, "build/title.profdata")

    for src, name in ((a.zig / "LICENSE", "zig-MIT.txt"),
                      (library / "LICENSE.txt", "CPython-PSF-2.0.txt"),
                      (a.capstone / "LICENSE.TXT", "Capstone-BSD-3-Clause.txt"),
                      (a.capstone / "LICENSE_LLVM.TXT", "Capstone-LLVM-parts.txt"),
                      (a.nlohmann / "LICENSE.MIT", "nlohmann-json-MIT.txt"),
                      (sysroot / "NOTICE", "Android-NDK-sysroot-NOTICE.txt"),
                      (toolchain / "NOTICE", "Android-NDK-toolchain-NOTICE.txt"),
                      (a.tree / "LICENSE", "OcarinaQuest-TriAevum-GPL-3.0.txt")):
        kit.copy(src, f"LICENSES/{name}")

    a.out.mkdir(parents=True, exist_ok=True)
    partial = a.out / "title.kit.partial"
    with zipfile.ZipFile(partial, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name, path in kit.files():
            info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
            info.external_attr = 0o644 << 16
            z.writestr(info, path.read_bytes(), zipfile.ZIP_DEFLATED, 9)
    os.replace(partial, a.out / "title.kit")
    ident = kit_id(kit)
    (a.out / "title.id").write_bytes((ident + "\n").encode())
    print(ident)


if __name__ == "__main__":
    main()
