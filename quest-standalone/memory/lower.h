#pragma once
#include "transfer.h"
namespace lab {
inline bool transferEncoding(uint32_t w) {
    return (w&0x0c000000)==0x04000000 || (w&0x0e000000)==0x08000000 ||
           (w&0x0f800ff0)==0x01800f90 ||
           ((w&0x0e000090)==0x90 && (w&0x60));
}

inline void callBus(Output& out,uint32_t desc,uint32_t pc) {
    out.literal(16,desc);
    // x21 is the fixed bridge, x23 preserves the caller's return address.
    out.put(0xaa1e03f7u); // mov x23,x30
    out.put(0xd63f02a0u); // blr x21
    out.put(0xaa1703feu); // mov x30,x23
    auto ok=out.used;
    out.put(0);
    out.literal(15,pc);
    out.put(0xd65f03c0u); // fault exits this fragment immediately
    out.words[ok]=0x34000010u|((out.used-ok)<<5); // cbz w16,success
}
inline void clearExclusive(Output& out,uint32_t pc) {
    out.literal(17,0);
    callBus(out,Clear,pc);
}

// Emit the index arithmetic without touching NZCV. w17 holds the updated
// base even for post-indexed loads whose destination aliases the offset.
inline bool lowerTransfer(Output& out,uint32_t w,uint32_t pc,bool terminal=false) {
    const uint32_t rn=(w>>16)&15, rt=(w>>12)&15, rm=w&15;
    const bool pre=w&(1<<24), up=w&(1<<23), bit22=w&(1<<22);
    const bool wb=w&(1<<21), load=w&(1<<20);
    uint32_t desc=(rn<<4)|(load?Load:0)|(!pre?Post:0);
    if ((w&0x0f800ff0)==0x01800f90) {
        const unsigned data=load?rt:rm, width=((w>>21)&3)^2;
        if (rn==15 || rt==15 || data==15 || (load && rm!=15)) return false;
        if (width==3 && ((data&1) || data>=14)) return false;
        if (!load && (rt==rn || rt==data || (width==3 && rt==data+1))) return false;
        desc=Exclusive|(width<<WidthShift)|(load?Load:0)|(rn<<4)|rt;
        out.literal(17,data);
    } else if ((w&0x0e000000)==0x08000000) {
        const uint32_t mask=w&0xffff;
        if (bit22 || rn==15 || !mask || (wb && (mask&(1u<<rn)))) return false;
        if ((mask&0x8000) && (!terminal || !load)) return false;
        desc|=Multiple|(!up?Down:0)|(wb?Update:0);
        out.literal(17,mask);
    } else {
        const bool extra=(w&0x0c000000)==0, reg=extra?!bit22:bool(w&(1<<25));
        const unsigned op=(w>>5)&3;
        const bool pair=extra && !load && op>=2;
        const bool update=wb || !pre;
        const bool pcLoad=terminal && rt==15 && !extra && !bit22 && load;
        if ((!pre && wb) || (rt==15 && !pcLoad) || (update && rn==rt)) return false;
        if (pair && ((rt&1) || rt>=14 || (update && rn==rt+1))) return false;
        if (rn==15 && ((reg && !pcLoad) || update || !(load || (pair && op==2)))) return false;
        if (reg && (rm==15 || (extra ? (w&0xf00) : (w&16)))) return false;
        if (pair && reg && op==2 && (rm==rt || rm==rt+1)) return false;
        unsigned width=extra?(pair?3:op==2?0:1):(bit22?0:2);
        desc|=rt|(update?Update:0)|(width<<WidthShift);
        if (pair && op==2) desc|=Load;
        if (extra && load && op>=2) desc|=Signed;
        if (rn==15) out.literal(17,pc+8);
        uint32_t base=rn==15?17:rn;
        if (!reg) {
            uint32_t off=extra?((w>>4)&0xf0)|(w&15):w&0xfff;
            out.put((up?0x11000000u:0x51000000u)|(off<<10)|(base<<5)|17);
        } else {
            unsigned shift=extra?0:(w>>5)&3, amount=extra?0:(w>>7)&31;
            uint32_t index=rm;
            if (!amount && shift==1) index=31; // LSR #32
            if (!amount && shift==2) amount=31; // ASR #32
            if (shift==3) {
                if (amount) out.put(0x13800000u|(rm<<16)|(amount<<10)|(rm<<5)|16);
                else {
                    out.put(0x1a9f37f0u); // cset w16,cs
                    out.put(0x13800000u|(rm<<16)|(1<<10)|(16<<5)|16); // RRX
                }
                index=16;
                shift=amount=0;
            }
            out.put((up?0x0b000000u:0x4b000000u)|(shift<<22)|(index<<16)|
                    (amount<<10)|(base<<5)|17);
        }
    }
    callBus(out,desc,pc);
    return true;
}
}
