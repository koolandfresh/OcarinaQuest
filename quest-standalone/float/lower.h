#pragma once
#include "abi.h"

namespace lab::fp {
inline void bank(Output& out,bool read,unsigned reg,unsigned word) {
    // Only fixed, statically bounded offsets into the register bank at x20.
    out.put((read?0xb9400000u:0xb9000000u)|(word<<10)|(20<<5)|reg);
}
inline Op scalar(uint32_t w) {
    switch(w&0x0fb00f50) {
        case 0xe000a00:return Mla;
        case 0xe000a40:return Mls;
        case 0xe100a40:return Nmla;
        case 0xe100a00:return Nmls;
        case 0xe200a00:return Mul;
        case 0xe200a40:return Nmul;
        case 0xe300a00:return Add;
        case 0xe300a40:return Sub;
        case 0xe800a00:return Div;
    }
    switch(w&0x0fbf0fd0) {
        case 0xeb00ac0:return Abs;
        case 0xeb10a40:return Neg;
        case 0xeb10ac0:return Sqrt;
        case 0xeb80ac0:return FromSigned;
        case 0xeb80a40:return FromUnsigned;
        case 0xebd0ac0:return ToSigned;
        case 0xebc0ac0:return ToUnsigned;
        case 0xeb40a40:return Compare;
        case 0xeb40ac0:return CompareE;
        case 0xeb50a40:return (w&0x2f)?Invalid:Zero;
        case 0xeb50ac0:return (w&0x2f)?Invalid:ZeroE;
    }
    return Invalid;
}
// Mirror the pinned VfpBinary64Supported filter in the freestanding emitter.
// A double operand must fit D0-D15, including when the other operand is S.
inline bool binary64(uint32_t w) {
    switch(w&0x0fb00f50) {
        case 0xe000b00:case 0xe000b40:case 0xe200b00:case 0xe300b00:
        case 0xe300b40:case 0xe800b00:return !(w&0x4000a0);
    }
    switch(w&0x0fbf0fd0) {
        case 0xeb50b40:case 0xeb50bc0:return !(w&0x40002f);
        case 0xeb10b40:case 0xeb10bc0:case 0xeb40b40:case 0xeb40bc0:
            return !(w&0x400020);
        case 0xeb80b40:case 0xeb80bc0:case 0xeb70ac0:return !(w&0x400000);
        case 0xebd0bc0:case 0xebc0bc0:case 0xeb70bc0:return !(w&0x20);
    }
    return false;
}
inline bool lower(Output& out,uint32_t w,uint32_t pc) {
    const unsigned rt=(w>>12)&15,rn=(w>>16)&15;
    const unsigned d=rt*2+((w>>22)&1),n=rn*2+((w>>7)&1),m=(w&15)*2+((w>>5)&1);
    const bool load=w&(1<<20),dbl=w&256;
    if ((w&0x0fbf0ed0)==0xeb00a40) {
        if(dbl && ((d|m)&1))return false;
        for(unsigned i=0;i<=unsigned(dbl);i++) {
            bank(out,true,16,S+m+i);
            bank(out,false,16,S+d+i);
        }
    } else if ((w&0x0fe00fd0)==0xc400b10) {
        if(rt==15 || rn==15 || (m&1) || (load && rt==rn))return false;
        bank(out,load,rt,S+m);
        bank(out,load,rn,S+m+1);
    } else if ((w&0x0fe00f7f)==0xe000a10) {
        if(rt==15)return false;
        bank(out,load,rt,S+n);
    } else if ((w&0x0fef0fff)==0xee10a10) {
        if(!load && rt==15)return false;
        bank(out,load,rt==15?16:rt,Fpscr);
        if(rt==15)out.put(0xd51b4210); // msr nzcv,x16
    } else if ((w&0x0e000e00)==0xc000a00) {
        const bool up=w&(1<<23),pre=w&(1<<24),wb=w&(1<<21);
        const unsigned count=w&255;
        if(dbl && (d&1))return false;
        if(pre && !wb) {
            if(rn==15 && !load)return false;
            if(rn==15)out.literal(17,pc+8);
            out.put((up?0x11000000u:0x51000000u)|(count<<12)|((rn==15?17:rn)<<5)|17);
            callBus(out,descriptor(dbl?(load?Read64:Write64):(load?Read32:Write32),d),pc);
        } else {
            if(rn==15 || !count || d+count>32 || (dbl && (count&1)) || pre==up)return false;
            const bool push=pre && !load && rn==13;
            const bool pop=!pre && load && wb && rn==13;
            Op op=push?Push:pop?Pop:load?ReadList:WriteList;
            out.literal(17,count|(pre?256:0)|(wb?512:0));
            callBus(out,descriptor(op,d,rn),pc);
        }
    } else if (Op op=scalar(w);op!=Invalid) {
        out.literal(17,m);
        callBus(out,descriptor(op,d,n),pc);
    } else if (binary64(w)) {
        // The same narrowly scoped binary64 helper used by whole_aot_cpp.py.
        out.literal(17,w);
        callBus(out,descriptor(Binary64),pc);
    } else return false;
    return true;
}
}
