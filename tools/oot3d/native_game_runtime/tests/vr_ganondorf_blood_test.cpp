#include "../oot3d_vr_ganondorf_blood.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>

struct Frame {
    uint32_t r[15]{};
    std::array<uint8_t, 0xa8> stack{};
    bool Read32(uint32_t address, uint32_t* value) {
        if (address != r[13]+0xa4) return false;
        std::memcpy(value, stack.data()+0xa4, 4);
        return true;
    }
    bool Read64(uint32_t address, uint64_t* value, uint32_t*) {
        if (address != r[13]+0x28) return false;
        std::memcpy(value, stack.data()+0x28, 8);
        return true;
    }
    bool Write64(uint32_t address, uint64_t value, uint32_t*) {
        if (address != r[13]+0x28) return false;
        std::memcpy(stack.data()+0x28, &value, 8);
        return true;
    }
};
static_assert(sizeof(Frame) == 228);

void check(Frame f) {
    using Oot3dA32Window::ApplyGanondorfBlood;
    auto original = f;
    assert(!ApplyGanondorfBlood(f, f, false) && f.stack == original.stack);
    assert(ApplyGanondorfBlood(f, f, true));
    auto expected = original.stack;
    for (unsigned at : {0x28, 0x2c}) {
        expected[at] = 120;
        expected[at+1] = 0;
    }
    assert(expected == f.stack);
    assert(!ApplyGanondorfBlood(f, f, true));
    for (auto i : {3, 4, 5, 13, 14}) {
        f = original;
        f.r[i] += 4;
        assert(!ApplyGanondorfBlood(f, f, true) && f.stack == original.stack);
    }
    for (auto i : {0x28, 0x2c, 0xa4}) {
        f = original;
        f.stack[i] ^= 1;
        auto before = f.stack;
        assert(!ApplyGanondorfBlood(f, f, true) && f.stack == before);
    }
}

int main(int argc, char** argv) {
    Frame frame{};
    if (argc == 2) {
        // Optional local capture at dispatcher entry, r0-r14 followed by the two stack frames.
        auto* file = std::fopen(argv[1], "rb");
        assert(file);
        for (unsigned i = 0; i < 40; ++i) {
            assert(std::fread(&frame, sizeof frame, 1, file) == 1);
            check(frame);
        }
        assert(std::fgetc(file) == EOF);
        std::fclose(file);
        return 0;
    }
    frame.r[13] = 0x730000;
    frame.r[3] = frame.r[13]+4;
    frame.r[4] = 0x514f78;
    frame.r[5] = 0x514f7c;
    frame.r[14] = 0x33578c;
    const uint32_t caller = 0x139304;
    std::memcpy(frame.stack.data()+0xa4, &caller, 4);
    frame.Write64(frame.r[13]+0x28, 0xff007800ff007800ULL, nullptr);
    check(frame);
}
