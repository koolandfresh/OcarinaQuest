"""Run the private input only in desktop emulation, stopping at the first SVC."""
import check as lab
from check import old,lib,c,C,struct,Bank,here,json,regs
from routes import native
from unicorn import Uc,UC_ARCH_ARM,UC_MODE_ARM,UC_HOOK_INTR,UC_PROT_READ,UC_PROT_EXEC
from unicorn.arm_const import *
base=old.base
size=0x600000
text=old.facts['executable_size']
blocks=sorted(old.blocks)
entry=old.facts['entrypoint']
sp=base+size-0x1000
image=old.code+bytes([0xa5])*(size-len(old.code))
assert base==0x100000 and len(image)==size
src=Uc(UC_ARCH_ARM,UC_MODE_ARM)
src.mem_map(base,size)
src.mem_write(base,image)
src.mem_protect(base,text,UC_PROT_READ|UC_PROT_EXEC)
src.reg_write(UC_ARM_REG_CPSR,0x10)
src.reg_write(UC_ARM_REG_C1_C0_2,0xf00000)
src.reg_write(UC_ARM_REG_FPEXC,1<<30)
src.reg_write(UC_ARM_REG_SP,sp)
traps=[]
def interrupt(em,kind,_):
    traps.append((kind,em.reg_read(UC_ARM_REG_PC)))
    em.emu_stop()
src.hook_add(UC_HOOK_INTR,interrupt)
src.emu_start(entry,0,count=1000000)
assert len(traps)==1 and traps[0][0]==2,traps
stop=traps[0][1]
assert old.little(stop-4)>>24==0xef
print('A32 reached service',hex(stop-4),hex(old.little(stop-4)&0xffffff),flush=True)
lib.startup_map.restype=lib.startup_read.restype=c.c_bool
assert lib.startup_map(image,size,text)
slots=(C*len(blocks))(*(p for p,n in blocks))
bank=Bank()
bank[13]=sp
bank[15]=entry
bank[54]=0x10
visited=set()
errors=[]
word_cache={}
@c.CFUNCTYPE(c.c_bool,C,c.POINTER(C))
def step(index,r):
    try:
        p,n=blocks[index]
        assert p==r[15] and p not in native
        visited.add(p)
        lab.pc=p
        if p not in word_cache:word_cache[p]=[old.little(p+4*i) for i in range(n)]
        result=Bank(*lab.run(word_cache[p],r[:55]))
        c.memmove(r,result,c.sizeof(Bank))
        return True
    except Exception as error:
        errors.append((index,repr(error)))
        return False
count=C()
ok=lib.startup_trace(slots,len(blocks),bank,step,c.byref(count))
assert ok and not errors,(errors,hex(bank[15]),bank[50],hex(lab.fault.value),count.value)
expected=[src.reg_read(k) for k in regs]+[src.reg_read(UC_ARM_REG_CPSR)&0xf0000000,src.reg_read(UC_ARM_REG_FPSCR)]
expected.extend(src.reg_read(UC_ARM_REG_S0+k) for k in range(32))
expected.extend([3,src.reg_read(UC_ARM_REG_CPSR)&0x08000000,0,old.little(stop-4)&0xffffff,0x10])
assert list(bank)==expected,[(k,hex(a),hex(b)) for k,(a,b) in enumerate(zip(bank,expected)) if a!=b]
actual=c.create_string_buffer(size-text)
assert lib.startup_read(base+text,actual,size-text)
assert src.mem_read(base+text,size-text)==actual.raw
result=dict(blocks=count.value,unique_blocks=len(visited),service_id=bank[53],matched_state_words=len(expected),matched_writable_bytes=size-text)
print(result)
(here/'startup.json').write_text(json.dumps(result,indent=2)+'\n')
