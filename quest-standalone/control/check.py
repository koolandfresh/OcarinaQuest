"""Execute emitted ARM64 fragments under Unicorn with the real Windows typed helpers."""
from scan_control import here,old,lib,C,c,lower,struct,json
from inventory_flow import sites
from unicorn import Uc,UC_ARCH_ARM64,UC_MODE_ARM,UC_HOOK_CODE
from unicorn.arm64_const import *
from random import Random

rng=Random(563)
base=0x40000
pc=base+4096
entry,stop,bridge,bank=0x10000,0x18000,0x20000,0x22000
data=rng.randbytes(8192)
target=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
target.mem_map(entry,0x20000)
stub=(here/'bridge.bin').read_bytes()
target.mem_write(bridge,stub)
Bank=C*55
lib.setup.restype=lib.snapshot.restype=c.c_bool
lib.generation.restype=c.c_uint64
lib.access_memory.argtypes=[c.POINTER(C),C,C,c.POINTER(C)]

fault=C()
def call(em,address,sz,meta):
    regs=Bank.from_buffer_copy(em.mem_read(bank,c.sizeof(Bank)))
    args=[em.reg_read(UC_ARM64_REG_X0+i) for i in range(4)]
    assert args[:2]==[0x12345678,bank]
    result=lib.access_memory(regs,args[2],args[3],c.byref(fault))
    em.mem_write(bank,bytes(regs))
    for i in range(18):em.reg_write(UC_ARM64_REG_X0+i,0xbad)
    em.reg_write(UC_ARM64_REG_NZCV,0xf0000000)
    em.reg_write(UC_ARM64_REG_X0,result)
hook=bridge+len(stub)-4
target.hook_add(UC_HOOK_CODE,call,begin=hook,end=hook)
def run(words,values):
    result=lower(struct.pack('<'+'I'*len(words),*words),len(words),pc)
    assert result,[hex(w) for w in words]
    target.ctl_remove_cache(entry,entry+0x1000)
    target.mem_write(entry,result+struct.pack('<I',0xd65f03c0))
    target.mem_write(bank,bytes(Bank(*values)))
    target.reg_write(UC_ARM64_REG_SP,0x2fff0)
    target.reg_write(UC_ARM64_REG_LR,stop)
    for i in range(15):target.reg_write(UC_ARM64_REG_W0+i,values[i])
    for i,v in enumerate([bank,bridge,0x12345678]):target.reg_write(UC_ARM64_REG_X20+i,v)
    target.reg_write(UC_ARM64_REG_NZCV,values[16])
    fault.value=0
    target.emu_start(entry,stop,count=4000)
    assert target.reg_read(UC_ARM64_REG_PC)==stop
    assert target.reg_read(UC_ARM64_REG_SP)==0x2fff0
    result=list(Bank.from_buffer_copy(target.mem_read(bank,c.sizeof(Bank))))
    result[:16]=[target.reg_read(UC_ARM64_REG_W0+i) for i in range(16)]
    result[16]=target.reg_read(UC_ARM64_REG_NZCV)
    return result
def snapshot():
    buf=c.create_string_buffer(len(data))
    assert lib.snapshot(buf)
    return buf.raw,lib.generation()

from unicorn import UC_ARCH_ARM
from unicorn.arm_const import *
source=Uc(UC_ARCH_ARM,UC_MODE_ARM)
source.mem_map(base,0x3000)
regs=[UC_ARM_REG_R0+k for k in range(13)]+[UC_ARM_REG_SP,UC_ARM_REG_LR,UC_ARM_REG_PC]
def state(i):
    return [rng.getrandbits(32) for _ in range(15)]+[pc,(i&15)<<28]+[rng.getrandbits(32) for _ in range(33)]+[0,(i&16)<<23,0x76543210,0,0x04000210]
def differential(w,i):
    targetpc=base+0x200+4*(i%32)
    r=state(i)
    if w>>24&15==1:
        r[w&15]=targetpc
    elif w>>25&7==4 or w>>24&15==4:
        r[13]=base+0x800
    elif w>>24&15==7:
        r[w&15]=20
    raw=struct.pack('<I',w)
    source.ctl_remove_cache(pc,pc+4)
    source.mem_write(pc,raw)
    source.reg_write(UC_ARM_REG_CPSR,r[16]|r[51]|0x10)
    for k,v in zip(regs,r):source.reg_write(k,v)
    source.emu_start(pc,pc+4,count=1)
    expected=r[:]
    expected[:16]=[source.reg_read(k) for k in regs]
    expected[16]=source.reg_read(UC_ARM_REG_CPSR)&0xf0000000
    got=run([w],r)
    assert got==expected,(hex(w),i,[(k,hex(a),hex(b)) for k,(a,b) in enumerate(zip(got,expected)) if a!=b])
def tests():
    global data
    # Give every possible stack slot a valid distinct guest destination.
    ram=bytearray(data)
    for j in range(16):struct.pack_into('<I',ram,0x800+4*j,base+0x400+j*4)
    struct.pack_into('<I',ram,4096+8+20*4,base+0x100)
    data=bytes(ram)
    assert lib.setup(data)
    source.mem_write(base,data)
    initial=snapshot()
    added=sorted({w for p,w in sites()})
    branch=[w for w in added if w>>28!=15 and (w>>25&7==4 or w>>26&3==1 or w&0xfffffd0==0x12fff10)]
    for w in branch:
        for i in range(32):differential(w,i)
    more=0
    for cond in range(15):
        for raw in [0x12fff1e,0x12fff3e,0x8bd8050,0x49df014,0x79ff100]:
            for i in range(16):
                differential((cond<<28)|raw,i)
                more+=1
    assert initial==snapshot()
    # Exact title-runtime status semantics and service exits.
    system=0
    for w in sorted(set(added)-set(branch)|{0xef000000,0x1fffffff}):
        for i in range(32):
            r=state(i)
            expected=r[:]
            expected[15]+=4
            rd=w>>12&15
            cond=w>>28
            if cond==15:assert w==0xf5d1f040
            elif cond!=14 and not predicate(cond,i):pass
            elif w>>24&15==15:
                expected[50]=3
                expected[53]=w&0xffffff
            elif w&0xfff0fff==0xe1d0f70:expected[rd]=r[52]
            elif w&0xfff0fff==0x10f0000:expected[rd]=r[16]|r[51]|r[54]
            elif w&0xffffff0==0x128f000:
                val=r[w&15]
                expected[16]=val&0xf0000000
                expected[51]=val&0x08000000
                expected[54]=(val&0x07000000)|(r[54]&0xffffff)
            else:assert w&0xfff0fff in (0xe070f9a,0xe070fba),hex(w)
            assert run([w],r)==expected,(hex(w),i)
            system+=1
    for w in (0xe12fff1f,0xe12fff3f,0xe8ad8000,0xe8fd8000,0xe8bda000,
              0xe5d0f000,0xe580f000,0xe1d0f0b0,0xee1dff70,0xe14f0000,0xe128f00f):
        assert not lower(struct.pack('<I',w),1,pc),hex(w)
    for w in (0xe12fff1e,0xe12fff31,0xe8bd8010,0xe49df004,0xe79ff100,0xef000000):
        assert not lower(struct.pack('<II',w,0xe320f000),2,pc)
    for w,sp,address in [(0xe8bd8010,base+0x2ffc,base+0x3000),(0xe49df004,0,0)]:
        r=state(0)
        r[13]=sp
        exp=r[:]
        exp[50]=1
        exp[15]+=4
        assert run([0xe320f000,w],r)==exp and fault.value==address
    assert initial==snapshot()
    result=dict(distinct_branch_encodings=len(branch),differential_cases=len(branch)*32+more,
                system_cases=system,rejections=17,faults=2)
    print(result)
    (here/'tests.json').write_text(json.dumps(result,indent=2)+'\n')
def predicate(cond,i):
    n,z,c,v=(bool(i&k) for k in (8,4,2,1))
    return [z,not z,c,not c,n,not n,v,not v,c and not z,not c or z,n==v,n!=v,not z and n==v,z or n!=v][cond]
if __name__=='__main__':tests()
