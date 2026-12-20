"""Emit block boundaries only. No title instruction bytes or user paths."""
from pathlib import Path
import struct
src=Path(__file__).resolve().parent.parent/'blocks.private'
blocks=sorted(tuple(map(int,line.split())) for line in src.read_text().splitlines())
assert len(blocks)==162766 and sum(n for pc,n in blocks)==924535
end=0x100000
with open('boundaries.bin','wb') as out:
    for pc,n in blocks:
        assert pc>=end and pc%4==0 and 0<n<4096
        end=pc+n*4
        assert end<=0x4ca000
        out.write(struct.pack('<I',(pc-0x100000)//4 | n<<20))
print('Private inventory validated',len(blocks),'entries')
