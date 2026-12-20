"""Check a compressed standalone APK against the previous GZIP/ZIP package."""
from compression import zstd
from pathlib import Path
import gzip
import hashlib
import io
import sys
import zipfile

def compare(original, release):
    if release.stat().st_size >= 300_000_000:
        raise ValueError('Standalone APK exceeds the 300 MB target')
    with zipfile.ZipFile(original) as before, zipfile.ZipFile(release) as after:
        if after.testzip() is not None:
            raise ValueError('Corrupt APK entry')
        for name in before.namelist():
            if name.startswith(('assets/setup/data/shaders/', 'lib/arm64-v8a/')):
                with before.open(name) as old, after.open(name) as new:
                    if hashlib.file_digest(old,'sha256').digest()!=hashlib.file_digest(new,'sha256').digest():
                        raise ValueError(f'Changed runtime or manifest: {name}')
        if any(name.lower().endswith(('.3ds','.cci','/code.bin','/romfs.bin','/exheader.bin','.pair'))
               for name in after.namelist()):
            raise ValueError('Unexpected game or capture file in APK')
        with gzip.open(before.open('assets/renderer.seed')) as old, \
             zstd.open(after.open('assets/renderer.seed')) as new:
            digest=hashlib.file_digest(new,'sha256').hexdigest()
            if digest!=hashlib.file_digest(old,'sha256').hexdigest():
                raise ValueError('Portable shader pack changed')
            print('Portable SHA-256',digest)
        with zipfile.ZipFile(io.BytesIO(before.read('assets/quest.seed'))) as old, \
             zipfile.ZipFile(io.BytesIO(zstd.decompress(after.read('assets/quest.seed')))) as new:
            if sorted(old.namelist())!=sorted(new.namelist()):
                raise ValueError('Cache file inventory changed')
            for name in old.namelist():
                with old.open(name) as a, new.open(name) as b:
                    if hashlib.file_digest(a,'sha256').digest()!=hashlib.file_digest(b,'sha256').digest():
                        raise ValueError(f'Changed renderer cache: {name}')
            print('Identical cache files:',len(new.namelist()))
    print('APK bytes:',original.stat().st_size,'->',release.stat().st_size)

if __name__=='__main__':
    compare(Path(sys.argv[1]), Path(sys.argv[2]))
