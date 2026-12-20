// Desktop-only differential reference. This is never included in the APK.
#include "../memory/host.cpp"
#include "abi.h"
#include "recomp/a32_vfp_scalar.h"
#include "recomp/a32_vfp_transport.h"
using namespace oot3d::recomp::a32;
ENTRY uint32_t reference(uint32_t raw,uint32_t pc,uint32_t* bank,uint32_t* fault) {
    GuestState state{};
    state.fpscr=bank[fp::Fpscr];
    state.cpsr=bank[16];
    std::copy_n(bank,16,state.r.begin());
    std::copy_n(bank+fp::S,32,state.vfp.begin());
    auto result=ExecuteVfpTransport(raw,pc,state,ctx.memory);
    if(result.kind==ExitKind::Unsupported) {
        // The scalar snapshot lacks the F32 #0 compare. The title uses the
        // same compare with a +0 operand, so substitute a spare source lane.
        if((raw&0x0fbf0f7fu)==0x0eb50a40u) {
            unsigned tmp=(raw&0x0000f000u)?0:2;
            state.vfp[tmp]=0;
            result=ExecuteVfpScalar((raw&~0x10000u)|(tmp/2),pc,state);
            state.vfp[tmp]=bank[fp::S+tmp];
        } else result=ExecuteVfpScalar(raw,pc,state);
    }
    std::copy_n(state.r.begin(),16,bank);
    bank[16]=state.cpsr;
    bank[fp::Fpscr]=state.fpscr;
    std::copy_n(state.vfp.begin(),32,bank+fp::S);
    if(result.kind==ExitKind::MemoryFault)*fault=result.detail;
    return bank[fp::Exit]=result.kind==ExitKind::Fallthrough?0:result.kind==ExitKind::MemoryFault?1:2;
}
