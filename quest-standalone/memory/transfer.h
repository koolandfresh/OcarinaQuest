#pragma once
#include <stdint.h>

namespace lab {
// Encodes a typed bus call. The second argument is an adjusted address for a
// scalar operation or a register mask for a multiple transfer.
enum : uint32_t {
    Load = 1u<<8, Signed = 1u<<9, Post = 1u<<10, Update = 1u<<11,
    WidthShift = 12, Multiple = 1u<<14, Down = 1u<<15,
    Exclusive = 1u<<15, Clear = Exclusive|0xf0
};
}
