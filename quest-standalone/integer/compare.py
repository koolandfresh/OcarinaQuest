"""Preflight the hardware allowlist before deploying the temporary probe."""
from scan_integer import here,struct,lower
sample=(here/'examples.bin').read_bytes()
oracle=(here/'oracle.bin').read_bytes()
pos=0
emitted=b''
for i,n in enumerate([4,4,4,7,3],1):
    part=lower(sample[pos:pos+4*n],n,i*4096)
    assert part
    emitted+=part+struct.pack('<I',0xd65f03c0)
    pos+=n*4
for offset in range(0,len(emitted),4):
    a=emitted[offset:offset+4]
    b=oracle[offset:offset+4]
    if a!=b:print(offset,a.hex(),b.hex())
assert emitted==oracle and pos==len(sample)
print('Verified',len(emitted),'bytes')
