"""Classify missing families. Hypothetical coverage assumes perfect support for
the listed groups and ignores runtime hook integration. Not an FPS predictor."""
import json
from collections import Counter
from functools import lru_cache
from verify import lower, blocks, little, here
from inventory import frontend
from oot3d_pack.arm_ir import arm_core_runtime_category,arm_vfp_supported

@lru_cache(None)
def group(pc):
    if lower(pc,1): return ''
    w=little(pc)
    if w&0x0ffffff0 in (0x012fff10,0x012fff30) or w&0x0e000000==0x0a000000: return 'exit'
    if arm_vfp_supported(w): return 'float'
    if w>>28 !=15 and w&0xf000000==0xf000000: return 'service'
    name=arm_core_runtime_category(w)
    return name or 'other'

summary=Counter()
ready=set()
for pc,n in blocks:
    if lower(pc,n):
        ready.add(pc)
        continue
    needed=frozenset(filter(None,(group(pc+4*k) for k in range(n))))
    summary[','.join(sorted(needed)) or 'control_flow']+=1
by_pc={p for p,n in blocks}
refs={}
for f in sorted((frontend/'profiles').glob('*.json')):
    data=json.loads(f.read_text())
    if 'blocks' not in data:continue
    items=data['blocks']
    total=sum(x['samples'] for x in items)
    known=sum(x['samples'] for x in items if x['pc'] in by_pc)
    hit=sum(x['samples'] for x in items if x['pc'] in ready)
    refs[f.stem]=dict(samples_listed=total,matching_pc=known,accepted_pc=hit)
result={'rejected_blocks_by_required_families':dict(summary.most_common()),'profile_samples':refs}
print(result)
(here/'next_steps.json').write_text(json.dumps(result,indent=2))
