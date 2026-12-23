// Windows EUR fallback. Only block boundaries are embedded. The guest words
// come from the player's verified cartridge and are never executed as host code.
#define NOMINMAX
#define TRIAEVUM_TITLE_AOT_EXPORT __declspec(dllexport)
#include "../../quest-standalone/control/runtime.h"
#include "triaevum_title_aot_abi.h"
#include "recomp/a32_core.h"
#include "recomp/a32_vfp_transport.h"
#include "recomp/a32_vfp_scalar.h"
#include "recomp/a32_vfp_binary64.h"
#include <windows.h>
#include <bcrypt.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <vector>
#include <cstdio>
#define LOG(...) do { std::fprintf(stderr,__VA_ARGS__); std::fputc('\n',stderr); } while(false)
asm(".section .rdata,\"dr\"\n.balign 4\nboundary_map:\n.incbin \"boundaries.bin\"\n.text");
extern "C" const uint32_t boundary_map[];
extern "C" IMAGE_DOS_HEADER __ImageBase;
namespace oot3d::recomp::a32 {
bool ConditionPassed(Condition condition, std::uint32_t cpsr) noexcept {
    const bool n = (cpsr & kFlagN) != 0U;
    const bool z = (cpsr & kFlagZ) != 0U;
    const bool c = (cpsr & kFlagC) != 0U;
    const bool v = (cpsr & kFlagV) != 0U;
    switch (condition) {
    case Condition::Eq:
        return z;
    case Condition::Ne:
        return !z;
    case Condition::Cs:
        return c;
    case Condition::Cc:
        return !c;
    case Condition::Mi:
        return n;
    case Condition::Pl:
        return !n;
    case Condition::Vs:
        return v;
    case Condition::Vc:
        return !v;
    case Condition::Hi:
        return c && !z;
    case Condition::Ls:
        return !c || z;
    case Condition::Ge:
        return n == v;
    case Condition::Lt:
        return n != v;
    case Condition::Gt:
        return !z && n == v;
    case Condition::Le:
        return z || n != v;
    case Condition::Al:
        return true;
    case Condition::Nv:
        return false;
    }
    return false;
}

}
namespace {
using namespace Oot3dNativeGame;
using namespace lab::flow;
using Kind=Oot3dWholeAotFlowKind;
constexpr unsigned Base=0x100000, Words=3973120/4, Count=162766;
std::vector<uint32_t> pcs;
std::vector<uint32_t> code;
std::vector<uint16_t> lengths;
std::once_flag init;
bool ready=false;
bool prepareDesktop(){
    std::call_once(init,[]{
        wchar_t path[32768];
        auto n=GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase),path,std::size(path));
        if(!n||n>=std::size(path))return;
        std::ifstream in(std::filesystem::path(path).parent_path()/"code.bin",std::ios::binary);
        code.resize(4567040/4);
        if(!in.read(reinterpret_cast<char*>(code.data()),4567040)||in.peek()!=EOF)return;
        unsigned char digest[32];
        if(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(code.data()),
                      4567040,digest,32)!=0)return;
        const unsigned char expected[]={0x16,0xa6,0xb0,0xaa,0x4c,0x47,0x84,0x68,0x02,0x20,0xa6,0xf7,0x80,0xf7,0xf8,0xa7,0x3c,0xfb,0x20,0x55,0x57,0xaa,0x9f,0x9f,0x0e,0x70,0x51,0x79,0xe0,0x61,0x32,0x20};
        if(std::memcmp(digest,expected,32))return;
        lengths.assign(Words,0);
        pcs.reserve(Count);
        unsigned end=0;
        for(unsigned i=0;i<Count;i++){
            auto word=boundary_map[i]&0xfffff, count=boundary_map[i]>>20;
            if(word<end||!count||word+count>Words)return;
            lengths[word]=count;
            pcs.push_back(Base+4*word);
            end=word+count;
        }
        ready=true;
    });
    return ready;
}
inline unsigned resolve(uint32_t pc){
    unsigned off=pc-Base;
    return (off&3)||off>=Words*4 ? 0:lengths[off/4];
}
cpu::ExecutionResult step(uint32_t w,uint32_t pc,cpu::GuestState& s,NativeA32Memory& memory){
    using namespace cpu;
    if((w&0x0c000e00u)!=0x0c000a00u)return ExecuteCore(w,pc,s,memory);
    auto result=ExecuteVfpTransport(w,pc,s,memory);
    if(result.kind!=ExitKind::Unsupported)return result;
    if((w&0x0fbf0f7fu)==0x0eb50a40u){
        unsigned i=(w&0xf000u)?0:2;
        auto tmp=s.vfp[i];
        s.vfp[i]=0;
        result=ExecuteVfpScalar((w&~0x10000u)|(i/2),pc,s);
        s.vfp[i]=tmp;
        return result;
    }
    result=ExecuteVfpScalar(w,pc,s);
    return result.kind==ExitKind::Unsupported?ExecuteVfpBinary64(w,pc,s):result;
}
Oot3dWholeAotFlow run(Oot3dWholeAotContext& h,cpu::GuestState& s,lab::Context& bus,uint32_t stop){
    Oot3dWholeAotExecutionScope scope;
    Oot3dWholeAotFrame frame(s);
    try {
        for(;;){
            const auto pc=s.r[15];
            if(pc==stop)return Oot3dAotBranch(pc);
            const auto count=resolve(pc);
            if(!count)return {Kind::Unsupported,pc,0};
            bool first=h.BlocksConsumed==0;
            if(!Oot3dAotConsumeBlock(h))return Oot3dAotBlockLimit(h,pc);
            if(Oot3dAotShouldNotifyBlock(h,pc,first)&&!Oot3dAotNotifyBlock(h,frame,pc))
                return Oot3dAotBlockLimit(h,pc);
            if(external(pc)&&h.ExternalCall){
                auto out=Oot3dAotCallExternal(h,pc,frame);
                if(out.Kind!=Kind::Branch&&out.Kind!=Kind::Returned)return out;
                s.r[15]=out.Pc;
                if(out.Kind!=Kind::Branch||out.Pc!=pc)continue;
            }
            for(auto addr=pc;addr<pc+4*count;addr+=4){
                auto w=code[(addr-Base)/4];
                s.r[15]=addr+4;
                if(w==0xf57ff01fu){s.exclusive_valid=false;continue;}
                if((w&0xff70f000u)==0xf550f000u)continue;
                if(w>>28!=14&&!cpu::ConditionPassed(cpu::Condition(w>>28),s.cpsr))continue;
                if((w&0xe000000)==0xa000000){
                    if(w&0x1000000)s.r[14]=addr+4;
                    s.r[15]=addr+8+(int32_t(w<<8)>>6);
                    break;
                }
                if((w&0xffffff0)==0x12fff10||(w&0xffffff0)==0x12fff30){
                    auto target=s.r[w&15];
                    if(w&32)s.r[14]=addr+4;
                    s.r[15]=target;
                    break;
                }
                if((w&0xf000000)==0xf000000)return Oot3dAotSvc(h,addr,w&0xffffff);
                auto out=step(w,addr,s,bus.memory);
                if(out.kind==cpu::ExitKind::Fallthrough)continue;
                if(out.kind==cpu::ExitKind::Branch)break;
                if(out.kind==cpu::ExitKind::MemoryFault)return Oot3dAotMemoryFault(h,addr,out.detail);
                return {Kind::Unsupported,addr,w};
            }
        }
    } catch(const Oot3dWholeAotObservableExit& e) {
        Oot3dWholeAotTakeObservableExitSnapshot(e.Pc,&s);
        return Oot3dAotBlockLimit(h,e.Pc);
    }
}
#include "../../quest-standalone/launcher/program.inc"
