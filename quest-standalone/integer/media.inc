// Included inside lab::alu. Capture all inputs before writing an overlapping
// destination. Operations that use host condition flags restore them on exit.
inline bool multiply(Output& out,uint32_t w) {
    const unsigned hi=(w>>16)&15,lo=(w>>12)&15,rs=(w>>8)&15,rm=w&15;
    if(hi==15||lo==15||rs==15||rm==15)return false;
    if((w&0x0f8000f0)==0x00800090) {
        if(hi==lo)return false;
        const bool accum=w&(1<<21),flag=w&(1<<20);
        if(accum)out.put(0xaa000000u|(hi<<16)|(32<<10)|(lo<<5)|17);
        // SMADDL / UMADDL, then split the full result.
        out.put(((w&(1<<22))?0x9b200000u:0x9ba00000u)|(rs<<16)|
                ((accum?17u:31u)<<10)|(rm<<5)|16);
        out.put(mov(lo,16));
        out.put(0xd360fe00u|hi); // lsr xHi,x16,#32
        if(flag){out.put(saveFlags);nz(out,16,true);}
    } else if((w&0x0fd000f0)==0x00100090) {
        const bool accum=w&(1<<21);
        if(!accum&&lo)return false;
        out.put(0x1b000000u|(rs<<16)|((accum?lo:31u)<<10)|(rm<<5)|hi);
        out.put(saveFlags);
        nz(out,hi);
    } else {
        const bool accum=(w&0x0ff00090)==0x01000080;
        if(!accum&&lo)return false;
        out.put(extract(16,rm,(w&32)?16:0,16,true));
        out.put(extract(17,rs,(w&64)?16:0,16,true));
        out.put(0x1b117e00u|(accum?16u:hi)); // mul wD,w16,w17
        if(accum) {
            out.put(saveFlags);
            out.put(0x2b000200u|(lo<<16)|hi); // adds wHi,w16,wLo
            stickyQ(out,6); // VS
        }
    }
    return true;
}

inline bool media(Output& out,uint32_t w) {
    const unsigned rd=(w>>12)&15,rn=(w>>16)&15,rm=w&15,amount=(w>>7)&31;
    if(rd==15||rm==15)return false;
    switch(w&0x0fff0ff0) {
        case 0x016f0f10:out.put(0x5ac01000u|(rm<<5)|rd);return true; // CLZ
        case 0x06bf0f30:out.put(0x5ac00800u|(rm<<5)|rd);return true; // REV
        case 0x06bf0fb0:out.put(0x5ac00400u|(rm<<5)|rd);return true; // REV16
        case 0x06ff0fb0:
            out.put(0x5ac00400u|(rm<<5)|16);
            out.put(extract(rd,16,0,16,true));return true;
    }
    if((w&0x0fa003f0)==0x06a00070) { // S/UXTB, S/UXTH and add variants
        const unsigned rotate=(w>>10&3)*8;
        if(rotate)out.put(0x2a0003f0u|(3u<<22)|(rm<<16)|(rotate<<10));
        out.put(extract(rn==15?rd:16,rotate?16:rm,0,(w&0x100000)?16:8,!(w&0x400000)));
        if(rn!=15)out.put(0x0b100000u|(rn<<5)|rd);
        return true;
    }
    if((w&0x0fe00030)==0x06e00010) { // USAT
        unsigned bits=(w>>16)&31;
        bool asr=w&64;
        out.put(saveFlags);
        out.put(0x2a0003f0u|(asr?0x800000u:0u)|(rm<<16)|(((asr&&!amount)?31:amount)<<10));
        out.literal(17,(1u<<bits)-1);
        out.put(0x7100021f); // cmp w16,#0
        out.put(select(24,16,31,5)); // PL
        out.put(0x6b11031f); // cmp w24,w17
        out.put(select(rd,24,17,9)); // LS
        out.put(0x6b00021fu|(rd<<16)); // cmp w16,wRd
        stickyQ(out,1); // NE
        return true;
    }
    if(rn==15)return false;
    if((w&0x0ff00030)==0x06800010) { // PKHBT/PKHTB
        if(w&64) {
            out.put(0x2a8003f0u|(rm<<16)|((amount?amount:31)<<10));
            out.put(mov(17,rn));
            out.put(insert(17,16,0,16));
            out.put(mov(rd,17));
        } else {
            out.put(0x2a0003f0u|(rm<<16)|(amount<<10));
            out.put(insert(16,rn,0,16));
            out.put(mov(rd,16));
        }
        return true;
    }
    if((w&0x0ff00ff0)==0x06600ff0) { // UQSUB8, independent unsigned lanes
        out.put(saveFlags);
        for(unsigned bit=0;bit<32;bit+=8) {
            out.put(extract(16,rn,bit,8));
            out.put(extract(24,rm,bit,8));
            out.put(0x6b180210); // subs w16,w16,w24
            out.put(select(bit?16:17,16,31,2)); // HS
            if(bit)out.put(insert(17,16,bit,8));
        }
        out.put(mov(rd,17));
        out.put(restoreFlags);
        return true;
    }
    return false;
}
