from pathlib import Path
import sys,struct
from collections import Counter
here=Path(__file__).resolve().parent
sys.path.insert(0,str(here.parent/'integer'))
import scan_integer as prior
from scan_integer import old
def sites():
    for p in set(old.pcs()):
        w=old.little(p)
        if not prior.lower(struct.pack('<I',w),1,p):
            yield p,w
if __name__=='__main__':
    import capstone
    cs=capstone.Cs(capstone.CS_ARCH_ARM,capstone.CS_MODE_ARM)
    tally=Counter()
    examples={}
    mid={p+i*4 for p,n in old.blocks for i in range(n-1)}
    for p,w in sites():
        asm=next(cs.disasm(struct.pack('<I',w&0xfffffff|0xe0000000),p))
        key=(asm.mnemonic,p in mid,hex((w>>20)&255))
        tally[key]+=1
        examples[key]=(hex(w),asm.op_str)
    print(sum(tally.values()))
    for m,n in tally.most_common():print(m,n,*examples[m])
