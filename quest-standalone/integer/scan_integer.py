"""Translate the private block inventory without executing game fragments."""
from pathlib import Path
from collections import Counter
import sys, ctypes as c, json, struct
here=Path(__file__).resolve().parent
from inventory_alu import prior as baseline,old,arm_core_runtime_category
from unicorn.arm64_const import *
C=c.c_uint32
lib=c.CDLL(str(here/'integer.dll'))
lib.translate.argtypes=[c.c_void_p,C,C,c.c_void_p,C]
lib.translate.restype=C
out=(C*(24*4096+2))()
def lower(src,n,pc):
    count=lib.translate(src,n,pc,out,n*24+2)
    return c.string_at(out,count*4)

def scan():
    em=old.arm_machine(old.UC_ARCH_ARM64)
    em.mem_write(0x10000,(here/'linked.bin').read_bytes())
    def check(pc,n,src,reference):
        em.mem_write(0x20000,src)
        for j,v in enumerate([0x20000,n,pc,0x30000,n*24+2]):
            em.reg_write(UC_ARM64_REG_X0+j,v)
        em.reg_write(UC_ARM64_REG_LR,0x1fffc)
        em.reg_write(UC_ARM64_REG_SP,0x6fff0)
        em.emu_start(0x10000,0x1fffc,count=5000*n+100)
        assert em.reg_read(UC_ARM64_REG_PC)==0x1fffc
        size=em.reg_read(UC_ARM64_REG_W0)
        assert size*4==len(reference) and bytes(em.mem_read(0x30000,size*4))==reference,(pc,n)
    totals=Counter()
    kinds=Counter()
    for pc in set(old.pcs()):
        w=old.little(pc)
        if not lower(struct.pack('<I',w),1,pc):continue
        totals['accepted_sites']+=1
        if not baseline.lower(struct.pack('<I',w),1,pc):
            assert arm_core_runtime_category(w)=='alu',hex(w)
            key='nop' if w&0xfffffff==0x320f000 else 'guest_pc' if (w>>12)&15==15 else 'integer'
            kinds[key]+=1
    for pc,n in old.blocks:
        offset=pc-old.base
        src=old.code[offset:offset+n*4]
        data=lower(src,n,pc)
        prior=baseline.lower(src,n,pc)
        if prior:assert prior==data,(hex(pc),n)
        check(pc,n,src,data)
        if data:
            totals['accepted_blocks']+=1
            totals['fragment_bytes']+=len(data)
            totals['accepted_block_instructions']+=n
            if not prior:totals['additional_blocks']+=1
    result=dict(totals,sites=924535,blocks=len(old.blocks),new_sites=dict(kinds),
                host_arm64_blocks_compared=len(old.blocks))
    print(result)
    (here/'coverage.json').write_text(json.dumps(result,indent=2)+'\n')
if __name__=='__main__':scan()
