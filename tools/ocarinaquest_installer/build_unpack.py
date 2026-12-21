"""Build the native Windows payload decoder from the same zstd sources as Quest."""
from pathlib import Path
import argparse
import subprocess
import tempfile

here = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
for key in ('cxx', 'zstd', 'output'):
    parser.add_argument(key, type=Path)
args = parser.parse_args()
lib = args.zstd.resolve() / 'lib'
if (lib.parent/'LICENSE').read_text() != (here/'../../LICENSES/zstd-BSD-3-Clause.txt').read_text():
    raise ValueError('Verify the zstd notice before packaging')
sources = sorted((lib/'common').glob('*.c')) + sorted((lib/'decompress').glob('*.c'))
cc = [args.cxx.resolve(), '-O3', '-DNDEBUG', '-DZSTD_DISABLE_ASM', '-I', lib]
with tempfile.TemporaryDirectory() as tmp:
    subprocess.run([*cc, '-x', 'c', '-c', *sources], check=True, cwd=tmp)
    subprocess.run([*cc, '-std=c++20', '-static', '-shared', '-s', '-Wl,--no-insert-timestamp',
                    here/'pack_streams.cpp', *sorted(Path(tmp).glob('*.o')),
                    '-o', args.output.resolve()], check=True, cwd=tmp)
