#pragma once
#include <array>
#include <span>
#include "abi.h"

namespace lab::flow {
using Bank=std::array<uint32_t,BankWords>;
enum class Stop { Returned, Budget, ServiceCall, Fault, Unsupported, Missing, Thumb,
                  Misaligned, BadTable };
struct Result { Stop why; uint32_t blocks; };

// One immutable PC per trusted fragment, in the same order. A guest register
// or memory value can select a slot only after a complete, exact match.
class Dispatcher {
    std::span<const uint32_t> pcs;
    uint32_t sentinel;
public:
    Dispatcher(std::span<const uint32_t> entries,uint32_t end):sentinel(end) {
        if(!end || (end&3))return;
        uint32_t prev=0;
        for(auto pc:entries) {
            if(pc<=prev || (pc&3) || pc==end)return;
            prev=pc;
        }
        pcs=entries;
    }
    template<class Invoke>
    Result run(Bank& r,uint32_t limit,Invoke invoke)const {
        if(pcs.empty())return {Stop::BadTable,0};
        uint32_t count=0;
        for(;;) {
            // Do not silently acknowledge a pending fault or double-run an SVC.
            const auto status=r[fp::Exit];
            if(status==Service)return {Stop::ServiceCall,count};
            if(status==fp::Fault)return {Stop::Fault,count};
            if(status)return {Stop::Unsupported,count};
            const auto pc=r[15];
            if(pc==sentinel)return {Stop::Returned,count};
            if(pc&1)return {Stop::Thumb,count};
            if(pc&2)return {Stop::Misaligned,count};
            if(count==limit)return {Stop::Budget,count};
            size_t lo=0,hi=pcs.size();
            while(lo<hi) {
                auto i=lo+(hi-lo)/2;
                if(pcs[i]<pc)lo=i+1;
                else hi=i;
            }
            if(lo==pcs.size() || pcs[lo]!=pc)return {Stop::Missing,count};
            invoke(lo,r);
            ++count;
        }
    }
};
}
