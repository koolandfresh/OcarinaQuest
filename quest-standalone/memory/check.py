"""Compare A32 synthetic sequences against the emitted A64 plus the actual typed bus."""
from coverage_lab import here,old,lib,C,c,lower,struct,json
from unicorn import Uc,UC_ARCH_ARM,UC_ARCH_ARM64,UC_MODE_ARM,UC_HOOK_CODE
from unicorn.arm_const import *
from unicorn.arm64_const import *
from itertools import product
from random import Random
rng=Random(907)
base=0x40000
size=8192
pc=base-0x1000
entry=0x10000
stop=0x18000
bridge=0x20000
bank=0x22000
data=rng.randbytes(size)
guest=Uc(UC_ARCH_ARM,UC_MODE_ARM)
guest.mem_map(pc,0x4000)
target=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
target.mem_map(entry,0x20000)
stub=(here/'bridge.bin').read_bytes()
target.mem_write(bridge,stub)
armregs=[UC_ARM_REG_R0+i for i in range(13)]+[UC_ARM_REG_SP,UC_ARM_REG_LR,UC_ARM_REG_PC]
lib.setup.restype=lib.snapshot.restype=c.c_bool
lib.generation.restype=c.c_uint64
lib.access_memory.argtypes=[c.POINTER(C),C,C,c.POINTER(C)]
def call(em,address,sz,meta):
    regs=(C*16).from_buffer_copy(em.mem_read(bank,64))
    arg=[em.reg_read(UC_ARM64_REG_X0+i) for i in range(4)]
    assert arg[:2]==[0x12345678,bank]
    result=lib.access_memory(regs,arg[2],arg[3],c.byref(fault))
    em.mem_write(bank,bytes(regs))
    # Make accidental dependence on volatile registers visible.
    for i in range(18):em.reg_write(UC_ARM64_REG_X0+i,0xbad)
    em.reg_write(UC_ARM64_REG_NZCV,0xf0000000)
    em.reg_write(UC_ARM64_REG_X0,result)
hook=bridge+len(stub)-4
target.hook_add(UC_HOOK_CODE,call,begin=hook,end=hook)
fault=C()
counts=dict(states=0,blocks=0,negative=0,faults=0,reservation_contract=0)
def run(words,values,flags,error=None):
    src=struct.pack('<'+'I'*len(words),*words)
    result=lower(src,len(words),pc)
    assert result,hex(words[0])
    assert lib.setup(data)
    before=lib.generation()
    fault.value=0
    target.ctl_flush_tb()
    target.mem_write(entry,result+struct.pack('<I',0xd65f03c0))
    target.reg_write(UC_ARM64_REG_SP,0x2fff0)
    target.reg_write(UC_ARM64_REG_LR,stop)
    for i,v in enumerate(values):target.reg_write(UC_ARM64_REG_W0+i,v)
    for i,v in enumerate([bank,bridge,0x12345678]):target.reg_write(UC_ARM64_REG_X20+i,v)
    target.reg_write(UC_ARM64_REG_NZCV,flags)
    target.emu_start(entry,stop,count=4000)
    assert target.reg_read(UC_ARM64_REG_PC)==stop
    assert target.reg_read(UC_ARM64_REG_SP)==0x2fff0
    actual=[target.reg_read(UC_ARM64_REG_W0+i) for i in range(16)]+[target.reg_read(UC_ARM64_REG_NZCV)]
    buf=c.create_string_buffer(size)
    assert lib.snapshot(buf)
    if error is not None:
        at,where,changes,writes=error
        assert fault.value==where,(hex(words[0]),hex(fault.value),hex(where))
        expected=values[:]+[pc+4*at,flags]
        for i,v in changes.items():expected[i]=v
        mem=bytearray(data)
        for offset,value in writes:struct.pack_into('<I',mem,offset,value)
        assert lib.generation()==before+len(writes)
        counts['faults' if where else 'reservation_contract']+=1
    else:
        assert not fault.value,(hex(words[0]),hex(fault.value))
        guest.ctl_flush_tb()
        guest.mem_write(pc,src)
        guest.mem_write(base,data+data[:4096])
        guest.reg_write(UC_ARM_REG_CPSR,flags|0x10)
        for i,v in enumerate(values):guest.reg_write(armregs[i],v)
        guest.emu_start(pc,pc+len(src),count=len(words))
        expected=[guest.reg_read(x) for x in armregs]+[guest.reg_read(UC_ARM_REG_CPSR)&0xf0000000]
        mem=guest.mem_read(base,size)
        counts['states']+=1
    assert actual==expected,([hex(w) for w in words],flags,[(i,hex(a),hex(e)) for i,(a,e) in enumerate(zip(actual,expected)) if a!=e])
    assert buf.raw==mem,(hex(words[0]),flags,'bytes')

def test():
    # Exclusive sequences must clear the reservation on either store outcome.
    # Use the runtime's own generation rules for unrelated writes on device.
    for sizecode in range(4):
        load=0xe1912f9f|(sizecode<<21)
        store=0xe1814f96|(sizecode<<21)
        for seq in [[load,store],[load,0xf57ff01f,store],[load,store,store],
                    [load,store^(9<<16)]]:
            counts['blocks']+=1
            for i in range(16):
                r=[rng.getrandbits(32) for _ in range(15)]
                r[1]=base+256
                r[8]=base+128
                run(seq,r,i<<28)
        # The title runtime requires an exact width match. Unicorn can accept
        # a narrower STREX after LDREXD, so test these against the title rule.
        width=[4,8,1,2][sizecode]
        r=list(range(15))
        r[1]=base+256
        value=int.from_bytes(data[256:256+width],'little')
        changes={2:value&0xffffffff,4:1}
        if width==8:changes[3]=value>>32
        run([load,store^(1<<21)],r,0,(2,0,changes,[]))
    r=list(range(15))
    r[1]=base+size
    run([0xe1912f9f,0xe1814f96],r,0,(1,r[1],{2:int.from_bytes(data[:4],'little')},[]))
    # R1 is the base, R2/3 the data pair, R4 a small offset.
    for cond,(p,w),up in product([0xe,0,1,2,4,6,8,10,12,13],[(1,0),(1,1),(0,0)],[0,1]):
        common=(cond<<28)|(p<<24)|(up<<23)|(w<<21)|0x12000
        for load,byte,shift in product([0,1],[0,1],[None,0,8,1,9,2,10,3,11]):
            offset=7 if shift is None else (1<<25)|(shift<<5)|4
            word=common|0x4000000|(load<<20)|(byte<<22)|offset
            counts['blocks']+=1
            for nzcv in range(16):
                r=[rng.getrandbits(32) for _ in range(15)]
                r[1]=base+4093
                r[4]=8
                # RRX inserts carry. Keep the indexed address in range.
                if shift==3 and nzcv&2 and p:r[1]+=0x80000000
                run([word],r,nzcv<<28)
        for load,op,reg in product([0,1],[1,2,3],[0,1]):
            word=common|(load<<20)|0x90|(op<<5)|(4 if reg else (1<<22)|0x10)
            counts['blocks']+=1
            for nzcv in range(16):
                r=[rng.getrandbits(32) for _ in range(15)]
                r[1]=base+4096 if not load and op>=2 else base+4095
                r[4]=8
                run([word],r,nzcv<<28)
    for cond,p,up,wb,load in product([14,1],[0,1],[0,1],[0,1],[0,1]):
        word=cond<<28|0x080d4507|p<<24|up<<23|wb<<21|load<<20
        counts['blocks']+=1
        for nzcv in range(16):
            r=[rng.getrandbits(32) for _ in range(15)]
            r[13]=base+4096
            run([word],r,nzcv<<28)
    # Includes PC-relative literals, carry after access, offset/destination
    # alias, load into base, same-value writes, wrap and mixed transfers.
    for seq in [[0xe59f2ff8],[0xe5911000],[0xe5811000],[0xe6912002],
                [0xe5812000,0xe5913000,0xe0a34002],[0xe5912000,0xe5812000],
                [0xe2811001,0xe5812001,0xe1d130f1,0xe3530000,0x15813007]]:
        counts['blocks']+=1
        for i in range(16):
            r=[rng.getrandbits(32) for _ in range(15)]
            r[1]=base+4095
            run(seq,r,i<<28)
    r=list(range(15))
    r[1]=base+size-4
    # Last word valid, next page read-only. First STM store survives.
    run([0xe8a1000c],r,0,(0,base+size,{},[(size-4,2)]))
    run([0xe5a12004],r,0,(0,base+size,{},[]))
    run([0xe5812002],r,0,(0,base+size-2,{},[]))
    run([0xe4812004,0xe4813004,0xe2844001],r,0,(1,base+size,{1:base+size},[(size-4,2)]))
    r[1]=base+size+4096-4
    run([0xe8b1000c],r,0,(0,r[1]+4,{},[]))
    run([0xe5b12004],r,0,(0,r[1]+4,{},[]))
    run([0xe5912000],r,0)
    r[1]=0xfffffffe
    run([0xe5912000],r,0,(0,r[1],{},[]))
    run([0x05912000],r,0) # false predicate, no fault
    r[1]=base+1
    run([0xe5112003],r,0,(0,base-2,{},[]))
    for word in [0xe591f000,0xe8bd8000,0xe8a10000,0xe8a10002,0xe5b11004,
                 0xe4b12004,0xe7912014,0xe791200f,0xe1c130d0,0xe1c1e0d0,
                 0xe19121b4,0xe1a10091,0xe1f1209f,0xf5912000,0xe8fd0003,
                 0xe1b13f9f,0xe1912f91,0xe1811f92,0xe1812f92,0xe19f2f9f]:
        assert not lower(struct.pack('<I',word),1,pc),hex(word)
        counts['negative']+=1
    print(counts)
    (here/'differential.json').write_text(json.dumps(counts,indent=2)+'\n')
if __name__=='__main__':test()
