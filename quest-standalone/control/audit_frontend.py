"""Rebuild the existing reference graph privately. Retain only counts."""
from routes import old,entries,native,here,json,Counter
from inventory import gen,ir
import tempfile
facts,code=old.facts,old.code
with tempfile.TemporaryDirectory(dir=here) as tmp:
    inventory=gen.add_local_entry_intervals(gen.UPSTREAM/'analysis/codebin_function_inventory.csv',
        gen.SUPPLEMENTAL_ENTRIES,here/tmp/'functions.csv',facts['entrypoint'])
    program=ir.build_program(code,inventory,gen.UPSTREAM/'analysis/codebin_callable_boundary_residue_audit_166.csv',
        base=facts['base'],executable_size=facts['executable_size'],
        observed_sites=ir.load_observed_sites(ir.DEFAULT_OBSERVED_SITES,code))
assert not program.unclaimed_blocks and sorted((b.pc,len(b.instructions)) for b in program.blocks)==sorted(old.blocks)
known,dynamic,unknown,host=Counter(),Counter(),Counter(),Counter()
for b in program.blocks:
    assert not b.thumb
    for edge in b.successors:
        if edge.target is None:dynamic[edge.kind]+=1
        elif edge.target in entries:
            known[edge.kind]+=1
            if edge.target in native:host[edge.kind]+=1
        else:unknown[edge.kind]+=1
summary=dict(entries=len(entries),resolved=dict(known),runtime=dict(dynamic),unknown=dict(unknown),native=dict(host))
print(summary)
(here/'frontend.json').write_text(json.dumps(summary,indent=2)+'\n')
assert not unknown
