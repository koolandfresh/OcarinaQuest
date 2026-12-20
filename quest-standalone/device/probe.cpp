// In-app CPU compatibility test. Fixed inputs only. No VR or game data.
#include <jni.h>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <sys/mman.h>
#include <sys/resource.h>
#include <unistd.h>
#include "examples.h"
extern "C" uint32_t translate(const uint32_t*,uint32_t,uint32_t,uint32_t*,uint32_t);
extern "C" void invoke(const void*,uint32_t*);
extern "C" const unsigned char reference_a[],reference_b[],reference_end[];

static uint64_t nowNs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC,&ts);
    return uint64_t(ts.tv_sec)*1000000000ULL+ts.tv_nsec;
}
struct Program { uint32_t a[64],b[80]; };
static bool same(const uint32_t* code,uint32_t count,const unsigned char* start,const unsigned char* end) {
    const auto bytes=uintptr_t(end)-uintptr_t(start);
    return count && bytes==sizeof(uint32_t)*(count+1) && !memcmp(start,code,bytes);
}
static bool emit(Program& out) {
    auto a=translate(sample,7,0x1000,out.a,63);
    auto b=translate(sample+7,9,0x2000,out.b,79);
    if(!a || !b || a>=64 || b>=80) return false;
    out.a[a]=out.b[b]=0xd65f03c0; // test wrapper return
    return same(out.a,a,reference_a,reference_b) && same(out.b,b,reference_b,reference_end);
}

// Independent arithmetic reference, including next guest PC and link register.
static void expected(uint32_t* r,bool second) {
    if(!second) {
        uint32_t old=r[0], s=old+r[1], c=s<old;
        bool v=(~(old^r[1])&(s^old)&0x80000000u)!=0;
        r[0]=s;
        r[2]^=(s>>5)|(s<<27);
        r[3]+=c?7u:0u-9u;
        r[4]=s*r[1]+r[2];
        r[5]=r[4]+r[3]+c;
        r[15]=v?0x1030:0x101c;
        r[16]=(s&0x80000000u)|((s==0u)<<30)|(c<<29)|(v<<28);
    } else {
        bool n=r[16]>>31,z=(r[16]>>30)&1,c=(r[16]>>29)&1,v=(r[16]>>28)&1;
        r[6]=z?77:88;
        r[7]+=n?0u-r[6]:r[6];
        if(v)r[8]^=r[7];
        if(c&&!z)r[9]+=r[8];
        r[10]=0xabcd1234;
        if(n==v)r[14]=0x2024;
        r[15]=n==v?0x2010:0x2024;
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_ocarinaquest_lab_optionb_Probe_measure(JNIEnv* env,jclass,jstring name) {
    auto fail=[env](const char* stage,int error=0){
        char msg[192];
        snprintf(msg,sizeof msg,"result=FAIL stage=%s error=%d",stage,error);
        return env->NewStringUTF(msg);
    };
    const long page=sysconf(_SC_PAGESIZE);
    if(page<(long)sizeof(Program))return fail("page");
    Program code{},stored{};
    uint32_t negative[64]={}, bad=0xe5900000; // unsupported guest load
    uint32_t muls=0xe0100291; // multiply with flag update is unsupported
    if(translate(&bad,1,0x1000,negative,64) || translate(sample,7,0x1000,negative,1)
       || translate(&muls,1,0x1000,negative,64))
        return fail("rejection");
    auto start=nowNs();
    if(!emit(code))return fail("assembly_comparison");
    auto generated=nowNs();
    const char* path=env->GetStringUTFChars(name,nullptr);
    if(!path)return nullptr;
    const char* mode="new";
    FILE* f=fopen(path,"rb");
    if(f){
        bool ok=fread(&stored,1,sizeof stored,f)==sizeof stored&&fgetc(f)==EOF&&!ferror(f);
        fclose(f);
        if(ok && !memcmp(&stored,&code,sizeof code)){code=stored;mode="matched";}
        else mode="invalid";
    }
    if(strcmp(mode,"matched")){
        f=fopen(path,"wb");
        bool ok=false;
        if(f){
            ok=fwrite(&code,1,sizeof code,f)==sizeof code;
            ok=(fclose(f)==0)&&ok;
        }
        if(!ok){env->ReleaseStringUTFChars(name,path);return fail("cache_write");}
    }
    env->ReleaseStringUTFChars(name,path);
    // Only the two exact, assembler-checked fragments above can reach this point.
    // One anonymous private page, never concurrently writable and executable.
    void* area=mmap(nullptr,page,PROT_READ|PROT_WRITE,MAP_ANONYMOUS|MAP_PRIVATE,-1,0);
    if(area==MAP_FAILED)return fail("allocate",errno);
    memcpy(area,&code,sizeof code);
    auto p=static_cast<char*>(area);
    __builtin___clear_cache(p,p+sizeof code);
    if(mprotect(area,page,PROT_READ|PROT_EXEC)!=0){
        int reason=errno;munmap(area,page);return fail("read_execute",reason);
    }
    auto begin=nowNs();
    uint32_t seed=1024, completed=0;
    constexpr uint32_t edges[]={0,1,0x7fffffffu,0x80000000u,0xffffffffu};
    for(int k=0;k<2;++k)for(unsigned i=0;i<16384;++i){
        uint32_t regs[17],ref[17];
        for(auto& r:regs){seed=seed*1664525u+1013904223u;r=seed;}
        if(i<400){regs[0]=edges[i/80];regs[1]=edges[(i/16)%5];}
        regs[16]=(i%16)<<28;
        memcpy(ref,regs,sizeof ref);
        expected(ref,k!=0);
        invoke(p+(k?offsetof(Program,b):0),regs);
        if(memcmp(regs,ref,sizeof ref)){munmap(area,page);return fail(k?"block_B":"block_A",i);}
        ++completed;
    }
    auto elapsed=nowNs()-begin;
    if(munmap(area,page)!=0)return fail("release",errno);
    rusage usage{};getrusage(RUSAGE_SELF,&usage);
    char msg[512];
    snprintf(msg,sizeof msg,
        "result=PASS cache=%s blocks=2 states=%u rejects=3 page=%ld code_bytes=%zu emit_ns=%llu checked_loop_ns=%llu process_peak_kib=%ld",
        mode,completed,page,size_t(uintptr_t(reference_end)-uintptr_t(reference_a)),
        (unsigned long long)(generated-start),(unsigned long long)elapsed,usage.ru_maxrss);
    return env->NewStringUTF(msg);
}
