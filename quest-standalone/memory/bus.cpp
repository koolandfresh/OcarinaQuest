#include "bus.h"
#ifdef OPTIONB_FLOAT
#include "../float/ops.h"
#endif

namespace lab {
static bool multiple(Context& ctx,uint32_t* regs,uint32_t descriptor,uint32_t mask) {
    const auto base=(descriptor>>4)&15;
    const bool down=descriptor&Down, post=descriptor&Post;
    const auto bytes=4u*std::popcount(mask);
    const uint32_t next=down?regs[base]-bytes:regs[base]+bytes;
    uint32_t address=down?next+(post?4:0):regs[base]+(post?0:4);
    // Match the title runtime. Loads commit together. Stores that completed
    // before a fault remain visible. Neither faults nor failed reads update Rn.
    uint32_t staging[16];
    for(unsigned i=0;i<16;i++) if(mask&(1u<<i)) {
        if(descriptor&Load) {
            if(!ctx.memory.ReadFast(address,&staging[i],&ctx.fault)) return false;
        } else if(!ctx.memory.WriteFast(address,regs[i],&ctx.fault)) return false;
        address+=4;
    }
    if(descriptor&Load)
        for(unsigned i=0;i<16;i++) if(mask&(1u<<i)) regs[i]=staging[i];
    if(descriptor&Update) regs[base]=next;
    return true;
}

template<class T>
static bool scalar(Context& ctx,uint32_t* regs,uint32_t descriptor,uint32_t next) {
    const unsigned rt=descriptor&15, base=(descriptor>>4)&15;
    uint32_t address=(descriptor&Post)?regs[base]:next;
    if(descriptor&Load) {
        T value;
        if(!ctx.memory.ReadFast(address,&value,&ctx.fault)) return false;
        if constexpr(sizeof(T)==8) regs[rt+1]=uint32_t(value>>32);
        if(descriptor&Signed) regs[rt]=uint32_t(static_cast<std::make_signed_t<T>>(value));
        else regs[rt]=uint32_t(value);
    } else {
        T value=static_cast<T>(regs[rt]);
        if constexpr(sizeof(T)==8) value|=uint64_t(regs[rt+1])<<32;
        if(!ctx.memory.WriteFast(address,value,&ctx.fault)) return false;
    }
    if(descriptor&Update) regs[base]=next;
    return true;
}

static bool exclusive(Context& ctx,uint32_t* regs,uint32_t d,uint32_t data) {
    using Result=oot3d::recomp::a32::ExclusiveStoreResult;
    auto& held=ctx.reservation;
    if(d==Clear) {held={};return true;}
    uint32_t address=regs[(d>>4)&15];
    const auto size=uint8_t(1u<<((d>>WidthShift)&3));
    if(d&Load) {
        uint64_t value,token;
        if(!ctx.memory.LoadExclusive(address,size,&value,&token,&ctx.fault)) return false;
        held={address,size,token};
        regs[data]=uint32_t(value);
        if(size==8) regs[data+1]=uint32_t(value>>32);
    } else {
        auto result=Result::ReservationLost;
        if(held.address==address && held.size==size) {
            uint64_t value=regs[data];
            if(size==8) value|=uint64_t(regs[data+1])<<32;
            result=ctx.memory.StoreExclusive(address,size,value,held.token,&ctx.fault);
            if(result==Result::MemoryFault) return false;
        }
        regs[d&15]=result==Result::Success?0:1;
        held={};
    }
    return true;
}

// Only fixed helper called by the bridge. No guest-derived host addresses.
static uint32_t accessImpl(Context* ctx,uint32_t* regs,uint32_t d,uint32_t arg) {
#ifdef OPTIONB_FLOAT
    if(d&fp::Tag)return fp::execute(*ctx,regs,d,arg);
#endif
    if(d&Multiple) return !multiple(*ctx,regs,d,arg);
    if(d&Exclusive) return !exclusive(*ctx,regs,d,arg);
    switch((d>>WidthShift)&3) {
        case 0:return !scalar<uint8_t>(*ctx,regs,d,arg);
        case 1:return !scalar<uint16_t>(*ctx,regs,d,arg);
        case 2:return !scalar<uint32_t>(*ctx,regs,d,arg);
        default:return !scalar<uint64_t>(*ctx,regs,d,arg);
    }
}
extern "C" uint32_t optionb_access(Context* ctx,uint32_t* regs,uint32_t d,uint32_t arg) {
    auto status=accessImpl(ctx,regs,d,arg);
#ifdef OPTIONB_CONTROL
    // A fault at address zero is still a fault. Preserve separate VFP exits.
    if(status && !regs[fp::Exit]) regs[fp::Exit]=fp::Fault;
#endif
    return status;
}
}
