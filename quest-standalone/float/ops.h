#pragma once
#include "abi.h"
#include "oot3d_native_a32_vfp_ops.h"
#include "recomp/a32_vfp_binary64.h"
#include <algorithm>

namespace lab::fp {
namespace a32=oot3d::recomp::a32;

inline bool transfer(Context& ctx,uint32_t* r,Op op,unsigned d,unsigned rn,uint32_t arg) {
    auto& bus=ctx.memory;
    auto* lanes=r+S+d;
    if(op==Read32)return bus.ReadFast(arg,lanes,&ctx.fault);
    if(op==Write32)return bus.WriteFast(arg,lanes[0],&ctx.fault);
    if(op==Read64) {
        uint64_t pair;
        if(!bus.ReadFast(arg,&pair,&ctx.fault))return false;
        lanes[0]=uint32_t(pair);
        lanes[1]=uint32_t(pair>>32);
        return true;
    }
    if(op==Write64)
        return bus.WriteFast(arg,lanes[0]|(uint64_t(lanes[1])<<32),&ctx.fault);
    // Match whole_aot_cpp.py. Push updates SP before the first store,
    // pop commits each lane, other multiple loads commit after all succeed.
    const unsigned count=arg&255;
    const bool down=arg&256;
    const uint32_t base=r[rn], first=down?base-count*4:base;
    if(op==Push)r[rn]=first;
    uint32_t staged[32];
    for(unsigned i=0;i<count;i++) {
        uint32_t addr=first+i*4;
        if(op==ReadList || op==Pop) {
            if(!bus.ReadFast(addr,(op==Pop?lanes:staged)+i,&ctx.fault))return false;
        } else if(!bus.WriteFast(addr,lanes[i],&ctx.fault))return false;
    }
    if(op==ReadList)std::copy_n(staged,count,lanes);
    if(arg&512)r[rn]=down?first:base+count*4;
    return true;
}

inline Stop execute(Context& ctx,uint32_t* r,uint32_t desc,uint32_t arg) {
    using namespace a32;
    const auto op=Op((desc>>10)&63);
    unsigned d=(desc>>5)&31,n=desc&31;
    auto stop=[r](Stop reason){r[Exit]=reason;return reason;};
    if(op>=Read32)
        return transfer(ctx,r,op,d,n,arg)?Normal:stop(Fault);
    auto& f=r[Fpscr];
    auto* lanes=r+S;
    if(f&0x00379f00u)return stop(Unsupported); // vector modes or enabled traps
    if(op==Binary64) {
        GuestState state{};
        state.fpscr=f;
        std::copy_n(lanes,32,state.vfp.begin());
        // Scalar arithmetic never reads PC. The generated exit records the
        // actual guest PC on rejection, keeping w15 intact on success.
        auto flow=ExecuteVfpBinary64(arg,0,state);
        if(flow.kind!=ExitKind::Fallthrough || flow.pc!=4)return stop(Unsupported);
        f=state.fpscr;
        std::copy_n(state.vfp.begin(),32,lanes);
        return Normal;
    }
    const auto x=lanes[n],y=lanes[arg],acc=lanes[d];
    VfpBinary32Result value{};
    switch(op) {
        case Mla:value=VfpBinary32MultiplyAccumulate(acc,x,y,f);break;
        case Mls:value=VfpBinary32MultiplySubtract(acc,x,y,f);break;
        case Nmla:value=VfpBinary32NegativeMultiplyAccumulate(acc,x,y,f);break;
        case Nmls:value=VfpBinary32NegativeMultiplySubtract(acc,x,y,f);break;
        case Mul:value=VfpBinary32Multiply(x,y,f);break;
        case Nmul:value=VfpBinary32NegativeMultiply(x,y,f);break;
        case Add:value=VfpBinary32Add(x,y,f);break;
        case Sub:value=VfpBinary32Subtract(x,y,f);break;
        case Div:value=VfpBinary32Divide(x,y,f);break;
        case Abs:value.value=y&0x7fffffffu;break;
        case Neg:value.value=y^0x80000000u;break;
        case Sqrt:value=VfpBinary32SquareRoot(y,f);break;
        case FromSigned:value=VfpBinary32FromSigned(y,f);break;
        case FromUnsigned:value=VfpBinary32FromUnsigned(y,f);break;
        case ToSigned:value=VfpBinary32ToSigned(y,f);break;
        case ToUnsigned:value=VfpBinary32ToUnsigned(y,f);break;
        case Compare:case CompareE:case Zero:case ZeroE:
            value=VfpBinary32Compare(acc,op==Zero||op==ZeroE?0:y,op==CompareE||op==ZeroE);
            f=(f&0x0fffffffu)|(value.value&0xf0000000u)|value.exception_flags;
            return Normal;
        default:return stop(Unsupported);
    }
    lanes[d]=value.value;
    f|=value.exception_flags;
    return Normal;
}
}
