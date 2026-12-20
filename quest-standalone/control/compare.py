"""Preflight the hardware allowlist before deploying the temporary probe."""
from scan_control import here,struct,lower
sample=(here/'examples.bin').read_bytes()
oracle=(here/'oracle.bin').read_bytes()
pos=0
emitted=b''
for pc,n in [(0x1000,1),(0x1004,1),(0x2000,3),(0x200c,1),(0x3000,1),(0x4000,1),(0x4004,1),(0x5000,1),(0x6000,1),(0x6004,1),(0x7000,1),(0x7004,1),(0x8000,8)]:
    part=lower(sample[pos:pos+4*n],n,pc)
    assert part
    emitted+=part+struct.pack('<I',0xd65f03c0)
    pos+=n*4
for offset in range(0,len(emitted),4):
    a=emitted[offset:offset+4]
    b=oracle[offset:offset+4]
    if a!=b:print(offset,a.hex(),b.hex())
assert emitted==oracle and pos==len(sample)
print('Verified',len(emitted),'bytes')
