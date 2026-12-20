// The shared desktop test bus lives only inside this DLL.
#include "../memory/host.cpp"
#include "dispatch.h"
ENTRY bool startup_map(const uint8_t* bytes,uint32_t size,uint32_t text) {
    if(!text || text>=size || size>0x800000 || !bytes)return false;
    ctx=Context{};
    return ctx.memory.MapRegion({"code",0x100000,text,false,true,{bytes,text}})
        && ctx.memory.MapRegion({"data",0x100000+text,size-text,true,false,{bytes+text,size-text}});
}
ENTRY bool startup_read(uint32_t address,uint8_t* out,uint32_t size) {
    return ctx.memory.ReadBytes(address,{out,size});
}
using Step=bool(*)(uint32_t,uint32_t*);
ENTRY uint32_t startup_trace(const uint32_t* pcs,uint32_t count,uint32_t* state,Step step,uint32_t* consumed) {
    using namespace lab::flow;
    Dispatcher table({pcs,count},0xfffffff0);
    Bank bank{};
    std::copy_n(state,bank.size(),bank.begin());
    auto result=table.run(bank,200000,[&](size_t i,Bank& r){
        if(!step((uint32_t)i,r.data()))r[lab::fp::Exit]=lab::fp::Unsupported;
    });
    std::copy_n(bank.begin(),bank.size(),state);
    *consumed=result.blocks;
    return result.why==Stop::ServiceCall;
}
