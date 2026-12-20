#pragma once
// Optional ARMv6 integer lowering. Uses memory/bridge.S's saved x19, x23,
// x24 as temporaries, plus x16/x17. x18 is reserved. x20 points to the
// register bank, with the sticky Q bit in a separate word after the FP bank.
constexpr uint32_t wordsPerOp=24;
namespace lab::alu {
constexpr unsigned QWord=51, BankWords=52;
constexpr uint32_t saveFlags=0xd53b4213, restoreFlags=0xd51b4213;
constexpr uint32_t mov(unsigned dst,unsigned src) {
    return 0x2a0003e0u|(src<<16)|dst;
}
constexpr uint32_t extract(unsigned dst,unsigned src,unsigned bit,unsigned width,bool sign=false) {
    return (sign?0x13000000u:0x53000000u)|(bit<<16)|((bit+width-1)<<10)|(src<<5)|dst;
}
constexpr uint32_t insert(unsigned dst,unsigned src,unsigned bit,unsigned width) {
    return 0x33000000u|(((32-bit)&31)<<16)|((width-1)<<10)|(src<<5)|dst;
}
constexpr uint32_t select(unsigned dst,unsigned yes,unsigned no,unsigned cond) {
    return 0x1a800000u|(no<<16)|(cond<<12)|(yes<<5)|dst;
}
// Set NZ from the result; preserve V and the previously prepared carry bit.
inline void nz(Output& out,unsigned result,bool wide=false) {
    out.put((wide?0xea00001fu:0x6a00001fu)|(result<<16)|(result<<5));
    out.put(0xd53b4218); // mrs x24,nzcv
    out.put(insert(24,19,0,30));
    out.put(0xd51b4218); // msr nzcv,x24
}
inline void carryBit(Output& out,unsigned src,unsigned bit) {
    out.put(extract(24,src,bit,1));
    out.put(insert(19,24,29,1));
}
inline void stickyQ(Output& out,unsigned condition) {
    // CSET using the inverse condition. Never clear an earlier saturation.
    out.put(0x1a9f07f8u|((condition^1)<<12));
    out.put(0xb9400000u|(QWord<<10)|(20<<5)|23);
    out.put(0x2a000000u|(24<<16)|(27<<10)|(23<<5)|23);
    out.put(0xb9000000u|(QWord<<10)|(20<<5)|23);
    out.put(restoreFlags);
}
// A32 interprets the low eight bits, not the five-bit native shift modulus.
// Shift by count-1 to expose the last outgoing bit, then finish the shift.
inline void variable(Output& out,unsigned rm,unsigned rs,unsigned type,bool logicalS) {
    out.put(extract(17,rs,0,8));
    const auto skip=out.used;
    out.put(0);
    if(type==3) {
        out.put(0x1ad12c10u|(rm<<5)); // rorv
        if(logicalS)carryBit(out,16,31);
    } else {
        out.put(0x51000638); // sub w24,w17,#1
        out.put(0x7100831f); // cmp w24,#32
        if(type==2) {
            out.literal(23,31);
            out.put(select(24,24,23,3)); // min(count-1,31)
        }
        out.put(0x1ad82010u|(type<<10)|(rm<<5)); // lslv, lsrv or asrv
        if(type!=2)out.put(select(16,16,31,3));
        if(logicalS)carryBit(out,16,type?0:31);
        out.put(0x2a1007f0u|(type<<22)); // orr w16,wzr,w16,shift #1
    }
    out.put(0x14000002); // skip the zero case
    out.words[skip]=0x34000011u|((out.used-skip)<<5);
    out.put(mov(16,rm));
    out.put(restoreFlags); // arithmetic ADC/SBC require the original carry
}

inline bool data(Output& out,uint32_t w,uint32_t pc,bool last) {
    const unsigned rd=(w>>12)&15,rn=(w>>16)&15,rm=w&15,rs=(w>>8)&15;
    const unsigned op=(w>>21)&15,type=(w>>5)&3,amount=(w>>7)&31;
    const bool flags=w&(1<<20),imm=w&(1<<25),reg=!imm&&(w&16);
    const bool test=op>=8&&op<=11,unary=op==13||op==15;
    const bool arith=(op>=2&&op<=7)||op==10||op==11,logicalS=flags&&!arith;
    if((unary&&rn) || (test&&(!flags||rd)) || (reg&&((w&128)||rs==15||rn==15||rm==15)))return false;
    // Only the observed terminal MOV pc,Rm and ADD pc,Rn,Rm. w15 is data,
    // never a native branch target. PC writes with S require exception return.
    if(rd==15 && (!last||flags||imm||(w&0xff0)||rm==15||rn==15||(op!=4&&op!=13)))return false;
    if(logicalS||reg)out.put(saveFlags);
    if(imm) {
        const unsigned rot=(w>>7)&30,value=w&255;
        out.literal(16,rot?((value>>rot)|(value<<(32-rot))):value);
        if(logicalS&&rot)carryBit(out,16,31);
    } else if(reg) {
        variable(out,rm,rs,type,logicalS);
    } else {
        unsigned src=rm;
        if(src==15){out.literal(17,pc+8);src=17;}
        if(type==3 && !amount) {
            out.put(0x1a9f37f0u); // cset w16,cs
            out.put(0x13800610u|(src<<16)); // extr w16,w16,src,#1 (RRX)
        } else if(!amount && type==1)out.put(mov(16,31)); // LSR #32
        else {
            const unsigned shift=(!amount&&type==2)?31:amount;
            out.put(0x2a0003f0u|(type<<22)|(src<<16)|(shift<<10));
        }
        if(logicalS&&(type||amount))
            carryBit(out,src,type==0?32-amount:amount?amount-1:type==3?0:31);
    }
    unsigned a=rn;
    if(a==15){out.literal(17,pc+8);a=17;}
    if(arith) {
        const bool swap=op==3||op==7,sub=op==2||op==3||op==6||op==7||op==10;
        out.put(((op>=5&&op<=7)?0x1a000000u:0x0b000000u)|
                (sub?0x40000000u:0u)|(flags?0x20000000u:0u)|
                ((swap?a:16u)<<16)|((swap?16u:a)<<5)|(test?31:rd));
    } else {
        const unsigned dest=test?23:rd;
        uint32_t code=0;
        switch(op) {
            case 0:case 8:code=0x0a000000u;break;
            case 1:case 9:code=0x4a000000u;break;
            case 12:case 13:code=0x2a000000u;break;
            case 14:code=0x0a200000u;break;
            case 15:code=0x2a200000u;break;
            default:return false;
        }
        out.put(code|(16<<16)|((unary?31u:a)<<5)|dest);
        if(logicalS)nz(out,dest);
    }
    return true;
}

#include "media.inc"

inline bool candidate(uint32_t w) {
    // Preserve the byte-identical fast paths of every earlier milestone.
    if((w&0x0e000010)==0x06000010)return true;
    if(w&0x0c000000)return false;
    if((w&0x0fff0ff0)==0x016f0f10 || (w&0x0f8000f0)==0x00800090 ||
       (w&0x0fd000f0)==0x00100090 || (w&0x0ff00090)==0x01000080 ||
       (w&0x0ff00090)==0x01600080)return true;
    const bool imm=w&(1<<25);
    if(!imm && (w&0x90)==0x90)return false; // bus encodings
    const unsigned op=(w>>21)&15;
    if((w&0x100000) && (op<2||op==8||op==9||op>=12))return true;
    return ((w>>12)&15)==15 || (!imm && ((w&16)||(w&15)==15||(!(w&0xf80)&&(w&0x60))));
}
inline bool lower(Output& out,uint32_t w,uint32_t pc,bool last) {
    if((w&0x0e000010)==0x06000010 || (w&0x0fff0ff0)==0x016f0f10)return media(out,w);
    if((w&0x0f8000f0)==0x00800090 || (w&0x0fd000f0)==0x00100090 ||
       (w&0x0ff00090)==0x01000080 || (w&0x0ff00090)==0x01600080)return multiply(out,w);
    return data(out,w,pc,last);
}
}
