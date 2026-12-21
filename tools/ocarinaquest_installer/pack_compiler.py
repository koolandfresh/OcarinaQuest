"""Prepare the offline tools. No cartridge, title DLL or generated sources are inputs."""
import argparse
import hashlib
import importlib.metadata
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parent
LLVM = '72dbd6e64614e3b3401998992d1bd9c8ace29e74611d71c80309ea71c3fb26f9'
PYTHON = 'a6999bcbcbe56f937159ef79c2630260eca99f65f7860bc5cd20430324079a44'


def bundle(llvm, python, headers, dest):
    for src, expected in [(llvm, LLVM), (python, PYTHON)]:
        with src.open('rb') as f:
            if hashlib.file_digest(f, 'sha256').hexdigest() != expected:
                raise ValueError(f'Unexpected toolchain archive: {src}')
    with ZipFile(dest, 'x', ZIP_DEFLATED, compresslevel=2) as out:
        with ZipFile(python) as py:
            for n in py.namelist():
                if not n.endswith('.cat'):
                    out.writestr('py/' + n, py.read(n))
        decoder = importlib.metadata.distribution('capstone')
        if decoder.version != '5.0.9':
            raise ValueError('Install capstone==5.0.9 for Windows x64')
        for entry in decoder.files:
            if entry.parts[0] == 'capstone' and entry.suffix in ('.py', '.dll'):
                out.write(entry.locate(), 'py/'+entry.as_posix())
            elif entry.name == 'LICENSE.TXT':
                out.write(entry.locate(), 'py/capstone/LICENSE.TXT')
        with ZipFile(llvm) as c:
            for n in c.namelist():
                name = n.partition('/')[2]
                if n.endswith('/'):
                    continue
                if (name.startswith(('include/', 'x86_64-w64-mingw32/', 'lib/clang/22/include/',
                                     'lib/clang/22/lib/windows/', 'share/'))
                        or (name.startswith('bin/') and name.endswith('.cfg'))
                        or name in ('bin/x86_64-w64-mingw32-clang++.exe', 'bin/clang-22.exe',
                                    'bin/ld.lld.exe', 'bin/libc++.dll', 'bin/libunwind.dll',
                                    'bin/libwinpthread-1.dll', 'bin/libclang-cpp.dll', 'bin/libLLVM-22.dll')
                        or 'LICENSE' in name.upper() or 'COPYING' in name.upper()):
                    out.writestr('llvm/' + name, c.read(n))
        out.write(headers/'share/nlohmann-json/copyright', 'json-license.txt')
        for src in sorted((headers/'include/nlohmann').rglob('*.hpp')):
            out.write(src, src.relative_to(headers))
        out.write(ROOT/'compile_title.py', 'compile_title.py')
        for directory, patterns in [
            ('native_a32_runtime', [
                'generate_aot.py', 'generate_whole_aot.py', 'whole_aot_*.py',
                'whole_aot_functions.json', 'whole_aot_observed_sites.json', 'runtime_discovered_entries.csv',
                'upstream/analysis/*.csv', 'upstream/src/oot3d_pack/*.py',
                'oot3d_aot_architectural_state.h', 'oot3d_native_a32_vfp_fast.h',
                'oot3d_native_a32_vfp_ops.h', 'oot3d_native_a32_vfp_ops.cpp', 'upstream/recomp/a32_runtime.h',
                'upstream/recomp/a32_vfp*.h', 'upstream/recomp/a32_vfp*.cpp']),
            ('native_game_runtime', [
                'oot3d_native_a32_memory.h', 'oot3d_native_a32_memory.cpp',
                'oot3d_native_a32_memory_bus_defaults.cpp', 'oot3d_native_whole_aot_runtime.h',
                'triaevum_title_aot_abi.h', 'triaevum_title_whole_aot_abi.h',
                'triaevum_title_whole_aot_plugin.cpp'])]:
            base = ROOT.parent/'oot3d'/directory
            for pattern in patterns:
                for src in sorted(base.glob(pattern)):
                    out.write(src, 'tools/oot3d/'+directory+'/'+src.relative_to(base).as_posix())


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('llvm', 'python', 'headers', 'dest'):
        parser.add_argument(arg, type=Path)
    bundle(**vars(parser.parse_args()))
