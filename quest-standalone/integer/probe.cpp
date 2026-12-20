#include <jni.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include "../memory/bus.h"
#include "recomp/a32_core_internal.h"

#include "examples.h"

extern "C" uint32_t translate(const uint32_t*,uint32_t,uint32_t,uint32_t*,uint32_t);
extern "C" void invoke_memory(const void*,uint32_t*,lab::Context*);
extern "C" const unsigned char ref_a[],ref_b[],ref_c[],ref_d[],ref_e[],ref_end[];
constexpr unsigned BankWords=52;
namespace a32=oot3d::recomp::a32;
struct Mapping {
    size_t bytes;
    void* page;
    ~Mapping(){if(page!=MAP_FAILED)munmap(page,bytes);}
};
using Bank=std::array<uint32_t,BankWords>;
extern "C" JNIEXPORT jstring JNICALL
Java_org_ocarinaquest_lab_alu_Check_measure(JNIEnv* env,jclass) {
    auto fail=[&](const char* stage,unsigned i=0){
        char msg[192];
        snprintf(msg,sizeof msg,"result=FAIL stage=%s index=%u",stage,i);
        return env->NewStringUTF(msg);
    };
    const unsigned char* labels[]={ref_a,ref_b,ref_c,ref_d,ref_e,ref_end};
    const unsigned n[]={4,4,4,7,3};
    uint32_t buffer[5][192]={};
    unsigned total=0;
    for(unsigned i=0,offset=0;i<5;offset+=n[i++]) {
        unsigned words=translate(sample+offset,n[i],(i+1)*0x1000,buffer[i],191);
        if(!words || words>=192)return fail("translation",i);
        buffer[i][words++]=0xd65f03c0;
        if(words*4!=uintptr_t(labels[i+1])-uintptr_t(labels[i]) ||
           memcmp(labels[i],buffer[i],words*4))return fail("assembler",i);
        total+=4*words;
    }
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
    // All examples are register-only. The pinned reference takes a bus
    // parameter, but the tests must not change its write generation.
    const auto generation=mem.WriteGeneration();
    constexpr uint32_t shifts[]={0,1,2,15,16,30,31,32,33,63,64,65,128,255,256,0xffffffff};
    constexpr uint32_t edges[]={0,1,0xffffffff,0x80000000,0x7fffffff,0x80000001,
        0x7ffffffe,0x12345678,0x80007fff,0xffff,0x8000,31,32,33,255,256};
    uint32_t seed=713,checks=0,saturations=0;
    for(unsigned i=0;i<4096;i++) {
        for(unsigned k=0,offset=0;k<5;offset+=n[k++]) {
            Bank r{};
            for(auto& x:r){seed=1664525u*seed+1013904223u;x=seed;}
            if(i<2048) {
                r[0]=edges[i/16%16]; r[1]=edges[i/128];
                r[8]=r[9]=0x7fff;
                r[10]=(i&1)?0x7fffffff:1;
            }
            if(k==1)r[0]=shifts[i/16%16];
            if(k==4)r[6]=0x9000+4*i;
            r[16]=(i&15)<<28;
            r[51]=((i>>4)&1)<<27;
            r[50]=0;
            a32::GuestState state{};
            std::copy_n(r.begin(),16,state.r.begin());
            state.cpsr=r[16]|r[51];
            for(unsigned j=0;j<n[k];j++) {
                const auto raw=sample[offset+j],cond=raw>>28;
                const uint32_t pc=(k+1)*0x1000+4*j;
                if((cond==4 && !(state.cpsr&0x80000000)) ||
                   (cond==1 && (state.cpsr&0x40000000))) {
                    state.r[15]=pc+4;
                    continue;
                }
                if(cond!=14 && cond!=4 && cond!=1)return fail("predicate",offset+j);
                const auto flow=a32::internal::ExecuteCoreAlu(raw,pc,state,mem);
                if(flow.kind!=a32::ExitKind::Fallthrough &&
                   !(k==4 && j==2 && flow.kind==a32::ExitKind::Branch))
                    return fail("reference",offset+j);
            }
            Bank expected=r;
            std::copy_n(state.r.begin(),16,expected.begin());
            expected[16]=state.cpsr&0xf0000000;
            expected[51]=state.cpsr&0x08000000;
            if(!r[51] && expected[51])++saturations;
            invoke_memory(ptr+k*sizeof buffer[0],r.data(),&ctx);
            if(r!=expected)return fail("registers",i*5+k);
            ++checks;
        }
    }
    if(!saturations || generation!=mem.WriteGeneration())return fail("invariants");
    char msg[224];
    snprintf(msg,sizeof msg,"result=PASS programs=5 cases=%u nzcv=16 shift_counts=16 new_q=%u code_bytes=%u page=%ld",
             checks,saturations,total,page);
    return env->NewStringUTF(msg);
}
