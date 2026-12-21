"""Enforce the complete self-contained PC VR distribution budget."""
from pathlib import Path
import subprocess
import sys


def check(folder):
    exe = folder/'OcarinaQuest Installer.exe'
    size = sum(f.stat().st_size for f in folder.rglob('*') if f.is_file())
    print(f'PC VR installer: {exe.stat().st_size:,} bytes. Complete folder: {size:,} bytes.')
    if size >= 250_000_000:
        raise ValueError('PC VR installer must stay below 250 MB, including sidecars and notices')
    subprocess.run([exe.resolve(), '--check-payloads'], check=True, timeout=120)


if __name__ == '__main__':
    check(Path(sys.argv[1]))
