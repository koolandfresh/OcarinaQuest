"""Build private Windows or Quest test inputs outside the source tree.

Match native textures against the verified RomFS. The install recipe holds
source ranges and the remaining VR edits. Custom Blender geometry, baked
maps and shader seeds remain private inputs. The two versions have their own
town files: each has its own manifest and needs its own pack.
This is not a public redistribution pack.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
from zipfile import ZipFile, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parent
HEADER = struct.Struct('<QQHHBBBBBBBhBBI')


def check(path, digest):
    with path.open('rb') as stream:
        if hashlib.file_digest(stream, 'sha256').hexdigest() != digest.lower():
            raise ValueError('Unexpected input: ' + str(path))


def recipe(data, rom, offsets):
    magic, scene, count = struct.unpack_from('<IiI', data)
    if magic != 0x314e5754 or not 0 < count < 4096:
        raise ValueError('Invalid town scene')
    start = 0
    pos = 12
    result = bytearray()
    copied = 0
    for _ in range(count):
        length = HEADER.unpack_from(data, pos)[-1]
        pos += HEADER.size
        if pos + length > len(data):
            raise ValueError('Invalid town texture')
        tex = data[pos:pos+length]
        if length >= 256:
            key = hashlib.sha256(tex).digest()
            if key not in offsets:
                offsets[key] = rom.find(tex)
            at = offsets[key]
            if at >= 0:
                result.extend(struct.pack('<iii', pos-start, at, length))
                result.extend(data[start:pos])
                start = pos + length
                copied += length
        pos += length
    if pos+4 > len(data) or not struct.unpack_from('<I', data, pos)[0]:
        raise ValueError(f'No mesh in scene {scene}')
    result.extend(struct.pack('<iii', len(data)-start, 0, 0))
    result.extend(data[start:])
    return result, copied


def build(install, dest, manifest_name='PcVrData.json'):
    if ROOT.parents[1] in dest.resolve().parents:
        raise ValueError('Choose a private output path outside the repository')
    manifest = json.loads((ROOT/manifest_name).read_text())
    rom = (install/'game/romfs.bin').read_bytes()
    offsets = {}
    copied = 0
    with ZipFile(dest, 'x', ZIP_DEFLATED, compresslevel=2) as out:
        for name, digest in manifest.items():
            src = install/'data'/name
            check(src, digest)
            if name.endswith('.twn'):
                payload, size = recipe(src.read_bytes(), rom, offsets)
                copied += size
                out.writestr(name+'.recipe', payload)
                print(name, size, flush=True)
            else:
                out.write(src, name)
        out.writestr('romfs.sha256', hashlib.sha256(rom).hexdigest())
    if not copied:
        raise ValueError('No source textures matched the cartridge')
    print('ROM texture bytes restored at install:', copied)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('install', type=Path)
    parser.add_argument('dest', type=Path)
    parser.add_argument('--quest', action='store_true', help='the Quest installer\'s inputs (QuestVrData.json)')
    args = parser.parse_args()
    build(args.install, args.dest, 'QuestVrData.json' if args.quest else 'PcVrData.json')
