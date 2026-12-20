#pragma once
#include "abi.h"
namespace lab::flow {
static_assert(Q==alu::QWord);
inline bool candidate(uint32_t w) {
    return (w&0x0fffffd0)==0x012fff10 || (w&0x0f000000)==0x0f000000 ||
           (w&0x0fff0fff)==0x010f0000 || (w&0x0ffffff0)==0x0128f000 ||
           (w&0x0f000f00)==0x0e000f00;
}
inline bool lower(Output& out,uint32_t w,uint32_t pc,bool terminal) {
    const unsigned rm=w&15, rd=(w>>12)&15;
    auto load=[&](unsigned dst,unsigned slot){out.put(0xb9400280u|(slot<<10)|dst);};
    auto store=[&](unsigned src,unsigned slot){out.put(0xb9000280u|(slot<<10)|src);};
    if((w&0x0fffffd0)==0x012fff10) {
        if(!terminal || rm==15)return false;
        out.put(alu::mov(15,rm)); // capture before updating LR, including BLX LR
        if(w&32)out.literal(14,pc+4);
    } else if((w&0x0f000000)==0x0f000000) {
        if(!terminal)return false;
        // Resume PC is the default fallthrough. Exit even when the ID is zero.
        out.literal(16,w&0xffffff);
        store(16,ServiceId);
        out.literal(16,Service);
        store(16,fp::Exit);
    } else if((w&0x0ffffff0)==0x0128f000) {
        if(rm==15)return false;
        out.put(0xd51b4200u|rm); // msr nzcv,xRm
        out.literal(16,1u<<27);
        out.put(0x0a100010u|(rm<<5)); // and w16,wRm,w16
        store(16,Q);
        load(16,Preserved);
        out.put(alu::extract(17,rm,24,3));
        out.put(alu::insert(16,17,24,3));
        store(16,Preserved);
    } else {
        if(rd==15)return false;
        switch(w&0x0fff0fff) {
            case 0x010f0000:
                out.put(0xd53b4200u|rd); // mrs xRd,nzcv
                for(unsigned slot=Q;;slot=Preserved) {
                    load(16,slot);
                    out.put(0x2a100000u|(rd<<5)|rd);
                    if(slot==Preserved)break;
                }
                break;
            case 0x0e1d0f70:load(rd,ThreadPointer);break;
            case 0x0e070f9a:out.put(0xd5033f9f);break; // dsb sy
            case 0x0e070fba:out.put(0xd5033fbf);break; // dmb sy
            default:return false;
        }
    }
    return true;
}
}
