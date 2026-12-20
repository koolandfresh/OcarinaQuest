#pragma once
// Test adapter. Keep the production runtime unmodified. Only the lab owns
// the fragment registry and memory here. No application plugin is exported.
#include "dispatch.h"
#include "../memory/bus.h"
#include "triaevum_title_whole_aot_abi.h"

namespace lab::flow {
namespace game=Oot3dNativeGame;
namespace cpu=oot3d::recomp::a32;
inline Bank pack(const cpu::GuestState& s,Context& c) {
    Bank r{};
    std::copy_n(s.r.begin(),16,r.begin());
    r[16]=s.cpsr&0xf0000000;
    r[Q]=s.cpsr&0x08000000;
    r[Preserved]=s.cpsr&0x07ffffff;
    r[ThreadPointer]=s.thread_pointer;
    r[fp::Fpscr]=s.fpscr;
    std::copy_n(s.vfp.begin(),32,r.begin()+fp::S);
    c.reservation={s.exclusive_address,uint8_t(s.exclusive_valid?s.exclusive_size:0),s.exclusive_token};
    c.fault=0;
    return r;
}
inline void unpack(cpu::GuestState& s,const Bank& r,const Context& c) {
    std::copy_n(r.begin(),16,s.r.begin());
    s.cpsr=r[16]|r[Q]|r[Preserved];
    s.thread_pointer=r[ThreadPointer];
    s.fpscr=r[fp::Fpscr];
    std::copy_n(r.begin()+fp::S,32,s.vfp.begin());
    s.exclusive_valid=c.reservation.size!=0;
    s.exclusive_address=c.reservation.address;
    s.exclusive_size=c.reservation.size;
    s.exclusive_token=c.reservation.token;
}
constexpr bool external(uint32_t pc) {
    return pc==0x307bd8 || pc==0x36c174 || pc==0x372224;
}
// The title reports the address of the SVC. The fragment bank keeps the
// resume address instead. Only this boundary converts between the two.
template<class Invoke>
game::Oot3dWholeAotFlow execute(const Dispatcher& table,Context& bus,
        game::Oot3dWholeAotContext& hooks,cpu::GuestState& s,uint32_t stopPc,Invoke invoke) {
    using namespace Oot3dNativeGame;
    using Kind=Oot3dWholeAotFlowKind;
    Oot3dWholeAotFrame frame(s);
    auto finish=[&](Oot3dWholeAotFlow flow) {
        s.r[15]=flow.Pc;
        if(flow.Kind==Kind::Unsupported)++hooks.Stats.UnsupportedExits;
        return flow;
    };
    if(&hooks.Memory!=&bus.memory)return finish({Kind::Unsupported,s.r[15],0});
    ++hooks.Stats.Calls;
    Oot3dWholeAotExecutionScope scope;
    try {
        for(;;) {
            auto pc=s.r[15];
            if(pc==stopPc)return finish(Oot3dAotBranch(pc));
            if(!hooks.BlocksRemaining)return finish(Oot3dAotBlockLimit(hooks,pc));
            Bank r{};
            r[15]=pc;
            bool paused=false,host=false;
            Oot3dWholeAotFlow next{};
            auto result=table.run(r,1,[&](size_t index,Bank& bank) {
                if(!Oot3dAotEnterBlock(hooks,frame,pc)) {paused=true;return;}
                if(external(pc)) {
                    host=true;
                    next=Oot3dAotCallExternal(hooks,pc,frame);
                    return;
                }
                bank=pack(s,bus);
                invoke(index,bank,bus);
                unpack(s,bank,bus);
            });
            if(paused)return finish(Oot3dAotBlockLimit(hooks,pc));
            if(host) {
                if(next.Kind!=Kind::Returned && next.Kind!=Kind::Branch)return finish(next);
                s.r[15]=next.Pc;
                continue;
            }
            switch(result.why) {
                case Stop::Budget:continue;
                case Stop::Returned:return finish(Oot3dAotReturned(r[15]));
                case Stop::ServiceCall:return finish(Oot3dAotSvc(hooks,r[15]-4,r[ServiceId]));
                case Stop::Fault:return finish(Oot3dAotMemoryFault(hooks,r[15],bus.fault));
                default:return finish({Kind::Unsupported,r[15],0});
            }
        }
    } catch(const Oot3dWholeAotObservableExit& e) {
        Oot3dWholeAotTakeObservableExitSnapshot(e.Pc,&s);
        return finish(Oot3dAotBlockLimit(hooks,e.Pc));
    }
}
}
