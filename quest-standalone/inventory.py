"""Reproduce the private block inventory; keep original code and intermediate files out of Git."""
from pathlib import Path
import os, sys, time, hashlib, json, tempfile
from collections import Counter
here=Path(__file__).resolve().parent
frontend=here.parent/'tools/oot3d/native_a32_runtime'
sys.path.insert(0,str(frontend))
import generate_aot as gen
import whole_aot_program as ir

def source():
    facts=json.loads((frontend/'whole_aot_product_manifest.json').read_text())['source_image']
    paths = [Path(os.environ['OQ_GAME'])/'code.bin'] if os.environ.get('OQ_GAME') else (
        here.parent.parent/'OcarinaQuest-inputs/data/sources').glob('*/code.bin')
    for path in paths:
        code=path.read_bytes()
        if hashlib.sha256(code).hexdigest()==facts['code']['sha256']:
            return facts,code
    raise RuntimeError('No matching prepared European input found')

if __name__=='__main__':
    facts,code=source()
    output_dir=Path(os.environ.get('OQ_INVENTORY_DIR',here))
    output_dir.mkdir(parents=True,exist_ok=True)
    t=time.monotonic()
    with tempfile.TemporaryDirectory(dir=here) as tmp:
        inventory=gen.add_local_entry_intervals(gen.UPSTREAM/'analysis/codebin_function_inventory.csv',
            gen.SUPPLEMENTAL_ENTRIES,Path(tmp)/'functions.csv',facts['entrypoint'])
        program=ir.build_program(code,inventory,gen.UPSTREAM/'analysis/codebin_callable_boundary_residue_audit_166.csv',
            base=facts['base'], executable_size=facts['executable_size'],
            observed_sites=ir.load_observed_sites(ir.DEFAULT_OBSERVED_SITES,code))
    counts=Counter()
    seen=set()
    with (output_dir/'blocks.private').open('w') as output:
        for b in program.blocks:
            if b.thumb: raise ValueError('Unexpected Thumb')
            assert all(i.pc==b.pc+4*k and int.from_bytes(code[i.pc-facts['base']:i.pc-facts['base']+4],'little')==i.raw for k,i in enumerate(b.instructions))
            output.write(f'{b.pc} {len(b.instructions)}\n')
            for i in b.instructions:
                if i.pc not in seen:
                    seen.add(i.pc)
                    counts[i.semantic]+=1
    summary=dict(functions=len(program.functions),blocks=len(program.blocks),unique=len(seen),
        unclaimed=len(program.unclaimed_blocks),categories=dict(counts.most_common()),host_seconds=round(time.monotonic()-t,2))
    print(summary)
    (output_dir/'inventory.json').write_text(json.dumps(summary,indent=2))
