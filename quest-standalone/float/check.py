"""Execute emitted ARM64 fragments under Unicorn with the real Windows typed helpers."""
from scan import here,old,lib,C,c,lower,struct,json,arm_vfp_supported,arm_vfp_transport_supported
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
Bank=C*51
lib.setup.restype=lib.snapshot.restype=c.c_bool
lib.generation.restype=c.c_uint64
lib.access_memory.argtypes=[c.POINTER(C),C,C,c.POINTER(C)]
lib.reference.argtypes=[C,C,c.POINTER(C),c.POINTER(C)]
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
edges=[0,0x80000000,1,0x007fffff,0x00800000,0x80800000,0x3f800000,0xbf800000,
       0x7f7fffff,0xff7fffff,0x7f800000,0xff800000,0x7fc12345,0x7f812345,0x40000000,0x33800000]
def state(i):
    regs=[base+2048+32*k for k in range(16)]
    fpscr=(i%16<<22)|(i%16<<28)|(i&0x9f)
    lanes=[rng.choice(edges) if i%2 else rng.getrandbits(32) for _ in range(32)]
    return regs+[i%16<<28,fpscr]+lanes+[0]
def differential(w,i):
    initial=state(i)
    mem=(w&0x0e000000)==0x0c000000
    if mem:assert lib.setup(data)
    ref=Bank(*initial)
    err=C()
    status=lib.reference(w,pc,ref,c.byref(err))
    assert status==0,(hex(w),status)
    if mem:
        expected=snapshot()
        assert lib.setup(data)
    result=run([w],initial)
    assert list(ref)==result,(hex(w),i,[(k,hex(a),hex(b)) for k,(a,b) in enumerate(zip(ref,result)) if a!=b])
    if mem:assert expected==snapshot(),hex(w)
def tests():
    assert lib.setup(data)
    # Use each distinct operand layout with a true predicate. Test all
    # predicates separately so no conditional instruction is skipped silently.
    words=sorted({(old.little(p)&0x0fffffff)|0xe0000000 for p in set(old.pcs()) if arm_vfp_supported(old.little(p))})
    for i,w in enumerate(words):differential(w,i)
    print('Inventory',len(words),'passed',flush=True)
    scalar=[0xe000a00,0xe000a40,0xe100a40,0xe100a00,0xe200a00,0xe200a40,0xe300a00,
            0xe300a40,0xe800a00,0xeb00ac0,0xeb10a40,0xeb10ac0,0xeb80ac0,0xeb80a40,
            0xebd0ac0,0xebc0ac0,0xeb40a40,0xeb40ac0,0xeb50a40,0xeb50ac0,
            0xe000b00,0xe000b40,0xe200b00,0xe300b00,0xe300b40,0xe800b00,
            0xeb50b40,0xeb50bc0,0xeb10b40,0xeb10bc0,0xeb40b40,0xeb40bc0,
            0xeb80b40,0xeb80bc0,0xeb70ac0,0xebd0bc0,0xebc0bc0,0xeb70bc0]
    for w in scalar:
        for i in range(64):
            differential(0xe0000000|w|0x2000|(0 if w&0xf0000==0x50000 else 1),i)
    for cond in range(15):
        for nzcv in range(16):
            n,z,c1,v=[bool(nzcv&(1<<j)) for j in (3,2,1,0)]
            take=[z,not z,c1,not c1,n,not n,v,not v,c1 and not z,not c1 or z,
                  n==v,n!=v,not z and n==v,z or n!=v,True][cond]
            vals=state(nzcv)
            vals[18]=0x3f800000
            out=run([cond<<28|0xe300a00],vals)
            vals[15]=pc+4
            if take:vals[18]=0x40000000
            assert vals==out
    invalid=[0xfeb00a40,0xeddf0b00,0xed8f0a00,0xecbd0b03,0xed2d0a00,0xecbdff04,
             0xeef00b40,0xeee1fa10,0xee00fa10,0xeeb50a41,0xeeb50b60,
             0xee300ba0,0xec510b30,0xeeb70be0,0xee300c00]
    for w in invalid:assert not lower(struct.pack('<I',w),1,pc),hex(w)
    for bad in [0x10000,0x100000,0x100,0x8000]:
        for w in [0xee300a00,0xee300b00]:
            vals=state(1)
            vals[17]=bad
            out=run([w,0xe2800001],vals)
            vals[15]=pc
            vals[50]=2
            assert vals==out
    # Check list staging, push/pop fault ordering and single D access at a boundary.
    for w,rn,address,bad in [(0xecb10a02,1,base+12284,base+12288),
                             (0xecbd0a02,13,base+12284,base+12288),
                             (0xed2d0a02,13,base+8196,base+8192),
                             (0xed910b00,1,base+8192-4,base+8192-4),
                             (0xed810a00,1,base+8192,base+8192)]:
        assert lib.setup(data)
        vals=state(3)
        vals[rn]=address
        out=run([w,0xe2800001],vals)
        vals[15]=pc
        vals[50]=1
        if w==0xecbd0a02:vals[18]=int.from_bytes(data[4092:4096],'little')
        if w==0xed2d0a02:
            vals[13]-=8
            assert snapshot()[0][-4:]==struct.pack('<I',vals[18])
        assert vals==out and fault.value==bad,(hex(w),hex(fault.value))
    results=dict(distinct_unconditional_forms=len(words),scalar_cases=len(scalar)*64,
        predicate_cases=240,bad_modes=8,faults=5,rejections=len(invalid))
    (here/'differential.json').write_text(json.dumps(results,indent=2)+'\n')
    print(results)
if __name__=='__main__':tests()
