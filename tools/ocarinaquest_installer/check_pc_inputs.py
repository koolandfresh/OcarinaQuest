"""Fail packaging if a legacy prebuilt game slips back into a cartridge build."""
from pathlib import Path, PurePosixPath
import json
import sys
from zipfile import ZipFile


def entries(path):
    with ZipFile(path) as z:
        names = set()
        for name in z.namelist():
            key = PurePosixPath(name)
            if (key.is_absolute() or '..' in key.parts or ':' in name or '\\' in name
                    or str(key) != name or name.casefold() in names):
                raise ValueError(f'Invalid package entry: {name}')
            names.add(name.casefold())
        return names


def validate(support, assets, compiler):
    files = entries(support)
    binaries = {name for name in files if name.endswith(('.dll', '.exe', '.bin', '.o', '.obj'))}
    if binaries != {'libc++.dll', 'libunwind.dll', 'shaderc_shared.dll'}:
        raise ValueError('Unexpected Windows runtime support binaries')
    with ZipFile(support) as z:
        args = json.loads(z.read('data/OcarinaQuest-VR.launch.json'))['arguments']
        if args[args.index('--title-plugin')+1] != '${runtime_dir}/game/triaevum_title_aot.dll':
            raise ValueError('Launch profile does not select the generated module')
    manifest = json.loads(Path(__file__).with_name('PcVrData.json').read_text())
    expected = {n.casefold()+('.recipe' if n.endswith('.twn') else '') for n in manifest}
    if entries(assets) != expected | {'romfs.sha256'}:
        raise ValueError('Unexpected VR payload. Rebuild the data pack without a game DLL.')
    tools = entries(compiler)
    for name in tools:
        if (name.endswith(('.dll', '.exe')) and not name.startswith(('llvm/', 'py/'))
                or name.endswith(('/code.bin', '/romfs.bin', '/exheader.bin'))
                or 'triaevum_title_aot.dll' in name or 'ocarinaquest_cpu.dll' in name
                or 'oot3d_whole_aot_shard_' in name):
            raise ValueError(f'Unexpected compiler input: {name}')
    required = {'compile_title.py', 'py/python.exe', 'py/capstone/lib/capstone.dll',
                'llvm/bin/x86_64-w64-mingw32-clang++.exe', 'llvm/bin/ld.lld.exe',
                'llvm/bin/x86_64-w64-windows-gnu.cfg', 'llvm/bin/mingw32-common.cfg',
                'tools/oot3d/native_a32_runtime/whole_aot_cpp.py'}
    if not required <= tools:
        raise ValueError(f'Missing compiler inputs: {required-tools}')


if __name__ == '__main__':
    validate(*sys.argv[1:])
