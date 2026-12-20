// Standalone lowering experiment. The original build remains register-only.
// OPTIONB_MEMORY enables the isolated typed bus callback ABI.
// w0..w14 are guest registers, w15 the next guest PC, w16..17 scratch.
// The result is an emulator test fragment, not an ABI-callable function.
#include <stdint.h>
#ifdef _WIN32
#define API __declspec(dllexport)
#else
#define API __attribute__((visibility("default")))
#endif

struct Output {
    uint32_t *words, used;
    void put(uint32_t w) { words[used++]=w; }
    void literal(uint32_t rd, uint32_t value) {
        put(0x52800000u | ((value & 65535u) << 5) | rd);
        if (value >> 16) put(0x72a00000u | ((value >> 16) << 5) | rd);
    }
};

#ifdef OPTIONB_INTEGER
#include "integer/lower.h"
#endif
#ifdef OPTIONB_CONTROL
#include "control/lower.h"
#endif
#ifdef OPTIONB_MEMORY
#include "memory/lower.h"
#ifdef OPTIONB_FLOAT
#include "float/lower.h"
#endif
#ifndef OPTIONB_INTEGER
constexpr uint32_t wordsPerOp = 16;
#endif
#else
#ifndef OPTIONB_INTEGER
constexpr uint32_t wordsPerOp = 8;
#endif
#endif
// Returns word count, 0 if the block must go to another lowering pass.
// Discard all partial output on failure. Allow two extra words for next PC.
extern "C" API uint32_t translate(const uint32_t *input, uint32_t count,
                                  uint32_t pc, uint32_t *dest, uint32_t capacity) {
    if (!input || !dest || (pc & 3) || !count || count > 4096 || capacity < wordsPerOp*count+2) return 0;
    Output out{dest,0};
    out.literal(15,pc+count*4);
    for (uint32_t i=0;i<count;++i) {
        const uint32_t w=input[i], cond=w>>28, rn=(w>>16)&15, rd=(w>>12)&15, rm=w&15;
#ifdef OPTIONB_MEMORY
        if(w==0xf57ff01fu) { lab::clearExclusive(out,pc+4*i); continue; }
#endif
#ifdef OPTIONB_CONTROL
        // PLD immediate is an optional cache hint, never a data read.
        if((w&0xff70f000u)==0xf550f000u) continue;
#endif
        if(cond==15) return 0;
#ifdef OPTIONB_INTEGER
        if((w&0x0fffffffu)==0x0320f000u) continue; // NOP only, never WFI/WFE
#endif
        const uint32_t start=out.used;
        if(cond<14) out.put(0); // patched below to skip one predicated operation
        if ((w&0x0e000000u)==0x0a000000u) {
            // Direct B/BL. Never turn a guest address into a host branch.
            if (i+1!=count) return 0;
            const uint32_t addr=pc+4*i;
            const uint32_t offset=((w&0xffffffu)<<2) | ((w&0x800000u)?0xfc000000u:0u);
            if (w&(1u<<24)) out.literal(14,addr+4);
            out.literal(15,addr+8+offset);
#ifdef OPTIONB_CONTROL
        } else if (lab::flow::candidate(w)) {
            if(!lab::flow::lower(out,w,pc+4*i,i+1==count)) return 0;
#endif
        } else if ((w&0x0fb00000u)==0x03000000u) {
            // MOVW, MOVT
            if(rd==15) return 0;
            const uint32_t val=((w>>4)&0xf000u)|(w&0xfffu);
            out.put(((w&0x00400000u)?0x72a00000u:0x52800000u)|(val<<5)|rd);
        } else if ((w&0x0fd000f0u)==0x00000090u) {
            // MUL/MLA with S clear
            const uint32_t rs=(w>>8)&15;
            const bool accum=(w&(1u<<21))!=0;
            if(rn==15 || rs==15 || rm==15 || rd==15 || (!accum && rd)) return 0;
            out.put(0x1b000000u|(rs<<16)|((accum?rd:31u)<<10)|(rm<<5)|rn);
#ifdef OPTIONB_INTEGER
        } else if (lab::alu::candidate(w)) {
            if(!lab::alu::lower(out,w,pc+4*i,i+1==count)) return 0;
#endif
#ifdef OPTIONB_MEMORY
#ifdef OPTIONB_FLOAT
        } else if ((w&0x0c000e00u)==0x0c000a00u) {
            if (!lab::fp::lower(out,w,pc+4*i)) return 0;
#endif
        } else if (lab::transferEncoding(w)) {
#ifdef OPTIONB_CONTROL
            if (!lab::lowerTransfer(out,w,pc+4*i,i+1==count)) return 0;
#else
            if (!lab::lowerTransfer(out,w,pc+4*i)) return 0;
#endif
#endif
        } else if ((w&0x0c000000u)==0) {
            // Integer data processing. Reject extended encodings, carry shifts,
            // PC writes, and logical flag updates until C/V semantics are proven.
            const uint32_t op=(w>>21)&15;
            const bool flags=w&(1u<<20), immed=w&(1u<<25);
            const bool unary=op==13 || op==15, test=op>=8 && op<=11;
            if(rd==15 || (unary&&rn!=0) || (test&&(!flags || rd)) ||
               (!immed && ((w&16) || rm==15))) return 0;
            uint32_t a=rn, b=rm;
            if (rn==15) {out.literal(17,pc+4*i+8);a=17;}
            if (immed) {
                const uint32_t rot=(w>>7)&30, value=w&255;
                out.literal(16,rot?((value>>rot)|(value<<(32-rot))):value);
                b=16;
            } else if (w&0xff0u) {
                const uint32_t amount=(w>>7)&31, type=(w>>5)&3;
                if (!amount) return 0;
                out.put(0x2a0003f0u|(type<<22)|(rm<<16)|(amount<<10));
                b=16;
            }
            const uint32_t d=test?31:rd;
            if ((op>=2&&op<=7) || op==10 || op==11) {
                const bool swap=op==3 || op==7;
                const bool sub=op==2 || op==3 || op==6 || op==7 || op==10;
                out.put(((op>=5&&op<=7)?0x1a000000u:0x0b000000u) |
                        (sub?0x40000000u:0u)|(flags?0x20000000u:0u)|
                        ((swap?a:b)<<16)|((swap?b:a)<<5)|d);
            } else {
                if(flags) return 0;
                uint32_t base=0;
                switch(op) {
                    case 0: base=0x0a000000u; break;
                    case 1: base=0x4a000000u; break;
                    case 12: case 13: base=0x2a000000u; break;
                    case 14: base=0x0a200000u; break;
                    case 15: base=0x2a200000u; break;
                    default: return 0;
                }
                out.put(base|(b<<16)|((unary?31u:a)<<5)|d);
            }
        } else return 0;
        if(cond<14) dest[start]=0x54000000u|((out.used-start)<<5)|(cond^1);
    }
    return out.used;
}
