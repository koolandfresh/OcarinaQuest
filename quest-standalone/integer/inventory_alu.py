"""Classify previously rejected ALU sites using the original local input."""
from pathlib import Path
import sys,struct
from collections import Counter
here=Path(__file__).resolve().parent
sys.path.insert(0,str(here.parent/'float'))
import scan as prior
from scan import old
from oot3d_pack.arm_ir import arm_core_runtime_category

def sites():
    for p in set(old.pcs()):
        w=old.little(p)
        if not prior.lower(struct.pack('<I',w),1,p) and arm_core_runtime_category(w)=='alu':
            yield p,w

if __name__=='__main__':
    import capstone
    cs=capstone.Cs(capstone.CS_ARCH_ARM,capstone.CS_MODE_ARM)
    tally=Counter()
    examples={}
    for p,w in sites():
        asm=next(cs.disasm(struct.pack('<I',w&0xfffffff|0xe0000000),p))
        tally[asm.mnemonic]+=1
        examples[asm.mnemonic]=(hex(w),asm.op_str)
    print(sum(tally.values()))
    for m,n in tally.most_common():print(m,n,*examples[m])
