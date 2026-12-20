"""Run the emitted A64 ALU operations and compare with the original A32 and the pinned runtime."""
from scan_integer import C,c,here,lib,lower,struct,json
from inventory_alu import sites
from unicorn import Uc,UC_ARCH_ARM,UC_ARCH_ARM64,UC_MODE_ARM
from unicorn.arm_const import *
from unicorn.arm64_const import *
import random
from collections import Counter
rng=random.Random(314159)
pc,entry,end,bank=0x14000,0x20000,0x24000,0x28000
src=Uc(UC_ARCH_ARM,UC_MODE_ARM)
dst=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
src.mem_map(0x10000,0x10000)
dst.mem_map(entry,0x10000)
a32=[UC_ARM_REG_R0+i for i in range(13)]+[UC_ARM_REG_SP,UC_ARM_REG_LR,UC_ARM_REG_PC]
Bank=C*52
lib.reference.argtypes=[C,C,c.POINTER(C)]
lib.reference.restype=c.c_bool
edges=[0,1,0xffffffff,0x80000000,0x7fffffff,0x80000001,0x7ffffffe,0x12345678,
       0x80007fff,0xffff,0x8000,31,32,33,255,256]
checks=Counter()
def compile_word(w):
    raw=struct.pack('<I',w)
    frag=lower(raw,1,pc)
    assert 0<len(frag)<=26*4,hex(w)
    src.ctl_remove_cache(pc,pc+4)
    src.mem_write(pc,raw)
    dst.ctl_remove_cache(entry,entry+128)
    dst.mem_write(entry,frag+struct.pack('<I',0xd65f03c0))
def run(w,vals,label):
    flags=vals[16]
    q=vals[51]
    reference=Bank(*vals)
    if label=='predicate_skip':reference[15]=pc+4
    else:assert lib.reference(w,pc,reference),('reference rejected',hex(w))
    dst.mem_write(bank,bytes(Bank(*vals)))
    dst.reg_write(UC_ARM64_REG_X20,bank)
    dst.reg_write(UC_ARM64_REG_LR,end)
    dst.reg_write(UC_ARM64_REG_NZCV,flags)
    for j in range(15):dst.reg_write(UC_ARM64_REG_W0+j,vals[j])
    dst.emu_start(entry,end,count=32)
    assert dst.reg_read(UC_ARM64_REG_PC)==end
    actual=list(Bank.from_buffer_copy(dst.mem_read(bank,c.sizeof(Bank))))
    actual[:16]=[dst.reg_read(UC_ARM64_REG_W0+j) for j in range(16)]
    actual[16]=dst.reg_read(UC_ARM64_REG_NZCV)
    src.reg_write(UC_ARM_REG_CPSR,flags|q|0x10)
    for j in range(15):src.reg_write(a32[j],vals[j])
    src.emu_start(pc,pc+4,count=1)
    oracle=[src.reg_read(reg) for reg in a32]+[src.reg_read(UC_ARM_REG_CPSR)&0xf0000000]
    oracle+=vals[17:51]+[src.reg_read(UC_ARM_REG_CPSR)&0x08000000]
    for name,ref in [('title',list(reference)),('unicorn',oracle)]:
        if actual!=ref:raise AssertionError((name,hex(w),[hex(x) for x in vals[:17]],hex(q),
            [(i,hex(a),hex(b)) for i,(a,b) in enumerate(zip(actual,ref)) if a!=b]))
    checks[label]+=1
def state(i):
    regs=[rng.getrandbits(32) if i%2 else rng.choice(edges) for _ in range(15)]
    return regs+[pc,(i%16)<<28]+[rng.getrandbits(32) for _ in range(34)]+[((i>>1)&1)<<27]
def inventory():
    forms=sorted({(w&0xfffffff)|0xe0000000 for _,w in sites()})
    print(len(forms),'normalised forms',flush=True)
    for w in forms:
        compile_word(w)
        for i in range(16):
            vals=state(i)
            if w&0xfffffff!=0x320f000 and (w>>12)&15==15:
                # Aligned guest destinations. No target instruction is executed.
                vals[w&15]=0x18000+(i*4)
                if w>>21&15==4:vals[w>>16&15]=0x100
            run(w,vals,'inventory')
    return len(forms)
def shifts():
    # Exercise every possible low byte including multiples of 32. For ADC
    # and SBC the carry input comes from CPSR, not the barrel shifter.
    for op in [5,6,13]:
        for kind in range(4):
            w=0xe0102413|(op<<21)|(kind<<5)|(0 if op==13 else 1<<16)
            compile_word(w)
            for i in range(256):
                for carry in [0,1]:
                    vals=state(i)
                    vals[16]=(vals[16]&0xdfffffff)|(carry<<29)
                    vals[4]=(rng.getrandbits(24)<<8)|i
                    run(w,vals,'all_counts')
    for op in range(16):
        test=op in [8,9,10,11]
        for shift in range(4):
            for s in ([1] if test else [0,1]):
                base=0xe0000000|op<<21|s<<20|(0 if op in [13,15] else 1<<16)|(0 if test else 2<<12)|shift<<5|3
                for amount in [0,1,15,31,None]:
                    w=base|(0x410 if amount is None else amount<<7)
                    compile_word(w)
                    for i in range(16):
                        vals=state(i)
                        vals[4]=[0,1,2,15,16,30,31,32,33,63,64,65,128,255,256,0xffffffff][i]
                        run(w,vals,'shift')
def other():
    for w in [0xe0100291,0xe0303291,0xe0910392,0xe0b10392,0xe0d10392,0xe0f10392,
              0xe1030281,0xe10302a1,0xe10302c1,0xe10302e1,0xe6ff1472,0xe6af1872,
              0xe6bf1c72,0xe6ff1fb2,0xe6e01012,0xe6ff1052,0xe6812053,0xe6612ff3,
              0xe1b00060,0xe1b00000,0xe3310102,0xe3110000,0xe1b01011,0xe0910192]:
        compile_word(w)
        for i in range(64):
            vals=state(i)
            if i<16:
                vals[0]=0x7fffffff
                vals[1]=vals[2]=0x7fff7fff
            run(w,vals,'boundary')
    # Exercise each condition against all possible input NZCV values.
    for cond in range(15):
        for op in [0x01110213,0x06e81012,0x00b10392]:
            w=(cond<<28)|op
            compile_word(w)
            for i in range(16):
                vals=state(i)
                n,z,carry,v=[bool(i&(1<<j)) for j in (3,2,1,0)]
                take=[z,not z,carry,not carry,n,not n,v,not v,carry and not z,not carry or z,
                      n==v,n!=v,not z and n==v,z or n!=v,True][cond]
                if take:run(w,vals,'predicate')
                else:
                    # Reference ALU assumes a pre-evaluated condition.
                    frag=lower(struct.pack('<I',w),1,pc)
                    assert int.from_bytes(frag[8:12],'little')&15==cond^1
                    run(w,vals,'predicate_skip')
def negative():
    for w in [0xe320f002,0xe320f003,0xe12fff1e,0xe1b0f00e,0xe00ff291,0xe0c11392,
              0xe1a01f12,0xe1a0131f,0xe16fff11,0xe6eff010,0xe8bd8000,0xe591f000,0xfe010112]:
        assert not lower(struct.pack('<I',w),1,pc),hex(w)
        checks['rejected']+=1
    for w in [0xe1a0f00e,0xe085f006]:
        assert not lower(struct.pack('<II',w,0xe2800001),2,pc)
        checks['rejected']+=1
if __name__=='__main__':
    negative()
    other()
    shifts()
    forms=inventory()
    results=dict(checks,distinct_forms=forms)
    print(results)
    (here/'differential.json').write_text(json.dumps(results,indent=2)+'\n')
