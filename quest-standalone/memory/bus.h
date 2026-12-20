#pragma once
#include "oot3d_native_a32_memory.h"
#include "transfer.h"

namespace lab {
struct Context {
#ifdef OPTIONB_PLUGIN
    Oot3dNativeGame::NativeA32Memory& memory;
#else
    Oot3dNativeGame::NativeA32Memory memory;
#endif
    uint32_t fault=0;
    struct Reservation {
        uint32_t address=0;
        uint8_t size=0;
        uint64_t token=0;
    } reservation;
};
extern "C" uint32_t optionb_access(Context*,uint32_t*,uint32_t,uint32_t);
}
