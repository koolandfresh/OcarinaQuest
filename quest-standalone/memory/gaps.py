"""Count remaining incompatible forms and combinations, without changing the baseline."""
from coverage_lab import lower,old,here,struct,json,Counter
from functools import lru_cache
from oot3d_pack.arm_ir import arm_core_runtime_category,arm_vfp_supported
@lru_cache(None)
def gap(pc):
    w=old.little(pc)
    if lower(struct.pack('<I',w),1,pc):return ''
    if w&0x0ffffff0 in (0x012fff10,0x012fff30) or w&0x0e000000==0x0a000000:return 'exit'
    if arm_vfp_supported(w):return 'float'
    if w>>28 !=15 and w&0xf000000==0xf000000:return 'service'
    name=arm_core_runtime_category(w)
    if name=='memory':
        if w&0x0e008000==0x08008000:return 'multiple_pc'
        if w&0x0c00f000==0x0400f000:return 'single_pc'
    return name or 'other'
counts=Counter()
sites=Counter()
for pc in set(old.pcs()):
    name=gap(pc)
    if name:sites[name]+=1
for pc,n in old.blocks:
    offset=pc-old.base
    if lower(old.code[offset:offset+4*n],n,pc):continue
    missing=set(filter(None,(gap(pc+4*k) for k in range(n))))
    counts[','.join(sorted(missing)) or 'control_flow']+=1
cov=json.loads((here/'coverage.json').read_text())
assert sum(sites.values())==cov['sites']-cov['accepted_sites']
assert sum(counts.values())==cov['blocks']-cov['accepted_blocks']
result=dict(missing_sites=dict(sites.most_common()),rejected_blocks=dict(counts.most_common()))
print(result)
(here/'gaps.json').write_text(json.dumps(result,indent=2)+'\n')
