"""Check statically resolvable edges. Never treat unknown pointers as code."""
from inventory_flow import old,Counter,here
import json
entries={p for p,n in old.blocks}
native={0x307bd8,0x36c174,0x372224}
def audit():
    counts=Counter()
    missing=Counter()
    def route(kind,dst):
        if dst in native:counts['host_boundary']+=1
        elif dst in entries:counts[kind]+=1
        else:missing[kind,dst]+=1
    for p,n in old.blocks:
        end=p+4*n
        w=old.little(end-4)
        fall=w>>28!=14
        if w>>25&7==5:
            link=bool(w&1<<24)
            route('call' if link else 'branch',end+4+((w&0x7fffff)-(w&0x800000))*4)
            fall|=link
        elif w&0xfffffd0==0x12fff10:
            counts['register']+=1
            fall|=bool(w&32)
        elif w>>24&15==15:
            counts['service']+=1
            fall=True
        elif w&0xfff8000==0x8bd8000 or w&0xffff000==0x49df000:
            counts['stack']+=1
        elif w&0xffffff0==0x79ff100:
            counts['table']+=1
        elif w&0xff0fff0 in (0x1a0f000,0x080f000):
            counts['computed']+=1
        else:fall=True
        if fall and end not in entries and w>>24&15==10 and w>>28<14:
            # A complementary pair cannot fall through both branches. Check
            # that only predicated loads/pops and flag-neutral ALU ops intervene.
            previous=old.little(p-4)
            if (previous>>24&15==10 and previous>>28==(w>>28)^1
                and all(old.little(at)>>28==w>>28 and
                    (old.little(at)>>26&3==1 or old.little(at)>>25&7==4 or
                     (old.little(at)>>26&3==0 and not old.little(at)&0x100000))
                    for at in range(p,end-4,4))):
                counts['complementary_pairs']+=1
                continue
        if fall:route('continuation',end)
    print(counts,'unresolved',sum(missing.values()),missing.most_common(8))
    (here/'routes.json').write_text(json.dumps(dict(counts,unresolved=sum(missing.values())),indent=2)+'\n')
    assert not missing
if __name__=='__main__':audit()
