#include <jni.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include "bus.h"
#include "examples.h"

extern "C" uint32_t translate(const uint32_t*,uint32_t,uint32_t,uint32_t*,uint32_t);
extern "C" void invoke_memory(const void*,uint32_t*,lab::Context*);
extern "C" const unsigned char a[],b[],c[],d[],e[],f[],g[],h[],finish_blocks[];

struct Mapping {
    size_t bytes;
    void* page;
    ~Mapping(){if(page!=MAP_FAILED)munmap(page,bytes);}
};
extern "C" JNIEXPORT jstring JNICALL
Java_org_ocarinaquest_lab_memory_Check_measure(JNIEnv* env,jclass) {
    using namespace lab;
    auto fail=[&](const char* stage,unsigned i=0){
        char msg[192];
        snprintf(msg,sizeof msg,"result=FAIL stage=%s index=%u",stage,i);
        return env->NewStringUTF(msg);
    };
    const unsigned char* labels[]={a,b,c,d,e,f,g,h,finish_blocks};
    const unsigned n[]={9,4,3,2,2,3,3,3};
    uint32_t buffer[8][160]={};
    unsigned total=0;
    for(unsigned i=0,offset=0;i<8;offset+=n[i++]) {
        unsigned words=translate(sample+offset,n[i],(i+1)*0x1000,buffer[i],159);
        if(!words || words>=160) return fail("translation",i);
        buffer[i][words++]=0xd65f03c0;
        if(words*4!=uintptr_t(labels[i+1])-uintptr_t(labels[i]) ||
           memcmp(labels[i],buffer[i],words*4))return fail("assembler",i);
        total+=4*words;
    }
    const long page=sysconf(_SC_PAGESIZE);
    if(page<=0)return fail("page");
    const auto size=(sizeof buffer+page-1)/page*page;
    Mapping code{size_t(size),mmap(nullptr,size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0)};
    if(code.page==MAP_FAILED)return fail("mmap",errno);
    memcpy(code.page,buffer,sizeof buffer);
    auto ptr=static_cast<char*>(code.page);
    __builtin___clear_cache(ptr,ptr+sizeof buffer);
    if(mprotect(ptr,size,PROT_READ|PROT_EXEC))return fail("protection",errno);
    Context ctx;
    auto& mem=ctx.memory;
    constexpr uint32_t start=0x40000, end=start+8192;
    if(!mem.MapRegion({"ram",start,8192,true,false,{}})||
       !mem.MapRegion({"ro",end,4096,false,false,{}}))return fail("map");
    uint32_t seed=771, checks=0, faults=0;
    uint32_t r[17]{},ref[17]{};
    auto run=[&](unsigned k) {
        ctx.fault=0;
        invoke_memory(ptr+k*sizeof buffer[0],r,&ctx);
        ++checks;
        return memcmp(r,ref,sizeof r)==0;
    };
    for(unsigned i=0;i<4096;i++){
        for(auto& x:r){seed=1664525u*seed+1013904223u;x=seed;}
        r[1]=start+4093+i%8;
        r[8]=3;
        r[16]=(i%16)<<28;
        memcpy(ref,r,sizeof ref);
        uint32_t v=r[2], addr=r[1], carry=(r[16]>>29)&1;
        ref[1]+=6;
        ref[3]=uint32_t(int32_t(int8_t(v)));
        ref[4]=uint32_t(int32_t(int16_t(v>>8)));
        ref[5]=v>>24;
        ref[6]=v&65535;
        ref[7]=v;
        ref[9]=ref[6]+ref[5]+carry;
        ref[15]=0x1024;
        const auto gen=mem.WriteGeneration();
        const bool nz=!(r[16]&0x40000000);
        if(!run(0)||ctx.fault||mem.WriteGeneration()!=gen+2+nz)return fail("scalar",i);
        uint32_t stored;
        if(nz && (!mem.ReadFast(addr+10,&stored)||stored!=v))return fail("predicate",i);

        r[1]=start+640;
        r[13]=start+4096+8;
        memcpy(ref,r,sizeof ref);
        ref[5]=ref[10]=r[2];ref[6]=ref[11]=r[3];
        ref[7]=r[4];ref[8]=r[14];ref[15]=0x2010;
        if(!run(1)||ctx.fault||mem.WriteGeneration()!=gen+7+nz)return fail("stack_pair",i);

        r[1]=end-4;
        memcpy(ref,r,sizeof ref);
        ref[1]=end;ref[15]=0x3004;
        if(!run(2)||ctx.fault!=end||!mem.ReadFast(end-4,&stored)||stored!=v||
           mem.WriteGeneration()!=gen+8+nz)return fail("store_fault",i);
        ++faults;

        r[1]=end+4092;
        memcpy(ref,r,sizeof ref);
        ref[15]=0x4000;
        if(!run(3)||ctx.fault!=end+4096)return fail("load_fault",i);
        ++faults;

        for(unsigned k=5;k<8;k++) {
            r[1]=start+1024;
            r[3]=seed^k;
            if(!mem.ReadFast(r[1],&stored))return fail("exclusive_setup",i);
            memcpy(ref,r,sizeof ref);
            ref[2]=stored;
            ref[4]=k==5?0:1;
            if(k==5)ref[5]=1;
            ref[15]=(k+1)*0x1000+12;
            const auto old=mem.WriteGeneration();
            uint32_t changed;
            if(!run(k)||ctx.fault||mem.WriteGeneration()!=old+(k!=7)||
               !mem.ReadFast(r[1],&changed)||changed!=(k==5?r[3]:stored)||ctx.reservation.size)
                return fail("exclusive",k);
        }
    }
    const uint32_t watch=start+256;
    unsigned seen=0,materialized=0;
    mem.SetWriteObserver([&](uint32_t address,size_t len){if(address==watch&&len==1)++seen;});
    if(!mem.ObserveWrites(watch,1))return fail("observer");
    const std::pair<uint32_t,uint32_t> range[]={{watch,watch+1}};
    mem.SetRangeWatch(range);
    r[1]=watch;r[2]=0x1234;
    memcpy(ref,r,sizeof ref);
    ref[3]=0x34;ref[15]=0x5008;
    for(unsigned pass=0;pass<2;pass++){
        const auto gen=mem.WriteGeneration();
        auto prior=mem.RangeWriteGeneration(watch,1);
        if(!run(4)||ctx.fault||mem.WriteGeneration()!=gen+1||
           !mem.RangeWriteGeneration(watch,1)||mem.RangeWriteGeneration(watch,1)==prior)
            return fail("same_value",pass);
    }
    if(seen!=2||mem.WatchCounters().TypedReads!=2||mem.WatchCounters().TypedWrites!=2)
        return fail("observer_count",seen);
    mem.ClearRangeWatch();
    mem.SetWriteObserver({});
    const std::pair<uint32_t,size_t> deferred[]={{watch,4}};
    if(!mem.DeferWrites(deferred,[&](uint32_t address,std::span<uint8_t> bytes){
        if(address!=watch||bytes.size()!=4)return false;
        memset(bytes.data(),0x85,4);++materialized;return true;
    }))return fail("deferred_setup");
    r[1]=watch-4;
    memcpy(ref,r,sizeof ref);
    ref[1]=watch;ref[2]=0x85858585;ref[3]=ref[2]*2+((ref[16]>>29)&1);ref[15]=0x4008;
    if(!run(3)||ctx.fault||materialized!=1)return fail("deferred_read");
    char msg[240];
    snprintf(msg,sizeof msg,"result=PASS programs=8 cases=%u expected_faults=%u observed_writes=%u deferred_reads=%u code_bytes=%u page=%ld",
             checks,faults,seen,materialized,total,page);
    return env->NewStringUTF(msg);
}
