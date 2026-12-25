"""Pack portable shaders, a separately validated Quest driver snapshot and the game's own library."""
from pathlib import Path
import ctypes, hashlib, json, re, sys, zipfile, struct
lab=Path(__file__).resolve().parent
sys.path.insert(0,str(lab.parents[1]/'tools/ocarinaquest_installer'))
from compress_pc import pack

def compress(path):
    # Named after the uncompressed content. pack() checks an earlier result with the decoder before reusing it.
    with path.open('rb') as stream:
        digest=hashlib.file_digest(stream,'sha256').hexdigest()
    codec=ctypes.CDLL(str(Path('seed-codec.so').resolve()))
    pack(codec,Path(f'packed-{digest}.oqp'),path.read_bytes(),True)
    return digest

def pack_snapshot(cache, archive, want, warm_dir=None):
    """Write the private Android cache, excluding completion markers and learned data."""
    recipes=json.loads((cache/'pipelines-learned.json').read_text())
    assert recipes['format']=='oot3d_pica_pipeline_manifest_v2'
    assert recipes['pipeline_count']==len(recipes['pipelines'])>0 and recipes['descriptor_schema_version']==3
    files=[cache/n for n in ('pipeline_cache.bin','nri_pipeline_cache.bin','vr-motion-pipelines.bin')]
    identity=None
    for index,path in enumerate(files[:2]):
        with path.open('rb') as f:
            head=f.read(56)
        assert struct.unpack_from('<4I',head)==(0x4f335650,2,1,0x5143)
        assert int.from_bytes(head[40:48],'little')==path.stat().st_size-56
        assert identity is None or head[:40]==identity
        identity=head[:40]
        # The pack strictly extends the one it was made from. Bootstrap from that
        # one's compatible Vulkan cache for the first pass, then prefer the measured snapshot.
        if warm_dir is None:
            continue
        warm=warm_dir/want/path.name
        if not warm.exists():
            warm=warm_dir/'2f886b56ab2ed6c4e7efd5d998b1f9307a909f0a1f1884e524825e426c05ec6e'/path.name
        if warm.exists():
            with warm.open('rb') as f:
                checked=f.read(56)
            assert checked[:40]==identity and int.from_bytes(checked[40:48],'little')==warm.stat().st_size-56
            if warm.stat().st_size>=path.stat().st_size:
                files[index]=warm
                print('Using warmed',path.name,warm.stat().st_size)
    for path in sorted((cache/'spirv-v2').glob('*.spvc')):
        assert re.fullmatch(r'[a-f0-9]{1,16}_[a-f0-9]{1,16}\.spvc',path.name)
        files.append(path)
    assert len(files)>3 and sum(p.stat().st_size for p in files)<512*1024**2
    with zipfile.ZipFile(archive,'w',compression=zipfile.ZIP_STORED) as out:
        for path in files:
            # Fixed timestamps make identical input files produce the same archive.
            name='spirv-v2/'+path.name if path.suffix=='.spvc' else path.name
            out.writestr(zipfile.ZipInfo(name),path.read_bytes())
    digest=compress(archive)
    print(len(files),'renderer files,',recipes['pipeline_count'],'Quest recipes')
    return digest, sum(p.stat().st_size for p in files), len(files)


if __name__ == '__main__':
    import os
    source=Path('/root/oq-standalone-lab/portable.private')
    shared=os.environ.get('OQ_VR_PACK')
    if shared:
        # Both candidates must consume the same portable modules, including recovered pairs.
        import shutil
        manifest=json.loads((lab.parents[1]/'tools/ocarinaquest_installer/QuestVrData.json').read_text())
        key, = (n for n in manifest if n.endswith('/portable.o3ps'))
        with zipfile.ZipFile(shared) as z, z.open(key) as src, source.open('wb') as dest:
            shutil.copyfileobj(src,dest,1024*1024)
    else:
        from merge import extend
        extend(source,'a7e11d30a81c38df8c531d87dad4bc3f0d7e79a64af2332f7d88e0c7d288ffad')

    with source.open('rb') as f:
        want=hashlib.file_digest(f,'sha256').hexdigest()
    if shared and want!=manifest[key]:
        raise ValueError('Unexpected portable shader pack')
    cache_hash,length,count=pack_snapshot(lab/'quest-cache.private', source.parent/'cache-stored.zip',
                                         want, lab/'warm.private')
    if compress(source)!=want:
        raise ValueError('Portable pack changed during compression')
    Path('portable.info').write_text(f'{want} {source.stat().st_size}')
    Path('cache.info').write_text(f'{cache_hash} {length} {count}')
    library=Path('libs/arm64-v8a/libTriAevum.so')
    Path('library.info').write_text(f'{compress(library)} {library.stat().st_size}')
