"""Measure real static coverage and differentially test supported register-only fragments."""
from pathlib import Path
import ctypes as c
import json, random, sys, time, struct
from collections import Counter
from inventory import source, here
sys.path.insert(0,str(here.parent/'ootr-parity-audit/guest-tests'))
from unicorn import Uc,UC_ARCH_ARM,UC_ARCH_ARM64,UC_MODE_ARM,UcError
from unicorn.arm_const import UC_ARM_REG_R0,UC_ARM_REG_SP,UC_ARM_REG_LR,UC_ARM_REG_PC,UC_ARM_REG_CPSR
from unicorn.arm64_const import UC_ARM64_REG_X0,UC_ARM64_REG_SP,UC_ARM64_REG_LR,UC_ARM64_REG_W0,UC_ARM64_REG_NZCV
facts, code=source()
base=facts['base']
C=c.c_uint32
fn=c.CDLL(str(here/'translate.dll')).translate
fn.argtypes=[c.c_void_p,C,C,c.c_void_p,C]
fn.restype=C
inbuf=c.create_string_buffer(code)
outbuf=(C*(8*4096+2))()
def lower(pc,n):
    length=fn(c.addressof(inbuf)+pc-base,n,pc,outbuf,len(outbuf))
    return c.string_at(outbuf,length*4)
blocks=[tuple(map(int,line.split())) for line in (here/'blocks.private').read_text().splitlines()]
def pcs():
    for pc,n in blocks:
        yield from range(pc,pc+4*n,4)
def little(pc):
    return struct.unpack_from('<I',code,pc-base)[0]
def kind(pc):
    w=little(pc)
    if w&0x0e000000==0x0a000000:return 'direct branch'
    if w&0x0fb00000==0x03000000:return 'movw/t'
    if w&0x0fd000f0==0x90:return 'multiply'
    return 'integer'
def coverage():
    allpcs=set(pcs())
    assert len(allpcs)==924535 and len(blocks)==162766
    tally=Counter(kind(pc) for pc in allpcs if lower(pc,1))
    t=time.perf_counter()
    accepted=[(pc,n,result) for pc,n in blocks if (result:=lower(pc,n))]
    elapsed=time.perf_counter()-t
    histogram=Counter()
    for pc,n,_ in accepted:
        histogram['branch_only' if n==1 and kind(pc)=='direct branch' else 'has_work']+=1
    report=dict(all_blocks=len(blocks),supported_blocks=len(accepted),unique_word_types=dict(tally),
        supported_unique_words=sum(tally.values()),all_unique_words=len(allpcs),
        block_types=dict(histogram),accepted_guest_instructions=sum(n for _,n,_ in accepted),
        emitted_bytes=sum(len(data) for _,_,data in accepted),host_scan_seconds=round(elapsed,3))
    print(report,flush=True)
    return report,accepted

def arm_machine(arch):
    machine=Uc(arch,UC_MODE_ARM)
    machine.mem_map(0x10000,0x60000)
    return machine

def test(accepted,trials):
    generator=arm_machine(UC_ARCH_ARM64)
    backend=(here/'translator.test').read_bytes()
    generator.mem_write(0x10000,backend)
    def translated(pc,n):
        generator.mem_write(0x20000,code[pc-base:pc-base+4*n])
        for r,v in enumerate([0x20000,n,pc,0x30000,8*n+2]):
            generator.reg_write(UC_ARM64_REG_X0+r,v)
        generator.reg_write(UC_ARM64_REG_LR,0x1fffc)
        generator.reg_write(UC_ARM64_REG_SP,0x6fff0)
        generator.emu_start(0x10000,0x1fffc,count=5000*n+100)
        size=generator.reg_read(UC_ARM64_REG_W0)
        assert size<=8*n+2
        return bytes(generator.mem_read(0x30000,size*4))
    rng=random.Random(0x1234)
    guest=Uc(UC_ARCH_ARM,UC_MODE_ARM)
    guest.mem_map(0,0x800000)
    guest.mem_write(base,code)
    result=arm_machine(UC_ARCH_ARM64)
    a32=[UC_ARM_REG_R0+i for i in range(13)]+[UC_ARM_REG_SP,UC_ARM_REG_LR,UC_ARM_REG_PC]
    a64=[UC_ARM64_REG_W0+i for i in range(16)]
    edge=[0,0xffffffff,0x80000000,0x7fffffff,1,0xff,31,32]
    cases=0
    for pc,n,hostdata in accepted:
        data=translated(pc,n)
        assert hostdata==data,(pc,'ARM64 backend output differs from host')
        result.ctl_flush_tb()
        result.mem_write(0x10000,data)
        for trial in range(trials):
            values=[rng.getrandbits(32) if trial%2==0 else rng.choice(edge) for _ in range(15)]
            flags=((trial if trials>=16 else rng.randrange(16))%16)<<28
            guest.reg_write(UC_ARM_REG_CPSR,flags|0x10)
            result.reg_write(UC_ARM64_REG_NZCV,flags)
            for j,v in enumerate(values):
                guest.reg_write(a32[j],v)
                result.reg_write(a64[j],v)
            try:
                guest.emu_start(pc,pc+4*n,count=n)
                result.emu_start(0x10000,0x10000+len(data),count=len(data)//4+1)
            except UcError:
                print('emulation error',hex(pc),n,trial)
                raise
            expect=[guest.reg_read(r) for r in a32]+[guest.reg_read(UC_ARM_REG_CPSR)&0xf0000000]
            actual=[result.reg_read(r) for r in a64]+[result.reg_read(UC_ARM64_REG_NZCV)&0xf0000000]
            if actual!=expect:
                raise AssertionError((hex(pc),n,trial,[(k,hex(x),hex(y)) for k,(x,y) in enumerate(zip(expect,actual)) if x!=y]))
            cases+=1
    return cases

if __name__=='__main__':
    result,accepted=coverage()
    trials=int(sys.argv[1]) if len(sys.argv)>1 else 2
    if len(sys.argv)>2:accepted=random.Random(31).sample(accepted,int(sys.argv[2]))
    cases=test(accepted,trials)
    result.update(tested_blocks=len(accepted),states=cases,states_per_block=trials)
    print('Passed',len(accepted),'blocks,',cases,'states')
    (here/'results.json').write_text(json.dumps(result,indent=2))
