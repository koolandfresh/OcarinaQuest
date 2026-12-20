#include <jni.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include "../memory/bus.h"
#include "dispatch.h"

#include "examples.h"

extern "C" uint32_t translate(const uint32_t*,uint32_t,uint32_t,uint32_t*,uint32_t);
extern "C" void invoke_memory(const void*,uint32_t*,lab::Context*);
extern "C" const unsigned char ref_begin[],ref_end[];
using namespace lab::flow;
struct Mapping {
    size_t bytes;
    void* page;
    ~Mapping(){if(page!=MAP_FAILED)munmap(page,bytes);}
};

extern "C" JNIEXPORT jstring JNICALL
Java_org_ocarinaquest_lab_flow_Check_measure(JNIEnv* env,jclass) {
    auto fail=[&](const char* stage,unsigned i=0){
        char msg[192];
        snprintf(msg,sizeof msg,"result=FAIL stage=%s index=%u",stage,i);
        return env->NewStringUTF(msg);
    };
    constexpr uint32_t pcs[]={0x1000,0x1004,0x2000,0x200c,0x3000,0x4000,0x4004,
                              0x5000,0x6000,0x6004,0x7000,0x7004,0x8000};
    constexpr unsigned n[]={1,1,3,1,1,1,1,1,1,1,1,1,8};
    static_assert(std::size(pcs)==std::size(n));
    uint32_t buffer[std::size(pcs)][196]={};
    unsigned total=0,offset=0;
    for(unsigned i=0;i<std::size(pcs);++i) {
        if(offset+n[i]>std::size(sample))return fail("input",i);
        unsigned words=translate(sample+offset,n[i],pcs[i],buffer[i],195);
        if(!words || words>=196)return fail("translation",i);
        buffer[i][words++]=0xd65f03c0;
        if(total+words*4>uintptr_t(ref_end)-uintptr_t(ref_begin) ||
           memcmp(ref_begin+total,buffer[i],words*4))return fail("assembler",i);
        total+=4*words;
        offset+=n[i];
    }
    if(total!=uintptr_t(ref_end)-uintptr_t(ref_begin) || offset!=std::size(sample))
        return fail("extent");
    const long page=sysconf(_SC_PAGESIZE);
    if(page<=0)return fail("page");
    const auto size=(sizeof buffer+page-1)/page*page;
    Mapping code{size,mmap(nullptr,size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0)};
    if(code.page==MAP_FAILED)return fail("mmap",errno);
    memcpy(code.page,buffer,sizeof buffer);
    auto ptr=static_cast<char*>(code.page);
    __builtin___clear_cache(ptr,ptr+sizeof buffer);
    if(mprotect(ptr,size,PROT_READ|PROT_EXEC))return fail("protection",errno);
    lab::Context ctx;
    auto& mem=ctx.memory;
    constexpr uint32_t base=0x40000;
    if(!mem.MapRegion({"ram",base,8192,true,false,{}}))return fail("map");
    constexpr uint32_t done=0xfffffff0,sp=base+0x1800;
    const Dispatcher dispatch(pcs,done);
    unsigned blocks=0,checks=0;
    auto invoke=[&](size_t index,Bank& r) {
        invoke_memory(ptr+index*sizeof buffer[0],r.data(),&ctx);
        ++blocks;
    };
    Bank r{};
    auto expect=[&](Stop why,unsigned count,unsigned limit=20) {
        auto result=dispatch.run(r,limit,invoke);
        ++checks;
        return result.why==why && result.blocks==count;
    };
    for(uint32_t bad:{0u,0x1000u,0x2001u}) {
        const uint32_t invalid[]={0x1000,bad};
        if(Dispatcher(invalid,done).run(r,1,invoke).why!=Stop::BadTable)return fail("registry");
    }
    for(uint32_t i=0;i<2048;i++) {
        ctx.fault=0;
        r={};
        r[0]=i;
        r[3]=0x2000;r[4]=i^0xdeadbeef;r[5]=done;r[6]=0x3000;
        r[13]=sp;r[14]=done;r[15]=0x1000;
        r[16]=i<<28;r[51]=(i&16)<<23;r[52]=i*7;r[54]=0x05000210;
        r[18]=i*31;
        Bank original=r;
        if(!expect(Stop::Budget,2,2) || r[15]!=0x3000 || r[14]!=0x200c ||
           r[13]!=sp-8 || r[4]!=i)return fail("nested",i);
        auto expected=original;
        expected[14]=0x200c;expected[15]=done;
        if(!expect(Stop::Returned,3) || r!=expected || ctx.fault)return fail("return",i);
        r[14]=0x3000;r[15]=0x7000;
        if(!expect(Stop::Returned,3) || r[14]!=0x7004)return fail("blx_lr",i);
        r[13]=sp-4;r[15]=0x5000;
        if(!expect(Stop::Returned,2) || r[13]!=sp)return fail("post",i);

        r=original;r[15]=0x4000;
        // A skipped conditional read points outside the mapping.
        r[0]=(r[16]&0x20000000)?0:(sp-4-0x4008)/4;
        if(!expect(Stop::Returned,2) || ctx.fault)return fail("table",i);
        r[15]=0x6000;
        if(!expect(Stop::ServiceCall,1) || r[15]!=0x6004 || r[53]!=0x123 ||
           !expect(Stop::ServiceCall,0))return fail("svc",i);
        r[50]=0;
        if(!expect(Stop::Returned,1))return fail("resume",i);
        r[15]=0x8000;r[8]=i*2654435761u;
        expected=r;
        expected[2]=r[52];expected[7]=r[16]|r[51]|r[54];
        expected[9]=(r[8]&0xff000000)|0x210;
        expected[16]=r[8]&0xf0000000;expected[51]=r[8]&0x08000000;
        expected[54]=expected[9]&0x07ffffff;expected[15]=done;
        if(!expect(Stop::Returned,1) || r!=expected)return fail("system",i);
        r=original;r[15]=0x200c;r[13]=base+8192-4;
        if(!expect(Stop::Fault,1) || r[15]!=0x200c || r[4]!=original[4] ||
           r[13]!=base+8192-4 || ctx.fault!=base+8192 || !expect(Stop::Fault,0))
            return fail("staged_fault",i);
        r=original;r[15]=0x5000;r[13]=0;
        if(!expect(Stop::Fault,1) || r[15]!=0x5000 || r[13] || ctx.fault)
            return fail("null_fault",i);
    }
    r={};r[15]=r[14]=0x3000;
    if(!expect(Stop::Budget,0,0) || !expect(Stop::Budget,8192,8192))return fail("loop");
    for(uint32_t address:{0u,0x1008u,0x1001u,0x1002u,0xfffffffeu}) {
        r[15]=0x3000;r[14]=address;
        if(!expect((address&1)?Stop::Thumb:(address&2)?Stop::Misaligned:Stop::Missing,1)
            || r[15]!=address)return fail("invalid",address);
    }
    char msg[224];
    snprintf(msg,sizeof msg,"result=PASS fragments=13 checks=%u blocks=%u nzcv=16 code_bytes=%u page=%ld",
             checks,blocks,total,page);
    return env->NewStringUTF(msg);
}
