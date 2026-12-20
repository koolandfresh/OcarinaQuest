"""Recover exact source pairs for the 87 lighting recipes. Run via lighting.sh."""
import json, re, struct
from merge import lab, corpus, fnv, prime
root=lab.parents[1]
out=lab/'skip-analysis.private'
out.mkdir(exist_ok=True)
def ident(s):return int(s['source_id'],16),int(s['secondary_hash'],16),s['source_size']
def ids(src):return fnv(src),fnv(src,prime^len(src)),len(src)
rows=[y for y in json.load(open(corpus/'pipelines-played.json'))['pipelines'] if y['vertex_source']['source_id']=='0x6e2030a8fd825756']
vertex=ident(rows[0]['vertex_source'])
vdata=(root/'tools/oot3d/native_pica_frontend/oot3d_native_vertex.spvpack').read_bytes()
vn=struct.unpack_from('<I',vdata,8)[0]
record,=[r for r in struct.iter_unpack('<4I3Q6I',vdata[16:16+vn*64]) if r[0]==3 and r[4:7]==vertex]
v=vdata[record[-2]:record[-2]+4*record[-1]]
assert len(v)==record[-1]*4 and v[:4]==b'\x03\x02#\x07'
(out/'existing.vert.spv').write_bytes(v)
pattern=re.compile(rb'layout\(set=0,binding=(\d+)\) uniform (u?)texture2D (\w+)_image;\nlayout\(set=0,binding=\d+\) uniform sampler \3_sampler;\n#define \3 \2sampler2D\(\3_image,\3_sampler\)')
def join(m):
 b,u,name=m.groups()
 if name==b'pbr_height_map':b=b'21'
 return b'layout(set=0,binding='+b+b') uniform '+u+b'sampler2D '+name+b';'
wanted={ident(y['nri_fragment_source']):ident(y['fragment_source']) for y in rows}
recovered=set()
for path in (root.parent/'cache/data/cache/renderer/spirv-v2').glob('*.spvc'):
 d=path.read_bytes()
 sig,ver,stage,cn,n,w,l,checksum=struct.unpack_from('<6IQQ',d)
 if n not in {k[-1] for k in wanted}:continue
 src=d[40+cn:40+cn+n]
 pair=ids(src)
 if pair not in wanted:continue
 assert sig==0x32565053 and ver==2 and stage==2 and l==len(d)-40==cn+n+4*w and fnv(d[40:],14695981039346656037)==checksum
 original=pattern.sub(join,src)
 assert ids(original)==wanted[pair], (ids(original),wanted[pair])
 (out/('%016x.frag'%wanted[pair][0])).write_bytes(original)
 (out/('%016x.nri.spv'%pair[0])).write_bytes(d[40+cn+n:])
 recovered.add(pair)
print('verified pairs',len(recovered),'of',len(wanted),'recipes',sum(ident(y['nri_fragment_source']) in recovered for y in rows))

with (out/'rows.txt').open('w') as f:
 for y in rows:
  for stage,t in enumerate(['vertex_source','fragment_source','nri_fragment_source'],1):
   k=ident(y[t])
   print(stage,*k,['','existing.vert.spv','%016x.frag.spv'%k[0],'%016x.nri.spv'%k[0]][stage],file=f)
