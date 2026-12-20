#include "runtime.h"
#include <cassert>
#include <cstdio>
using namespace lab::flow;
using namespace Oot3dNativeGame;
using Kind=Oot3dWholeAotFlowKind;
static unsigned visits;
static void callback(uint32_t pc,cpu::GuestState& s,cpu::MemoryBus&,void*) {
    assert(Oot3dWholeAotExecutionActive());
    ++visits;
    if(pc==0x1004)s.r[4]++;
    if(pc==0x1008)s.r[15]=kOot3dAotExitRequestPc;
    if(pc==0x100c) {
        auto snapshot=s;
        snapshot.r[5]=99;
        Oot3dWholeAotExitAt(0x1100,snapshot);
    }
}
static Oot3dWholeAotFlow native(uint32_t pc,Oot3dWholeAotFrame& f,NativeA32Memory&) {
    assert(external(pc));
    f.Guest.r[2]++;
    return Oot3dAotReturned(f.Guest.r[14]);
}
int main() {
    constexpr uint32_t pcs[]={0x1000,0x1004,0x1008,0x100c,0x1100,0x1104,0x1108,0x307bd8,0x36c174,0x372224};
    static constexpr uint32_t end=0xfffffff0;
    Dispatcher table(pcs,end);
    lab::Context bus;
    Oot3dWholeAotStats stats{};
    cpu::GuestState s{};
    s.cpsr=0x8f000210;s.thread_pointer=42;s.fpscr=0x10000000;s.vfp[31]=98;
    s.exclusive_valid=true;s.exclusive_size=4;s.exclusive_address=777;s.exclusive_token=0x100000007ull;
    Oot3dAotBlockEntryFilter filter{};
    uint32_t selected[]={0x1004,0x1008,0x100c};
    for(auto pc:selected)filter.Insert(pc);
    filter.Insert(0x1000); // deliberate false positive
    auto run=[&](uint32_t pc,unsigned budget,uint32_t stop=end,bool skip=false) {
        s.r[15]=pc;
        Oot3dWholeAotContext h{bus.memory,bus.memory,stats,native,callback,nullptr,selected,3,&filter,skip,budget,0};
        auto result=execute(table,bus,h,s,stop,[](size_t slot,Bank& r,lab::Context& b){
            assert(slot<7);
            if(slot==4){r[50]=Service;r[53]=123;r[15]+=4;}
            else if(slot==5){r[50]=lab::fp::Fault;b.fault=0;}
            else if(slot==6)r[15]=0x1010;
            else r[15]+=4;
        });
        assert(!Oot3dWholeAotExecutionActive() && result.Pc==s.r[15]);
        assert(h.BlocksConsumed+h.BlocksRemaining==budget);
        return result.Kind;
    };
    assert(run(0x1000,8,0x1008)==Kind::Branch && visits==1 && s.r[4]==1);
    assert(s.cpsr==0x8f000210 && s.fpscr==0x10000000 && s.vfp[31]==98 && s.thread_pointer==42);
    assert(s.exclusive_valid && s.exclusive_size==4 && s.exclusive_address==777 && s.exclusive_token==0x100000007ull);
    assert(run(0x1008,3)==Kind::BlockLimit && visits==2 && s.r[15]==0x1008);
    assert(run(0x1008,3,end,true)==Kind::BlockLimit && visits==3 && s.r[15]==0x1100 && s.r[5]==99);
    assert(run(0x1100,1)==Kind::Svc && s.r[15]==0x1100 && stats.SvcExits==1);
    assert(run(0x1104,1)==Kind::MemoryFault && stats.MemoryFaults==1);
    assert(run(0x1108,2)==Kind::Unsupported && s.r[15]==0x1010);
    assert(run(0x1000,1)==Kind::BlockLimit && s.r[15]==0x1004);
    s.r[14]=end;
    for(unsigned i=7;i<10;i++)assert(run(pcs[i],1)==Kind::Branch);
    assert(s.r[2]==3 && stats.ExternalCalls==3 && stats.Calls==10);
    puts("PASS runtime adapter, callbacks, stop PC, resume, snapshot, service PC, fault, budget, unknown target and three mock host boundaries");
}
