#include "bus.h"
#include <algorithm>
using namespace lab;
constexpr uint32_t start=0x40000, length=0x2000;
static Context ctx;
#define ENTRY extern "C" __declspec(dllexport)
ENTRY bool setup(const uint8_t* bytes) {
    ctx=Context{};
    return ctx.memory.MapRegion({"data",start,length,true,false,{bytes,length}})
        && ctx.memory.MapRegion({"ro",start+length,4096,false,false,{bytes,4096}});
}
ENTRY bool snapshot(uint8_t* out) { return ctx.memory.ReadBytes(start,{out,length}); }
ENTRY uint64_t generation() { return ctx.memory.WriteGeneration(); }
ENTRY uint32_t access_memory(uint32_t* regs,uint32_t desc,uint32_t arg,uint32_t* fault) {
    ctx.fault=0;
    auto status=optionb_access(&ctx,regs,desc,arg);
    *fault=ctx.fault;
    return status;
}
