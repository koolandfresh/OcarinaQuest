#define TRIAEVUM_TITLE_AOT_EXPORT __attribute__((visibility("default")))
#include "../control/runtime.h"
#include "triaevum_title_aot_abi.h"
#include <android/log.h>
#include <jni.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>
#include <atomic>
#include <mutex>

extern "C" uint32_t translate(const uint32_t*,uint32_t,uint32_t,uint32_t*,uint32_t);
extern "C" void invoke_memory(const void*,uint32_t*,lab::Context*);
asm(".pushsection .rodata\n.balign 4\n.hidden boundary_map\nboundary_map:\n.incbin \"boundaries.bin\"\n.popsection");
extern "C" const uint32_t boundary_map[];
#define LOG(...) __android_log_print(ANDROID_LOG_INFO,"QuestStandalone",__VA_ARGS__)
namespace {
using namespace Oot3dNativeGame;
using namespace lab::flow;
using Kind=Oot3dWholeAotFlowKind;
constexpr unsigned Base=0x100000, Words=3973120/4, Count=162766;
constexpr size_t CodeSize=4567040;
std::mutex init;
std::atomic_bool ready{};
std::vector<uint32_t> pcs;
// A zero offset denotes a non-entry. The guest cannot supply native addresses.
std::vector<uint32_t> slots;
const uint32_t* code=nullptr;
bool compile(JNIEnv* env,jbyteArray bytes) {
    std::lock_guard guard(init);
    if(ready)return true;
    if(!bytes || env->GetArrayLength(bytes)!=CodeSize)return false;
    std::vector<uint32_t> input(CodeSize/4);
    env->GetByteArrayRegion(bytes,0,CodeSize,reinterpret_cast<jbyte*>(input.data()));
    if(env->ExceptionCheck())return false;
    const long page=sysconf(_SC_PAGESIZE);
    if(page<=0)return false;
    constexpr unsigned cap=32*1024*1024;
    auto* buffer=static_cast<uint32_t*>(mmap(nullptr,cap,PROT_READ|PROT_WRITE,MAP_ANONYMOUS|MAP_PRIVATE,-1,0));
    if(buffer==MAP_FAILED)return false;
    struct Owner{uint32_t* p; ~Owner(){if(p)munmap(p,cap);}} owner{buffer};
    pcs.clear();pcs.reserve(Count);slots.assign(Words,0);
    uint32_t used=1,prev=0;
    for(unsigned i=0;i<Count;i++) {
        const uint32_t packed=boundary_map[i], word=packed&0xfffff, n=packed>>20;
        if(!n || word<prev || word+n>Words || used+24*n+3>cap/4)return false;
        uint32_t pc=Base+4*word;
        auto size=translate(input.data()+word,n,pc,buffer+used,cap/4-used-1);
        if(!size){LOG("Rejected block %x",pc);return false;}
        slots[word]=used;pcs.push_back(pc);
        used+=size;
        buffer[used++]=0xd65f03c0; // return to the trusted bridge
        prev=word+n;
    }
    size_t bytesUsed=((used*4+page-1)/page)*page;
    __builtin___clear_cache(reinterpret_cast<char*>(buffer),reinterpret_cast<char*>(buffer+used));
    if(mprotect(buffer,bytesUsed,PROT_READ|PROT_EXEC))return false;
    if(bytesUsed<cap)munmap(reinterpret_cast<char*>(buffer)+bytesUsed,cap-bytesUsed);
    owner.p=nullptr;
    code=buffer;
    ready=true;
    LOG("Prepared %zu blocks in %zu bytes",pcs.size(),bytesUsed);
    return true;
}
inline uint32_t resolve(uint32_t pc) {
    unsigned off=pc-Base;
    return (off&3) || off>=Words*4 ? 0:slots[off/4];
}

Oot3dWholeAotFlow run(Oot3dWholeAotContext& h,cpu::GuestState& state,lab::Context& bus,uint32_t stop) {
    Oot3dWholeAotExecutionScope scope;
    Oot3dWholeAotFrame frame(state);
    Bank r=pack(state,bus);
    try {
        for(;;) {
            const uint32_t pc=r[15];
            if(pc==stop){unpack(state,r,bus);return Oot3dAotBranch(pc);}
            const auto slot=resolve(pc);
            if(!slot){unpack(state,r,bus);return {Kind::Unsupported,pc,0};}
            bool first=h.BlocksConsumed==0;
            if(!Oot3dAotConsumeBlock(h)){unpack(state,r,bus);return Oot3dAotBlockLimit(h,pc);}
            if(Oot3dAotShouldNotifyBlock(h,pc,first)) {
                unpack(state,r,bus);
                if(!Oot3dAotNotifyBlock(h,frame,pc))return Oot3dAotBlockLimit(h,pc);
                r=pack(state,bus);
            }
            if(external(pc) && h.ExternalCall) {
                unpack(state,r,bus);
                auto out=Oot3dAotCallExternal(h,pc,frame);
                static std::atomic_uint seen{};
                const unsigned mask=pc==0x307bd8?1:pc==0x36c174?2:4;
                if(!(seen.load(std::memory_order_relaxed)&mask) && out.Kind==Kind::Returned &&
                   !(seen.fetch_or(mask)&mask))LOG("Native helper %x returned to %x",pc,out.Pc);
                if(out.Kind!=Kind::Branch && out.Kind!=Kind::Returned)return out;
                state.r[15]=out.Pc;
                r=pack(state,bus);
                // A declined replacement requests the original function body.
                if(out.Kind!=Kind::Branch || out.Pc!=pc)continue;
            }
            invoke_memory(code+slot,r.data(),&bus);
            if(r[50]!=0) {
                unpack(state,r,bus);
                if(r[50]==Service)return Oot3dAotSvc(h,r[15]-4,r[ServiceId]);
                if(r[50]==lab::fp::Fault)return Oot3dAotMemoryFault(h,r[15],bus.fault);
                return {Kind::Unsupported,r[15],r[50]};
            }
        }
    } catch(const Oot3dWholeAotObservableExit& e) {
        Oot3dWholeAotTakeObservableExitSnapshot(e.Pc,&state);
        return Oot3dAotBlockLimit(h,e.Pc);
    }
}
#include "program.inc"
