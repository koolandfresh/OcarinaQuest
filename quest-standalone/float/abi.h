#pragma once
#include <stdint.h>
namespace lab::fp {
// x20 points to core registers, NZCV, FPSCR, S0-S31, then an exit reason.
// D0-D15 are little-endian pairs of S lanes. No host FP state is borrowed.
constexpr unsigned Fpscr=17, S=18, Exit=50, BankWords=51;
enum Stop : uint32_t { Normal, Fault, Unsupported };
enum Op : uint32_t {
    Invalid, Mla, Mls, Nmla, Nmls, Mul, Nmul, Add, Sub, Div,
    Abs, Neg, Sqrt, FromSigned, FromUnsigned, ToSigned, ToUnsigned,
    Compare, CompareE, Zero, ZeroE, Binary64,
    Read32, Write32, Read64, Write64, ReadList, WriteList, Push, Pop
};
constexpr uint32_t Tag=0x10000;
constexpr uint32_t descriptor(Op op,unsigned dest=0,unsigned left=0) {
    return Tag|(op<<10)|(dest<<5)|left;
}
}
