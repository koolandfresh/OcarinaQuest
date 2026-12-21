"""Compress validated installer inputs. Verify every part with the Windows decoder."""
from compression import zstd
import ctypes
import hashlib
import io
from pathlib import Path
import struct
import sys
import zipfile

# Header matches PcInstall.OpenPayload. The hash covers the original bytes.
HEADER = struct.Struct('<4sII32s')
MAGIC = b'OQP1'
LIMIT = 1 << 30


def stored(archive, skip=None):
    stream = io.BytesIO()
    with zipfile.ZipFile(stream, 'w', zipfile.ZIP_STORED) as out:
        for name in sorted(archive.namelist()):
            if name != skip:
                out.writestr(zipfile.ZipInfo(name), archive.read(name))
    return stream.getvalue()


def pack(codec, path, data, shaders=False):
    if not 0 < len(data) <= LIMIT:
        raise ValueError(f'Invalid input size for {path}')
    digest = hashlib.sha256(data).digest()
    buf = ctypes.create_string_buffer(len(data)+(len(data)//3+65536 if shaders else 0))

    def matches(frame, filtered):
        return (codec.oq_unpack(frame, len(frame), buf, len(data), filtered) == 1
                and hashlib.sha256(memoryview(buf)[:len(data)]).digest() == digest)

    # Reuse an intermediate only if the actual decoder still restores the full input.
    if path.exists() and HEADER.size < path.stat().st_size < 250_000_000:
        with path.open('rb') as f:
            magic, size, filtered, previous = HEADER.unpack(f.read(HEADER.size))
            if (magic == MAGIC and size == len(data) and previous == digest and
                    bool(filtered) == shaders and filtered <= LIMIT and matches(f.read(), filtered)):
                print('Verified', path.name, path.stat().st_size, flush=True)
                return

    filtered = 0
    if shaders:
        filtered = codec.oq_filter(data, len(data), buf, len(buf))
        if not 0 < filtered <= LIMIT:
            raise ValueError(f'Shader filter failed for {path}')
    frame = zstd.compress(buf[:filtered] if filtered else data, options={
        zstd.CompressionParameter.compression_level: 19,
        zstd.CompressionParameter.window_log: 27,
    })
    if not matches(frame, filtered):
        raise ValueError(f'Compression round trip failed for {path}')
    temp = path.with_suffix('.tmp')
    temp.write_bytes(HEADER.pack(MAGIC, len(data), filtered, digest) + frame)
    temp.replace(path)
    print('Packed', path.name, len(data), '->', path.stat().st_size, flush=True)


def main(decoder, dest, runtime, assets, compiler):
    codec = ctypes.CDLL(str(decoder.resolve()))
    dest.mkdir(exist_ok=True, parents=True)
    pack(codec, dest/'runtime.oqp', runtime.read_bytes(), True)
    with zipfile.ZipFile(assets) as z:
        seed, = [name for name in z.namelist() if name.endswith('.o3ps')]
        pack(codec, dest/'shader.oqp', z.read(seed), True)
        pack(codec, dest/'data.oqp', stored(z, seed))
    with zipfile.ZipFile(compiler) as z:
        pack(codec, dest/'compiler.oqp', stored(z))


if __name__ == '__main__':
    main(*map(Path, sys.argv[1:]))
