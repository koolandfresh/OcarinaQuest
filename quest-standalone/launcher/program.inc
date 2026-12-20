bool executeTitle(uint32_t pc,cpu::GuestState& s,NativeA32Memory& memory,
    cpu::ExecutionResult* result,Oot3dWholeAotStats* stats,Oot3dWholeAotExternalCall host,
    uint32_t budget,uint32_t* consumed,cpu::BlockEntryCallback hook,void* user,
    const uint32_t* filterPcs,size_t size,const Oot3dAotBlockEntryFilter* filter,bool skip,uint32_t stop) {
    if(!ready || !result || !stats || !budget || !resolve(pc))return false;
    Oot3dWholeAotContext h{memory,memory,*stats,host,hook,user,filterPcs,size,filter,skip,budget,0};
    lab::Context bus{memory,0,{}};
    s.r[15]=pc;
    auto flow=run(h,s,bus,stop);
    ++stats->Calls;
    if(consumed)*consumed=h.BlocksConsumed?h.BlocksConsumed:1;
    s.r[15]=flow.Pc;
    using E=cpu::ExitKind;
    using F=cpu::FallbackReason;
    switch(flow.Kind) {
        case Kind::Returned:case Kind::Branch:*result={E::Branch,flow.Pc,F::None,0};break;
        case Kind::Svc:
            if(stats->SvcExits<=4)LOG("Service %x at %x native calls %llu",flow.Detail,flow.Pc,(unsigned long long)stats->ExternalCalls);
            *result={E::Svc,flow.Pc,F::None,flow.Detail};break;
        case Kind::BlockLimit:*result={E::BlockLimit,flow.Pc,F::None,h.BlocksConsumed};break;
        case Kind::MemoryFault:
            LOG("Memory fault %x at %x",flow.Detail,flow.Pc);
            *result={E::MemoryFault,flow.Pc,F::None,flow.Detail};break;
        default:
            ++stats->UnsupportedExits;
            LOG("Unsupported at %x from %x",flow.Pc,pc);
            *result={E::Unsupported,flow.Pc,F::Unsupported,flow.Detail};break;
    }
    return true;
}
void notifyExit(uint32_t pc,const cpu::GuestState* s){
    if(s)Oot3dWholeAotExitAt(pc,*s);
    Oot3dWholeAotExitAt(pc);
}
}
#ifndef _WIN32
extern "C" JNIEXPORT jboolean JNICALL Java_org_triaevum_android_Standalone_prepare(JNIEnv* env,jclass,jbyteArray bytes){
    try{return compile(env,bytes);}catch(...){return false;}
}
#endif
namespace Oot3dNativeGame {
extern "C" TRIAEVUM_TITLE_AOT_EXPORT const Oot3dDirectAotProgramV1* triaevum_title_aot_query(uint32_t) noexcept{return nullptr;}
extern "C" TRIAEVUM_TITLE_AOT_EXPORT const Oot3dWholeAotProgramV2* triaevum_title_whole_aot_query(uint32_t version) noexcept{
#ifdef _WIN32
    try { if(!prepareDesktop())return nullptr; } catch(...) { return nullptr; }
#endif
    if(version!=kOot3dWholeAotPluginAbiV2 || !ready)return nullptr;
    static const Oot3dWholeAotProgramV2 p{version,sizeof(Oot3dWholeAotProgramV2),pcs.data(),pcs.size(),
        executeTitle,Oot3dWholeAotExecutionActive,notifyExit,NativeA32Memory::WriteObservationAbiVersion(),
        kOot3dWholeAotCapabilityExitRequest};
    return &p;
}
}
