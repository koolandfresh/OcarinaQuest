"""Independent A32 check of the same synthetic arithmetic examples used on Quest."""
from check import run,pc,here,lib,data,edges,struct,json,Bank,c,C
from unicorn import Uc,UC_ARCH_ARM,UC_MODE_ARM
from unicorn.arm_const import *
import random
from collections import Counter
rng=random.Random(125)
arm=Uc(UC_ARCH_ARM,UC_MODE_ARM)
arm.mem_map(pc,0x1000)
arm.reg_write(UC_ARM_REG_C1_C0_2,0xf00000)
arm.reg_write(UC_ARM_REG_FPEXC,1<<30)
regs=[UC_ARM_REG_R0+i for i in range(13)]+[UC_ARM_REG_SP,UC_ARM_REG_LR,UC_ARM_REG_PC]
sample=struct.unpack('<24I',(here/'examples.bin').read_bytes())
assert lib.setup(data)
counts=Counter()
errors=Counter()
by_mode=Counter()
patterns=Counter()
def title_reference(words,values):
    bank=Bank(*values)
    fault=C()
    for i,w in enumerate(words):
        if w==0xc3a0404d: # MOVGT r4,#77
            n,z,v=bank[16]>>31,(bank[16]>>30)&1,(bank[16]>>28)&1
            if not z and n==v:bank[4]=77
            bank[15]=pc+4*(i+1)
        else:
            assert lib.reference(w,pc+4*i,bank,c.byref(fault))==0
    return list(bank)
for label,words in [('sum_compare',sample[:9]),('double_convert',sample[14:17]),('divide_sqrt_convert',sample[17:22])]:
    raw=struct.pack('<'+'I'*len(words),*words)
    arm.ctl_remove_cache(pc,pc+len(raw))
    arm.mem_write(pc,raw)
    for i in range(4096):
        values=[rng.getrandbits(32) for _ in range(51)]
        values[0]=values[18]=edges[(i>>4)&15]
        values[1]=values[19]=edges[(i>>8)&15]
        values[2]=values[17]=(i%16)<<22
        values[16]&=0xf0000000
        values[50]=0
        arm.reg_write(UC_ARM_REG_CPSR,values[16]|0x10)
        arm.reg_write(UC_ARM_REG_FPSCR,values[17])
        for k in range(15):arm.reg_write(regs[k],values[k])
        for k in range(32):arm.reg_write(UC_ARM_REG_S0+k,values[18+k])
        arm.emu_start(pc,pc+len(raw),count=len(words))
        expected=[arm.reg_read(x) for x in regs]+[arm.reg_read(UC_ARM_REG_CPSR)&0xf0000000,arm.reg_read(UC_ARM_REG_FPSCR)]
        expected.extend(arm.reg_read(UC_ARM_REG_S0+k) for k in range(32))
        expected.append(0)
        actual=run(words,values)
        assert actual==title_reference(words,values),(label,i,'title runtime mismatch')
        if expected!=actual:
            errors[label]+=1
            by_mode['flush_to_zero' if i&4 else 'gradual_underflow']+=1
            patterns[label+':'+','.join(str(k) for k in range(51) if actual[k]!=expected[k])]+=1
        counts[label]+=1
summary=dict(cases=counts,title_mismatches=0,unicorn_differences=errors,by_mode=by_mode,register_patterns=patterns)
print(summary)
(here/'independent.json').write_text(json.dumps(summary,indent=2)+'\n')
