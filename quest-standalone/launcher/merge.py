"""Supply missing portable pipeline programs from matching Quest SPIR-V cache entries."""
import hashlib
import json
import struct
import subprocess
from pathlib import Path

lab = Path(__file__).resolve().parent
corpus = lab.parents[2] / 'OcarinaQuest-inputs/forge/shader-corpus'
cache = lab / 'quest-cache.private'
pack = corpus / 'portable.o3ps'
entry = struct.Struct('<IIQQQIIQQ')
prime = 1099511628211


def fnv(data, value=1469598103934665603):
    for byte in data:
        value = ((value ^ byte) * prime) & 0xffffffffffffffff
    return value or 1


def recovered():
    """Read the renderer-verified lighting supplement. Never substitute a similar shader."""
    blob = (lab/'skip-analysis.private/proof.o3ps').read_bytes()
    assert hashlib.sha256(blob).hexdigest() == '6caf8832999a01882aec16844a14b5ba1dde2f87c939e1a84cc87199587defc2'
    assert struct.unpack_from('<8sIIII',blob)==(b'O3PSAOT\0',1,3,83,0)
    modules = {}
    for stage, _, i, j, n, words, _, offset, check in entry.iter_unpack(blob[24:24+83*entry.size]):
        binary = blob[offset:offset+words*4]
        assert len(binary)==words*4 and binary[:4]==b'\x03\x02\x23\x07' and fnv(binary)==check
        modules[stage,i,j,n] = binary
    recipes = json.loads((corpus/'pipelines-played.json').read_text())['pipelines']
    group = [r for r in recipes if r['vertex_source']['source_id']=='0x6e2030a8fd825756']
    assert len(group)==87 and len(modules)==83
    for r in group:
        for stage,name in enumerate(('vertex_source','fragment_source','nri_fragment_source'),1):
            src=r[name]
            assert (stage,int(src['source_id'],16),int(src['secondary_hash'],16),src['source_size']) in modules
    print('Verified 87 lighting recipes against 83 modules')
    return modules


def captured(path):
    """Only consume a completed, exact pair on a later build after a match in play."""
    if not path.exists():
        return {}
    header, data = path.read_bytes().split(b'\n',1)
    tag,scene,room,n,m = header.split()
    assert tag==b'OQPAIR1' and (int(n),int(m),len(data))==(5440,5872,11312)
    result={}
    tools=Path('/root/triaevum-android-tools/android-ndk-r29/shader-tools/linux-x86_64')
    for stage,src,i,j in [(2,data[:5440],0xd66d36b769beea1d,0xd7e7ef5cab4f85cd),
                          (3,data[5440:],0xfef59a980fee5b56,0x404f1f5d45319b96)]:
        assert (fnv(src),fnv(src,prime^len(src)))==(i,j)
        binary=subprocess.check_output([tools/'glslc','-O','--target-env=vulkan1.1','-fshader-stage=frag','-','-o','-'],input=src)
        subprocess.run([tools/'spirv-val','--target-env','vulkan1.1','-'],input=binary,check=True)
        result[stage,i,j,len(src)]=binary
    print('Included captured pair from scene',int(scene),'room',int(room))
    return result


def additions():
    with pack.open('rb') as source:
        magic, version, schema, count, reserved = struct.unpack('<8sIIII', source.read(24))
        assert magic == b'O3PSAOT\0' and schema == 3
        table = source.read(count * entry.size)
    present = {(s, i, j, n) for s, _, i, j, n, *_ in entry.iter_unpack(table)}
    needed = set()
    for path in [*corpus.glob('pipelines-*.json'), cache / 'pipelines-learned.json']:
        for recipe in json.loads(path.read_text())['pipelines']:
            if not recipe['nri_fragment_available']:
                continue
            for stage, key in enumerate(('vertex_source', 'fragment_source', 'nri_fragment_source'), 1):
                ident = recipe[key]
                needed.add((stage, int(ident['source_id'], 16), int(ident['secondary_hash'], 16), ident['source_size']))
    missing = needed - present
    found = {}
    for path in sorted((cache / 'spirv-v2').glob('*.spvc')):
        data = path.read_bytes()
        signature, ver, stage, cn, n, words, size, checksum = struct.unpack_from('<6IQQ', data)
        assert signature == 0x32565053 and ver == 2 and size == len(data)-40 == cn+n+words*4
        assert fnv(data[40:], 14695981039346656037) == checksum
        src = data[40+cn:40+cn+n]
        binary = data[40+cn+n:]
        assert binary[:4] == b'\x03\x02\x23\x07' and words >= 5
        ident = (fnv(src), fnv(src, prime ^ n), n)
        for kind in ({1:(1,), 2:(2, 3)}.get(stage, ())):
            key = (kind, *ident)
            if key in missing:
                assert key not in found or found[key] == binary
                found[key] = binary
    for key,binary in (recovered() | captured(lab/'quest-cache.private/a03b981ac11f14b7.pair')).items():
        if key in missing:
            found.setdefault(key,binary)
    for stage in range(1,4):
        print('Stage', stage, 'missing', sum(k[0]==stage for k in missing),
              'recovered', sum(k[0]==stage for k in found))
    return found


def extend(destination, expected):
    found = additions()
    original = hashlib.sha256()
    with pack.open('rb') as src, destination.open('wb') as out:
        header = src.read(24)
        original.update(header)
        count = struct.unpack_from('<I', header, 16)[0]
        table = src.read(count * entry.size)
        original.update(table)
        out.write(header[:16] + struct.pack('<I', count + len(found)) + header[20:])
        shift = len(found) * entry.size
        for record in entry.iter_unpack(table):
            out.write(entry.pack(*record[:-2], record[-2] + shift, record[-1]))
        offset = pack.stat().st_size + shift
        for (stage, i, j, size), binary in sorted(found.items()):
            out.write(entry.pack(stage, 0, i, j, size, len(binary)//4, 0, offset, fnv(binary)))
            offset += len(binary)
        for block in iter(lambda: src.read(1024*1024), b''):
            original.update(block)
            out.write(block)
        assert original.hexdigest() == expected
        for key in sorted(found):
            out.write(found[key])
        assert out.tell() == offset


if __name__ == '__main__':
    additions()
