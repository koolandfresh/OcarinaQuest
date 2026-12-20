// Desktop-only reference for isolated integer execution tests.
#include "../memory/host.cpp"
#include "recomp/a32_core_internal.h"
using namespace oot3d::recomp::a32;
ENTRY bool reference(uint32_t raw,uint32_t pc,uint32_t* bank) {
    GuestState state{};
    std::copy_n(bank,16,state.r.begin());
    state.cpsr=bank[16]|bank[51];
    const auto flow=internal::ExecuteCoreAlu(raw,pc,state,ctx.memory);
    if(flow.kind!=ExitKind::Fallthrough && flow.kind!=ExitKind::Branch)return false;
    std::copy_n(state.r.begin(),16,bank);
    bank[16]=state.cpsr&0xf0000000u;
    bank[51]=state.cpsr&0x08000000u;
    return true;
}
