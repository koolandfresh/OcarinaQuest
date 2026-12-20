#include <jni.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include "../memory/bus.h"
#include "recomp/a32_vfp_scalar.h"
#include "abi.h"
#include "examples.h"

extern "C" uint32_t translate(const uint32_t*,uint32_t,uint32_t,uint32_t*,uint32_t);
extern "C" void invoke_memory(const void*,uint32_t*,lab::Context*);
extern "C" const unsigned char ref_a[],ref_b[],ref_c[],ref_d[],ref_e[],ref_end[];
using namespace lab::fp;
namespace a32=oot3d::recomp::a32;
struct Mapping {
    size_t bytes;
    void* page;
    ~Mapping(){if(page!=MAP_FAILED)munmap(page,bytes);}
};
using Bank=std::array<uint32_t,BankWords>;
static bool scalar(a32::GuestState& state,unsigned index) {
    return a32::ExecuteVfpScalar(sample[index],0,state).kind==a32::ExitKind::Fallthrough;
}
extern "C" JNIEXPORT jstring JNICALL
Java_org_ocarinaquest_lab_fp_Check_measure(JNIEnv* env,jclass) {
    auto fail=[&](const char* stage,unsigned i=0){
        char msg[192];
        snprintf(msg,sizeof msg,"result=FAIL stage=%s index=%u",stage,i);
        return env->NewStringUTF(msg);
    };
    const unsigned char* labels[]={ref_a,ref_b,ref_c,ref_d,ref_e,ref_end};
    const unsigned n[]={9,5,3,5,2};
    uint32_t buffer[5][160]={};
    unsigned total=0;
    for(unsigned i=0,offset=0;i<5;offset+=n[i++]) {
        unsigned words=translate(sample+offset,n[i],(i+1)*0x1000,buffer[i],159);
        if(!words || words>=160)return fail("translation",i);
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
    constexpr uint32_t edge[]={0,0x80000000,1,0x007fffff,0x00800000,0x80800000,
        0x3f800000,0xbf800000,0x7f7fffff,0xff7fffff,0x7f800000,0xff800000,
        0x7fc12345,0x7f812345,0x40000000,0x33800000};
    uint32_t seed=442,checks=0;
    Bank r{},expected{};
    auto test=[&](unsigned k){
        ctx.fault=0;
        invoke_memory(ptr+k*sizeof buffer[0],r.data(),&ctx);
        ++checks;
        return r==expected;
    };
    for(unsigned i=0;i<8192;i++){
        for(auto& x:r){seed=1664525u*seed+1013904223u;x=seed;}
        if(i<4096){r[0]=edge[(i>>4)&15];r[1]=edge[(i>>8)&15];}
        r[16]&=0xf0000000;
        r[Fpscr]=((i&15)<<22)|(r[Fpscr]&0xf000009f);
        r[Exit]=0;
        a32::GuestState state{};
        state.fpscr=r[Fpscr];
        state.vfp[0]=r[0];state.vfp[1]=r[1];
        if(!scalar(state,2)||!scalar(state,3)||!scalar(state,5))return fail("reference32",i);
        expected=r;
        std::copy_n(state.vfp.begin(),4,expected.begin()+S);
        expected[3]=state.vfp[3];
        expected[Fpscr]=expected[5]=state.fpscr;
        expected[16]=state.fpscr&0xf0000000;
        if(expected[16]==0x20000000)expected[4]=77;
        expected[15]=0x1024;
        if(!test(0))return fail("arithmetic_and_flags",i);

        r[1]=base+4088;r[13]=base+6144;
        expected=r;
        expected[S+30]=expected[S+2]=expected[2]=r[S];
        expected[S+31]=expected[S+3]=expected[3]=r[S+1];
        expected[15]=0x2014;
        auto gen=mem.WriteGeneration();
        if(!test(1)||mem.WriteGeneration()!=gen+3)return fail("stack_and_aliases",i);

        r[S+2]=r[6];r[S+3]=r[7];
        state.fpscr=r[Fpscr];
        std::copy_n(r.begin()+S,32,state.vfp.begin());
        if(!scalar(state,14)||!scalar(state,15))return fail("reference64",i);
        expected=r;
        std::copy_n(state.vfp.begin(),32,expected.begin()+S);
        expected[4]=state.vfp[7];
        expected[Fpscr]=state.fpscr;
        expected[15]=0x300c;
        if(!test(2))return fail("double_conversion",i);

        r[2]=((i&15)<<22)|(r[2]&0xf000009f);
        state.fpscr=r[2];
        if(!scalar(state,18)||!scalar(state,19)||!scalar(state,20))return fail("reference_div",i);
        expected=r;
        std::copy_n(state.vfp.begin(),32,expected.begin()+S);
        expected[Fpscr]=expected[3]=state.fpscr;
        expected[15]=0x4014;
        if(!test(3))return fail("division_sqrt_int",i);
    }
    r[1]=base+8192;
    expected=r;
    expected[Exit]=Fault;
    expected[15]=0x5000;
    if(!test(4)||ctx.fault!=base+8192)return fail("memory_fault");
    r[Exit]=Normal;r[2]=0x10000;
    expected=r;
    expected[Fpscr]=r[2];
    expected[Exit]=Unsupported;
    expected[15]=0x4004;
    if(!test(3))return fail("unsupported_mode");
    char msg[224];
    snprintf(msg,sizeof msg,"result=PASS programs=5 cases=%u edge_pairs=256 fpscr_modes=16 code_bytes=%u expected_stops=2 page=%ld",
             checks,total,page);
    return env->NewStringUTF(msg);
}
