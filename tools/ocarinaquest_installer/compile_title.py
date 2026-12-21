"""Runs inside a fresh installer workspace, using only verified local input."""
from concurrent.futures import ThreadPoolExecutor, as_completed
import os
from pathlib import Path
import subprocess
import sys

A32 = Path('tools/oot3d/native_a32_runtime')
HOST = Path('tools/oot3d/native_game_runtime')
CXX = Path('llvm/bin/x86_64-w64-mingw32-clang++.exe').resolve()
FLAGS = ['-std=c++20', '-O2', '-DNDEBUG', '-DNOMINMAX', '-DOOT3D_NATIVE_GENERATED_WHOLE_AOT=1',
         '-ffp-contract=off', '-fno-fast-math', '-ffunction-sections', '-fdata-sections']
INCLUDES = [HOST, A32, A32/'upstream', A32/'upstream/recomp', 'include', 'src']


def translate(game):
    sys.path.insert(0, str(A32.resolve()))
    from generate_whole_aot import main
    from whole_aot_cpp import generate
    print('Analysing the game', flush=True)
    code = game/'code.bin'
    program = Path('program.json')
    if main(['--code', str(code), '--exheader', str(game/'exheader.bin'),
             '--output', str(program), '--inventory-output', 'inventory.csv']):
        raise RuntimeError('Game analysis failed')
    print('Translating game functions', flush=True)
    manifest = generate(program, A32/'whole_aot_functions.json', code, Path('src'),
                        shard_count=256, shard_strategy='balanced')
    if len(manifest['functions']) != 12439 or manifest['shard_count'] != 256:
        raise RuntimeError('Incomplete translation')


def run(args):
    subprocess.run([CXX, *args], stdin=subprocess.DEVNULL, stdout=sys.stderr, check=True)


def compile_one(source):
    run([*FLAGS, *['-I'+str(p) for p in INCLUDES], '-c', source, '-o', source.stem+'.o'])


def build():
    sources = [A32/'upstream/recomp/a32_vfp_binary64.cpp', A32/'upstream/recomp/a32_vfp_transport.cpp',
               A32/'oot3d_native_a32_vfp_ops.cpp', HOST/'oot3d_native_a32_memory.cpp',
               HOST/'oot3d_native_a32_memory_bus_defaults.cpp', HOST/'triaevum_title_whole_aot_plugin.cpp',
               *sorted(Path('src').glob('*.cpp'))]
    jobs = max(1, min(10, (os.cpu_count() or 2)-1))
    print(f'Compiling 0 of {len(sources)}', flush=True)
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        futures = [pool.submit(compile_one, src) for src in sources]
        try:
            for count, future in enumerate(as_completed(futures), 1):
                future.result()
                print(f'Compiling {count} of {len(sources)}', flush=True)
        finally:
            for task in futures:
                task.cancel()
    print('Linking game module', flush=True)
    Path('link.rsp').write_text(' '.join(src.stem+'.o' for src in sources), encoding='ascii')
    run(['-shared', '-Wl,--gc-sections,--no-insert-timestamp', '-s', '-o', 'title.dll', '@link.rsp'])


if __name__ == '__main__':
    os.chdir(Path(__file__).resolve().parent)
    translate(Path(sys.argv[1]))
    build()
